#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
#include "SimProfile.h"

// Uniform grid of entity indices for "who is near (x, y)?" queries.
// Rebuilt by the engine each step: Reset(), Insert() every entity, then Finalize(). Finalize() lays the
// entries out cell by cell in one flat array (a counting sort over a dense grid spanning the occupied
// bounding box), which is far cheaper than a hash map of per-cell vectors for ~100k entities.
// Queries are read-only and safe from parallel update slices.
class SimSpatialGrid
{
public:
    void Reset(double cellSize)
    {
        m_CellSize = (cellSize > 1.0) ? cellSize : 1.0;
        m_Staged.clear();
        m_Start.clear();
        m_Items.clear();
        m_NX = m_NY = 0;
    }

    void Insert(int index, double x, double y) { m_Staged.push_back({ index, Cell(x), Cell(y) }); }

    // Parallel staging: size the staging area once, then each slot may be written from any thread.
    // Slots left with index -1 are skipped by Finalize().
    void StageResize(size_t n) { m_Staged.assign(n, { -1, 0, 0 }); }
    void StageAt(size_t slot, int index, double x, double y) { m_Staged[slot] = { index, Cell(x), Cell(y) }; }

    void Finalize()
    {
        m_Items.clear();
        m_Start.clear();
        m_NX = m_NY = 0;
        bool any = false;
        int x0 = 0, x1 = 0, y0 = 0, y1 = 0;
        for (const Staged& s : m_Staged) {
            if (s.Index < 0) continue;
            if (!any) { x0 = x1 = s.CX; y0 = y1 = s.CY; any = true; }
            x0 = (std::min)(x0, s.CX); x1 = (std::max)(x1, s.CX);
            y0 = (std::min)(y0, s.CY); y1 = (std::max)(y1, s.CY);
        }
        if (SimProfile::On()) { SimProfile::Get().GridBuilds++; }
        if (!any) return;
        m_X0 = x0; m_Y0 = y0;
        m_NX = x1 - x0 + 1; m_NY = y1 - y0 + 1;
        const size_t cells = (size_t)m_NX * (size_t)m_NY;
        size_t n = 0;
        for (const Staged& s : m_Staged) n += s.Index >= 0;
        if (SimProfile::On()) SimProfile::Get().GridItems += n;
        m_Sparse = cells > SPARSE_CELLS_PER_ITEM * n + 4096;
        if (!m_Sparse) {
            m_Start.assign(cells + 1, 0);
            for (const Staged& s : m_Staged) if (s.Index >= 0) m_Start[CellIndex(s.CX, s.CY) + 1]++;
            for (size_t c = 0; c < cells; ++c) m_Start[c + 1] += m_Start[c];
            m_Items.resize(m_Start[cells]);
            m_Fill.assign(m_Start.begin(), m_Start.end() - 1);
            for (const Staged& s : m_Staged) if (s.Index >= 0) m_Items[m_Fill[CellIndex(s.CX, s.CY)]++] = s.Index;
            return;
        }
        // Sparse: small cells over a large area (most of them empty). Sort by cell (stable, so each cell keeps
        // the staging order, as in the dense layout) and index the occupied cells in an open-addressing table.
        m_Keyed.clear();
        m_Keyed.reserve(n);
        for (const Staged& s : m_Staged) if (s.Index >= 0) m_Keyed.push_back({ (uint64_t)CellIndex(s.CX, s.CY), s.Index });
        std::stable_sort(m_Keyed.begin(), m_Keyed.end(), [](const Keyed& a, const Keyed& b) { return a.Key < b.Key; });
        m_Items.resize(n);
        size_t occupied = 0;
        for (size_t k = 0; k < n; ++k) { m_Items[k] = m_Keyed[k].Index; occupied += (k == 0 || m_Keyed[k].Key != m_Keyed[k - 1].Key); }
        size_t cap = 16;
        while (cap < occupied * 2) cap <<= 1;
        m_Mask = cap - 1;
        m_Table.assign(cap, Slot{ EMPTY, 0, 0 });
        for (size_t k = 0; k < n;) {
            size_t e = k + 1;
            while (e < n && m_Keyed[e].Key == m_Keyed[k].Key) ++e;
            size_t h = Hash(m_Keyed[k].Key) & m_Mask;
            while (m_Table[h].Key != EMPTY) h = (h + 1) & m_Mask;
            m_Table[h] = { m_Keyed[k].Key, (int)k, (int)e };
            k = e;
        }
    }

    // Calls fn(index) for every entity in cells overlapping the square of half-size `radius` around (x, y).
    // Callers still need their own exact distance test.
    template <class Fn>
    void ForEachNear(double x, double y, double radius, Fn&& fn, int site = SimProfile::Q_OTHER) const
    {
        if (m_NX == 0) { if (SimProfile::On()) SimProfile::CountQuery(site, 0, 0); return; }
        const int cx0 = (std::max)(Cell(x - radius), m_X0), cx1 = (std::min)(Cell(x + radius), m_X0 + m_NX - 1);
        const int cy0 = (std::max)(Cell(y - radius), m_Y0), cy1 = (std::min)(Cell(y + radius), m_Y0 + m_NY - 1);
        uint64_t cand = 0;
        for (int cx = cx0; cx <= cx1; ++cx)
            for (int cy = cy0; cy <= cy1; ++cy) {
                int k0, k1;
                CellRange(CellIndex(cx, cy), k0, k1);
                cand += k1 - k0;
                for (int k = k0; k < k1; ++k) fn(m_Items[k]);
            }
        if (SimProfile::On()) {
            SimProfile::CountQuery(site, (cx1 >= cx0 && cy1 >= cy0) ? (uint64_t)(cx1 - cx0 + 1) * (cy1 - cy0 + 1) : 0, cand);
        }
    }

private:
    struct Staged { int Index, CX, CY; };
    struct Keyed { uint64_t Key; int Index; };
    struct Slot { uint64_t Key; int Begin, End; };
    static constexpr uint64_t EMPTY = ~0ull;
    static constexpr size_t SPARSE_CELLS_PER_ITEM = 16;   // Bounding box this much larger than the item count: go sparse
    static size_t Hash(uint64_t k) { k ^= k >> 33; k *= 0xff51afd7ed558ccdull; k ^= k >> 33; return (size_t)k; }
    void CellRange(size_t c, int& k0, int& k1) const
    {
        if (!m_Sparse) { k0 = m_Start[c]; k1 = m_Start[c + 1]; return; }
        for (size_t h = Hash(c) & m_Mask;; h = (h + 1) & m_Mask) {
            const Slot& s = m_Table[h];
            if (s.Key == c) { k0 = s.Begin; k1 = s.End; return; }
            if (s.Key == EMPTY) { k0 = k1 = 0; return; }
        }
    }
    int Cell(double v) const { return (int)std::floor(v / m_CellSize); }
    size_t CellIndex(int cx, int cy) const { return (size_t)(cx - m_X0) * (size_t)m_NY + (size_t)(cy - m_Y0); }

    double m_CellSize = 100.0;
    int m_X0 = 0, m_Y0 = 0, m_NX = 0, m_NY = 0;
    std::vector<Staged> m_Staged;
    std::vector<int> m_Start, m_Fill, m_Items;
    bool m_Sparse = false;
    size_t m_Mask = 0;
    std::vector<Keyed> m_Keyed;
    std::vector<Slot> m_Table;
};
