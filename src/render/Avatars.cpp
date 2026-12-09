#include "Avatars.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace render {
namespace {

constexpr float kPi = 3.14159265f;

// ---- Small affine maths (3 x 4 row-major: rotation/scale columns 0-2, translation column 3)
struct M34 { float m[12]; };

M34 Mul(const M34& a, const M34& b) {
    M34 c;
    for (int r = 0; r < 3; ++r) {
        const float* ar = a.m + r * 4;
        for (int k = 0; k < 4; ++k)
            c.m[r * 4 + k] = ar[0] * b.m[k] + ar[1] * b.m[4 + k] + ar[2] * b.m[8 + k] + (k == 3 ? ar[3] : 0.0f);
    }
    return c;
}

M34 FromTRS(const float t[3], const float q[4], const float s[3]) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    const float R[9] = { 1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w),
                         2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
                         2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y) };
    M34 m;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) m.m[r * 4 + c] = R[r * 3 + c] * s[c];
        m.m[r * 4 + 3] = t[r];
    }
    return m;
}

void AxisAngle(float ax, float ay, float az, float angle, float R[9]) {
    const float l = std::sqrt(ax * ax + ay * ay + az * az);
    if (l < 1e-8f || std::fabs(angle) < 1e-7f) { const float I[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }; std::memcpy(R, I, sizeof I); return; }
    ax /= l; ay /= l; az /= l;
    const float c = std::cos(angle), s = std::sin(angle), t = 1 - c;
    R[0] = t * ax * ax + c;      R[1] = t * ax * ay - s * az; R[2] = t * ax * az + s * ay;
    R[3] = t * ax * ay + s * az; R[4] = t * ay * ay + c;      R[5] = t * ay * az - s * ax;
    R[6] = t * ax * az - s * ay; R[7] = t * ay * az + s * ax; R[8] = t * az * az + c;
}

// Turns a bone about its own pivot by R (given in the skeleton's space): its children follow.
void PreRotate(M34& g, const float R[9]) {
    float out[9];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) out[r * 3 + c] = R[r * 3] * g.m[c] + R[r * 3 + 1] * g.m[4 + c] + R[r * 3 + 2] * g.m[8 + c];
    for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) g.m[r * 4 + c] = out[r * 3 + c];
}

// Swings a bone (Biped bones point along their local +x) towards a direction, by weight 0..1.
void PointBone(M34& g, float dx, float dy, float dz, float weight) {
    if (weight <= 0.0f) return;
    float cx = g.m[0], cy = g.m[4], cz = g.m[8];
    const float cl = std::sqrt(cx * cx + cy * cy + cz * cz), dl = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (cl < 1e-8f || dl < 1e-8f) return;
    cx /= cl; cy /= cl; cz /= cl; dx /= dl; dy /= dl; dz /= dl;
    const float ax = cy * dz - cz * dy, ay = cz * dx - cx * dz, az = cx * dy - cy * dx;
    const float angle = std::atan2(std::sqrt(ax * ax + ay * ay + az * az), cx * dx + cy * dy + cz * dz);
    float R[9];
    AxisAngle(ax, ay, az, angle * std::min(weight, 1.0f), R);
    PreRotate(g, R);
}

void Nlerp(const float* a, const float* b, float t, float* out) {
    const float sign = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3] < 0 ? -1.0f : 1.0f;
    float l = 0;
    for (int k = 0; k < 4; ++k) { out[k] = a[k] * (1 - t) + b[k] * sign * t; l += out[k] * out[k]; }
    l = 1.0f / std::sqrt(std::max(l, 1e-12f));
    for (int k = 0; k < 4; ++k) out[k] *= l;
}

// ---- Variety from the look hash
unsigned Mix(unsigned look, unsigned salt) {
    unsigned x = look ^ (salt * 0x9E3779B9u);
    x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; x ^= x >> 16;
    return x;
}
float U(unsigned look, unsigned salt) { return (Mix(look, salt) >> 8) * (1.0f / 16777216.0f); }
float N(unsigned look, unsigned salt) {   // Standard normal, clamped to 2.5 sd
    const float u1 = std::max(U(look, salt), 1e-6f), u2 = U(look, salt + 101);
    return std::clamp(std::sqrt(-2.0f * std::log(u1)) * std::cos(2 * kPi * u2), -2.5f, 2.5f);
}

// Median stature by age (CDC growth charts), boys and girls 0-17.
const float kBoy[18] = { 0.70f, 0.80f, 0.87f, 0.96f, 1.03f, 1.10f, 1.16f, 1.22f, 1.28f, 1.34f, 1.39f, 1.44f, 1.50f, 1.57f, 1.64f, 1.70f, 1.74f, 1.76f };
const float kGirl[18] = { 0.69f, 0.79f, 0.86f, 0.95f, 1.02f, 1.09f, 1.15f, 1.21f, 1.27f, 1.33f, 1.38f, 1.45f, 1.52f, 1.57f, 1.60f, 1.62f, 1.62f, 1.63f };

bool StartsWith(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }

} // namespace

bool AvatarLibrary::Load(const std::string& path, std::string& error) {
    if (!LoadAvatarPack(path, m_Pack, error)) return false;
    if (m_Pack.avatars.empty() || m_Pack.clips.empty()) { error = "avatar pack " + path + " is empty"; return false; }
    m_MaxClusters = 0;
    for (auto& v : m_Pool) for (auto& p : v) p.clear();
    for (auto& k : m_Clips) for (auto& c : k) c.clear();
    for (size_t i = 0; i < m_Pack.avatars.size(); ++i) {
        const AvatarInfo& a = m_Pack.avatars[i];
        m_MaxClusters = std::max(m_MaxClusters, (int)a.clusters.size());
        int pool = 0;
        const std::string& n = a.name;
        if (a.category == AC_SWIMWEAR) continue;   // Nobody walks the streets in a swimsuit
        if (a.category == AC_CHILD) pool = 3;
        else if (StartsWith(n, "Police") || StartsWith(n, "Fire") || StartsWith(n, "Military") || StartsWith(n, "Pilot") || StartsWith(n, "Security")) pool = 2;
        else if (StartsWith(n, "Chef") || StartsWith(n, "Construction") || StartsWith(n, "Delivery") || StartsWith(n, "Gardener") ||
                 StartsWith(n, "Medical") || StartsWith(n, "Wood")) pool = 1;
        else if (StartsWith(n, "Sports")) pool = 4;
        m_Pool[a.female ? 1 : 0][pool].push_back((int)i);
    }
    for (size_t i = 0; i < m_Pack.clips.size(); ++i) m_Clips[m_Pack.clips[i].kind][m_Pack.clips[i].female ? 1 : 0].push_back((int)i);
    static const char* names[B_COUNT] = { "Bip01 Spine", "Bip01 Spine1", "Bip01 Neck", "Bip01 Head", "Bip01 L UpperArm", "Bip01 L Forearm",
                                          "Bip01 R UpperArm", "Bip01 R Forearm" };
    for (int b = 0; b < B_COUNT; ++b) {
        m_Bone[b] = -1;
        for (size_t i = 0; i < m_Pack.bones.size(); ++i) if (m_Pack.bones[i].name == names[b]) m_Bone[b] = (int)i;
    }
    // Layer flags go into each vertex (the shader reads them with the layer), so no per-layer table is needed.
    for (AvatarVertex& v : m_Pack.vertices) v.pad = v.layer < m_Pack.layerFlags.size() ? m_Pack.layerFlags[v.layer] : 0;
    return true;
}

Appearance AvatarLibrary::Choose(unsigned look, bool female, int age, bool zombie) const {
    Appearance a;
    const int sex = female ? 1 : 0;
    const bool child = age < 13;
    const std::vector<int>* pool = &m_Pool[sex][0];
    bool plainClothes = true;
    if (child && !m_Pool[sex][3].empty()) pool = &m_Pool[sex][3];
    else if (!child && age >= 18) {
        const float u = U(look, 1);
        if (u < 0.06f && !m_Pool[sex][2].empty()) { pool = &m_Pool[sex][2]; plainClothes = false; }
        else if (u < 0.18f && !m_Pool[sex][1].empty()) { pool = &m_Pool[sex][1]; plainClothes = false; }
        else if (u < 0.21f && age < 60 && !m_Pool[sex][4].empty()) pool = &m_Pool[sex][4];   // Out running or in a team kit
    }
    if (pool->empty()) pool = &m_Pool[sex][0];
    if (pool->empty()) pool = &m_Pool[1 - sex][0];
    if (pool->empty()) return a;
    a.avatar = (*pool)[Mix(look, 2) % pool->size()];

    // Height: median for age and sex, a normal spread, and a little shrinking in old age.
    const int ag = std::clamp(age, 0, 120);
    const float median = ag < 18 ? (female ? kGirl[ag] : kBoy[ag]) : (female ? 1.62f : 1.757f);
    const float sd = ag < 18 ? median * 0.045f : (female ? 0.07f : 0.075f);
    a.height = median + sd * N(look, 3) - std::max(0, ag - 50) * 0.0012f - std::max(0, ag - 70) * 0.0010f;
    a.width = child ? 0.95f + 0.08f * U(look, 5) : 0.93f + 0.15f * U(look, 5) + (ag > 40 ? 0.03f : 0.0f);
    a.elder = ag >= 70;
    a.stoop = ag >= 75 ? std::min(1.0f, (ag - 75) / 15.0f) * (0.5f + 0.5f * U(look, 6)) : 0.0f;
    a.grey = ag < 45 ? 0.0f : std::clamp((ag - 45) / 30.0f + 0.3f * (U(look, 7) - 0.5f), 0.0f, 1.0f);

    // Clothes: everyday wear varies in colour; uniforms and workwear stay as they are.
    if (plainClothes) {
        if (U(look, 8) < 0.6f) a.topHue = U(look, 9);
        a.topSat = 0.7f + 0.55f * U(look, 10);
        a.topValue = 0.75f + 0.4f * U(look, 11);
        if (U(look, 12) < 0.2f) a.bottomHue = U(look, 13);
        a.bottomSat = 0.8f + 0.3f * U(look, 14);
        a.bottomValue = 0.7f + 0.4f * U(look, 15);
    }
    a.walkVariant = (std::uint8_t)(Mix(look, 16) & 255);
    a.idleVariant = (std::uint8_t)(Mix(look, 17) & 255);
    if (zombie) a.reach = U(look, 18) < 0.45f ? 0.6f + 0.35f * U(look, 19) : 0.15f * U(look, 19);
    return a;
}

int AvatarLibrary::Clip(AvatarClipKind kind, bool female, unsigned variant) const {
    static const AvatarClipKind fallback[CK_KIND_COUNT] = { CK_BREATHE, CK_WALK, CK_WALK, CK_WALK, CK_WALK_FAST, CK_RUN, CK_WALK_SLOW,
                                                             CK_RUN, CK_IDLE, CK_IDLE, CK_IDLE };
    for (int tries = 0; tries < 4; ++tries) {
        const std::vector<int>& same = m_Clips[kind][female ? 1 : 0];
        const std::vector<int>& other = m_Clips[kind][female ? 0 : 1];
        if (kind == CK_ZOMBIE_WALK || kind == CK_ZOMBIE_RUN) {   // Shambling gaits suit anyone
            const size_t n = same.size() + other.size();
            if (n) { const size_t i = variant % n; return i < same.size() ? same[i] : other[i - same.size()]; }
        } else {
            if (!same.empty()) return same[variant % same.size()];
            if (!other.empty()) return other[variant % other.size()];
        }
        kind = fallback[kind];
    }
    return m_Pack.clips.empty() ? -1 : 0;
}

bool AvatarLibrary::IsLocomotion(int clip) const { return clip >= 0 && m_Pack.clips[clip].speed > 0.1f; }

float AvatarLibrary::Stride(int clip) const {
    if (clip < 0) return 0.0f;
    const AvatarClip& c = m_Pack.clips[clip];
    return c.speed * c.duration;
}

void AvatarLibrary::Pose(int avatar, const PoseInput& in, float* palette) const {
    const AvatarInfo& av = m_Pack.avatars[avatar];
    const size_t nb = m_Pack.bones.size();
    thread_local std::vector<M34> global;
    global.resize(nb);

    struct Sample { const AvatarClip* c; int i0; float f; float w; };
    Sample smp[2];
    int ns = 0;
    for (int k = 0; k < 2; ++k) {
        const float w = k == 0 ? 1.0f - in.blend : in.blend;
        if (in.clip[k] < 0 || w <= 1e-4f) continue;
        const AvatarClip& c = m_Pack.clips[in.clip[k]];
        float u = std::fmod(in.time[k], c.duration);
        if (u < 0) u += c.duration;
        u = u / c.duration * (c.frames - 1);
        const int i0 = std::min((int)u, (int)c.frames - 2);
        smp[ns++] = { &c, i0, u - i0, w };
    }
    if (ns == 2 && smp[0].w > smp[1].w) std::swap(smp[0], smp[1]);   // Blend towards the heavier one last

    // Arm and body overrides (skeleton space: +z forward, +y up, +x the figure's left).
    const float t = in.actionTime;
    for (size_t b = 0; b < nb; ++b) {
        const BoneTransform& r = av.rest[b];
        float q[4] = { r.q[0], r.q[1], r.q[2], r.q[3] };
        float tr[3] = { r.t[0], r.t[1], r.t[2] };
        bool first = true;
        float rootT[3] = { 0, 0, 0 };
        float wsum = 0;
        for (int k = 0; k < ns; ++k) {
            const Sample& s = smp[k];
            if (s.c->animated[b]) {
                float cq[4];
                Nlerp(&s.c->rot[((size_t)s.i0 * nb + b) * 4], &s.c->rot[((size_t)(s.i0 + 1) * nb + b) * 4], s.f, cq);
                if (first) { std::memcpy(q, cq, sizeof q); first = false; }
                else Nlerp(q, cq, s.w / (wsum + s.w), q);
            }
            if (b == 0) {
                const float scale = av.rootHeight / std::max(1.0f, s.c->rootHeight);
                for (int j = 0; j < 3; ++j)
                    rootT[j] += s.w * scale * (s.c->root[s.i0 * 3 + j] * (1 - s.f) + s.c->root[(s.i0 + 1) * 3 + j] * s.f);
            }
            wsum += s.w;
        }
        if (b == 0 && wsum > 0) for (int j = 0; j < 3; ++j) tr[j] = rootT[j] / wsum;
        const M34 local = FromTRS(tr, q, r.s);
        const int parent = m_Pack.bones[b].parent;
        global[b] = parent >= 0 ? Mul(global[parent], local) : local;
        M34& g = global[b];

        const int bi = (int)b;
        if (bi == m_Bone[B_SPINE1]) {   // A rounded back: half the stoop here, half lower down
            float R[9];
            AxisAngle(1, 0, 0, in.stoop * 0.16f, R);
            PreRotate(g, R);
        } else if (bi == m_Bone[B_SPINE]) {
            float bend = in.stoop * 0.12f;
            if (in.action == PA_BITE) bend += 0.25f + 0.12f * std::sin(t * 9.0f);
            if (in.action == PA_STUN) bend -= 0.18f + 0.1f * std::sin(t * 7.0f);
            if (in.action == PA_MELEE) {   // Twist into the swing
                float R[9];
                AxisAngle(0, 1, 0, 0.35f * std::sin(std::fmod(t, 0.9f) / 0.9f * 2 * kPi), R);
                PreRotate(g, R);
            }
            float R[9];
            AxisAngle(1, 0, 0, bend, R);
            PreRotate(g, R);
        } else if (bi == m_Bone[B_NECK]) {
            float R[9];
            AxisAngle(1, 0, 0, -in.stoop * 0.2f, R);   // Elderly: head back up to look ahead
            PreRotate(g, R);
        } else if (bi == m_Bone[B_L_UPPER] || bi == m_Bone[B_L_FORE] || bi == m_Bone[B_R_UPPER] || bi == m_Bone[B_R_FORE]) {
            const bool left = bi == m_Bone[B_L_UPPER] || bi == m_Bone[B_L_FORE];
            const bool upper = bi == m_Bone[B_L_UPPER] || bi == m_Bone[B_R_UPPER];
            const float side = left ? 1.0f : -1.0f;
            switch (in.action) {
            case PA_GUN:   // Shouldered: right elbow down and out, hand at the cheek; left hand under the barrel
                if (left) PointBone(g, upper ? -0.05f : -0.25f, upper ? -0.55f : 0.15f, upper ? 0.85f : 1.0f, 1);
                else PointBone(g, upper ? -0.35f : 0.45f, upper ? -0.75f : 0.25f, upper ? 0.45f : 0.85f, 1);
                break;
            case PA_BOW:   // Bow arm straight out, string hand drawn back to the cheek (elbow out at shoulder height)
                if (left) PointBone(g, 0.1f, 0.05f, 1, 1);
                else PointBone(g, upper ? -0.9f : 0.7f, upper ? 0.15f : 0.05f, upper ? 0.1f : 0.7f, 1);
                break;
            case PA_MELEE: {   // Right hand: raise, strike down and across, recover; left hand guards
                const float p = std::fmod(t, 0.9f) / 0.9f;
                if (!left) {
                    struct Key { float p, ux, uy, uz, fx, fy, fz; };
                    static const Key keys[] = { { 0.0f, -0.4f, -0.2f, 1.0f, -0.1f, 0.0f, 1.0f },
                                                { 0.45f, -0.5f, 0.75f, -0.2f, -0.1f, 1.0f, -0.4f },
                                                { 0.62f, 0.1f, -0.25f, 1.0f, 0.3f, -0.4f, 1.0f },
                                                { 1.0f, -0.4f, -0.2f, 1.0f, -0.1f, 0.0f, 1.0f } };
                    int k = 0;
                    while (k < 2 && p > keys[k + 1].p) ++k;
                    const float f = std::clamp((p - keys[k].p) / (keys[k + 1].p - keys[k].p), 0.0f, 1.0f);
                    const float s = f * f * (3 - 2 * f);
                    const Key& a = keys[k], & c = keys[k + 1];
                    if (upper) PointBone(g, a.ux + (c.ux - a.ux) * s, a.uy + (c.uy - a.uy) * s, a.uz + (c.uz - a.uz) * s, 1);
                    else PointBone(g, a.fx + (c.fx - a.fx) * s, a.fy + (c.fy - a.fy) * s, a.fz + (c.fz - a.fz) * s, 1);
                } else {
                    PointBone(g, upper ? 0.5f : -0.3f, upper ? -0.5f : 0.6f, 1.0f, 0.8f);
                }
                break;
            }
            case PA_BITE:   // Grabbing ahead
                PointBone(g, side * (upper ? 0.25f : 0.05f), upper ? 0.1f + 0.1f * std::sin(t * 9.0f) : 0.0f, 1, 1);
                break;
            case PA_STUN:   // Arms thrown out, flailing
                PointBone(g, side * 0.9f, upper ? -0.3f + 0.3f * std::sin(t * 7.0f + side) : 0.4f, upper ? -0.2f : 0.3f, 0.9f);
                break;
            default:
                if (in.reach > 0.0f)   // Zombie arms held out in front, swaying a little
                    PointBone(g, side * (upper ? 0.2f : 0.05f), upper ? -0.25f + 0.06f * std::sin(t * 2.3f + side) : -0.12f, 1, in.reach);
                break;
            }
        }
    }

    // Palette: model <- skeleton (posed) <- bind.
    M34 toModel;
    std::memcpy(toModel.m, m_Pack.toModel, sizeof toModel.m);
    const size_t nc = av.clusters.size();
    for (size_t c = 0; c < (size_t)m_MaxClusters; ++c) {
        float* out = palette + c * 12;
        if (c >= nc) { std::memset(out, 0, 12 * sizeof(float)); continue; }
        const AvatarCluster& cl = av.clusters[c];
        M34 g2b;
        std::memcpy(g2b.m, cl.geometryToBone, sizeof g2b.m);
        const M34 p = Mul(toModel, Mul(global[cl.bone], g2b));
        std::memcpy(out, p.m, sizeof p.m);
    }
}

// ---------------------------------------------------------------- Animation state per figure

void FigureAnimator::Update(const AvatarLibrary& lib, const FigureFrame& f, double now, float dt, PoseInput& pose,
                            Appearance& look, float& yaw) {
    State& s = m_States[f.key];
    s.seen = now;
    if (s.fresh) {
        s.look = lib.Choose(f.look, f.female, f.age, f.zombie);
        s.x = f.x; s.y = f.y;
        s.yaw = f.faceX != 0 || f.faceY != 0 ? std::atan2(f.faceY, f.faceX) : U(f.look, 30) * 2 * kPi;
        s.phase = U(f.look, 31);
        s.simSpeed = f.simSpeed;
    }
    dt = std::clamp(dt, 0.0f, 0.25f);
    const float dx = f.x - s.x, dy = f.y - s.y, moved = std::sqrt(dx * dx + dy * dy);
    const float k = 1.0f - std::exp(-dt / 0.15f);
    if (!s.fresh && dt > 0) {
        s.speed += (std::min(moved / std::max(dt, 1e-3f), 400.0f) - s.speed) * k;
        s.simSpeed += (f.simSpeed - s.simSpeed) * k;
    }
    s.x = f.x; s.y = f.y;
    const Appearance& a = s.look;
    look = a;
    if (a.avatar < 0) { s.fresh = false; return; }

    // Which clip: what the figure is doing (simulated speed), not how fast it crosses the screen.
    const bool moving = s.simSpeed > 0.15f && s.speed > 0.02f;
    s.still = moving ? 0.0f : s.still + dt;
    AvatarClipKind kind;
    const float v = s.simSpeed;
    if (f.zombie) kind = moving || s.still < 0.4f ? (v > 2.2f ? CK_ZOMBIE_RUN : CK_ZOMBIE_WALK) : CK_BREATHE;
    else if (f.hiding) kind = CK_CROUCH;
    else if (!moving && s.still >= 0.4f) kind = (a.idleVariant % 3 == 0) ? CK_LOOK_AROUND : (a.idleVariant % 3 == 1 ? CK_BREATHE : CK_IDLE);
    else if (a.elder) kind = v > 2.6f ? CK_WALK_FAST : CK_WALK_SLOW;
    else kind = v < 0.85f ? CK_WALK_SLOW : v < 1.7f ? CK_WALK : v < 2.6f ? CK_WALK_FAST : v < 4.5f ? CK_RUN : CK_RUN_FAST;
    if (f.action == PA_GUN || f.action == PA_BOW || f.action == PA_STUN || (f.action == PA_MELEE && !moving)) kind = f.zombie ? CK_BREATHE : CK_IDLE;
    const int clip = lib.Clip(kind, f.female, kind == CK_IDLE || kind == CK_LOOK_AROUND || kind == CK_BREATHE ? a.idleVariant : a.walkVariant);
    if (clip != s.clip) {
        const bool keepPhase = lib.IsLocomotion(clip) && lib.IsLocomotion(s.clip);
        s.prevClip = s.fresh ? -1 : s.clip;
        s.prevPhase = s.phase;
        s.fade = s.fresh ? 1.0f : 0.0f;
        if (!keepPhase && !s.fresh) s.phase = U(f.look, 32 + clip);
        s.clip = clip;
    }

    // Phase: locomotion follows the ground covered on screen (feet don't slide), at most 1.7 x the clip's own pace;
    // clips on the spot play in real time.
    const float scale = a.height / std::max(0.5f, lib.Pack().avatars[a.avatar].height);
    auto advance = [&](int c, float& phase) {
        if (c < 0) return;
        const AvatarClip& cl = lib.Pack().clips[c];
        float rate = 1.0f / cl.duration;
        if (lib.IsLocomotion(c)) rate = std::min(s.speed / std::max(0.05f, lib.Stride(c) * scale), 1.7f * rate);
        phase = std::fmod(phase + rate * dt, 1.0f);
    };
    advance(s.clip, s.phase);
    advance(s.prevClip, s.prevPhase);
    s.fade = std::min(1.0f, s.fade + dt / 0.3f);

    // Heading: towards the fight, else along the way it moves; turning at a bounded rate.
    float target = s.yaw;
    if (f.faceX != 0 || f.faceY != 0) target = std::atan2(f.faceY, f.faceX);
    else if (moved > 1e-3f) target = std::atan2(dy, dx);
    float d = std::remainder(target - s.yaw, 2 * kPi);
    const float maxTurn = 7.0f * dt;
    s.yaw = s.fresh ? target : s.yaw + std::clamp(d, -maxTurn, maxTurn);
    yaw = s.yaw;

    // Actions restart their timing when they change.
    if (f.action != s.action) { s.action = f.action; s.actionTime = U(f.look, 40) * 0.9f; }
    else s.actionTime += dt;

    const AvatarClip& cur = lib.Pack().clips[s.clip];
    pose.clip[1] = s.clip; pose.time[1] = s.phase * cur.duration;
    pose.clip[0] = s.fade < 1.0f ? s.prevClip : -1;
    pose.time[0] = s.prevClip >= 0 ? s.prevPhase * lib.Pack().clips[s.prevClip].duration : 0.0f;
    pose.blend = pose.clip[0] >= 0 ? s.fade * s.fade * (3 - 2 * s.fade) : 1.0f;
    pose.action = f.action;
    pose.actionTime = s.actionTime;
    pose.stoop = a.stoop;
    pose.reach = f.zombie ? (f.hurrying ? std::max(a.reach, 0.5f) : (a.reach > 0.5f ? a.reach * 0.6f : 0.0f)) : 0.0f;
    s.fresh = false;
}

void FigureAnimator::Expire(double now, double maxAge) {
    for (auto it = m_States.begin(); it != m_States.end();)
        it = now - it->second.seen > maxAge ? m_States.erase(it) : std::next(it);
}

} // namespace render
