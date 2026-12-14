#pragma once
// GPU-ready geometry for the static world, built once per loaded world on a worker thread (no Qt, no GPU
// calls). The renderer uploads it as-is. Coordinates are simulation metres: x east, y north, z up, with
// z = 0 at the lowest terrain point so floats keep millimetre precision.
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "SimTypes.h"

class SimulationEngine;

namespace render {

struct Vertex {                 // 40 bytes
    float x, y, z;
    float nx, ny, nz;
    std::uint8_t r, g, b, a;    // a: on a home's wall, window bays + 16 x floors (mesh.frag draws the windows); else 0
    float id;                   // Building index (for its live status), or -1
    float wu = -1, wv = -1;     // On a home's wall: position in window bays along it, and in floors up it
};

// A run of indices covering one ~1 km tile, with its bounding box, for frustum and distance culling.
struct Chunk {
    std::uint32_t firstIndex = 0, indexCount = 0;
    float minX = 0, minY = 0, minZ = 0, maxX = 0, maxY = 0, maxZ = 0;
};

struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<Chunk> chunks;   // Cover all indices, in order
    bool empty() const { return indices.empty(); }
};

constexpr float kChunkMeters = 1000.0f;

// Coarse terrain height lookup (shared by the mesh builder and agent placement).
struct HeightField {
    int size = 0;               // size x size samples at cell centres
    float cell = 0;             // metres between samples
    float radius = 0;           // world half-width (metres)
    std::vector<float> z;       // relative heights (metres above the minimum)
    float At(float x, float y) const;   // Bilinear; clamps at the edges
};

// A place to write a road's name: anchor point on the road, its direction, and how important the road is.
struct RoadLabel {
    std::string name;
    float x = 0, y = 0;      // Anchor (metres)
    float dx = 1, dy = 0;    // Road direction at the anchor (unit vector)
    unsigned char major = 0; // 1 = secondary road or bigger (shown when zoomed out)
};

struct WorldMeshes {
    float radius = 0;           // World half-width in metres
    float minElevation = 0;     // Absolute elevation of z = 0
    float maxHeight = 0;        // Highest terrain point (relative)
    HeightField height;

    Mesh terrain;               // Heightfield surface (colour comes from the land-cover texture)
    Mesh buildings;             // Extruded footprints, coloured by use
    std::vector<float> buildingBase;   // Each building's ground level (z of its walls' foot), by building index; ruins are drawn as a low heap above it
    Mesh roads;                 // Ribbons draped on the terrain

    // Land-cover colour texture covering the whole world square, RGBA8, row 0 = south edge. Roads are painted
    // in too, so the far view (where road and building chunks are culled) still shows the street network.
    int landTexSize = 0;
    std::vector<std::uint8_t> landTex;

    // Road-name anchors, every ~700 m on major roads and ~220 m on minor streets, bucketed by 1 km chunk
    // (labelCells[cy * labelGrid + cx] lists indices into roadLabels).
    std::vector<RoadLabel> roadLabels;
    int labelGrid = 0;
    std::vector<std::vector<int>> labelCells;

    // Road ribbons as drawn (they sit 0.25-0.6 m above the terrain), indexed by 50 m cell, so things can be put on
    // the road surface (SurfaceAt) rather than inside it.
    // side: photo-realistic view only, the raised strip beside the road (grass verge + sidewalk) in metres, 0 = none.
    struct RoadSurface { float ax, ay, bx, by, halfWidth, lift; int pieces; float side = 0; };
    std::vector<RoadSurface> roadSurfaces;
    std::vector<std::pair<int, int>> roadSurfaceCells;   // (cell, index into roadSurfaces), sorted
    int roadSurfaceGrid = 0;
    // Terrain height there, or the road's surface on a road. photo: also the photo-realistic view's curbs, verges and
    // sidewalks (raised beside the road) and the shoulders that slope from them down to the ground.
    float SurfaceAt(float x, float y, bool photo = false) const;
    // Per engine road: verge and sidewalk widths each side in the photo-realistic view (both 0: no sidewalk).
    struct RoadSide { float verge = 0, walk = 0; };
    std::vector<RoadSide> roadSides;

    size_t TriangleCount() const { return (terrain.indices.size() + buildings.indices.size() + roads.indices.size()) / 3; }
};

// Shared with the photo-realistic builder (PhotoWorld): sizes the classic meshes use.
float RoadHalfWidth(RoadType t);
float RoadLift(RoadType t);                       // Height of the ribbon above the terrain
float BuildingHeightFor(const SimBuilding& b);    // OSM height, or a typical height for its use
constexpr float kCurbHeight = 0.15f;              // Photo view: sidewalk and verge above the road surface
constexpr float kShoulderMeters = 1.2f;           // Photo view: slope from the raised edge down to the terrain

// Reads the engine's loaded world (grid, buildings, roads). Call after InitializeWorld, without the sim running
// a step at the same time (the world geometry itself never changes during a run).
WorldMeshes BuildWorldMeshes(const SimulationEngine& engine);

} // namespace render
