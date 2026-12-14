#pragma once
// Photo-realistic world geometry (Qt-free). The GIS data gives the shapes (building outlines, road centre lines and
// widths, water outlines, forest and land-use areas); everything drawn on them is generated: houses whose walls, roofs,
// windows and colours follow a style shared by their neighbourhood, pitched roofs fitted to the outline, chimneys and
// rooftop plant, roads with lane markings, curbs, verges, sidewalks and crossings, trees placed by land use, and the
// barricades people build (boarded windows, sandbag walls, log palisades, sheet-metal walls with wire).
//
// The static world is built in 1 km chunks on demand (BuildPhotoChunk), so only the area round the camera is held;
// barricades change with the simulation and are rebuilt from the building status bytes (BuildFortifications).
#include <cstdint>
#include <memory>
#include <vector>

#include "PhotoTextures.h"
#include "WorldMeshes.h"

class SimulationEngine;

namespace render {

enum PhotoMode : std::uint8_t {
    PMODE_PLAIN = 0,    // Texture at (u, v) metres
    PMODE_WALL = 1,     // Building wall: windows from p0..p3 (see PhotoVertex), foundation band, status effects
    PMODE_ROAD = 2,     // Asphalt at world (u, v) = (x, y); lane markings from p0..p3
    PMODE_CUTOUT = 3,   // Alpha-tested (leaves, wire mesh); (u, v) in texture repeats
    PMODE_FOLIAGE = 4,  // Leaf cards of trees: alpha-tested, lit through, normals already bent round the crown
};

// 60 bytes; matches photo_mesh.vert / tree.vert.
struct PhotoVertex {
    float x, y, z;
    float nx, ny, nz;
    float u, v;            // Texture coordinates in metres (divided by the material's tile size in the shader)
    float mat;             // PhotoMaterial layer
    float id;              // Building index (for its live status), or -1
    // PMODE_WALL: p0 = window bays + 64 x floors, p1 = where the first bay starts (m along the wall), p2 = bay width (m),
    //             p3 = window style + 8 x shutters + 16 x floor height in decimetres.
    // PMODE_ROAD: p0 = metres across from the left edge (< 0: no markings), p1 = metres along, p2 = road width,
    //             p3 = metres past the nearest junction's mouth (< 0: inside the junction).
    float p0, p1, p2, p3;
    std::uint8_t r, g, b, mode;   // Tint (albedo x rgb / 255; PMODE_ROAD: r = RoadType, g = 1 with sidewalks), PhotoMode
};

struct PhotoMesh {
    std::vector<PhotoVertex> vertices;
    std::vector<std::uint32_t> indices;
    bool empty() const { return indices.empty(); }
};

// One tree: per-instance data for tree.vert (32 bytes).
struct TreeInstance {
    float x, y, z, scale;
    float yaw, species, tint, seed;   // tint: -1 (darker, bluer) .. 1 (yellower); seed 0..1 for sway
};
enum TreeSpecies { TREE_BROADLEAF = 0, TREE_OVAL, TREE_CONIFER, TREE_SHRUB, TREE_SPECIES_COUNT };

struct TreeModels {
    std::vector<PhotoVertex> vertices;
    std::vector<std::uint32_t> indices;
    struct Range { std::uint32_t firstIndex = 0, indexCount = 0; };
    Range lod[2][TREE_SPECIES_COUNT];   // [0] near (leaf cards), [1] far (a few big cards)
};
const TreeModels& GetTreeModels();

// What the chunk builders need from the loaded world, copied once (the engine keeps changing while chunks build).
struct PhotoSource {
    std::shared_ptr<const WorldMeshes> meshes;   // Heights, road lifts and sidewalk widths
    float radius = 0;
    int chunkGrid = 0;                            // Chunks per side (kChunkMeters each)

    // Land use at the simulation grid's resolution: low 4 bits TerrainType, 0x10 road, 0x20 building, 0x40 water.
    int gridSize = 0;
    float cell = 10;
    std::vector<std::uint8_t> land;
    std::uint8_t LandAt(float x, float y) const;
    // Land-use texture for the photo terrain shader (RGBA8, landTexSize square like WorldMeshes::landTex):
    // R = TerrainType, G = vegetation density, B = 255 on water, A = 255 on a road.
    int landTexSize = 0;
    std::vector<std::uint8_t> landTex;

    struct Building {
        std::uint32_t first = 0, count = 0;   // Outline points (counter-clockwise, not closed) in points
        float base = 0, height = 0, cx = 0, cy = 0, area = 0;
        float doorX = 0, doorY = 0;
        std::uint8_t type = 0;
        bool hasDoor = false, explicitHeight = false;
    };
    std::vector<Building> buildings;
    std::vector<float> points;                    // x, y pairs
    std::vector<std::vector<int>> buildingsByChunk;

    struct RoadPoint { float x, y, along, prevMouth, nextMouth; };   // Mouths: along-distances where junctions end (+-1e9: none)
    struct Road { std::uint32_t first = 0, count = 0; std::uint8_t type = 0; float verge = 0, walk = 0; };
    std::vector<Road> roads;
    std::vector<RoadPoint> roadPoints;
    std::vector<std::vector<std::pair<int, int>>> segmentsByChunk;   // (road, first point of the segment)
    std::vector<std::uint8_t> junctionAt;          // Per road point: 1 where it meets another road

    PhotoMesh water;                               // Lakes, ponds and rivers from the smooth land-cover outlines
    int ChunkOf(float x, float y) const;
};
std::shared_ptr<const PhotoSource> MakePhotoSource(const SimulationEngine& engine, std::shared_ptr<const WorldMeshes> meshes);

struct PhotoChunk {
    int index = -1;                     // cy * chunkGrid + cx
    PhotoMesh solid;                    // Buildings, roads, sidewalks (opaque)
    std::vector<TreeInstance> trees;    // Sorted by species
    std::uint32_t treeFirst[TREE_SPECIES_COUNT] = {}, treeCount[TREE_SPECIES_COUNT] = {};
    float minX = 0, minY = 0, minZ = 0, maxX = 0, maxY = 0, maxZ = 0;
};
PhotoChunk BuildPhotoChunk(const PhotoSource& src, int chunkIndex);

// Building status bytes (RenderSnapshot::BuildingStatus): low 2 bits BuildingStatusCode, then the BUILDING_* flags
// and the fortification level (SimTypes.h). Builds the boards, sandbags, palisades and walls of every barricaded or
// fortified building within radius of (cx, cy).
PhotoMesh BuildFortifications(const PhotoSource& src, const std::vector<unsigned char>& status, float cx, float cy, float radius);

} // namespace render
