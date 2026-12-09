#include "AvatarPack.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace render {

size_t AvatarPack::MipBytes(std::uint32_t level) const {
    const std::uint32_t s = std::max(4u, texSize >> level);
    return (size_t)(s / 4) * (s / 4) * 16;
}

size_t AvatarPack::LayerBytes() const {
    size_t n = 0;
    for (std::uint32_t l = 0; l < mipLevels; ++l) n += MipBytes(l);
    return n;
}

namespace {

struct Writer {
    FILE* f;
    bool ok = true;
    void Raw(const void* p, size_t n) { if (n && std::fwrite(p, 1, n, f) != n) ok = false; }
    template <class T> void Pod(const T& v) { Raw(&v, sizeof v); }
    void Str(const std::string& s) { Pod((std::uint32_t)s.size()); Raw(s.data(), s.size()); }
    template <class T> void Vec(const std::vector<T>& v) { Pod((std::uint64_t)v.size()); Raw(v.data(), v.size() * sizeof(T)); }
};

struct Reader {
    FILE* f;
    bool ok = true;
    void Raw(void* p, size_t n) { if (n && std::fread(p, 1, n, f) != n) ok = false; }
    template <class T> void Pod(T& v) { Raw(&v, sizeof v); }
    void Str(std::string& s) {
        std::uint32_t n = 0; Pod(n);
        if (!ok || n > (1u << 20)) { ok = false; return; }
        s.resize(n); Raw(s.data(), n);
    }
    template <class T> void Vec(std::vector<T>& v) {
        std::uint64_t n = 0; Pod(n);
        if (!ok || n > (1ull << 34) / sizeof(T)) { ok = false; return; }
        v.resize((size_t)n); Raw(v.data(), (size_t)n * sizeof(T));
    }
};

template <class IO, class Pack, class Info, class Clip> bool Serialize(IO& io, Pack& p) {
    io.Pod(p.texSize); io.Pod(p.mipLevels); io.Pod(p.layerCount);
    io.Raw((void*)p.toModel, sizeof p.toModel);
    std::uint32_t nb = (std::uint32_t)p.bones.size(), na = (std::uint32_t)p.avatars.size(), nc = (std::uint32_t)p.clips.size();
    io.Pod(nb); io.Pod(na); io.Pod(nc);
    if (!io.ok || nb > 4096 || na > 4096 || nc > 4096) return false;
    p.bones.resize(nb); p.avatars.resize(na); p.clips.resize(nc);
    for (auto& b : p.bones) { io.Str(b.name); io.Pod(b.parent); }
    for (Info& a : p.avatars) {
        io.Str(a.name);
        io.Pod(a.female); io.Pod(a.category); io.Pod(a.flags); io.Pod(a.pad);
        io.Pod(a.height); io.Pod(a.rootHeight); io.Raw((void*)a.skinColor, sizeof a.skinColor);
        io.Vec(a.rest); io.Vec(a.hasBone); io.Vec(a.clusters);
        io.Pod(a.firstIndex); io.Pod(a.indexCount);
    }
    for (Clip& c : p.clips) {
        io.Str(c.name);
        io.Pod(c.kind); io.Pod(c.female); io.Raw((void*)c.pad, sizeof c.pad);
        io.Pod(c.fps); io.Pod(c.duration); io.Pod(c.speed); io.Pod(c.rootHeight); io.Pod(c.frames);
        io.Vec(c.animated); io.Vec(c.rot); io.Vec(c.root);
    }
    io.Vec(p.vertices); io.Vec(p.indices); io.Vec(p.layerFlags); io.Vec(p.colorData); io.Vec(p.normalData);
    return io.ok;
}

// ---- Block compression
inline int Q5(int v) { return (v * 31 + 127) / 255; }
inline int Q6(int v) { return (v * 63 + 127) / 255; }
inline int E5(int v) { return (v << 3) | (v >> 2); }
inline int E6(int v) { return (v << 2) | (v >> 4); }

void EncodeBC4(const std::uint8_t* v, int stride, std::uint8_t out[8]) {
    int lo = 255, hi = 0;
    for (int i = 0; i < 16; ++i) { lo = std::min(lo, (int)v[i * stride]); hi = std::max(hi, (int)v[i * stride]); }
    out[0] = (std::uint8_t)hi; out[1] = (std::uint8_t)lo;
    std::uint64_t bits = 0;
    if (hi > lo) {
        for (int i = 0; i < 16; ++i) {
            // Level 0 = hi ... 7 = lo, as indices 0, 2, 3, 4, 5, 6, 7, 1.
            const int j = (int)std::lround((double)(hi - v[i * stride]) * 7.0 / (hi - lo));
            static const int toIndex[8] = { 0, 2, 3, 4, 5, 6, 7, 1 };
            bits |= (std::uint64_t)toIndex[std::clamp(j, 0, 7)] << (3 * i);
        }
    }
    for (int k = 0; k < 6; ++k) out[2 + k] = (std::uint8_t)(bits >> (8 * k));
}

void DecodeBC4(const std::uint8_t in[8], std::uint8_t* v, int stride) {
    const int a0 = in[0], a1 = in[1];
    int pal[8] = { a0, a1 };
    if (a0 > a1) for (int k = 1; k <= 6; ++k) pal[k + 1] = ((7 - k) * a0 + k * a1) / 7;
    else { for (int k = 1; k <= 4; ++k) pal[k + 1] = ((5 - k) * a0 + k * a1) / 5; pal[6] = 0; pal[7] = 255; }
    std::uint64_t bits = 0;
    for (int k = 0; k < 6; ++k) bits |= (std::uint64_t)in[2 + k] << (8 * k);
    for (int i = 0; i < 16; ++i) v[i * stride] = (std::uint8_t)pal[(bits >> (3 * i)) & 7];
}

void EncodeBC1Color(const std::uint8_t rgba[64], std::uint8_t out[8]) {
    // Principal axis of the 16 colours (a few power iterations), endpoints at the extreme projections.
    float mean[3] = { 0, 0, 0 };
    for (int i = 0; i < 16; ++i) for (int c = 0; c < 3; ++c) mean[c] += rgba[i * 4 + c] / 16.0f;
    float cov[6] = {};
    for (int i = 0; i < 16; ++i) {
        const float d[3] = { rgba[i * 4] - mean[0], rgba[i * 4 + 1] - mean[1], rgba[i * 4 + 2] - mean[2] };
        cov[0] += d[0] * d[0]; cov[1] += d[0] * d[1]; cov[2] += d[0] * d[2]; cov[3] += d[1] * d[1]; cov[4] += d[1] * d[2]; cov[5] += d[2] * d[2];
    }
    float axis[3] = { 1, 1, 1 };
    for (int it = 0; it < 6; ++it) {
        const float x = cov[0] * axis[0] + cov[1] * axis[1] + cov[2] * axis[2];
        const float y = cov[1] * axis[0] + cov[3] * axis[1] + cov[4] * axis[2];
        const float z = cov[2] * axis[0] + cov[4] * axis[1] + cov[5] * axis[2];
        const float l = std::sqrt(x * x + y * y + z * z);
        if (l < 1e-6f) break;
        axis[0] = x / l; axis[1] = y / l; axis[2] = z / l;
    }
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < 16; ++i) {
        const float p = (rgba[i * 4] - mean[0]) * axis[0] + (rgba[i * 4 + 1] - mean[1]) * axis[1] + (rgba[i * 4 + 2] - mean[2]) * axis[2];
        lo = std::min(lo, p); hi = std::max(hi, p);
    }
    const float inset = (hi - lo) / 32.0f;
    lo += inset; hi -= inset;
    auto endpoint = [&](float p, int& r, int& g, int& b) {
        r = Q5(std::clamp((int)std::lround(mean[0] + axis[0] * p), 0, 255));
        g = Q6(std::clamp((int)std::lround(mean[1] + axis[1] * p), 0, 255));
        b = Q5(std::clamp((int)std::lround(mean[2] + axis[2] * p), 0, 255));
    };
    int r0, g0, b0, r1, g1, b1;
    endpoint(hi, r0, g0, b0); endpoint(lo, r1, g1, b1);
    int c0 = (r0 << 11) | (g0 << 5) | b0, c1 = (r1 << 11) | (g1 << 5) | b1;
    if (c0 < c1) { std::swap(c0, c1); std::swap(r0, r1); std::swap(g0, g1); std::swap(b0, b1); }
    out[0] = (std::uint8_t)c0; out[1] = (std::uint8_t)(c0 >> 8); out[2] = (std::uint8_t)c1; out[3] = (std::uint8_t)(c1 >> 8);
    std::uint32_t bits = 0;
    if (c0 != c1) {
        const int pal[4][3] = { { E5(r0), E6(g0), E5(b0) }, { E5(r1), E6(g1), E5(b1) },
                                { (2 * E5(r0) + E5(r1)) / 3, (2 * E6(g0) + E6(g1)) / 3, (2 * E5(b0) + E5(b1)) / 3 },
                                { (E5(r0) + 2 * E5(r1)) / 3, (E6(g0) + 2 * E6(g1)) / 3, (E5(b0) + 2 * E5(b1)) / 3 } };
        for (int i = 0; i < 16; ++i) {
            int best = 0, bestD = 1 << 30;
            for (int k = 0; k < 4; ++k) {
                const int dr = rgba[i * 4] - pal[k][0], dg = rgba[i * 4 + 1] - pal[k][1], db = rgba[i * 4 + 2] - pal[k][2];
                const int d = dr * dr * 3 + dg * dg * 4 + db * db * 2;
                if (d < bestD) { bestD = d; best = k; }
            }
            bits |= (std::uint32_t)best << (2 * i);
        }
    }
    for (int k = 0; k < 4; ++k) out[4 + k] = (std::uint8_t)(bits >> (8 * k));
}

void DecodeBC1Color(const std::uint8_t in[8], std::uint8_t rgba[64]) {
    const int c0 = in[0] | (in[1] << 8), c1 = in[2] | (in[3] << 8);
    const int r0 = E5(c0 >> 11), g0 = E6((c0 >> 5) & 63), b0 = E5(c0 & 31);
    const int r1 = E5(c1 >> 11), g1 = E6((c1 >> 5) & 63), b1 = E5(c1 & 31);
    const int pal[4][3] = { { r0, g0, b0 }, { r1, g1, b1 }, { (2 * r0 + r1) / 3, (2 * g0 + g1) / 3, (2 * b0 + b1) / 3 },
                            { (r0 + 2 * r1) / 3, (g0 + 2 * g1) / 3, (b0 + 2 * b1) / 3 } };   // BC3: always four colours
    const std::uint32_t bits = in[4] | (in[5] << 8) | (in[6] << 16) | ((std::uint32_t)in[7] << 24);
    for (int i = 0; i < 16; ++i) {
        const int k = (bits >> (2 * i)) & 3;
        rgba[i * 4] = (std::uint8_t)pal[k][0]; rgba[i * 4 + 1] = (std::uint8_t)pal[k][1]; rgba[i * 4 + 2] = (std::uint8_t)pal[k][2];
    }
}

} // namespace

void EncodeBC3Block(const std::uint8_t rgba[64], std::uint8_t out[16]) {
    EncodeBC4(rgba + 3, 4, out);
    EncodeBC1Color(rgba, out + 8);
}

void EncodeBC5Block(const std::uint8_t rg[32], std::uint8_t out[16]) {
    EncodeBC4(rg, 2, out);
    EncodeBC4(rg + 1, 2, out + 8);
}

void DecodeBC3Block(const std::uint8_t in[16], std::uint8_t rgba[64]) {
    DecodeBC4(in, rgba + 3, 4);
    DecodeBC1Color(in + 8, rgba);
}

void DecodeBC5Block(const std::uint8_t in[16], std::uint8_t rg[32]) {
    DecodeBC4(in, rg, 2);
    DecodeBC4(in + 8, rg + 1, 2);
}

bool SaveAvatarPack(const std::string& path, const AvatarPack& pack, std::string& error) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { error = "cannot write " + path; return false; }
    Writer w{ f };
    w.Raw(kAvatarPackMagic, 8);
    w.Pod(kAvatarPackVersion);
    AvatarPack& p = const_cast<AvatarPack&>(pack);   // Serialize is shared with loading; writing doesn't change it
    const bool ok = Serialize<Writer, AvatarPack, AvatarInfo, AvatarClip>(w, p);
    if (std::fclose(f) != 0 || !ok) { error = "error writing " + path; return false; }
    return true;
}

bool LoadAvatarPack(const std::string& path, AvatarPack& pack, std::string& error) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { error = "no avatar pack at " + path; return false; }
    Reader r{ f };
    char magic[8] = {};
    std::uint32_t version = 0;
    r.Raw(magic, 8); r.Pod(version);
    if (!r.ok || std::memcmp(magic, kAvatarPackMagic, 8) != 0 || version != kAvatarPackVersion) {
        std::fclose(f);
        error = path + " is not an avatar pack of this version (run zsim import-avatars)";
        return false;
    }
    const bool ok = Serialize<Reader, AvatarPack, AvatarInfo, AvatarClip>(r, pack);
    std::fclose(f);
    if (!ok || pack.colorData.size() != pack.LayerBytes() * pack.layerCount || pack.normalData.size() != pack.colorData.size()) {
        error = "damaged avatar pack " + path;
        return false;
    }
    return true;
}

const std::vector<std::string>& RocketboxClips() {
    static const std::vector<std::string> clips = {
        "xy/m_walk_neutral_01", "xy/m_walk_neutral_02", "xy/m_walk_neutral_03", "xy/f_walk_neutral_01", "xy/f_walk_neutral_02", "xy/f_walk_neutral_03",
        "xy/m_walk_slow_01", "xy/f_walk_slow_01", "xy/m_walk_fast_01", "xy/f_walk_fast_01", "xy/m_run_neutral_01", "xy/f_run_neutral_01",
        "xy/m_run_fast_01", "xy/f_run_fast_01", "xy/f_walk_injured", "xy/f_walk_bruised", "xy/m_walk_bruised", "xy/f_walk_drunk", "xy/m_walk_drunk",
        "xy/f_run_injured", "xy/m_run_injured",
        "static/m_idle_neutral_01", "static/m_idle_neutral_02", "static/f_idle_neutral_01", "static/f_idle_neutral_02", "static/m_idle_look_around_01",
        "static/f_idle_look_around_01", "static/m_idle_breathe_01", "static/f_idle_breathe_01", "static/m_crouch_idle", "static/f_crouch_idle" };
    return clips;
}

} // namespace render
