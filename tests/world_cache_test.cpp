// Checks that a world loaded from the cache is identical to one loaded from the region pack itself.
// usage: world_cache_test PACKDIR
#include "RegionPack.h"
#include "SimulationEngine.h"
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace {
// Wraps a pack but turns the cache off, forcing a full load.
class NoCache : public SimFeatureSource {
public:
    explicit NoCache(std::shared_ptr<SimFeatureSource> s) : m_S(std::move(s)) {}
    void ForEach(SimLayer l, const SimFeatureVisitor& v) override { m_S->ForEach(l, v); }
    bool FillElevation(const SimParams& p, std::vector<GridNode>& g) override { return m_S->FillElevation(p, g); }
    std::string Describe() const override { return "no-cache " + m_S->Describe(); }
    bool HasLayer(SimLayer l) const override { return m_S->HasLayer(l); }
    bool GetClimateNormals(SimClimateNormals& n) const override { return m_S->GetClimateNormals(n); }
private:
    std::shared_ptr<SimFeatureSource> m_S;
};

int failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

bool SamePts(const std::vector<SimPoint>& a, const std::vector<SimPoint>& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(SimPoint)) == 0);
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: world_cache_test PACKDIR\n"); return 2; }
    std::string err;
    auto pack = gisdata::RegionPackSource::Open(argv[1], &err);
    if (!pack) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    std::filesystem::remove(pack->CachePath());

    SimParams p;
    p.CenterLat = pack->GetManifest().centerLat; p.CenterLon = pack->GetManifest().centerLon;
    p.RadiusMeters = pack->GetManifest().radiusMeters;
    p.HumanCount = 100; p.ZombieCount = 1;

    auto load = [&](std::shared_ptr<SimFeatureSource> src) {
        auto e = std::make_unique<SimulationEngine>();
        p.Source = src;
        e->InitializeWorld(p, [](int, const std::string&) {});
        return e;
    };
    auto fresh = load(std::make_shared<NoCache>(pack));
    auto writer = load(pack);                      // Full load, writes the cache
    CHECK(std::filesystem::exists(pack->CachePath()));
    auto cached = load(pack);                      // Reads the cache

    for (const SimulationEngine* e : { writer.get(), cached.get() }) {
        const auto& g0 = fresh->GetGrid(); const auto& g1 = e->GetGrid();
        CHECK(g0.size() == g1.size());
        int shown = 0, differ = 0;   // Field by field (memcmp would also compare padding)
        for (size_t i = 0; i < g0.size() && i < g1.size(); ++i) {
            const GridNode &a = g0[i], &b = g1[i];
            if (a.ID == b.ID && a.Terrain == b.Terrain && a.Building == b.Building && a.IsRoad == b.IsRoad && a.IsWater == b.IsWater &&
                a.Elevation == b.Elevation && a.VegetationDensity == b.VegetationDensity && a.BuildingRefID == b.BuildingRefID) continue;
            ++differ;
            if (shown++ < 5)
                std::fprintf(stderr, "cell %zu: id %d/%d terrain %d/%d building %d/%d road %d/%d water %d/%d elev %g/%g veg %g/%g ref %d/%d\n", i,
                    a.ID, b.ID, a.Terrain, b.Terrain, a.Building, b.Building, a.IsRoad, b.IsRoad, a.IsWater, b.IsWater,
                    a.Elevation, b.Elevation, a.VegetationDensity, b.VegetationDensity, a.BuildingRefID, b.BuildingRefID);
        }
        if (differ) std::fprintf(stderr, "%d cells differ\n", differ);
        CHECK(differ == 0);
        CHECK(fresh->HasElevation() == e->HasElevation());
        CHECK(fresh->GetRoads().size() == e->GetRoads().size());
        for (size_t i = 0; i < fresh->GetRoads().size() && i < e->GetRoads().size(); ++i) {
            const auto &a = fresh->GetRoads()[i], &b = e->GetRoads()[i];
            if (a.type != b.type || a.name != b.name || !SamePts(a.geometry, b.geometry)) { CHECK(!"road differs"); break; }
        }
        CHECK(fresh->GetBuildings().size() == e->GetBuildings().size());
        for (size_t i = 0; i < fresh->GetBuildings().size() && i < e->GetBuildings().size(); ++i) {
            const auto &a = fresh->GetBuildings()[i], &b = e->GetBuildings()[i];
            if (a.type != b.type || a.SchoolLevel != b.SchoolLevel || a.IsShop != b.IsShop || a.Area != b.Area ||
                a.MaxOccupants != b.MaxOccupants || a.HouseholdCapacity != b.HouseholdCapacity || !SamePts(a.geometry, b.geometry)) {
                std::fprintf(stderr, "building %zu: type %d/%d school %d/%d shop %d/%d area %f/%f maxocc %d/%d cap %d/%d geom %zu/%zu\n", i,
                    a.type, b.type, a.SchoolLevel, b.SchoolLevel, a.IsShop, b.IsShop, a.Area, b.Area, a.MaxOccupants, b.MaxOccupants,
                    a.HouseholdCapacity, b.HouseholdCapacity, a.geometry.size(), b.geometry.size());
                CHECK(!"building differs"); break;
            }
        }
        CHECK(fresh->GetLandCover().size() == e->GetLandCover().size());
        for (size_t i = 0; i < fresh->GetLandCover().size() && i < e->GetLandCover().size(); ++i) {
            const auto &a = fresh->GetLandCover()[i], &b = e->GetLandCover()[i];
            if (a.Type != b.Type || a.Priority != b.Priority || a.RingCounts != b.RingCounts || !SamePts(a.Bezier, b.Bezier)) {
                CHECK(!"land cover differs"); break;
            }
        }
    }
    std::printf("%s: %zu cells, %zu roads, %zu buildings, %zu land-cover shapes\n", failures ? "FAILED" : "OK",
                fresh->GetGrid().size(), fresh->GetRoads().size(), fresh->GetBuildings().size(), fresh->GetLandCover().size());
    return failures ? 1 : 0;
}
