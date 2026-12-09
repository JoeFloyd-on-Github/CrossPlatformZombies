#pragma once
// People's 3D bodies: rigged, textured avatars and motion clips, converted from the Microsoft Rocketbox library
// (MIT licence; zsim fetch-avatars / import-avatars) into one file the app loads (data/avatars/avatars.bin).
// No Qt: written by the importer (src/avatars) and read by render/Avatars.
//
// Spaces: avatar meshes and skeletons stay in the source's own space (centimetres, Y up, facing +Z); poses are
// evaluated there and ToModel turns them into model space (metres, Z up, facing +X, feet at z = 0).
#include <cstdint>
#include <string>
#include <vector>

namespace render {

constexpr char kAvatarPackMagic[8] = { 'C', 'P', 'Z', 'A', 'V', 'T', '0', '1' };
constexpr std::uint32_t kAvatarPackVersion = 1;

struct AvatarVertex {           // 60 bytes; must match avatar.vert's per-vertex inputs
    float pos[3];               // Source space (cm), bind pose
    float normal[3];
    float tangent[4];           // w: handedness
    float uv[2];
    std::uint8_t bones[4];      // Index into the avatar's clusters (its skin palette)
    std::uint8_t weights[4];    // Sum 255
    std::uint16_t layer;        // Texture array layer (AvatarLayer)
    std::uint8_t region;        // AvatarRegion
    std::uint8_t pad = 0;
};

enum AvatarRegion : std::uint8_t { AR_NONE = 0, AR_EYE = 1, AR_MOUTH = 2, AR_HAND = 3 };

// One texture layer per avatar material: colour (rgb; alpha = skin mask on skin materials, coverage on hair /
// lashes) and a tangent-space normal map (x, y).
enum AvatarLayerFlags : std::uint8_t { AL_SKIN = 1, AL_ALPHA_TEST = 2, AL_HAIR = 4, AL_CLOTHES = 8 };

enum AvatarCategory : std::uint8_t { AC_ADULT = 0, AC_CHILD = 1, AC_WORKWEAR = 2, AC_SWIMWEAR = 3 };   // Swimwear: not chosen

struct AvatarBone { std::string name; int parent = -1; };

struct BoneTransform { float t[3] = { 0, 0, 0 }; float q[4] = { 0, 0, 0, 1 }; float s[3] = { 1, 1, 1 }; };

struct AvatarCluster { std::uint16_t bone = 0; float geometryToBone[12] = {}; };   // 3 x 4, row-major

struct AvatarInfo {
    std::string name;            // Female_Adult_01...
    std::uint8_t female = 0, category = AC_ADULT, flags = 0, pad = 0;
    float height = 1.7f;         // Stature (m): soles to eyes / 0.933, so hats and hair do not count
    float rootHeight = 90.0f;    // Bip01 above the feet at rest (cm), to scale the clips' hip height
    std::vector<BoneTransform> rest;        // Per pack bone (local); bones it lacks keep the identity
    std::vector<std::uint8_t> hasBone;      // Per pack bone
    std::vector<AvatarCluster> clusters;    // Skin palette
    std::uint32_t firstIndex = 0, indexCount = 0;   // In the pack's index buffer (indices are pack-global)
    float skinColor[3] = { 0.7f, 0.55f, 0.45f };    // Reference skin tone found on the face
};

enum AvatarClipKind : std::uint8_t {
    CK_IDLE = 0, CK_WALK, CK_WALK_SLOW, CK_WALK_FAST, CK_RUN, CK_RUN_FAST, CK_ZOMBIE_WALK, CK_ZOMBIE_RUN,
    CK_LOOK_AROUND, CK_BREATHE, CK_CROUCH, CK_KIND_COUNT
};

struct AvatarClip {
    std::string name;
    std::uint8_t kind = CK_IDLE, female = 0, pad[2] = {};
    float fps = 30.0f, duration = 1.0f;
    float speed = 0.0f;          // Natural forward speed (m/s) of a locomotion clip (its root motion, removed)
    float rootHeight = 90.0f;    // Bip01 height of the clip's own skeleton (cm)
    std::uint32_t frames = 0;
    std::vector<std::uint8_t> animated;   // Per pack bone: 1 if the clip moves it
    std::vector<float> rot;      // frames x bones x 4 (quaternion x, y, z, w), local
    std::vector<float> root;     // frames x 3: Bip01 translation, forward travel removed
};

struct AvatarPack {
    std::vector<AvatarBone> bones;
    std::vector<AvatarInfo> avatars;
    std::vector<AvatarClip> clips;
    std::vector<AvatarVertex> vertices;
    std::vector<std::uint32_t> indices;
    // Textures: layers of texSize square, mip chains down to 1 x 1 (one block each below 4 x 4). Colour is BC3 (DXT5), normals BC5 (x, y).
    std::uint32_t texSize = 512, mipLevels = 0, layerCount = 0;
    std::vector<std::uint8_t> layerFlags;     // AvatarLayerFlags per layer
    std::vector<std::uint8_t> colorData;      // All layers: per layer its mip chain, largest first
    std::vector<std::uint8_t> normalData;
    float toModel[12] = {};                   // Source space -> model space (3 x 4)

    size_t MipBytes(std::uint32_t level) const;   // One BC block-compressed mip level of one layer
    size_t LayerBytes() const;                    // A whole mip chain
};

bool SaveAvatarPack(const std::string& path, const AvatarPack& pack, std::string& error);
bool LoadAvatarPack(const std::string& path, AvatarPack& pack, std::string& error);

// The Rocketbox motion clips the pack is built from, as "xy/NAME" or "static/NAME"
// (Assets/Animations/all_animations_max_motextr_*/NAME.max.fbx): what zsim fetch-avatars downloads and import-avatars reads.
const std::vector<std::string>& RocketboxClips();

// BC3 / BC5 encoding (importer) and decoding (for GPUs without them). Blocks of 4 x 4 texels.
void EncodeBC3Block(const std::uint8_t rgba[64], std::uint8_t out[16]);
void EncodeBC5Block(const std::uint8_t rg[32], std::uint8_t out[16]);
void DecodeBC3Block(const std::uint8_t in[16], std::uint8_t rgba[64]);
void DecodeBC5Block(const std::uint8_t in[16], std::uint8_t rg[32]);

} // namespace render
