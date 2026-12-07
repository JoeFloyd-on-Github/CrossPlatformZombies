#pragma once
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

// Approximate distance to the nearest of a set of points, for every cell of a coarse grid (two-pass
// chamfer distance transform, 8 neighbours). Building it is linear in the number of cells, whatever the
// number of points, so it is a cheap way to ask "how far is the nearest zombie?" for 100k humans.
// LowerBound() is conservative: the true distance is never smaller.
class SimDistanceField
{
public:
    void Reset(double minX, double minY, double maxX, double maxY, double cellSize)
    {
        m_Cell = (cellSize > 1.0) ? cellSize : 1.0;
        m_X0 = minX; m_Y0 = minY;
        m_NX = (std::max)(1, (int)std::ceil((maxX - minX) / m_Cell) + 1);
        m_NY = (std::max)(1, (int)std::ceil((maxY - minY) / m_Cell) + 1);
        m_D.assign((size_t)m_NX * m_NY, kInf);
        m_Any = false;
    }

    void Seed(double x, double y) { m_D[Index(CellX(x), CellY(y))] = 0.0f; m_Any = true; }

    void Propagate()
    {
        if (!m_Any) return;
        const float a = (float)m_Cell, b = (float)(m_Cell * std::sqrt(2.0));
        auto relax = [&](int x, int y, int nx, int ny, float w) {
            if (nx < 0 || ny < 0 || nx >= m_NX || ny >= m_NY) return;
            float& d = m_D[Index(x, y)];
            const float c = m_D[Index(nx, ny)] + w;
            if (c < d) d = c;
        };
        for (int y = 0; y < m_NY; ++y)
            for (int x = 0; x < m_NX; ++x) {
                relax(x, y, x - 1, y, a); relax(x, y, x - 1, y - 1, b); relax(x, y, x, y - 1, a); relax(x, y, x + 1, y - 1, b);
            }
        for (int y = m_NY - 1; y >= 0; --y)
            for (int x = m_NX - 1; x >= 0; --x) {
                relax(x, y, x + 1, y, a); relax(x, y, x + 1, y + 1, b); relax(x, y, x, y + 1, a); relax(x, y, x - 1, y + 1, b);
            }
    }

    // Lower bound on the distance from (x, y) to the nearest seeded point (infinity if there is none).
    // Chamfer distances overestimate Euclidean ones by at most ~8.24%, and a point can sit anywhere in
    // its cell, so subtract a cell diagonal.
    double LowerBound(double x, double y) const
    {
        if (!m_Any) return std::numeric_limits<double>::infinity();
        const float d = m_D[Index(CellX(x), CellY(y))];
        if (d >= kInf) return std::numeric_limits<double>::infinity();
        return (std::max)(0.0, d / 1.0824 - m_Cell * 1.4143);
    }

private:
    static constexpr float kInf = 3.0e38f;
    int CellX(double x) const { return (std::min)(m_NX - 1, (std::max)(0, (int)std::floor((x - m_X0) / m_Cell + 0.5))); }
    int CellY(double y) const { return (std::min)(m_NY - 1, (std::max)(0, (int)std::floor((y - m_Y0) / m_Cell + 0.5))); }
    size_t Index(int x, int y) const { return (size_t)y * m_NX + x; }

    double m_Cell = 100.0, m_X0 = 0.0, m_Y0 = 0.0;
    int m_NX = 0, m_NY = 0;
    bool m_Any = false;
    std::vector<float> m_D;
};
