#include "PhotoWorld.h"
#include "SimulationEngine.h"
#include "earcut.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

namespace render {
namespace {

constexpr float kPi = 3.14159265f;

inline std::uint32_t Hash(std::uint32_t a, std::uint32_t b = 0, std::uint32_t c = 0) {
    std::uint32_t h = a * 0x8da6b343u ^ b * 0xd8163841u ^ c * 0xcb1ab31fu ^ 0x7f4a7c15u;
    h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12; h *= 0x297a2d39u; h ^= h >> 15;
    return h;
}
inline float H01(std::uint32_t a, std::uint32_t b = 0, std::uint32_t c = 0) { return (Hash(a, b, c) >> 8) * (1.0f / 16777216.0f); }

struct P2 { float x, y; };
inline P2 operator+(P2 a, P2 b) { return { a.x + b.x, a.y + b.y }; }
inline P2 operator-(P2 a, P2 b) { return { a.x - b.x, a.y - b.y }; }
inline P2 operator*(P2 a, float k) { return { a.x * k, a.y * k }; }
inline float Dot(P2 a, P2 b) { return a.x * b.x + a.y * b.y; }
inline float Cross(P2 a, P2 b) { return a.x * b.y - a.y * b.x; }
inline float Len(P2 a) { return std::sqrt(a.x * a.x + a.y * a.y); }
inline P2 Norm(P2 a) { const float l = Len(a); return l > 1e-9f ? a * (1.0f / l) : P2{ 1, 0 }; }

struct V3 { float x, y, z; };
inline V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline V3 operator*(V3 a, float k) { return { a.x * k, a.y * k, a.z * k }; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
inline V3 Norm(V3 a) { const float l = std::sqrt(Dot(a, a)); return l > 1e-9f ? a * (1.0f / l) : V3{ 0, 0, 1 }; }

struct C3 { std::uint8_t r, g, b; };

float SignedArea(const std::vector<P2>& p) {
    double a = 0;
    for (size_t i = 0; i < p.size(); ++i) { const P2& u = p[i]; const P2& v = p[(i + 1) % p.size()]; a += (double)u.x * v.y - (double)v.x * u.y; }
    return (float)(a * 0.5);
}
bool Inside(const std::vector<P2>& poly, P2 p) {
    bool in = false;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const P2& a = poly[i]; const P2& b = poly[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) in = !in;
    }
    return in;
}
float DistToEdges(const std::vector<P2>& poly, P2 p) {
    float best = 1e30f;
    for (size_t i = 0; i < poly.size(); ++i) {
        const P2 a = poly[i], b = poly[(i + 1) % poly.size()], e = b - a;
        const float t = std::clamp(Dot(p - a, e) / std::max(1e-9f, Dot(e, e)), 0.0f, 1.0f);
        best = std::min(best, Len(p - (a + e * t)));
    }
    return best;
}
std::vector<P2> ConvexHull(std::vector<P2> p) {
    std::sort(p.begin(), p.end(), [](P2 a, P2 b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    if (p.size() < 3) return p;
    std::vector<P2> h(p.size() * 2);
    size_t k = 0;
    for (size_t i = 0; i < p.size(); ++i) { while (k >= 2 && Cross(h[k - 1] - h[k - 2], p[i] - h[k - 2]) <= 0) --k; h[k++] = p[i]; }
    for (size_t i = p.size() - 1, t = k + 1; i > 0; --i) { while (k >= t && Cross(h[k - 1] - h[k - 2], p[i - 1] - h[k - 2]) <= 0) --k; h[k++] = p[i - 1]; }
    h.resize(k - 1);
    return h;
}
// Minimum-area rectangle round the outline: centre, unit long axis, half lengths along it and across.
struct Obb { P2 c{ 0, 0 }, axis{ 1, 0 }; float hl = 0, hs = 0; };
Obb MinAreaRect(const std::vector<P2>& pts) {
    const std::vector<P2> h = ConvexHull(pts);
    Obb best; float bestArea = 1e30f;
    for (size_t i = 0; i < h.size(); ++i) {
        const P2 e = Norm(h[(i + 1) % h.size()] - h[i]), n{ -e.y, e.x };
        float a0 = 1e30f, a1 = -1e30f, b0 = 1e30f, b1 = -1e30f;
        for (const P2& p : h) { const float a = Dot(p, e), b = Dot(p, n); a0 = std::min(a0, a); a1 = std::max(a1, a); b0 = std::min(b0, b); b1 = std::max(b1, b); }
        const float area = (a1 - a0) * (b1 - b0);
        if (area < bestArea) {
            bestArea = area;
            const float ca = (a0 + a1) * 0.5f, cb = (b0 + b1) * 0.5f;
            best.c = e * ca + n * cb;
            if (a1 - a0 >= b1 - b0) { best.axis = e; best.hl = (a1 - a0) * 0.5f; best.hs = (b1 - b0) * 0.5f; }
            else { best.axis = n; best.hl = (b1 - b0) * 0.5f; best.hs = (a1 - a0) * 0.5f; }
        }
    }
    return best;
}
// Keeps the part of the polygon where A x + B y + C <= 0.
std::vector<P2> ClipHalf(const std::vector<P2>& poly, float A, float B, float C) {
    std::vector<P2> out;
    for (size_t i = 0; i < poly.size(); ++i) {
        const P2 p = poly[i], q = poly[(i + 1) % poly.size()];
        const float dp = A * p.x + B * p.y + C, dq = A * q.x + B * q.y + C;
        if (dp <= 0) out.push_back(p);
        if ((dp < 0 && dq > 0) || (dp > 0 && dq < 0)) { const float t = dp / (dp - dq); out.push_back(p + (q - p) * t); }
    }
    return out;
}
// Outline pushed out by d (mitred, mitres limited to 2 d); counter-clockwise input.
std::vector<P2> Offset(const std::vector<P2>& p, float d) {
    std::vector<P2> out(p.size());
    for (size_t i = 0; i < p.size(); ++i) {
        const P2 a = p[(i + p.size() - 1) % p.size()], b = p[i], c = p[(i + 1) % p.size()];
        const P2 e0 = Norm(b - a), e1 = Norm(c - b);
        const P2 n0{ e0.y, -e0.x }, n1{ e1.y, -e1.x };
        P2 m = Norm(n0 + n1);
        const float cosHalf = std::max(0.5f, Dot(m, n1));
        out[i] = b + m * (d / cosHalf);
    }
    return out;
}

std::vector<std::uint32_t> Triangulate(const std::vector<std::vector<P2>>& rings) {
    using EP = std::array<double, 2>;
    std::vector<std::vector<EP>> r(rings.size());
    for (size_t k = 0; k < rings.size(); ++k) for (const P2& p : rings[k]) r[k].push_back({ p.x, p.y });
    return mapbox::earcut<std::uint32_t>(r);
}

// ---------------------------------------------------------------------------------------------------- mesh helpers

struct Paint {
    float mat = 0, id = -1, p[4] = { 0, 0, 0, 0 };
    C3 tint{ 255, 255, 255 };
    std::uint8_t mode = PMODE_PLAIN;
};
inline std::uint32_t Add(PhotoMesh& m, const Paint& s, V3 p, V3 n, float u, float v) {
    m.vertices.push_back({ p.x, p.y, p.z, n.x, n.y, n.z, u, v, s.mat, s.id, s.p[0], s.p[1], s.p[2], s.p[3], s.tint.r, s.tint.g, s.tint.b, s.mode });
    return (std::uint32_t)m.vertices.size() - 1;
}
inline void Quad(PhotoMesh& m, std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) { m.indices.insert(m.indices.end(), { a, b, c, a, c, d }); }
// A flat quad from corner o along ex and ey (any lengths); u, v in metres along them.
void AddRect(PhotoMesh& m, const Paint& s, V3 o, V3 ex, V3 ey, float u0 = 0, float v0 = 0) {
    const V3 n = Norm(Cross(ex, ey));
    const float lu = std::sqrt(Dot(ex, ex)), lv = std::sqrt(Dot(ey, ey));
    const std::uint32_t a = Add(m, s, o, n, u0, v0), b = Add(m, s, o + ex, n, u0 + lu, v0);
    const std::uint32_t c = Add(m, s, o + ex + ey, n, u0 + lu, v0 + lv), d = Add(m, s, o + ey, n, u0, v0 + lv);
    Quad(m, a, b, c, d);
}
// A box centred at c with unit axes ax, ay, az and half sizes; all six faces.
void AddBox(PhotoMesh& m, const Paint& s, V3 c, V3 ax, V3 ay, V3 az, float hx, float hy, float hz, bool bottom = false) {
    const V3 X = ax * hx, Y = ay * hy, Z = az * hz;
    AddRect(m, s, c - X - Y - Z, X * 2, Z * 2);            // -y face
    AddRect(m, s, c + X + Y - Z, X * -2, Z * 2);           // +y
    AddRect(m, s, c + X - Y - Z, Y * 2, Z * 2);            // +x
    AddRect(m, s, c - X + Y - Z, Y * -2, Z * 2);           // -x
    AddRect(m, s, c - X - Y + Z, X * 2, Y * 2);            // top
    if (bottom) AddRect(m, s, c - X + Y - Z, X * 2, Y * -2);
}
// Upright box on the ground, rotated to axis (dx, dy).
void AddUprightBox(PhotoMesh& m, const Paint& s, P2 c, P2 axis, float hx, float hy, float z0, float z1) {
    const V3 ax{ axis.x, axis.y, 0 }, ay{ -axis.y, axis.x, 0 };
    AddBox(m, s, { c.x, c.y, (z0 + z1) * 0.5f }, ax, ay, { 0, 0, 1 }, hx, hy, (z1 - z0) * 0.5f);
}
// Tapered cylinder from base along dir, radii r0 -> r1, optional cone tip of height tip. u round (m), v along (m).
void AddCylinder(PhotoMesh& m, const Paint& s, V3 base, V3 dir, float length, float r0, float r1, int sides, float tip = 0) {
    dir = Norm(dir);
    const V3 helper = std::abs(dir.z) < 0.9f ? V3{ 0, 0, 1 } : V3{ 1, 0, 0 };
    const V3 a = Norm(Cross(dir, helper)), b = Cross(dir, a);
    const std::uint32_t first = (std::uint32_t)m.vertices.size();
    for (int i = 0; i <= sides; ++i) {
        const float ang = 2 * kPi * i / sides, ca = std::cos(ang), sa = std::sin(ang);
        const V3 n = a * ca + b * sa;
        Add(m, s, base + n * r0, n, r0 * ang, 0);
        Add(m, s, base + dir * length + n * r1, n, r0 * ang, length);
    }
    for (int i = 0; i < sides; ++i) { const std::uint32_t k = first + 2 * i; Quad(m, k, k + 2, k + 3, k + 1); }
    if (tip > 0) {
        const V3 apex = base + dir * (length + tip);
        for (int i = 0; i < sides; ++i) {
            const float a0 = 2 * kPi * i / sides, a1 = 2 * kPi * (i + 1) / sides;
            const V3 p0 = base + dir * length + (a * std::cos(a0) + b * std::sin(a0)) * r1, p1 = base + dir * length + (a * std::cos(a1) + b * std::sin(a1)) * r1;
            const V3 n = Norm(Cross(p1 - p0, apex - p0));
            const std::uint32_t i0 = Add(m, s, p0, n, 0, 0), i1 = Add(m, s, p1, n, r1, 0), i2 = Add(m, s, apex, n, r1 * 0.5f, tip);
            m.indices.insert(m.indices.end(), { i0, i1, i2 });
        }
    }
}

// ---------------------------------------------------------------------------------------------------- styles

// What a neighbourhood's houses look like: picked from a hash of a warped ~320 m cell, so nearby houses match and
// boundaries wander instead of following straight lines.
struct Style {
    int wallMat = PM_SIDING;
    C3 walls[4]{};
    int roofMat = PM_SHINGLES;
    C3 roof{ 80, 80, 82 };
    bool hip = false, shutters = false;
    float pitchDeg = 30;
    int floors = 2;
    int aptMat = PM_BRICK, comMat = PM_STUCCO;
    C3 aptTint{ 255, 255, 255 }, comTint{ 255, 255, 255 };
};

Style StyleAt(float x, float y) {
    const float wx = x + 85 * std::sin(y * 0.0061f) + 40 * std::sin(y * 0.017f + 1.3f);
    const float wy = y + 85 * std::sin(x * 0.0057f + 0.7f) + 40 * std::sin(x * 0.019f);
    const std::uint32_t h = Hash((std::uint32_t)(int)std::floor(wx / 320.0f), (std::uint32_t)(int)std::floor(wy / 320.0f), 77);
    static const C3 siding[6][4] = {
        { { 245, 243, 235 }, { 238, 232, 214 }, { 228, 224, 210 }, { 250, 248, 244 } },
        { { 176, 190, 200 }, { 150, 166, 178 }, { 196, 204, 208 }, { 170, 180, 186 } },
        { { 180, 190, 160 }, { 160, 172, 140 }, { 196, 200, 176 }, { 150, 160, 132 } },
        { { 226, 208, 160 }, { 214, 196, 150 }, { 236, 222, 180 }, { 200, 182, 140 } },
        { { 160, 160, 158 }, { 130, 132, 134 }, { 186, 186, 182 }, { 110, 112, 116 } },
        { { 170, 110, 90 }, { 150, 100, 80 }, { 190, 150, 120 }, { 130, 90, 70 } } };
    static const C3 brick[4] = { { 255, 250, 245 }, { 240, 230, 220 }, { 255, 238, 228 }, { 225, 220, 215 } };
    static const C3 stucco[5] = { { 240, 226, 200 }, { 232, 214, 186 }, { 246, 240, 228 }, { 226, 196, 170 }, { 236, 220, 196 } };
    static const C3 roofs[6] = { { 82, 82, 84 }, { 118, 104, 88 }, { 110, 116, 124 }, { 96, 74, 60 }, { 60, 60, 62 }, { 88, 104, 86 } };
    Style s;
    const float r = H01(h, 1);
    if (r < 0.5f) {
        s.wallMat = PM_SIDING;
        const int fam = (int)(H01(h, 2) * 6) % 6;
        for (int i = 0; i < 4; ++i) s.walls[i] = siding[fam][i];
    } else if (r < 0.8f) {
        s.wallMat = PM_BRICK;
        for (int i = 0; i < 4; ++i) s.walls[i] = brick[i];
    } else {
        s.wallMat = PM_STUCCO;
        for (int i = 0; i < 4; ++i) s.walls[i] = stucco[(i + (int)(H01(h, 3) * 5)) % 5];
    }
    const float rr = H01(h, 4);
    s.roof = roofs[rr < 0.35f ? 0 : rr < 0.55f ? 1 : rr < 0.72f ? 2 : rr < 0.85f ? 3 : rr < 0.96f ? 4 : 5];
    if (s.wallMat == PM_STUCCO && H01(h, 5) < 0.5f) { s.roofMat = PM_CLAY_TILE; s.roof = { 255, 245, 235 }; }
    s.hip = H01(h, 6) < 0.35f;
    s.pitchDeg = 24 + 14 * H01(h, 7);
    s.floors = H01(h, 8) < 0.35f ? 1 : 2;
    s.shutters = s.wallMat != PM_STUCCO && H01(h, 9) < 0.45f;
    const float a = H01(h, 10);
    s.aptMat = a < 0.55f ? PM_BRICK : a < 0.8f ? PM_STUCCO : PM_PANEL;
    s.aptTint = s.aptMat == PM_BRICK ? brick[Hash(h, 11) % 4] : stucco[Hash(h, 12) % 5];
    const float c = H01(h, 13);
    s.comMat = c < 0.35f ? PM_BRICK : c < 0.7f ? PM_STUCCO : PM_PANEL;
    s.comTint = s.comMat == PM_BRICK ? brick[Hash(h, 14) % 4] : stucco[Hash(h, 15) % 5];
    return s;
}

enum WindowStyle { WIN_HOUSE = 0, WIN_APARTMENT, WIN_SHOP, WIN_INDUSTRIAL, WIN_CIVIC, WIN_NONE };

// Everything about one building's look and shape that both the static mesh and its barricades need.
struct Shape {
    std::vector<P2> pts;          // Counter-clockwise outline
    float ground = 0;             // Ground level at the walls (base + 0.5)
    float base = 0;
    int wallMat = PM_SIDING; C3 wallTint{ 255, 255, 255 };
    int roofMat = PM_ROOF_FLAT; C3 roofTint{ 255, 255, 255 };
    int win = WIN_NONE; bool shutters = false;
    float floorH = 3.0f, bayW = 3.0f;
    int floors = 1;
    float eave = 0;               // Wall height above ground where the roof starts
    float top = 0;                // Flat roofs: roof height above ground
    bool pitched = false, parapet = false;
    struct Plane { float a, b, c; float Z(P2 p) const { return a * p.x + b * p.y + c; } };
    std::vector<Plane> planes;    // Pitched: the roof is the lowest of these (absolute z)
    Obb obb;
    int doorEdge = -1; float doorU = 0;
    float RoofZ(P2 p) const {
        float z = 1e30f;
        for (const Plane& pl : planes) z = std::min(z, pl.Z(p));
        return z;
    }
};

Shape MakeShape(const PhotoSource& src, int bi) {
    const PhotoSource::Building& b = src.buildings[bi];
    Shape s;
    s.pts.resize(b.count);
    for (std::uint32_t i = 0; i < b.count; ++i) s.pts[i] = { src.points[(b.first + i) * 2], src.points[(b.first + i) * 2 + 1] };
    // Floor level: the highest ground along the walls (sampled every 2 m), so on a slope the uphill walls aren't
    // buried; downhill the walls stand on an exposed foundation down to the base (the shader's concrete band).
    s.base = b.base;
    float high = b.base + 0.5f;
    for (std::uint32_t i = 0; i < b.count; ++i) {
        const P2 p = s.pts[i], q = s.pts[(i + 1) % b.count], d = q - p;
        const int n = std::max(1, (int)(Len(d) / 2.0f));
        for (int k = 0; k < n; ++k) { const P2 r = p + d * ((float)k / n); high = std::max(high, src.meshes->height.At(r.x, r.y)); }
    }
    high = std::max(high, src.meshes->height.At(b.cx, b.cy));
    s.ground = std::min(high + 0.1f, b.base + 6.0f);   // Cap: a cliff-side footprint keeps a sane foundation
    const Style st = StyleAt(b.cx, b.cy);
    const std::uint32_t h = Hash(bi, 99);
    const BuildingType type = (BuildingType)b.type;
    const float height = b.height;
    switch (type) {
    case SINGLE_FAMILY:
        s.wallMat = st.wallMat; s.wallTint = st.walls[h % 4]; s.win = WIN_HOUSE; s.shutters = st.shutters; s.floorH = 2.9f; s.bayW = 3.0f;
        s.floors = b.explicitHeight ? std::clamp((int)std::lround((height - 2.0f) / 2.9f), 1, 3) : (b.area > 260 ? 2 : st.floors);
        break;
    case APARTMENT:
        s.wallMat = st.aptMat; s.wallTint = st.aptTint; s.win = WIN_APARTMENT; s.floorH = 3.0f; s.bayW = 3.3f;
        s.floors = std::clamp((int)std::floor((height - 0.5f) / 3.0f), 1, 40);
        break;
    case COMMERCIAL:
        s.wallMat = st.comMat; s.wallTint = st.comTint; s.win = WIN_SHOP; s.floorH = 3.6f; s.bayW = 3.0f;
        s.floors = std::clamp((int)std::floor(height / 3.6f), 1, 40);
        break;
    case INDUSTRIAL:
        s.wallMat = H01(h, 1) < 0.6f ? PM_METAL : PM_PANEL; s.wallTint = s.wallMat == PM_METAL ? C3{ 220, 225, 230 } : C3{ 235, 232, 225 };
        s.win = WIN_INDUSTRIAL; s.floorH = 4.5f; s.bayW = 6.0f;
        s.floors = std::clamp((int)std::floor(height / 4.5f), 1, 20);
        break;
    case SCHOOL: case GOVERNMENT:
        s.wallMat = PM_BRICK; s.wallTint = { 250, 240, 230 }; s.win = WIN_CIVIC; s.floorH = 3.6f; s.bayW = 3.6f;
        s.floors = std::clamp((int)std::floor(height / 3.6f), 1, 30);
        break;
    case OUTBUILDING:
        s.wallMat = H01(h, 2) < 0.6f ? st.wallMat : PM_METAL; s.wallTint = s.wallMat == PM_METAL ? C3{ 200, 205, 210 } : st.walls[h % 4];
        s.win = WIN_NONE; s.floorH = 2.6f; s.floors = 1;
        break;
    default:
        s.wallMat = st.comMat; s.wallTint = st.comTint; s.win = WIN_APARTMENT; s.floorH = 3.0f; s.bayW = 3.3f;
        s.floors = std::clamp((int)std::floor(height / 3.0f), 1, 40);
        break;
    }
    // Pitched roofs: houses, sheds and garages, terraced houses and small shops; anything else is flat with a parapet.
    const bool small = b.area < 900;
    s.pitched = b.count <= 48 && small && (type == SINGLE_FAMILY || type == OUTBUILDING || (type == APARTMENT && b.area < 350 && s.floors <= 3)
                                           || (type == COMMERCIAL && b.area < 220 && H01(h, 3) < 0.5f));
    if (s.pitched) {
        s.obb = MinAreaRect(s.pts);
        if (s.obb.hs < 1.5f) s.pitched = false;
    }
    if (s.pitched) {
        s.eave = type == OUTBUILDING ? 2.6f : s.floors * s.floorH + 0.3f;
        if (b.explicitHeight) s.eave = std::max(2.4f, std::min(s.eave, height - 1.5f));
        float t = std::tan(st.pitchDeg * kPi / 180.0f);
        t = std::min(t, (type == OUTBUILDING ? 2.0f : 4.5f) / s.obb.hs);
        const P2 L = s.obb.axis, S{ -L.y, L.x }, c = s.obb.c;
        const float z0 = s.ground + s.eave;
        // z = z0 + t (hs - s), with s the signed distance across the ridge (and along it for hips).
        auto plane = [&](P2 dir, float half) { return Shape::Plane{ -t * dir.x, -t * dir.y, z0 + t * (half + Dot(c, dir)) }; };
        s.planes.push_back(plane(S, s.obb.hs));
        s.planes.push_back(plane(S * -1.0f, s.obb.hs));
        const bool hip = type == OUTBUILDING ? false : (type == SINGLE_FAMILY ? st.hip : H01(h, 4) < 0.3f);
        if (hip && s.obb.hl > s.obb.hs * 1.15f) { s.planes.push_back(plane(L, s.obb.hl)); s.planes.push_back(plane(L * -1.0f, s.obb.hl)); }
        s.roofMat = st.roofMat; s.roofTint = st.roof;
        if (type != SINGLE_FAMILY && type != OUTBUILDING) { s.roofMat = PM_SHINGLES; s.roofTint = { 90, 90, 92 }; }
        if (type == OUTBUILDING && s.wallMat == PM_METAL) { s.roofMat = PM_METAL; s.roofTint = { 190, 195, 200 }; }
    } else {
        s.top = std::max(2.5f, height);
        s.eave = s.top;
        s.parapet = type != OUTBUILDING && type != SINGLE_FAMILY;
        s.roofMat = PM_ROOF_FLAT; s.roofTint = { 255, 255, 255 };
    }
    if (s.win != WIN_NONE) s.floors = std::max(1, std::min(s.floors, (int)std::floor((s.eave - 0.3f) / s.floorH + 0.25f)));
    // Front door: on the edge nearest the building's door point.
    if (b.hasDoor) {
        float best = 1e30f;
        for (size_t i = 0; i < s.pts.size(); ++i) {
            const P2 p = s.pts[i], q = s.pts[(i + 1) % s.pts.size()], e = q - p;
            const float l2 = Dot(e, e);
            if (l2 < 4.0f) continue;
            const float t = std::clamp(Dot(P2{ b.doorX, b.doorY } - p, e) / l2, 0.0f, 1.0f);
            const float d = Len(p + e * t - P2{ b.doorX, b.doorY });
            if (d < best) { best = d; s.doorEdge = (int)i; s.doorU = t * std::sqrt(l2); }
        }
    }
    return s;
}

// Window bays along one wall: whole bays centred on it, or on the door's wall lined up so the door is between two.
void Bays(const Shape& s, int edge, float len, float& u0, int& n) {
    const float margin = 0.5f;
    n = (int)std::floor((len - 2 * margin) / s.bayW);
    u0 = (len - n * s.bayW) * 0.5f;
    if (edge == s.doorEdge && n > 0) {
        const float du = std::clamp(s.doorU, 1.0f, len - 1.0f);
        u0 = margin + std::fmod(std::fmod(du - margin, s.bayW) + s.bayW, s.bayW);
        n = (int)std::floor((len - margin - u0) / s.bayW);
    }
    n = std::clamp(n, 0, 63);
}

// Window openings in metres, for the shader's windows and the boards nailed over them (keep in step with
// photo_mesh.frag's WindowRect).
void WindowRect(int style, int floor, float bayW, float floorH, float& halfW, float& sill, float& head) {
    switch (style) {
    case WIN_HOUSE: halfW = 0.5f; sill = 0.9f; head = 2.2f; break;
    case WIN_APARTMENT: halfW = 0.75f; sill = 0.9f; head = 2.3f; break;
    case WIN_SHOP: if (floor == 0) { halfW = bayW * 0.5f - 0.12f; sill = 0.45f; head = 3.0f; } else { halfW = bayW * 0.5f - 0.35f; sill = 1.0f; head = 2.8f; } break;
    case WIN_INDUSTRIAL: halfW = bayW * 0.5f - 0.6f; sill = floorH - 1.7f; head = floorH - 0.5f; break;
    case WIN_CIVIC: halfW = 0.8f; sill = 0.9f; head = 2.9f; break;
    default: halfW = 0; sill = head = 0; break;
    }
}

C3 DoorColor(std::uint32_t h) {
    static const C3 c[] = { { 120, 35, 30 }, { 40, 70, 45 }, { 35, 50, 90 }, { 95, 60, 35 }, { 230, 228, 220 }, { 30, 30, 32 }, { 150, 110, 60 } };
    return c[h % 7];
}

void AddBuilding(PhotoMesh& m, const PhotoSource& src, int bi) {
    const Shape s = MakeShape(src, bi);
    const std::vector<P2>& pts = s.pts;
    const PhotoSource::Building& b = src.buildings[bi];
    const float id = (float)bi;
    const float wallTop = s.pitched ? 0 : s.ground + s.top + (s.parapet ? 0.8f : 0.0f);
    const float vBase = s.base - s.ground;   // Wall v (metres above ground) at the foot

    for (size_t i = 0; i < pts.size(); ++i) {
        const P2 p = pts[i], q = pts[(i + 1) % pts.size()];
        const P2 e = q - p;
        const float len = Len(e);
        if (len < 1e-3f) continue;
        const P2 dir = e * (1.0f / len), nrm{ dir.y, -dir.x };
        Paint w;
        w.mat = (float)s.wallMat; w.id = id; w.tint = s.wallTint; w.mode = PMODE_WALL;
        if (s.win != WIN_NONE) {
            float u0; int n;
            Bays(s, (int)i, len, u0, n);
            w.p[0] = (float)(n + 64 * s.floors); w.p[1] = u0; w.p[2] = s.bayW;
            w.p[3] = (float)(s.win + (s.shutters ? 8 : 0) + 16 * (int)std::lround(s.floorH * 10));
        }
        // Split the wall where the roof above it changes plane, so each piece's top is a straight line.
        std::vector<float> ts{ 0.0f, 1.0f };
        if (s.pitched)
            for (size_t a = 0; a < s.planes.size(); ++a)
                for (size_t c = a + 1; c < s.planes.size(); ++c) {
                    const float da = s.planes[a].Z(p) - s.planes[c].Z(p), db = s.planes[a].Z(q) - s.planes[c].Z(q);
                    if ((da < 0) != (db < 0) && std::abs(da - db) > 1e-6f) { const float t = da / (da - db); if (t > 1e-4f && t < 1 - 1e-4f) ts.push_back(t); }
                }
        std::sort(ts.begin(), ts.end());
        for (size_t k = 0; k + 1 < ts.size(); ++k) {
            const P2 a = p + e * ts[k], c = p + e * ts[k + 1];
            const float za = s.pitched ? s.RoofZ(a) : wallTop, zc = s.pitched ? s.RoofZ(c) : wallTop;
            const V3 n{ nrm.x, nrm.y, 0 };
            const float ua = ts[k] * len, uc = ts[k + 1] * len;
            const std::uint32_t v0 = Add(m, w, { a.x, a.y, s.base }, n, ua, vBase), v1 = Add(m, w, { c.x, c.y, s.base }, n, uc, vBase);
            const std::uint32_t v2 = Add(m, w, { c.x, c.y, zc }, n, uc, zc - s.ground), v3 = Add(m, w, { a.x, a.y, za }, n, ua, za - s.ground);
            Quad(m, v0, v1, v2, v3);
        }
        if (s.parapet) {   // Inner face and cap of the parapet
            const float zt = wallTop, zr = s.ground + s.top;
            const P2 in = nrm * -0.25f;
            Paint pw = w; pw.mode = PMODE_PLAIN;
            const V3 ni{ -nrm.x, -nrm.y, 0 };
            const std::uint32_t a0 = Add(m, pw, { p.x + in.x, p.y + in.y, zr }, ni, 0, 0), a1 = Add(m, pw, { q.x + in.x, q.y + in.y, zr }, ni, len, 0);
            const std::uint32_t a2 = Add(m, pw, { q.x + in.x, q.y + in.y, zt }, ni, len, zt - zr), a3 = Add(m, pw, { p.x + in.x, p.y + in.y, zt }, ni, 0, zt - zr);
            Quad(m, a0, a1, a2, a3);
            Paint cap; cap.mat = PM_CONCRETE; cap.id = id; cap.tint = { 200, 198, 194 };
            const std::uint32_t c0 = Add(m, cap, { p.x, p.y, zt }, { 0, 0, 1 }, 0, 0), c1 = Add(m, cap, { q.x, q.y, zt }, { 0, 0, 1 }, len, 0);
            const std::uint32_t c2 = Add(m, cap, { q.x + in.x, q.y + in.y, zt }, { 0, 0, 1 }, len, 0.25f), c3 = Add(m, cap, { p.x + in.x, p.y + in.y, zt }, { 0, 0, 1 }, 0, 0.25f);
            Quad(m, c0, c1, c2, c3);
        }
        if ((int)i == s.doorEdge) {   // Door and frame, slightly proud of the wall
            const float du = std::clamp(s.doorU, 0.8f, len - 0.8f);
            const P2 c = p + dir * du;
            const bool shop = s.win == WIN_SHOP;
            const float halfW = shop ? 0.9f : (s.win == WIN_INDUSTRIAL ? 1.6f : 0.5f), h = shop ? 2.4f : (s.win == WIN_INDUSTRIAL ? 3.6f : 2.1f);
            auto door = [&](float hw, float hh, float out, C3 col, int mat) {
                Paint d; d.mat = (float)mat; d.id = id; d.tint = col;
                const V3 o{ c.x - dir.x * hw + nrm.x * out, c.y - dir.y * hw + nrm.y * out, s.ground - 0.3f };
                AddRect(m, d, o, { dir.x * hw * 2, dir.y * hw * 2, 0 }, { 0, 0, hh + 0.3f });
            };
            door(halfW + 0.1f, h + 0.1f, 0.04f, { 236, 234, 226 }, PM_PAINT);
            if (shop) door(halfW, h, 0.07f, { 50, 62, 72 }, PM_PAINT);
            else if (s.win == WIN_INDUSTRIAL) door(halfW, h, 0.07f, { 190, 195, 200 }, PM_METAL);
            else door(halfW, h, 0.07f, DoorColor(Hash(bi, 5)), PM_PAINT);
            if (!shop && s.win != WIN_INDUSTRIAL) {   // A step in front of the door
                Paint st; st.mat = PM_CONCRETE; st.id = id; st.tint = { 210, 208, 204 };
                // Down to the ground in front: a landing, then 18 cm risers on 28 cm treads (one step on level ground).
                const P2 front = c + nrm * 0.8f;
                const float foot = std::min(s.ground, src.meshes->height.At(front.x, front.y));
                const int risers = std::clamp((int)std::ceil((s.ground + 0.18f - foot) / 0.18f), 1, 12);
                AddUprightBox(m, st, c + nrm * 0.45f, dir, halfW + 0.3f, 0.4f, foot - 0.3f, s.ground + 0.18f);
                for (int k = 1; k < risers; ++k)
                    AddUprightBox(m, st, c + nrm * (0.85f + 0.28f * (k - 0.5f)), dir, halfW + 0.2f, 0.14f, foot - 0.3f, s.ground + 0.18f - 0.18f * k);
            }
        }
    }

    // ---- Roof
    Paint roof; roof.mat = (float)s.roofMat; roof.id = id; roof.tint = s.roofTint;
    if (s.pitched) {
        // Eaves overhang the walls a little: the roof is fitted to the outline pushed out by 0.35 m.
        std::vector<P2> outline = Offset(pts, 0.35f);
        const float a0 = SignedArea(pts), a1 = SignedArea(outline);
        if (!(a1 > a0 && a1 < a0 * 1.8f + 20.0f)) outline = pts;
        for (size_t i = 0; i < s.planes.size(); ++i) {
            std::vector<P2> region = outline;
            for (size_t j = 0; j < s.planes.size() && region.size() >= 3; ++j) {
                if (j == i) continue;
                const Shape::Plane& A = s.planes[i]; const Shape::Plane& B = s.planes[j];
                region = ClipHalf(region, A.a - B.a, A.b - B.b, A.c - B.c);
            }
            if (region.size() < 3 || std::abs(SignedArea(region)) < 0.05f) continue;
            const Shape::Plane& pl = s.planes[i];
            const float g = std::sqrt(pl.a * pl.a + pl.b * pl.b);
            const V3 n = Norm(V3{ -pl.a, -pl.b, 1 });
            const P2 up = g > 1e-6f ? P2{ pl.a / g, pl.b / g } : P2{ 0, 1 }, across{ -up.y, up.x };
            const float slope = std::sqrt(1 + g * g);
            const std::vector<std::uint32_t> tri = Triangulate({ region });
            const std::uint32_t v0 = (std::uint32_t)m.vertices.size();
            for (const P2& r : region) Add(m, roof, { r.x, r.y, pl.Z(r) }, n, Dot(r, across), Dot(r, up) * slope);
            for (std::uint32_t k : tri) m.indices.push_back(v0 + k);
        }
        // Fascia under the overhang's edge
        Paint fascia; fascia.mat = PM_PAINT; fascia.id = id; fascia.tint = { 238, 236, 230 };
        for (size_t i = 0; i < outline.size(); ++i) {
            const P2 p = outline[i], q = outline[(i + 1) % outline.size()];
            const float zp = s.RoofZ(p), zq = s.RoofZ(q), len = Len(q - p);
            const P2 nn = Norm(P2{ (q - p).y, -(q - p).x });
            const V3 n{ nn.x, nn.y, 0 };
            const std::uint32_t f0 = Add(m, fascia, { p.x, p.y, zp - 0.2f }, n, 0, 0), f1 = Add(m, fascia, { q.x, q.y, zq - 0.2f }, n, len, 0);
            const std::uint32_t f2 = Add(m, fascia, { q.x, q.y, zq }, n, len, 0.2f), f3 = Add(m, fascia, { p.x, p.y, zp }, n, 0, 0.2f);
            Quad(m, f0, f1, f2, f3);
        }
        // Chimney on about half the houses
        if ((BuildingType)b.type == SINGLE_FAMILY && H01(bi, 6) < 0.5f) {
            const P2 c = s.obb.c + s.obb.axis * (s.obb.hl * 0.55f * (H01(bi, 7) < 0.5f ? -1.0f : 1.0f));
            if (Inside(pts, c) && DistToEdges(pts, c) > 0.7f) {
                float zmax = -1e30f, zmin = 1e30f;
                for (int k = 0; k < 4; ++k) { const P2 q = c + P2{ (k & 1) ? 0.45f : -0.45f, (k & 2) ? 0.45f : -0.45f }; zmax = std::max(zmax, s.RoofZ(q)); zmin = std::min(zmin, s.RoofZ(q)); }
                Paint ch; ch.mat = PM_BRICK; ch.id = id; ch.tint = { 245, 235, 225 };
                AddUprightBox(m, ch, c, s.obb.axis, 0.4f, 0.35f, zmin - 0.5f, zmax + 0.9f);
                Paint capP; capP.mat = PM_CONCRETE; capP.id = id; capP.tint = { 160, 158, 155 };
                AddUprightBox(m, capP, c, s.obb.axis, 0.46f, 0.41f, zmax + 0.9f, zmax + 1.0f);
            }
        }
    } else {
        const float zr = s.ground + s.top;
        const std::vector<std::uint32_t> tri = Triangulate({ pts });
        const std::uint32_t v0 = (std::uint32_t)m.vertices.size();
        for (const P2& r : pts) Add(m, roof, { r.x, r.y, zr }, { 0, 0, 1 }, r.x, r.y);
        for (std::uint32_t k : tri) m.indices.push_back(v0 + k);
        // Rooftop plant on big flat roofs
        if (b.area > 300 && s.parapet) {
            const int units = std::min(5, 1 + (int)(b.area / 900));
            float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
            for (const P2& p : pts) { minX = std::min(minX, p.x); maxX = std::max(maxX, p.x); minY = std::min(minY, p.y); maxY = std::max(maxY, p.y); }
            const Obb o = MinAreaRect(pts);
            Paint hv; hv.mat = PM_METAL; hv.id = id; hv.tint = { 200, 202, 205 };
            int placed = 0;
            for (int tries = 0; tries < 40 && placed < units; ++tries) {
                const P2 c{ minX + (maxX - minX) * H01(bi, 20 + tries), minY + (maxY - minY) * H01(bi, 60 + tries) };
                if (!Inside(pts, c) || DistToEdges(pts, c) < 3.5f) continue;
                const float hx = 0.8f + 1.2f * H01(bi, 100 + tries), hy = 0.6f + 0.8f * H01(bi, 140 + tries);
                AddUprightBox(m, hv, c, o.axis, hx, hy, zr, zr + 1.0f + 0.8f * H01(bi, 180 + tries));
                ++placed;
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------------- roads

bool IsUrbanCell(std::uint8_t l) { const int t = l & 15; return t == T_RESIDENTIAL || t == T_COMMERCIAL || t == URBAN || t == T_INDUSTRIAL || (l & 0x20); }

void AddRoadSegment(PhotoMesh& m, const PhotoSource& src, int ri, int k) {
    const PhotoSource::Road& road = src.roads[ri];
    const PhotoSource::RoadPoint& A = src.roadPoints[road.first + k];
    const PhotoSource::RoadPoint& B = src.roadPoints[road.first + k + 1];
    const HeightField& hf = src.meshes->height;
    const P2 a{ A.x, A.y }, bpt{ B.x, B.y }, d = bpt - a;
    const float len = Len(d);
    if (len < 1e-3f) return;
    const P2 dir = d * (1.0f / len), left{ -dir.y, dir.x };
    const RoadType type = (RoadType)road.type;
    const float half = RoadHalfWidth(type), lift = RoadLift(type);
    const bool path = type == PATH;
    const bool sidewalks = road.walk > 0;
    auto past = [&](float along) { return std::min(along - A.prevMouth, B.nextMouth - along); };

    Paint rp;
    if (path) {
        const bool urban = IsUrbanCell(src.LandAt(A.x, A.y));
        rp.mat = urban ? PM_CONCRETE : PM_GRAVEL;
        rp.tint = urban ? C3{ 235, 232, 228 } : C3{ 235, 225, 210 };
        rp.mode = PMODE_PLAIN;
    } else {
        rp.mat = PM_ASPHALT; rp.mode = PMODE_ROAD;
        rp.tint = { (std::uint8_t)type, (std::uint8_t)(sidewalks ? 1 : 0), (std::uint8_t)(type == SERVICE ? 1 : 0) };
        rp.p[2] = half * 2;
    }
    const int pieces = std::max(1, (int)std::ceil(len / 6.0f));
    const std::uint32_t first = (std::uint32_t)m.vertices.size();
    for (int i = 0; i <= pieces; ++i) {
        const float t = (float)i / pieces;
        const P2 c = a + d * t;
        const float along = A.along + len * t;
        for (int side = 0; side < 2; ++side) {
            const P2 pnt = c + left * (side == 0 ? half : -half);
            Paint vp = rp;
            if (!path) { vp.p[0] = side == 0 ? 0.0f : half * 2; vp.p[1] = along; vp.p[3] = past(along); }
            const float u = path ? (side == 0 ? 0.0f : half * 2) : pnt.x, v = path ? along : pnt.y;
            Add(m, vp, { pnt.x, pnt.y, hf.At(pnt.x, pnt.y) + lift }, { 0, 0, 1 }, u, v);
        }
    }
    for (int i = 0; i < pieces; ++i) { const std::uint32_t q = first + 2 * i; Quad(m, q, q + 1, q + 3, q + 2); }

    // Joint at the far end: a disc a little lower than the ribbons, filling the wedge gaps at bends and road ends.
    {
        Paint jp = rp;
        jp.p[0] = -1; jp.p[1] = B.along; jp.p[3] = -1;
        const float z = hf.At(B.x, B.y) + lift - 0.02f;
        const int seg = 12;
        const std::uint32_t c0 = Add(m, jp, { B.x, B.y, z }, { 0, 0, 1 }, path ? half : B.x, path ? B.along : B.y);
        for (int i = 0; i <= seg; ++i) {
            const float ang = 2 * kPi * i / seg;
            const P2 p{ B.x + std::cos(ang) * half, B.y + std::sin(ang) * half };
            Add(m, jp, { p.x, p.y, z }, { 0, 0, 1 }, path ? half + std::cos(ang) * half : p.x, path ? B.along + std::sin(ang) * half : p.y);
        }
        for (int i = 0; i < seg; ++i) m.indices.insert(m.indices.end(), { c0, c0 + 1 + i, c0 + 2 + i });
    }

    // Edges: curbs, verges and sidewalks where the street has them (stopping at junction mouths), else a shoulder
    // sloping down to the ground.
    Paint grass; grass.mat = PM_GRASS; grass.tint = { 235, 245, 225 };
    Paint concrete; concrete.mat = PM_CONCRETE; concrete.tint = { 238, 235, 230 };
    Paint curb; curb.mat = PM_CONCRETE; curb.tint = { 225, 222, 218 };
    Paint shoulderP = (type == INTERSTATE || type == TRUNK || type == PRIMARY) ? Paint{} : grass;
    if (type == INTERSTATE || type == TRUNK || type == PRIMARY) { shoulderP.mat = PM_GRAVEL; shoulderP.tint = { 220, 215, 205 }; }
    float tA = 0, tB = 1;
    if (sidewalks) {
        tA = std::clamp((A.prevMouth - A.along) / len, 0.0f, 1.0f);
        tB = std::clamp((B.nextMouth - A.along) / len, 0.0f, 1.0f);
    }
    const bool withWalk = sidewalks && tB > tA + 1e-4f;
    // Without sidewalks the shoulder runs the whole segment; with them, the shoulder only outside the mouths is skipped.
    const float s0 = withWalk ? tA : 0.0f, s1 = withWalk ? tB : 1.0f;
    if (!sidewalks || withWalk) {
        const int n = std::max(1, (int)std::ceil(len * (s1 - s0) / 6.0f));
        for (int side = -1; side <= 1; side += 2) {
            const P2 out = left * (float)side;
            // Offsets from the centre line and the height above the terrain at each.
            const float e0 = half, e1 = half + road.verge, e2 = e1 + road.walk;
            const float raised = withWalk ? lift + kCurbHeight : lift;
            const float eEdge = withWalk ? e2 : e0, eOut = eEdge + kShoulderMeters;
            std::vector<std::uint32_t> curbFace, vergeIn, vergeOut, walkIn, walkOut, shIn, shOut;
            for (int i = 0; i <= n; ++i) {
                const float t = s0 + (s1 - s0) * i / n;
                const P2 c = a + d * t;
                const float along = A.along + len * t;
                auto at = [&](float e) { const P2 p = c + out * e; return V3{ p.x, p.y, hf.At(p.x, p.y) }; };
                if (withWalk) {
                    V3 p0 = at(e0);
                    const V3 nIn{ -out.x, -out.y, 0 };
                    curbFace.push_back(Add(m, curb, { p0.x, p0.y, p0.z + lift - 0.05f }, nIn, along, 0));
                    curbFace.push_back(Add(m, curb, { p0.x, p0.y, p0.z + raised }, nIn, along, kCurbHeight + 0.05f));
                    if (road.verge > 0) {
                        const V3 q0 = at(e0), q1 = at(e1);
                        vergeIn.push_back(Add(m, grass, { q0.x, q0.y, q0.z + raised }, { 0, 0, 1 }, q0.x, q0.y));
                        vergeOut.push_back(Add(m, grass, { q1.x, q1.y, q1.z + raised }, { 0, 0, 1 }, q1.x, q1.y));
                    }
                    const V3 w0 = at(e1), w1 = at(e2);
                    walkIn.push_back(Add(m, concrete, { w0.x, w0.y, w0.z + raised }, { 0, 0, 1 }, 0, along));
                    walkOut.push_back(Add(m, concrete, { w1.x, w1.y, w1.z + raised }, { 0, 0, 1 }, road.walk, along));
                }
                const V3 h0 = at(eEdge), h1 = at(eOut);
                const V3 sn = Norm(V3{ out.x * raised, out.y * raised, kShoulderMeters });
                shIn.push_back(Add(m, shoulderP, { h0.x, h0.y, h0.z + raised }, sn, h0.x, h0.y));
                shOut.push_back(Add(m, shoulderP, { h1.x, h1.y, h1.z + 0.02f }, sn, h1.x, h1.y));
            }
            auto strip = [&](const std::vector<std::uint32_t>& p, const std::vector<std::uint32_t>& q) {
                for (size_t i = 0; i + 1 < p.size(); ++i) Quad(m, p[i], p[i + 1], q[i + 1], q[i]);
            };
            if (withWalk) {
                for (size_t i = 0; i + 1 < curbFace.size() / 2; ++i) Quad(m, curbFace[2 * i], curbFace[2 * i + 2], curbFace[2 * i + 3], curbFace[2 * i + 1]);
                if (road.verge > 0) strip(vergeIn, vergeOut);
                strip(walkIn, walkOut);
            }
            strip(shIn, shOut);
        }
    }
}

// ---------------------------------------------------------------------------------------------------- trees

// Whether (x, y) is at least `margin` beyond the edge of every road's built surface (carriageway and shoulder,
// verge and sidewalk). Segments ownFirst..ownLast of road `own` are skipped (a street tree's own verge).
// The 10 m road raster alone misses the edges of wide roads and roads cutting across a cell.
bool ClearOfRoads(const PhotoSource& src, float x, float y, float margin, int own = -1, int ownFirst = 0, int ownLast = -1) {
    const int cx = std::clamp((int)((x + src.radius) / kChunkMeters), 0, src.chunkGrid - 1);
    const int cy = std::clamp((int)((y + src.radius) / kChunkMeters), 0, src.chunkGrid - 1);
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            const int ix = cx + dx, iy = cy + dy;
            if (ix < 0 || iy < 0 || ix >= src.chunkGrid || iy >= src.chunkGrid) continue;
            for (const auto& seg : src.segmentsByChunk[(size_t)iy * src.chunkGrid + ix]) {
                if (seg.first == own && seg.second >= ownFirst && seg.second <= ownLast) continue;
                const PhotoSource::Road& road = src.roads[seg.first];
                const float reach = RoadHalfWidth((RoadType)road.type) + (road.walk > 0 ? road.verge + road.walk : kShoulderMeters) + margin;
                const auto& A = src.roadPoints[road.first + seg.second];
                const auto& B = src.roadPoints[road.first + seg.second + 1];
                if (x < std::min(A.x, B.x) - reach || x > std::max(A.x, B.x) + reach ||
                    y < std::min(A.y, B.y) - reach || y > std::max(A.y, B.y) + reach) continue;
                const P2 a{ A.x, A.y }, d = P2{ B.x, B.y } - a, p = P2{ x, y } - a;
                const float l2 = Dot(d, d);
                const float t = l2 > 1e-6f ? std::clamp(Dot(p, d) / l2, 0.0f, 1.0f) : 0.0f;
                if (Len(p - d * t) < reach) return false;
            }
        }
    return true;
}

void PlaceTrees(PhotoChunk& ch, const PhotoSource& src, int cx, int cy) {
    const HeightField& hf = src.meshes->height;
    const float x0 = -src.radius + cx * kChunkMeters, y0 = -src.radius + cy * kChunkMeters;
    const int g0x = std::max(0, (int)std::floor((x0 + src.radius) / src.cell)), g0y = std::max(0, (int)std::floor((y0 + src.radius) / src.cell));
    const int g1x = std::min(src.gridSize, (int)std::ceil((x0 + kChunkMeters + src.radius) / src.cell));
    const int g1y = std::min(src.gridSize, (int)std::ceil((y0 + kChunkMeters + src.radius) / src.cell));
    auto landAt = [&](int gx, int gy) -> std::uint8_t {
        if (gx < 0 || gy < 0 || gx >= src.gridSize || gy >= src.gridSize) return 0;
        return src.land[(size_t)gy * src.gridSize + gx];
    };
    auto add = [&](float x, float y, float z, float scale, int species, std::uint32_t h) {
        ch.trees.push_back({ x, y, z, scale, H01(h, 1) * 2 * kPi, (float)species, H01(h, 2) * 2 - 1, H01(h, 3) });
    };
    // Per 1/(trees per cell) of cells by land use; forests are full.
    const float perCellArea = src.cell * src.cell;
    for (int gy = g0y; gy < g1y; ++gy)
        for (int gx = g0x; gx < g1x; ++gx) {
            const std::uint8_t l = landAt(gx, gy);
            if (l & 0x70) continue;   // Road, building or water
            const int t = l & 15;
            float density = 0;   // Trees per 100 m^2
            switch (t) {
            case FOREST: density = 1.3f; break;
            case T_RESIDENTIAL: density = 0.10f; break;
            case GRASS: density = 0.06f; break;
            case T_CEMETERY: density = 0.10f; break;
            case WETLAND: density = 0.25f; break;
            case FIELD: density = 0.012f; break;
            case URBAN: case T_COMMERCIAL: case T_INDUSTRIAL: density = 0.012f; break;
            default: density = 0; break;
            }
            if (density <= 0) continue;
            bool nearRoad = false;   // Within two cells of a road cell: test trees against the real road edges
            for (int dy = -2; dy <= 2 && !nearRoad; ++dy)
                for (int dx = -2; dx <= 2; ++dx) if (landAt(gx + dx, gy + dy) & 0x10) { nearRoad = true; break; }
            float expected = density * perCellArea / 100.0f;
            if (t != FOREST) {   // Not right against buildings or on the road edge
                bool nearBuilt = false;
                for (int dy = -1; dy <= 1 && !nearBuilt; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) if (landAt(gx + dx, gy + dy) & 0x30) { nearBuilt = true; break; }
                if (nearBuilt) expected *= 0.15f;
            }
            const std::uint32_t h0 = Hash(gx, gy, 501);
            int count = (int)expected;
            if (H01(h0, 9) < expected - count) ++count;
            for (int k = 0; k < count; ++k) {
                const std::uint32_t h = Hash(gx, gy, 600 + k);
                const float x = -src.radius + (gx + H01(h, 4)) * src.cell, y = -src.radius + (gy + H01(h, 5)) * src.cell;
                int species; float scale;
                if (t == FOREST) {
                    // Conifer share drifts across the forest
                    const float conif = 0.15f + 0.6f * H01(Hash((int)std::floor(x / 400), (int)std::floor(y / 400), 7));
                    species = H01(h, 6) < conif ? TREE_CONIFER : (H01(h, 7) < 0.6f ? TREE_BROADLEAF : TREE_OVAL);
                    scale = 0.85f + 0.55f * H01(h, 8);
                    if (H01(h, 10) < 0.12f) { species = TREE_SHRUB; scale = 0.8f + 0.6f * H01(h, 11); }
                } else if (t == WETLAND) {
                    species = H01(h, 6) < 0.6f ? TREE_SHRUB : TREE_OVAL; scale = 0.6f + 0.5f * H01(h, 8);
                } else {
                    const float r = H01(h, 6);
                    species = r < 0.5f ? TREE_BROADLEAF : r < 0.72f ? TREE_OVAL : r < 0.85f ? TREE_CONIFER : TREE_SHRUB;
                    scale = 0.65f + 0.5f * H01(h, 8);
                }
                if (nearRoad && !ClearOfRoads(src, x, y, 0.8f * scale)) continue;
                add(x, y, hf.At(x, y), scale, species, h);
            }
        }
    // Street trees in the verges of residential streets, every ~13 m on both sides.
    for (const auto& seg : src.segmentsByChunk[(size_t)cy * src.chunkGrid + cx]) {
        const PhotoSource::Road& road = src.roads[seg.first];
        if (road.verge <= 0 || (road.type != LOCAL && road.type != TERTIARY)) continue;
        const auto& A = src.roadPoints[road.first + seg.second];
        const auto& B = src.roadPoints[road.first + seg.second + 1];
        const P2 a{ A.x, A.y }, d = P2{ B.x, B.y } - a;
        const float len = Len(d);
        if (len < 1) continue;
        const P2 dir = d * (1.0f / len), left{ -dir.y, dir.x };
        const float off = RoadHalfWidth((RoadType)road.type) + road.verge * 0.5f;
        const float lift = RoadLift((RoadType)road.type) + kCurbHeight;
        const float spacing = 13.0f;
        for (float s = spacing - std::fmod(A.along, spacing); s < len; s += spacing) {
            const float along = A.along + s;
            if (along - A.prevMouth < 4.0f || B.nextMouth - along < 4.0f) continue;
            for (int side = -1; side <= 1; side += 2) {
                const std::uint32_t h = Hash(seg.first, (std::uint32_t)(int)along, side + 7);
                if (H01(h, 12) < 0.25f) continue;   // Gaps (driveways, missing trees)
                const P2 p = a + dir * s + left * (off * side);
                const int gx = (int)((p.x + src.radius) / src.cell), gy = (int)((p.y + src.radius) / src.cell);
                if (landAt(gx, gy) & 0x60) continue;
                if (!ClearOfRoads(src, p.x, p.y, 0.5f, seg.first, seg.second - 3, seg.second + 3)) continue;   // Another road, or this one curving back
                const int species = H01(Hash(seg.first, 3), 1) < 0.7f ? TREE_BROADLEAF : TREE_OVAL;   // One kind per street
                add(p.x, p.y, hf.At(p.x, p.y) + lift, 0.6f + 0.35f * H01(h, 8), species, h);
            }
        }
    }
    std::stable_sort(ch.trees.begin(), ch.trees.end(), [](const TreeInstance& a, const TreeInstance& b) { return a.species < b.species; });
    for (std::uint32_t i = 0; i < ch.trees.size(); ++i) {
        const int s = (int)ch.trees[i].species;
        if (!ch.treeCount[s]) ch.treeFirst[s] = i;
        ++ch.treeCount[s];
    }
}

// Leaf card: a quad with uv 0..1, normal bent towards "radial" so the crown shades like a volume.
void AddCard(PhotoMesh& m, const Paint& s, V3 c, V3 ax, V3 ay, V3 radial, float bend) {
    const V3 n = Norm(Norm(Cross(ax, ay)) * (1 - bend) + radial * bend);
    const std::uint32_t a = Add(m, s, c - ax - ay, n, 0, 0), b = Add(m, s, c + ax - ay, n, 1, 0);
    const std::uint32_t d = Add(m, s, c + ax + ay, n, 1, 1), e = Add(m, s, c - ax + ay, n, 0, 1);
    Quad(m, a, b, d, e);
}

V3 RandomUnit(std::uint32_t h) {
    const float z = H01(h, 1) * 2 - 1, a = H01(h, 2) * 2 * kPi, r = std::sqrt(std::max(0.0f, 1 - z * z));
    return { r * std::cos(a), r * std::sin(a), z };
}

void BroadleafModel(PhotoMesh& m, bool far, V3 crownC, V3 crownR, float trunkH, float card, int cards, std::uint32_t seed) {
    Paint bark; bark.mat = PM_BARK;
    AddCylinder(m, bark, { 0, 0, -0.3f }, { 0, 0, 1 }, trunkH + 0.3f, 0.22f, 0.15f, far ? 4 : 8);
    if (!far)
        for (int k = 0; k < 4; ++k) {
            const float ang = k * kPi / 2 + H01(seed, k);
            const V3 to = { std::cos(ang) * crownR.x * 0.55f, std::sin(ang) * crownR.y * 0.55f, crownC.z + crownR.z * 0.2f };
            const V3 from{ 0, 0, trunkH - 0.2f };
            AddCylinder(m, bark, from, to - from, std::sqrt(Dot(to - from, to - from)), 0.12f, 0.04f, 6);
        }
    Paint leaf; leaf.mat = PM_LEAVES; leaf.mode = PMODE_FOLIAGE;
    for (int k = 0; k < cards; ++k) {
        const V3 dir = RandomUnit(Hash(seed, k, 1));
        const float r = 0.55f + 0.45f * std::sqrt(H01(seed, k, 2));
        const V3 c{ crownC.x + dir.x * crownR.x * r, crownC.y + dir.y * crownR.y * r, crownC.z + dir.z * crownR.z * r };
        const V3 ax = Norm(Cross(RandomUnit(Hash(seed, k, 3)), dir)), ay = Norm(Cross(dir, ax));
        const float size = card * (0.8f + 0.4f * H01(seed, k, 4));
        AddCard(m, leaf, c, ax * size, ay * size, Norm(c - V3{ crownC.x, crownC.y, crownC.z - crownR.z * 0.3f }), 0.75f);
    }
}

void ConiferModel(PhotoMesh& m, bool far, std::uint32_t seed) {
    Paint bark; bark.mat = PM_BARK;
    const float height = 15.0f;
    AddCylinder(m, bark, { 0, 0, -0.3f }, { 0, 0, 1 }, height + 0.3f, 0.26f, 0.05f, far ? 4 : 7);
    Paint needles; needles.mat = PM_CONIFER; needles.mode = PMODE_FOLIAGE;
    const int layers = far ? 6 : 16, perLayer = far ? 4 : 7;
    for (int l = 0; l < layers; ++l) {
        const float f = (float)l / (layers - 1);
        const float z = 1.8f + f * (height - 2.4f);
        const float R = 0.35f + 3.1f * (1 - f) * (0.85f + 0.3f * H01(seed, l));
        for (int k = 0; k < perLayer; ++k) {
            const float ang = (k + (l & 1) * 0.5f) * 2 * kPi / perLayer + (H01(seed, l, k) - 0.5f) * 0.5f;
            const V3 out{ std::cos(ang), std::sin(ang), 0 };
            const float droop = -0.25f - 0.2f * H01(seed, l, k + 50);
            const V3 along = Norm(V3{ out.x, out.y, droop });
            const V3 side = Norm(Cross({ 0, 0, 1 }, along));
            const float halfLen = R * 0.55f, halfW = R * 0.38f + 0.25f;
            const V3 c = V3{ 0, 0, z } + along * halfLen;
            // The texture's twig runs along v from the trunk outwards, so the card's v axis points out.
            AddCard(m, needles, c, side * halfW, along * halfLen, Norm(V3{ out.x * 0.6f, out.y * 0.6f, 0.8f }), 0.6f);
        }
    }
    AddCard(m, needles, { 0, 0, height - 0.4f }, { 0.6f, 0, 0 }, { 0, 0, 1.0f }, { 0, 0, 1 }, 0.5f);
    AddCard(m, needles, { 0, 0, height - 0.4f }, { 0, 0.6f, 0 }, { 0, 0, 1.0f }, { 0, 0, 1 }, 0.5f);
}

TreeModels MakeTreeModels() {
    TreeModels t;
    for (int lod = 0; lod < 2; ++lod)
        for (int sp = 0; sp < TREE_SPECIES_COUNT; ++sp) {
            PhotoMesh m;
            const bool far = lod == 1;
            switch (sp) {
            case TREE_BROADLEAF: BroadleafModel(m, far, { 0, 0, 7.0f }, { 3.6f, 3.6f, 3.1f }, 3.4f, far ? 2.6f : 1.15f, far ? 12 : 90, 11); break;
            case TREE_OVAL: BroadleafModel(m, far, { 0, 0, 8.2f }, { 2.3f, 2.3f, 4.4f }, 4.0f, far ? 2.2f : 1.0f, far ? 10 : 80, 23); break;
            case TREE_CONIFER: ConiferModel(m, far, 37); break;
            case TREE_SHRUB: {
                Paint leaf; leaf.mat = PM_LEAVES; leaf.mode = PMODE_FOLIAGE;
                const int cards = far ? 6 : 28;
                for (int k = 0; k < cards; ++k) {
                    const V3 dir = RandomUnit(Hash(53, k, 1));
                    const V3 c{ dir.x * 1.1f * 0.7f, dir.y * 1.1f * 0.7f, 0.9f + dir.z * 0.75f * 0.7f };
                    const V3 ax = Norm(Cross(RandomUnit(Hash(53, k, 3)), dir)), ay = Norm(Cross(dir, ax));
                    const float size = far ? 1.0f : 0.6f;
                    AddCard(m, leaf, c, ax * size, ay * size, Norm(c - V3{ 0, 0, 0.4f }), 0.75f);
                }
                break;
            }
            }
            TreeModels::Range& r = t.lod[lod][sp];
            r.firstIndex = (std::uint32_t)t.indices.size();
            const std::uint32_t base = (std::uint32_t)t.vertices.size();
            for (std::uint32_t i : m.indices) t.indices.push_back(base + i);
            t.vertices.insert(t.vertices.end(), m.vertices.begin(), m.vertices.end());
            r.indexCount = (std::uint32_t)m.indices.size();
        }
    return t;
}

// ---------------------------------------------------------------------------------------------------- water

// Flattens a land-cover shape's Bezier rings and groups them into outer rings with their holes.
void AddWater(PhotoMesh& m, const SimLandCover& lc, const HeightField& hf) {
    std::vector<std::vector<P2>> rings;
    size_t at = 0;
    for (int count : lc.RingCounts) {
        std::vector<P2> ring;
        const auto& bz = lc.Bezier;
        for (int s = 0; s + 3 < count + 0 && at + s + 3 < bz.size() + 0; s += 3) {
            const SimPoint& p0 = bz[at + s]; const SimPoint& c1 = bz[at + s + 1]; const SimPoint& c2 = bz[at + s + 2]; const SimPoint& p1 = bz[at + s + 3];
            const float seg = (float)std::hypot(p1.x - p0.x, p1.y - p0.y);
            const int steps = std::clamp((int)(seg / 6.0f), 1, 8);
            for (int k = 0; k < steps; ++k) {
                const double t = (double)k / steps, u = 1 - t;
                const double x = u * u * u * p0.x + 3 * u * u * t * c1.x + 3 * u * t * t * c2.x + t * t * t * p1.x;
                const double y = u * u * u * p0.y + 3 * u * u * t * c1.y + 3 * u * t * t * c2.y + t * t * t * p1.y;
                ring.push_back({ (float)x, (float)y });
            }
        }
        at += count;
        if (ring.size() >= 3) rings.push_back(std::move(ring));
    }
    if (rings.empty()) return;
    // Each ring's depth (how many other rings contain it): even = outer, odd = hole of the smallest ring round it.
    std::vector<float> area(rings.size());
    for (size_t i = 0; i < rings.size(); ++i) area[i] = std::abs(SignedArea(rings[i]));
    std::vector<int> parent(rings.size(), -1), depth(rings.size(), 0);
    for (size_t i = 0; i < rings.size(); ++i)
        for (size_t j = 0; j < rings.size(); ++j) {
            if (i == j || area[j] <= area[i] || !Inside(rings[j], rings[i][0])) continue;
            ++depth[i];
            if (parent[i] < 0 || area[j] < area[parent[i]]) parent[i] = (int)j;
        }
    Paint w; w.mat = PM_WATER; w.mode = PMODE_PLAIN;
    for (size_t i = 0; i < rings.size(); ++i) {
        if (depth[i] % 2) continue;
        std::vector<std::vector<P2>> poly{ rings[i] };
        for (size_t j = 0; j < rings.size(); ++j) if (parent[j] == (int)i && depth[j] % 2) poly.push_back(rings[j]);
        const std::vector<std::uint32_t> tri = Triangulate(poly);
        const std::uint32_t v0 = (std::uint32_t)m.vertices.size();
        // A level surface: the lowest bank, slightly raised.
        float level = 1e30f;
        for (const P2& p : poly[0]) level = std::min(level, hf.At(p.x, p.y));
        for (const auto& r : poly)
            for (const P2& p : r) Add(m, w, { p.x, p.y, std::max(level, hf.At(p.x, p.y) - 2.0f) + 0.25f }, { 0, 0, 1 }, p.x, p.y);
        for (std::uint32_t k : tri) m.indices.push_back(v0 + k);
    }
}

// ---------------------------------------------------------------------------------------------------- barricades

// A sandbag: a pillow-shaped prism along u.
void AddSandbag(PhotoMesh& m, const Paint& s, V3 c, P2 u, float len, float depth, float h) {
    const P2 v{ -u.y, u.x };
    const float cs[6][2] = { { -0.5f, 0.0f }, { 0.5f, 0.0f }, { 0.5f, 0.55f }, { 0.28f, 1.0f }, { -0.28f, 1.0f }, { -0.5f, 0.55f } };
    std::array<V3, 6> ringA, ringB;
    for (int k = 0; k < 6; ++k) {
        const P2 off = v * (cs[k][0] * depth);
        ringA[k] = { c.x + off.x - u.x * len * 0.5f, c.y + off.y - u.y * len * 0.5f, c.z + cs[k][1] * h };
        ringB[k] = { c.x + off.x + u.x * len * 0.45f, c.y + off.y + u.y * len * 0.45f, c.z + cs[k][1] * h * 0.92f };
    }
    for (int k = 0; k < 6; ++k) {
        const int k1 = (k + 1) % 6;
        const V3 n = Norm(Cross(ringB[k] - ringA[k], ringA[k1] - ringA[k])) * -1.0f;
        const std::uint32_t a = Add(m, s, ringA[k], n, 0, k * 0.1f), b = Add(m, s, ringB[k], n, len, k * 0.1f);
        const std::uint32_t d = Add(m, s, ringB[k1], n, len, k * 0.1f + 0.1f), e = Add(m, s, ringA[k1], n, 0, k * 0.1f + 0.1f);
        Quad(m, a, b, d, e);
    }
    for (int end = 0; end < 2; ++end) {   // Gathered ends
        const auto& r = end ? ringB : ringA;
        const V3 tip{ c.x + u.x * len * (end ? 0.52f : -0.55f), c.y + u.y * len * (end ? 0.52f : -0.55f), c.z + h * 0.45f };
        for (int k = 0; k < 6; ++k) {
            const V3 n = Norm(V3{ u.x * (end ? 1.0f : -1.0f), u.y * (end ? 1.0f : -1.0f), 0.2f });
            const std::uint32_t a = Add(m, s, r[k], n, 0, 0), b = Add(m, s, r[(k + 1) % 6], n, 0.1f, 0), d = Add(m, s, tip, n, 0.05f, 0.1f);
            m.indices.insert(m.indices.end(), { a, b, d });
        }
    }
}

// Boards over the windows (and door) of one building; floorsToBoard = how many floors from the ground.
void AddBoards(PhotoMesh& m, const Shape& s, int bi, int floorsToBoard, bool door) {
    Paint plank; plank.mat = PM_PLANKS; plank.id = (float)bi;
    Paint ply; ply.mat = PM_PLYWOOD; ply.id = (float)bi;
    for (size_t i = 0; i < s.pts.size(); ++i) {
        const P2 p = s.pts[i], q = s.pts[(i + 1) % s.pts.size()], e = q - p;
        const float len = Len(e);
        if (len < 1.5f) continue;
        const P2 dir = e * (1.0f / len), nrm{ dir.y, -dir.x };
        if (s.win != WIN_NONE) {
            float u0; int n;
            Bays(s, (int)i, len, u0, n);
            for (int f = 0; f < std::min(floorsToBoard, s.floors); ++f)
                for (int k = 0; k < n; ++k) {
                    float halfW, sill, head;
                    WindowRect(s.win, f, s.bayW, s.floorH, halfW, sill, head);
                    if (halfW <= 0) continue;
                    const float u = u0 + (k + 0.5f) * s.bayW;
                    if ((int)i == s.doorEdge && std::abs(u - s.doorU) < halfW + 0.7f && f == 0) continue;
                    const P2 c = p + dir * u;
                    const float zb = s.ground + f * s.floorH + sill, zt = s.ground + f * s.floorH + head;
                    const std::uint32_t h = Hash(bi, (std::uint32_t)(i * 64 + k), f);
                    const V3 wallN{ nrm.x, nrm.y, 0 }, along{ dir.x, dir.y, 0 };
                    if (H01(h, 1) < 0.45f || halfW > 1.2f) {   // A sheet of plywood, screwed on
                        AddBox(m, ply, { c.x + nrm.x * 0.035f, c.y + nrm.y * 0.035f, (zb + zt) * 0.5f }, along, wallN, { 0, 0, 1 }, halfW + 0.1f, 0.012f, (zt - zb) * 0.5f + 0.1f);
                    } else {   // Planks nailed across at odd angles
                        const int boards = std::max(3, (int)((zt - zb) / 0.3f));
                        for (int j = 0; j < boards; ++j) {
                            const float z = zb + (zt - zb) * (j + 0.5f) / boards;
                            const float tilt = (H01(h, 10 + j) - 0.5f) * 0.35f;
                            const V3 ax = Norm(V3{ dir.x * std::cos(tilt), dir.y * std::cos(tilt), std::sin(tilt) });
                            const V3 az = Norm(Cross(wallN, ax)) * -1.0f;
                            AddBox(m, plank, { c.x + nrm.x * (0.035f + 0.02f * (j % 2)), c.y + nrm.y * (0.035f + 0.02f * (j % 2)), z }, ax, wallN, az,
                                   halfW + 0.18f + 0.1f * H01(h, 30 + j), 0.012f, 0.09f);
                        }
                    }
                }
        }
        if (door && (int)i == s.doorEdge) {
            const float du = std::clamp(s.doorU, 0.8f, len - 0.8f);
            const P2 c = p + dir * du;
            const V3 wallN{ nrm.x, nrm.y, 0 }, along{ dir.x, dir.y, 0 };
            AddBox(m, ply, { c.x + nrm.x * 0.1f, c.y + nrm.y * 0.1f, s.ground + 1.1f }, along, wallN, { 0, 0, 1 }, 0.75f, 0.012f, 1.15f);
            for (int j = 0; j < 2; ++j) {
                const float tilt = j ? 0.9f : -0.9f;
                const V3 ax = Norm(V3{ dir.x * std::cos(tilt), dir.y * std::cos(tilt), std::sin(tilt) });
                const V3 az = Norm(Cross(wallN, ax)) * -1.0f;
                AddBox(m, plank, { c.x + nrm.x * 0.14f, c.y + nrm.y * 0.14f, s.ground + 1.1f }, ax, wallN, az, 1.25f, 0.015f, 0.09f);
            }
        }
    }
}

// The barricade round a fortified building: tier 1 sandbag walls and junk, 2 a log palisade, 3 a sheet-metal wall
// topped with razor wire. A gap is left in front of the door.
void AddPerimeter(PhotoMesh& m, const PhotoSource& src, const Shape& s, int bi, int tier) {
    const HeightField& hf = src.meshes->height;
    std::vector<P2> hull = ConvexHull(s.pts);
    if (hull.size() < 3) return;
    if (SignedArea(hull) < 0) std::reverse(hull.begin(), hull.end());
    const float offset = 2.2f + 0.8f * tier;
    const std::vector<P2> ring = Offset(hull, offset);
    float perim = 0;
    std::vector<float> at(ring.size() + 1, 0);
    for (size_t i = 0; i < ring.size(); ++i) { at[i] = perim; perim += Len(ring[(i + 1) % ring.size()] - ring[i]); }
    at[ring.size()] = perim;
    // Gate: where the door faces the ring.
    float gate = -1;
    if (s.doorEdge >= 0) {
        const P2 p = s.pts[s.doorEdge], q = s.pts[(s.doorEdge + 1) % s.pts.size()];
        const P2 dir = Norm(q - p), door = p + dir * s.doorU, out{ dir.y, -dir.x };
        const P2 target = door + out * offset;
        float best = 1e30f;
        for (size_t i = 0; i < ring.size(); ++i) {
            const P2 a = ring[i], e = ring[(i + 1) % ring.size()] - a;
            const float t = std::clamp(Dot(target - a, e) / std::max(1e-6f, Dot(e, e)), 0.0f, 1.0f);
            const float d = Len(a + e * t - target);
            if (d < best) { best = d; gate = at[i] + t * Len(e); }
        }
    }
    auto inGate = [&](float sPos, float half) {
        if (gate < 0) return false;
        float d = std::abs(sPos - gate);
        d = std::min(d, perim - d);
        return d < half;
    };
    auto pointAt = [&](float sPos, P2& p, P2& dir) {
        sPos = std::fmod(std::fmod(sPos, perim) + perim, perim);
        size_t i = std::upper_bound(at.begin(), at.end(), sPos) - at.begin() - 1;
        i = std::min(i, ring.size() - 1);
        const P2 a = ring[i], e = ring[(i + 1) % ring.size()] - a;
        const float l = std::max(1e-6f, Len(e));
        dir = e * (1.0f / l);
        p = a + dir * (sPos - at[i]);
    };
    const float gateHalf = 1.8f;
    const float id = (float)bi;
    if (tier == 1) {
        Paint bag; bag.mat = PM_SANDBAG; bag.id = id;
        Paint crate; crate.mat = PM_PLANKS; crate.id = id;
        Paint pallet; pallet.mat = PM_PLYWOOD; pallet.id = id; pallet.tint = { 225, 215, 200 };
        // Sandbag runs with gaps; junk (crates, pallets on edge) between them.
        for (float sp = 0; sp < perim; sp += 0.5f) {
            if (inGate(sp, gateHalf)) continue;
            const std::uint32_t run = Hash(bi, (std::uint32_t)(sp / 6.0f), 31);
            if (H01(run) < 0.25f) {   // Junk instead
                if (std::fmod(sp, 6.0f) < 0.5f) {
                    P2 p, dir; pointAt(sp + 1.5f, p, dir);
                    const std::uint32_t h = Hash(bi, (std::uint32_t)sp, 32);
                    const float z = hf.At(p.x, p.y);
                    if (H01(h) < 0.5f) AddUprightBox(m, crate, p, dir, 0.5f, 0.45f, z, z + 0.9f);
                    else {
                        const V3 ax{ dir.x, dir.y, 0 }, ay{ -dir.y, dir.x, 0 };
                        const V3 az = Norm(V3{ ay.x * 0.25f, ay.y * 0.25f, 1 });
                        AddBox(m, pallet, { p.x, p.y, z + 0.6f }, ax, Norm(Cross(az, ax)), az, 0.6f, 0.07f, 0.6f);
                    }
                }
                continue;
            }
            P2 p, dir; pointAt(sp, p, dir);
            const float z = hf.At(p.x, p.y);
            for (int row = 0; row < 4; ++row) {
                const float shift = (row & 1) ? 0.25f : 0.0f;
                P2 pr, dr; pointAt(sp + shift, pr, dr);
                const std::uint32_t h = Hash(bi, (std::uint32_t)(sp * 4) + row, 33);
                const float jitter = (H01(h) - 0.5f) * 0.06f;
                const float a = (H01(h, 1) - 0.5f) * 0.12f;
                const P2 u{ dr.x * std::cos(a) - dr.y * std::sin(a), dr.x * std::sin(a) + dr.y * std::cos(a) };
                const P2 c = pr + P2{ -dr.y, dr.x } * (jitter + row * 0.02f);
                AddSandbag(m, bag, { c.x, c.y, z + row * 0.15f - 0.03f }, u, 0.55f, 0.34f - row * 0.02f, 0.16f);
            }
        }
    } else if (tier == 2) {
        Paint log; log.mat = PM_BARK; log.id = id;
        Paint brace; brace.mat = PM_PLANKS; brace.id = id;
        for (float sp = 0; sp < perim; sp += 0.24f) {
            if (inGate(sp, gateHalf)) continue;
            P2 p, dir; pointAt(sp, p, dir);
            const std::uint32_t h = Hash(bi, (std::uint32_t)(sp * 10), 41);
            const float z = hf.At(p.x, p.y) - 0.3f, height = 2.4f + 0.4f * H01(h);
            const V3 lean{ (H01(h, 1) - 0.5f) * 0.06f, (H01(h, 2) - 0.5f) * 0.06f, 1 };
            AddCylinder(m, log, { p.x, p.y, z }, lean, height + 0.3f, 0.11f + 0.02f * H01(h, 3), 0.1f, 6, 0.3f);
        }
        for (float sp = 0; sp < perim; sp += 2.4f) {   // Rails on the inside
            if (inGate(sp + 1.2f, gateHalf + 1.2f)) continue;
            P2 p, dir; pointAt(sp + 1.2f, p, dir);
            const P2 in{ -dir.y, dir.x };
            const float z = hf.At(p.x, p.y);
            for (float hz : { 0.6f, 1.9f })
                AddUprightBox(m, brace, p + in * 0.2f, dir, 1.25f, 0.03f, z + hz, z + hz + 0.16f);
        }
    } else {
        Paint sheet; sheet.mat = PM_METAL; sheet.id = id;
        Paint post; post.mat = PM_METAL; post.id = id; post.tint = { 150, 150, 152 };
        Paint wire; wire.mat = PM_METAL; wire.id = id; wire.tint = { 170, 172, 175 };
        for (float sp = 0; sp < perim; sp += 0.85f) {
            if (inGate(sp + 0.42f, gateHalf)) continue;
            P2 p, dir; pointAt(sp + 0.42f, p, dir);
            const std::uint32_t h = Hash(bi, (std::uint32_t)(sp * 10), 51);
            const float z = hf.At(p.x, p.y);
            const float height = 2.3f + 0.25f * H01(h);
            const P2 out{ dir.y, -dir.x };
            const float lean = (H01(h, 1) - 0.5f) * 0.05f;
            const V3 ax{ dir.x, dir.y, 0 }, az = Norm(V3{ out.x * lean, out.y * lean, 1 });
            const P2 c = p + out * (((int)(sp / 0.85f) & 1) ? 0.03f : 0.0f);
            Paint sh = sheet;
            const float shade = 0.85f + 0.3f * H01(h, 2);
            sh.tint = { (std::uint8_t)std::min(255.0f, 235 * shade), (std::uint8_t)std::min(255.0f, 235 * shade), (std::uint8_t)std::min(255.0f, 238 * shade) };
            AddBox(m, sh, { c.x, c.y, z - 0.1f + height * 0.5f }, ax, Norm(Cross(az, ax)), az, 0.46f, 0.01f, height * 0.5f + 0.1f);
        }
        for (float sp = 0; sp < perim; sp += 2.5f) {
            if (inGate(sp, gateHalf + 0.2f)) continue;
            P2 p, dir; pointAt(sp, p, dir);
            const float z = hf.At(p.x, p.y);
            AddUprightBox(m, post, p + P2{ -dir.y, dir.x } * 0.08f, dir, 0.05f, 0.05f, z - 0.3f, z + 2.75f);
        }
        // Razor wire: coils along the top
        for (float sp = 0; sp < perim; sp += 0.22f) {
            if (inGate(sp, gateHalf)) continue;
            P2 p, dir; pointAt(sp, p, dir);
            const float z = hf.At(p.x, p.y) + 2.75f;
            const V3 a{ -dir.y, dir.x, 0 }, b{ 0, 0, 1 };
            const float r = 0.28f;
            const int segs = 10;
            const V3 c{ p.x, p.y, z };
            for (int k = 0; k < segs; ++k) {
                const float a0 = 2 * kPi * k / segs, a1 = 2 * kPi * (k + 1) / segs;
                const V3 p0 = c + a * (std::cos(a0) * r) + b * (std::sin(a0) * r) + V3{ dir.x, dir.y, 0 } * (0.06f * k / segs);
                const V3 p1 = c + a * (std::cos(a1) * r) + b * (std::sin(a1) * r) + V3{ dir.x, dir.y, 0 } * (0.06f * (k + 1) / segs);
                const V3 tw = V3{ dir.x, dir.y, 0 } * 0.012f;
                const V3 n = Norm(p0 - c);
                const std::uint32_t i0 = Add(m, wire, p0 - tw, n, 0, 0), i1 = Add(m, wire, p1 - tw, n, 0.1f, 0);
                const std::uint32_t i2 = Add(m, wire, p1 + tw, n, 0.1f, 0.02f), i3 = Add(m, wire, p0 + tw, n, 0, 0.02f);
                Quad(m, i0, i1, i2, i3);
            }
        }
        // Sandbags either side of the gate
        Paint bag; bag.mat = PM_SANDBAG; bag.id = id;
        if (gate >= 0)
            for (int side = -1; side <= 1; side += 2)
                for (int row = 0; row < 3; ++row)
                    for (int j = 0; j < 2; ++j) {
                        P2 p, dir; pointAt(gate + side * (gateHalf + 0.4f + j * 0.55f), p, dir);
                        const P2 c = p + P2{ dir.y, -dir.x } * 0.5f;
                        AddSandbag(m, bag, { c.x, c.y, hf.At(c.x, c.y) + row * 0.15f - 0.03f }, dir, 0.55f, 0.34f, 0.16f);
                    }
    }
}

} // namespace

// ---------------------------------------------------------------------------------------------------- public

std::uint8_t PhotoSource::LandAt(float x, float y) const {
    if (gridSize <= 0) return 0;
    const int gx = std::clamp((int)((x + radius) / cell), 0, gridSize - 1), gy = std::clamp((int)((y + radius) / cell), 0, gridSize - 1);
    return land[(size_t)gy * gridSize + gx];
}

int PhotoSource::ChunkOf(float x, float y) const {
    const int cx = std::clamp((int)((x + radius) / kChunkMeters), 0, chunkGrid - 1), cy = std::clamp((int)((y + radius) / kChunkMeters), 0, chunkGrid - 1);
    return cy * chunkGrid + cx;
}

std::shared_ptr<const PhotoSource> MakePhotoSource(const SimulationEngine& engine, std::shared_ptr<const WorldMeshes> meshes) {
    auto src = std::make_shared<PhotoSource>();
    const WorldMeshes& w = *meshes;
    src->meshes = meshes;
    src->radius = w.radius;
    src->chunkGrid = std::max(1, (int)std::ceil(2 * w.radius / kChunkMeters));
    const size_t chunks = (size_t)src->chunkGrid * src->chunkGrid;

    // ---- Land use
    const auto& grid = engine.GetGrid();
    const int gs = (int)std::sqrt((double)grid.size());
    src->gridSize = gs;
    src->cell = gs > 0 ? 2 * w.radius / gs : 10.0f;
    src->land.resize(grid.size());
    for (size_t i = 0; i < grid.size(); ++i) {
        const GridNode& n = grid[i];
        std::uint8_t l = (std::uint8_t)(n.Terrain & 15);
        if (n.IsRoad) l |= 0x10;
        if (n.BuildingRefID >= 0 || n.Building != NONE) l |= 0x20;
        if (n.IsWater || n.Terrain == WATER) l |= 0x40;
        src->land[i] = l;
    }
    if (gs > 0 && w.landTexSize > 0) {
        const int ts = w.landTexSize, step = std::max(1, gs / ts);
        src->landTexSize = ts;
        src->landTex.resize((size_t)ts * ts * 4);
        for (int y = 0; y < ts; ++y)
            for (int x = 0; x < ts; ++x) {
                const GridNode& n = grid[(size_t)(y * step) * gs + x * step];
                std::uint8_t* p = &src->landTex[((size_t)y * ts + x) * 4];
                p[0] = (std::uint8_t)n.Terrain;
                p[1] = (std::uint8_t)std::clamp((int)std::lround(n.VegetationDensity * 255.0), 0, 255);
                p[2] = (n.IsWater || n.Terrain == WATER) ? 255 : 0;
                p[3] = 0;
            }
        // Roads in A, drawn at their width (for the far view, where the road meshes aren't).
        const float texel = 2.0f * w.radius / ts;
        for (const SimRoad& r : engine.GetRoads()) {
            if (r.type == PATH) continue;
            const int halfPx = std::max(0, (int)std::lround(RoadHalfWidth(r.type) / texel) - 1);
            const auto& g = r.geometry;
            for (size_t i = 0; i + 1 < g.size(); ++i) {
                const float ax = ((float)g[i].x + w.radius) / texel, ay = ((float)g[i].y + w.radius) / texel;
                const float bx = ((float)g[i + 1].x + w.radius) / texel, by = ((float)g[i + 1].y + w.radius) / texel;
                const int steps = std::max(1, (int)std::ceil(std::max(std::abs(bx - ax), std::abs(by - ay))));
                for (int k = 0; k <= steps; ++k) {
                    const int x = (int)(ax + (bx - ax) * k / steps), y = (int)(ay + (by - ay) * k / steps);
                    for (int oy = -halfPx; oy <= halfPx; ++oy)
                        for (int ox = -halfPx; ox <= halfPx; ++ox) {
                            const int px = x + ox, py = y + oy;
                            if (px >= 0 && py >= 0 && px < ts && py < ts) src->landTex[((size_t)py * ts + px) * 4 + 3] = 255;
                        }
                }
            }
        }
    }

    // ---- Buildings
    const auto& bs = engine.GetBuildings();
    src->buildings.resize(bs.size());
    src->buildingsByChunk.assign(chunks, {});
    for (size_t bi = 0; bi < bs.size(); ++bi) {
        const SimBuilding& b = bs[bi];
        PhotoSource::Building& o = src->buildings[bi];
        std::vector<P2> pts;
        for (const SimPoint& p : b.geometry) pts.push_back({ (float)p.x, (float)p.y });
        if (pts.size() > 1 && pts.front().x == pts.back().x && pts.front().y == pts.back().y) pts.pop_back();
        // Drop repeated points (earcut and the roof planes dislike them).
        std::vector<P2> clean;
        for (const P2& p : pts) if (clean.empty() || Len(p - clean.back()) > 0.05f) clean.push_back(p);
        while (clean.size() > 2 && Len(clean.front() - clean.back()) < 0.05f) clean.pop_back();
        if (clean.size() < 3) continue;
        const float area = SignedArea(clean);
        if (std::abs(area) < 1.0f) continue;
        if (area < 0) std::reverse(clean.begin(), clean.end());
        o.first = (std::uint32_t)(src->points.size() / 2);
        o.count = (std::uint32_t)clean.size();
        for (const P2& p : clean) { src->points.push_back(p.x); src->points.push_back(p.y); }
        o.base = bi < w.buildingBase.size() ? w.buildingBase[bi] : 0.0f;
        o.height = BuildingHeightFor(b);
        o.explicitHeight = b.HeightM > 0;
        o.cx = (float)b.CenterX; o.cy = (float)b.CenterY; o.area = std::abs(area);
        o.type = (std::uint8_t)b.type;
        o.hasDoor = b.DoorX != 0 || b.DoorY != 0;
        o.doorX = (float)b.DoorX; o.doorY = (float)b.DoorY;
        src->buildingsByChunk[src->ChunkOf(o.cx, o.cy)].push_back((int)bi);
    }

    // ---- Roads, with junctions: points shared by two or more roads (snapped to 0.5 m).
    const auto& roads = engine.GetRoads();
    struct Junc { int count = 0, lastRoad = -1; float maxHalf = 0; bool walks = false; };
    std::unordered_map<std::uint64_t, Junc> junctions;
    auto key = [](double x, double y) { return ((std::uint64_t)(std::uint32_t)(std::int32_t)std::lround(x * 2) << 32) | (std::uint32_t)(std::int32_t)std::lround(y * 2); };
    for (size_t ri = 0; ri < roads.size(); ++ri) {
        const float half = RoadHalfWidth(roads[ri].type);
        const bool walks = ri < w.roadSides.size() && w.roadSides[ri].walk > 0;
        for (const SimPoint& p : roads[ri].geometry) {
            Junc& j = junctions[key(p.x, p.y)];
            if (j.lastRoad != (int)ri) { ++j.count; j.lastRoad = (int)ri; }
            j.maxHalf = std::max(j.maxHalf, half);
            j.walks = j.walks || walks;
        }
    }
    src->segmentsByChunk.assign(chunks, {});
    for (size_t ri = 0; ri < roads.size(); ++ri) {
        const SimRoad& r = roads[ri];
        PhotoSource::Road road;
        road.type = (std::uint8_t)r.type;
        if (ri < w.roadSides.size()) { road.verge = w.roadSides[ri].verge; road.walk = w.roadSides[ri].walk; }
        road.first = (std::uint32_t)src->roadPoints.size();
        float along = 0;
        std::vector<float> mouth;   // Junction radius at each point (0: not a junction)
        for (size_t i = 0; i < r.geometry.size(); ++i) {
            const SimPoint& p = r.geometry[i];
            if (i > 0) along += (float)std::hypot(p.x - r.geometry[i - 1].x, p.y - r.geometry[i - 1].y);
            src->roadPoints.push_back({ (float)p.x, (float)p.y, along, -1e9f, 1e9f });
            const auto it = junctions.find(key(p.x, p.y));
            const bool junction = it != junctions.end() && it->second.count >= 2;
            src->junctionAt.push_back(junction ? 1 : 0);
            mouth.push_back(junction ? it->second.maxHalf + (it->second.walks ? 2.8f : 0.6f) : 0.0f);
        }
        road.count = (std::uint32_t)(src->roadPoints.size() - road.first);
        PhotoSource::RoadPoint* rp = &src->roadPoints[road.first];
        float lastMouth = -1e9f;
        for (std::uint32_t i = 0; i < road.count; ++i) { if (mouth[i] > 0) lastMouth = rp[i].along + mouth[i]; rp[i].prevMouth = lastMouth; }
        float nextMouth = 1e9f;
        for (std::uint32_t i = road.count; i-- > 0;) { if (mouth[i] > 0) nextMouth = rp[i].along - mouth[i]; rp[i].nextMouth = nextMouth; }
        const int roadIndex = (int)src->roads.size();
        src->roads.push_back(road);
        for (std::uint32_t i = 0; i + 1 < road.count; ++i)
            src->segmentsByChunk[src->ChunkOf((rp[i].x + rp[i + 1].x) * 0.5f, (rp[i].y + rp[i + 1].y) * 0.5f)].push_back({ roadIndex, (int)i });
    }

    // ---- Water
    for (const SimLandCover& lc : engine.GetLandCover())
        if (lc.Type == WATER) AddWater(src->water, lc, w.height);
    return src;
}

PhotoChunk BuildPhotoChunk(const PhotoSource& src, int index) {
    PhotoChunk ch;
    ch.index = index;
    if (index < 0 || index >= src.chunkGrid * src.chunkGrid) return ch;
    const int cx = index % src.chunkGrid, cy = index / src.chunkGrid;
    for (int bi : src.buildingsByChunk[index]) AddBuilding(ch.solid, src, bi);
    for (const auto& seg : src.segmentsByChunk[index]) AddRoadSegment(ch.solid, src, seg.first, seg.second);
    PlaceTrees(ch, src, cx, cy);
    ch.minX = ch.minY = ch.minZ = 1e30f; ch.maxX = ch.maxY = ch.maxZ = -1e30f;
    auto grow = [&](float x, float y, float z0, float z1) {
        ch.minX = std::min(ch.minX, x); ch.maxX = std::max(ch.maxX, x); ch.minY = std::min(ch.minY, y); ch.maxY = std::max(ch.maxY, y);
        ch.minZ = std::min(ch.minZ, z0); ch.maxZ = std::max(ch.maxZ, z1);
    };
    for (const PhotoVertex& v : ch.solid.vertices) grow(v.x, v.y, v.z, v.z);
    for (const TreeInstance& t : ch.trees) grow(t.x, t.y, t.z, t.z + 20 * t.scale);
    if (ch.minX > ch.maxX) {   // Empty: the chunk's square at ground level
        const float x0 = -src.radius + cx * kChunkMeters, y0 = -src.radius + cy * kChunkMeters;
        grow(x0, y0, 0, 0); grow(x0 + kChunkMeters, y0 + kChunkMeters, 0, 0);
    }
    return ch;
}

PhotoMesh BuildFortifications(const PhotoSource& src, const std::vector<unsigned char>& status, float cx, float cy, float radius) {
    PhotoMesh m;
    const int c0x = std::max(0, (int)((cx - radius + src.radius) / kChunkMeters)), c1x = std::min(src.chunkGrid - 1, (int)((cx + radius + src.radius) / kChunkMeters));
    const int c0y = std::max(0, (int)((cy - radius + src.radius) / kChunkMeters)), c1y = std::min(src.chunkGrid - 1, (int)((cy + radius + src.radius) / kChunkMeters));
    for (int gy = c0y; gy <= c1y; ++gy)
        for (int gx = c0x; gx <= c1x; ++gx)
            for (int bi : src.buildingsByChunk[(size_t)gy * src.chunkGrid + gx]) {
                if (bi >= (int)status.size()) continue;
                const unsigned char st = status[bi];
                const int code = st & BUILDING_CODE_MASK;
                const bool barricaded = (st & BUILDING_BARRICADED) != 0;
                if (code == BUILDING_DESTROYED || (!barricaded && code != BUILDING_FORTIFIED)) continue;
                const PhotoSource::Building& b = src.buildings[bi];
                if (b.count < 3 || std::hypot(b.cx - cx, b.cy - cy) > radius) continue;
                const Shape s = MakeShape(src, bi);
                int tier = 0;
                if (code == BUILDING_FORTIFIED) {
                    const float f = (st >> BUILDING_LEVEL_SHIFT) / 15.0f;
                    tier = f < 0.25f ? 1 : f < 0.6f ? 2 : 3;
                }
                AddBoards(m, s, bi, tier >= 3 ? 4 : tier == 2 ? 2 : 1, barricaded && tier < 2);
                if (tier > 0) AddPerimeter(m, src, s, bi, tier);
            }
    return m;
}

const TreeModels& GetTreeModels() {
    static const TreeModels models = MakeTreeModels();
    return models;
}

} // namespace render
