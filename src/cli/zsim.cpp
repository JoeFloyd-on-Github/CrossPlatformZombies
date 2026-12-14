#include <map>
// zsim: headless driver for simcore. Loads a world, runs it as fast as possible for a given span of
// simulated time and prints the statistics as CSV. Replaces the MFC app's PowerShell UI automation for
// balance runs and benchmarks.
#include "SimulationEngine.h"
#include "RegionFetch.h"
#include "AvatarFetch.h"
#include "AvatarImport.h"
#include "RegionPack.h"
#include "Platform.h"
#include "SimProfile.h"
#include "SampleProfiler.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <algorithm>

static void Usage() {
    std::fprintf(stderr,
        "usage: zsim fetch --out PACKDIR [--lat L --lon L --radius M] [--name N] [--only osm,dem,landcover,census,power]\n"
        "                  [--osm-file FILE.pbf[,FILE2.pbf...]] [--overpass URL] [--refresh]\n"
        "         Download open GIS data into a region pack (the only command that uses the network).\n"
        "         power (substations and power lines for the street grid) is fetched only when named in --only.\n"
        "       zsim import-csv --data DIR --out PACKDIR --lat L --lon L --radius M [--name N]\n"
        "         Turn the MFC app's roads.csv/env.csv/buildings.csv into a pack (then e.g. fetch --only dem,census).\n"
        "       zsim --pack PACKDIR | --data DIR | (--roads F --env F --buildings F)\n"
        "            [--lat 38.8418] [--lon -77.3005] [--radius 20000] [--humans N] [--zombies N]\n"
        "            [--date YYYY-MM-DD] [--hour H] [--step SECONDS] [--days D] [--report-minutes M]\n"
        "            [--save FILE] [--load FILE] [--flat]\n"
        "            [--legacy] [--no-census] [--no-jobs] [--no-poi] [--no-levels] [--no-climate] [--no-los] [--no-access] [--no-crowd] [--sight-mask] [--light] [--no-armed-contact] [--no-heading] [--no-moans] [--no-siege-drive] [--no-siege-crowd] [--siege-half-life MIN] [--no-weapon-tactics] [--no-melee] [--no-skill] [--no-solid-walls] [--no-hide-passerby] [--no-kin-align] [--no-crafting] [--no-hearing] [--no-wall-follow] [--no-ground-items] [--no-child-care] [--no-calm-down] [--no-scavenge-rounds] [--no-scavenge-trigger] [--no-group-caches] [--late DAYS] [--late-survivors SHARE] [--late-zombies N] [--late-destroyed SHARE] [--late-supply DAYS] [--late-groups SHARE] [--late-settle DAYS] [--no-slow-decay] [--no-dead-rise] [--no-group-standing] [--no-decay-weakens] [--no-fieldcraft] [--no-ruins] [--no-late-scavenging] [--no-threshold-steps] [--drop TYPE[:KIND],X,Y[,AMOUNT]] [--profile]\n"
        "  --humans census  simulate the census population of the region (needs census data).\n"
        "  --legacy  the MFC app's model: none of the region-pack data below, flat terrain.\n"
        "  --late DAYS  start DAYS after the outbreak began: few survivors in groups round fortified caches, decayed\n"
        "            zombies, ruins (docs/LATE-STAGE-DECISIONS.md). The overrides replace the generated shares.\n"
        "  --pack DIR runs on a region pack (centre and radius come from its manifest).\n"
        "  --data DIR uses DIR/roads.csv, DIR/env.csv and DIR/buildings.csv.\n");
}

static int FetchMain(int argc, char** argv, bool importCsv) {
    gisdata::FetchOptions o;
    std::string csvDir;
    for (int i = 2; i < argc; ++i) {
        auto next = [&](const char* name) -> const char* {
            if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", name); std::exit(2); }
            return argv[++i];
        };
        std::string a = argv[i];
        if (a == "--out") o.packDir = next("--out");
        else if (a == "--lat") o.lat = std::atof(next("--lat"));
        else if (a == "--lon") o.lon = std::atof(next("--lon"));
        else if (a == "--radius") o.radiusMeters = std::atof(next("--radius"));
        else if (a == "--name") o.name = next("--name");
        else if (a == "--osm-file") {   // Repeatable, or comma-separated
            std::string list = next("--osm-file");
            for (size_t p = 0; p <= list.size();) {
                size_t c = list.find(',', p); if (c == std::string::npos) c = list.size();
                if (c > p) o.osmFiles.push_back(list.substr(p, c - p));
                p = c + 1;
            }
        }
        else if (a == "--overpass") o.overpassUrl = next("--overpass");
        else if (a == "--refresh") o.refresh = true;
        else if (a == "--data" && importCsv) csvDir = next("--data");
        else if (a == "--only") {
            o.sources.clear();
            std::string list = next("--only");
            for (size_t p = 0; p <= list.size();) {
                size_t c = list.find(',', p); if (c == std::string::npos) c = list.size();
                if (c > p) o.sources.insert(list.substr(p, c - p));
                p = c + 1;
            }
        }
        else { Usage(); return 2; }
    }
    if (o.packDir.empty() || (importCsv && csvDir.empty())) { Usage(); return 2; }
    auto logFn = [](const std::string& m) { std::fprintf(stderr, "%s\n", m.c_str()); };
    if (importCsv) {
        bool ok = gisdata::ImportCsv(csvDir + "/roads.csv", csvDir + "/env.csv", csvDir + "/buildings.csv", o, logFn);
        std::fprintf(stderr, ok ? "Imported into %s\n" : "Import failed: %s\n", o.packDir.c_str());
        return ok ? 0 : 1;
    }
    bool ok = gisdata::FetchRegion(o, [](const std::string& m) { std::fprintf(stderr, "%s\n", m.c_str()); });
    std::fprintf(stderr, ok ? "Region pack ready: %s\n" : "Region pack incomplete: %s (re-run to retry the failed sources)\n", o.packDir.c_str());
    return ok ? 0 : 1;
}

// Per-step averages of the --profile counters (stderr, so the stats CSV stays clean).
static void PrintProfile(long steps)
{
    using namespace SimProfile;
    State& st = Get();
    std::fprintf(stderr, "\nprofile over %ld steps: %.1f ticks/step, %.0f entity-updates/step, %.1f grid builds/step (%.0f items/step)\n",
        steps, (double)st.Ticks / steps, (double)st.TickEntities / steps, (double)st.GridBuilds / steps, (double)st.GridItems / steps);
    std::fprintf(stderr, "%-32s %10s\n", "timer", "ms/step");
    double total = 0;
    for (int t = 0; t < TIMER_COUNT; ++t) { std::fprintf(stderr, "%-32s %10.1f\n", TimerName(t), st.Ms[t] / steps); total += st.Ms[t]; }
    std::fprintf(stderr, "%-32s %10.1f\n", "(sum)", total / steps);
    const ThreadCounts c = Totals();
    std::fprintf(stderr, "%-32s %12s %12s %14s %10s\n", "query site", "queries/step", "cells/step", "candidates/step", "cand/query");
    uint64_t q = 0, cand = 0;
    for (int i = 0; i < SITE_COUNT; ++i) {
        if (!c.Queries[i]) continue;
        q += c.Queries[i]; cand += c.Candidates[i];
        std::fprintf(stderr, "%-32s %12.0f %12.0f %14.0f %10.1f\n", SiteName(i), (double)c.Queries[i] / steps, (double)c.Cells[i] / steps,
            (double)c.Candidates[i] / steps, (double)c.Candidates[i] / c.Queries[i]);
    }
    std::fprintf(stderr, "%-32s %12.0f %12s %14.0f\n", "(total)", (double)q / steps, "", (double)cand / steps);
    std::fprintf(stderr, "%-32s %12s %12s %10s\n", "update section", "cpu ms/step", "calls/step", "us/call");
    for (int i = 0; i < SECTION_COUNT; ++i)
        if (c.Calls[i]) std::fprintf(stderr, "%-32s %12.1f %12.0f %10.2f\n", SectionName(i), c.Ns[i] / 1e6 / steps, (double)c.Calls[i] / steps, c.Ns[i] / 1e3 / c.Calls[i]);
}

// zsim fetch-avatars [--out DIR] [--threads N]: downloads the Rocketbox avatar library (MIT) for import-avatars.
int FetchAvatarsMain(int argc, char** argv) {
    gisdata::AvatarFetchOptions o;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--out") o.outDir = next();
        else if (a == "--threads") o.threads = std::atoi(next().c_str());
        else if (a == "--branch") o.branch = next();
        else { std::fprintf(stderr, "usage: zsim fetch-avatars [--out data/rocketbox] [--threads 6] [--branch master]\n"); return 2; }
    }
    std::string err;
    const bool ok = gisdata::FetchAvatars(o, err, [](const std::string& line) { std::fprintf(stderr, "%s\n", line.c_str()); });
    if (!ok) { std::fprintf(stderr, "fetch-avatars: %s\n", err.c_str()); return 1; }
    return 0;
}

// zsim import-avatars --src DIR --out FILE [--tex N] [--only A,B]: Rocketbox library -> avatar pack for the app.
int ImportAvatarsMain(int argc, char** argv) {
    avatars::ImportOptions o;
    o.sourceDir = "data/rocketbox";
    o.outFile = "data/avatars/avatars.bin";
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--src") o.sourceDir = next();
        else if (a == "--out") o.outFile = next();
        else if (a == "--tex") o.textureSize = std::atoi(next().c_str());
        else if (a == "--only") o.only = next();
        else if (a == "--threads") o.threads = std::atoi(next().c_str());
        else { std::fprintf(stderr, "usage: zsim import-avatars [--src data/rocketbox] [--out data/avatars/avatars.bin] [--tex 512] [--only NAME,...] [--threads N]\n"); return 2; }
    }
    std::string err;
    const bool ok = avatars::ImportRocketbox(o, err, [](const std::string& line) { std::fprintf(stderr, "%s\n", line.c_str()); });
    if (!ok) { std::fprintf(stderr, "import-avatars: %s\n", err.c_str()); return 1; }
    return 0;
}

int main(int argc, char** argv) {
    gisdata::UseUtf8Console();
    int namesToPrint = 0;
    if (argc > 1 && std::string(argv[1]) == "import-avatars") return ImportAvatarsMain(argc, argv);
    if (argc > 1 && std::string(argv[1]) == "fetch-avatars") return FetchAvatarsMain(argc, argv);
    if (argc > 1 && std::string(argv[1]) == "fetch") return FetchMain(argc, argv, false);
    if (argc > 1 && std::string(argv[1]) == "import-csv") return FetchMain(argc, argv, true);

    SimParams p;
    std::string packDir;
    bool centerGiven = false, radiusGiven = false;
    double stepSeconds = 60.0, days = 1.0, reportMinutes = 60.0;
    std::string savePath, loadPath;
    std::vector<std::string> drops;   // --drop TYPE[:KIND],X,Y[,AMOUNT]
    p.StartYear = 2026; p.StartMonth = 11; p.StartDay = 16;   // A Monday: reproducible weekday schedule
    p.CurrentTimeOfDay = 10.0;

    for (int i = 1; i < argc; ++i) {
        auto next = [&](const char* name) -> const char* {
            if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", name); std::exit(2); }
            return argv[++i];
        };
        std::string a = argv[i];
        if (a == "--data") { std::string d = next("--data"); p.FileRoads = d + "/roads.csv"; p.FileEnv = d + "/env.csv"; p.FileBuildings = d + "/buildings.csv"; }
        else if (a == "--roads") p.FileRoads = next("--roads");
        else if (a == "--env") p.FileEnv = next("--env");
        else if (a == "--buildings") p.FileBuildings = next("--buildings");
        else if (a == "--pack") packDir = next("--pack");
        else if (a == "--flat") p.UseElevation = false;
        else if (a == "--lat") { p.CenterLat = std::atof(next("--lat")); centerGiven = true; }
        else if (a == "--lon") { p.CenterLon = std::atof(next("--lon")); centerGiven = true; }
        else if (a == "--radius") { p.RadiusMeters = std::atof(next("--radius")); radiusGiven = true; }
        else if (a == "--humans") { std::string v = next("--humans"); p.HumanCount = v == "census" ? 0 : std::atoi(v.c_str()); }
        else if (a == "--legacy") { p.UseElevation = p.UseCensusPopulation = p.UseJobs = p.UsePoiSupplies = p.UseBuildingLevels = p.UsePackClimate = p.UseLineOfSight = p.UseSightMask = p.UseLight = p.UseArmedContactRange = p.UseBuildingAccess = p.UseCrowdDynamics = p.UseZombieHeading = p.UseMoans = p.UseSiegeDrive = p.UseSiegeCrowdDamage = p.UseWeaponTactics = p.UseMeleeDefense = p.UseCombatSkill = p.UseSolidWalls = p.UseHidingPasserby = p.UseKinAlignment = p.UseWeaponCrafting = p.UseHearingAvoidance = p.UseWallFollowing = p.UseGroundItems = p.UseChildCare = p.UseThresholdSteps = p.UseCalmDown = p.UseScavengeRounds = p.UseScavengeTrigger = p.UseGroupCaches = p.UseDecayWeakens = p.UseFieldcraft = p.UseRuins = p.UseLateScavenging = p.UseSlowDecay = p.UseDeadRise = p.UseGroupStanding = false; }
        else if (a == "--no-los") p.UseLineOfSight = false;
        else if (a == "--no-access") p.UseBuildingAccess = false;
        else if (a == "--no-crowd") p.UseCrowdDynamics = false;
        else if (a == "--no-heading") p.UseZombieHeading = false;
        else if (a == "--no-moans") p.UseMoans = false;
        else if (a == "--no-siege-drive") p.UseSiegeDrive = false;
        else if (a == "--no-siege-crowd") p.UseSiegeCrowdDamage = false;
        else if (a == "--no-weapon-tactics") p.UseWeaponTactics = false;
        else if (a == "--no-melee") p.UseMeleeDefense = false;
        else if (a == "--no-skill") p.UseCombatSkill = false;
        else if (a == "--no-solid-walls") p.UseSolidWalls = false;
        else if (a == "--no-hide-passerby") p.UseHidingPasserby = false;
        else if (a == "--no-kin-align") p.UseKinAlignment = false;
        else if (a == "--no-crafting") p.UseWeaponCrafting = false;
        else if (a == "--no-hearing") p.UseHearingAvoidance = false;
        else if (a == "--no-wall-follow") p.UseWallFollowing = false;
        else if (a == "--siege-half-life") p.SiegeDriveHalfLifeMinutes = std::atof(next("--siege-half-life"));
        else if (a == "--profile") SimProfile::Get().Enabled = true;
        else if (a == "--names") namesToPrint = std::atoi(next("--names"));
        else if (a == "--drop") drops.push_back(next("--drop"));
        else if (a == "--no-ground-items") p.UseGroundItems = false;
        else if (a == "--no-child-care") p.UseChildCare = false;
        else if (a == "--no-calm-down") p.UseCalmDown = false;
        else if (a == "--no-scavenge-rounds") p.UseScavengeRounds = false;
        else if (a == "--no-scavenge-trigger") p.UseScavengeTrigger = false;
        else if (a == "--no-group-caches") p.UseGroupCaches = false;
        else if (a == "--late") p.LateStageDays = std::atof(next("--late"));
        else if (a == "--late-survivors") p.LateSurvivorShare = std::atof(next("--late-survivors"));
        else if (a == "--late-zombies") p.LateZombies = std::atoi(next("--late-zombies"));
        else if (a == "--late-destroyed") p.LateDestroyedShare = std::atof(next("--late-destroyed"));
        else if (a == "--late-supply") p.LateSupplyDays = std::atof(next("--late-supply"));
        else if (a == "--late-groups") p.LateGroupShare = std::atof(next("--late-groups"));
        else if (a == "--late-settle") p.LateSettleDays = std::atof(next("--late-settle"));
        else if (a == "--no-decay-weakens") p.UseDecayWeakens = false;
        else if (a == "--no-fieldcraft") p.UseFieldcraft = false;
        else if (a == "--no-ruins") p.UseRuins = false;
        else if (a == "--no-late-scavenging") p.UseLateScavenging = false;
        else if (a == "--no-slow-decay") p.UseSlowDecay = false;
        else if (a == "--no-dead-rise") p.UseDeadRise = false;
        else if (a == "--no-group-standing") p.UseGroupStanding = false;
        else if (a == "--no-threshold-steps") p.UseThresholdSteps = false;
        else if (a == "--sight-mask") p.UseSightMask = true;
        else if (a == "--light") p.UseLight = true;
        else if (a == "--armed-contact") p.UseArmedContactRange = true;     // The default; kept for old scripts
        else if (a == "--no-armed-contact") p.UseArmedContactRange = false;
        else if (a == "--no-census") p.UseCensusPopulation = false;
        else if (a == "--no-jobs") p.UseJobs = false;
        else if (a == "--no-poi") p.UsePoiSupplies = false;
        else if (a == "--no-levels") p.UseBuildingLevels = false;
        else if (a == "--no-climate") p.UsePackClimate = false;
        else if (a == "--zombies") p.ZombieCount = std::atoi(next("--zombies"));
        else if (a == "--date") { if (std::sscanf(next("--date"), "%d-%d-%d", &p.StartYear, &p.StartMonth, &p.StartDay) != 3) { Usage(); return 2; } }
        else if (a == "--hour") p.CurrentTimeOfDay = std::atof(next("--hour"));
        else if (a == "--step") stepSeconds = std::atof(next("--step"));
        else if (a == "--days") days = std::atof(next("--days"));
        else if (a == "--report-minutes") reportMinutes = std::atof(next("--report-minutes"));
        else if (a == "--save") savePath = next("--save");
        else if (a == "--load") loadPath = next("--load");
        else { Usage(); return a == "--help" || a == "-h" ? 0 : 2; }
    }

    if (!packDir.empty()) {
        std::string err;
        auto pack = gisdata::RegionPackSource::Open(packDir, &err);
        if (!pack) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
        const auto& m = pack->GetManifest();
        if (!centerGiven) { p.CenterLat = m.centerLat; p.CenterLon = m.centerLon; }
        if (!radiusGiven) p.RadiusMeters = m.radiusMeters;
        p.Source = pack;
        std::fprintf(stderr, "Region pack '%s': %.5f, %.5f, radius %.0f m\n", m.name.c_str(), m.centerLat, m.centerLon, m.radiusMeters);
        for (const auto& s : m.sources) std::fprintf(stderr, "  %-10s %s (%s)\n", s.id.c_str(), s.name.c_str(), s.fetched.c_str());
    }

    SimulationEngine engine;
    if (p.Source) engine.SetFeatureSource(p.Source);
    auto t0 = std::chrono::steady_clock::now();
    try {
        if (!loadPath.empty()) {
            SimArchive ar(loadPath, SimArchive::Load);
            engine.Serialize(ar);
        } else {
            int lastPct = -1;
            std::string lastMsg;
            engine.InitializeWorld(p, [&](int pct, const std::string& msg) {
                if (pct != lastPct || msg != lastMsg) {
                    double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                    std::fprintf(stderr, "[%3d%% %6.2f s] %s\n", pct, t, msg.c_str());
                    lastPct = pct; lastMsg = msg;
                }
            });
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    double loadSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    // Piles to drop at the start: TYPE gun|ammo|bow|arrows|melee|water|food, KIND e.g. shotgun, crossbow, axe;
    // X, Y in metres from the centre; AMOUNT rounds, arrows or person-days (default as the app's menu).
    for (const std::string& d : drops) {
        int type = 0, kind = 0; double x = 0, y = 0, amount = -1;
        if (!SimulationEngine::ParseDrop(d, type, kind, x, y, amount)) { std::fprintf(stderr, "bad --drop %s\n", d.c_str()); return 2; }
        engine.PlaceResourceAt(x, y, type, kind, amount);
        std::fprintf(stderr, "dropped %s at %.0f,%.0f\n", SimulationEngine::ItemName(type, kind).c_str(), x, y);
    }
    if (namesToPrint > 0) {
        // Sample of names (by household), duplicates of first+family+age, and how many have nicknames.
        std::map<std::uint64_t, int> keys; int nick = 0, n = 0, shown = 0, lastFam = -2;
        for (const Human& h : engine.GetHumans()) {
            if (!h.IsActive) continue;
            ++n; keys[SimNames::Key(h.Name, h.Age)]++;
            if (!SimNames::NickText(h.Name).empty()) ++nick;
            if (shown < namesToPrint) {
                if (h.FamilyID != lastFam) std::fprintf(stderr, "--- family %d\n", h.FamilyID);
                lastFam = h.FamilyID;
                std::fprintf(stderr, "  %-40s %3d %s\n", engine.DisplayName(h).c_str(), h.Age, h.Sex == GENDER_FEMALE ? "F" : "M");
                ++shown;
            }
        }
        int dup = 0; for (auto& kv : keys) if (kv.second > 1) dup += kv.second;
        std::fprintf(stderr, "%d people, %d with nicknames, %d sharing first+family+age\n", n, nick, dup);
        for (int k = 0; k < 5 && k < (int)engine.GetZombies().size(); ++k) std::fprintf(stderr, "  %s\n", engine.DisplayName(engine.GetZombies()[k]).c_str());
        return 0;
    }
    if (engine.HasElevation()) {
        double lo = 1e9, hi = -1e9;
        for (const auto& n : engine.GetGrid()) { lo = std::min(lo, n.Elevation); hi = std::max(hi, n.Elevation); }
        std::fprintf(stderr, "Elevation %.0f..%.0f m\n", lo, hi);
    }
    for (const auto& note : engine.GetDataNotes()) std::fprintf(stderr, "  %s\n", note.c_str());
    if (auto s0 = engine.GetSnapshot()) std::fprintf(stderr, "  Weather station: %s\n", s0->Weather.Station.c_str());
    if (auto s1 = engine.GetSnapshot()) std::fprintf(stderr, "  Most people sharing one home point: %ld\n", s1->Stats.MaxPeoplePerHomePoint);
    std::fprintf(stderr, "World ready in %.1f s: %zu buildings, %zu roads, %zu humans, %zu zombies\n", loadSec,
                 engine.GetBuildings().size(), engine.GetRoads().size(), engine.GetHumans().size(), engine.GetZombies().size());

    engine.SetStepSeconds(stepSeconds);
    engine.SetSpeedMultiplier(0.0);        // Unlimited
    engine.SetAutoCombatSlowMo(false);     // No view, so no combat focus
    engine.SetPaused(false);

    auto elapsedDays = [&] {
        const SimParams& cur = engine.GetParams();
        return cur.TotalSimDays + (cur.CurrentTimeOfDay - p.CurrentTimeOfDay) / 24.0;
    };
    const double startDays = elapsedDays();

    std::printf("sim_day,time_of_day,humans,zombies,infected,zombies_disabled,armed,fleeing,resting,at_home,"
                "groups,thefts,temp_c,step_ms,steps,wall_s,road_share,detour,plans,replans,at_work,at_school,commuting,hiding,taking_cover,detections_avoided,grids_ms,humans_ms,zombies_ms,combat_ms,social_ms,fine,aware,sun_deg,ambient_sight_m,sight_mask_mb,indoors,running_to_shelter,break_ins,barricaded,overlaps,together,zombie_spacing,moans,following_sounds,besieging,sieges_abandoned,buildings_destroyed,gunshots,bow_shots,zombies_drawn,melee_wins,melee_losses,kills_gun,kills_bow,kills_melee,noise_aversion,noise_aversion_armed,combat_skill,in_walls_h,in_walls_z,hide_breaks,spears_made,bows_made,arrows_made,heard,sound_replans,wall_stuck_h,wall_stuck_z,wall_following_h,wall_following_z,items_on_ground,items_picked,child_care_shares,threshold_h,scavenge_trips,scavenge_buildings_per_trip,scavenge_food_home,group_caches,cache_food_days,cache_days_per_member,cache_lowest_days_per_member,cache_deposited,late_day,zombie_decay,fieldcraft,late_collapsed,deaths_bitten,deaths_thirst,deaths_hunger,deaths_by_humans,dead_risen,bodies_dealt,head_kills,corpses,zombies_indoors,world_pressure,group_pressure,group_pressure_max,calm_groups,groups_knowing,group_contacts,hostile_contacts,allied_contacts\n");
    auto report = [&] {
        auto s = engine.GetSnapshot();
        if (!s) return;
        const SimStats& st = s->Stats;
        const SimParams& cur = engine.GetParams();
        double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() - loadSec;
        std::printf("%.4f,%.2f,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%.1f,%.2f,%llu,%.1f,%.3f,%.3f,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%.1f,%.1f,%.1f,%.1f,%.1f,%ld,%ld,%.1f,%.0f,%.1f,%ld,%ld,%ld,%ld,%ld,%ld,%.1f,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%.3f,%.3f,%.3f,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%.2f,%.2f,%ld,%.1f,%.2f,%.2f,%.1f,%.2f,%.3f,%.3f,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%.4f,%.4f,%.4f,%ld,%ld,%ld,%ld,%ld\n",
                    elapsedDays() - startDays, cur.CurrentTimeOfDay, st.TotalHumans, st.TotalZombies, st.HumansInfected,
                    st.ZombiesDisabled, st.HumansArmed, st.HumansFleeing, st.HumansResting, st.HumansAtHome,
                    st.GroupsActive, st.Thefts, s->Weather.TempC, st.StepMs, s->StepNumber, wall,
                    st.RoadShare, st.DetourRatio, st.PlansLastStep, st.ReplansLastStep, st.StillAtWork, st.StillAtSchool, st.CommutingHome, st.HumansHiding, st.HumansTakingCover, st.DetectionsAvoided,
                    st.GridsMs, st.HumansMs, st.ZombiesMs, st.CombatMs, st.SocialMs, st.FineEntities, st.HotEntities,
                    engine.SunAltitudeDeg(), (std::min)(engine.AmbientSightMeters(), 99999.0), engine.SightMaskBytes() / 1048576.0,
                    st.Indoors, st.RunningToShelter, st.BreakIns, st.BarricadedBuildings, st.OverlapsResolved, st.TravellingTogether, st.ZombieSpacing,
                    st.MoansLastStep, st.FollowingSounds, st.Besieging, st.SiegesAbandoned, st.BuildingsDestroyed,
                    st.GunshotsLastStep, st.BowShotsLastStep, st.ZombiesDrawnLastStep, st.MeleeWins, st.MeleeLosses,
                    st.KillsGun, st.KillsBow, st.KillsMelee, st.MeanNoiseAversion, st.MeanNoiseAversionArmed, st.MeanCombatSkill, st.HumansInWalls, st.ZombiesInWalls, st.HideBreaksLastStep, st.SpearsMade, st.BowsMade, st.ArrowsMade, st.HeardLastStep, st.SoundReplansLastStep,
                    st.WallStuckHumans, st.WallStuckZombies, st.WallFollowingHumans, st.WallFollowingZombies, st.ItemsOnGround, st.ItemsPickedLastStep, st.ChildCareShares, st.ThresholdHumans,
                    st.ScavengeTrips, st.ScavengeBuildingsPerTrip, st.ScavengeFoodHome,
                    st.GroupCaches, st.CacheFoodDays, st.CacheDaysPerMember, st.CacheLowestDaysPerMember, st.CacheDeposited,
                    st.LateStageDay, st.AvgZombieDecay, st.MeanFieldcraft, st.LateCollapsed,
                    st.DeathsBitten, st.DeathsThirst, st.DeathsHunger, st.DeathsByHumans, st.DeadRisen, st.BodiesDealtWith, st.HeadKills, st.CorpsesPending, st.ZombiesIndoors,
                    st.WorldPressure, st.AvgGroupPressure, st.MaxGroupPressure, st.CalmGroups, st.GroupsKnowingOthers, st.GroupContacts, st.HostileContacts, st.AlliedContacts);
        std::fflush(stdout);
    };

#if defined(__linux__)
    const bool sampling = std::getenv("CPZ_SAMPLE") != nullptr;
    if (sampling) SampleProfiler::Start();
#endif
    report();
    long profileSteps = 0;
    double ovSum = 0; long ovN = 0, ovTick = 0;
    double nextReport = reportMinutes / 1440.0;
    while (elapsedDays() - startDays < days) {
        if (!engine.TryRunStep()) break;
        ++profileSteps;
        if (elapsedDays() - startDays >= nextReport) {
            engine.PublishSnapshot();
            report();
            nextReport += reportMinutes / 1440.0;
        }
        if (std::getenv("CPZ_OVERLAPS") && engine.GetSnapshot() && ++ovTick % 6 == 0) { ovSum += engine.CountOverlaps(); ++ovN;
        }
    }
    if (elapsedDays() - startDays < nextReport - reportMinutes / 1440.0 + 1e-9) { /* just reported */ }
    else { engine.PublishSnapshot(); report(); }

    if (SimProfile::On() && profileSteps > 0) PrintProfile(profileSteps);
#if defined(__linux__)
    if (sampling) SampleProfiler::Report();
#endif

    if (ovN) std::fprintf(stderr, "overlapping bodies outdoors: mean %.1f pairs over %ld samples\n", ovSum / ovN, ovN);
    if (!savePath.empty()) {
        try {
            SimArchive ar(savePath, SimArchive::Store);
            engine.Serialize(ar);
            std::fprintf(stderr, "Saved %s\n", savePath.c_str());
        } catch (const std::exception& e) {
            std::fprintf(stderr, "error: %s\n", e.what());
            return 1;
        }
    }
    return 0;
}
