#include "AvatarImport.h"
#include "AvatarPack.h"
#include "ufbx.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <thread>

namespace fs = std::filesystem;
using namespace render;

namespace avatars {
namespace {

// ---------------------------------------------------------------- Images
struct Image { int w = 0, h = 0; std::vector<std::uint8_t> rgba; };   // Row 0 = the bottom (texture v = 0)

// A body texture at least this much skin (by area) is swimwear: kept off the streets.
constexpr float kSwimwearSkin = 0.5f;

bool ReadFile(const std::string& path, std::vector<std::uint8_t>& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    out.resize(n > 0 ? (size_t)n : 0);
    const bool ok = n > 0 && std::fread(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    return ok;
}

// TGA: true colour or grey, raw or run-length encoded, 8/24/32 bits.
bool LoadTga(const std::string& path, Image& img) {
    std::vector<std::uint8_t> d;
    if (!ReadFile(path, d) || d.size() < 18) return false;
    const int idLen = d[0], cmap = d[1], type = d[2], w = d[12] | (d[13] << 8), h = d[14] | (d[15] << 8), bpp = d[16], desc = d[17];
    if (cmap != 0 || w <= 0 || h <= 0 || w > 16384 || h > 16384) return false;
    const bool rle = type == 10 || type == 11, grey = type == 3 || type == 11;
    if (!(type == 2 || type == 3 || type == 10 || type == 11)) return false;
    const int bytes = bpp / 8;
    if (grey ? bytes != 1 : (bytes != 3 && bytes != 4)) return false;
    img.w = w; img.h = h;
    img.rgba.assign((size_t)w * h * 4, 255);
    size_t p = 18 + idLen;
    auto put = [&](size_t i, const std::uint8_t* s) {
        std::uint8_t* o = &img.rgba[i * 4];
        if (grey) { o[0] = o[1] = o[2] = s[0]; return; }
        o[0] = s[2]; o[1] = s[1]; o[2] = s[0];
        if (bytes == 4) o[3] = s[3];
    };
    const size_t total = (size_t)w * h;
    if (!rle) {
        if (p + total * bytes > d.size()) return false;
        for (size_t i = 0; i < total; ++i) put(i, &d[p + i * bytes]);
    } else {
        size_t i = 0;
        while (i < total) {
            if (p >= d.size()) return false;
            const int head = d[p++], count = (head & 127) + 1;
            if (head & 128) {
                if (p + bytes > d.size()) return false;
                for (int k = 0; k < count && i < total; ++k) put(i++, &d[p]);
                p += bytes;
            } else {
                if (p + (size_t)count * bytes > d.size()) return false;
                for (int k = 0; k < count && i < total; ++k) put(i++, &d[p + (size_t)k * bytes]);
                p += (size_t)count * bytes;
            }
        }
    }
    if (desc & 0x20) {   // Stored top row first: turn so row 0 is the bottom, like v = 0
        for (int y = 0; y < h / 2; ++y)
            std::swap_ranges(img.rgba.begin() + (size_t)y * w * 4, img.rgba.begin() + (size_t)(y + 1) * w * 4, img.rgba.begin() + (size_t)(h - 1 - y) * w * 4);
    }
    return true;
}

Image Resize(const Image& src, int size) {   // Box filter to size x size
    Image out; out.w = out.h = size;
    out.rgba.resize((size_t)size * size * 4);
    for (int y = 0; y < size; ++y) {
        const int y0 = y * src.h / size, y1 = std::max(y0 + 1, (y + 1) * src.h / size);
        for (int x = 0; x < size; ++x) {
            const int x0 = x * src.w / size, x1 = std::max(x0 + 1, (x + 1) * src.w / size);
            unsigned sum[4] = { 0, 0, 0, 0 };
            for (int sy = y0; sy < y1; ++sy)
                for (int sx = x0; sx < x1; ++sx)
                    for (int c = 0; c < 4; ++c) sum[c] += src.rgba[((size_t)sy * src.w + sx) * 4 + c];
            const unsigned n = (unsigned)((y1 - y0) * (x1 - x0));
            for (int c = 0; c < 4; ++c) out.rgba[((size_t)y * size + x) * 4 + c] = (std::uint8_t)((sum[c] + n / 2) / n);
        }
    }
    return out;
}

Image Half(const Image& src) {
    Image out; out.w = std::max(1, src.w / 2); out.h = std::max(1, src.h / 2);
    out.rgba.resize((size_t)out.w * out.h * 4);
    for (int y = 0; y < out.h; ++y)
        for (int x = 0; x < out.w; ++x)
            for (int c = 0; c < 4; ++c) {
                auto at = [&](int sx, int sy) { return (unsigned)src.rgba[((size_t)std::min(sy, src.h - 1) * src.w + std::min(sx, src.w - 1)) * 4 + c]; };
                out.rgba[((size_t)y * out.w + x) * 4 + c] = (std::uint8_t)((at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) + at(2 * x + 1, 2 * y + 1) + 2) / 4);
            }
    return out;
}

// Mip chain, block-compressed (BC3 colour, or BC5 from the red and green channels).
void Compress(Image img, int levels, bool normal, std::vector<std::uint8_t>& out) {
    for (int l = 0; l < levels; ++l) {
        if (l > 0) {
            img = Half(img);
            if (normal)   // Re-normalise the averaged normals
                for (size_t i = 0; i < img.rgba.size(); i += 4) {
                    float n[3] = { img.rgba[i] / 127.5f - 1, img.rgba[i + 1] / 127.5f - 1, img.rgba[i + 2] / 127.5f - 1 };
                    const float len = std::max(1e-4f, std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]));
                    for (int c = 0; c < 3; ++c) img.rgba[i + c] = (std::uint8_t)std::clamp((int)std::lround((n[c] / len + 1) * 127.5f), 0, 255);
                }
        }
        for (int by = 0; by < img.h; by += 4)
            for (int bx = 0; bx < img.w; bx += 4) {
                std::uint8_t block[64], out16[16];
                for (int y = 0; y < 4; ++y)
                    for (int x = 0; x < 4; ++x)
                        std::memcpy(&block[(y * 4 + x) * 4], &img.rgba[((size_t)std::min(by + y, img.h - 1) * img.w + std::min(bx + x, img.w - 1)) * 4], 4);
                if (normal) {
                    std::uint8_t rg[32];
                    for (int i = 0; i < 16; ++i) { rg[i * 2] = block[i * 4]; rg[i * 2 + 1] = block[i * 4 + 1]; }
                    EncodeBC5Block(rg, out16);
                } else {
                    EncodeBC3Block(block, out16);
                }
                out.insert(out.end(), out16, out16 + 16);
            }
    }
}

void YCbCr(float r, float g, float b, float& y, float& cb, float& cr) {   // 0..255
    y = 0.299f * r + 0.587f * g + 0.114f * b;
    cb = 128 - 0.1687f * r - 0.3313f * g + 0.5f * b;
    cr = 128 + 0.5f * r - 0.4187f * g - 0.0813f * b;
}

// Skin mask (alpha) from closeness to a skin tone in chroma, within a brightness range: the face's tone, and on the
// body also the hands' (a body's skin is often another shade than its face).
void SkinMask(Image& img, const std::vector<std::array<float, 3>>& refs) {
    std::vector<float> m((size_t)img.w * img.h, 0.0f);
    for (const auto& ref : refs) {
        float ry, rcb, rcr;
        YCbCr(ref[0] * 255, ref[1] * 255, ref[2] * 255, ry, rcb, rcr);
        for (size_t i = 0; i < m.size(); ++i) {
            float y, cb, cr;
            YCbCr(img.rgba[i * 4], img.rgba[i * 4 + 1], img.rgba[i * 4 + 2], y, cb, cr);
            const float d2 = (cb - rcb) * (cb - rcb) + (cr - rcr) * (cr - rcr);
            const float chroma = std::exp(-d2 / (2.0f * 7.0f * 7.0f));
            const float lum = std::clamp((y - 0.35f * ry) / (0.2f * ry + 1.0f), 0.0f, 1.0f) * std::clamp((1.75f * ry + 20.0f - y) / (0.25f * ry + 1.0f), 0.0f, 1.0f);
            m[i] = std::max(m[i], chroma * lum);
        }
    }
    for (int y = 0; y < img.h; ++y)   // A little blur: no speckle at the edges
        for (int x = 0; x < img.w; ++x) {
            float s = 0; int n = 0;
            for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                const int sx = x + dx, sy = y + dy;
                if (sx < 0 || sy < 0 || sx >= img.w || sy >= img.h) continue;
                s += m[(size_t)sy * img.w + sx]; ++n;
            }
            img.rgba[((size_t)y * img.w + x) * 4 + 3] = (std::uint8_t)std::clamp((int)std::lround(255.0f * s / n), 0, 255);
        }
}

// Mean alpha over the texels that a layer's triangles cover (uv space).
float CoveredAlpha(const Image& img, const std::vector<AvatarVertex>& verts, const std::vector<std::uint32_t>& idx, std::uint16_t layer) {
    std::vector<std::uint8_t> cov((size_t)img.w * img.h, 0);
    for (size_t i = 0; i + 2 < idx.size(); i += 3) {
        const AvatarVertex* v[3] = { &verts[idx[i]], &verts[idx[i + 1]], &verts[idx[i + 2]] };
        if (v[0]->layer != layer) continue;
        float x[3], y[3];
        for (int k = 0; k < 3; ++k) { x[k] = v[k]->uv[0] * img.w; y[k] = v[k]->uv[1] * img.h; }
        const float d = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
        if (std::fabs(d) < 1e-6f) continue;
        const int x0 = std::max(0, (int)std::min({ x[0], x[1], x[2] })), x1 = std::min(img.w - 1, (int)std::max({ x[0], x[1], x[2] }));
        const int y0 = std::max(0, (int)std::min({ y[0], y[1], y[2] })), y1 = std::min(img.h - 1, (int)std::max({ y[0], y[1], y[2] }));
        for (int py = y0; py <= y1; ++py)
            for (int px = x0; px <= x1; ++px) {
                const float cx = px + 0.5f, cy = py + 0.5f;
                const float a = ((cx - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (cy - y[0])) / d;
                const float b = ((x[1] - x[0]) * (cy - y[0]) - (cx - x[0]) * (y[1] - y[0])) / d;
                if (a >= 0 && b >= 0 && a + b <= 1) cov[(size_t)py * img.w + px] = 1;
            }
    }
    double sum = 0, n = 0;
    for (size_t i = 0; i < cov.size(); ++i) if (cov[i]) { sum += img.rgba[i * 4 + 3] / 255.0; n += 1; }
    return n > 0 ? (float)(sum / n) : 0.0f;
}

// ---------------------------------------------------------------- Maths
struct M34 { float m[12]; };   // Row-major 3 x 4

M34 FromUfbx(const ufbx_matrix& u) {
    return { { (float)u.m00, (float)u.m01, (float)u.m02, (float)u.m03, (float)u.m10, (float)u.m11, (float)u.m12, (float)u.m13,
               (float)u.m20, (float)u.m21, (float)u.m22, (float)u.m23 } };
}

std::string Lower(std::string s) { for (char& c : s) c = (char)std::tolower((unsigned char)c); return s; }
bool Has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

// ---------------------------------------------------------------- Avatars
struct Layer { std::uint8_t flags = 0; std::vector<std::uint8_t> color, normal; };

struct AvatarResult {
    bool ok = false;
    std::string error;
    AvatarInfo info;
    std::vector<AvatarVertex> vertices;
    std::vector<std::uint32_t> indices;   // Local to this avatar
    std::vector<Layer> layers;
};

struct Job { std::string name, dir; std::uint8_t category; };

// Biped bone names with the skeleton's own prefix (children use Bip02) written as Bip01, so all share one skeleton.
std::string Canonical(const char* name) {
    std::string s(name);
    if (s.size() >= 5 && s.compare(0, 3, "Bip") == 0 && std::isdigit((unsigned char)s[3]) && std::isdigit((unsigned char)s[4])) s.replace(0, 5, "Bip01");
    return s;
}

int BoneIndex(const std::vector<AvatarBone>& bones, const std::string& name) {
    const std::string c = Canonical(name.c_str());
    for (size_t i = 0; i < bones.size(); ++i) if (bones[i].name == c) return (int)i;
    return -1;
}

ufbx_node* FindBone(ufbx_scene* scene, const std::string& canonical) {
    for (ufbx_node* n : scene->nodes) if (Canonical(n->name.data) == canonical) return n;
    return nullptr;
}

std::string FindTexture(const std::string& dir, const ufbx_texture* tex) {
    if (!tex) return {};
    std::string f = tex->relative_filename.length ? std::string(tex->relative_filename.data) : std::string(tex->filename.data);
    const size_t slash = f.find_last_of("/\\");
    if (slash != std::string::npos) f = f.substr(slash + 1);
    const fs::path p = fs::path(dir) / "Textures" / f;
    if (fs::exists(p)) return p.string();
    // Case differences between the FBX and the files
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(fs::path(dir) / "Textures", ec))
        if (Lower(e.path().filename().string()) == Lower(f)) return e.path().string();
    return {};
}

AvatarResult ImportAvatar(const Job& job, const std::vector<AvatarBone>& bones, int texSize, int mipLevels) {
    AvatarResult res;
    AvatarInfo& info = res.info;
    info.name = job.name;
    info.category = job.category;
    info.female = Has(Lower(job.name), "female") ? 1 : 0;
    fs::path fbx = fs::path(job.dir) / "Export" / (job.name + ".fbx");
    if (!fs::exists(fbx)) fbx = fs::path(job.dir) / "Export" / (job.name + "_facial.fbx");
    ufbx_load_opts opts = {};
    opts.load_external_files = false;
    opts.ignore_missing_external_files = true;
    ufbx_error err;
    ufbx_scene* scene = ufbx_load_file(fbx.string().c_str(), &opts, &err);
    if (!scene) { res.error = job.name + ": " + std::string(err.description.data); return res; }

    // Rest pose of each pack bone.
    info.rest.assign(bones.size(), BoneTransform{});
    info.hasBone.assign(bones.size(), 0);
    for (size_t b = 0; b < bones.size(); ++b) {
        ufbx_node* n = FindBone(scene, bones[b].name);
        if (!n) continue;
        info.hasBone[b] = 1;
        const ufbx_transform& t = n->local_transform;
        BoneTransform& r = info.rest[b];
        r.t[0] = (float)t.translation.x; r.t[1] = (float)t.translation.y; r.t[2] = (float)t.translation.z;
        r.q[0] = (float)t.rotation.x; r.q[1] = (float)t.rotation.y; r.q[2] = (float)t.rotation.z; r.q[3] = (float)t.rotation.w;
        r.s[0] = (float)t.scale.x; r.s[1] = (float)t.scale.y; r.s[2] = (float)t.scale.z;
    }
    if (ufbx_node* root = FindBone(scene, "Bip01")) info.rootHeight = (float)root->node_to_world.m13;

    // Skin palette: one cluster per bone (shared by all meshes), as world (bind) -> bone.
    std::map<int, int> clusterOfBone;
    auto clusterFor = [&](int bone, const ufbx_matrix& boneToWorld) {
        auto it = clusterOfBone.find(bone);
        if (it != clusterOfBone.end()) return it->second;
        const ufbx_matrix inv = ufbx_matrix_invert(&boneToWorld);
        AvatarCluster c; c.bone = (std::uint16_t)bone;
        const M34 m = FromUfbx(inv);
        std::memcpy(c.geometryToBone, m.m, sizeof c.geometryToBone);
        const int idx = (int)info.clusters.size();
        info.clusters.push_back(c);
        clusterOfBone[bone] = idx;
        return idx;
    };

    // Materials -> layers.
    std::map<const ufbx_material*, int> layerOf;
    struct LayerSrc { std::string color, normal; std::uint8_t flags; };
    std::vector<LayerSrc> layerSrc;
    auto layerFor = [&](const ufbx_material* mat) {
        auto it = layerOf.find(mat);
        if (it != layerOf.end()) return it->second;
        LayerSrc s;
        const std::string name = mat ? Lower(std::string(mat->name.data)) : std::string();
        if (mat) {
            s.color = FindTexture(job.dir, mat->fbx.diffuse_color.texture);
            s.normal = FindTexture(job.dir, mat->fbx.normal_map.texture ? mat->fbx.normal_map.texture : mat->fbx.bump.texture);
        }
        const bool opacity = Has(name, "opacity") || (mat && (mat->fbx.transparency_factor.texture || mat->fbx.transparency_color.texture));
        s.flags = opacity ? (AL_ALPHA_TEST | AL_HAIR) : Has(name, "_head") ? AL_SKIN : Has(name, "_body") ? (AL_SKIN | AL_CLOTHES) : 0;
        const int idx = (int)layerSrc.size();
        layerSrc.push_back(s);
        layerOf[mat] = idx;
        return idx;
    };

    static const char* kMouth[] = { "MJaw", "MUpperLip", "MBottomLip", "RUpperlip", "LUpperlip", "RMouthCorner", "LMouthCorner",
                                    "RMouthBottom", "LMouthBottom", "MTongue", "RCaninus", "LCaninus" };
    auto regionOfBone = [&](int bone) -> int {
        const std::string& n = bones[bone].name;
        if (n == "Bip01 REye" || n == "Bip01 LEye") return AR_EYE;
        for (const char* m : kMouth) if (n == std::string("Bip01 ") + m) return AR_MOUTH;
        if (Has(n, " Hand") || Has(n, "Finger")) return AR_HAND;
        return AR_NONE;
    };

    std::vector<AvatarVertex> corners;
    std::vector<std::uint32_t> tri;
    std::vector<std::pair<int, float>> faceUv;   // Head-material corners near the cheeks / nose: (corner, weight)
    for (ufbx_node* node : scene->nodes) {
        ufbx_mesh* m = node->mesh;
        if (!m || m->num_triangles == 0) continue;
        const ufbx_matrix g2w = node->geometry_to_world;
        const ufbx_matrix n2w = ufbx_matrix_for_normals(&g2w);
        ufbx_skin_deformer* skin = m->skin_deformers.count ? m->skin_deformers.data[0] : nullptr;
        std::vector<int> clusterMap;
        if (skin) {
            for (size_t c = 0; c < skin->clusters.count; ++c) {
                ufbx_skin_cluster* cl = skin->clusters.data[c];
                const int bone = cl->bone_node ? BoneIndex(bones, cl->bone_node->name.data) : -1;
                clusterMap.push_back(bone >= 0 ? clusterFor(bone, cl->bind_to_world) : -1);
            }
        }
        int rigid = -1;   // Not skinned: moves with the nearest bone above it
        if (!skin) {
            for (ufbx_node* p = node->parent; p && rigid < 0; p = p->parent) {
                const int bone = BoneIndex(bones, p->name.data);
                if (bone >= 0) rigid = clusterFor(bone, p->node_to_world);
            }
            if (rigid < 0) rigid = clusterFor(0, ufbx_identity_matrix);
        }
        tri.resize(m->max_face_triangles * 3);
        for (size_t f = 0; f < m->faces.count; ++f) {
            const ufbx_face face = m->faces.data[f];
            const std::uint32_t nt = ufbx_triangulate_face(tri.data(), tri.size(), m, face);
            const ufbx_material* mat = m->face_material.count && m->materials.count ? m->materials.data[m->face_material.data[f]] : (m->materials.count ? m->materials.data[0] : nullptr);
            const int layer = layerFor(mat);
            for (std::uint32_t k = 0; k < nt * 3; ++k) {
                const std::uint32_t idx = tri[k];
                AvatarVertex v{};
                const ufbx_vec3 p = ufbx_transform_position(&g2w, ufbx_get_vertex_vec3(&m->vertex_position, idx));
                ufbx_vec3 n = m->vertex_normal.exists ? ufbx_transform_direction(&n2w, ufbx_get_vertex_vec3(&m->vertex_normal, idx)) : ufbx_vec3{ 0, 1, 0 };
                const double nl = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                if (nl > 1e-9) { n.x /= nl; n.y /= nl; n.z /= nl; }
                v.pos[0] = (float)p.x; v.pos[1] = (float)p.y; v.pos[2] = (float)p.z;
                v.normal[0] = (float)n.x; v.normal[1] = (float)n.y; v.normal[2] = (float)n.z;
                if (m->vertex_uv.exists) { const ufbx_vec2 uv = ufbx_get_vertex_vec2(&m->vertex_uv, idx); v.uv[0] = (float)uv.x; v.uv[1] = (float)uv.y; }
                v.layer = (std::uint16_t)layer;
                // Up to four bone weights, summing to 255.
                std::pair<float, int> w[4] = { { 0.f, 0 }, { 0.f, 0 }, { 0.f, 0 }, { 0.f, 0 } };
                if (skin) {
                    const ufbx_skin_vertex sv = skin->vertices.data[m->vertex_indices.data[idx]];
                    std::vector<std::pair<float, int>> all;
                    for (std::uint32_t j = 0; j < sv.num_weights; ++j) {
                        const ufbx_skin_weight sw = skin->weights.data[sv.weight_begin + j];
                        const int c = sw.cluster_index < clusterMap.size() ? clusterMap[sw.cluster_index] : -1;
                        if (c >= 0 && sw.weight > 0) all.push_back({ (float)sw.weight, c });
                    }
                    std::sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.first > b.first; });
                    for (size_t j = 0; j < all.size() && j < 4; ++j) w[j] = all[j];
                    if (all.empty()) w[0] = { 1.0f, clusterFor(0, ufbx_identity_matrix) };
                } else {
                    w[0] = { 1.0f, rigid };
                }
                float sum = 0;
                for (auto& x : w) sum += x.first;
                int given = 0;
                for (int j = 0; j < 4; ++j) {
                    const int q = j == 3 ? 255 - given : (int)std::lround(255.0f * w[j].first / sum);
                    v.weights[j] = (std::uint8_t)std::clamp(q, 0, 255 - given);
                    given += v.weights[j];
                    v.bones[j] = (std::uint8_t)w[j].second;
                }
                const int topBone = info.clusters[w[0].second].bone;
                v.region = (std::uint8_t)regionOfBone(topBone);
                if (v.region == AR_NONE && w[0].first < 0.6f * sum)
                    for (int j = 1; j < 4; ++j)
                        if (w[j].first > 0.3f * sum && regionOfBone(info.clusters[w[j].second].bone) == AR_MOUTH) v.region = AR_MOUTH;
                if (layerSrc[layer].flags == AL_SKIN) {   // Head: remember corners on the cheeks and nose for the skin tone
                    for (int j = 0; j < 4; ++j) {
                        const std::string& bn = bones[info.clusters[w[j].second].bone].name;
                        if ((bn == "Bip01 RCheek" || bn == "Bip01 LCheek" || bn == "Bip01 MNose") && w[j].first > 0.5f * sum)
                            faceUv.push_back({ (int)corners.size(), w[j].first / sum });
                    }
                }
                corners.push_back(v);
            }
        }
    }
    if (corners.empty()) { ufbx_free_scene(scene); res.error = job.name + ": no geometry"; return res; }
    for (const LayerSrc& s : layerSrc)
        if ((s.flags & AL_SKIN) && s.color.empty()) { ufbx_free_scene(scene); res.error = job.name + ": no textures"; return res; }

    // Stature: from the soles to the eyes (eye height is about 93.3% of stature), so hats and hair don't count.
    float lo = 1e9f, hi = -1e9f;
    for (const AvatarVertex& v : corners) { lo = std::min(lo, v.pos[1]); hi = std::max(hi, v.pos[1]); }
    info.height = (hi - lo) / 100.0f;
    {
        ufbx_node* r = FindBone(scene, "Bip01 REye");
        ufbx_node* l = FindBone(scene, "Bip01 LEye");
        if (r && l) info.height = (float)((r->node_to_world.m13 + l->node_to_world.m13) * 0.5 - lo) / 0.933f / 100.0f;
    }

    // Shared vertices.
    std::vector<AvatarVertex> faceCorners;   // Before deduplication: corners on the face, for the skin tone
    for (auto& [ci, w] : faceUv) faceCorners.push_back(corners[ci]);
    res.indices.resize(corners.size());
    ufbx_vertex_stream stream = { corners.data(), corners.size(), sizeof(AvatarVertex) };
    ufbx_error genErr;
    const size_t unique = ufbx_generate_indices(&stream, 1, res.indices.data(), res.indices.size(), nullptr, &genErr);
    corners.resize(unique);
    res.vertices = std::move(corners);
    ufbx_free_scene(scene);

    // Tangents (for the normal maps), per triangle from the uv gradients.
    {
        std::vector<float> tan(res.vertices.size() * 3, 0.0f), bit(res.vertices.size() * 3, 0.0f);
        for (size_t i = 0; i + 2 < res.indices.size(); i += 3) {
            const AvatarVertex& a = res.vertices[res.indices[i]], &b = res.vertices[res.indices[i + 1]], &c = res.vertices[res.indices[i + 2]];
            const float e1[3] = { b.pos[0] - a.pos[0], b.pos[1] - a.pos[1], b.pos[2] - a.pos[2] };
            const float e2[3] = { c.pos[0] - a.pos[0], c.pos[1] - a.pos[1], c.pos[2] - a.pos[2] };
            const float du1 = b.uv[0] - a.uv[0], dv1 = b.uv[1] - a.uv[1], du2 = c.uv[0] - a.uv[0], dv2 = c.uv[1] - a.uv[1];
            const float det = du1 * dv2 - du2 * dv1;
            if (std::fabs(det) < 1e-12f) continue;
            const float r = 1.0f / det;
            for (int k = 0; k < 3; ++k) {
                const float t = (e1[k] * dv2 - e2[k] * dv1) * r, bt = (e2[k] * du1 - e1[k] * du2) * r;
                for (int j = 0; j < 3; ++j) { tan[res.indices[i + j] * 3 + k] += t; bit[res.indices[i + j] * 3 + k] += bt; }
            }
        }
        for (size_t v = 0; v < res.vertices.size(); ++v) {
            AvatarVertex& x = res.vertices[v];
            const float* n = x.normal;
            float t[3] = { tan[v * 3], tan[v * 3 + 1], tan[v * 3 + 2] };
            const float d = t[0] * n[0] + t[1] * n[1] + t[2] * n[2];
            for (int k = 0; k < 3; ++k) t[k] -= n[k] * d;
            float l = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
            if (l < 1e-8f) {   // No usable uv: any tangent
                const float ax[3] = { std::fabs(n[0]) < 0.9f ? 1.0f : 0.0f, std::fabs(n[0]) < 0.9f ? 0.0f : 1.0f, 0.0f };
                const float dd = ax[0] * n[0] + ax[1] * n[1];
                for (int k = 0; k < 3; ++k) t[k] = ax[k] - n[k] * dd;
                l = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
            }
            for (int k = 0; k < 3; ++k) x.tangent[k] = t[k] / l;
            const float c[3] = { n[1] * t[2] - n[2] * t[1], n[2] * t[0] - n[0] * t[2], n[0] * t[1] - n[1] * t[0] };
            x.tangent[3] = c[0] * bit[v * 3] + c[1] * bit[v * 3 + 1] + c[2] * bit[v * 3 + 2] < 0.0f ? -1.0f : 1.0f;
        }
    }

    // Textures. The skin tone is read from the head's colour map where the cheeks and nose are.
    std::vector<Image> colors(layerSrc.size());
    for (size_t l = 0; l < layerSrc.size(); ++l) {
        Image src;
        if (!layerSrc[l].color.empty() && LoadTga(layerSrc[l].color, src)) colors[l] = Resize(src, texSize);
        else { colors[l].w = colors[l].h = texSize; colors[l].rgba.assign((size_t)texSize * texSize * 4, 160); }
        if (!(layerSrc[l].flags & AL_ALPHA_TEST)) for (size_t i = 3; i < colors[l].rgba.size(); i += 4) colors[l].rgba[i] = 0;
    }
    {
        std::vector<float> rs, gs, bs;
        for (const AvatarVertex& v : faceCorners) {
            const Image& im = colors[v.layer];
            const int x = std::clamp((int)(v.uv[0] * im.w), 0, im.w - 1), y = std::clamp((int)(v.uv[1] * im.h), 0, im.h - 1);
            const std::uint8_t* p = &im.rgba[((size_t)y * im.w + x) * 4];
            rs.push_back(p[0] / 255.0f); gs.push_back(p[1] / 255.0f); bs.push_back(p[2] / 255.0f);
        }
        if (rs.size() >= 5) {
            auto median = [](std::vector<float>& v) { std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end()); return v[v.size() / 2]; };
            info.skinColor[0] = median(rs); info.skinColor[1] = median(gs); info.skinColor[2] = median(bs);
        }
    }
    // A second skin tone for each body layer, from its hands, if it is a shade of the face's (not gloves).
    std::vector<std::vector<std::array<float, 3>>> skinRefs(layerSrc.size());
    for (size_t l = 0; l < layerSrc.size(); ++l) {
        if (!(layerSrc[l].flags & AL_SKIN)) continue;
        skinRefs[l].push_back({ info.skinColor[0], info.skinColor[1], info.skinColor[2] });
        if (!(layerSrc[l].flags & AL_CLOTHES)) continue;
        std::vector<float> rs, gs, bs;
        for (const AvatarVertex& v : res.vertices) {
            if (v.layer != l || v.region != AR_HAND) continue;
            const Image& im = colors[l];
            const int x = std::clamp((int)(v.uv[0] * im.w), 0, im.w - 1), y = std::clamp((int)(v.uv[1] * im.h), 0, im.h - 1);
            const std::uint8_t* p = &im.rgba[((size_t)y * im.w + x) * 4];
            rs.push_back(p[0] / 255.0f); gs.push_back(p[1] / 255.0f); bs.push_back(p[2] / 255.0f);
        }
        if (rs.size() < 5) continue;
        auto median = [](std::vector<float>& v) { std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end()); return v[v.size() / 2]; };
        const std::array<float, 3> hand = { median(rs), median(gs), median(bs) };
        float y0, cb0, cr0, y1, cb1, cr1;
        YCbCr(info.skinColor[0] * 255, info.skinColor[1] * 255, info.skinColor[2] * 255, y0, cb0, cr0);
        YCbCr(hand[0] * 255, hand[1] * 255, hand[2] * 255, y1, cb1, cr1);
        if ((cb1 - cb0) * (cb1 - cb0) + (cr1 - cr0) * (cr1 - cr0) < 15.0f * 15.0f && y1 > 0.5f * y0 && y1 < 1.6f * y0) skinRefs[l].push_back(hand);
    }
    for (size_t l = 0; l < layerSrc.size(); ++l) {
        Layer out;
        out.flags = layerSrc[l].flags;
        if (out.flags & AL_SKIN) SkinMask(colors[l], skinRefs[l]);
        if ((out.flags & AL_CLOTHES) && CoveredAlpha(colors[l], res.vertices, res.indices, (std::uint16_t)l) >= kSwimwearSkin) info.category = AC_SWIMWEAR;
        Compress(colors[l], mipLevels, false, out.color);
        Image nrm;
        if (!layerSrc[l].normal.empty() && LoadTga(layerSrc[l].normal, nrm)) nrm = Resize(nrm, texSize);
        else { nrm.w = nrm.h = texSize; nrm.rgba.assign((size_t)texSize * texSize * 4, 255); for (size_t i = 0; i < nrm.rgba.size(); i += 4) nrm.rgba[i] = nrm.rgba[i + 1] = 128; }
        Compress(nrm, mipLevels, true, out.normal);
        res.layers.push_back(std::move(out));
    }
    res.ok = true;
    return res;
}

// ---------------------------------------------------------------- Clips
struct ClipJob { std::string file; std::uint8_t kind; };

std::uint8_t ClipKind(const std::string& n) {
    if (Has(n, "crouch_idle")) return CK_CROUCH;
    if (Has(n, "look_around")) return CK_LOOK_AROUND;
    if (Has(n, "breathe")) return CK_BREATHE;
    if (Has(n, "idle")) return CK_IDLE;
    if (Has(n, "run_injured")) return CK_ZOMBIE_RUN;
    if (Has(n, "walk_injured") || Has(n, "walk_bruised") || Has(n, "walk_drunk")) return CK_ZOMBIE_WALK;
    if (Has(n, "run_fast")) return CK_RUN_FAST;
    if (Has(n, "run_")) return CK_RUN;
    if (Has(n, "walk_slow")) return CK_WALK_SLOW;
    if (Has(n, "walk_fast")) return CK_WALK_FAST;
    return CK_WALK;
}

bool ImportClip(const ClipJob& job, const std::vector<AvatarBone>& bones, AvatarClip& clip, std::string& error) {
    ufbx_load_opts opts = {};
    opts.load_external_files = false;
    ufbx_error err;
    ufbx_scene* scene = ufbx_load_file(job.file.c_str(), &opts, &err);
    if (!scene) { error = job.file + ": " + std::string(err.description.data); return false; }
    if (!scene->anim_stacks.count) { ufbx_free_scene(scene); error = job.file + ": no animation"; return false; }
    const ufbx_anim_stack* stack = scene->anim_stacks.data[0];
    std::string name = fs::path(job.file).filename().string();
    if (const size_t dot = name.find('.'); dot != std::string::npos) name = name.substr(0, dot);
    clip.name = name;
    clip.kind = job.kind;
    clip.female = name.rfind("f_", 0) == 0 ? 1 : 0;
    clip.fps = 30.0f;
    clip.duration = (float)(stack->time_end - stack->time_begin);
    clip.frames = std::max(2u, (std::uint32_t)std::lround(clip.duration * clip.fps) + 1);
    const size_t nb = bones.size();
    clip.animated.assign(nb, 0);
    clip.rot.assign((size_t)clip.frames * nb * 4, 0.0f);
    clip.root.assign((size_t)clip.frames * 3, 0.0f);
    std::vector<ufbx_node*> nodes(nb, nullptr);
    for (size_t b = 0; b < nb; ++b) { nodes[b] = FindBone(scene, bones[b].name); clip.animated[b] = nodes[b] ? 1 : 0; }
    if (nodes[0]) clip.rootHeight = (float)nodes[0]->node_to_world.m13;
    for (std::uint32_t f = 0; f < clip.frames; ++f) {
        const double t = stack->time_begin + (stack->time_end - stack->time_begin) * f / (clip.frames - 1);
        for (size_t b = 0; b < nb; ++b) {
            float* q = &clip.rot[((size_t)f * nb + b) * 4];
            if (!nodes[b]) { q[3] = 1.0f; continue; }
            const ufbx_transform tr = ufbx_evaluate_transform(stack->anim, nodes[b], t);
            q[0] = (float)tr.rotation.x; q[1] = (float)tr.rotation.y; q[2] = (float)tr.rotation.z; q[3] = (float)tr.rotation.w;
            if (f > 0) {   // Keep each bone's quaternions on one side, so blending between frames takes the short way
                const float* p = q - nb * 4;
                if (p[0] * q[0] + p[1] * q[1] + p[2] * q[2] + p[3] * q[3] < 0.0f) for (int k = 0; k < 4; ++k) q[k] = -q[k];
            }
            if (b == 0) {
                clip.root[f * 3] = (float)tr.translation.x; clip.root[f * 3 + 1] = (float)tr.translation.y; clip.root[f * 3 + 2] = (float)tr.translation.z;
            }
        }
    }
    // Forward travel: measured (the clip's speed), then taken out so the figure walks on the spot.
    const float dx = clip.root[(clip.frames - 1) * 3] - clip.root[0], dz = clip.root[(clip.frames - 1) * 3 + 2] - clip.root[2];
    clip.speed = std::sqrt(dx * dx + dz * dz) / 100.0f / std::max(clip.duration, 1e-3f);
    float mx = 0, mz = 0;
    for (std::uint32_t f = 0; f < clip.frames; ++f) {
        const float s = (float)f / (clip.frames - 1);
        clip.root[f * 3] -= dx * s;
        clip.root[f * 3 + 2] -= dz * s;
        mx += clip.root[f * 3] / clip.frames; mz += clip.root[f * 3 + 2] / clip.frames;
    }
    for (std::uint32_t f = 0; f < clip.frames; ++f) { clip.root[f * 3] -= mx; clip.root[f * 3 + 2] -= mz; }   // Centred on the spot
    ufbx_free_scene(scene);
    return true;
}

} // namespace

bool ImportRocketbox(const ImportOptions& opts, std::string& error, const std::function<void(const std::string&)>& log) {
    const fs::path src = opts.sourceDir;
    const fs::path avatarsDir = src / "Assets" / "Avatars", animDir = src / "Assets" / "Animations";
    if (!fs::is_directory(avatarsDir)) { error = "no " + avatarsDir.string() + " (run zsim fetch-avatars first)"; return false; }
    if (opts.textureSize < 64 || opts.textureSize > 2048 || (opts.textureSize & (opts.textureSize - 1))) { error = "--tex must be a power of two, 64..2048"; return false; }

    std::vector<std::string> only;
    for (size_t p = 0; p < opts.only.size();) {
        const size_t c = opts.only.find(',', p);
        only.push_back(opts.only.substr(p, c == std::string::npos ? std::string::npos : c - p));
        p = c == std::string::npos ? opts.only.size() : c + 1;
    }
    std::vector<Job> jobs;
    std::vector<std::string> seen;   // Upstream repeats a few avatars (Professions/Female_Party_*: an FBX, no textures)
    const std::pair<const char*, std::uint8_t> cats[] = { { "Adults", AC_ADULT }, { "Children", AC_CHILD }, { "Professions", AC_WORKWEAR } };
    for (auto [cat, code] : cats) {
        std::error_code ec;
        std::vector<fs::path> dirs;
        for (const auto& e : fs::directory_iterator(avatarsDir / cat, ec)) if (e.is_directory()) dirs.push_back(e.path());
        std::sort(dirs.begin(), dirs.end());
        for (const fs::path& d : dirs) {
            const std::string name = d.filename().string();
            if (!only.empty() && std::find(only.begin(), only.end(), name) == only.end()) continue;
            if (!fs::exists(d / "Export" / (name + ".fbx")) && !fs::exists(d / "Export" / (name + "_facial.fbx"))) continue;
            if (std::find(seen.begin(), seen.end(), name) != seen.end()) continue;
            seen.push_back(name);
            jobs.push_back({ name, d.string(), name.find("Party") != std::string::npos ? (std::uint8_t)AC_ADULT : code });
        }
    }
    if (jobs.empty()) { error = "no avatars found under " + avatarsDir.string(); return false; }

    // The skeleton: Bip01 bones of the first avatar, then any others the rest add (by name).
    AvatarPack pack;
    for (const Job& job : jobs) {
        fs::path fbx = fs::path(job.dir) / "Export" / (job.name + ".fbx");
        if (!fs::exists(fbx)) fbx = fs::path(job.dir) / "Export" / (job.name + "_facial.fbx");
        ufbx_load_opts lo = {};
        lo.load_external_files = false;
        ufbx_error err;
        ufbx_scene* s = ufbx_load_file(fbx.string().c_str(), &lo, &err);
        if (!s) continue;
        std::vector<ufbx_node*> order;   // Parents before children
        for (ufbx_node* n : s->nodes) if (Canonical(n->name.data).rfind("Bip01", 0) == 0) order.push_back(n);
        std::stable_sort(order.begin(), order.end(), [](ufbx_node* a, ufbx_node* b) {
            if (a->node_depth != b->node_depth) return a->node_depth < b->node_depth;
            return Canonical(a->name.data) == "Bip01" && Canonical(b->name.data) != "Bip01";
        });
        for (ufbx_node* n : order) {
            if (BoneIndex(pack.bones, n->name.data) >= 0) continue;
            int parent = -1;
            for (ufbx_node* p = n->parent; p && parent < 0; p = p->parent) parent = BoneIndex(pack.bones, p->name.data);
            pack.bones.push_back({ Canonical(n->name.data), parent });
        }
        ufbx_free_scene(s);
        if (&job == &jobs.front() && pack.bones.empty()) { error = "first avatar has no Bip01 skeleton"; return false; }
    }
    if (pack.bones.empty() || pack.bones[0].name != "Bip01") { error = "skeleton root is not Bip01"; return false; }
    log("skeleton: " + std::to_string(pack.bones.size()) + " bones; importing " + std::to_string(jobs.size()) + " avatars");

    int levels = 0;
    for (int s = opts.textureSize; s >= 1; s /= 2) ++levels;   // Down to 1 x 1 (a block each below 4 x 4)
    pack.texSize = (std::uint32_t)opts.textureSize;
    pack.mipLevels = (std::uint32_t)levels;
    // Source (cm, Y up, facing +Z) -> model (m, Z up, facing +X): x = z, y = x, z = y.
    const float toModel[12] = { 0, 0, 0.01f, 0, 0.01f, 0, 0, 0, 0, 0.01f, 0, 0 };
    std::memcpy(pack.toModel, toModel, sizeof toModel);

    std::vector<AvatarResult> results(jobs.size());
    std::atomic<size_t> next{ 0 }, done{ 0 };
    std::mutex logMutex;
    const unsigned nThreads = opts.threads > 0 ? (unsigned)opts.threads : std::max(1u, std::min(8u, std::thread::hardware_concurrency()));
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < nThreads; ++t)
        pool.emplace_back([&] {
            for (size_t i; (i = next++) < jobs.size();) {
                results[i] = ImportAvatar(jobs[i], pack.bones, opts.textureSize, levels);
                std::lock_guard<std::mutex> lk(logMutex);
                const AvatarResult& r = results[i];
                char line[256];
                if (r.ok) std::snprintf(line, sizeof line, "[%zu/%zu] %s: %zu triangles, %zu bones, %zu layers, %.2f m%s", ++done, jobs.size(), jobs[i].name.c_str(),
                                        r.indices.size() / 3, r.info.clusters.size(), r.layers.size(), r.info.height,
                                        r.info.category == AC_SWIMWEAR ? " (swimwear: not used)" : "");
                else std::snprintf(line, sizeof line, "[%zu/%zu] skipped %s", ++done, jobs.size(), r.error.c_str());
                log(line);
            }
        });
    for (auto& t : pool) t.join();

    for (AvatarResult& r : results) {
        if (!r.ok) continue;
        const std::uint32_t vBase = (std::uint32_t)pack.vertices.size(), layerBase = pack.layerCount;
        for (AvatarVertex& v : r.vertices) v.layer = (std::uint16_t)(v.layer + layerBase);
        r.info.firstIndex = (std::uint32_t)pack.indices.size();
        r.info.indexCount = (std::uint32_t)r.indices.size();
        for (std::uint32_t i : r.indices) pack.indices.push_back(i + vBase);
        pack.vertices.insert(pack.vertices.end(), r.vertices.begin(), r.vertices.end());
        for (Layer& l : r.layers) {
            pack.layerFlags.push_back(l.flags);
            pack.colorData.insert(pack.colorData.end(), l.color.begin(), l.color.end());
            pack.normalData.insert(pack.normalData.end(), l.normal.begin(), l.normal.end());
            ++pack.layerCount;
        }
        pack.avatars.push_back(std::move(r.info));
    }
    if (pack.avatars.empty()) { error = "no avatar could be imported"; return false; }

    // Clips.
    for (const std::string& s : RocketboxClips()) {
        const size_t slash = s.find('/');
        const fs::path file = animDir / ("all_animations_max_motextr_" + s.substr(0, slash)) / (s.substr(slash + 1) + ".max.fbx");
        if (!fs::exists(file)) { log("missing clip " + file.string()); continue; }
        AvatarClip clip;
        std::string err;
        if (!ImportClip({ file.string(), ClipKind(s) }, pack.bones, clip, err)) { log("skipped clip: " + err); continue; }
        char line[200];
        std::snprintf(line, sizeof line, "clip %s: %.2f s, %u frames, %.2f m/s", clip.name.c_str(), clip.duration, clip.frames, clip.speed);
        log(line);
        pack.clips.push_back(std::move(clip));
    }
    bool haveWalk = false;
    for (const AvatarClip& c : pack.clips) haveWalk |= c.kind == CK_WALK;
    if (!haveWalk) { error = "no walking clip found under " + animDir.string(); return false; }

    std::error_code ec;
    fs::create_directories(fs::path(opts.outFile).parent_path(), ec);
    if (!SaveAvatarPack(opts.outFile, pack, error)) return false;
    char line[200];
    std::snprintf(line, sizeof line, "wrote %s: %zu avatars, %zu clips, %zu vertices, %zu triangles, %u texture layers (%.0f MB)",
                  opts.outFile.c_str(), pack.avatars.size(), pack.clips.size(), pack.vertices.size(), pack.indices.size() / 3, pack.layerCount,
                  (double)fs::file_size(opts.outFile, ec) / 1e6);
    log(line);
    return true;
}

} // namespace avatars
