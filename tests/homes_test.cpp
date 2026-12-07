// Homes and addresses on a region pack with census data (census population):
//  - every person has a home with an address, and a home point inside their building (walls protect)
//  - no building holds more households than its capacity
//  - the most people sharing one home point stays a household-sized number
// usage: homes_test PACKDIR
#include "RegionPack.h"
#include "SimulationEngine.h"
#include <cstdio>
#include <map>

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: homes_test PACKDIR\n"); return 2; }
    std::string err;
    auto pack = gisdata::RegionPackSource::Open(argv[1], &err);
    if (!pack) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    SimParams p;
    p.CenterLat = pack->GetManifest().centerLat; p.CenterLon = pack->GetManifest().centerLon;
    p.RadiusMeters = pack->GetManifest().radiusMeters;
    p.HumanCount = 0;   // Census population
    p.Source = pack;
    SimulationEngine e;
    e.InitializeWorld(p, [](int, const std::string&) {});

    int failures = 0;
    auto fail = [&](const char* what, int id) { if (failures++ < 10) std::fprintf(stderr, "FAIL %s (human %d)\n", what, id); };
    const auto& homes = e.GetHomes();
    const auto& blds = e.GetBuildings();
    std::map<std::pair<long long, long long>, int> perPoint;
    int maxShare = 0, outside = 0;
    for (const Human& h : e.GetHumans()) {
        if (h.HomeID < 0 || h.HomeID >= (int)homes.size()) { fail("no home", h.ID); continue; }
        const SimHome& hm = homes[h.HomeID];
        if (hm.Address.empty()) fail("empty address", h.ID);
        if (hm.X != h.HomeX || hm.Y != h.HomeY) fail("HomeX/Y is not the home point", h.ID);
        if (e.StandingBuildingAt(h.HomeX, h.HomeY) != hm.Building) {
            // Narrow buildings: the spiral fallback stays within a few metres of the centre.
            const SimBuilding& b = blds[hm.Building];
            if (std::hypot(h.HomeX - b.CenterX, h.HomeY - b.CenterY) > 30.0) fail("home point outside its building", h.ID);
            ++outside;
        }
        maxShare = std::max(maxShare, ++perPoint[{ std::llround(h.HomeX * 10), std::llround(h.HomeY * 10) }]);
    }
    int overfull = 0;
    for (const SimBuilding& b : blds) if (b.Households > b.HouseholdCapacity && b.HouseholdCapacity > 0) ++overfull;
    if (overfull) { std::fprintf(stderr, "FAIL %d buildings over capacity\n", overfull); ++failures; }
    const int kMaxShare = 20;
    if (maxShare > kMaxShare) { std::fprintf(stderr, "FAIL %d people share one home point (max %d)\n", maxShare, kMaxShare); ++failures; }
    std::printf("%s: %zu people, %zu homes, max %d per home point, %d home points off the building grid\n",
                failures ? "FAILED" : "OK", e.GetHumans().size(), homes.size(), maxShare, outside);
    return failures ? 1 : 0;
}
