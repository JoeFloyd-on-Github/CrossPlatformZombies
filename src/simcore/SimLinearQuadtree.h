#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
#include "SimProfile.h"

// Linear quadtree: the spatial index for moving entities.
//
// Entries live in one array sorted by the Morton (Z-order) key of their fine cell, with each entry's index and
// position stored alongside (structure of arrays). In Morton order every quadtree node, at every level, is a
// contiguous slice of that array, so
//   - a query descends the tree, skipping empty and out-of-range nodes (hierarchy: k-nearest prunes whole regions);
//   - leaves are scanned as contiguous memory (locality: radius scans read sequential cache lines);
//   - counts of any node are just slice lengths, found by binary search inside the parent's slice.
// Updates are batched: Place() records changes, Commit() applies them. An entry whose key is unchanged is
// updated in place; the rest are removed, sorted and merged back in one O(n) pass (a memory copy, no drift
// allowance: positions are exact after every commit).
//
// Same interface as SimOccupancyGrid (Init / Place / ForEachNear / ForEachNearest / X / Y / CellOf), except
// that changes become visible only after Commit(). Queries are read-only and safe from parallel slices;
// Place() and Commit() are not.
class SimLinearQuadtree
{
public:
    // Covers [minC, maxC] in both axes with cells of at least `cellSize` (keys are 2 x levels bits, levels <= 15).
    void Init(double cellSize, double minC, double maxC)
    {
        m_Min = minC;
        const double span = (std::max)(1.0, maxC - minC);
        m_Levels = 0;
        while (m_Levels < 15 && (double)(1 << m_Levels) * cellSize < span) ++m_Levels;
        m_Cell = span / (double)(1 << m_Levels);
        m_Cell = (std::max)(m_Cell, cellSize);
        m_N = 1 << m_Levels;
        // Offset table at the level whose nodes are about TOP_NODE_METERS across (at most 2^20 nodes).
        m_Top = 0;
        while (m_Top < m_Levels && m_Cell * (double)(1 << (m_Top + 1)) <= TOP_NODE_METERS) ++m_Top;
        while (m_Levels - m_Top > 10) ++m_Top;
        m_TopOff.assign(((size_t)1 << (2 * (m_Levels - m_Top))) + 1, 0);
        m_Key.clear(); m_Idx.clear(); m_X.clear(); m_Y.clear();
        m_Slot.clear(); m_PendKey.clear(); m_PendX.clear(); m_PendY.clear(); m_PendMark.clear(); m_Pending.clear();
        m_Ready = true;
    }
    bool Ready() const { return m_Ready; }
    size_t Tracked() const { return m_Slot.size(); }
    size_t Count() const { return m_Key.size(); }
    double CellSize() const { return m_Cell; }

    // Morton key of the fine cell at (x, y) (clamped to the covered square).
    int CellIndex(double x, double y) const { return (int)Interleave(Clamp(Coord(x)), Clamp(Coord(y))); }
    // Key of entity i as of the last commit, or -1 if absent.
    int CellOf(int i) const { return i < (int)m_Slot.size() && m_Slot[i] >= 0 ? (int)m_Key[m_Slot[i]] : -1; }
    float X(int i) const { return m_X[m_Slot[i]]; }
    float Y(int i) const { return m_Y[m_Slot[i]]; }

    void Place(int i, double x, double y, bool present) { PlaceCell(i, present ? CellIndex(x, y) : -1, x, y); }
    // key: CellIndex(x, y), or -1 to take the entity out. Takes effect at Commit().
    void PlaceCell(int i, int key, double x, double y)
    {
        if (i >= (int)m_Slot.size()) {
            m_Slot.resize(i + 1, -1); m_PendKey.resize(i + 1, -1); m_PendX.resize(i + 1, 0.0f); m_PendY.resize(i + 1, 0.0f);
            m_PendMark.resize(i + 1, 0);
        }
        m_PendKey[i] = key; m_PendX[i] = (float)x; m_PendY[i] = (float)y;
        if (!m_PendMark[i]) { m_PendMark[i] = 1; m_Pending.push_back(i); }
    }

    void Commit()
    {
        if (m_Pending.empty()) return;
        // Pass 1: same key -> update in place; otherwise remove the old entry and queue the new one.
        m_Ins.clear();
        size_t removed = 0;
        for (int i : m_Pending) {
            m_PendMark[i] = 0;
            const int s = m_Slot[i], k = m_PendKey[i];
            if (s >= 0 && k >= 0 && (int)m_Key[s] == k) { m_X[s] = m_PendX[i]; m_Y[s] = m_PendY[i]; continue; }
            if (s >= 0) { m_Idx[s] = -1; m_Slot[i] = -1; ++removed; }
            if (k >= 0) m_Ins.push_back({ (uint32_t)k, i, m_PendX[i], m_PendY[i] });
        }
        m_Pending.clear();
        if (m_Ins.empty() && removed == 0) return;
        std::sort(m_Ins.begin(), m_Ins.end(), [](const Entry& a, const Entry& b) { return a.Key < b.Key || (a.Key == b.Key && a.Idx < b.Idx); });
        // Pass 2: merge the surviving entries with the sorted insertions.
        const size_t n = m_Key.size(), total = n - removed + m_Ins.size();
        m_TKey.resize(total); m_TIdx.resize(total); m_TX.resize(total); m_TY.resize(total);
        size_t a = 0, b = 0, o = 0;
        auto emitOld = [&]() { m_TKey[o] = m_Key[a]; m_TIdx[o] = m_Idx[a]; m_TX[o] = m_X[a]; m_TY[o] = m_Y[a]; m_Slot[m_Idx[a]] = (int)o; ++o; ++a; };
        auto emitNew = [&]() { const Entry& e = m_Ins[b]; m_TKey[o] = e.Key; m_TIdx[o] = e.Idx; m_TX[o] = e.X; m_TY[o] = e.Y; m_Slot[e.Idx] = (int)o; ++o; ++b; };
        while (a < n || b < m_Ins.size()) {
            if (a < n && m_Idx[a] < 0) { ++a; continue; }
            if (b >= m_Ins.size() || (a < n && m_Key[a] <= m_Ins[b].Key)) emitOld(); else emitNew();
        }
        m_Key.swap(m_TKey); m_Idx.swap(m_TIdx); m_X.swap(m_TX); m_Y.swap(m_TY);
        RebuildTop();
    }

    // Calls fn(index) for every entry inside the square of half-size `radius` around (x, y) (by stored position).
    // Callers still make their own exact distance test.
    template <class Fn>
    void ForEachNear(double x, double y, double radius, Fn&& fn, int site = SimProfile::Q_OTHER) const
    {
        if (m_Key.empty()) { if (SimProfile::On()) SimProfile::CountQuery(site, 0, 0); return; }
        Stats st;
        const float x0 = (float)(x - radius), x1 = (float)(x + radius), y0 = (float)(y - radius), y1 = (float)(y + radius);
        const double top = m_Cell * (double)(1 << m_Top);
        if (radius <= 2.0 * top) {
            // Small query: walk the offset-table nodes covering the square directly (like a sorted grid), and
            // descend only inside crowded ones. Skips the root-to-table recursion.
            const int topN = m_N >> m_Top;
            auto tc = [&](double v) { int c = (int)std::floor((v - m_Min) / top); return c < 0 ? 0 : (c >= topN ? topN - 1 : c); };
            const int ax = tc(x - radius), bx = tc(x + radius), ay = tc(y - radius), by = tc(y + radius);
            for (int ny = ay; ny <= by; ++ny)
                for (int nx = ax; nx <= bx; ++nx) {
                    const uint32_t t = Interleave(nx, ny);
                    NearRec(m_Top, nx, ny, m_TopOff[t], m_TopOff[t + 1], x, y, radius, x0, x1, y0, y1, fn, st);
                }
        } else {
            NearRec(m_Levels, 0, 0, 0, m_Key.size(), x, y, radius, x0, x1, y0, y1, fn, st);
        }
        if (SimProfile::On()) SimProfile::CountQuery(site, st.Nodes, st.Cand);
    }

    // Nearest-first: calls fn(index, distance) for entries within maxR; fn returns the current bound (maxR, or the
    // k-th best distance once it holds k). Children are visited nearest first and pruned by the bound.
    template <class Fn>
    void ForEachNearest(double x, double y, double maxR, Fn&& fn, int site = SimProfile::Q_OTHER) const
    {
        if (m_Key.empty()) { if (SimProfile::On()) SimProfile::CountQuery(site, 0, 0); return; }
        Stats st;
        double bound = maxR;
        NearestRec(m_Levels, 0, 0, 0, m_Key.size(), x, y, bound, fn, st);
        if (SimProfile::On()) SimProfile::CountQuery(site, st.Nodes, st.Cand);
    }

private:
    struct Entry { uint32_t Key; int Idx; float X, Y; };
    struct Stats { uint64_t Nodes = 0, Cand = 0; };
    static constexpr size_t LEAF = 24;   // Scan a node's slice directly once it is this small
    static constexpr size_t NEAR_LEAF = 96;   // Radius queries: filtering a slice beats splitting it further
    static constexpr double TOP_NODE_METERS = 64.0;   // Node size of the dense offset table
    // Start of each offset-table node's slice (in Morton order of those nodes), so any node at or above that
    // level is split without a binary search.
    void RebuildTop()
    {
        std::fill(m_TopOff.begin(), m_TopOff.end(), 0u);
        const int shift = 2 * m_Top;
        for (uint32_t k : m_Key) m_TopOff[(k >> shift) + 1]++;
        for (size_t i = 1; i < m_TopOff.size(); ++i) m_TopOff[i] += m_TopOff[i - 1];
    }

    int Coord(double v) const { return (int)std::floor((v - m_Min) / m_Cell); }
    int Clamp(int c) const { return c < 0 ? 0 : (c >= m_N ? m_N - 1 : c); }
    static uint32_t Spread(uint32_t v)
    {
        v &= 0xFFFF;
        v = (v | (v << 8)) & 0x00FF00FF; v = (v | (v << 4)) & 0x0F0F0F0F;
        v = (v | (v << 2)) & 0x33333333; v = (v | (v << 1)) & 0x55555555;
        return v;
    }
    static uint32_t Interleave(int cx, int cy) { return Spread((uint32_t)cx) | (Spread((uint32_t)cy) << 1); }

    // Node (level, nx, ny) covers cells [nx << level, (nx + 1) << level) x [ny << level, ...); its entries are
    // m_Key[lo, hi). Children in key order are (0,0), (1,0), (0,1), (1,1).
    void Split(int level, int nx, int ny, size_t lo, size_t hi, size_t cut[5]) const
    {
        const uint32_t base = Interleave(nx, ny) << (2 * level);
        const uint32_t quarter = 1u << (2 * (level - 1));
        cut[0] = lo; cut[4] = hi;
        if (level - 1 >= m_Top) {   // Children aligned to the offset table: O(1)
            for (int q = 1; q < 4; ++q) cut[q] = m_TopOff[(base + quarter * q) >> (2 * m_Top)];
            return;
        }
        for (int q = 1; q < 4; ++q)
            cut[q] = std::lower_bound(m_Key.begin() + cut[q - 1], m_Key.begin() + hi, base + quarter * q) - m_Key.begin();
    }
    double RectDist2(int level, int nx, int ny, double x, double y) const
    {
        const double size = m_Cell * (double)(1 << level);
        const double rx = m_Min + nx * size, ry = m_Min + ny * size;
        const double dx = x < rx ? rx - x : (x > rx + size ? x - rx - size : 0.0);
        const double dy = y < ry ? ry - y : (y > ry + size ? y - ry - size : 0.0);
        return dx * dx + dy * dy;
    }

    template <class Fn>
    void NearRec(int level, int nx, int ny, size_t lo, size_t hi, double x, double y, double r,
                 float x0, float x1, float y0, float y1, Fn& fn, Stats& st) const
    {
        if (lo >= hi) return;
        ++st.Nodes;
        const double nsz = m_Cell * (double)(1 << level);
        const double nrx = m_Min + nx * nsz, nry = m_Min + ny * nsz;
        if (nrx >= x - r && nrx + nsz <= x + r && nry >= y - r && nry + nsz <= y + r) {   // Node inside the square
            st.Cand += hi - lo;
            for (size_t k = lo; k < hi; ++k) fn(m_Idx[k]);
            return;
        }
        if (level == 0 || hi - lo <= NEAR_LEAF) {
            for (size_t k = lo; k < hi; ++k)
                if (m_X[k] >= x0 && m_X[k] <= x1 && m_Y[k] >= y0 && m_Y[k] <= y1) { ++st.Cand; fn(m_Idx[k]); }
            return;
        }
        size_t cut[5];
        Split(level, nx, ny, lo, hi, cut);
        for (int q = 0; q < 4; ++q) {
            if (cut[q] >= cut[q + 1]) continue;
            const int cx = nx * 2 + (q & 1), cy = ny * 2 + (q >> 1);
            // Square query: prune children that don't overlap it.
            const double size = m_Cell * (double)(1 << (level - 1));
            const double rx = m_Min + cx * size, ry = m_Min + cy * size;
            if (rx > x + r || rx + size < x - r || ry > y + r || ry + size < y - r) continue;
            NearRec(level - 1, cx, cy, cut[q], cut[q + 1], x, y, r, x0, x1, y0, y1, fn, st);
        }
    }

    template <class Fn>
    void NearestRec(int level, int nx, int ny, size_t lo, size_t hi, double x, double y, double& bound, Fn& fn, Stats& st) const
    {
        if (lo >= hi || RectDist2(level, nx, ny, x, y) > bound * bound) return;
        ++st.Nodes;
        if (level == 0 || hi - lo <= LEAF) {
            for (size_t k = lo; k < hi; ++k) {
                const double ex = m_X[k] - x, ey = m_Y[k] - y, d = std::sqrt(ex * ex + ey * ey);
                ++st.Cand;
                if (d <= bound) bound = (std::min)(bound, (double)fn(m_Idx[k], d));
            }
            return;
        }
        size_t cut[5];
        Split(level, nx, ny, lo, hi, cut);
        int order[4] = { 0, 1, 2, 3 };
        double dist[4];
        for (int q = 0; q < 4; ++q) dist[q] = cut[q] < cut[q + 1] ? RectDist2(level - 1, nx * 2 + (q & 1), ny * 2 + (q >> 1), x, y) : 1e300;
        std::sort(order, order + 4, [&](int a, int b) { return dist[a] < dist[b]; });
        for (int q : order) {
            if (dist[q] > bound * bound) break;
            NearestRec(level - 1, nx * 2 + (q & 1), ny * 2 + (q >> 1), cut[q], cut[q + 1], x, y, bound, fn, st);
        }
    }

    bool m_Ready = false;
    double m_Min = 0.0, m_Cell = 1.0;
    int m_Levels = 0, m_N = 1, m_Top = 0;
    std::vector<uint32_t> m_TopOff;
    // Sorted entries (structure of arrays) and each entity's slot in them.
    std::vector<uint32_t> m_Key;
    std::vector<int> m_Idx;
    std::vector<float> m_X, m_Y;
    std::vector<int> m_Slot;
    // Pending changes.
    std::vector<int> m_PendKey, m_Pending;
    std::vector<float> m_PendX, m_PendY;
    std::vector<unsigned char> m_PendMark;
    // Scratch for Commit.
    std::vector<Entry> m_Ins;
    std::vector<uint32_t> m_TKey;
    std::vector<int> m_TIdx;
    std::vector<float> m_TX, m_TY;
};
