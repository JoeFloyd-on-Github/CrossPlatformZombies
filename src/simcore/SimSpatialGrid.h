#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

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
        if (!any) return;
        m_X0 = x0; m_Y0 = y0;
        m_NX = x1 - x0 + 1; m_NY = y1 - y0 + 1;
        const size_t cells = (size_t)m_NX * (size_t)m_NY;
        m_Start.assign(cells + 1, 0);
        for (const Staged& s : m_Staged) if (s.Index >= 0) m_Start[CellIndex(s.CX, s.CY) + 1]++;
        for (size_t c = 0; c < cells; ++c) m_Start[c + 1] += m_Start[c];
        m_Items.resize(m_Start[cells]);
        m_Fill.assign(m_Start.begin(), m_Start.end() - 1);
        for (const Staged& s : m_Staged) if (s.Index >= 0) m_Items[m_Fill[CellIndex(s.CX, s.CY)]++] = s.Index;
    }

    // Calls fn(index) for every entity in cells overlapping the square of half-size `radius` around (x, y).
    // Callers still need their own exact distance test.
    template <class Fn>
    void ForEachNear(double x, double y, double radius, Fn&& fn) const
    {
        if (m_NX == 0) return;
        const int cx0 = (std::max)(Cell(x - radius), m_X0), cx1 = (std::min)(Cell(x + radius), m_X0 + m_NX - 1);
        const int cy0 = (std::max)(Cell(y - radius), m_Y0), cy1 = (std::min)(Cell(y + radius), m_Y0 + m_NY - 1);
        for (int cx = cx0; cx <= cx1; ++cx)
            for (int cy = cy0; cy <= cy1; ++cy) {
                const size_t c = CellIndex(cx, cy);
                for (int k = m_Start[c]; k < m_Start[c + 1]; ++k) fn(m_Items[k]);
            }
    }

private:
    struct Staged { int Index, CX, CY; };
    int Cell(double v) const { return (int)std::floor(v / m_CellSize); }
    size_t CellIndex(int cx, int cy) const { return (size_t)(cx - m_X0) * (size_t)m_NY + (size_t)(cy - m_Y0); }

    double m_CellSize = 100.0;
    int m_X0 = 0, m_Y0 = 0, m_NX = 0, m_NY = 0;
    std::vector<Staged> m_Staged;
    std::vector<int> m_Start, m_Fill, m_Items;
};
