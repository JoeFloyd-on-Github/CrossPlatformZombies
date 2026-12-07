#include "WorldMeshes.h"
#include "SimulationEngine.h"
#include "earcut.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace render {
namespace {

struct Rgb { std::uint8_t r, g, b; };
Rgb FromColorRef(COLORREF c) { return { (std::uint8_t)GetRValue(c), (std::uint8_t)GetGValue(c), (std::uint8_t)GetBValue(c) }; }
Rgb Scale(Rgb c, float k) {
    auto f = [k](std::uint8_t v) { return (std::uint8_t)std::clamp(v * k, 0.0f, 255.0f); };
    return { f(c.r), f(c.g), f(c.b) };
}

Rgb TerrainColor(const GridNode& n) {
    if (n.IsWater) return FromColorRef(CLR_WATER);
    switch (n.Terrain) {
    case FOREST: return FromColorRef(CLR_FOREST);
    case WATER: return FromColorRef(CLR_WATER);
    case GRASS: return FromColorRef(CLR_GRASS);
    case WETLAND: return FromColorRef(CLR_WETLAND);
    case SAND: return FromColorRef(CLR_SAND);
    case ROCK: return FromColorRef(CLR_ROCK);
    case URBAN: return { 222, 222, 222 };
    case T_RESIDENTIAL: return FromColorRef(CLR_RESIDENTIAL);
    case T_COMMERCIAL: return FromColorRef(CLR_COMMERCIAL);
    case T_INDUSTRIAL: return FromColorRef(CLR_INDUSTRIAL);
    case T_CEMETERY: return FromColorRef(CLR_CEMETERY);
    case T_PARKING: return FromColorRef(CLR_PARKING);
    case FIELD: default: return { 206, 216, 170 };
    }
}

Rgb BuildingColor(BuildingType t) {
    switch (t) {
    case SINGLE_FAMILY: return FromColorRef(CLR_BLD_SINGLE);
    case APARTMENT: return FromColorRef(CLR_BLD_APT);
    case COMMERCIAL: return FromColorRef(CLR_BLD_COMM);
    case INDUSTRIAL: return FromColorRef(CLR_BLD_IND);
    case GOVERNMENT: return { 120, 120, 130 };      // CLR_BLD_GOV is near-black: too dark lit in 3D
    case SCHOOL: return FromColorRef(CLR_BLD_SCHOOL);
    case OUTBUILDING: return FromColorRef(CLR_BLD_OUTBUILDING);
    default: return FromColorRef(CLR_BLD_DEF);
    }
}

// OSM height (or levels x 3.2 m) when mapped, otherwise a typical height for the building's use.
float BuildingHeight(const SimBuilding& b) {
    if (b.HeightM > 0) return (float)std::clamp(b.HeightM, 2.5, 400.0);
    switch (b.type) {
    case SINGLE_FAMILY: return 7.0f;
    case APARTMENT: return std::clamp(6.0f + (float)std::sqrt(std::max(0.0, b.Area)) * 0.15f, 10.0f, 30.0f);
    case COMMERCIAL: return 8.0f;
    case INDUSTRIAL: return 9.0f;
    case GOVERNMENT: return 11.0f;
    case SCHOOL: return 9.0f;
    case OUTBUILDING: return 3.0f;
    default: return 5.0f;
    }
}

struct RoadStyle { float halfWidth; Rgb color; float lift; };
RoadStyle RoadStyleFor(RoadType t) {
    switch (t) {
    case INTERSTATE: return { 9.0f, FromColorRef(CLR_ROAD_INTERSTATE), 0.60f };
    case TRUNK: return { 7.0f, FromColorRef(CLR_ROAD_TRUNK), 0.55f };
    case PRIMARY: return { 6.0f, FromColorRef(CLR_ROAD_PRIMARY), 0.50f };
    case SECONDARY: return { 5.0f, { 150, 150, 158 }, 0.45f };
    case TERTIARY: return { 4.5f, { 165, 165, 172 }, 0.40f };
    case SERVICE: return { 2.5f, { 195, 195, 200 }, 0.30f };
    case PATH: return { 1.2f, { 196, 178, 140 }, 0.25f };   // Footways and trails
    case LOCAL: default: return { 3.5f, { 180, 180, 186 }, 0.35f };   // Grey asphalt: visible on pale residential land
    }
}

void Push(Mesh& m, float x, float y, float z, float nx, float ny, float nz, Rgb c, float id = -1.0f) {
    m.vertices.push_back({ x, y, z, nx, ny, nz, c.r, c.g, c.b, 255, id });
}

// Collects geometry per 1 km tile, then concatenates the tiles into one mesh with a chunk per tile.
class ChunkedMeshBuilder {
public:
    ChunkedMeshBuilder(float radius) : m_Radius(radius), m_N(std::max(1, (int)std::ceil(2 * radius / kChunkMeters))), m_Tiles((size_t)m_N * m_N) {}
    Mesh& TileAt(float x, float y) {
        const int tx = std::clamp((int)((x + m_Radius) / kChunkMeters), 0, m_N - 1);
        const int ty = std::clamp((int)((y + m_Radius) / kChunkMeters), 0, m_N - 1);
        return m_Tiles[(size_t)ty * m_N + tx];
    }
    Mesh Finish() {
        Mesh out;
        size_t nv = 0, ni = 0;
        for (const auto& t : m_Tiles) { nv += t.vertices.size(); ni += t.indices.size(); }
        out.vertices.reserve(nv); out.indices.reserve(ni);
        for (auto& t : m_Tiles) {
            if (t.indices.empty()) continue;
            Chunk c;
            c.firstIndex = (std::uint32_t)out.indices.size();
            c.indexCount = (std::uint32_t)t.indices.size();
            c.minX = c.minY = c.minZ = 1e30f; c.maxX = c.maxY = c.maxZ = -1e30f;
            for (const auto& v : t.vertices) {
                c.minX = std::min(c.minX, v.x); c.maxX = std::max(c.maxX, v.x);
                c.minY = std::min(c.minY, v.y); c.maxY = std::max(c.maxY, v.y);
                c.minZ = std::min(c.minZ, v.z); c.maxZ = std::max(c.maxZ, v.z);
            }
            const std::uint32_t base = (std::uint32_t)out.vertices.size();
            for (std::uint32_t i : t.indices) out.indices.push_back(base + i);
            out.vertices.insert(out.vertices.end(), t.vertices.begin(), t.vertices.end());
            out.chunks.push_back(c);
            t = Mesh();
        }
        return out;
    }
private:
    float m_Radius;
    int m_N;
    std::vector<Mesh> m_Tiles;
};

} // namespace

float HeightField::At(float x, float y) const {
    if (size < 2) return 0.0f;
    float fx = (x + radius) / cell - 0.5f, fy = (y + radius) / cell - 0.5f;
    fx = std::clamp(fx, 0.0f, (float)(size - 1) - 1e-3f);
    fy = std::clamp(fy, 0.0f, (float)(size - 1) - 1e-3f);
    const int x0 = (int)fx, y0 = (int)fy;
    const float tx = fx - x0, ty = fy - y0;
    const float* r0 = &z[(size_t)y0 * size + x0];
    const float* r1 = r0 + size;
    return (r0[0] * (1 - tx) + r0[1] * tx) * (1 - ty) + (r1[0] * (1 - tx) + r1[1] * tx) * ty;
}

WorldMeshes BuildWorldMeshes(const SimulationEngine& engine) {
    WorldMeshes w;
    const auto& grid = engine.GetGrid();
    const int gs = (int)std::sqrt((double)grid.size());
    w.radius = (float)engine.GetParams().RadiusMeters;
    if (gs < 2) return w;
    const float cell = 2.0f * w.radius / gs;

    // ---- Height field: the sim grid averaged down to <= 1024 samples a side.
    float lo = 1e30f, hi = -1e30f;
    for (const auto& n : grid) { lo = std::min(lo, (float)n.Elevation); hi = std::max(hi, (float)n.Elevation); }
    w.minElevation = lo;
    w.maxHeight = hi - lo;
    const int step = std::max(1, (gs + 1023) / 1024);
    HeightField& hf = w.height;
    hf.size = gs / step;
    hf.cell = cell * step;
    hf.radius = w.radius;
    hf.z.resize((size_t)hf.size * hf.size);
    for (int y = 0; y < hf.size; ++y)
        for (int x = 0; x < hf.size; ++x) {
            double sum = 0;
            for (int dy = 0; dy < step; ++dy)
                for (int dx = 0; dx < step; ++dx)
                    sum += grid[(size_t)(y * step + dy) * gs + (x * step + dx)].Elevation;
            hf.z[(size_t)y * hf.size + x] = (float)(sum / (step * step)) - lo;
        }

    // ---- Terrain mesh: one vertex per height sample, normals from central differences.
    {
        Mesh& m = w.terrain;
        const int n = hf.size;
        m.vertices.reserve((size_t)n * n);
        auto Z = [&](int x, int y) { return hf.z[(size_t)std::clamp(y, 0, n - 1) * n + std::clamp(x, 0, n - 1)]; };
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                const float px = -w.radius + (x + 0.5f) * hf.cell, py = -w.radius + (y + 0.5f) * hf.cell;
                float nx = (Z(x - 1, y) - Z(x + 1, y)) / (2 * hf.cell), ny = (Z(x, y - 1) - Z(x, y + 1)) / (2 * hf.cell), nz = 1.0f;
                const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
                Push(m, px, py, Z(x, y), nx / len, ny / len, nz / len, { 255, 255, 255 });
            }
        m.indices.reserve((size_t)(n - 1) * (n - 1) * 6);
        // Index blocks of ~1 km so off-screen terrain is culled like everything else.
        const int block = std::max(1, (int)(kChunkMeters / hf.cell));
        for (int by = 0; by + 1 < n; by += block)
            for (int bx = 0; bx + 1 < n; bx += block) {
                Chunk c;
                c.firstIndex = (std::uint32_t)m.indices.size();
                c.minZ = 1e30f; c.maxZ = -1e30f;
                const int ey = std::min(by + block, n - 1), ex = std::min(bx + block, n - 1);
                for (int y = by; y < ey; ++y)
                    for (int x = bx; x < ex; ++x) {
                        const std::uint32_t a = y * n + x, b = a + 1, cc = a + n, d = cc + 1;
                        m.indices.insert(m.indices.end(), { a, b, d, a, d, cc });
                    }
                for (int y = by; y <= ey; ++y)
                    for (int x = bx; x <= ex; ++x) { const float z = Z(x, y); c.minZ = std::min(c.minZ, z); c.maxZ = std::max(c.maxZ, z); }
                c.indexCount = (std::uint32_t)m.indices.size() - c.firstIndex;
                c.minX = m.vertices[(size_t)by * n + bx].x; c.minY = m.vertices[(size_t)by * n + bx].y;
                c.maxX = m.vertices[(size_t)ey * n + ex].x; c.maxY = m.vertices[(size_t)ey * n + ex].y;
                m.chunks.push_back(c);
            }
    }

    // ---- Land-cover texture at the sim grid's own resolution (10 m), capped at 4096.
    {
        const int tstep = std::max(1, (gs + 4095) / 4096);
        const int ts = gs / tstep;
        w.landTexSize = ts;
        w.landTex.resize((size_t)ts * ts * 4);
        for (int y = 0; y < ts; ++y)
            for (int x = 0; x < ts; ++x) {
                const GridNode& g = grid[(size_t)(y * tstep) * gs + x * tstep];
                Rgb c = TerrainColor(g);
                if (!g.IsWater && g.Terrain != WATER) c = Scale(c, 1.0f - 0.12f * (float)g.VegetationDensity);
                std::uint8_t* p = &w.landTex[((size_t)y * ts + x) * 4];
                p[0] = c.r; p[1] = c.g; p[2] = c.b; p[3] = 255;
            }
    }

    // ---- Buildings: walls (flat-shaded quads) + earcut roof.
    {
        ChunkedMeshBuilder chunks(w.radius);
        using EPoint = std::array<double, 2>;
        std::vector<std::vector<EPoint>> rings(1);
        const auto& allBuildings = engine.GetBuildings();
        for (size_t bi = 0; bi < allBuildings.size(); ++bi) {
            const SimBuilding& b = allBuildings[bi];
            const float id = (float)bi;
            std::vector<SimPoint> pts = b.geometry;
            if (pts.size() > 1 && pts.front().x == pts.back().x && pts.front().y == pts.back().y) pts.pop_back();
            if (pts.size() < 3) continue;
            // Counter-clockwise so wall normals point outwards.
            double area2 = 0;
            for (size_t i = 0; i < pts.size(); ++i) { const auto& p = pts[i]; const auto& q = pts[(i + 1) % pts.size()]; area2 += p.x * q.y - q.x * p.y; }
            if (std::abs(area2) < 1e-6) continue;
            if (area2 < 0) std::reverse(pts.begin(), pts.end());

            Mesh& m = chunks.TileAt((float)b.CenterX, (float)b.CenterY);
            float base = 1e30f;
            for (const auto& p : pts) base = std::min(base, hf.At((float)p.x, (float)p.y));
            base -= 0.5f;   // Sink slightly so sloped ground never shows under a wall
            const float top = base + 0.5f + BuildingHeight(b);
            const Rgb wall = BuildingColor(b.type), roof = Scale(wall, 1.12f);

            for (size_t i = 0; i < pts.size(); ++i) {
                const auto& p = pts[i]; const auto& q = pts[(i + 1) % pts.size()];
                float dx = (float)(q.x - p.x), dy = (float)(q.y - p.y);
                const float len = std::sqrt(dx * dx + dy * dy);
                if (len < 1e-4f) continue;
                const float nx = dy / len, ny = -dx / len;
                const std::uint32_t v = (std::uint32_t)m.vertices.size();
                Push(m, (float)p.x, (float)p.y, base, nx, ny, 0, wall, id);
                Push(m, (float)q.x, (float)q.y, base, nx, ny, 0, wall, id);
                Push(m, (float)q.x, (float)q.y, top, nx, ny, 0, wall, id);
                Push(m, (float)p.x, (float)p.y, top, nx, ny, 0, wall, id);
                m.indices.insert(m.indices.end(), { v, v + 1, v + 2, v, v + 2, v + 3 });
            }
            rings[0].clear();
            for (const auto& p : pts) rings[0].push_back({ p.x, p.y });
            const std::vector<std::uint32_t> tri = mapbox::earcut<std::uint32_t>(rings);
            const std::uint32_t v0 = (std::uint32_t)m.vertices.size();
            for (const auto& p : pts) Push(m, (float)p.x, (float)p.y, top, 0, 0, 1, roof, id);
            for (std::uint32_t i : tri) m.indices.push_back(v0 + i);
        }
        w.buildings = chunks.Finish();
    }

    // ---- Roads: flat ribbons, subdivided every ~15 m so they follow the terrain.
    {
        ChunkedMeshBuilder chunks(w.radius);
        for (const SimRoad& r : engine.GetRoads()) {
            const RoadStyle st = RoadStyleFor(r.type);
            const auto& g = r.geometry;
            for (size_t i = 0; i + 1 < g.size(); ++i) {
                const float ax = (float)g[i].x, ay = (float)g[i].y, bx = (float)g[i + 1].x, by = (float)g[i + 1].y;
                const float dx = bx - ax, dy = by - ay, len = std::sqrt(dx * dx + dy * dy);
                if (len < 1e-3f) continue;
                Mesh& m = chunks.TileAt((ax + bx) * 0.5f, (ay + by) * 0.5f);
                const float px = -dy / len * st.halfWidth, py = dx / len * st.halfWidth;
                const int pieces = std::max(1, (int)std::ceil(len / 15.0f));
                const std::uint32_t v0 = (std::uint32_t)m.vertices.size();
                for (int k = 0; k <= pieces; ++k) {
                    const float t = (float)k / pieces, x = ax + dx * t, y = ay + dy * t;
                    Push(m, x + px, y + py, hf.At(x + px, y + py) + st.lift, 0, 0, 1, st.color);
                    Push(m, x - px, y - py, hf.At(x - px, y - py) + st.lift, 0, 0, 1, st.color);
                }
                for (int k = 0; k < pieces; ++k) {
                    const std::uint32_t a = v0 + 2 * k;
                    m.indices.insert(m.indices.end(), { a, a + 1, a + 3, a, a + 3, a + 2 });
                }
                // Round-ish joint: a small square at the vertex hides gaps between segments.
                const std::uint32_t j = (std::uint32_t)m.vertices.size();
                const float hz = hf.At(bx, by) + st.lift, h = st.halfWidth;
                Push(m, bx - h, by - h, hz, 0, 0, 1, st.color); Push(m, bx + h, by - h, hz, 0, 0, 1, st.color);
                Push(m, bx + h, by + h, hz, 0, 0, 1, st.color); Push(m, bx - h, by + h, hz, 0, 0, 1, st.color);
                m.indices.insert(m.indices.end(), { j, j + 1, j + 2, j, j + 2, j + 3 });
            }
        }
        w.roads = chunks.Finish();
    }

    // ---- Road-name anchors.
    {
        w.labelGrid = std::max(1, (int)std::ceil(2 * w.radius / kChunkMeters));
        w.labelCells.assign((size_t)w.labelGrid * w.labelGrid, {});
        for (const SimRoad& r : engine.GetRoads()) {
            if (r.name.empty() || r.type == PATH || r.type == SERVICE) continue;
            const bool major = r.type == SECONDARY || r.type == PRIMARY || r.type == TRUNK || r.type == INTERSTATE;
            const double spacing = major ? 700.0 : 220.0;
            const auto& g = r.geometry;
            double length = 0;
            for (size_t i = 0; i + 1 < g.size(); ++i) length += std::hypot(g[i + 1].x - g[i].x, g[i + 1].y - g[i].y);
            if (length < (major ? 80.0 : 40.0)) continue;
            // First anchor halfway along short roads, else every `spacing` from spacing/2.
            double next = length < spacing ? length * 0.5 : spacing * 0.5, along = 0;
            for (size_t i = 0; i + 1 < g.size(); ++i) {
                const double sx = g[i + 1].x - g[i].x, sy = g[i + 1].y - g[i].y, seg = std::hypot(sx, sy);
                if (seg < 1e-6) continue;
                while (next <= along + seg) {
                    const double t = (next - along) / seg;
                    RoadLabel l;
                    l.name = r.name; l.major = major ? 1 : 0;
                    l.x = (float)(g[i].x + sx * t); l.y = (float)(g[i].y + sy * t);
                    l.dx = (float)(sx / seg); l.dy = (float)(sy / seg);
                    const int cx = std::clamp((int)((l.x + w.radius) / kChunkMeters), 0, w.labelGrid - 1);
                    const int cy = std::clamp((int)((l.y + w.radius) / kChunkMeters), 0, w.labelGrid - 1);
                    w.labelCells[(size_t)cy * w.labelGrid + cx].push_back((int)w.roadLabels.size());
                    w.roadLabels.push_back(std::move(l));
                    next += spacing;
                }
                along += seg;
            }
        }
    }

    // ---- Paint roads into the land-cover texture for the far view.
    {
        const int ts = w.landTexSize;
        const float texel = 2.0f * w.radius / ts;
        auto plot = [&](int x, int y, Rgb c) {
            if (x < 0 || y < 0 || x >= ts || y >= ts) return;
            std::uint8_t* p = &w.landTex[((size_t)y * ts + x) * 4];
            p[0] = c.r; p[1] = c.g; p[2] = c.b;
        };
        for (const SimRoad& r : engine.GetRoads()) {
            if (r.type == SERVICE || r.type == PATH) continue;
            const RoadStyle st = RoadStyleFor(r.type);
            const int halfPx = std::max(0, (int)std::lround(st.halfWidth / texel) - 1);
            const auto& g = r.geometry;
            for (size_t i = 0; i + 1 < g.size(); ++i) {
                const float ax = ((float)g[i].x + w.radius) / texel, ay = ((float)g[i].y + w.radius) / texel;
                const float bx = ((float)g[i + 1].x + w.radius) / texel, by = ((float)g[i + 1].y + w.radius) / texel;
                const int steps = std::max(1, (int)std::ceil(std::max(std::abs(bx - ax), std::abs(by - ay))));
                for (int k = 0; k <= steps; ++k) {
                    const int x = (int)(ax + (bx - ax) * k / steps), y = (int)(ay + (by - ay) * k / steps);
                    for (int oy = -halfPx; oy <= halfPx; ++oy)
                        for (int ox = -halfPx; ox <= halfPx; ++ox) plot(x + ox, y + oy, st.color);
                }
            }
        }
    }
    return w;
}

} // namespace render
