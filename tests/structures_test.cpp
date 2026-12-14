// Player-built structures and group commands: a closed ring keeps a zombie in (and takes the damage); a chain-link line lets the zombie see through but not walk through; forming a group,
// choosing its leader, renaming, moving its members' home and disbanding it.
// usage: structures_test PACKDIR
#include "RegionPack.h"
#include "SimulationEngine.h"
#include <cmath>
#include <cstdio>

namespace {
int failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)
} // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: structures_test PACKDIR\n"); return 2; }
    std::string err;
    auto pack = gisdata::RegionPackSource::Open(argv[1], &err);
    if (!pack) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    SimParams p;
    p.CenterLat = pack->GetManifest().centerLat; p.CenterLon = pack->GetManifest().centerLon;
    p.RadiusMeters = pack->GetManifest().radiusMeters;
    p.HumanCount = 40; p.ZombieCount = 0;
    p.CurrentTimeOfDay = 12.0;
    p.Source = pack;
    SimulationEngine e;
    e.InitializeWorld(p, [](int, const std::string&) {});

    // An open spot: no buildings within 40 m, on the ground.
    const auto& grid = e.GetGrid();
    const int side = (int)std::lround(std::sqrt((double)grid.size()));
    const double cell = 2.0 * p.RadiusMeters / side;
    auto clear = [&](double x, double y) {
        for (double dx = -40; dx <= 40; dx += 5) for (double dy = -40; dy <= 40; dy += 5) if (e.StandingBuildingAt(x + dx, y + dy) >= 0) return false;
        return true;
    };
    double cx = 0, cy = 0; bool found = false;
    for (int i = 0; i < (int)grid.size() && !found; i += 7) {
        if (!grid[i].IsRoad) continue;
        cx = (i % side + 0.5) * cell - p.RadiusMeters; cy = (i / side + 0.5) * cell - p.RadiusMeters;
        found = std::hypot(cx, cy) < p.RadiusMeters * 0.5 && clear(cx, cy);
    }
    CHECK(found);
    if (!found) return 1;
    std::printf("open spot %.0f,%.0f\n", cx, cy);

    // 1. A zombie shut inside a closed chain-link ring (r = 8 m), a person 15 m outside: it sees them through the
    //    mesh, claws at it, and never gets out. (Barriers stop zombies only: people know the gates. Behind an
    //    opaque wall it would lose sight of them and wander instead, doing no damage.)
    std::vector<SimPoint> ring;
    for (int k = 0; k < 12; ++k) ring.push_back({ cx + 8 * std::cos(k * 0.5236), cy + 8 * std::sin(k * 0.5236) });
    const int ringID = e.AddBarrier(ring, BARRIER_CHAINLINK, true);
    CHECK(ringID >= 0);
    e.SpawnZombieAt(cx, cy);
    const int z = (int)e.GetZombies().size() - 1;
    e.SpawnHumanAt(cx + 15, cy);
    double farthest = 0;
    bool chased = false;
    for (int s = 0; s < 1200; ++s) {   // 10 minutes
        e.Step(0.5);
        const Zombie& zz = e.GetZombies()[z];
        if (!zz.IsActive) break;
        chased |= zz.State != Z_WANDERING;
        farthest = std::max(farthest, std::hypot(zz.X - cx, zz.Y - cy));
    }
    std::printf("ring: zombie chased %d, farthest %.2f m from the middle\n", (int)chased, farthest);
    CHECK(chased);
    CHECK(farthest < 8.0);                             // Never out of the ring
    {
        const SimBarrier& b = e.GetBarriers()[ringID];
        float worst = 1e9f;
        for (float hp : b.EdgeHealth) worst = std::min(worst, hp);
        std::printf("ring: weakest panel %.0f / %.0f HP\n", worst, b.MaxHealth);
        CHECK(worst < b.MaxHealth);                    // It clawed at it
        CHECK(worst > 0);                              // ...but it holds for 10 minutes
    }

    // 2. A chain-link line between a zombie and a person: seen through, not walked through.
    const double lx = cx + 200 > p.RadiusMeters * 0.9 ? cx - 200 : cx + 200;
    const int fence = e.AddBarrier({ { lx, cy - 30 }, { lx, cy + 30 } }, BARRIER_CHAINLINK, false);
    CHECK(fence >= 0);
    e.SpawnHumanAt(lx + 6, cy);
    e.SpawnZombieAt(lx - 6, cy);
    const int z2 = (int)e.GetZombies().size() - 1;
    bool crossed = false;
    for (int s = 0; s < 240; ++s) {   // 2 minutes
        e.Step(0.5);
        const Zombie& zz = e.GetZombies()[z2];
        if (zz.IsActive && zz.X > lx && std::fabs(zz.Y - cy) < 29.0) crossed = true;
    }
    std::printf("fence: zombie state %d, crossed %d\n", (int)e.GetZombies()[z2].State, (int)crossed);
    CHECK(!crossed);

    // 3. Groups: form, lead, rename, rehome, disband.
    std::vector<int> who;
    for (int i = 0; i < (int)e.GetHumans().size() && who.size() < 3; ++i)
        if (e.GetHumans()[i].IsActive && e.GetHumans()[i].Age >= 18) who.push_back(i);
    CHECK(who.size() == 3);
    const int g = e.CreateGroup(who, "Testers");
    CHECK(g >= 0);
    if (g >= 0) {
        CHECK(e.GetGroups()[g].Active && e.GetGroups()[g].Members.size() == 3);
        CHECK(e.GetGroups()[g].Name == "Testers");
        CHECK(e.SetGroupLeader(g, who[2]));
        CHECK(e.GetGroups()[g].LeaderID == who[2]);
        e.Step(0.5);
        CHECK(e.GetGroups()[g].LeaderID == who[2]);   // Kept: chosen by the player
        CHECK(e.RenameGroup(g, "Renamed") && e.GroupName(e.GetGroups()[g]) == "Renamed");
        int house = -1;
        for (int b = 0; b < 100000 && house < 0; ++b) {
            const int at = e.BuildingAtPoint(cx + (b % 50 - 25) * 20.0, cy + (b / 50 % 50 - 25) * 20.0);
            if (at >= 0) house = at;
        }
        CHECK(house >= 0);
        if (house >= 0) {
            CHECK(e.SetHomes(who, house) == 3);
            for (int i : who) CHECK(e.GetHumans()[i].HomeBuildingID == house);
        }
        CHECK(e.RemoveFromGroup(g, { who[0] }) == 1);
        CHECK(e.GetGroups()[g].Members.size() == 2);
        CHECK(e.DisbandGroup(g));
        CHECK(!e.GetGroups()[g].Active);
    }

    std::printf(failures ? "%d FAILURES\n" : "OK\n", failures);
    return failures ? 1 : 0;
}
