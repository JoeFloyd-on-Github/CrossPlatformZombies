// Poses avatars from an avatar pack on the CPU and checks them: feet on the ground, standing height, facing +x.
// With an output directory, also writes side and front views (PPM) of a few poses for a look.
//   avatar_test data/avatars/avatars.bin [OUTDIR]
#include "Avatars.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace render;

static void Skin(const AvatarLibrary& lib, int avatar, const std::vector<float>& pal, std::vector<float>& out) {
    const AvatarPack& p = lib.Pack();
    const AvatarInfo& a = p.avatars[avatar];
    out.clear();
    for (uint32_t i = 0; i < a.indexCount; ++i) {
        const AvatarVertex& v = p.vertices[p.indices[a.firstIndex + i]];
        float r[3] = { 0, 0, 0 };
        for (int k = 0; k < 4; ++k) {
            const float w = v.weights[k] / 255.0f;
            if (w <= 0) continue;
            const float* m = &pal[v.bones[k] * 12];
            for (int j = 0; j < 3; ++j) r[j] += w * (m[j * 4] * v.pos[0] + m[j * 4 + 1] * v.pos[1] + m[j * 4 + 2] * v.pos[2] + m[j * 4 + 3]);
        }
        out.insert(out.end(), r, r + 3);
    }
}

// Orthographic view, flat shaded: axis 0 = look along -y (side view, +x to the right), 1 = look along -x (front view).
static void Draw(const std::vector<float>& tri, int view, std::vector<unsigned char>& img, int W, int H, int ox, float scale) {
    std::vector<float> zb((size_t)W * H, -1e9f);
    for (size_t t = 0; t + 8 < tri.size(); t += 9) {
        float px[3], py[3], pz[3];
        for (int k = 0; k < 3; ++k) {
            const float* p = &tri[t + k * 3];
            const float u = view == 0 ? p[0] : -p[1], d = view == 0 ? -p[1] : -p[0];
            px[k] = ox + u * scale; py[k] = H - 10 - p[2] * scale; pz[k] = -d;
        }
        const float* a = &tri[t], *b = &tri[t + 3], *c = &tri[t + 6];
        float n[3] = { (b[1] - a[1]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[1] - a[1]), (b[2] - a[2]) * (c[0] - a[0]) - (b[0] - a[0]) * (c[2] - a[2]),
                       (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]) };
        const float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) + 1e-9f;
        const float shade = 0.25f + 0.75f * std::fabs((n[0] * 0.4f + n[1] * -0.5f + n[2] * 0.75f) / nl);
        const int x0 = std::max(0, (int)std::floor(std::min({ px[0], px[1], px[2] }))), x1 = std::min(W - 1, (int)std::ceil(std::max({ px[0], px[1], px[2] })));
        const int y0 = std::max(0, (int)std::floor(std::min({ py[0], py[1], py[2] }))), y1 = std::min(H - 1, (int)std::ceil(std::max({ py[0], py[1], py[2] })));
        const float area = (px[1] - px[0]) * (py[2] - py[0]) - (px[2] - px[0]) * (py[1] - py[0]);
        if (std::fabs(area) < 1e-6f) continue;
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const float w0 = ((px[1] - x) * (py[2] - y) - (px[2] - x) * (py[1] - y)) / area;
                const float w1 = ((px[2] - x) * (py[0] - y) - (px[0] - x) * (py[2] - y)) / area;
                const float w2 = 1 - w0 - w1;
                if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                const float z = w0 * pz[0] + w1 * pz[1] + w2 * pz[2];
                if (z <= zb[(size_t)y * W + x]) continue;
                zb[(size_t)y * W + x] = z;
                for (int k = 0; k < 3; ++k) img[((size_t)y * W + x) * 3 + k] = (unsigned char)(255 * shade * (k == 2 ? 0.9f : 1.0f));
            }
    }
}

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: avatar_test AVATARS.bin [OUTDIR]\n"); return 2; }
    AvatarLibrary lib;
    std::string err;
    if (!lib.Load(argv[1], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    const AvatarPack& p = lib.Pack();
    std::vector<float> pal((size_t)lib.MaxClusters() * 12), tri;
    int failures = 0;
    struct Case { const char* name; AvatarClipKind kind; uint8_t action; float reach, stoop; };
    const Case cases[] = { { "walk", CK_WALK, PA_NONE, 0, 0 }, { "run", CK_RUN, PA_NONE, 0, 0 }, { "idle", CK_IDLE, PA_NONE, 0, 0 },
                           { "crouch", CK_CROUCH, PA_NONE, 0, 0 }, { "zombie", CK_ZOMBIE_WALK, PA_NONE, 0.8f, 0 },
                           { "gun", CK_IDLE, PA_GUN, 0, 0 }, { "bow", CK_IDLE, PA_BOW, 0, 0 }, { "melee", CK_IDLE, PA_MELEE, 0, 0 },
                           { "bite", CK_BREATHE, PA_BITE, 0.8f, 0 }, { "stun", CK_IDLE, PA_STUN, 0, 0 }, { "elder", CK_WALK_SLOW, PA_NONE, 0, 1 } };
    // Every avatar walking: feet touch the ground, head at about its height, toes ahead of the heels (facing +x).
    for (size_t a = 0; a < p.avatars.size(); ++a) {
        const AvatarInfo& av = p.avatars[a];
        const int clip = lib.Clip(CK_WALK, av.female, 0);
        float minFoot = 1e9f, maxFoot = -1e9f, top = 0, front = 0, back = 0;
        for (int f = 0; f < 8; ++f) {
            PoseInput in;
            in.clip[1] = clip; in.time[1] = p.clips[clip].duration * f / 8.0f;
            lib.Pose((int)a, in, pal.data());
            Skin(lib, (int)a, pal, tri);
            float lo = 1e9f;
            for (size_t i = 0; i < tri.size(); i += 3) {
                lo = std::min(lo, tri[i + 2]); top = std::max(top, tri[i + 2]);
                if (tri[i + 2] < 0.12f) { front = std::max(front, tri[i]); back = std::min(back, tri[i]); }
            }
            minFoot = std::min(minFoot, lo); maxFoot = std::max(maxFoot, lo);
        }
        const bool ok = minFoot > -0.06f && maxFoot < 0.08f && top > av.height * 0.95f && top < av.height * 1.25f && front > -back * 0.5f;
        if (!ok || a < 3) std::printf("%-24s %s lowest point %.3f..%.3f m, top %.2f m (stature %.2f), feet x %.2f..%.2f\n", av.name.c_str(),
                                      ok ? "ok  " : "FAIL", minFoot, maxFoot, top, av.height, back, front);
        failures += !ok;
    }
    std::printf("%zu avatars walked, %d failed\n", p.avatars.size(), failures);

    if (argc > 2) {   // Pictures: each case for one woman, one man, one child (side view and front view)
        const std::string out = argv[2];
        const int W = 220 * 2, H = 420;
        for (const Case& c : cases) {
            const int people[3] = { 0, 21, 40 };
            std::vector<unsigned char> img((size_t)W * 3 * H * 3, 40);
            for (int k = 0; k < 3; ++k) {
                const int a = std::min(people[k], (int)p.avatars.size() - 1);
                PoseInput in;
                in.clip[1] = lib.Clip(c.kind, p.avatars[a].female, 0);
                in.time[1] = p.clips[in.clip[1]].duration * 0.3f;
                in.action = c.action; in.actionTime = 0.45f; in.reach = c.reach; in.stoop = c.stoop;
                lib.Pose(a, in, pal.data());
                Skin(lib, a, pal, tri);
                std::vector<unsigned char> part((size_t)W * H * 3, 40);
                Draw(tri, 0, part, W, H, W / 4, 200.0f);
                Draw(tri, 1, part, W, H, 3 * W / 4, 200.0f);
                for (int y = 0; y < H; ++y) std::copy_n(&part[(size_t)y * W * 3], W * 3, &img[((size_t)y * W * 3 + (size_t)k * W) * 3]);
            }
            const std::string file = out + "/pose_" + c.name + ".ppm";
            FILE* f = std::fopen(file.c_str(), "wb");
            std::fprintf(f, "P6 %d %d 255\n", W * 3, H);
            for (int y = 0; y < H; ++y) std::fwrite(&img[(size_t)y * W * 3 * 3], 1, (size_t)W * 3 * 3, f);
            std::fclose(f);
        }
        std::printf("wrote pose pictures to %s\n", out.c_str());
    }
    return failures ? 1 : 0;
}
