#pragma once
// 3D models of the things that can lie on the ground (guns, bows, arrows, hand weapons, ammunition, water, food),
// built in code (no Qt, no image files), and the layout of a pile of them for any amount. Drawn by MapRenderer
// with shaders/item.vert/.frag, which give each material its look (ItemMaterial). Metres, z up; each model rests
// on z = 0 around its origin.
#include <cstdint>
#include <vector>

namespace render {

struct ItemVertex {              // 36 bytes; must match item.vert's per-vertex inputs
    float x, y, z;
    float nx, ny, nz;
    std::uint8_t r, g, b, mat;   // Albedo; mat = ItemMaterial
    float u, v;                  // 0..1 across a face, or round (u) and along (v) a tube
};

enum ItemMaterial : std::uint8_t {
    MAT_MATTE = 0, MAT_PLASTIC, MAT_METAL, MAT_WATER, MAT_LABEL, MAT_CARDBOARD, MAT_WOOD, MAT_BRASS, MAT_SHADOW,
    MAT_FLETCH, MAT_PAINTED, MAT_WATER_PACK, MAT_BLADE, MAT_CORD, MAT_CAP,
    MAT_CARTON,                  // A printed card box (one label per face; MAT_LABEL wraps twice round a can)
    MAT_LAMP,                    // A lamp's lens: glows in the tint colour when the tint is bright (a lit lamp)
    MAT_GLOW,                    // Pool of lamp light on the ground (drawn with the shadows, blended; tint = colour)
    MAT_CHAINLINK,               // Diamond wire mesh (holes cut out)
    MAT_SANDBAG,                 // Woven burlap
    MAT_CONCRETE,
    MAT_CORRUGATED,              // Ribbed metal sheet
};

enum ItemModelId : std::uint8_t {
    IM_SHADOW = 0, IM_BOTTLE, IM_WATER_CASE, IM_CAN, IM_FOOD_CASE, IM_AMMO_BOX, IM_AMMO_CAN, IM_CARTRIDGE,
    IM_HANDGUN, IM_SHOTGUN, IM_RIFLE, IM_BOW_HOMEMADE, IM_BOW_HUNTING, IM_CROSSBOW, IM_ARROW,
    IM_KNIFE, IM_HAMMER, IM_BAT, IM_SPEAR, IM_CROWBAR, IM_MACHETE, IM_AXE,
    // Structures (MapRenderer::BuildStructures): street furniture, power, and player-built barriers. Barrier panels
    // and cables run 1 m along y from y = -0.5 to 0.5 (stretched to length by the instance's y scale).
    IM_STREET_LIGHT,             // 8 m pole at the origin, arm and lamp out along +x
    IM_LIGHT_POOL,               // Unit disc of lamp light on the ground (MAT_GLOW)
    IM_SUBSTATION,               // Fenced yard with transformers, about 14 x 10 m round the origin
    IM_GENERATOR_PORTABLE, IM_GENERATOR_TRAILER, IM_GENERATOR_PLANT,
    IM_CABLE,                    // Heavy cable, 1 m along y
    IM_UTILITY_POLE,             // Wooden pole 10 m with a crossarm (OSM power lines)
    IM_BARRIER_SANDBAGS, IM_BARRIER_CHAINLINK, IM_BARRIER_WOOD, IM_BARRIER_PALISADE, IM_BARRIER_SHEET, IM_BARRIER_CONCRETE,
    IM_COUNT
};
constexpr int IM_BARRIER_FIRST = IM_BARRIER_SANDBAGS;   // + BarrierType

struct ItemModel {
    std::uint32_t first = 0, count = 0;   // Range of (non-indexed) triangle vertices
    float lo[3] = {}, hi[3] = {};         // Bounding box
};

struct ItemModels {
    std::vector<ItemVertex> vertices;
    ItemModel models[IM_COUNT];
};
const ItemModels& GetItemModels();   // Built on first use

// One object of a pile: a model at (x, y, z) relative to the pile's spot on the ground, turned by yaw about z after
// tilting by tilt about the model's own x axis (a bottle or can lying on its side), with a tint for labels, caps
// and fletching.
struct ItemPlacement {
    std::uint8_t model = IM_BOTTLE;
    float x = 0, y = 0, z = 0, yaw = 0, tilt = 0;
    std::uint8_t tint[4] = { 255, 255, 255, 255 };
};

// The objects of a pile of `amount` (rounds, arrows or person-days, as SimResource) of a ResourceType/kind,
// laid out the same way every time for the same seed (the pile's ID). Bigger amounts make bigger piles: bottles
// then shrink-wrapped cases of water, cans then cases of food, loose rounds then boxes then ammo cans, a bundle of
// arrows. radius / height: the pile's extent (for its shadow and culling).
void LayoutPile(int type, int kind, float amount, unsigned seed, std::vector<ItemPlacement>& out, float& radius, float& height);

// Where an object of a pile covers the ground: the centre (cx, cy, relative to the pile's spot) and half sizes
// along its own turned x and y axes (hx, hy), and its lowest and highest points (relative to the pile's ground).
struct ItemFootprint { float cx, cy, hx, hy, bottom, top; };
ItemFootprint FootprintOf(const ItemPlacement& p);

} // namespace render
