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
        m_CellOf.clear(); m_Next.clear(); m_Prev.clear();
        m_Count = 0;
    }
    bool Ready() const { return m_N > 0; }
    size_t Tracked() const { return m_CellOf.size(); }
    size_t Count() const { return m_Count; }
    double CellSize() const { return m_Cell; }

    // Puts entity i at (x, y), or takes it out (present = false). New indices grow the arrays.
    void Place(int i, double x, double y, bool present) { PlaceCell(i, present ? CellIndex(x, y) : -1); }
    // Same with the cell already computed (CellIndex, or -1 for absent): lets callers find cells in parallel.
    void PlaceCell(int i, int c)
    {
        if (i >= (int)m_CellOf.size()) { m_CellOf.resize(i + 1, -1); m_Next.resize(i + 1, -1); m_Prev.resize(i + 1, -1); }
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

private:
    int Coord(double v) const { return (int)std::floor((v - m_Min) / m_Cell); }
    int Clamp(int c) const { return c < 0 ? 0 : (c >= m_N ? m_N - 1 : c); }
    void Link(int i, int c)
    {
        const int h = m_Head[c];
        m_Next[i] = h; m_Prev[i] = -1;
        if (h >= 0) m_Prev[h] = i;
        m_Head[c] = i;
        m_CellOf[i] = c;
        ++m_Count;
    }
    void Unlink(int i, int c)
    {
        if (m_Prev[i] >= 0) m_Next[m_Prev[i]] = m_Next[i]; else m_Head[c] = m_Next[i];
        if (m_Next[i] >= 0) m_Prev[m_Next[i]] = m_Prev[i];
        m_Next[i] = m_Prev[i] = -1;
        m_CellOf[i] = -1;
        --m_Count;
    }

    double m_Cell = 100.0, m_Min = 0.0;
    int m_N = 0;
    size_t m_Count = 0;
    std::vector<int> m_Head, m_CellOf, m_Next, m_Prev;
};
