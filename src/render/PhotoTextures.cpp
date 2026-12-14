#include "PhotoTextures.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <thread>

namespace render {
namespace {

constexpr float kPi = 3.14159265f;

inline std::uint32_t Hash(std::uint32_t a, std::uint32_t b, std::uint32_t c = 0) {
    std::uint32_t h = a * 0x8da6b343u ^ b * 0xd8163841u ^ c * 0xcb1ab31fu ^ 0x9e3779b9u;
    h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12; h *= 0x297a2d39u; h ^= h >> 15;
    return h;
}
inline float H01(std::uint32_t a, std::uint32_t b, std::uint32_t c = 0) { return (Hash(a, b, c) >> 8) * (1.0f / 16777216.0f); }
inline int Wrap(int i, int n) { i %= n; return i < 0 ? i + n : i; }
inline float Fract(float x) { return x - std::floor(x); }
inline float Clamp01(float x) { return std::clamp(x, 0.0f, 1.0f); }
inline float SmoothStep(float a, float b, float x) { const float t = Clamp01((x - a) / (b - a)); return t * t * (3 - 2 * t); }
inline float Mix(float a, float b, float t) { return a + (b - a) * t; }
inline float Quintic(float t) { return t * t * t * (t * (t * 6 - 15) + 10); }

// Periodic value noise: u, v in tiles (one tile = 0..1), fx x fy lattice cells per tile, so it repeats every tile.
float VNoise2(float u, float v, int fx, int fy, std::uint32_t seed) {
    const float x = u * fx, y = v * fy;
    const float x0f = std::floor(x), y0f = std::floor(y);
    const float tx = Quintic(x - x0f), ty = Quintic(y - y0f);
    const int x0 = (int)x0f, y0 = (int)y0f;
    const int xa = Wrap(x0, fx), xb = Wrap(x0 + 1, fx), ya = Wrap(y0, fy), yb = Wrap(y0 + 1, fy);
    const float a = H01(xa, ya, seed), b = H01(xb, ya, seed), c = H01(xa, yb, seed), d = H01(xb, yb, seed);
    return a + (b - a) * tx + (c - a) * ty + (a - b - c + d) * tx * ty;
}
float VNoise(float u, float v, int f, std::uint32_t seed) { return VNoise2(u, v, f, f, seed); }
float Fbm2(float u, float v, int fx, int fy, int octaves, std::uint32_t seed, float gain = 0.5f) {
    float sum = 0, amp = 1, norm = 0;
    for (int o = 0; o < octaves; ++o) { sum += amp * VNoise2(u, v, fx << o, fy << o, seed + o * 1013u); norm += amp; amp *= gain; }
    return sum / norm;
}
float Fbm(float u, float v, int f, int octaves, std::uint32_t seed, float gain = 0.5f) { return Fbm2(u, v, f, f, octaves, seed, gain); }

// Periodic cellular noise: distances (in cells) to the nearest and second-nearest feature point, and the nearest's id.
struct Cell { float f1 = 9, f2 = 9; std::uint32_t id = 0; float dx = 0, dy = 0; };
Cell Worley(float u, float v, int freq, std::uint32_t seed, float jitter = 0.9f) {
    const float x = u * freq, y = v * freq;
    const int cx = (int)std::floor(x), cy = (int)std::floor(y);
    Cell c;
    for (int j = -1; j <= 1; ++j)
        for (int i = -1; i <= 1; ++i) {
            const int gx = cx + i, gy = cy + j, wx = Wrap(gx, freq), wy = Wrap(gy, freq);
            const float px = gx + 0.5f + (H01(wx, wy, seed) - 0.5f) * jitter, py = gy + 0.5f + (H01(wx, wy, seed + 7) - 0.5f) * jitter;
            const float dx = x - px, dy = y - py, d = std::sqrt(dx * dx + dy * dy);
            if (d < c.f1) { c.f2 = c.f1; c.f1 = d; c.id = Hash(wx, wy, seed + 3); c.dx = dx; c.dy = dy; }
            else if (d < c.f2) c.f2 = d;
        }
    return c;
}

struct Rgb { float r, g, b; };
Rgb operator*(Rgb c, float k) { return { c.r * k, c.g * k, c.b * k }; }
Rgb operator+(Rgb a, Rgb b) { return { a.r + b.r, a.g + b.g, a.b + b.b }; }
Rgb MixC(Rgb a, Rgb b, float t) { return { Mix(a.r, b.r, t), Mix(a.g, b.g, t), Mix(a.b, b.b, t) }; }

// One material being painted: colour (sRGB 0..1), coverage, height (0..1), roughness, optional explicit normals.
struct Canvas {
    int n;
    std::vector<Rgb> col;
    std::vector<float> alpha, height, rough, nx, ny;
    bool explicitNormals = false, tiles = true;
    float bump = 2.0f, aoStrength = 1.5f;
    explicit Canvas(int size) : n(size), col((size_t)size * size, { 0.5f, 0.5f, 0.5f }), alpha((size_t)size * size, 1.0f),
                                height((size_t)size * size, 0.5f), rough((size_t)size * size, 0.8f) {}
    size_t At(int x, int y) const { return (size_t)Wrap(y, n) * n + Wrap(x, n); }
    template <class Fn> void Each(Fn fn) {   // fn(index, u, v)
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) fn((size_t)y * n + x, (x + 0.5f) / n, (y + 0.5f) / n);
    }
};

// Paints a pointed leaf-like shape (or a plain ellipse with point = 0) centred at (cx, cy) pixels, half-length a along
// angle ang and half-width b. fn(index, s, t) gets coordinates along (-1..1) and across (-1..1) the shape.
template <class Fn>
void Splat(Canvas& c, float cx, float cy, float a, float b, float ang, float point, Fn fn) {
    const float ca = std::cos(ang), sa = std::sin(ang), r = std::max(a, b) + 1;
    for (int y = (int)std::floor(cy - r); y <= (int)std::ceil(cy + r); ++y)
        for (int x = (int)std::floor(cx - r); x <= (int)std::ceil(cx + r); ++x) {
            if (!c.tiles && (x < 0 || y < 0 || x >= c.n || y >= c.n)) continue;
            const float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            const float s = (dx * ca + dy * sa) / a, t = (-dx * sa + dy * ca) / b;
            const float width = point > 0 ? std::pow(std::max(0.0f, 1 - s * s), 0.5f + point) : std::sqrt(std::max(0.0f, 1 - s * s));
            if (std::abs(s) >= 1 || std::abs(t) >= width) continue;
            fn(c.At(x, y), s, width > 0 ? t / width : 0.0f);
        }
}
// A line of width w pixels from (x0, y0) to (x1, y1). fn(index, along 0..1, across -1..1).
template <class Fn>
void Line(Canvas& c, float x0, float y0, float x1, float y1, float w, Fn fn) {
    const float dx = x1 - x0, dy = y1 - y0, len = std::max(0.01f, std::sqrt(dx * dx + dy * dy));
    const float r = w * 0.5f + 1;
    const int xa = (int)std::floor(std::min(x0, x1) - r), xb = (int)std::ceil(std::max(x0, x1) + r);
    const int ya = (int)std::floor(std::min(y0, y1) - r), yb = (int)std::ceil(std::max(y0, y1) + r);
    for (int y = ya; y <= yb; ++y)
        for (int x = xa; x <= xb; ++x) {
            if (!c.tiles && (x < 0 || y < 0 || x >= c.n || y >= c.n)) continue;
            const float px = x + 0.5f - x0, py = y + 0.5f - y0;
            const float t = std::clamp((px * dx + py * dy) / (len * len), 0.0f, 1.0f);
            const float ex = px - dx * t, ey = py - dy * t, d = std::sqrt(ex * ex + ey * ey);
            if (d > w * 0.5f) continue;
            fn(c.At(x, y), t, (ex * -dy + ey * dx) / len / (w * 0.5f));
        }
}

// ---------------------------------------------------------------------------------------------------- materials

void Asphalt(Canvas& c) {
    c.bump = 2.5f;
    c.Each([&](size_t i, float u, float v) {
        const float big = Fbm(u, v, 4, 5, 11);
        Rgb base = Rgb{ 0.27f, 0.27f, 0.28f } * (0.82f + 0.36f * big);
        const Cell s = Worley(u, v, 150, 12);
        const float stone = SmoothStep(0.42f, 0.22f, s.f1);
        const float shade = H01(s.id, 1) - 0.45f;
        base = base + Rgb{ 1, 1, 1 } * (shade * 0.22f * stone);
        if (H01(s.id, 2) > 0.93f) base = MixC(base, { 0.55f, 0.50f, 0.45f }, stone * 0.7f);   // Pale quartz chips
        float h = 0.45f + 0.4f * stone + 0.1f * VNoise(u, v, 256, 13);
        float r = 0.86f;
        const float tar = SmoothStep(0.64f, 0.70f, Fbm(u, v, 5, 4, 14));
        base = MixC(base, base * 0.55f, tar * 0.8f); r = Mix(r, 0.45f, tar * 0.8f); h = Mix(h, 0.5f, tar * 0.8f);
        const Cell k = Worley(u, v, 5, 15);
        const float crack = SmoothStep(0.035f, 0.0f, k.f2 - k.f1) * SmoothStep(0.5f, 0.6f, Fbm(u, v, 3, 3, 16));
        base = MixC(base, base * 0.35f, crack); h -= crack * 0.5f;
        c.col[i] = base; c.height[i] = h; c.rough[i] = r;
    });
}

void Concrete(Canvas& c) {   // Sidewalk: 1.5 m slabs (two per 3 m tile), broom finish across the walk
    c.bump = 2.0f;
    c.Each([&](size_t i, float u, float v) {
        Rgb base = Rgb{ 0.66f, 0.64f, 0.60f } * (0.88f + 0.2f * Fbm(u, v, 6, 5, 21));
        base = base * (0.96f + 0.08f * VNoise2(u, v, 4, 220, 22));   // Broom lines
        const Cell p = Worley(u, v, 260, 23);
        const float pit = SmoothStep(0.25f, 0.1f, p.f1) * (H01(p.id, 1) > 0.6f ? 1.0f : 0.0f);
        base = base * (1.0f - 0.25f * pit);
        const float stain = SmoothStep(0.6f, 0.75f, Fbm(u, v, 3, 4, 24));
        base = MixC(base, base * 0.72f, stain * 0.6f);
        const float ju = std::min(Fract(u * 2), 1 - Fract(u * 2)) * 1.5f, jv = std::min(Fract(v * 2), 1 - Fract(v * 2)) * 1.5f;
        const float joint = SmoothStep(0.012f, 0.004f, std::min(ju, jv));
        base = MixC(base, base * 0.45f, joint);
        c.col[i] = base; c.height[i] = 0.6f + 0.1f * VNoise(u, v, 128, 25) - 0.4f * pit - 0.6f * joint; c.rough[i] = 0.82f;
    });
}

void Grass(Canvas& c) {
    c.bump = 3.0f; c.aoStrength = 2.0f;
    c.Each([&](size_t i, float u, float v) {
        const float patch = Fbm(u, v, 3, 4, 31);
        c.col[i] = MixC({ 0.10f, 0.15f, 0.05f }, { 0.20f, 0.20f, 0.08f }, patch);
        c.height[i] = 0.2f; c.rough[i] = 0.92f;
    });
    const int blades = c.n * c.n / 6;
    for (int k = 0; k < blades; ++k) {
        const float x = H01(k, 1, 32) * c.n, y = H01(k, 2, 32) * c.n, ang = H01(k, 3, 32) * 2 * kPi;
        const float len = 5 + 9 * H01(k, 4, 32);
        const float u = x / c.n, v = y / c.n;
        const float dry = SmoothStep(0.55f, 0.75f, Fbm(u, v, 3, 4, 33));
        Rgb green = MixC({ 0.16f, 0.30f, 0.07f }, { 0.34f, 0.45f, 0.13f }, H01(k, 5, 32));
        green = MixC(green, { 0.48f, 0.44f, 0.22f }, dry * 0.8f);
        const float top = 0.5f + 0.5f * H01(k, 6, 32);
        Line(c, x, y, x + std::cos(ang) * len, y + std::sin(ang) * len, 1.3f, [&](size_t i, float t, float) {
            c.col[i] = green * (0.75f + 0.45f * t);
            c.height[i] = std::max(c.height[i], 0.3f + top * 0.7f * t);
        });
    }
}

void ForestFloor(Canvas& c) {
    c.bump = 3.0f; c.aoStrength = 2.0f;
    c.Each([&](size_t i, float u, float v) {
        c.col[i] = Rgb{ 0.17f, 0.12f, 0.08f } * (0.8f + 0.4f * Fbm(u, v, 8, 4, 41));
        c.height[i] = 0.1f; c.rough[i] = 0.9f;
    });
    static const Rgb leafCols[] = { { 0.45f, 0.27f, 0.12f }, { 0.55f, 0.36f, 0.15f }, { 0.36f, 0.22f, 0.11f }, { 0.60f, 0.45f, 0.20f },
                                    { 0.30f, 0.20f, 0.12f }, { 0.50f, 0.22f, 0.10f }, { 0.40f, 0.36f, 0.18f } };
    const int leaves = c.n * c.n / 90;
    for (int k = 0; k < leaves; ++k) {
        const float x = H01(k, 1, 42) * c.n, y = H01(k, 2, 42) * c.n, ang = H01(k, 3, 42) * 2 * kPi;
        const float a = 4 + 5 * H01(k, 4, 42), b = a * (0.35f + 0.2f * H01(k, 5, 42));
        const Rgb lc = leafCols[Hash(k, 6, 42) % 7] * (0.75f + 0.45f * H01(k, 7, 42));
        const float layer = 0.2f + 0.8f * (float)k / leaves;
        Splat(c, x, y, a, b, ang, 0.6f, [&](size_t i, float s, float t) {
            const float rib = SmoothStep(0.12f, 0.0f, std::abs(t));
            c.col[i] = lc * (0.85f + 0.15f * (1 - std::abs(t)) + 0.15f * rib);
            c.height[i] = layer + 0.05f * (1 - std::abs(t));
            c.rough[i] = 0.75f;
            (void)s;
        });
    }
    for (int k = 0; k < c.n / 3; ++k) {   // Twigs
        const float x = H01(k, 1, 43) * c.n, y = H01(k, 2, 43) * c.n, ang = H01(k, 3, 43) * 2 * kPi, len = 15 + 40 * H01(k, 4, 43);
        Line(c, x, y, x + std::cos(ang) * len, y + std::sin(ang) * len, 1.6f, [&](size_t i, float, float) {
            c.col[i] = { 0.22f, 0.16f, 0.10f }; c.height[i] = 1.0f;
        });
    }
    c.Each([&](size_t i, float u, float v) {   // Moss
        const float moss = SmoothStep(0.62f, 0.72f, Fbm(u, v, 4, 4, 44));
        c.col[i] = MixC(c.col[i], Rgb{ 0.18f, 0.26f, 0.08f } * (0.8f + 0.4f * VNoise(u, v, 128, 45)), moss * 0.8f);
    });
}

void Dirt(Canvas& c) {
    c.bump = 3.0f;
    c.Each([&](size_t i, float u, float v) {
        Rgb base = Rgb{ 0.38f, 0.29f, 0.20f } * (0.78f + 0.4f * Fbm(u, v, 5, 6, 51));
        const Cell p = Worley(u, v, 70, 52);
        const float peb = SmoothStep(0.35f, 0.2f, p.f1) * (H01(p.id, 1) > 0.55f ? 1.0f : 0.0f);
        base = MixC(base, Rgb{ 0.50f, 0.46f, 0.40f } * (0.7f + 0.5f * H01(p.id, 2)), peb);
        c.col[i] = base; c.height[i] = 0.4f + 0.2f * Fbm(u, v, 16, 4, 53) + 0.35f * peb; c.rough[i] = 0.95f;
    });
}

void Sand(Canvas& c) {
    c.bump = 1.5f;
    c.Each([&](size_t i, float u, float v) {
        const float ripple = 0.5f + 0.5f * std::sin((v + 0.04f * Fbm(u, v, 4, 3, 61)) * 2 * kPi * 24);
        c.col[i] = Rgb{ 0.74f, 0.66f, 0.50f } * (0.88f + 0.12f * VNoise(u, v, 256, 62) + 0.08f * Fbm(u, v, 4, 4, 63));
        c.height[i] = 0.35f + 0.3f * ripple + 0.15f * VNoise(u, v, 256, 64); c.rough[i] = 0.95f;
    });
}

void Rock(Canvas& c) {
    c.bump = 4.0f;
    c.Each([&](size_t i, float u, float v) {
        const float n = Fbm(u, v, 4, 6, 71);
        const float ridged = 1 - std::abs(2 * n - 1);
        Rgb base = Rgb{ 0.47f, 0.46f, 0.43f } * (0.7f + 0.5f * ridged);
        const Cell k = Worley(u, v, 6, 72);
        const float crack = SmoothStep(0.05f, 0.0f, k.f2 - k.f1);
        base = MixC(base, base * 0.4f, crack);
        const float lichen = SmoothStep(0.66f, 0.72f, Fbm(u, v, 12, 3, 73));
        base = MixC(base, { 0.55f, 0.56f, 0.42f }, lichen * 0.6f);
        c.col[i] = base; c.height[i] = ridged - 0.4f * crack; c.rough[i] = 0.8f;
    });
}

void Brick(Canvas& c) {   // 8 bricks across and 26 courses up a 1.72 m tile, running bond
    c.bump = 5.0f; c.aoStrength = 2.0f;
    static const Rgb reds[] = { { 0.55f, 0.24f, 0.17f }, { 0.62f, 0.30f, 0.20f }, { 0.45f, 0.20f, 0.15f }, { 0.66f, 0.38f, 0.26f }, { 0.50f, 0.27f, 0.20f } };
    const float bw = c.n / 8.0f, bh = c.n / 26.0f;
    c.Each([&](size_t i, float u, float v) {
        const int row = (int)std::floor(v * 26);
        const float bu = u * 8 + (row & 1) * 0.5f;
        const int col = Wrap((int)std::floor(bu), 8);
        const float fu = Fract(bu), fv = Fract(v * 26);
        const float edge = std::min(std::min(fu, 1 - fu) * bw, std::min(fv, 1 - fv) * bh) - 0.6f * VNoise(u, v, 96, 81);
        const float brick = SmoothStep(1.0f, 2.2f, edge);
        const std::uint32_t id = Hash(col, Wrap(row, 26), 82);
        Rgb b = reds[id % 5] * (0.85f + 0.3f * H01(id, 1)) * (0.9f + 0.2f * VNoise(u, v, 160, 83));
        if (H01(id, 2) > 0.9f) b = b * 0.7f;   // Over-fired brick
        const Rgb mortar = Rgb{ 0.68f, 0.66f, 0.62f } * (0.9f + 0.15f * VNoise(u, v, 200, 84));
        c.col[i] = MixC(mortar, b, brick);
        c.height[i] = 0.25f + 0.65f * brick + 0.08f * VNoise(u, v, 256, 85) * brick;
        c.rough[i] = Mix(0.95f, 0.85f, brick);
    });
}

void Siding(Canvas& c) {   // Vinyl lap siding, near white (tinted per house), 10 boards up a 2 m tile
    c.bump = 7.0f; c.aoStrength = 2.5f;
    c.Each([&](size_t i, float u, float v) {
        const float fv = Fract(v * 10);
        const float grain = VNoise2(u, v, 6, 300, 91);
        c.col[i] = Rgb{ 0.86f, 0.86f, 0.85f } * (0.95f + 0.05f * grain) * (0.97f + 0.03f * Fbm(u, v, 3, 3, 92));
        c.height[i] = (1 - fv) * 0.8f + 0.05f * grain - (fv > 0.97f ? 0.4f : 0.0f);
        c.rough[i] = 0.55f;
    });
}

void Stucco(Canvas& c) {
    c.bump = 3.0f;
    c.Each([&](size_t i, float u, float v) {
        const Cell b = Worley(u, v, 120, 101);
        const float blob = SmoothStep(0.6f, 0.1f, b.f1);
        const float n = Fbm(u, v, 32, 4, 102);
        c.col[i] = Rgb{ 0.84f, 0.83f, 0.80f } * (0.92f + 0.08f * n + 0.04f * blob) * (0.96f + 0.06f * Fbm(u, v, 3, 3, 103));
        c.height[i] = 0.3f + 0.4f * blob + 0.3f * n; c.rough[i] = 0.92f;
    });
}

void Shingles(Canvas& c) {   // Asphalt shingles: 14 rows up a 2 m tile (v runs up the slope), 6 tabs a row, staggered
    c.bump = 5.0f; c.aoStrength = 2.5f;
    c.Each([&](size_t i, float u, float v) {
        const int row = (int)std::floor(v * 14);
        const float tu = u * 6 + (row & 1) * 0.5f + (H01(Wrap(row, 14), 1, 111) - 0.5f) * 0.0f;
        const int tab = Wrap((int)std::floor(tu), 6);
        const float fu = Fract(tu), fv = Fract(v * 14);
        const std::uint32_t id = Hash(tab, Wrap(row, 14), 112);
        const float slot = SmoothStep(0.012f, 0.022f, std::min(fu, 1 - fu));
        const float granule = VNoise(u, v, 512, 113) * 0.5f + VNoise(u, v, 256, 114) * 0.5f;
        float shade = (0.82f + 0.3f * H01(id, 1)) * (0.85f + 0.3f * granule);
        shade *= Mix(0.45f, 1.0f, SmoothStep(0.0f, 0.12f, fv));   // Shadow under the row above
        c.col[i] = Rgb{ 0.56f, 0.56f, 0.55f } * shade * Mix(0.35f, 1.0f, slot);
        c.height[i] = (1 - fv) * 0.7f + 0.15f * granule - (1 - slot) * 0.4f;
        c.rough[i] = 0.88f;
    });
}

void RoofFlat(Canvas& c) {
    c.bump = 3.0f;
    c.Each([&](size_t i, float u, float v) {
        const Cell g = Worley(u, v, 170, 121);
        const float stone = SmoothStep(0.55f, 0.25f, g.f1);
        Rgb base = Rgb{ 0.60f, 0.59f, 0.57f } * (0.7f + 0.45f * H01(g.id, 1) * stone + 0.15f * Fbm(u, v, 4, 4, 122));
        const float seam = SmoothStep(0.006f, 0.0f, std::min(Fract(u * 4), 1 - Fract(u * 4)) / 4.0f);
        base = MixC(base, base * 0.6f, seam);
        const float stain = SmoothStep(0.6f, 0.8f, Fbm(u, v, 3, 4, 123));
        c.col[i] = MixC(base, base * 0.7f, stain * 0.5f); c.height[i] = 0.3f + 0.6f * stone; c.rough[i] = 0.92f;
    });
}

void Panel(Canvas& c) {   // Precast concrete: 3 m panels (2 x 2 per 6 m tile), form-tie holes, rain streaks
    c.bump = 3.0f;
    c.Each([&](size_t i, float u, float v) {
        Rgb base = Rgb{ 0.64f, 0.63f, 0.60f } * (0.88f + 0.18f * Fbm(u, v, 5, 5, 131));
        const float streak = VNoise2(u, v, 48, 2, 132) * SmoothStep(0.3f, 1.0f, Fract(v * 2));
        base = base * (1 - 0.18f * streak);
        const float pu = Fract(u * 2), pv = Fract(v * 2);
        const float joint = SmoothStep(0.006f, 0.002f, std::min(std::min(pu, 1 - pu), std::min(pv, 1 - pv)) * 3.0f);
        const float hx = Fract(pu * 4) - 0.5f, hy = Fract(pv * 3) - 0.5f;
        const float hole = SmoothStep(0.035f, 0.02f, std::sqrt(hx * hx * 16 + hy * hy * 9) / 4.0f);
        base = MixC(base, base * 0.4f, std::max(joint, hole * 0.8f));
        c.col[i] = base; c.height[i] = 0.6f + 0.08f * VNoise(u, v, 128, 133) - 0.5f * joint - 0.3f * hole; c.rough[i] = 0.85f;
    });
}

void Metal(Canvas& c) {   // Corrugated galvanised sheet, 30 ribs across a 2 m tile, with rust
    c.bump = 6.0f;
    c.Each([&](size_t i, float u, float v) {
        const float rib = 0.5f + 0.5f * std::sin(u * 30 * 2 * kPi);
        Rgb base = Rgb{ 0.60f, 0.62f, 0.63f } * (0.85f + 0.25f * Fbm(u, v, 4, 5, 141)) * (0.9f + 0.1f * rib);
        const float rust = SmoothStep(0.58f, 0.72f, Fbm(u, v, 6, 5, 142) + 0.15f * VNoise2(u, v, 30, 3, 143) - 0.1f * v);
        base = MixC(base, Rgb{ 0.42f, 0.22f, 0.11f } * (0.7f + 0.5f * VNoise(u, v, 128, 144)), rust);
        c.col[i] = base; c.height[i] = rib; c.rough[i] = Mix(0.38f, 0.9f, rust);
    });
}

void Plywood(Canvas& c) {   // 1.22 x 2.44 m sheets (2 across a 2.44 m tile), grain up the sheet, screws round the edge
    c.bump = 1.5f;
    c.Each([&](size_t i, float u, float v) {
        const float warp = Fbm(u, v, 3, 3, 151);
        const float rings = 0.5f + 0.5f * std::sin((u * 2 * 40 + warp * 6) * 2 * kPi / 2.0f);
        const float grain = VNoise2(u, v, 160, 6, 152);
        Rgb base = Rgb{ 0.72f, 0.56f, 0.38f } * (0.85f + 0.12f * rings + 0.1f * grain);
        const int sheet = Wrap((int)std::floor(u * 2), 2);
        base = base * (0.92f + 0.12f * H01(sheet, 1, 153));
        const float grey = SmoothStep(0.55f, 0.75f, Fbm(u, v, 4, 4, 154 + sheet));
        base = MixC(base, { 0.52f, 0.49f, 0.44f }, grey * 0.6f);
        const float su = Fract(u * 2), seam = SmoothStep(0.004f, 0.0015f, std::min(su, 1 - su) * 1.22f) + SmoothStep(0.004f, 0.0015f, std::min(v, 1 - v) * 2.44f);
        const float ex = std::min(su, 1 - su) * 1.22f, ey = Fract(v * 12) - 0.5f;
        const float screw = SmoothStep(0.012f, 0.006f, std::sqrt((ex - 0.05f) * (ex - 0.05f) + ey * ey * 0.04f));
        base = MixC(base, base * 0.3f, Clamp01(seam + screw * 0.8f));
        c.col[i] = base; c.height[i] = 0.5f + 0.1f * grain - 0.5f * Clamp01(seam); c.rough[i] = 0.8f;
    });
}

void Planks(Canvas& c) {   // Weathered fence boards, 14 across a 2 m tile, grain running up
    c.bump = 3.0f; c.aoStrength = 2.0f;
    c.Each([&](size_t i, float u, float v) {
        const int board = Wrap((int)std::floor(u * 14), 14);
        const float fu = Fract(u * 14);
        const float grain = VNoise2(u, v, 14 * 12, 5, 161 + board) * 0.6f + VNoise2(u, v, 14 * 30, 9, 162) * 0.4f;
        Rgb base = Rgb{ 0.47f, 0.39f, 0.30f } * (0.78f + 0.4f * H01(board, 1, 163)) * (0.82f + 0.25f * grain);
        if (H01(board, 2, 163) > 0.85f) base = Rgb{ 0.66f, 0.52f, 0.36f } * (0.85f + 0.2f * grain);   // A newer board
        const float gap = SmoothStep(0.05f, 0.08f, std::min(fu, 1 - fu));
        const float knot = SmoothStep(0.05f, 0.02f, std::hypot((fu - 0.5f) * 0.1f, Fract(v * 2 + H01(board, 3, 163)) - 0.5f) * 1.0f);
        base = MixC(base * 0.25f, base, gap);
        base = MixC(base, base * 0.5f, knot);
        c.col[i] = base; c.height[i] = 0.2f + 0.6f * gap + 0.15f * grain; c.rough[i] = 0.88f;
    });
}

void Sandbag(Canvas& c) {   // Burlap weave
    c.bump = 3.0f;
    c.Each([&](size_t i, float u, float v) {
        const float wu = 0.5f + 0.5f * std::sin(u * 2 * kPi * 70), wv = 0.5f + 0.5f * std::sin(v * 2 * kPi * 70);
        const bool over = (((int)std::floor(u * 140) + (int)std::floor(v * 140)) & 1) != 0;
        const float fibre = VNoise(u, v, 256, 171);
        const float h = over ? wv : wu;
        Rgb base = Rgb{ 0.60f, 0.51f, 0.36f } * (0.75f + 0.3f * h + 0.1f * fibre) * (0.85f + 0.25f * Fbm(u, v, 3, 4, 172));
        const float dirt = SmoothStep(0.55f, 0.8f, Fbm(u, v, 4, 4, 173));
        c.col[i] = MixC(base, base * 0.55f, dirt * 0.7f); c.height[i] = h * 0.8f + 0.2f * fibre; c.rough[i] = 0.96f;
    });
}

void Bark(Canvas& c) {
    c.bump = 6.0f; c.aoStrength = 2.5f;
    c.Each([&](size_t i, float u, float v) {
        const float n = Fbm2(u, v, 10, 2, 5, 181);
        const float ridge = std::pow(1 - std::abs(2 * n - 1), 1.5f);
        Rgb base = MixC({ 0.20f, 0.16f, 0.13f }, { 0.44f, 0.39f, 0.33f }, ridge) * (0.85f + 0.2f * VNoise(u, v, 128, 182));
        const float lichen = SmoothStep(0.65f, 0.72f, Fbm(u, v, 8, 3, 183));
        c.col[i] = MixC(base, { 0.46f, 0.50f, 0.36f }, lichen * 0.6f); c.height[i] = ridge; c.rough[i] = 0.92f;
    });
}

// Leaf cluster card: leaves round a few twigs on a transparent background; per-leaf normals tilt for lively shading.
void Leaves(Canvas& c, bool autumnish) {
    c.tiles = false; c.explicitNormals = true;
    c.nx.assign((size_t)c.n * c.n, 0.0f); c.ny.assign((size_t)c.n * c.n, 0.0f);
    std::fill(c.alpha.begin(), c.alpha.end(), 0.0f);
    std::fill(c.col.begin(), c.col.end(), Rgb{ 0.18f, 0.26f, 0.10f });   // Edge colour mips bleed towards
    const float n = (float)c.n, cx = n * 0.5f, cy = n * 0.5f;
    for (int t = 0; t < 5; ++t) {   // Twigs
        const float ang = t * 2 * kPi / 5 + H01(t, 1, 191);
        Line(c, cx, cy, cx + std::cos(ang) * n * 0.38f, cy + std::sin(ang) * n * 0.38f, 3.0f, [&](size_t i, float, float) {
            c.col[i] = { 0.25f, 0.18f, 0.12f }; c.alpha[i] = 1.0f;
        });
    }
    const int count = 95;
    for (int k = 0; k < count; ++k) {
        const float r = n * 0.42f * std::sqrt(H01(k, 1, 192)), ang = H01(k, 2, 192) * 2 * kPi;
        const float x = cx + std::cos(ang) * r, y = cy + std::sin(ang) * r;
        const float a = n * (0.055f + 0.03f * H01(k, 3, 192)), b = a * (0.42f + 0.12f * H01(k, 4, 192));
        const float dir = ang + (H01(k, 5, 192) - 0.5f) * 1.8f;
        Rgb lc = MixC({ 0.16f, 0.30f, 0.07f }, { 0.36f, 0.50f, 0.14f }, H01(k, 6, 192));
        if (autumnish && H01(k, 9, 192) > 0.8f) lc = { 0.55f, 0.45f, 0.12f };
        const float tx = (H01(k, 7, 192) - 0.5f) * 0.9f, ty = (H01(k, 8, 192) - 0.5f) * 0.9f;
        const float ca = std::cos(dir), sa = std::sin(dir);
        Splat(c, x, y, a, b, dir, 0.4f, [&](size_t i, float s, float t) {
            const float rib = SmoothStep(0.1f, 0.0f, std::abs(t));
            c.col[i] = lc * (0.8f + 0.25f * (1 - t * t) + 0.2f * rib) * (0.92f + 0.12f * s);
            c.alpha[i] = 1.0f;
            const float across = t * 0.45f;   // Leaf curls across its width
            c.nx[i] = tx + across * -sa; c.ny[i] = ty + across * ca;
        });
    }
    c.Each([&](size_t i, float, float) { c.rough[i] = 0.6f; c.height[i] = c.alpha[i]; });
}

void Conifer(Canvas& c) {   // A fir branch spray: twig up the card, side twigs, needles
    c.tiles = false; c.explicitNormals = true;
    c.nx.assign((size_t)c.n * c.n, 0.0f); c.ny.assign((size_t)c.n * c.n, 0.0f);
    std::fill(c.alpha.begin(), c.alpha.end(), 0.0f);
    std::fill(c.col.begin(), c.col.end(), Rgb{ 0.10f, 0.18f, 0.09f });
    const float n = (float)c.n;
    auto needle = [&](float x, float y, float ang, float len, Rgb col) {
        Line(c, x, y, x + std::cos(ang) * len, y + std::sin(ang) * len, 2.0f, [&](size_t i, float t, float across) {
            c.col[i] = col * (0.8f + 0.35f * t); c.alpha[i] = 1.0f;
            c.nx[i] = std::cos(ang + kPi / 2) * across * 0.5f; c.ny[i] = std::sin(ang + kPi / 2) * across * 0.5f;
        });
    };
    const float x0 = n * 0.5f, y0 = n * 0.04f, y1 = n * 0.96f;
    int k = 0;
    for (float y = y0; y < y1; y += 2.5f) {   // Needles straight off the main twig
        const float taper = 1.0f - (y - y0) / (y1 - y0) * 0.6f;
        for (int side = -1; side <= 1; side += 2, ++k) {
            const float ang = kPi / 2 + side * (0.9f + 0.4f * H01(k, 1, 201)) * 0.75f;
            needle(x0, y, ang, n * 0.06f * taper * (0.8f + 0.4f * H01(k, 2, 201)), MixC({ 0.08f, 0.17f, 0.08f }, { 0.17f, 0.30f, 0.13f }, H01(k, 3, 201)));
        }
    }
    for (int s = 0; s < 14; ++s) {   // Side twigs with their own needles
        const float y = y0 + (y1 - y0) * (0.05f + 0.9f * s / 14.0f), side = (s & 1) ? 1.0f : -1.0f;
        const float len = n * 0.36f * (1.0f - (y - y0) / (y1 - y0) * 0.65f);
        const float ang = kPi / 2 - side * (0.95f + 0.15f * H01(s, 4, 202));
        const float ex = x0 + std::cos(ang) * len, ey = y + std::sin(ang) * len;
        for (float t = 0.05f; t < 1.0f; t += 0.035f, ++k) {
            const float px = x0 + (ex - x0) * t, py = y + (ey - y) * t;
            for (int sd = -1; sd <= 1; sd += 2) {
                const float na = ang + sd * (1.0f + 0.3f * H01(k, 5, 202)) * 0.8f;
                needle(px, py, na, n * 0.045f * (1.0f - 0.5f * t), MixC({ 0.07f, 0.15f, 0.07f }, { 0.16f, 0.29f, 0.12f }, H01(k + sd, 6, 202)));
            }
        }
        Line(c, x0, y, ex, ey, 2.2f, [&](size_t i, float, float) { c.col[i] = { 0.22f, 0.16f, 0.10f }; c.alpha[i] = 1.0f; });
    }
    Line(c, x0, y0, x0, y1, 3.5f, [&](size_t i, float, float) { c.col[i] = { 0.25f, 0.18f, 0.11f }; c.alpha[i] = 1.0f; });
    c.Each([&](size_t i, float, float) { c.rough[i] = 0.7f; c.height[i] = c.alpha[i]; });
}

void Mud(Canvas& c) {
    c.bump = 1.5f;
    c.Each([&](size_t i, float u, float v) {
        const float puddle = SmoothStep(0.6f, 0.64f, Fbm(u, v, 4, 5, 211));
        Rgb base = Rgb{ 0.22f, 0.17f, 0.11f } * (0.8f + 0.35f * Fbm(u, v, 12, 4, 212));
        const float reeds = SmoothStep(0.7f, 0.8f, VNoise(u, v, 90, 213)) * (1 - puddle);
        base = MixC(base, { 0.30f, 0.34f, 0.14f }, reeds * 0.7f);
        c.col[i] = MixC(base, base * 0.45f, puddle); c.height[i] = 0.5f + 0.2f * Fbm(u, v, 16, 3, 214) * (1 - puddle);
        c.rough[i] = Mix(0.75f, 0.08f, puddle);
    });
}

void ClayTile(Canvas& c) {   // Barrel tiles: 8 columns, 6 rows a 2 m tile (v up the slope)
    c.bump = 6.0f; c.aoStrength = 2.0f;
    c.Each([&](size_t i, float u, float v) {
        const int colI = Wrap((int)std::floor(u * 8), 8), row = Wrap((int)std::floor(v * 6), 6);
        const float fu = Fract(u * 8), fv = Fract(v * 6);
        const float barrel = std::sin(fu * kPi);
        const std::uint32_t id = Hash(colI, row, 221);
        Rgb base = Rgb{ 0.68f, 0.35f, 0.21f } * (0.8f + 0.35f * H01(id, 1)) * (0.88f + 0.16f * VNoise(u, v, 128, 222));
        base = base * Mix(0.55f, 1.0f, SmoothStep(0.0f, 0.15f, fv));
        const float soot = SmoothStep(0.6f, 0.8f, Fbm(u, v, 4, 4, 223));
        c.col[i] = MixC(base, base * 0.55f, soot * 0.5f); c.height[i] = barrel * 0.8f + (1 - fv) * 0.2f; c.rough[i] = 0.7f;
    });
}

void Chainlink(Canvas& c) {   // Diamond mesh, 20 diamonds across a 1 m tile, cut out
    c.bump = 4.0f;
    c.Each([&](size_t i, float u, float v) {
        const float d1 = Fract((u + v) * 20), d2 = Fract((u - v) * 20);
        const float w1 = std::min(d1, 1 - d1), w2 = std::min(d2, 1 - d2), w = std::min(w1, w2);
        const float wire = SmoothStep(0.075f, 0.045f, w);
        c.alpha[i] = wire;
        c.col[i] = Rgb{ 0.62f, 0.63f, 0.64f } * (0.85f + 0.25f * VNoise(u, v, 64, 231));
        c.height[i] = wire * std::sqrt(std::max(0.0f, 1 - (w / 0.075f) * (w / 0.075f))); c.rough[i] = 0.4f;
    });
}

void Water(Canvas& c) {   // Ripples (the shader scrolls two copies at different scales)
    c.bump = 2.5f;
    c.Each([&](size_t i, float u, float v) {
        float h = 0;
        h += 0.5f * Fbm2(u, v, 8, 6, 4, 241);
        h += 0.3f * (0.5f + 0.5f * std::sin((u * 3 + v * 7 + 0.6f * Fbm(u, v, 4, 3, 242)) * 2 * kPi));
        h += 0.2f * VNoise(u, v, 64, 243);
        c.col[i] = Rgb{ 0.05f, 0.12f, 0.14f } * (0.9f + 0.2f * Fbm(u, v, 3, 3, 244));
        c.height[i] = h; c.rough[i] = 0.06f;
    });
}

void Stone(Canvas& c) {   // Fieldstone in mortar
    c.bump = 6.0f; c.aoStrength = 2.5f;
    c.Each([&](size_t i, float u, float v) {
        const Cell s = Worley(u, v, 7, 251, 0.8f);
        const float edge = s.f2 - s.f1;
        const float stone = SmoothStep(0.04f, 0.16f, edge);
        Rgb sc = MixC({ 0.44f, 0.42f, 0.38f }, { 0.66f, 0.60f, 0.50f }, H01(s.id, 1)) * (0.85f + 0.25f * Fbm(u, v, 16, 4, 252));
        const Rgb mortar = Rgb{ 0.58f, 0.56f, 0.52f } * (0.9f + 0.15f * VNoise(u, v, 128, 253));
        c.col[i] = MixC(mortar, sc, stone);
        c.height[i] = 0.2f + 0.8f * stone * (0.6f + 0.4f * SmoothStep(0.0f, 0.4f, edge)); c.rough[i] = 0.85f;
    });
}

void Gravel(Canvas& c) {
    c.bump = 4.0f; c.aoStrength = 2.0f;
    c.Each([&](size_t i, float u, float v) {
        const Cell g = Worley(u, v, 60, 261);
        const float stone = SmoothStep(0.62f, 0.3f, g.f1);
        Rgb sc = MixC({ 0.42f, 0.40f, 0.37f }, { 0.68f, 0.64f, 0.58f }, H01(g.id, 1)) * (0.88f + 0.2f * VNoise(u, v, 256, 262));
        c.col[i] = MixC(Rgb{ 0.22f, 0.20f, 0.17f }, sc, stone); c.height[i] = stone * (1 - g.f1 * 0.5f); c.rough[i] = 0.9f;
    });
}

void Paint(Canvas& c) {
    c.bump = 0.6f;
    c.Each([&](size_t i, float u, float v) {
        c.col[i] = Rgb{ 0.88f, 0.88f, 0.87f } * (0.97f + 0.03f * VNoise2(u, v, 8, 120, 271)) * (0.98f + 0.03f * Fbm(u, v, 4, 3, 272));
        c.height[i] = 0.5f + 0.2f * VNoise2(u, v, 8, 200, 273); c.rough[i] = 0.5f;
    });
}

void Canopy(Canvas& c) {   // Forest roof seen from far above: crowns lit on top, dark gaps
    c.bump = 5.0f; c.aoStrength = 2.5f;
    c.Each([&](size_t i, float u, float v) {
        const Cell w = Worley(u, v, 9, 281, 0.95f);
        const float dome = Clamp01(1 - w.f1 * 1.3f);
        Rgb crown = MixC({ 0.12f, 0.22f, 0.07f }, { 0.28f, 0.38f, 0.12f }, H01(w.id, 1));
        if (H01(w.id, 2) > 0.7f) crown = { 0.08f, 0.16f, 0.09f };   // Conifers
        crown = crown * (0.6f + 0.6f * dome) * (0.8f + 0.3f * VNoise(u, v, 256, 282));
        const float gap = SmoothStep(0.15f, 0.0f, dome);
        c.col[i] = MixC(crown, { 0.04f, 0.06f, 0.03f }, gap); c.height[i] = dome; c.rough[i] = 0.9f;
    });
}

// ---------------------------------------------------------------------------------------------------- encoding

inline std::uint8_t U8(float x) { return (std::uint8_t)std::lround(Clamp01(x) * 255.0f); }

void Encode(Canvas& c, std::uint8_t* albedo, std::uint8_t* surface) {
    const int n = c.n;
    // Ambient occlusion: how far below its blurred surroundings each texel sits.
    std::vector<float> blur(c.height), tmp((size_t)n * n);
    for (int pass = 0; pass < 2; ++pass) {
        const int r = 4;
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                float s = 0;
                for (int k = -r; k <= r; ++k) s += pass == 0 ? blur[(size_t)y * n + Wrap(x + k, n)] : blur[(size_t)Wrap(y + k, n) * n + x];
                tmp[(size_t)y * n + x] = s / (2 * r + 1);
            }
        blur.swap(tmp);
    }
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const size_t i = (size_t)y * n + x;
            float nx, ny;
            if (c.explicitNormals) { nx = c.nx[i]; ny = c.ny[i]; }
            else {
                auto H = [&](int xx, int yy) {
                    if (!c.tiles) { xx = std::clamp(xx, 0, n - 1); yy = std::clamp(yy, 0, n - 1); }
                    return c.height[c.At(xx, yy)];
                };
                nx = -(H(x + 1, y) - H(x - 1, y)) * 0.5f * c.bump;
                ny = -(H(x, y + 1) - H(x, y - 1)) * 0.5f * c.bump;
            }
            const float len = std::sqrt(nx * nx + ny * ny + 1.0f);
            nx /= len; ny /= len;
            const float ao = std::clamp(1.0f - c.aoStrength * std::max(0.0f, blur[i] - c.height[i]), 0.35f, 1.0f);
            albedo[i * 4 + 0] = U8(c.col[i].r); albedo[i * 4 + 1] = U8(c.col[i].g); albedo[i * 4 + 2] = U8(c.col[i].b);
            albedo[i * 4 + 3] = U8(c.alpha[i]);
            surface[i * 4 + 0] = U8(nx * 0.5f + 0.5f); surface[i * 4 + 1] = U8(ny * 0.5f + 0.5f);
            surface[i * 4 + 2] = U8(c.rough[i]); surface[i * 4 + 3] = U8(ao);
        }
}

bool IsCutout(int m) { return m == PM_LEAVES || m == PM_CONIFER || m == PM_CHAINLINK; }

// Halves one layer: plain averages for colour, renormalised normals; cut-out alpha is rescaled so the share of
// texels passing the shader's 0.5 test stays what it was at full size (else leaves thin out with distance).
void Downsample(const std::uint8_t* a, const std::uint8_t* s, int n, std::uint8_t* oa, std::uint8_t* os, bool cutout, float coverage) {
    const int m = n / 2;
    std::vector<float> alpha((size_t)m * m);
    for (int y = 0; y < m; ++y)
        for (int x = 0; x < m; ++x) {
            float ca[4] = {}, cs[4] = {}, wsum = 0;
            for (int dy = 0; dy < 2; ++dy)
                for (int dx = 0; dx < 2; ++dx) {
                    const size_t i = ((size_t)(y * 2 + dy) * n + (x * 2 + dx)) * 4;
                    const float w = cutout ? (a[i + 3] / 255.0f + 0.01f) : 1.0f;   // Cut-outs: colour from covered texels
                    for (int k = 0; k < 3; ++k) ca[k] += a[i + k] * w;
                    ca[3] += a[i + 3];
                    wsum += w;
                    cs[0] += s[i] / 127.5f - 1; cs[1] += s[i + 1] / 127.5f - 1; cs[2] += s[i + 2]; cs[3] += s[i + 3];
                }
            const size_t o = ((size_t)y * m + x) * 4;
            for (int k = 0; k < 3; ++k) oa[o + k] = (std::uint8_t)std::lround(ca[k] / wsum);
            alpha[(size_t)y * m + x] = ca[3] / 4.0f / 255.0f;
            float nx = cs[0] / 4, ny = cs[1] / 4;
            const float nz2 = std::max(0.0f, 1 - nx * nx - ny * ny), len = std::sqrt(nx * nx + ny * ny + nz2);
            nx /= std::max(len, 1e-4f); ny /= std::max(len, 1e-4f);
            os[o] = U8(nx * 0.5f + 0.5f); os[o + 1] = U8(ny * 0.5f + 0.5f);
            os[o + 2] = (std::uint8_t)std::lround(cs[2] / 4); os[o + 3] = (std::uint8_t)std::lround(cs[3] / 4);
        }
    float scale = 1.0f;
    if (cutout && coverage > 0) {
        float lo = 0.5f, hi = 8.0f;
        for (int it = 0; it < 18; ++it) {
            const float mid = (lo + hi) * 0.5f;
            size_t pass = 0;
            for (float al : alpha) pass += al * mid > 0.5f;
            if ((float)pass / alpha.size() < coverage) lo = mid; else hi = mid;
        }
        scale = (lo + hi) * 0.5f;
    }
    for (size_t i = 0; i < alpha.size(); ++i) oa[i * 4 + 3] = U8(alpha[i] * scale);
}

void BuildMips(PhotoTextureSet& set, int layer) {
    const int n0 = set.size;
    const size_t layerBytes0 = (size_t)n0 * n0 * 4;
    const std::uint8_t* a0 = set.albedo[0].data() + layerBytes0 * layer;
    size_t covered = 0;
    for (size_t i = 0; i < (size_t)n0 * n0; ++i) covered += a0[i * 4 + 3] > 127;
    const float coverage = (float)covered / ((size_t)n0 * n0);
    for (int level = 1; level < set.mipCount(); ++level) {
        const int n = n0 >> (level - 1);
        const size_t lb = (size_t)n * n * 4, ob = (size_t)(n / 2) * (n / 2) * 4;
        Downsample(set.albedo[level - 1].data() + lb * layer, set.surface[level - 1].data() + lb * layer, n,
                   set.albedo[level].data() + ob * layer, set.surface[level].data() + ob * layer, IsCutout(layer), coverage);
    }
}

void Generate(int m, int n, std::uint8_t* albedo, std::uint8_t* surface) {
    Canvas c(n);
    switch (m) {
    case PM_ASPHALT: Asphalt(c); break;
    case PM_CONCRETE: Concrete(c); break;
    case PM_GRASS: Grass(c); break;
    case PM_FOREST_FLOOR: ForestFloor(c); break;
    case PM_DIRT: Dirt(c); break;
    case PM_SAND: Sand(c); break;
    case PM_ROCK: Rock(c); break;
    case PM_BRICK: Brick(c); break;
    case PM_SIDING: Siding(c); break;
    case PM_STUCCO: Stucco(c); break;
    case PM_SHINGLES: Shingles(c); break;
    case PM_ROOF_FLAT: RoofFlat(c); break;
    case PM_PANEL: Panel(c); break;
    case PM_METAL: Metal(c); break;
    case PM_PLYWOOD: Plywood(c); break;
    case PM_PLANKS: Planks(c); break;
    case PM_SANDBAG: Sandbag(c); break;
    case PM_BARK: Bark(c); break;
    case PM_LEAVES: Leaves(c, false); break;
    case PM_CONIFER: Conifer(c); break;
    case PM_MUD: Mud(c); break;
    case PM_CLAY_TILE: ClayTile(c); break;
    case PM_CHAINLINK: Chainlink(c); break;
    case PM_WATER: Water(c); break;
    case PM_STONE: Stone(c); break;
    case PM_GRAVEL: Gravel(c); break;
    case PM_PAINT: Paint(c); break;
    case PM_CANOPY: Canopy(c); break;
    default: break;
    }
    Encode(c, albedo, surface);
}

} // namespace

const char* PhotoMaterialName(int m) {
    static const char* names[PM_COUNT] = { "asphalt", "concrete", "grass", "forest_floor", "dirt", "sand", "rock", "brick", "siding",
        "stucco", "shingles", "roof_flat", "panel", "metal", "plywood", "planks", "sandbag", "bark", "leaves", "conifer", "mud",
        "clay_tile", "chainlink", "water", "stone", "gravel", "paint", "canopy" };
    return m >= 0 && m < PM_COUNT ? names[m] : "unknown";
}

float PhotoMaterialTileMeters(int m) {
    static const float tiles[PM_COUNT] = { 4.0f, 3.0f, 3.0f, 4.0f, 4.0f, 4.0f, 6.0f, 1.72f, 2.0f, 3.0f, 2.0f, 4.0f, 6.0f, 2.0f,
        2.44f, 2.0f, 0.5f, 1.0f, 1.0f, 1.0f, 4.0f, 2.0f, 1.0f, 8.0f, 3.0f, 2.0f, 2.0f, 12.0f };
    return m >= 0 && m < PM_COUNT ? tiles[m] : 1.0f;
}

PhotoTextureSet GeneratePhotoTextures(int size) {
    PhotoTextureSet set;
    set.size = size; set.layers = PM_COUNT;
    int levels = 1;
    while ((size >> (levels - 1)) > 1) ++levels;   // Down to 1 x 1: the GPU samples every level of the chain
    set.albedo.resize(levels); set.surface.resize(levels);
    for (int l = 0; l < levels; ++l) {
        const int n = size >> l;
        set.albedo[l].assign((size_t)n * n * 4 * PM_COUNT, 0);
        set.surface[l].assign((size_t)n * n * 4 * PM_COUNT, 0);
    }
    const size_t lb = (size_t)size * size * 4;
    std::vector<std::thread> threads;
    const unsigned hw = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    std::atomic_int next{ 0 };
    for (unsigned t = 0; t < hw; ++t)
        threads.emplace_back([&] {
            for (int m; (m = next++) < PM_COUNT;) {
                Generate(m, size, set.albedo[0].data() + lb * m, set.surface[0].data() + lb * m);
                BuildMips(set, m);
            }
        });
    for (auto& t : threads) t.join();
    return set;
}

void SetPhotoTextureLayer(PhotoTextureSet& set, int m, const std::uint8_t* albedo, const std::uint8_t* surface) {
    if (m < 0 || m >= set.layers || set.albedo.empty()) return;
    const size_t lb = (size_t)set.size * set.size * 4;
    if (albedo) std::memcpy(set.albedo[0].data() + lb * m, albedo, lb);
    if (surface) std::memcpy(set.surface[0].data() + lb * m, surface, lb);
    BuildMips(set, m);
}

} // namespace render
