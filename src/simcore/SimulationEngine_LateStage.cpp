// Late-stage outbreak worlds (SimParams::LateStageDays; docs/LATE-STAGE-DECISIONS.md B, C, D, F; BEHAVIOR.md A.14).
// The world is built in the state it would be in that many days after the outbreak began: most people turned early, a
// few percent survive in groups round fortified compounds with caches, most buildings are ruins, and the zombies are
// mostly from the first wave, decayed according to the weather since they turned.
#include "SimulationEngine.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <unordered_map>

namespace {
double Clamp01(double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }

// Survival weight by age (D3): able adults lived; young children and the old mostly didn't.
double SurvivalWeight(int age) {
    if (age < CHILD_AGE) return 0.5;
    if (age < 16) return 0.8;
    if (age <= 60) return 1.3;
    if (age <= 70) return 0.6;
    return 0.25;
}

// Takes `count` of `n` items with probability in proportion to weight (Efraimidis-Spirakis keys).
std::vector<int> WeightedPick(const std::vector<double>& weight, int count, std::mt19937& rng) {
    std::uniform_real_distribution<double> u(1e-12, 1.0);
    std::vector<std::pair<double, int>> keys;
    keys.reserve(weight.size());
    for (int i = 0; i < (int)weight.size(); ++i)
        if (weight[i] > 0.0) keys.push_back({ std::log(u(rng)) / weight[i], i });
    count = (std::min)(count, (int)keys.size());
    std::partial_sort(keys.begin(), keys.begin() + count, keys.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<int> out(count);
    for (int k = 0; k < count; ++k) out[k] = keys[k].second;
    return out;
}
} // namespace

double SimulationEngine::LateSurvivorShare(double days) const {
    if (m_Params.LateSurvivorShare >= 0.0) return Clamp01(m_Params.LateSurvivorShare);
    return LATE_SURVIVOR_FLOOR + (1.0 - LATE_SURVIVOR_FLOOR) * std::exp(-days / LATE_CONVERSION_DAYS);
}

void SimulationEngine::GenerateLateStage() {
    const double T = m_Params.LateStageDays;
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    auto between = [&](double a, double b) { return a + (b - a) * unit(rng); };
    const double ramp = (std::min)(1.0, T / LATE_SKILL_FULL_DAYS);

    // --- Who survived (C1, D3) ---
    const int N = (int)Humans.size();
    const int keep = (std::max)(1, (int)std::lround(LateSurvivorShare(T) * N));
    std::vector<double> weight(N);
    for (int i = 0; i < N; ++i) weight[i] = SurvivalWeight(Humans[i].Age);
    std::vector<char> alive(N, 0);
    for (int i : WeightedPick(weight, keep, rng)) alive[i] = 1;
    // Young children with no adult of the family left didn't make it either.
    {
        std::unordered_map<int, int> adults;
        for (int i = 0; i < N; ++i) if (alive[i] && Humans[i].Age >= 18) adults[Humans[i].FamilyID]++;
        for (int i = 0; i < N; ++i) if (alive[i] && Humans[i].Age < CHILD_AGE && adults[Humans[i].FamilyID] == 0) alive[i] = 0;
    }
    std::vector<Human> dead;
    {
        std::vector<Human> kept;
        for (int i = 0; i < N; ++i) (alive[i] ? kept : dead).push_back(std::move(Humans[i]));
        Humans = std::move(kept);
        for (int i = 0; i < (int)Humans.size(); ++i) Humans[i].ID = i;
        RebuildFamilies();
    }

    // --- Groups (D1, D2): whole families, clustered by where they lived ---
    struct Unit { int family; std::vector<int> people; double x, y; };
    std::vector<Unit> units;
    {
        std::unordered_map<int, int> byFamily;
        for (int i = 0; i < (int)Humans.size(); ++i) {
            const Human& h = Humans[i];
            auto it = byFamily.find(h.FamilyID);
            if (it == byFamily.end() || h.FamilyID < 0) { byFamily[h.FamilyID] = (int)units.size(); units.push_back({ h.FamilyID, {}, 0.0, 0.0 }); it = byFamily.find(h.FamilyID); }
            Unit& u = units[it->second];
            u.people.push_back(i);
            const int hb = h.HomeBuildingID;
            u.x = hb >= 0 ? m_Buildings[hb].CenterX : h.X; u.y = hb >= 0 ? m_Buildings[hb].CenterY : h.Y;
        }
    }
    std::shuffle(units.begin(), units.end(), rng);
    const double groupShare = m_Params.LateGroupShare >= 0.0 ? Clamp01(m_Params.LateGroupShare) : LATE_GROUP_SHARE;
    std::vector<char> grouped(units.size(), 0);
    {
        size_t inGroups = 0;
        for (size_t u = 0; u < units.size() && inGroups < groupShare * Humans.size(); ++u) { grouped[u] = 1; inGroups += units[u].people.size(); }
    }
    // Sizes are skewed: many small groups, a few large ones.
    auto drawSize = [&]() {
        const double r = unit(rng);
        if (r < 0.70) return 4 + (int)(unit(rng) * 7);     // 4-10
        if (r < 0.95) return 11 + (int)(unit(rng) * 10);   // 11-20
        return 21 + (int)(unit(rng) * (LATE_MAX_GROUP_SIZE - 20));   // 21-60
    };
    std::vector<std::vector<int>> groupUnits;   // Unit indices per group
    {
        std::vector<char> used(units.size(), 0);
        for (size_t s = 0; s < units.size(); ++s) {
            if (!grouped[s] || used[s]) continue;
            used[s] = 1;
            std::vector<int> g{ (int)s };
            int size = (int)units[s].people.size();
            const int want = drawSize();
            // Nearest unassigned families join until the group is big enough.
            std::vector<std::pair<double, int>> near;
            for (size_t o = 0; o < units.size(); ++o)
                if (grouped[o] && !used[o]) near.push_back({ FastHypot(units[o].x - units[s].x, units[o].y - units[s].y), (int)o });
            std::sort(near.begin(), near.end());
            for (const auto& [d, o] : near) {
                if (size >= want) break;
                if (size + (int)units[o].people.size() > LATE_MAX_GROUP_SIZE) continue;
                used[o] = 1; g.push_back(o); size += (int)units[o].people.size();
            }
            if (size < 2) { grouped[s] = 0; continue; }   // On their own after all
            groupUnits.push_back(std::move(g));
        }
    }

    // --- Compounds: each group's cache in the roomiest intact building near its members, more homes round it ---
    std::vector<char> compound(m_Buildings.size(), 0), protectedB(m_Buildings.size(), 0);
    auto roomy = [&](int bi) {
        const SimBuilding& b = m_Buildings[bi];
        return (b.type == APARTMENT ? 4.0 : 1.0) * (std::max)(1, b.Floors) * std::sqrt((std::max)(b.Area, 1.0));
    };
    auto capacity = [&](int bi) { return m_Buildings[bi].type == APARTMENT ? SHELTER_CAPACITY_APARTMENT : SHELTER_CAPACITY_HOUSE; };
    auto usable = [&](int bi) {
        const SimBuilding& b = m_Buildings[bi];
        return !b.IsDestroyed && !compound[bi] && b.type != OUTBUILDING && b.geometry.size() >= 3;
    };
    struct GroupPlan { std::vector<int> people; std::vector<int> buildings; };
    std::vector<GroupPlan> plans;
    for (const auto& g : groupUnits) {
        GroupPlan p;
        double cx = 0.0, cy = 0.0; int n = 0;
        for (int u : g) for (int i : units[u].people) { p.people.push_back(i); cx += units[u].x; cy += units[u].y; ++n; }
        cx /= n; cy /= n;
        int cache = -1; double best = -1.0;
        for (int bi = 0; bi < (int)m_Buildings.size(); ++bi) {
            if (!usable(bi)) continue;
            const SimBuilding& b = m_Buildings[bi];
            const double d = FastHypot(b.CenterX - cx, b.CenterY - cy);
            if (d > LATE_COMPOUND_SEARCH_M) continue;
            const double score = roomy(bi) / (1.0 + d / 100.0);
            if (score > best) { best = score; cache = bi; }
        }
        if (cache < 0) {   // Nothing near: the first family's old home
            const int hb = Humans[p.people[0]].HomeBuildingID;
            if (hb >= 0 && usable(hb)) cache = hb;
        }
        if (cache < 0) continue;   // Nowhere to go: they are left out of groups
        compound[cache] = 1;
        p.buildings.push_back(cache);
        int room = capacity(cache);
        if (room < (int)p.people.size()) {
            const SimBuilding& c = m_Buildings[cache];
            std::vector<std::pair<double, int>> near;
            for (int bi = 0; bi < (int)m_Buildings.size(); ++bi) {
                if (!usable(bi) || (m_Buildings[bi].type != SINGLE_FAMILY && m_Buildings[bi].type != APARTMENT)) continue;
                const double d = FastHypot(m_Buildings[bi].CenterX - c.CenterX, m_Buildings[bi].CenterY - c.CenterY);
                if (d <= LATE_COMPOUND_RADIUS_M) near.push_back({ d, bi });
            }
            std::sort(near.begin(), near.end());
            for (const auto& [d, bi] : near) {
                if (room >= (int)p.people.size()) break;
                compound[bi] = 1; p.buildings.push_back(bi); room += capacity(bi);
            }
        }
        plans.push_back(std::move(p));
    }
    std::vector<char> inGroup(Humans.size(), 0);
    for (const GroupPlan& p : plans) for (int i : p.people) inGroup[i] = 1;
    for (size_t b = 0; b < compound.size(); ++b) protectedB[b] = compound[b];
    // Those on their own keep their home if it stands (it is spared below).
    for (const Human& h : Humans) if (!inGroup[h.ID] && h.HomeBuildingID >= 0) protectedB[h.HomeBuildingID] = 1;

    // --- Ruins (F1) and what is left in buildings (E2) ---
    const double ruinShare = m_Params.LateDestroyedShare >= 0.0 ? Clamp01(m_Params.LateDestroyedShare)
                                                                : LATE_DESTROYED_SHARE * (std::min)(1.0, T / LATE_DESTROYED_FULL_DAYS);
    {
        std::vector<double> w(m_Buildings.size(), 0.0);
        int candidates = 0;
        for (size_t bi = 0; bi < m_Buildings.size(); ++bi) {
            const SimBuilding& b = m_Buildings[bi];
            if (protectedB[bi] || b.IsDestroyed) continue;
            ++candidates;
            const bool home = b.type == SINGLE_FAMILY || b.type == APARTMENT;
            const bool sturdy = b.Floors >= 4 || b.type == COMMERCIAL || b.type == INDUSTRIAL || b.type == GOVERNMENT;
            w[bi] = sturdy ? LATE_RUIN_WEIGHT_STURDY : (home ? LATE_RUIN_WEIGHT_HOME : 1.0);
        }
        const int ruins = (int)std::lround(ruinShare * (double)m_Buildings.size());
        long destroyed = 0;
        for (int bi : WeightedPick(w, (std::min)(ruins, candidates), rng)) {
            SimBuilding& b = m_Buildings[bi];
            b.IsDestroyed = true; b.Health = 0.0; ++destroyed;
        }
        m_Stats.BuildingsDestroyed = destroyed;
    }
    auto scaleStores = [&](SimBuilding& b, double f) {
        b.FoodStoreDays *= f; b.BottledWaterDays *= f;
        auto scaleInt = [&](int& v) { const double x = v * f; v = (int)std::floor(x) + (unit(rng) < x - std::floor(x) ? 1 : 0); };
        scaleInt(b.GunStore); scaleInt(b.AmmoStore); scaleInt(b.BowStore); scaleInt(b.ArrowStore); scaleInt(b.MeleeStore);
    };
    for (size_t bi = 0; bi < m_Buildings.size(); ++bi) {
        SimBuilding& b = m_Buildings[bi];
        if (compound[bi]) { scaleStores(b, 0.0); b.Health = b.MaxHealth * between(LATE_FORTIFY_MIN, LATE_FORTIFY_MAX); continue; }
        scaleStores(b, b.IsDestroyed ? LATE_RUBBLE_STORE : between(LATE_OUTSIDE_STORE_MIN, LATE_OUTSIDE_STORE_MAX));
        b.DoorBroken = !b.IsDestroyed && unit(rng) < 0.5;   // Most doors have been forced by now
    }

    // --- Survivors: where they live now, kit, skills (D3-D5) ---
    auto placeInside = [&](Human& h, int bi) {
        const SimBuilding& b = m_Buildings[bi];
        h.X = b.CenterX + between(-3.0, 3.0); h.Y = b.CenterY + between(-3.0, 3.0);
        if (IntactBuildingAt(h.X, h.Y) != bi) MoveToOwnCell(bi, b.DoorX, b.DoorY, h.X, h.Y);
        if (SolidWalls()) {
            double sx = h.X, sy = h.Y;
            SnapIntoOutline(bi, sx, sy);
            if (IntactBuildingAt(sx, sy) == bi || InsideBuildingOutline(bi, sx, sy)) { h.X = sx; h.Y = sy; }
        }
        h.InsideBuilding = m_Params.UseBuildingAccess && (IntactBuildingAt(h.X, h.Y) == bi || (SolidWalls() && InsideBuildingOutline(bi, h.X, h.Y))) ? bi : -1;
        h.HomeBuildingID = bi; h.ShelterBuildingID = bi;
        h.HomeID = -1; h.HomeX = h.X; h.HomeY = h.Y; h.RealHomeX = h.X; h.RealHomeY = h.Y; h.HasHome = true;
    };
    auto equip = [&](Human& h) {
        InitCombatProfile(h, rng);
        h.NumGuns = 0; h.AmmoCount = 0; h.Bows = 0; h.Arrows = 0;
        h.Goal = GOAL_AT_HOME; h.GoalHumanID = -1; h.State = STATE_HOME_STAY;
        h.OutingKind = OUTING_NONE; h.OutingBuilding = -1;
        h.Energy = between(0.6, 1.0);
        h.FoodDays = between(LATE_CARRY_MIN_DAYS, LATE_CARRY_MAX_DAYS);
        h.WaterDays = between(LATE_CARRY_MIN_DAYS, LATE_CARRY_MAX_DAYS);
        if (unit(rng) < LATE_INJURED_SHARE) h.HealthHP = between(50.0, 90.0);
        if (h.Age < CHILD_AGE) return;   // Children: no weapons
        h.CombatSkill = (float)(std::max)((double)h.CombatSkill, between(0.3, 0.3 + 0.5 * ramp));
        h.NoiseAversion = (float)between(0.7, 0.9);
        h.Fieldcraft = m_Params.UseFieldcraft ? (float)between(0.3, 0.3 + 0.5 * ramp) : 0.0f;
        if (h.Age < 16) return;
        if (unit(rng) < LATE_MELEE_CHANCE) h.MeleeType = (unsigned char)(MW_CROWBAR + (int)(unit(rng) * 3) % 3);   // Crowbar, machete, axe
        if (m_Params.UseWeaponTactics && unit(rng) < LATE_BOW_CHANCE) {
            h.Bows = 1; h.BowType = (unsigned char)(BOW_HOMEMADE + (int)(unit(rng) * 3) % 3);
            h.Arrows = LATE_ARROWS_MIN + (int)(unit(rng) * (LATE_ARROWS_MAX - LATE_ARROWS_MIN + 1));
        }
        if (unit(rng) < LATE_GUN_CHANCE) {
            h.NumGuns = 1; h.GunType = (unsigned char)(GUN_HANDGUN + (int)(unit(rng) * 3) % 3);
            h.AmmoCount = (int)(unit(rng) * (LATE_AMMO_MAX + 1));
        }
    };
    m_Groups.clear();
    const double nowDay = m_Params.TotalSimDays + m_Params.CurrentTimeOfDay / 24.0;
    for (const GroupPlan& p : plans) {
        SimGroup g;
        g.ID = (int)m_Groups.size();
        g.FoundedDay = (std::max)(0.0, nowDay - T + between(0.0, (std::min)(7.0, T)));
        g.CacheBuildingID = p.buildings[0];
        m_Groups.push_back(g);
        // Families fill the cache building first, then the homes round it.
        std::vector<int> room(p.buildings.size());
        for (size_t k = 0; k < p.buildings.size(); ++k) room[k] = capacity(p.buildings[k]);
        std::unordered_map<int, int> familyBuilding;
        for (int i : p.people) {
            Human& h = Humans[i];
            int k = -1;
            auto it = familyBuilding.find(h.FamilyID);
            if (it != familyBuilding.end() && h.FamilyID >= 0) k = it->second;
            else {
                for (size_t q = 0; q < room.size(); ++q) if (room[q] > 0) { k = (int)q; break; }
                if (k < 0) k = (int)(std::max_element(room.begin(), room.end()) - room.begin());
                familyBuilding[h.FamilyID] = k;
            }
            --room[k];
            placeInside(h, p.buildings[k]);
            equip(h);
            h.NumGroups = 0;
            JoinGroup(h, g.ID, between(LATE_ALLEGIANCE_MIN, LATE_ALLEGIANCE_MAX));
            Human::Membership& m = h.Groups[h.NumGroups - 1];
            m.JoinedDay = g.FoundedDay; m.TenureDays = (std::max)(0.0, nowDay - g.FoundedDay) * 0.8; m.Order = 0;
        }
        // The cache: 5-20 days of food and water per member, varying by group (E2), so some start desperate.
        const double days = m_Params.LateSupplyDays >= 0.0 ? m_Params.LateSupplyDays : between(LATE_SUPPLY_MIN_DAYS, LATE_SUPPLY_MAX_DAYS);
        SimBuilding& c = m_Buildings[p.buildings[0]];
        c.FoodStoreDays = days * p.people.size();
        c.BottledWaterDays = days * p.people.size();
        c.DoorBroken = false;
    }
    for (Human& h : Humans) {
        if (inGroup[h.ID]) continue;
        h.NumGroups = 0;
        int hb = h.HomeBuildingID;
        if (hb < 0 || m_Buildings[hb].IsDestroyed) hb = -1;
        if (hb < 0) {   // Their home is gone: the nearest standing home
            double best = 1e300;
            for (int bi = 0; bi < (int)m_Buildings.size(); ++bi) {
                const SimBuilding& b = m_Buildings[bi];
                if (b.IsDestroyed || compound[bi] || (b.type != SINGLE_FAMILY && b.type != APARTMENT)) continue;
                const double d = FastHypot(b.CenterX - h.X, b.CenterY - h.Y);
                if (d < best) { best = d; hb = bi; }
            }
        }
        if (hb < 0) continue;
        const bool firstHere = m_Buildings[hb].FoodStoreDays < LATE_LONER_SUPPLY_MIN_DAYS * 0.5;
        placeInside(h, hb);
        equip(h);
        if (firstHere) {
            m_Buildings[hb].FoodStoreDays = between(LATE_LONER_SUPPLY_MIN_DAYS, LATE_LONER_SUPPLY_MAX_DAYS);
            m_Buildings[hb].BottledWaterDays = between(LATE_LONER_SUPPLY_MIN_DAYS, LATE_LONER_SUPPLY_MAX_DAYS);
        }
        m_Buildings[hb].DoorBroken = false;
    }
    RebuildFamilies();
    RebuildGroupMembers();

    // --- Zombies (C2-C5) ---
    // Decay history: what one zombie would have decayed by from day 0 to each day since, at the climate normals.
    const int days = (int)std::ceil(T);
    std::vector<double> hist(days + 2, 0.0);
    for (int d = 0; d <= days; ++d) {
        double hi, lo; m_Weather.NormalsFor(d, hi, lo);
        double factor = 0.0;
        for (int hr = 0; hr < 24; ++hr) {   // Coldest about 06:00, warmest about 15:00
            const double tc = 0.5 * (hi + lo) + 0.5 * (hi - lo) * std::cos(2.0 * PI * (hr - 15) / 24.0);
            factor += DecayTempFactor(tc) / 24.0;
        }
        const double rate = DecayPerDayAt20() * factor * (1.0 + ZOMBIE_DECAY_WET_BONUS * LATE_MEAN_WETNESS)
                          + LATE_WANDER_METERS_PER_DAY * WearPerMeter() * TERRAIN_EFFORT_OPEN;
        hist[d + 1] = hist[d] + rate;
    }
    auto histAt = [&](double t) {   // Decay accumulated by (fractional) day t
        t = (std::max)(0.0, (std::min)(t, (double)days + 1.0));
        const int d0 = (std::min)(days, (int)std::floor(t));
        return hist[d0] + (t - d0) * (hist[d0 + 1] - hist[d0]);
    };
    auto decayFrom = [&](double turnDay) { return (std::max)(0.0, histAt(T) - histAt(turnDay)) * m_Params.ZombieDecayScale; };
    const double killed = LATE_KILLED_MAX * (1.0 - std::exp(-T / LATE_KILLED_DAYS));
    int count = m_Params.LateZombies >= 0 ? m_Params.LateZombies : (int)std::lround(dead.size() * LATE_TURN_SHARE * (1.0 - killed));
    const double firstWave = 1.0 - std::exp(-T / LATE_CONVERSION_DAYS);
    std::vector<int> caches;
    for (const SimGroup& g : m_Groups) if (g.CacheBuildingID >= 0) caches.push_back(g.CacheBuildingID);
    // Survivors who have lasted this long have cleared their surroundings: no zombie starts near a compound or a
    // loner's home (they gather again over the settling day).
    struct Clear { double x, y, r; };
    std::vector<Clear> cleared;
    for (size_t bi = 0; bi < m_Buildings.size(); ++bi) if (compound[bi]) cleared.push_back({ m_Buildings[bi].CenterX, m_Buildings[bi].CenterY, LATE_CLEAR_COMPOUND_M });
    for (const Human& h : Humans) if (!inGroup[h.ID] && h.HomeBuildingID >= 0) cleared.push_back({ h.X, h.Y, LATE_CLEAR_LONER_M });
    auto inCleared = [&](double x, double y) {
        for (const Clear& c : cleared) if (FastHypot(x - c.x, y - c.y) < c.r) return true;
        return false;
    };
    Zombies.clear();
    long collapsed = 0;
    for (int k = 0; k < count; ++k) {
        const Human* was = dead.empty() ? nullptr : &dead[(size_t)(unit(rng) * dead.size()) % dead.size()];
        // When they turned: mostly the first wave (the curve above), a few at any time since.
        const double turn = unit(rng) < LATE_TRICKLE_SHARE ? unit(rng) * T
                          : -LATE_CONVERSION_DAYS * std::log(1.0 - unit(rng) * firstWave);
        const double decay = decayFrom(turn) * (1.0 + LATE_DECAY_SPREAD * (2.0 * unit(rng) - 1.0));
        if (decay >= 1.0) { ++collapsed; continue; }   // Collapsed long ago: not placed
        Zombie z;
        z.ID = 10000 + (int)Zombies.size();
        z.IsActive = true; z.Health = 100.0;
        z.Degradation = decay;
        const double r = unit(rng);
        if (r < LATE_ZOMBIES_AT_HOMES && was && was->HomeBuildingID >= 0) {   // Round where they lived
            const SimBuilding& b = m_Buildings[was->HomeBuildingID];
            const double a = unit(rng) * 2.0 * PI, d = between(5.0, 40.0);
            z.X = b.DoorX + std::cos(a) * d; z.Y = b.DoorY + std::sin(a) * d;
            if (IntactBuildingAt(z.X, z.Y) >= 0) { z.X = b.DoorX; z.Y = b.DoorY; }
            ClampToWorld(z.X, z.Y);
            z.RoadDirX = std::cos(a); z.RoadDirY = std::sin(a);
        } else if (r < LATE_ZOMBIES_AT_HOMES + LATE_ZOMBIES_ON_ROADS || caches.empty()) {
            SpawnEntityOnRoad(m_Params.RadiusMeters, z.X, z.Y, z.RoadDirX, z.RoadDirY);
        } else {   // Drawn to the survivors' compounds
            const SimBuilding& b = m_Buildings[caches[(size_t)(unit(rng) * caches.size()) % caches.size()]];
            const double a = unit(rng) * 2.0 * PI, d = between(LATE_COMPOUND_ZOMBIE_MIN_M, LATE_COMPOUND_ZOMBIE_MAX_M);
            z.X = b.CenterX + std::cos(a) * d; z.Y = b.CenterY + std::sin(a) * d;
            if (IntactBuildingAt(z.X, z.Y) >= 0) { const int bi = IntactBuildingAt(z.X, z.Y); z.X = m_Buildings[bi].DoorX; z.Y = m_Buildings[bi].DoorY; }
            ClampToWorld(z.X, z.Y);
            z.RoadDirX = -std::cos(a); z.RoadDirY = -std::sin(a);
        }
        if (inCleared(z.X, z.Y)) {   // Too close to survivors: somewhere on the roads instead
            int tries = 0;
            do SpawnEntityOnRoad(m_Params.RadiusMeters, z.X, z.Y, z.RoadDirX, z.RoadDirY);
            while (inCleared(z.X, z.Y) && ++tries < 20);
        }
        z.OriginX = z.X; z.OriginY = z.Y;
        z.MoanTimer = unit(rng) * 60.0;
        if (was) { z.FormerAge = (unsigned char)std::clamp(was->Age, 0, 255); z.FormerSex = (unsigned char)was->Sex; }
        Zombies.push_back(z);
    }
    m_LateCollapsed = collapsed;
    m_ZombieSepDirty = true; m_HumanGridsDirty = true;

    ElectLeaders();
    ChooseCaches();
    ComputeSocialStats();
}

// Runs the world on for a while before the start, unreported, so routes, sieges and shelters are in a natural state;
// then clears the counters so the run's statistics start from the generated world.
void SimulationEngine::SettleLateStage() {
    const double settle = m_Params.LateSettleDays >= 0.0 ? m_Params.LateSettleDays : LATE_SETTLE_DAYS;
    const int steps = (int)std::lround(settle * SECONDS_PER_DAY / LATE_SETTLE_STEP_SECONDS);
    for (int s = 0; s < steps; ++s) Step(LATE_SETTLE_STEP_SECONDS);
    // Counters since the world was loaded (the settling day doesn't count).
    const long destroyedNow = m_Stats.BuildingsDestroyed;
    m_Stats.HumansInfected = 0; m_Stats.ZombiesDisabled = 0; m_Stats.Thefts = 0; m_Stats.Desertions = 0;
    m_Stats.DeathsBitten = m_Stats.DeathsThirst = m_Stats.DeathsHunger = m_Stats.DeathsByHumans = m_Stats.DeathsOther = 0;
    m_Stats.DeadRisen = m_Stats.BodiesDealtWith = m_Stats.HeadKills = 0;
    m_Stats.MeleeWins = m_Stats.MeleeLosses = 0; m_Stats.KillsGun = m_Stats.KillsBow = m_Stats.KillsMelee = 0;
    m_ScavengeTrips = 0; m_ScavengeBuildings = 0; m_ScavengeFoodCentidays = 0; m_CacheDepositCentidays = 0;
    m_Stats.BuildingsDestroyed = destroyedNow;
    m_AttackLog.clear(); m_ActiveEncounters.clear(); m_HistoryEncounters.clear(); m_RecentEvents.clear();
    m_StepNumber = 0;
    m_LastStepSeconds = 0.0; m_Stats.StepSize = 0.0;   // No step taken yet as far as the run is concerned
}

bool SimulationEngine::RubbleSpot(int bi, double& x, double& y) const {
    const SimBuilding& b = m_Buildings[bi];
    double best = 1e300, bx = x, by = y;
    const double step = m_CostGridCell;
    for (int ry = -8; ry <= 8; ++ry) for (int rx = -8; rx <= 8; ++rx) {
        const double cx = b.CenterX + rx * step, cy = b.CenterY + ry * step;
        const int gi = GetGridIdx(cx, cy);
        if (gi < 0 || WorldGrid[gi].BuildingRefID != bi) continue;
        const double d = FastHypot(cx - x, cy - y);
        if (d < best) { best = d; bx = cx; by = cy; }
    }
    if (best >= 1e299) return false;
    x = bx; y = by;
    return true;
}