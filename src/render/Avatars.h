#pragma once
// People's 3D bodies at run time: which avatar and how it is varied for a person (Appearance), posing a skeleton
// from the motion clips plus procedural overrides for fighting, stooping and zombie arms (Pose), and per-figure
// animation state that turns positions on screen into walk cycles and turns (FigureAnimator). No Qt.
#include "AvatarPack.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace render {

// How one person looks: from PersonLook (SimTypes.h), sex and age. Zombies use the person they were.
struct Appearance {
    int avatar = -1;
    float height = 1.7f;       // Stature (m)
    float width = 1.0f;        // Build: sideways and front-to-back scale
    float topHue = 0.0f;       // Clothes above the hips: hue turn (fraction of a circle), saturation and value scale
    float topSat = 1.0f, topValue = 1.0f;
    float bottomHue = 0.0f, bottomSat = 1.0f, bottomValue = 1.0f;
    float grey = 0.0f;         // Grey hair 0..1
    float stoop = 0.0f;        // Bent back (elderly) 0..1
    float reach = 0.0f;        // Zombies: arms raised in front 0..1 when hunting
    std::uint8_t walkVariant = 0, idleVariant = 0;
    bool elder = false;
};

// Fighting and other poses laid over the clips.
enum PoseAction : std::uint8_t { PA_NONE = 0, PA_MELEE, PA_GUN, PA_BOW, PA_BITE, PA_STUN };

struct PoseInput {
    int clip[2] = { -1, -1 };  // Clips blended: clip[0] fading out, clip[1] in
    float time[2] = { 0, 0 };  // Seconds into each
    float blend = 1.0f;        // Weight of clip[1]
    std::uint8_t action = PA_NONE;
    float actionTime = 0.0f;   // Seconds into the action (melee swings and bites repeat)
    float stoop = 0.0f;
    float reach = 0.0f;
};

class AvatarLibrary {
public:
    bool Load(const std::string& path, std::string& error);
    const AvatarPack& Pack() const { return m_Pack; }
    std::vector<AvatarVertex>& Vertices() { return m_Pack.vertices; }   // For freeing after the GPU upload
    int MaxClusters() const { return m_MaxClusters; }

    Appearance Choose(unsigned look, bool female, int age, bool zombie) const;
    // A clip of the kind, of the person's sex where there is one; variant picks among several.
    int Clip(AvatarClipKind kind, bool female, unsigned variant) const;
    bool IsLocomotion(int clip) const;
    float Stride(int clip) const;      // Metres travelled per cycle at natural size (0 for clips on the spot)

    // Skin palette for the avatar in this pose: MaxClusters() x 12 floats (3 x 4 rows, model space, metres).
    void Pose(int avatar, const PoseInput& in, float* palette) const;

private:
    AvatarPack m_Pack;
    int m_MaxClusters = 0;
    std::vector<int> m_Pool[2][5];     // [female][0 everyday, 1 workwear, 2 uniform, 3 child, 4 sports kit]
    std::vector<int> m_Clips[CK_KIND_COUNT][2];
    enum { B_SPINE, B_SPINE1, B_NECK, B_HEAD, B_L_UPPER, B_L_FORE, B_R_UPPER, B_R_FORE, B_COUNT };
    int m_Bone[B_COUNT] = {};
};

// What the renderer knows about a figure this frame.
struct FigureFrame {
    std::uint32_t key = 0;     // Humans 2 x ID, zombies 2 x ID + 1
    float x = 0, y = 0;        // Shown position (m)
    float simSpeed = 0;        // m/s of simulated time, over the last step
    float faceX = 0, faceY = 0;// Facing while fighting (0, 0: the way it moves)
    unsigned look = 0;
    bool zombie = false, female = false, hiding = false, hurrying = false;
    int age = 30;
    std::uint8_t action = PA_NONE;
};

class FigureAnimator {
public:
    // Moves the figure's animation on by dt real seconds; returns its pose, look, heading (radians, 0 = +x).
    void Update(const AvatarLibrary& lib, const FigureFrame& f, double now, float dt, PoseInput& pose,
                Appearance& look, float& yaw);
    void Expire(double now, double maxAge = 3.0);   // Forget figures not seen for a while
    void Clear() { m_States.clear(); }

private:
    struct State {
        Appearance look;
        int clip = -1, prevClip = -1;
        float phase = 0, prevPhase = 0, fade = 1;
        float yaw = 0, x = 0, y = 0, speed = 0, simSpeed = 0, actionTime = 0, still = 0;
        std::uint8_t action = PA_NONE;
        double seen = 0;
        bool fresh = true;
    };
    std::unordered_map<std::uint32_t, State> m_States;
};

} // namespace render
