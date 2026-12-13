// Zombie pressure, knowledge of other groups and standing (UseGroupStanding, BEHAVIOR.md A.16). In a normal world run
// overnight, as groups form: groups learn of others only by seeing them, every contact is another live group with a standing in
// -1..1, pressure is finite and not negative, the stats match the groups, and a save keeps it all. Without
// UseGroupStanding nothing is tracked.
// usage: standing_test PACKDIR
#include "RegionPack.h"
#include "SimArchive.h"
#include "SimulationEngine.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>

namespace {
int failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

std::unique_ptr<SimulationEngine> MakeWorld(const std::shared_ptr<gisdata::RegionPackSource>& pack, bool standing) {
    SimParams p;
    p.CenterLat = pack->GetManifest().centerLat; p.CenterLon = pack->GetManifest().centerLon;
    p.RadiusMeters = pack->GetManifest().radiusMeters;
    p.HumanCount = 6000; p.ZombieCount = 30;
    p.CurrentTimeOfDay = 18.0;   // People head home; those sharing a building for 4 h form groups overnight
    p.UseGroupStanding = standing;
    p.Source = pack;
    auto e = std::make_unique<SimulationEngine>();
    e->InitializeWorld(p, [](int, const std::string&) {});
    return e;
}

void RunHours(SimulationEngine& e, double hours) { for (int s = 0; s < (int)(hours * 12); ++s) e.Step(300.0); }
} // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: standing_test PACKDIR\n"); return 2; }
    std::string err;
    auto pack = gisdata::RegionPackSource::Open(argv[1], &err);
    if (!pack) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }

    long contacts = 0, active = 0;
    {
        auto pe = MakeWorld(pack, true);
        SimulationEngine& e = *pe;
        RunHours(e, 18.0);
        const auto& groups = e.GetGroups();
        long counted = 0, hostile = 0, allied = 0, knowing = 0, calm = 0;
        for (const SimGroup& g : groups) {
            if (!g.Active) { CHECK(g.Contacts.empty()); continue; }
            ++active;
            CHECK(std::isfinite(g.Pressure) && g.Pressure >= 0.0);
            if (!g.Contacts.empty()) ++knowing;
            for (const SimGroup::Contact& c : g.Contacts) {
                ++counted;
                CHECK(c.Group != g.ID && c.Group >= 0 && c.Group < (int)groups.size() && groups[c.Group].Active);
                CHECK(c.Standing >= -1.0 && c.Standing <= 1.0);
                CHECK(c.FirstDay <= c.LastDay);
                CHECK(c.Saw != 0);
                if (c.Standing <= STANDING_HOSTILE) ++hostile; else if (c.Standing >= STANDING_ALLIED) ++allied;
            }
        }
        const SimStats st = e.GetGlobalStats();
        std::printf("groups %ld, knowing others %ld, contacts %ld (%ld hostile, %ld allied), pressure avg %.3f max %.3f world %.4f, calm %ld\n",
                    active, knowing, counted, hostile, allied, st.AvgGroupPressure, st.MaxGroupPressure, st.WorldPressure, st.CalmGroups);
        CHECK(active > 1);
        CHECK(counted > 0);                    // Neighbouring groups see each other's people or shelters
        CHECK(counted < active * (active - 1)); // ...but not everyone knows everyone
        CHECK(st.GroupContacts == counted && st.HostileContacts == hostile && st.AlliedContacts == allied && st.GroupsKnowingOthers == knowing);
        CHECK(st.WorldPressure > 0.0 && st.WorldPressure <= WORLD_PRESSURE_MAX);
        CHECK(st.MaxGroupPressure >= st.AvgGroupPressure);
        contacts = counted;

        // A save keeps pressure, contacts and standing.
        const std::string path = (std::filesystem::temp_directory_path() / "standing_test.sav").string();
        { SimArchive ar(path, SimArchive::Store); e.Serialize(ar); }
        SimulationEngine loaded;
        loaded.SetFeatureSource(pack);
        { SimArchive ar(path, SimArchive::Load); loaded.Serialize(ar); }
        std::filesystem::remove(path);
        const auto& lg = loaded.GetGroups();
        CHECK(lg.size() == groups.size());
        for (size_t g = 0; g < lg.size() && g < groups.size(); ++g) {
            CHECK(lg[g].Contacts.size() == groups[g].Contacts.size());
            CHECK(std::fabs(lg[g].Pressure - groups[g].Pressure) < 1e-12);
            for (size_t k = 0; k < lg[g].Contacts.size() && k < groups[g].Contacts.size(); ++k) {
                CHECK(lg[g].Contacts[k].Group == groups[g].Contacts[k].Group);
                CHECK(lg[g].Contacts[k].Standing == groups[g].Contacts[k].Standing);
                CHECK(lg[g].Contacts[k].Saw == groups[g].Contacts[k].Saw);
            }
        }
    }
    {
        auto pe = MakeWorld(pack, false);
        SimulationEngine& e = *pe;
        RunHours(e, 6.0);
        for (const SimGroup& g : e.GetGroups()) { CHECK(g.Contacts.empty()); CHECK(g.Pressure == 0.0); }
        CHECK(e.GetGlobalStats().GroupContacts == 0);
    }
    std::printf("%s (contacts %ld among %ld groups)\n", failures ? "FAILED" : "ok", contacts, active);
    return failures ? 1 : 0;
}
