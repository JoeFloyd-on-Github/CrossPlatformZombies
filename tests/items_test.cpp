// Things on the ground (UseGroundItems): a person standing at a pile takes what they want and leaves the rest;
// a better hand weapon is swapped for theirs; something dropped on a building goes into its stores; a calm person
// goes to get a gun they can see.
// usage: items_test PACKDIR
#include "RegionPack.h"
#include "SimulationEngine.h"
#include <cmath>
#include <cstdio>

namespace {
int failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

// Active piles of this type within r metres of (x, y): their total amount (-1 if none).
double PileAmount(const SimulationEngine& e, ResourceType type, double x, double y, double r, int* kind = nullptr) {
    double total = -1.0;
    for (const SimResource& p : e.GetResources())
        if (p.IsActive && p.Type == type && std::hypot(p.X - x, p.Y - y) <= r) { total = (total < 0 ? 0 : total) + p.Amount; if (kind) *kind = p.Kind; }
    return total;
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: items_test PACKDIR\n"); return 2; }
    std::string err;
    auto pack = gisdata::RegionPackSource::Open(argv[1], &err);
    if (!pack) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    SimParams p;
    p.CenterLat = pack->GetManifest().centerLat; p.CenterLon = pack->GetManifest().centerLon;
    p.RadiusMeters = pack->GetManifest().radiusMeters;
    p.HumanCount = 50; p.ZombieCount = 0;
    p.CurrentTimeOfDay = 10.0;
    p.Source = pack;
    SimulationEngine e;
    e.InitializeWorld(p, [](int, const std::string&) {});

    // Two open road spots 25 m apart, well away from buildings and from the 50 scattered at the start.
    const auto& grid = e.GetGrid();
    const int side = (int)std::lround(std::sqrt((double)grid.size()));
    const double cell = 2.0 * p.RadiusMeters / side;
    auto clear = [&](double x, double y) {
        for (double dx = -15; dx <= 15; dx += 5) for (double dy = -15; dy <= 15; dy += 5) if (e.StandingBuildingAt(x + dx, y + dy) >= 0) return false;
        for (const SimResource& r : e.GetResources()) if (r.IsActive && std::hypot(r.X - x, r.Y - y) < 60) return false;
        return true;
    };
    double ax = 0, ay = 0, bx = 0, by = 0; bool found = false;
    for (int i = 0; i < (int)grid.size() && !found; ++i) {
        if (!grid[i].IsRoad) continue;
        ax = (i % side + 0.5) * cell - p.RadiusMeters; ay = (i / side + 0.5) * cell - p.RadiusMeters;
        if (std::hypot(ax, ay) > p.RadiusMeters * 0.6 || !clear(ax, ay)) continue;
        for (int k = 0; k < 8 && !found; ++k) {
            bx = ax + 25 * std::cos(k * 0.785); by = ay + 25 * std::sin(k * 0.785);
            found = clear(bx, by);
        }
    }
    CHECK(found);
    if (!found) return 1;
    std::printf("open road spot %.0f,%.0f\n", ax, ay);

    // 1. Standing on a pile of everything.
    e.SpawnHumanAt(ax, ay);
    const int me = (int)e.GetHumans().size() - 1;
    const unsigned char oldMelee = e.GetHumans()[me].MeleeType;
    CHECK(oldMelee > MW_NONE && oldMelee < MW_AXE);   // An adult starts with a knife, hammer or bat (or better)
    e.PlaceResourceAt(ax + 0.5, ay, RES_GUN, GUN_SHOTGUN, 30);
    e.PlaceResourceAt(ax - 0.5, ay, RES_BOW, BOW_CROSSBOW, 30);
    e.PlaceResourceAt(ax, ay + 0.5, RES_MELEE, MW_AXE, 1);
    e.PlaceResourceAt(ax, ay - 0.5, RES_FOOD, 0, 10);
    e.PlaceResourceAt(ax + 0.5, ay + 0.5, RES_WATER, 0, 10);
    e.PlaceResourceAt(ax - 0.5, ay - 0.5, RES_AMMO, 0, 100);
    for (int s = 0; s < 3; ++s) e.Step(1.0);
    {
        const Human& h = e.GetHumans()[me];
        CHECK(h.NumGuns == 1 && h.GunType == GUN_SHOTGUN);
        CHECK(h.AmmoCount == MAX_CARRY_AMMO);                  // 30 with the gun, 20 from the box
        CHECK(PileAmount(e, RES_AMMO, ax, ay, 3) == 80);        // The rest of the box stays
        CHECK(h.Bows == 1 && h.BowType == BOW_CROSSBOW && h.Arrows == MAX_CARRY_ARROWS);
        CHECK(PileAmount(e, RES_ARROWS, ax, ay, 3) == 30 - MAX_CARRY_ARROWS);
        int kind = -1;
        CHECK(h.MeleeType == MW_AXE);
        CHECK(PileAmount(e, RES_MELEE, ax, ay, 3, &kind) == 1 && kind == oldMelee);   // Their old one, left in its place
        // (Eating and drinking go on: a few seconds use a little of it.)
        CHECK(std::abs(h.FoodDays - MAX_CARRY_FOOD_DAYS) < 0.01 && std::abs(PileAmount(e, RES_FOOD, ax, ay, 3) - (10 - (MAX_CARRY_FOOD_DAYS - 3.0))) < 0.01);
        CHECK(std::abs(h.WaterDays - MAX_CARRY_WATER_DAYS) < 0.01);
        std::printf("taker: %s with %d rounds, %s with %d arrows, %s\n", GUN_SPECS[h.GunType].Name, h.AmmoCount,
                    BOW_SPECS[h.BowType].Name, h.Arrows, MELEE_SPECS[h.MeleeType].Name);
    }

    // 2. A calm person 25 m from a rifle they can see goes and gets it.
    e.PlaceResourceAt(bx, by, RES_GUN, GUN_RIFLE, 10);
    const double sx = bx + (ax - bx) * 0.999, sy = by + (ay - by) * 0.999;   // Near the first spot, 25 m away
    e.SpawnHumanAt(sx + 1.0, sy + 1.0);
    const int walker = (int)e.GetHumans().size() - 1;
    for (int s = 0; s < 60 && e.GetHumans()[walker].NumGuns == 0; ++s) e.Step(1.0);
    CHECK(e.GetHumans()[walker].NumGuns == 1 && e.GetHumans()[walker].GunType == GUN_RIFLE);
    CHECK(PileAmount(e, RES_GUN, bx, by, 3) < 0);

    // 3. Dropped on a building: into its stores.
    int bi = -1;
    for (int i = 0; i < (int)e.GetBuildings().size(); ++i) if (!e.GetBuildings()[i].IsDestroyed && e.GetBuildings()[i].geometry.size() >= 4) { bi = i; break; }
    if (bi >= 0) {
        const SimBuilding& b = e.GetBuildings()[bi];
        // A point inside the outline: the centre if inside, else a vertex nudged towards the centre.
        double px = b.CenterX, py = b.CenterY;
        if (e.StandingBuildingAt(px, py) != bi) { px = b.geometry[0].x + (b.CenterX - b.geometry[0].x) * 0.2; py = b.geometry[0].y + (b.CenterY - b.geometry[0].y) * 0.2; }
        const int guns = b.GunStore, ammo = b.AmmoStore, piles = (int)e.GetResources().size();
        e.PlaceResourceAt(px, py, RES_GUN, GUN_HANDGUN, 15);
        CHECK(e.GetBuildings()[bi].GunStore == guns + 1 && e.GetBuildings()[bi].AmmoStore == ammo + 15);
        CHECK((int)e.GetResources().size() == piles);
    }

    std::printf("%s\n", failures ? "FAILED" : "OK");
    return failures ? 1 : 0;
}
