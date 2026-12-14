#pragma once
// Procedural, seamlessly tiling material textures for the photo-realistic view (Qt-free). Each material has an
// albedo map (sRGB, alpha = cut-out coverage for leaves and wire) and a surface map (tangent-space normal in RG,
// roughness in B, ambient occlusion in A). Everything is generated from fixed seeds, so every run (and every
// machine) gets the same pictures; the app can also write them out as PNGs or load replacements (MapRenderer).
#include <cstdint>
#include <vector>

namespace render {

// Keep in step with the PM_* constants and kTileMeters in shaders/photo_common.glsl (they index the texture arrays).
enum PhotoMaterial : int {
    PM_ASPHALT = 0, PM_CONCRETE, PM_GRASS, PM_FOREST_FLOOR, PM_DIRT, PM_SAND, PM_ROCK, PM_BRICK, PM_SIDING, PM_STUCCO,
    PM_SHINGLES, PM_ROOF_FLAT, PM_PANEL, PM_METAL, PM_PLYWOOD, PM_PLANKS, PM_SANDBAG, PM_BARK, PM_LEAVES, PM_CONIFER,
    PM_MUD, PM_CLAY_TILE, PM_CHAINLINK, PM_WATER, PM_STONE, PM_GRAVEL, PM_PAINT, PM_CANOPY,
    PM_COUNT
};

struct PhotoTextureSet {
    int size = 0;                       // Width and height of every layer (power of two)
    int layers = 0;                     // PM_COUNT
    // One mip chain per map: mip[level] holds every layer at that level, layer after layer, RGBA8.
    std::vector<std::vector<std::uint8_t>> albedo, surface;
    int mipCount() const { return (int)albedo.size(); }
};

const char* PhotoMaterialName(int material);     // File name stem, e.g. "asphalt"
float PhotoMaterialTileMeters(int material);     // World size one repeat of the texture covers

// Generates every material at size x size (512 suggested), on several threads.
PhotoTextureSet GeneratePhotoTextures(int size = 512);
// Replaces one layer (level 0, RGBA8 size x size each) and rebuilds that layer's mips.
void SetPhotoTextureLayer(PhotoTextureSet& set, int material, const std::uint8_t* albedo, const std::uint8_t* surface);

} // namespace render
