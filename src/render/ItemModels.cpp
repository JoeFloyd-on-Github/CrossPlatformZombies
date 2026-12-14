#include "ItemModels.h"
#include "SimTypes.h"
#include <algorithm>
#include <cmath>

namespace render {
namespace {

constexpr float kPi = 3.14159265f;

struct V3 { float x = 0, y = 0, z = 0; };
V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
V3 operator*(V3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 Cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
V3 Norm(V3 a) { const float l = std::sqrt(Dot(a, a)); return l > 1e-9f ? a * (1.0f / l) : V3{ 0, 0, 1 }; }
struct P2 { float x, y; };
struct Col { std::uint8_t r, g, b; };

const V3 X{ 1, 0, 0 }, Y{ 0, 1, 0 }, Z{ 0, 0, 1 };

// Appends triangles to the shared vertex list.
struct Builder {
    std::vector<ItemVertex>& out;
    void Vert(V3 p, V3 n, Col c, std::uint8_t mat, float u, float v) {
        out.push_back({ p.x, p.y, p.z, n.x, n.y, n.z, c.r, c.g, c.b, mat, u, v });
    }
    // Flat quad a-b-c-d (any winding; the shader lights both sides), uv corners (0,0) (1,0) (1,1) (0,1).
    void Quad(V3 a, V3 b, V3 c, V3 d, V3 n, Col col, std::uint8_t mat) {
        Vert(a, n, col, mat, 0, 0); Vert(b, n, col, mat, 1, 0); Vert(c, n, col, mat, 1, 1);
        Vert(a, n, col, mat, 0, 0); Vert(c, n, col, mat, 1, 1); Vert(d, n, col, mat, 0, 1);
    }
    // Box: centre c, unit axes ex, ey, ez, half sizes h.
    void Box(V3 c, V3 ex, V3 ey, V3 ez, float hx, float hy, float hz, Col col, std::uint8_t mat) {
        const V3 X_ = ex * hx, Y_ = ey * hy, Z_ = ez * hz;
        auto face = [&](V3 n, V3 a, V3 b, V3 o) {   // Face centre o, half-axes a (u) and b (v)
            Quad(o - a - b, o + a - b, o + a + b, o - a + b, n, col, mat);
        };
        face(ez, X_, Y_, c + Z_); face(ez * -1, X_, Y_, c - Z_);
        face(ey, X_, Z_, c + Y_); face(ey * -1, X_, Z_, c - Y_);
        face(ex, Y_, Z_, c + X_); face(ex * -1, Y_, Z_, c - X_);
    }
    void AxisBox(V3 lo, V3 hi, Col col, std::uint8_t mat) {
        Box((lo + hi) * 0.5f, X, Y, Z, (hi.x - lo.x) * 0.5f, (hi.y - lo.y) * 0.5f, (hi.z - lo.z) * 0.5f, col, mat);
    }
    // Tube along a polyline with a radius per point: smooth sides (normals tilted by the taper), optional flat
    // caps. u goes round (0..1), v along (0..1 by length).
    void Tube(const std::vector<V3>& pts, const std::vector<float>& rad, int seg, Col col, std::uint8_t mat, bool cap0, bool cap1) {
        const size_t n = pts.size();
        if (n < 2) return;
        std::vector<float> along(n, 0.0f);
        for (size_t i = 1; i < n; ++i) along[i] = along[i - 1] + std::sqrt(Dot(pts[i] - pts[i - 1], pts[i] - pts[i - 1]));
        const float total = std::max(along[n - 1], 1e-6f);
        // Frames: tangent per point, a side vector carried along (parallel transport).
        std::vector<V3> T(n), S(n), U(n);
        for (size_t i = 0; i < n; ++i) T[i] = Norm(pts[std::min(i + 1, n - 1)] - pts[i > 0 ? i - 1 : 0]);
        V3 ref = std::fabs(T[0].z) < 0.9f ? Z : X;
        S[0] = Norm(Cross(T[0], ref));
        for (size_t i = 0; i < n; ++i) {
            if (i > 0) S[i] = Norm(S[i - 1] - T[i] * Dot(S[i - 1], T[i]));
            U[i] = Cross(T[i], S[i]);
        }
        auto ring = [&](size_t i, int k, V3& p, V3& nrm) {
            const float a = 2.0f * kPi * k / seg;
            const V3 radial = S[i] * std::cos(a) + U[i] * std::sin(a);
            p = pts[i] + radial * rad[i];
            const size_t i0 = i > 0 ? i - 1 : 0, i1 = std::min(i + 1, n - 1);
            const float dr = rad[i1] - rad[i0], ds = std::max(along[i1] - along[i0], 1e-6f);
            nrm = Norm(radial - T[i] * (dr / ds));   // Cones and bells tilt their normals
        };
        for (size_t i = 0; i + 1 < n; ++i)
            for (int k = 0; k < seg; ++k) {
                V3 p00, n00, p01, n01, p10, n10, p11, n11;
                ring(i, k, p00, n00); ring(i, k + 1, p01, n01); ring(i + 1, k, p10, n10); ring(i + 1, k + 1, p11, n11);
                const float u0 = (float)k / seg, u1 = (float)(k + 1) / seg, v0 = along[i] / total, v1 = along[i + 1] / total;
                Vert(p00, n00, col, mat, u0, v0); Vert(p10, n10, col, mat, u0, v1); Vert(p11, n11, col, mat, u1, v1);
                Vert(p00, n00, col, mat, u0, v0); Vert(p11, n11, col, mat, u1, v1); Vert(p01, n01, col, mat, u1, v0);
            }
        auto capAt = [&](size_t i, float sign) {
            const V3 nrm = T[i] * sign;
            for (int k = 0; k < seg; ++k) {
                const float a0 = 2.0f * kPi * k / seg, a1 = 2.0f * kPi * (k + 1) / seg;
                const V3 p0 = pts[i] + (S[i] * std::cos(a0) + U[i] * std::sin(a0)) * rad[i];
                const V3 p1 = pts[i] + (S[i] * std::cos(a1) + U[i] * std::sin(a1)) * rad[i];
                // Cap uv: u = distance from the centre (0..1), for rims and lids.
                Vert(pts[i], nrm, col, mat, 0, 0); Vert(p0, nrm, col, mat, 1, 0); Vert(p1, nrm, col, mat, 1, 1);
            }
        };
        if (cap0) capAt(0, -1.0f);
        if (cap1) capAt(n - 1, 1.0f);
    }
    void Rod(V3 a, V3 b, float r0, float r1, int seg, Col col, std::uint8_t mat, bool caps = true) {
        Tube({ a, b }, { r0, r1 }, seg, col, mat, caps, caps);
    }
    // Lathe along the x axis from a profile of (x, radius), centred at (y, z).
    void LatheX(const std::vector<P2>& prof, float y, float z, int seg, Col col, std::uint8_t mat, bool cap0, bool cap1) {
        std::vector<V3> pts; std::vector<float> rad;
        for (const P2& p : prof) { pts.push_back({ p.x, y, z }); rad.push_back(p.y); }
        Tube(pts, rad, seg, col, mat, cap0, cap1);
    }
    // Lathe along z (standing things: bottles, cans) from (z, radius).
    void LatheZ(const std::vector<P2>& prof, int seg, Col col, std::uint8_t mat, bool cap0, bool cap1) {
        std::vector<V3> pts; std::vector<float> rad;
        for (const P2& p : prof) { pts.push_back({ 0, 0, p.x }); rad.push_back(p.y); }
        Tube(pts, rad, seg, col, mat, cap0, cap1);
    }
    // Convex polygon in the plane (ex, ey) through o, extruded halfT each way along ez. uv: position in the
    // polygon's bounding box.
    void Prism(V3 o, V3 ex, V3 ey, V3 ez, const std::vector<P2>& poly, float halfT, Col col, std::uint8_t mat) {
        float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
        for (const P2& p : poly) { x0 = std::min(x0, p.x); x1 = std::max(x1, p.x); y0 = std::min(y0, p.y); y1 = std::max(y1, p.y); }
        auto at = [&](const P2& p, float s) { return o + ex * p.x + ey * p.y + ez * (halfT * s); };
        auto uvOf = [&](const P2& p, float& u, float& v) { u = (p.x - x0) / std::max(x1 - x0, 1e-6f); v = (p.y - y0) / std::max(y1 - y0, 1e-6f); };
        for (float s : { 1.0f, -1.0f }) {
            const V3 nrm = ez * s;
            for (size_t i = 1; i + 1 < poly.size(); ++i) {
                float u0, v0, u1, v1, u2, v2;
                uvOf(poly[0], u0, v0); uvOf(poly[i], u1, v1); uvOf(poly[i + 1], u2, v2);
                Vert(at(poly[0], s), nrm, col, mat, u0, v0); Vert(at(poly[i], s), nrm, col, mat, u1, v1); Vert(at(poly[i + 1], s), nrm, col, mat, u2, v2);
            }
        }
        // Sides: outward normals (the polygon may wind either way).
        P2 c{ 0, 0 };
        for (const P2& p : poly) { c.x += p.x / poly.size(); c.y += p.y / poly.size(); }
        for (size_t i = 0; i < poly.size(); ++i) {
            const P2 a = poly[i], b = poly[(i + 1) % poly.size()];
            V3 nrm = Norm(ex * (b.y - a.y) + ey * (a.x - b.x));
            const V3 mid = ex * ((a.x + b.x) * 0.5f - c.x) + ey * ((a.y + b.y) * 0.5f - c.y);
            if (Dot(nrm, mid) < 0) nrm = nrm * -1.0f;
            Quad(at(a, -1), at(b, -1), at(b, 1), at(a, 1), nrm, col, mat);
        }
    }
};

// Colours.
const Col kWaterPlastic{ 170, 212, 232 }, kWhite{ 255, 255, 255 }, kKraft{ 182, 140, 96 }, kTinMetal{ 200, 202, 205 };
const Col kBlackPoly{ 26, 26, 29 }, kGunMetal{ 46, 47, 52 }, kBlued{ 34, 37, 44 }, kWalnut{ 112, 68, 38 }, kAsh{ 208, 172, 118 };
const Col kSteel{ 170, 174, 180 }, kDarkSteel{ 72, 74, 78 }, kOlive{ 78, 86, 46 }, kBrass{ 205, 160, 82 }, kCopper{ 188, 112, 70 };
const Col kRawWood{ 160, 118, 70 }, kCord{ 96, 78, 56 }, kString{ 226, 220, 204 }, kRedPaint{ 150, 28, 22 }, kHickory{ 188, 142, 88 };

void BuildBottle(Builder& b) {   // 1.5 litre, standing
    b.LatheZ({ { 0.004f, 0.036f }, { 0.012f, 0.045f }, { 0.235f, 0.045f }, { 0.258f, 0.039f }, { 0.284f, 0.021f }, { 0.296f, 0.0155f }, { 0.306f, 0.0155f } },
             14, kWaterPlastic, MAT_WATER, true, false);
    b.LatheZ({ { 0.09f, 0.0458f }, { 0.165f, 0.0458f } }, 14, kWhite, MAT_LABEL, false, false);
    b.LatheZ({ { 0.303f, 0.0168f }, { 0.326f, 0.0168f } }, 12, kWhite, MAT_CAP, false, true);
}

void BuildWaterCase(Builder& b) {   // 24 x 0.5 litre, shrink-wrapped on a cardboard tray: 0.40 x 0.27 x 0.215
    b.AxisBox({ -0.198f, -0.133f, 0.0f }, { 0.198f, 0.133f, 0.215f }, kWaterPlastic, MAT_WATER_PACK);
    b.AxisBox({ -0.201f, -0.136f, 0.0f }, { 0.201f, 0.136f, 0.045f }, kKraft, MAT_CARDBOARD);
}

void BuildCan(Builder& b) {   // 400 g food can, standing
    b.LatheZ({ { 0.0f, 0.0395f }, { 0.004f, 0.0415f } }, 14, kTinMetal, MAT_METAL, true, false);
    b.LatheZ({ { 0.004f, 0.0415f }, { 0.108f, 0.0415f } }, 14, kWhite, MAT_LABEL, false, false);
    b.LatheZ({ { 0.108f, 0.0415f }, { 0.112f, 0.0405f } }, 14, kTinMetal, MAT_METAL, false, true);
}

void BuildFoodCase(Builder& b) {   // Cardboard case of 12 cans: 0.32 x 0.24 x 0.125
    b.AxisBox({ -0.16f, -0.12f, 0.0f }, { 0.16f, 0.12f, 0.125f }, kKraft, MAT_CARDBOARD);
}

void BuildAmmoBox(Builder& b) {   // 50 rounds: 0.11 x 0.075 x 0.045, printed card
    b.AxisBox({ -0.055f, -0.0375f, 0.0f }, { 0.055f, 0.0375f, 0.045f }, kWhite, MAT_CARTON);
}

void BuildAmmoCan(Builder& b) {   // Steel ammunition can: 0.30 x 0.155 x 0.19, olive paint, stencilled
    b.AxisBox({ -0.15f, -0.0775f, 0.0f }, { 0.15f, 0.0775f, 0.17f }, kOlive, MAT_PAINTED);
    b.AxisBox({ -0.153f, -0.0805f, 0.165f }, { 0.153f, 0.0805f, 0.19f }, kOlive, MAT_PAINTED);   // Lid
    b.Tube({ { -0.06f, 0.0f, 0.194f }, { -0.05f, 0.0f, 0.197f }, { 0.05f, 0.0f, 0.197f }, { 0.06f, 0.0f, 0.194f } },
           { 0.006f, 0.006f, 0.006f, 0.006f }, 6, kDarkSteel, MAT_METAL, true, true);   // Handle, folded flat
    b.AxisBox({ 0.153f, -0.03f, 0.10f }, { 0.162f, 0.03f, 0.185f }, kDarkSteel, MAT_METAL);   // Latch
}

void BuildCartridge(Builder& b) {   // Lying along x
    const float z = 0.0048f;
    b.LatheX({ { -0.0155f, 0.0049f }, { -0.0145f, 0.0049f }, { -0.014f, 0.0045f }, { 0.007f, 0.0048f } }, 0, z, 8, kBrass, MAT_BRASS, true, false);
    b.LatheX({ { 0.007f, 0.0045f }, { 0.012f, 0.0043f }, { 0.0155f, 0.0028f }, { 0.017f, 0.0008f } }, 0, z, 8, kCopper, MAT_METAL, false, true);
}

// Guns lie on their left side: the profile (x along the barrel, y = the gun's "up") is in the ground plane and
// the gun's thickness is vertical.
void BuildHandgun(Builder& b) {
    const float z = 0.0145f;
    b.AxisBox({ -0.09f, 0.035f, z - 0.0125f }, { 0.10f, 0.068f, z + 0.0125f }, kGunMetal, MAT_METAL);    // Slide
    b.AxisBox({ -0.05f, 0.018f, z - 0.012f }, { 0.08f, 0.036f, z + 0.012f }, kBlackPoly, MAT_PLASTIC);    // Frame
    const V3 g = Norm({ -0.27f, -0.96f, 0 }), p = Norm({ 0.96f, -0.27f, 0 });
    b.Box({ -0.068f, -0.015f, z }, p, g, Z, 0.017f, 0.045f, 0.0145f, kBlackPoly, MAT_PLASTIC);         // Grip
    b.Tube({ { -0.028f, 0.018f, z }, { -0.03f, 0.0f, z }, { -0.015f, -0.012f, z }, { 0.012f, -0.008f, z }, { 0.02f, 0.006f, z }, { 0.02f, 0.018f, z } },
           { 0.003f, 0.003f, 0.003f, 0.003f, 0.003f, 0.003f }, 6, kBlackPoly, MAT_PLASTIC, false, false);   // Trigger guard
    b.AxisBox({ -0.006f, 0.0f, z - 0.003f }, { 0.0f, 0.018f, z + 0.003f }, kGunMetal, MAT_METAL);          // Trigger
    b.Rod({ 0.10f, 0.054f, z }, { 0.1012f, 0.054f, z }, 0.0045f, 0.0045f, 10, { 8, 8, 8 }, MAT_MATTE);     // Muzzle
    b.AxisBox({ 0.088f, 0.068f, z - 0.002f }, { 0.094f, 0.074f, z + 0.002f }, kGunMetal, MAT_METAL);       // Sights
    b.AxisBox({ -0.085f, 0.068f, z - 0.006f }, { -0.077f, 0.074f, z + 0.006f }, kGunMetal, MAT_METAL);
}

void BuildShotgun(Builder& b) {
    const float z = 0.021f;
    b.Prism({ 0, 0, z }, X, Y, Z, { { -0.52f, -0.08f }, { -0.52f, 0.035f }, { -0.15f, 0.03f }, { -0.10f, -0.005f }, { -0.17f, -0.035f } }, 0.02f, kWalnut, MAT_WOOD);
    b.AxisBox({ -0.52f - 0.012f, -0.082f, z - 0.021f }, { -0.52f, 0.037f, z + 0.021f }, kBlackPoly, MAT_PLASTIC);   // Recoil pad
    b.AxisBox({ -0.15f, -0.01f, z - 0.016f }, { 0.08f, 0.045f, z + 0.016f }, kGunMetal, MAT_METAL);      // Receiver
    b.Rod({ 0.08f, 0.031f, z }, { 0.53f, 0.031f, z }, 0.0105f, 0.0105f, 12, kGunMetal, MAT_METAL);      // Barrel
    b.Rod({ 0.08f, 0.008f, z }, { 0.44f, 0.008f, z }, 0.011f, 0.011f, 10, kGunMetal, MAT_METAL);        // Magazine tube
    b.Rod({ 0.13f, 0.009f, z }, { 0.31f, 0.009f, z }, 0.019f, 0.019f, 12, kWalnut, MAT_WOOD);           // Pump
    b.Tube({ { -0.10f, -0.01f, z }, { -0.105f, -0.035f, z }, { -0.07f, -0.045f, z }, { -0.035f, -0.03f, z }, { -0.03f, -0.01f, z } },
           { 0.0032f, 0.0032f, 0.0032f, 0.0032f, 0.0032f }, 6, kGunMetal, MAT_METAL, false, false);      // Trigger guard
    b.Rod({ 0.52f, 0.042f, z }, { 0.52f, 0.047f, z }, 0.002f, 0.002f, 6, kBrass, MAT_BRASS);           // Bead
}

void BuildRifle(Builder& b) {   // Bolt action with a scope
    const float z = 0.026f;
    b.Prism({ 0, 0, z }, X, Y, Z, { { -0.55f, -0.085f }, { -0.55f, 0.032f }, { -0.22f, 0.027f }, { -0.15f, -0.02f }, { -0.25f, -0.055f } }, 0.019f, kWalnut, MAT_WOOD);
    b.Prism({ 0, 0, z }, X, Y, Z, { { -0.16f, -0.022f }, { -0.16f, 0.018f }, { 0.27f, 0.016f }, { 0.28f, 0.0f }, { 0.25f, -0.016f } }, 0.018f, kWalnut, MAT_WOOD);   // Forend
    b.AxisBox({ -0.553f - 0.012f, -0.087f, z - 0.02f }, { -0.553f, 0.034f, z + 0.02f }, kBlackPoly, MAT_PLASTIC);   // Butt pad
    b.Rod({ -0.15f, 0.026f, z }, { 0.08f, 0.026f, z }, 0.0145f, 0.0145f, 12, kBlued, MAT_METAL);           // Receiver
    b.Rod({ 0.08f, 0.026f, z }, { 0.56f, 0.026f, z }, 0.011f, 0.008f, 12, kBlued, MAT_METAL);              // Barrel
    b.LatheX({ { -0.13f, 0.019f }, { -0.08f, 0.019f }, { -0.06f, 0.0127f }, { 0.08f, 0.0127f }, { 0.11f, 0.023f }, { 0.17f, 0.023f } }, 0.078f, z, 14, kBlackPoly, MAT_METAL, true, true);   // Scope
    b.AxisBox({ -0.05f, 0.04f, z - 0.007f }, { -0.03f, 0.066f, z + 0.007f }, kBlackPoly, MAT_METAL);        // Rings
    b.AxisBox({ 0.04f, 0.04f, z - 0.007f }, { 0.06f, 0.066f, z + 0.007f }, kBlackPoly, MAT_METAL);
    b.Rod({ -0.085f, 0.026f, z + 0.012f }, { -0.095f, 0.005f, z + 0.045f }, 0.004f, 0.004f, 8, kBlued, MAT_METAL);   // Bolt handle (up)
    b.Rod({ -0.095f, 0.005f, z + 0.045f }, { -0.097f, 0.001f, z + 0.052f }, 0.008f, 0.006f, 8, kBlued, MAT_METAL);
    b.Tube({ { -0.12f, 0.0f, z }, { -0.125f, -0.03f, z }, { -0.08f, -0.035f, z }, { -0.05f, -0.015f, z } },
           { 0.003f, 0.003f, 0.003f, 0.003f }, 6, kBlued, MAT_METAL, false, false);                       // Trigger guard
}

// Bows lie flat (the bow's plane on the ground).
void BuildBowHomemade(Builder& b) {
    const float c = 0.7f, s = 0.15f, R = (c * c + s * s) / (2.0f * s), th = std::asin(c / R), z = 0.014f;
    std::vector<V3> pts; std::vector<float> rad;
    for (int i = 0; i <= 16; ++i) {
        const float a = -th + 2.0f * th * i / 16.0f, t = std::fabs(i - 8) / 8.0f;
        pts.push_back({ R * std::sin(a), R * std::cos(a) - (R - s), z });
        rad.push_back(0.014f - 0.007f * t);
    }
    b.Tube(pts, rad, 8, kRawWood, MAT_WOOD, true, true);
    b.Rod({ -0.05f, s, z }, { 0.05f, s, z }, 0.0165f, 0.0165f, 8, kCord, MAT_CORD, false);          // Grip wrap
    b.Rod(pts.front(), pts.back(), 0.0016f, 0.0016f, 5, kString, MAT_MATTE, false);                // String
}

void BowLimbs(Builder& b, float halfLen, float riserY, float z, Col col, std::uint8_t mat) {
    for (float sx : { 1.0f, -1.0f }) {
        std::vector<V3> pts = { { sx * 0.24f, riserY - 0.01f, z }, { sx * 0.40f, riserY - 0.045f, z }, { sx * 0.55f, riserY - 0.10f, z },
                                { sx * (halfLen - 0.06f), riserY - 0.165f, z }, { sx * (halfLen - 0.01f), riserY - 0.18f, z }, { sx * halfLen, riserY - 0.165f, z } };
        b.Tube(pts, { 0.012f, 0.011f, 0.010f, 0.008f, 0.007f, 0.006f }, 6, col, mat, false, true);
    }
    b.Rod({ -(halfLen - 0.01f), riserY - 0.178f, z }, { halfLen - 0.01f, riserY - 0.178f, z }, 0.0016f, 0.0016f, 5, kString, MAT_MATTE, false);
}

void BuildBowHunting(Builder& b) {   // Recurve
    const float z = 0.017f, ry = 0.2f;
    b.Prism({ 0, ry, z }, X, Y, Z, { { -0.26f, -0.012f }, { -0.1f, -0.02f }, { -0.06f, -0.045f }, { 0.06f, -0.045f }, { 0.1f, -0.02f }, { 0.26f, -0.012f }, { 0.26f, 0.012f }, { -0.26f, 0.012f } },
            0.017f, { 92, 56, 34 }, MAT_WOOD);                                                         // Riser
    BowLimbs(b, 0.75f, ry, z, kBlackPoly, MAT_PLASTIC);
}

void BuildCrossbow(Builder& b) {   // Lying flat
    b.AxisBox({ -0.12f, -0.02f, 0.035f }, { 0.36f, 0.02f, 0.07f }, kBlackPoly, MAT_PLASTIC);            // Rail
    b.Prism({ 0, 0, 0 }, X, Z, Y, { { -0.47f, 0.005f }, { -0.47f, 0.09f }, { -0.14f, 0.075f }, { -0.1f, 0.035f }, { -0.2f, 0.005f } }, 0.022f, kBlackPoly, MAT_PLASTIC);   // Butt
    std::vector<V3> prod;
    for (int i = 0; i <= 10; ++i) { const float t = -1.0f + 0.2f * i; prod.push_back({ 0.30f + 0.07f * (1.0f - t * t), 0.34f * t, 0.058f }); }
    b.Tube(prod, std::vector<float>(prod.size(), 0.012f), 6, kGunMetal, MAT_PLASTIC, true, true);   // Prod
    b.Rod(prod.front(), { 0.04f, 0.0f, 0.072f }, 0.0018f, 0.0018f, 5, kString, MAT_MATTE, false);   // String, drawn
    b.Rod(prod.back(), { 0.04f, 0.0f, 0.072f }, 0.0018f, 0.0018f, 5, kString, MAT_MATTE, false);
    b.Tube({ { 0.36f, -0.04f, 0.04f }, { 0.43f, -0.04f, 0.04f }, { 0.45f, 0.0f, 0.04f }, { 0.43f, 0.04f, 0.04f }, { 0.36f, 0.04f, 0.04f } },
           { 0.006f, 0.006f, 0.006f, 0.006f, 0.006f }, 6, kGunMetal, MAT_METAL, false, false);       // Stirrup
    b.Rod({ -0.08f, 0.0f, 0.095f }, { 0.12f, 0.0f, 0.095f }, 0.014f, 0.014f, 10, kBlackPoly, MAT_METAL);   // Scope
    b.AxisBox({ -0.02f, -0.006f, 0.07f }, { 0.04f, 0.006f, 0.085f }, kBlackPoly, MAT_METAL);
}

void BuildArrow(Builder& b) {   // Lying along x, resting on two of its vanes
    const float z = 0.011f;
    b.Rod({ -0.36f, 0, z }, { 0.34f, 0, z }, 0.0042f, 0.0042f, 6, { 36, 36, 38 }, MAT_PLASTIC, false);   // Carbon shaft
    b.LatheX({ { 0.34f, 0.0046f }, { 0.352f, 0.0058f }, { 0.38f, 0.0003f } }, 0, z, 6, kSteel, MAT_METAL, true, false);   // Point
    b.Rod({ -0.372f, 0, z }, { -0.36f, 0, z }, 0.0048f, 0.0048f, 6, kWhite, MAT_CAP);                  // Nock
    for (int k = 0; k < 3; ++k) {   // Vanes at 0, 120, 240 degrees from straight up
        const float a = kPi * 0.5f + k * 2.0f * kPi / 3.0f;
        const V3 radial{ 0, std::cos(a), std::sin(a) }, side = Cross(X, radial);
        b.Prism({ 0, 0, z }, X, radial, side, { { -0.335f, 0.004f }, { -0.245f, 0.004f }, { -0.26f, 0.016f }, { -0.325f, 0.019f } }, 0.0004f, kWhite, MAT_FLETCH);
    }
}

// Hand weapons lie flat.
void BuildKnife(Builder& b) {
    const float z = 0.009f;
    b.Prism({ 0, 0, z }, X, Y, Z, { { 0.0f, 0.012f }, { 0.0f, -0.014f }, { 0.12f, -0.014f }, { 0.18f, -0.006f }, { 0.205f, 0.01f }, { 0.19f, 0.012f } }, 0.0012f, kSteel, MAT_BLADE);
    b.AxisBox({ -0.004f, -0.015f, z - 0.0085f }, { 0.006f, 0.014f, z + 0.0085f }, kSteel, MAT_METAL);    // Bolster
    b.AxisBox({ -0.12f, -0.012f, z - 0.009f }, { -0.004f, 0.012f, z + 0.009f }, kBlackPoly, MAT_PLASTIC);   // Handle
}

void BuildHammer(Builder& b) {
    const float z = 0.014f;
    b.LatheX({ { -0.19f, 0.0145f }, { -0.15f, 0.014f }, { 0.0f, 0.0115f }, { 0.12f, 0.012f }, { 0.14f, 0.013f } }, 0, z, 10, kHickory, MAT_WOOD, true, true);
    b.AxisBox({ 0.126f, -0.035f, z - 0.0135f }, { 0.154f, 0.022f, z + 0.0135f }, kDarkSteel, MAT_METAL);   // Head
    b.Rod({ 0.14f, -0.035f, z }, { 0.14f, -0.062f, z }, 0.0135f, 0.015f, 12, kSteel, MAT_METAL);           // Face
    b.Prism({ 0.14f, 0.0f, z }, Y, X, Z, { { 0.022f, -0.014f }, { 0.022f, 0.014f }, { 0.07f, 0.006f }, { 0.075f, -0.002f } }, 0.009f, kDarkSteel, MAT_METAL);   // Claw
}

void BuildBat(Builder& b) {
    const float z = 0.033f;
    b.LatheX({ { -0.425f, 0.0f }, { -0.424f, 0.02f }, { -0.415f, 0.024f }, { -0.405f, 0.014f }, { -0.2f, 0.0135f }, { 0.0f, 0.018f }, { 0.15f, 0.028f }, { 0.38f, 0.033f }, { 0.41f, 0.031f }, { 0.418f, 0.02f }, { 0.42f, 0.0f } },
              0, z, 14, kAsh, MAT_WOOD, false, false);
    b.LatheX({ { -0.403f, 0.0148f }, { -0.22f, 0.0148f } }, 0, z, 14, { 20, 20, 22 }, MAT_CORD, false, false);   // Grip tape
}

void BuildSpear(Builder& b) {   // A kitchen knife lashed to a pole
    const float z = 0.0145f;
    b.Rod({ -0.95f, 0, z }, { 0.78f, 0, z }, 0.0145f, 0.0135f, 8, kRawWood, MAT_WOOD);
    b.Prism({ 0.76f, 0, z }, X, Y, Z, { { 0.0f, 0.012f }, { 0.0f, -0.014f }, { 0.12f, -0.014f }, { 0.18f, -0.006f }, { 0.205f, 0.01f }, { 0.19f, 0.012f } }, 0.0012f, kSteel, MAT_BLADE);
    b.Rod({ 0.64f, 0, z }, { 0.79f, 0, z }, 0.0175f, 0.0175f, 8, kCord, MAT_CORD);                     // Lashing
}

void BuildCrowbar(Builder& b) {
    const float z = 0.0095f;
    std::vector<V3> pts = { { -0.44f, -0.012f, z }, { -0.42f, -0.004f, z }, { -0.38f, 0.0f, z }, { 0.34f, 0.0f, z }, { 0.38f, 0.008f, z }, { 0.41f, 0.03f, z },
                            { 0.425f, 0.065f, z }, { 0.415f, 0.095f, z }, { 0.39f, 0.11f, z }, { 0.365f, 0.112f, z } };
    std::vector<float> rad = { 0.0035f, 0.0075f, 0.0095f, 0.0095f, 0.0095f, 0.0095f, 0.0095f, 0.0095f, 0.008f, 0.004f };
    b.Tube(pts, rad, 8, kRedPaint, MAT_PAINTED, true, true);
}

void BuildMachete(Builder& b) {
    const float z = 0.012f;
    b.Prism({ 0, 0, z }, X, Y, Z, { { 0.0f, -0.022f }, { 0.30f, -0.031f }, { 0.42f, -0.022f }, { 0.462f, 0.0f }, { 0.44f, 0.02f }, { 0.0f, 0.02f } }, 0.0015f, { 82, 84, 88 }, MAT_BLADE);
    b.AxisBox({ -0.135f, -0.016f, z - 0.012f }, { 0.0f, 0.016f, z + 0.012f }, kBlackPoly, MAT_PLASTIC);   // Handle
    b.AxisBox({ -0.002f, -0.024f, z - 0.004f }, { 0.006f, 0.022f, z + 0.004f }, kDarkSteel, MAT_METAL);    // Guard
}

void BuildAxe(Builder& b) {
    const float z = 0.018f;
    b.Tube({ { -0.41f, -0.01f, z }, { -0.3f, 0.004f, z }, { 0.0f, 0.0f, z }, { 0.25f, -0.006f, z }, { 0.42f, 0.0f, z } },
           { 0.016f, 0.0165f, 0.014f, 0.0145f, 0.015f }, 10, kHickory, MAT_WOOD, true, true);          // Handle
    b.Prism({ 0, 0, z }, X, Y, Z, { { 0.33f, -0.03f }, { 0.41f, -0.03f }, { 0.425f, 0.05f }, { 0.455f, 0.14f }, { 0.40f, 0.165f }, { 0.30f, 0.15f }, { 0.315f, 0.05f } },
            0.0165f, kDarkSteel, MAT_BLADE);                                                            // Head and bit
    b.AxisBox({ 0.335f, -0.06f, z - 0.0165f }, { 0.405f, -0.028f, z + 0.0165f }, kDarkSteel, MAT_METAL);   // Poll
}

void BuildShadow(Builder& b) {   // Unit disc on the ground; uv.x = distance from the centre
    const int seg = 24;
    for (int k = 0; k < seg; ++k) {
        const float a0 = 2.0f * kPi * k / seg, a1 = 2.0f * kPi * (k + 1) / seg;
        b.Vert({ 0, 0, 0 }, Z, { 0, 0, 0 }, MAT_SHADOW, 0, 0);
        b.Vert({ std::cos(a0), std::sin(a0), 0 }, Z, { 0, 0, 0 }, MAT_SHADOW, 1, 0);
        b.Vert({ std::cos(a1), std::sin(a1), 0 }, Z, { 0, 0, 0 }, MAT_SHADOW, 1, 0);
    }
}

// ---------------------------------------------------------------- Structures

void BuildStreetLight(Builder& b) {
    const Col grey{ 96, 98, 102 };
    b.Rod({ 0, 0, 0 }, { 0, 0, 0.6f }, 0.16f, 0.14f, 10, grey, MAT_PAINTED);          // Base
    b.Rod({ 0, 0, 0.6f }, { 0, 0, 7.9f }, 0.10f, 0.065f, 10, grey, MAT_METAL);         // Pole
    b.Tube({ { 0, 0, 7.6f }, { 0.4f, 0, 7.95f }, { 1.2f, 0, 8.1f }, { 1.9f, 0, 8.1f } }, { 0.05f, 0.045f, 0.04f, 0.04f }, 8, grey, MAT_METAL, false, true);
    b.AxisBox({ 1.75f, -0.18f, 7.98f }, { 2.45f, 0.18f, 8.16f }, { 70, 72, 76 }, MAT_PAINTED);   // Lamp housing
    b.Quad({ 1.8f, -0.14f, 7.97f }, { 2.4f, -0.14f, 7.97f }, { 2.4f, 0.14f, 7.97f }, { 1.8f, 0.14f, 7.97f }, { 0, 0, -1 }, { 235, 235, 225 }, MAT_LAMP);
}

void BuildLightPool(Builder& b) {
    const int seg = 32;
    for (int k = 0; k < seg; ++k) {
        const float a0 = 2.0f * kPi * k / seg, a1 = 2.0f * kPi * (k + 1) / seg;
        b.Vert({ 0, 0, 0 }, Z, { 255, 255, 255 }, MAT_GLOW, 0, 0);
        b.Vert({ std::cos(a0), std::sin(a0), 0 }, Z, { 255, 255, 255 }, MAT_GLOW, 1, 0);
        b.Vert({ std::cos(a1), std::sin(a1), 0 }, Z, { 255, 255, 255 }, MAT_GLOW, 1, 0);
    }
}

void FenceRun(Builder& b, V3 a, V3 c, float h) {   // Chain-link between two points, with posts and a top rail
    const V3 d = c - a;
    const float len = std::sqrt(Dot(d, d));
    const V3 u = d * (1.0f / std::max(len, 1e-6f));
    const V3 n = Norm(Cross(u, Z));
    b.Quad(a + Z * 0.05f, c + Z * 0.05f, c + Z * h, a + Z * h, n, { 150, 154, 158 }, MAT_CHAINLINK);
    const int posts = std::max(1, (int)std::ceil(len / 3.0f));
    for (int k = 0; k <= posts; ++k) { const V3 p = a + d * ((float)k / posts); b.Rod(p, p + Z * (h + 0.05f), 0.035f, 0.035f, 6, { 140, 144, 148 }, MAT_METAL); }
    b.Rod(a + Z * h, c + Z * h, 0.025f, 0.025f, 6, { 140, 144, 148 }, MAT_METAL, false);
}

void BuildSubstation(Builder& b) {
    b.AxisBox({ -7.0f, -5.0f, -0.3f }, { 7.0f, 5.0f, 0.06f }, { 128, 124, 116 }, MAT_CONCRETE);   // Gravel yard
    const V3 c[4] = { { -7, -5, 0 }, { 7, -5, 0 }, { 7, 5, 0 }, { -7, 5, 0 } };
    for (int i = 0; i < 4; ++i) FenceRun(b, c[i], c[(i + 1) % 4], 2.4f);
    for (float x : { -3.0f, 2.5f }) {   // Transformers: tank, cooling fins, bushings
        b.AxisBox({ x - 1.4f, -1.6f, 0.06f }, { x + 1.4f, 1.6f, 2.6f }, { 96, 110, 100 }, MAT_PAINTED);
        for (int k = 0; k < 6; ++k) b.AxisBox({ x - 1.25f + k * 0.5f, 1.6f, 0.4f }, { x - 1.15f + k * 0.5f, 2.2f, 2.3f }, { 90, 104, 94 }, MAT_PAINTED);
        for (int k = -1; k <= 1; ++k) b.Rod({ x + k * 0.8f, 0, 2.6f }, { x + k * 0.8f, 0, 3.6f }, 0.12f, 0.08f, 8, { 120, 80, 60 }, MAT_PLASTIC);
    }
    b.Rod({ -6, 3.8f, 0 }, { -6, 3.8f, 9 }, 0.12f, 0.1f, 8, { 150, 152, 156 }, MAT_METAL);   // Gantry
    b.Rod({ 6, 3.8f, 0 }, { 6, 3.8f, 9 }, 0.12f, 0.1f, 8, { 150, 152, 156 }, MAT_METAL);
    b.AxisBox({ -6.1f, 3.7f, 8.6f }, { 6.1f, 3.9f, 8.9f }, { 150, 152, 156 }, MAT_METAL);
}

void BuildGenPortable(Builder& b) {   // Open-frame petrol generator, ~0.7 x 0.55 x 0.55
    const Col frame{ 40, 40, 42 };
    for (float x : { -0.33f, 0.33f }) for (float y : { -0.25f, 0.25f }) b.Rod({ x, y, 0 }, { x, y, 0.55f }, 0.015f, 0.015f, 6, frame, MAT_METAL);
    b.Rod({ -0.33f, -0.25f, 0.55f }, { 0.33f, -0.25f, 0.55f }, 0.015f, 0.015f, 6, frame, MAT_METAL);
    b.Rod({ -0.33f, 0.25f, 0.55f }, { 0.33f, 0.25f, 0.55f }, 0.015f, 0.015f, 6, frame, MAT_METAL);
    b.AxisBox({ -0.28f, -0.2f, 0.33f }, { 0.28f, 0.2f, 0.52f }, { 200, 40, 30 }, MAT_PAINTED);   // Tank
    b.AxisBox({ -0.25f, -0.18f, 0.05f }, { 0.15f, 0.18f, 0.32f }, { 60, 60, 64 }, MAT_METAL);    // Engine
    b.AxisBox({ 0.15f, -0.16f, 0.08f }, { 0.3f, 0.16f, 0.3f }, { 180, 180, 184 }, MAT_PLASTIC);  // Alternator
}

void BuildGenTrailer(Builder& b) {   // Enclosed set on a two-axle trailer, 4.2 x 2 x 2.3
    for (float x : { -0.6f, 0.6f }) for (float y : { -0.95f, 0.95f })
        b.Tube({ { x, y - 0.12f, 0.35f }, { x, y + 0.12f, 0.35f } }, { 0.35f, 0.35f }, 12, { 30, 30, 32 }, MAT_MATTE, true, true);
    b.AxisBox({ -2.1f, -0.85f, 0.45f }, { 2.1f, 0.85f, 0.6f }, { 50, 52, 56 }, MAT_METAL);         // Chassis
    b.AxisBox({ -2.0f, -0.95f, 0.6f }, { 1.9f, 0.95f, 2.35f }, { 222, 210, 140 }, MAT_PAINTED);    // Enclosure
    b.AxisBox({ -1.0f, -0.97f, 1.0f }, { 0.4f, 0.97f, 2.1f }, { 200, 190, 128 }, MAT_PAINTED);     // Doors
    b.Rod({ 1.4f, 0.5f, 2.35f }, { 1.4f, 0.5f, 2.9f }, 0.07f, 0.07f, 8, { 60, 60, 60 }, MAT_METAL); // Exhaust
    b.Rod({ 2.1f, 0, 0.5f }, { 3.2f, 0, 0.45f }, 0.05f, 0.05f, 6, { 50, 52, 56 }, MAT_METAL);       // Tow bar
}

void BuildGenPlant(Builder& b) {   // Containerised power plant, 12 x 2.5 x 2.9, with stacks and a fuel tank
    b.AxisBox({ -6.1f, -1.3f, 0 }, { 6.1f, 1.3f, 0.2f }, { 120, 118, 112 }, MAT_CONCRETE);
    b.AxisBox({ -6.0f, -1.25f, 0.2f }, { 6.0f, 1.25f, 3.1f }, { 70, 110, 150 }, MAT_CORRUGATED);
    for (float x : { -3.0f, 0.0f, 3.0f }) b.Rod({ x, 0.4f, 3.1f }, { x, 0.4f, 5.2f }, 0.18f, 0.16f, 10, { 70, 70, 72 }, MAT_METAL);
    b.Tube({ { -5.0f, 3.0f, 1.2f }, { 5.0f, 3.0f, 1.2f } }, { 1.0f, 1.0f }, 16, { 210, 210, 205 }, MAT_PAINTED, true, true);   // Fuel tank
}

void BuildCable(Builder& b) {
    b.Tube({ { 0, -0.5f, 0.03f }, { 0, 0.5f, 0.03f } }, { 0.03f, 0.03f }, 6, { 22, 22, 24 }, MAT_PLASTIC, false, false);
}

void BuildUtilityPole(Builder& b) {
    b.Rod({ 0, 0, 0 }, { 0, 0, 10.5f }, 0.15f, 0.11f, 8, { 104, 80, 56 }, MAT_WOOD);
    b.AxisBox({ -0.06f, -1.2f, 9.6f }, { 0.06f, 1.2f, 9.75f }, { 96, 74, 52 }, MAT_WOOD);
    for (float y : { -1.0f, 0.0f, 1.0f }) b.Rod({ 0, y, 9.75f }, { 0, y, 10.0f }, 0.04f, 0.03f, 6, { 140, 170, 160 }, MAT_PLASTIC);
}

// Barrier panels, 1 m along y.
void BuildBarrierSandbags(Builder& b) {
    const Col bag{ 172, 150, 110 };
    for (int row = 0; row < 4; ++row) {
        const float z = row * 0.2f, w = 0.62f - row * 0.06f, off = (row % 2) * 0.25f;
        for (int k = -1; k < 2; ++k) {
            const float y0 = -0.5f + off + k * 0.5f, y1 = y0 + 0.48f;
            if (y1 < -0.5f || y0 > 0.5f) continue;
            b.AxisBox({ -w * 0.5f, std::max(-0.5f, y0), z }, { w * 0.5f, std::min(0.5f, y1), z + 0.19f }, bag, MAT_SANDBAG);
        }
    }
}

void BuildBarrierChainlink(Builder& b) {
    FenceRun(b, { 0, -0.5f, 0 }, { 0, 0.5f, 0 }, 2.0f);
    b.Tube({ { 0, -0.5f, 2.15f }, { 0, -0.25f, 2.25f }, { 0, 0.0f, 2.12f }, { 0, 0.25f, 2.25f }, { 0, 0.5f, 2.15f } }, { 0.012f, 0.012f, 0.012f, 0.012f, 0.012f }, 4, { 150, 150, 155 }, MAT_METAL, false, false);
}

void BuildBarrierWood(Builder& b) {
    const Col post{ 120, 92, 62 };
    b.AxisBox({ -0.05f, -0.05f, 0 }, { 0.05f, 0.05f, 1.9f }, post, MAT_WOOD);
    for (float z : { 0.3f, 1.5f }) b.AxisBox({ 0.05f, -0.5f, z }, { 0.09f, 0.5f, z + 0.09f }, post, MAT_WOOD);   // Rails
    for (int k = 0; k < 7; ++k) {   // Boards
        const float y = -0.5f + k * (1.0f / 7.0f);
        b.AxisBox({ 0.09f, y + 0.004f, 0.05f }, { 0.11f, y + 1.0f / 7.0f - 0.004f, 1.85f - 0.04f * (k % 2) }, { 168, 128, 84 }, MAT_WOOD);
    }
}

void BuildBarrierPalisade(Builder& b) {
    for (int k = 0; k < 5; ++k) {
        const float y = -0.4f + k * 0.2f, h = 2.5f + 0.15f * ((k * 7) % 3);
        b.Tube({ { 0, y, 0 }, { 0, y, h }, { 0, y, h + 0.35f } }, { 0.1f, 0.095f, 0.005f }, 8, { 118, 88, 58 }, MAT_WOOD, false, true);
    }
    b.Rod({ -0.12f, -0.5f, 0.8f }, { -0.12f, 0.5f, 0.8f }, 0.04f, 0.04f, 6, { 96, 78, 56 }, MAT_CORD, false);
    b.Rod({ -0.12f, -0.5f, 1.9f }, { -0.12f, 0.5f, 1.9f }, 0.04f, 0.04f, 6, { 96, 78, 56 }, MAT_CORD, false);
}

void BuildBarrierSheet(Builder& b) {
    b.AxisBox({ -0.02f, -0.5f, 0 }, { 0.02f, 0.5f, 2.3f }, { 150, 152, 150 }, MAT_CORRUGATED);
    b.AxisBox({ -0.1f, -0.04f, 0 }, { -0.02f, 0.04f, 2.45f }, { 80, 82, 86 }, MAT_METAL);   // Post
    std::vector<V3> coil; std::vector<float> rad;   // Razor wire coil along the top
    for (int k = 0; k <= 48; ++k) {
        const float t = k / 48.0f, a = t * 2.0f * kPi * 6.0f;
        coil.push_back({ std::cos(a) * 0.22f, -0.5f + t, 2.55f + std::sin(a) * 0.22f });
        rad.push_back(0.008f);
    }
    b.Tube(coil, rad, 4, { 175, 178, 182 }, MAT_METAL, false, false);
}

void BuildBarrierConcrete(Builder& b) {   // Jersey barrier: wide foot, sloped face, narrow top, 0.81 m high
    b.Prism({ 0, 0, 0 }, X, Z, Y, { { -0.30f, 0.0f }, { 0.30f, 0.0f }, { 0.30f, 0.08f }, { 0.18f, 0.33f }, { 0.08f, 0.81f }, { -0.08f, 0.81f }, { -0.18f, 0.33f }, { -0.30f, 0.08f } },
            0.495f, { 186, 184, 178 }, MAT_CONCRETE);
}

ItemModels Build() {
    ItemModels m;
    Builder b{ m.vertices };
    void (*builders[IM_COUNT])(Builder&) = {
        BuildShadow, BuildBottle, BuildWaterCase, BuildCan, BuildFoodCase, BuildAmmoBox, BuildAmmoCan, BuildCartridge,
        BuildHandgun, BuildShotgun, BuildRifle, BuildBowHomemade, BuildBowHunting, BuildCrossbow, BuildArrow,
        BuildKnife, BuildHammer, BuildBat, BuildSpear, BuildCrowbar, BuildMachete, BuildAxe,
        BuildStreetLight, BuildLightPool, BuildSubstation, BuildGenPortable, BuildGenTrailer, BuildGenPlant, BuildCable, BuildUtilityPole,
        BuildBarrierSandbags, BuildBarrierChainlink, BuildBarrierWood, BuildBarrierPalisade, BuildBarrierSheet, BuildBarrierConcrete,
    };
    for (int i = 0; i < IM_COUNT; ++i) {
        m.models[i].first = (std::uint32_t)m.vertices.size();
        builders[i](b);
        ItemModel& im = m.models[i];
        im.count = (std::uint32_t)m.vertices.size() - im.first;
        for (int a = 0; a < 3; ++a) { im.lo[a] = 1e9f; im.hi[a] = -1e9f; }
        for (std::uint32_t k = im.first; k < im.first + im.count; ++k) {
            const float c[3] = { m.vertices[k].x, m.vertices[k].y, m.vertices[k].z };
            for (int a = 0; a < 3; ++a) { im.lo[a] = std::min(im.lo[a], c[a]); im.hi[a] = std::max(im.hi[a], c[a]); }
        }
    }
    return m;
}

// Deterministic per pile.
struct Rng {
    std::uint32_t s;
    explicit Rng(unsigned seed) : s(seed * 2654435761u + 0x9E3779B9u) { Next(); }
    std::uint32_t Next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float F() { return (Next() >> 8) * (1.0f / 16777216.0f); }        // [0, 1)
    float S() { return F() * 2.0f - 1.0f; }                           // [-1, 1)
};

void SetTint(ItemPlacement& p, std::uint8_t r, std::uint8_t g, std::uint8_t b) { p.tint[0] = r; p.tint[1] = g; p.tint[2] = b; }

// Brands: label/print colours.
const std::uint8_t kWaterBrands[][3] = { { 28, 92, 196 }, { 210, 40, 46 }, { 34, 140, 84 }, { 18, 150, 190 } };
const std::uint8_t kCanLabels[][3] = { { 196, 30, 36 }, { 230, 140, 30 }, { 40, 110, 50 }, { 30, 70, 150 }, { 225, 195, 40 }, { 120, 40, 90 }, { 230, 230, 225 } };
const std::uint8_t kAmmoBrands[][3] = { { 30, 110, 60 }, { 190, 40, 30 }, { 30, 60, 140 }, { 230, 150, 30 } };
const std::uint8_t kFletch[][3] = { { 210, 40, 40 }, { 240, 200, 30 }, { 40, 120, 210 }, { 240, 240, 235 }, { 250, 110, 20 } };
const std::uint8_t kFoodPrint[][3] = { { 180, 40, 30 }, { 30, 90, 160 }, { 40, 120, 60 }, { 200, 120, 20 } };

// A stack of boxes (sx x sy footprint, sz high) in layers of nx by ny, up to maxLayers, then another stack beside.
void Stack(std::vector<ItemPlacement>& out, int count, std::uint8_t model, float sx, float sy, float sz, int nx, int ny, int maxLayers,
           float ox, float oy, Rng& r, const std::uint8_t* tint) {
    const int perLayer = nx * ny, perStack = perLayer * maxLayers;
    for (int i = 0; i < count; ++i) {
        const int stack = i / perStack, k = i % perStack, layer = k / perLayer, cell = k % perLayer;
        ItemPlacement p; p.model = model;
        p.x = ox + stack * (nx * sx + 0.12f) + ((cell % nx) - (nx - 1) * 0.5f) * (sx + 0.004f) + r.S() * 0.012f;
        p.y = oy + ((cell / nx) - (ny - 1) * 0.5f) * (sy + 0.004f) + r.S() * 0.012f;
        p.z = layer * sz;
        p.yaw = r.S() * 0.05f;
        if (tint) SetTint(p, tint[0], tint[1], tint[2]);
        out.push_back(p);
    }
}

void LayoutAmmo(std::vector<ItemPlacement>& out, float rounds, float ox, float oy, Rng& r) {
    int left = (int)std::lround(std::max(0.0f, rounds));
    const std::uint8_t* brand = kAmmoBrands[r.Next() % 4];
    const int cans = left >= 1000 ? std::min(24, left / 500) : 0;
    left -= cans * 500;
    const int boxes = std::min(36, left / 50 + (left % 50 >= 25 ? 1 : 0));   // A box that's at least half full
    left = boxes * 50 >= left ? 0 : left - boxes * 50;
    Stack(out, cans, IM_AMMO_CAN, 0.30f, 0.155f, 0.19f, 2, 3, 2, ox, oy, r, nullptr);
    const float bx = ox + (cans > 0 ? 0.42f + ((cans - 1) / 12) * 0.72f : 0.0f);
    Stack(out, boxes, IM_AMMO_BOX, 0.11f, 0.075f, 0.045f, 3, 3, 4, bx, oy, r, brand);
    const int loose = std::min(12, left);
    for (int i = 0; i < loose; ++i) {   // Loose rounds
        ItemPlacement p; p.model = IM_CARTRIDGE;
        const float a = r.F() * 6.2832f, d = 0.03f + r.F() * 0.12f;
        p.x = bx + (boxes > 0 ? 0.2f : 0.0f) + std::cos(a) * d; p.y = oy + std::sin(a) * d; p.yaw = r.F() * 6.2832f;
        out.push_back(p);
    }
}

void LayoutArrows(std::vector<ItemPlacement>& out, float count, float ox, float oy, float baseYaw, Rng& r) {
    const int n = std::min(60, (int)std::lround(std::max(0.0f, count)));
    const std::uint8_t* f = kFletch[r.Next() % 5];
    for (int i = 0; i < n; ++i) {
        ItemPlacement p; p.model = IM_ARROW;
        const int layer = i / 10;
        const float across = ((i % 10) - 4.5f) * 0.011f + r.S() * 0.004f;
        p.yaw = baseYaw + r.S() * 0.06f;
        p.x = ox - std::sin(baseYaw) * across + std::cos(baseYaw) * r.S() * 0.03f;
        p.y = oy + std::cos(baseYaw) * across + std::sin(baseYaw) * r.S() * 0.03f;
        p.z = layer * 0.009f;
        SetTint(p, f[0], f[1], f[2]);
        out.push_back(p);
    }
}

} // namespace

const ItemModels& GetItemModels() {
    static const ItemModels models = Build();
    return models;
}

void LayoutPile(int type, int kind, float amount, unsigned seed, std::vector<ItemPlacement>& out, float& radius, float& height) {
    const size_t start = out.size();
    Rng r(seed);
    const float yaw = r.F() * 6.2832f;
    auto single = [&](std::uint8_t model) {
        ItemPlacement p; p.model = model; p.yaw = yaw;
        out.push_back(p);
    };
    switch (type) {
    case RES_WATER: {
        const float days = std::max(0.0f, amount);
        const std::uint8_t* brand = kWaterBrands[r.Next() % 4];
        int cases = 0, bottles = 0;
        if (days <= 6.0f) bottles = std::clamp((int)std::ceil(days * 2.0f), 1, 12);   // 1.5 litre: half a person-day each
        else { cases = std::clamp((int)std::lround(days / 4.0f), 1, 60); bottles = std::clamp((int)std::ceil(std::max(0.0f, days - cases * 4.0f) * 2.0f), 0, 7); }
        Stack(out, cases, IM_WATER_CASE, 0.40f, 0.27f, 0.215f, 2, 3, 5, 0.0f, 0.0f, r, brand);
        const float by = cases > 0 ? -0.55f : 0.0f;
        for (int i = 0; i < bottles; ++i) {
            ItemPlacement p; p.model = IM_BOTTLE;
            p.x = ((i % 4) - 1.5f) * 0.098f + r.S() * 0.01f; p.y = by - (i / 4) * 0.098f + r.S() * 0.01f; p.yaw = r.F() * 6.2832f;
            if (bottles > 3 && r.F() < 0.2f) {   // One knocked over
                p.tilt = 1.5708f; p.z = 0.045f; p.y -= 0.18f;
            }
            SetTint(p, brand[0], brand[1], brand[2]);
            out.push_back(p);
        }
        break;
    }
    case RES_FOOD: {
        const float days = std::max(0.0f, amount);
        int cases = 0, cans = 0;
        if (days <= 4.0f) cans = std::clamp((int)std::ceil(days * 3.0f), 1, 12);   // Three cans a person-day
        else { cases = std::clamp((int)std::lround(days / 4.0f), 1, 60); cans = std::clamp((int)std::ceil(std::max(0.0f, days - cases * 4.0f) * 3.0f), 0, 6); }
        Stack(out, cases, IM_FOOD_CASE, 0.32f, 0.24f, 0.125f, 2, 2, 6, 0.0f, 0.0f, r, kFoodPrint[r.Next() % 4]);
        // Cans in a pyramid: rows of 4, 3, 2, 1 (then another pyramid beside).
        const float cy = cases > 0 ? -0.42f : 0.0f;
        int placed = 0;
        for (int pyr = 0; placed < cans; ++pyr)
            for (int row = 0; row < 4 && placed < cans; ++row)
                for (int k = 0; k < 4 - row && placed < cans; ++k, ++placed) {
                    ItemPlacement p; p.model = IM_CAN;
                    p.x = pyr * 0.42f + (k - (3 - row) * 0.5f) * 0.086f + r.S() * 0.004f; p.y = cy + r.S() * 0.006f; p.z = row * 0.112f;
                    p.yaw = r.F() * 6.2832f;
                    const std::uint8_t* l = kCanLabels[r.Next() % 7];
                    SetTint(p, l[0], l[1], l[2]);
                    out.push_back(p);
                }
        break;
    }
    case RES_AMMO:
        LayoutAmmo(out, amount, 0.0f, 0.0f, r);
        break;
    case RES_ARROWS:
        LayoutArrows(out, amount, 0.0f, 0.0f, yaw, r);
        break;
    case RES_GUN:
        single(kind == GUN_SHOTGUN ? IM_SHOTGUN : kind == GUN_RIFLE ? IM_RIFLE : IM_HANDGUN);
        if (amount >= 1.0f) LayoutAmmo(out, amount, std::cos(yaw + 1.6f) * 0.3f, std::sin(yaw + 1.6f) * 0.3f, r);   // Its rounds beside it
        break;
    case RES_BOW:
        single(kind == BOW_HOMEMADE ? IM_BOW_HOMEMADE : kind == BOW_CROSSBOW ? IM_CROSSBOW : IM_BOW_HUNTING);
        if (amount >= 1.0f) LayoutArrows(out, amount, std::cos(yaw - 1.5708f) * 0.35f, std::sin(yaw - 1.5708f) * 0.35f, yaw + r.S() * 0.3f, r);
        break;
    case RES_MELEE: {
        static const std::uint8_t models[MW_TYPE_COUNT] = { IM_KNIFE, IM_KNIFE, IM_HAMMER, IM_BAT, IM_SPEAR, IM_CROWBAR, IM_MACHETE, IM_AXE };
        single(kind >= 0 && kind < MW_TYPE_COUNT ? models[kind] : IM_BAT);
        break;
    }
    default:
        single(IM_FOOD_CASE);
        break;
    }
    radius = 0.1f; height = 0.0f;
    for (size_t i = start; i < out.size(); ++i) {
        const ItemFootprint f = FootprintOf(out[i]);
        radius = std::max(radius, std::sqrt(f.cx * f.cx + f.cy * f.cy) + std::sqrt(f.hx * f.hx + f.hy * f.hy));
        height = std::max(height, f.top);
    }
}

ItemFootprint FootprintOf(const ItemPlacement& p) {
    const ItemModel& m = GetItemModels().models[p.model];
    // Tilt about x turns the box's y-z corners.
    const float ct = std::cos(p.tilt), st = std::sin(p.tilt);
    float y0 = 1e9f, y1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
    for (float y : { m.lo[1], m.hi[1] })
        for (float z : { m.lo[2], m.hi[2] }) {
            const float ty = y * ct - z * st, tz = y * st + z * ct;
            y0 = std::min(y0, ty); y1 = std::max(y1, ty); z0 = std::min(z0, tz); z1 = std::max(z1, tz);
        }
    const float mx = (m.lo[0] + m.hi[0]) * 0.5f, my = (y0 + y1) * 0.5f, c = std::cos(p.yaw), s = std::sin(p.yaw);
    return { p.x + mx * c - my * s, p.y + mx * s + my * c, (m.hi[0] - m.lo[0]) * 0.5f, (y1 - y0) * 0.5f, p.z + z0, p.z + z1 };
}

} // namespace render
