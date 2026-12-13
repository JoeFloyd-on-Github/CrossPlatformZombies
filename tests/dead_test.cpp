// Every death rises (UseDeadRise, BEHAVIOR.md A.15): a person who dies outdoors rises 15-60 minutes later as a
// zombie with their name; someone resting beside a body deals with it, so nothing rises; a person who dies alone
// inside a building rises inside it and, with nobody left there, walks out of the door. Without UseDeadRise the dead
// stay dead.
// usage: dead_test PACKDIR
#include "RegionPack.h"
#include "SimulationEngine.h"
#include <cmath>
#include <cstdio>
#include <memory>

namespace {
int failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

std::unique_ptr<SimulationEngine> MakeWorld(const std::shared_ptr<gisdata::RegionPackSource>& pack, bool deadRise) {
    SimParams p;
    p.CenterLat = pack->GetManifest().centerLat; p.CenterLon = pack->GetManifest().centerLon;
    p.RadiusMeters = pack->GetManifest().radiusMeters;
    p.HumanCount = 200; p.ZombieCount = 0;
    p.CurrentTimeOfDay = 22.0;   // Evening: most people are at home
    p.UseDeadRise = deadRise;
    p.Source = pack;
    auto e = std::make_unique<SimulationEngine>();
    e->InitializeWorld(p, [](int, const std::string&) {});
    return e;
}

// An open road spot with no building within 15 m and nobody within 80 m.
bool OpenSpot(const SimulationEngine& e, double radius, double& x, double& y, double avoidX = 1e9, double avoidY = 1e9) {
    const auto& grid = e.GetGrid();
    const int side = (int)std::lround(std::sqrt((double)grid.size()));
    const double cell = 2.0 * radius / side;
    for (int i = 0; i < (int)grid.size(); i += 7) {
        if (!grid[i].IsRoad) continue;
        x = (i % side + 0.5) * cell - radius; y = (i / side + 0.5) * cell - radius;
        if (std::hypot(x, y) > radius * 0.6 || std::hypot(x - avoidX, y - avoidY) < 200) continue;
        bool ok = true;
        for (double dx = -15; dx <= 15 && ok; dx += 5) for (double dy = -15; dy <= 15 && ok; dy += 5) if (e.StandingBuildingAt(x + dx, y + dy) >= 0) ok = false;
        for (const Human& h : e.GetHumans()) if (ok && h.IsActive && std::hypot(h.X - x, h.Y - y) < 80) ok = false;
        if (ok) return true;
    }
    return false;
}

void Kill(SimulationEngine& e, int id) { e.SetEditField(SEL_HUMAN, id, "health", 0.0); }
int ZombieOf(const SimulationEngine& e, int humanID) {
    for (int i = 0; i < (int)e.GetZombies().size(); ++i) if (e.GetZombies()[i].OriginalHumanID == humanID) return i;   // Active or not: it may have been killed since
    return -1;
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: dead_test PACKDIR\n"); return 2; }
    std::string err;
    auto pack = gisdata::RegionPackSource::Open(argv[1], &err);
    if (!pack) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    const double R = pack->GetManifest().radiusMeters;

    {
        auto pe = MakeWorld(pack, true);
        SimulationEngine& e = *pe;

        // 1. Dies alone outdoors: lies dead, then rises keeping their name.
        double ax, ay;
        CHECK(OpenSpot(e, R, ax, ay));
        e.SpawnHumanAt(ax, ay);
        const int lone = (int)e.GetHumans().size() - 1;
        Kill(e, lone);
        CHECK(!e.GetHumans()[lone].IsActive);
        CHECK(ZombieOf(e, lone) < 0);                              // Not at once
        // 2. Dies beside someone resting: they deal with the body.
        double bx, by;
        CHECK(OpenSpot(e, R, bx, by, ax, ay));
        e.SpawnHumanAt(bx, by);
        const int victim = (int)e.GetHumans().size() - 1;
        e.SpawnHumanAt(bx + 3, by);
        const int friendID = (int)e.GetHumans().size() - 1;
        e.SetEditField(SEL_HUMAN, friendID, "energy", 0.0);         // Exhausted: rests where they are
        Kill(e, victim);
        // 3. Dies alone indoors: someone at home with nobody else in that building.
        int indoor = -1, building = -1;
        for (const Human& h : e.GetHumans()) {
            if (!h.IsActive || h.InsideBuilding < 0 || e.StandingBuildingAt(h.X, h.Y) != h.InsideBuilding) continue;
            int others = 0;
            for (const Human& o : e.GetHumans()) if (o.IsActive && o.ID != h.ID && o.InsideBuilding == h.InsideBuilding) ++others;
            if (others == 0) { indoor = h.ID; building = h.InsideBuilding; break; }
        }
        CHECK(indoor >= 0);
        if (indoor >= 0) Kill(e, indoor);

        for (int s = 0; s < 65; ++s) e.Step(60.0);                // Just over the hour
        const SimStats st = e.GetGlobalStats();
        std::printf("risen %ld, dealt with %ld, lying dead %ld, deaths other %ld\n", st.DeadRisen, st.BodiesDealtWith, st.CorpsesPending, st.DeathsOther);
        const int zl = ZombieOf(e, lone);
        CHECK(zl >= 0);
        if (zl >= 0) {
            const Zombie& z = e.GetZombies()[zl];
            CHECK(z.Name.First == e.GetHumans()[lone].Name.First);
            CHECK(z.InsideBuilding < 0);
            CHECK(std::hypot(z.OriginX - ax, z.OriginY - ay) < 1.0);   // Rose where they fell
        }
        CHECK(ZombieOf(e, victim) < 0);                            // Dealt with
        CHECK(st.BodiesDealtWith >= 1);
        CHECK(st.DeathsOther == 3);
        if (indoor >= 0) {
            const int zi = ZombieOf(e, indoor);
            CHECK(zi >= 0);
            if (zi >= 0) {
                // Rose inside; with nobody there it heads out of the door (it may already be out).
                const Zombie& z = e.GetZombies()[zi];
                std::printf("indoor zombie: inside %d (building %d), %.1f m from the door\n", z.InsideBuilding, building,
                    std::hypot(z.X - e.GetBuildings()[building].DoorX, z.Y - e.GetBuildings()[building].DoorY));
                int out = -1;
                for (int s = 0; s < 30 && out < 0; ++s) { e.Step(1.0); if (e.GetZombies()[zi].InsideBuilding < 0) out = s; }
                CHECK(e.GetZombies()[zi].InsideBuilding < 0);
            }
        }
    }
    {
        // 4. Without UseDeadRise, the dead stay dead.
        auto pe = MakeWorld(pack, false);
        SimulationEngine& e = *pe;
        double ax, ay;
        CHECK(OpenSpot(e, R, ax, ay));
        e.SpawnHumanAt(ax, ay);
        const int lone = (int)e.GetHumans().size() - 1;
        Kill(e, lone);
        for (int s = 0; s < 65; ++s) e.Step(60.0);
        CHECK(ZombieOf(e, lone) < 0);
        CHECK(e.GetGlobalStats().DeadRisen == 0);
    }

    if (failures) { std::fprintf(stderr, "%d failure(s)\n", failures); return 1; }
    std::printf("dead_test passed\n");
    return 0;
}
