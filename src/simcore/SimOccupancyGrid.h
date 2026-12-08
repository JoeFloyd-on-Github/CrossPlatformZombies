#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
#include "SimProfile.h"

// Persistent occupancy grid: which cell each entity is in, kept up to date incrementally.
// SimSpatialGrid is rebuilt from scratch for every query batch, which costs O(entities + cells) each time;
// the adaptive ticks run ~140 times a step, and in most of them only a few thousand of the tens of
// thousands of entities in view actually move. Here an entity is touched only when it is placed, moves
// to another cell, or leaves: Place() is O(1), and a sync after a phase costs O(entities that moved).
//
// Fixed square cells over the world; each cell is an intrusive doubly linked list through per-entity
// Next/Prev arrays, so memory is one int per cell plus three per entity. Queries are read-only and safe from
// parallel update slices; Place() is not (call it between phases).
class SimOccupancyGrid
{
public:
    // Covers [minC, maxC] in both axes (positions outside are clamped to the edge cells). The cell grows if
    // needed to keep the head array under maxCells.
    void Init(double cellSize, double minC, double maxC, size_t maxCells = 8u << 20)
    {
        m_Cell = (cellSize > 1.0) ? cellSize : 1.0;
        m_Min = minC;
        const double span = (std::max)(1.0, maxC - minC);
        while ((size_t)std::ceil(span / m_Cell) * (size_t)std::ceil(span / m_Cell) > maxCells) m_Cell *= 1.25;
        m_N = (int)std::ceil(span / m_Cell) + 1;
        m_Head.assign((size_t)m_N * m_N, -1);
        m_NB = (m_N + BLOCK - 1) / BLOCK;
        m_BlockCount.assign((size_t)m_NB * m_NB, 0);
        m_CellOf.clear(); m_Next.clear(); m_Prev.clear();
        m_Count = 0;
    }
    bool Ready() const { return m_N > 0; }
    size_t Tracked() const { return m_CellOf.size(); }
    size_t Count() const { return m_Count; }
    double CellSize() const { return m_Cell; }

    // Puts entity i at (x, y), or takes it out (present = false). New indices grow the arrays.
    void Place(int i, double x, double y, bool present) { PlaceCell(i, present ? CellIndex(x, y) : -1, x, y); }
    // Same with the cell already computed (CellIndex, or -1 for absent): lets callers find cells in parallel.
    // The position is stored with the entry, so searches read a compact array instead of the entity record.
    void PlaceCell(int i, int c, double x, double y)
    {
        if (i >= (int)m_CellOf.size()) {
            m_CellOf.resize(i + 1, -1); m_Next.resize(i + 1, -1); m_Prev.resize(i + 1, -1);
            m_X.resize(i + 1, 0.0f); m_Y.resize(i + 1, 0.0f);
        }
        m_X[i] = (float)x; m_Y[i] = (float)y;
        const int old = m_CellOf[i];
        if (c == old) return;
        if (old >= 0) Unlink(i, old);
        if (c >= 0) Link(i, c);
    }
    int CellOf(int i) const { return i < (int)m_CellOf.size() ? m_CellOf[i] : -1; }
    int CellIndex(double x, double y) const { return Clamp(Coord(x)) * m_N + Clamp(Coord(y)); }

    // Calls fn(index) for every entity in cells overlapping the square of half-size `radius` around (x, y).
    // Callers still need their own exact distance test (and IsActive check: the dead may still be listed).
    template <class Fn>
    void ForEachNear(double x, double y, double radius, Fn&& fn, int site = SimProfile::Q_OTHER) const
    {
        if (m_N == 0) return;
        const int cx0 = Clamp(Coord(x - radius)), cx1 = Clamp(Coord(x + radius));
        const int cy0 = Clamp(Coord(y - radius)), cy1 = Clamp(Coord(y + radius));
        uint64_t cand = 0;
        for (int cx = cx0; cx <= cx1; ++cx)
            for (int cy = cy0; cy <= cy1; ++cy)
                for (int k = m_Head[(size_t)cx * m_N + cy]; k >= 0; k = m_Next[k]) { fn(k); ++cand; }
        if (SimProfile::On()) SimProfile::CountQuery(site, (uint64_t)(cx1 - cx0 + 1) * (cy1 - cy0 + 1), cand);
    }

    float X(int i) const { return m_X[i]; }
    float Y(int i) const { return m_Y[i]; }

    // Nearest-first search: visits cells in square rings around (x, y), calling fn(index, distance) for entries
    // within maxR (distance from the stored position). fn returns the current search bound: maxR while it still
    // wants anything in range, or the k-th best distance once it holds k candidates. The search stops when the
    // next ring lies entirely beyond the bound, so a k-nearest query costs O(k + rings) instead of O(everyone
    // within maxR): its cost no longer grows with crowd density.
    template <class Fn>
    void ForEachNearest(double x, double y, double maxR, Fn&& fn, int site = SimProfile::Q_OTHER) const
    {
        if (m_N == 0) return;
        // Two levels: rings of BLOCK x BLOCK-cell blocks around the point, skipping empty blocks by their count,
        // then the cells of each non-empty block that are within the bound. Sparse targets far apart (zombies
        // seen from 500 m) cost a handful of block checks; dense crowds stop after the first ring or two.
        const double bs = m_Cell * BLOCK;
        const int qbx = Clamp(Coord(x)) / BLOCK, qby = Clamp(Coord(y)) / BLOCK;
        const double fx = x - (m_Min + qbx * bs), fy = y - (m_Min + qby * bs);
        const double edge = (std::max)(0.0, (std::min)((std::min)(fx, bs - fx), (std::min)(fy, bs - fy)));
        double bound = maxR;
        const int maxRing = (int)std::ceil(maxR / bs) + 1;
        uint64_t cand = 0, cells = 0;
        auto rectDist2 = [&](double x0, double y0, double w) {
            const double dx = x < x0 ? x0 - x : (x > x0 + w ? x - x0 - w : 0.0);
            const double dy = y < y0 ? y0 - y : (y > y0 + w ? y - y0 - w : 0.0);
            return dx * dx + dy * dy;
        };
        auto visitBlock = [&](int bx, int by) {
            if (bx < 0 || by < 0 || bx >= m_NB || by >= m_NB || m_BlockCount[(size_t)bx * m_NB + by] == 0) return;
            if (rectDist2(m_Min + bx * bs, m_Min + by * bs, bs) > bound * bound) return;
            const int cx0 = bx * BLOCK, cy0 = by * BLOCK;
            const int cx1 = (std::min)(cx0 + BLOCK, m_N), cy1 = (std::min)(cy0 + BLOCK, m_N);
            for (int cx = cx0; cx < cx1; ++cx)
                for (int cy = cy0; cy < cy1; ++cy) {
                    int k = m_Head[(size_t)cx * m_N + cy];
                    if (k < 0 || rectDist2(m_Min + cx * m_Cell, m_Min + cy * m_Cell, m_Cell) > bound * bound) continue;
                    ++cells;
                    for (; k >= 0; k = m_Next[k]) {
                        const double ex = m_X[k] - x, ey = m_Y[k] - y, d = std::sqrt(ex * ex + ey * ey);
                        ++cand;
                        if (d <= bound) bound = (std::min)(bound, (double)fn(k, d));
                    }
                }
        };
        for (int r = 0; r <= maxRing; ++r) {
            if (r > 0 && (r - 1) * bs + edge > bound) break;
            if (r == 0) { visitBlock(qbx, qby); continue; }
            for (int i = -r; i <= r; ++i) { visitBlock(qbx + i, qby - r); visitBlock(qbx + i, qby + r); }
            for (int i = -r + 1; i <= r - 1; ++i) { visitBlock(qbx - r, qby + i); visitBlock(qbx + r, qby + i); }
        }
        if (SimProfile::On()) SimProfile::CountQuery(site, cells, cand);
    }

private:
    int Coord(double v) const { return (int)std::floor((v - m_Min) / m_Cell); }
    int Clamp(int c) const { return c < 0 ? 0 : (c >= m_N ? m_N - 1 : c); }
    size_t BlockOf(int c) const { return (size_t)((c / m_N) / BLOCK) * m_NB + (size_t)((c % m_N) / BLOCK); }
    static constexpr int BLOCK = 8;   // Cells per block side for the coarse level of ForEachNearest
    void Link(int i, int c)
    {
        const int h = m_Head[c];
        m_Next[i] = h; m_Prev[i] = -1;
        if (h >= 0) m_Prev[h] = i;
        m_Head[c] = i;
        m_CellOf[i] = c;
        ++m_BlockCount[BlockOf(c)];
        ++m_Count;
    }
    void Unlink(int i, int c)
    {
        if (m_Prev[i] >= 0) m_Next[m_Prev[i]] = m_Next[i]; else m_Head[c] = m_Next[i];
        if (m_Next[i] >= 0) m_Prev[m_Next[i]] = m_Prev[i];
        m_Next[i] = m_Prev[i] = -1;
        m_CellOf[i] = -1;
        --m_BlockCount[BlockOf(c)];
        --m_Count;
    }

    double m_Cell = 100.0, m_Min = 0.0;
    int m_N = 0, m_NB = 0;
    std::vector<int> m_BlockCount;   // Entries per BLOCK x BLOCK block of cells
    size_t m_Count = 0;
    std::vector<int> m_Head, m_CellOf, m_Next, m_Prev;
    std::vector<float> m_X, m_Y;
};
