#include "SimulationEngine.h"
#include <algorithm>
#include <climits>
#include <cstdio>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

// --- SOCIETY: groups, allegiance, night shelters, sharing and betrayal ---
// Runs single-threaded (inside Step, after combat), so it may read and write any human.

namespace {
    long long CellKey(double x, double y, double size) {
        long long cx = (long long)std::floor(x / size), cy = (long long)std::floor(y / size);
        return ((cx & 0x1FFFFF) << 21) | (cy & 0x1FFFFF);
    }
    long long GroupCellKey(int group, long long cell) { return ((long long)group << 42) ^ cell; }
}

double SimulationEngine::TotalAllegiance(const Human& h) const {
    double total = 0.0;
    for (int g = 0; g < h.NumGroups; ++g) total += h.Groups[g].Allegiance;
    return total;
}

// Joins a group with the given starting allegiance, limited by the human's free capacity (total <= 1).
// A human in MAX_GROUPS_PER_HUMAN groups drops their weakest membership if it is weaker than the new one.
bool SimulationEngine::JoinGroup(Human& h, int groupID, double allegiance) {
    for (int g = 0; g < h.NumGroups; ++g) if (h.Groups[g].GroupID == groupID) return false;
    if (h.NumGroups >= MAX_GROUPS_PER_HUMAN) {
        int weakest = 0;
        for (int g = 1; g < h.NumGroups; ++g) if (h.Groups[g].Allegiance < h.Groups[weakest].Allegiance) weakest = g;
        if (h.Groups[weakest].Allegiance >= allegiance) return false;
        LeaveGroup(h, weakest);
    }
    const double headroom = (std::max)(0.0, 1.0 - TotalAllegiance(h));
    Human::Membership m;
    m.GroupID = groupID;
    m.Allegiance = (std::min)(allegiance, (std::max)(0.001, headroom));
    m.JoinedDay = m_Params.TotalSimDays + m_Params.CurrentTimeOfDay / 24.0;
    m.TenureDays = 0.0;
    m.Order = h.NumGroups;
    h.Groups[h.NumGroups++] = m;
    return true;
}

void SimulationEngine::LeaveGroup(Human& h, int slot) {
    if (slot < 0 || slot >= h.NumGroups) return;
    for (int g = slot; g + 1 < h.NumGroups; ++g) h.Groups[g] = h.Groups[g + 1];
    --h.NumGroups;
    for (int g = 0; g < h.NumGroups; ++g) h.Groups[g].Order = (std::min)(h.Groups[g].Order, g);
}

void SimulationEngine::LogSocialEvent(const Human& actor, const Human& victim, const std::string& text) {
    AttackEvent ae;
    ae.HumanID = victim.ID; ae.ZombieID = -1;
    ae.X = victim.X; ae.Y = victim.Y;
    ae.HumanSurvived = victim.IsActive;
    ae.Description = text;
    m_AttackLog.push_back(ae);
    (void)actor;
}

void SimulationEngine::RunSocialUpdate(double dtSeconds) {
    // Night shelters are chosen once each evening, when dusk arrives.
    const long long day = (long long)std::floor(m_Params.TotalSimDays);
    if (m_Params.CurrentTimeOfDay >= DUSK_HOUR && m_LastShelterDay != day) {
        m_LastShelterDay = day;
        AssignNightShelters();
    }

    m_SocialTimer += dtSeconds;
    if (m_SocialTimer < SOCIAL_UPDATE_SECONDS) return;
    const double elapsed = m_SocialTimer;
    m_SocialTimer = 0.0;
    const double days = elapsed / SECONDS_PER_DAY;

    FortifyShelters(elapsed);
    UpdatePlaces(elapsed);
    RebuildGroupMembers();
    FormGroups();
    UpdateAllegiances(days);
    RebuildGroupMembers();
    ShareResources();
    ResolveBetrayals(days);
    RebuildGroupMembers();
    ElectLeaders();
    ChooseCaches();
    UpdateGroupStanding(elapsed);   // Zombie pressure, knowledge of other groups, standing (UseGroupStanding)
    ShareNoiseLessons(elapsed);   // What families and groups have learned about gunfire
    ComputeSocialStats();
}

bool SimulationEngine::CommsUp() const {
    const double elapsedDays = m_Params.TotalSimDays + (m_Params.CurrentTimeOfDay - m_StartHour) / 24.0;
    return elapsedDays < COMMS_FAIL_DAYS;
}

// Each group's leader: the member most invested in the group and best able to lead it
// (allegiance and time with the group, armed, a prime-age adult; never someone vulnerable).
void SimulationEngine::ElectLeaders() {
    for (Human& h : Humans) h.IsLeader = false;
    for (SimGroup& g : m_Groups) {
        if (!g.Active) { g.LeaderID = -1; continue; }
        // A leader the player chose keeps the role while they live and belong.
        if (g.LeaderFixed && g.LeaderID >= 0 && g.LeaderID < (int)Humans.size() && Humans[g.LeaderID].IsActive &&
            std::find(g.Members.begin(), g.Members.end(), g.LeaderID) != g.Members.end()) {
            Humans[g.LeaderID].IsLeader = true;
            continue;
        }
        g.LeaderFixed = false;
        g.LeaderID = -1;
        double best = -1e9;
        for (int i : g.Members) {
            const Human& h = Humans[i];
            if (!h.IsActive || h.Age < 18) continue;
            double allegiance = 0.0, tenure = 0.0;
            for (int s = 0; s < h.NumGroups; ++s) if (h.Groups[s].GroupID == g.ID) { allegiance = h.Groups[s].Allegiance; tenure = h.Groups[s].TenureDays; }
            double score = 2.0 * allegiance + 0.2 * (std::min)(tenure, 5.0) + (h.NumGuns > 0 && h.AmmoCount > 0 ? 1.0 : 0.0) +
                (h.Age >= 25 && h.Age <= 55 ? 0.5 : 0.0) + 0.3 * h.Loyalty - (IsVulnerable(h) ? 2.0 : 0.0);
            if (score > best) { best = score; g.LeaderID = i; }
        }
        if (g.LeaderID >= 0) Humans[g.LeaderID].IsLeader = true;
    }
}

// How long each human has stayed in the same place (a building, or a 50 m patch of open ground).
void SimulationEngine::UpdatePlaces(double elapsedSeconds) {
    for (Human& h : Humans) {
        if (!h.IsActive) continue;
        const int gi = GetGridIdx(h.X, h.Y);
        long long key;
        if (gi >= 0 && WorldGrid[gi].BuildingRefID >= 0) key = (1LL << 50) | (long long)WorldGrid[gi].BuildingRefID;
        else key = CellKey(h.X, h.Y, 50.0);
        if (key == h.PlaceKey) h.PlaceDwellSeconds += elapsedSeconds;
        else { h.PlaceKey = key; h.PlaceDwellSeconds = 0.0; }
    }
}

// Unrelated people who have shared a place for hours form a group, or join the group most of them belong to.
void SimulationEngine::FormGroups() {
    std::unordered_map<long long, std::vector<int>> places;
    for (int i = 0; i < (int)Humans.size(); ++i) {
        const Human& h = Humans[i];
        if (h.IsActive && h.PlaceDwellSeconds >= GROUP_FORM_DWELL_SECONDS) places[h.PlaceKey].push_back(i);
    }
    for (auto& kv : places) {
        std::vector<int>& present = kv.second;
        if (present.size() < 2) continue;
        std::unordered_set<int> families;
        for (int i : present) families.insert(Humans[i].FamilyID);
        if (families.size() < 2) continue;   // A family alone is bound by family, not group

        // The group most of those present already belong to.
        std::unordered_map<int, int> counts;
        for (int i : present)
            for (int g = 0; g < Humans[i].NumGroups; ++g) {
                int gid = Humans[i].Groups[g].GroupID;
                if (gid >= 0 && gid < (int)m_Groups.size() && m_Groups[gid].Active) counts[gid]++;
            }
        int target = -1, bestCount = 0;
        for (auto& c : counts) if (c.second > bestCount && (int)m_Groups[c.first].Members.size() < MaxGroupSize()) { bestCount = c.second; target = c.first; }

        auto newGroup = [&]() {
            SimGroup g;
            g.ID = (int)m_Groups.size();
            g.FoundedDay = m_Params.TotalSimDays + m_Params.CurrentTimeOfDay / 24.0;
            m_Groups.push_back(g);
            return g.ID;
        };
        for (int i : present) {
            if (target < 0 || (int)m_Groups[target].Members.size() >= MaxGroupSize()) target = newGroup();
            if (JoinGroup(Humans[i], target, GROUP_JOIN_ALLEGIANCE)) m_Groups[target].Members.push_back(i);
        }
    }
}

// Allegiance waxes while near other members (limited by free capacity, so total <= 1) and wanes when apart.
// Waning is slower the longer someone has spent with the group, and slower still for their first group,
// so early groups keep a stronger hold than later ones.
void SimulationEngine::UpdateAllegiances(double elapsedDays) {
    std::unordered_map<long long, int> cellCounts;
    for (const Human& h : Humans) {
        if (!h.IsActive) continue;
        const long long cell = CellKey(h.X, h.Y, GROUP_NEAR_METERS);
        for (int g = 0; g < h.NumGroups; ++g) cellCounts[GroupCellKey(h.Groups[g].GroupID, cell)]++;
    }
    for (Human& h : Humans) {
        if (!h.IsActive || h.NumGroups == 0) continue;
        const long long cx = (long long)std::floor(h.X / GROUP_NEAR_METERS), cy = (long long)std::floor(h.Y / GROUP_NEAR_METERS);
        double total = TotalAllegiance(h);
        for (int g = h.NumGroups - 1; g >= 0; --g) {
            Human::Membership& m = h.Groups[g];
            int others = -1;   // Discount ourselves
            for (long long dx = -1; dx <= 1; ++dx)
                for (long long dy = -1; dy <= 1; ++dy) {
                    long long cell = (((cx + dx) & 0x1FFFFF) << 21) | ((cy + dy) & 0x1FFFFF);
                    auto it = cellCounts.find(GroupCellKey(m.GroupID, cell));
                    if (it != cellCounts.end()) others += it->second;
                }
            const double before = m.Allegiance;
            if (others > 0) {
                m.TenureDays += elapsedDays;
                const double headroom = (std::max)(0.0, 1.0 - total);
                m.Allegiance += (std::min)(ALLEGIANCE_GROWTH_PER_DAY * elapsedDays, headroom);
            }
            else {
                const double halfLife = ALLEGIANCE_HALF_LIFE_DAYS * (1.0 + m.TenureDays / ALLEGIANCE_TENURE_SCALE_DAYS) *
                    (m.Order == 0 ? FIRST_GROUP_HALF_LIFE_BONUS : 1.0);
                m.Allegiance *= std::pow(0.5, elapsedDays / halfLife);
            }
            total += m.Allegiance - before;
            if (m.Allegiance < GROUP_LEAVE_ALLEGIANCE && m.TenureDays > 0.25) { total -= m.Allegiance; LeaveGroup(h, g); }
        }
        if (total > 1.0) for (int g = 0; g < h.NumGroups; ++g) h.Groups[g].Allegiance /= total;
    }
}

void SimulationEngine::RebuildGroupMembers() {
    for (SimGroup& g : m_Groups) g.Members.clear();
    for (int i = 0; i < (int)Humans.size(); ++i) {
        Human& h = Humans[i];
        if (!h.IsActive) continue;
        for (int g = h.NumGroups - 1; g >= 0; --g) {
            const int gid = h.Groups[g].GroupID;
            if (gid < 0 || gid >= (int)m_Groups.size() || !m_Groups[gid].Active) { LeaveGroup(h, g); continue; }
            m_Groups[gid].Members.push_back(i);
        }
    }
    // A group needs at least two living members.
    for (SimGroup& g : m_Groups) {
        if (!g.Active || g.Members.size() >= 2) continue;
        g.Active = false;
        for (int i : g.Members) {
            Human& h = Humans[i];
            for (int s = h.NumGroups - 1; s >= 0; --s) if (h.Groups[s].GroupID == g.ID) LeaveGroup(h, s);
        }
        g.Members.clear();
        g.Shelters.clear();
    }
}

// At dusk each group spreads its members across a few buildings near its centre (members' homes first),
// keeping families together. People not in a group shelter at home.
void SimulationEngine::AssignNightShelters() {
    RebuildGroupMembers();
    for (Human& h : Humans) if (h.IsActive) h.ShelterBuildingID = h.HomeBuildingID;

    for (SimGroup& g : m_Groups) {
        if (!g.Active) continue;
        // Members for whom this is their strongest group.
        std::vector<int> core;
        for (int i : g.Members) {
            const Human& h = Humans[i];
            int top = -1; double best = -1.0;
            for (int s = 0; s < h.NumGroups; ++s) if (h.Groups[s].Allegiance > best) { best = h.Groups[s].Allegiance; top = h.Groups[s].GroupID; }
            if (top == g.ID) core.push_back(i);
        }
        if (core.size() < 2) continue;

        double cx = 0.0, cy = 0.0;
        for (int i : core) { cx += Humans[i].X; cy += Humans[i].Y; }
        cx /= core.size(); cy /= core.size();

        std::vector<int> candidates;
        for (int i : core) {
            int hb = Humans[i].HomeBuildingID;
            if (hb >= 0 && std::find(candidates.begin(), candidates.end(), hb) == candidates.end() && !m_Buildings[hb].IsDestroyed) candidates.push_back(hb);
        }
        if (candidates.empty()) continue;
        std::sort(candidates.begin(), candidates.end(), [&](int a, int b) {
            return FastHypot(m_Buildings[a].CenterX - cx, m_Buildings[a].CenterY - cy) < FastHypot(m_Buildings[b].CenterX - cx, m_Buildings[b].CenterY - cy);
        });
        // The group's cache first: whoever shelters there keeps it supplied (UseGroupCaches).
        auto cacheIt = std::find(candidates.begin(), candidates.end(), g.CacheBuildingID);
        if (cacheIt != candidates.end()) std::rotate(candidates.begin(), cacheIt, cacheIt + 1);
        std::vector<int> remaining(candidates.size());
        for (size_t k = 0; k < candidates.size(); ++k)
            remaining[k] = (m_Buildings[candidates[k]].type == APARTMENT) ? SHELTER_CAPACITY_APARTMENT : SHELTER_CAPACITY_HOUSE;

        std::unordered_map<int, std::vector<int>> units;   // Family -> core members
        for (int i : core) units[Humans[i].FamilyID].push_back(i);
        std::vector<std::vector<int>*> order;
        for (auto& u : units) order.push_back(&u.second);
        std::sort(order.begin(), order.end(), [](const std::vector<int>* a, const std::vector<int>* b) { return a->size() > b->size(); });

        g.Shelters.clear();
        for (std::vector<int>* unit : order) {
            int pick = -1;
            for (size_t k = 0; k < candidates.size(); ++k) if (remaining[k] >= (int)unit->size()) { pick = (int)k; break; }
            if (pick < 0) pick = (int)(std::max_element(remaining.begin(), remaining.end()) - remaining.begin());
            remaining[pick] -= (int)unit->size();
            for (int i : *unit) Humans[i].ShelterBuildingID = candidates[pick];
            if (std::find(g.Shelters.begin(), g.Shelters.end(), candidates[pick]) == g.Shelters.end()) g.Shelters.push_back(candidates[pick]);
        }
    }
}

// Each group keeps its supplies in one building (UseGroupCaches): the one most of its members live or shelter in.
// A cache stays put while someone in the group still lives or shelters there and it stands; two groups never share one.
void SimulationEngine::ChooseCaches() {
    for (SimBuilding& b : m_Buildings) b.CacheGroup = -1;
    for (SimGroup& g : m_Groups) g.CacheUsers = 0;
    if (!m_Params.UseGroupCaches) { for (SimGroup& g : m_Groups) g.CacheBuildingID = -1; return; }
    // (group, building) for each user's home and shelter: users are members for whom it is their strongest group.
    std::vector<std::pair<int, int>> places;
    std::vector<int> leaderHome(m_Groups.size(), -1);
    for (const Human& h : Humans) {
        if (!h.IsActive || h.NumGroups <= 0) continue;
        int top = -1; double best = -1.0;
        for (int s = 0; s < h.NumGroups; ++s) if (h.Groups[s].Allegiance > best) { best = h.Groups[s].Allegiance; top = h.Groups[s].GroupID; }
        if (top < 0 || top >= (int)m_Groups.size() || !m_Groups[top].Active) continue;
        m_Groups[top].CacheUsers++;
        if (h.HomeBuildingID >= 0) places.push_back({ top, h.HomeBuildingID });
        if (h.ShelterBuildingID >= 0 && h.ShelterBuildingID != h.HomeBuildingID) places.push_back({ top, h.ShelterBuildingID });
        if (m_Groups[top].LeaderID == h.ID) leaderHome[top] = h.HomeBuildingID;
    }
    std::sort(places.begin(), places.end());
    auto usable = [&](int bi) { return bi >= 0 && bi < (int)m_Buildings.size() && !m_Buildings[bi].IsDestroyed && m_Buildings[bi].type != OUTBUILDING; };
    auto placesOf = [&](int gid) {
        auto lo = std::lower_bound(places.begin(), places.end(), std::make_pair(gid, INT_MIN));
        auto hi = std::lower_bound(places.begin(), places.end(), std::make_pair(gid + 1, INT_MIN));
        return std::make_pair(lo, hi);
    };
    // First the caches that stay, so a new one never takes a building already in use.
    std::vector<char> settled(m_Groups.size(), 0);
    for (SimGroup& g : m_Groups) {
        const int c = g.CacheBuildingID;
        if (!g.Active || g.CacheUsers < 2) { g.CacheBuildingID = -1; continue; }   // Its stock stays in the building
        if (!usable(c) || m_Buildings[c].CacheGroup >= 0) continue;
        auto [lo, hi] = placesOf(g.ID);
        if (std::find_if(lo, hi, [c](const std::pair<int, int>& p) { return p.second == c; }) == hi) continue;
        m_Buildings[c].CacheGroup = g.ID; settled[g.ID] = 1;
    }
    for (SimGroup& g : m_Groups) {
        if (!g.Active || g.CacheUsers < 2 || settled[g.ID]) continue;
        auto [lo, hi] = placesOf(g.ID);
        int best = -1, bestCount = 0;
        for (auto it = lo; it != hi;) {
            auto run = it; int n = 0;
            while (run != hi && run->second == it->second) { ++run; ++n; }
            const int bi = it->second;
            if (usable(bi) && m_Buildings[bi].CacheGroup < 0 && (n > bestCount || (n == bestCount && bi == leaderHome[g.ID]))) { best = bi; bestCount = n; }
            it = run;
        }
        g.CacheBuildingID = best;
        if (best >= 0) m_Buildings[best].CacheGroup = g.ID;
    }
}

int SimulationEngine::CacheOf(int self) const {
    if (!m_Params.UseGroupCaches || self < 0 || self >= (int)m_Brief.size()) return -1;
    const int gid = m_Brief[self].TopGroup;
    if (gid < 0 || gid >= (int)m_Groups.size() || !m_Groups[gid].Active) return -1;
    const int c = m_Groups[gid].CacheBuildingID;
    return (c >= 0 && c < (int)m_Buildings.size() && !m_Buildings[c].IsDestroyed) ? c : -1;
}

// Family members always share with each other; group members share with a probability set by their allegiance.
void SimulationEngine::ShareResources() {
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    auto shareWithin = [&](const std::vector<int>& people, auto willingness) {
        for (int n : people) {
            Human& needy = Humans[n];
            for (int d : people) {
                if (d == n) continue;
                Human& donor = Humans[d];
                bool gave = false;
                // Child care: adults feed a child who is running low from whatever they carry (not only spare).
                if (m_Params.UseChildCare && needy.Age < CHILD_AGE && donor.Age >= 18) {
                    const double will = (std::max)(willingness(donor), CHILD_CARE_WILLINGNESS);
                    bool fed = false;
                    auto give = [&](double& from, double& to, double maxCarry) {
                        if (to >= CHILD_FEED_BELOW_DAYS || from <= CHILD_DONOR_KEEP_DAYS || unit(rng) >= will) return;
                        const double amount = (std::min)({ (from - CHILD_DONOR_KEEP_DAYS) * CHILD_SHARE_FRACTION, CHILD_FEED_TARGET_DAYS - to, maxCarry - to });
                        if (amount > 0) { from -= amount; to += amount; fed = true; }
                    };
                    give(donor.FoodDays, needy.FoodDays, MAX_CARRY_FOOD_DAYS);
                    give(donor.WaterDays, needy.WaterDays, MAX_CARRY_WATER_DAYS);
                    if (fed) { m_Stats.ChildCareShares++; gave = true; }
                }
                if (needy.FoodDays < SHARE_NEED_FOOD_DAYS && donor.FoodDays > SHARE_SPARE_FOOD_DAYS && unit(rng) < willingness(donor)) {
                    double amount = (std::min)(donor.FoodDays - SHARE_SPARE_FOOD_DAYS * 0.5, MAX_CARRY_FOOD_DAYS - needy.FoodDays);
                    if (amount > 0) { donor.FoodDays -= amount; needy.FoodDays += amount; gave = true; }
                }
                if (needy.WaterDays < SHARE_NEED_WATER_DAYS && donor.WaterDays > SHARE_SPARE_WATER_DAYS && unit(rng) < willingness(donor)) {
                    double amount = (std::min)(donor.WaterDays - SHARE_SPARE_WATER_DAYS * 0.5, MAX_CARRY_WATER_DAYS - needy.WaterDays);
                    if (amount > 0) { donor.WaterDays -= amount; needy.WaterDays += amount; gave = true; }
                }
                if (needy.NumGuns > 0 && needy.AmmoCount < SHARE_NEED_AMMO && donor.AmmoCount > SHARE_SPARE_AMMO && unit(rng) < willingness(donor)) {
                    int amount = (std::min)(donor.AmmoCount - SHARE_SPARE_AMMO / 2, MAX_CARRY_AMMO - needy.AmmoCount);
                    if (amount > 0) { donor.AmmoCount -= amount; needy.AmmoCount += amount; gave = true; }
                }
                if (needy.NumGuns == 0 && needy.Age >= CHILD_AGE && donor.NumGuns >= 2 && unit(rng) < willingness(donor)) {
                    donor.NumGuns--; needy.NumGuns++; needy.GunType = donor.GunType;
                    int ammo = donor.AmmoCount / 3; donor.AmmoCount -= ammo; needy.AmmoCount += ammo;
                    gave = true;
                }
                if (gave) m_Stats.ResourceShares++;
            }
        }
    };

    // Families: everyone within reach of each other.
    std::unordered_map<long long, std::vector<int>> buckets;
    for (int i = 0; i < (int)Humans.size(); ++i) {
        const Human& h = Humans[i];
        if (h.IsActive && h.FamilyID >= 0) buckets[((long long)h.FamilyID << 42) ^ CellKey(h.X, h.Y, GROUP_NEAR_METERS)].push_back(i);
    }
    for (auto& kv : buckets) if (kv.second.size() >= 2) shareWithin(kv.second, [](const Human&) { return 1.0; });

    // Groups: per group and place.
    buckets.clear();
    for (int i = 0; i < (int)Humans.size(); ++i) {
        const Human& h = Humans[i];
        if (!h.IsActive) continue;
        for (int g = 0; g < h.NumGroups; ++g) buckets[GroupCellKey(h.Groups[g].GroupID, CellKey(h.X, h.Y, GROUP_NEAR_METERS))].push_back(i);
    }
    for (auto& kv : buckets) {
        if (kv.second.size() < 2) continue;
        const int gid = (int)(kv.first >> 42);
        shareWithin(kv.second, [gid](const Human& donor) {
            for (int g = 0; g < donor.NumGroups; ++g) if (donor.Groups[g].GroupID == gid) return donor.Groups[g].Allegiance;
            return 0.0;
        });
    }
}

// Betrayal: low allegiance, low loyalty and desperation make a group member turn on others in the group
// (never on their own family). Usually theft; rarely, an armed and desperate member shoots someone.
void SimulationEngine::ResolveBetrayals(double elapsedDays) {
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    for (int b = 0; b < (int)Humans.size(); ++b) {
        Human& betrayer = Humans[b];
        if (!betrayer.IsActive || betrayer.NumGroups == 0 || betrayer.Age < CHILD_AGE) continue;
        const bool desperate = betrayer.TimeWithoutFood > 1.0 || betrayer.TimeWithoutWater > 0.5 || betrayer.HealthHP < 60.0 ||
            betrayer.FoodDays < BETRAYAL_DESPERATE_SUPPLY_DAYS || betrayer.WaterDays < BETRAYAL_DESPERATE_SUPPLY_DAYS;
        for (int s = 0; s < betrayer.NumGroups; ++s) {
            Human::Membership& m = betrayer.Groups[s];
            const double rate = BETRAYAL_RATE_PER_DAY * (1.0 - m.Allegiance) * (1.0 - m.Allegiance) * (1.0 - betrayer.Loyalty) *
                (desperate ? BETRAYAL_DESPERATION_MULTIPLIER : 1.0);
            if (unit(rng) >= 1.0 - std::exp(-rate * elapsedDays)) continue;

            // Victim: a nearby non-family member of the group, preferring the weak and the well supplied.
            const int gid = m.GroupID;
            int victimIdx = -1; double bestScore = -1.0;
            if (gid >= 0 && gid < (int)m_Groups.size()) {
                for (int v : m_Groups[gid].Members) {
                    const Human& c = Humans[v];
                    if (v == b || !c.IsActive || c.FamilyID == betrayer.FamilyID) continue;
                    if (FastHypot(c.X - betrayer.X, c.Y - betrayer.Y) > GROUP_NEAR_METERS) continue;
                    double score = c.FoodDays + c.WaterDays + c.AmmoCount / 10.0 + (IsVulnerable(c) ? 2.0 : 0.0);
                    if (score > bestScore) { bestScore = score; victimIdx = v; }
                }
            }
            if (victimIdx < 0) {
                if (desperate) { LeaveGroup(betrayer, s); m_Stats.Desertions++; }   // Nobody to rob: just walk away
                break;
            }
            Human& victim = Humans[victimIdx];
            const bool armed = betrayer.NumGuns > 0 && betrayer.AmmoCount > 0;
            const bool violent = armed && m.Allegiance < BETRAYAL_VIOLENCE_MAX_ALLEGIANCE &&
                unit(rng) < BETRAYAL_VIOLENCE_SHARE * (desperate ? 1.0 : BETRAYAL_VIOLENCE_CALM_FACTOR);

            auto takeSupplies = [&](double fraction) {
                double food = victim.FoodDays * fraction, water = victim.WaterDays * fraction;
                int ammo = (int)(victim.AmmoCount * fraction);
                victim.FoodDays -= food; betrayer.FoodDays = (std::min)(MAX_CARRY_FOOD_DAYS, betrayer.FoodDays + food);
                victim.WaterDays -= water; betrayer.WaterDays = (std::min)(MAX_CARRY_WATER_DAYS, betrayer.WaterDays + water);
                victim.AmmoCount -= ammo; betrayer.AmmoCount = (std::min)(MAX_CARRY_AMMO, betrayer.AmmoCount + ammo);
            };

            char text[160];
            if (violent) {
                const double damage = std::uniform_real_distribution<double>(30.0, 100.0)(rng);
                victim.HealthHP -= damage;
                betrayer.AmmoCount = (std::max)(0, betrayer.AmmoCount - 1);
                m_Stats.ViolentBetrayals++;
                if (victim.HealthHP <= 0.0) {
                    takeSupplies(1.0);
                    if (victim.NumGuns > 0 && betrayer.NumGuns < MAX_CARRY_GUNS) {
                        if (betrayer.NumGuns == 0) betrayer.GunType = victim.GunType;
                        victim.NumGuns--; betrayer.NumGuns++;
                    }
                    KillHuman(victim, DEATH_HUMAN, HEAD_KILL_CHANCE_GUN);   // Rises later unless shot in the head (UseDeadRise)
                    m_Stats.KilledByHumans++;
                    std::snprintf(text, sizeof(text), "Betrayal: #%d shot and killed group member #%d for supplies", betrayer.ID, victim.ID);
                }
                else {
                    takeSupplies(0.5);
                    std::snprintf(text, sizeof(text), "Betrayal: #%d shot and wounded group member #%d for supplies", betrayer.ID, victim.ID);
                }
            }
            else {
                takeSupplies(0.5);
                m_Stats.Thefts++;
                std::snprintf(text, sizeof(text), "Betrayal: #%d stole supplies from group member #%d", betrayer.ID, victim.ID);
            }
            LogSocialEvent(betrayer, victim, text);
            {   // A victim whose main group isn't the betrayer's: their group thinks less of the betrayer's (UseGroupStanding)
                const int tv = TopGroupOf(victim), tb = TopGroupOf(betrayer);
                if (tv >= 0 && tb >= 0 && tv != tb)
                    NoteStanding(tv, tb, violent ? (victim.HealthHP <= 0.0 ? STANDING_KILLING : STANDING_WOUNDING) : STANDING_THEFT, (float)betrayer.X, (float)betrayer.Y);
            }

            // Trust takes a hit: the victim most, anyone else in the group nearby a little.
            for (int vs = 0; vs < victim.NumGroups; ++vs)
                if (victim.Groups[vs].GroupID == gid) victim.Groups[vs].Allegiance *= BETRAYAL_VICTIM_ALLEGIANCE_FACTOR;
            for (int w : m_Groups[gid].Members) {
                Human& witness = Humans[w];
                if (w == b || w == victimIdx || !witness.IsActive || FastHypot(witness.X - betrayer.X, witness.Y - betrayer.Y) > GROUP_NEAR_METERS) continue;
                for (int ws = 0; ws < witness.NumGroups; ++ws)
                    if (witness.Groups[ws].GroupID == gid) witness.Groups[ws].Allegiance = (std::max)(0.0, witness.Groups[ws].Allegiance - BETRAYAL_WITNESS_PENALTY);
            }
            if (unit(rng) < BETRAYAL_DESERT_CHANCE) { LeaveGroup(betrayer, s); m_Stats.Desertions++; }
            break;   // At most one betrayal per person per update
        }
    }
}

void SimulationEngine::ComputeSocialStats() {
    long familiesTotal = 0, familiesTogether = 0;
    for (const SimFamily& f : m_Families) {
        double cx = 0.0, cy = 0.0; int alive = 0;
        for (int m : f.Members) if (m >= 0 && m < (int)Humans.size() && Humans[m].IsActive) { cx += Humans[m].X; cy += Humans[m].Y; ++alive; }
        if (alive < 2) continue;
        ++familiesTotal;
        cx /= alive; cy /= alive;
        bool together = true;
        for (int m : f.Members)
            if (m >= 0 && m < (int)Humans.size() && Humans[m].IsActive && FastHypot(Humans[m].X - cx, Humans[m].Y - cy) > FAMILY_HOME_RADIUS_METERS) together = false;
        if (together) ++familiesTogether;
    }
    long atHome = 0, inGroups = 0;
    for (const Human& h : Humans) {
        if (!h.IsActive) continue;
        if (h.Goal == GOAL_AT_HOME) ++atHome;
        if (h.NumGroups > 0) ++inGroups;
    }
    long fortified = 0;
    for (const SimBuilding& b : m_Buildings) if (!b.IsDestroyed && b.Health > b.MaxHealth + 1.0) ++fortified;
    m_Stats.FortifiedBuildings = fortified;
    long groups = 0; size_t memberSum = 0;
    for (const SimGroup& g : m_Groups) if (g.Active) { ++groups; memberSum += g.Members.size(); }

    m_Stats.FamiliesTotal = familiesTotal;
    m_Stats.FamiliesTogether = familiesTogether;
    m_Stats.HumansAtHome = atHome;
    m_Stats.HumansInGroups = inGroups;
    m_Stats.GroupsActive = groups;
    m_Stats.AvgGroupSize = groups > 0 ? (double)memberSum / groups : 0.0;

    // Group caches: how many, and how well stocked per user (food, and water once the taps fail).
    const bool tapsOn = m_Params.TotalSimDays < WATER_PRESSURE_FAIL_DAY;
    long caches = 0; double cacheFood = 0.0, perSum = 0.0, lowest = 0.0;
    for (const SimGroup& g : m_Groups) {
        if (!g.Active || g.CacheBuildingID < 0 || g.CacheUsers <= 0) continue;
        const SimBuilding& b = m_Buildings[g.CacheBuildingID];
        const double per = (tapsOn ? b.FoodStoreDays : (std::min)(b.FoodStoreDays, b.BottledWaterDays)) / g.CacheUsers;
        lowest = caches == 0 ? per : (std::min)(lowest, per);
        ++caches; cacheFood += b.FoodStoreDays; perSum += per;
    }
    m_Stats.GroupCaches = caches;
    m_Stats.CacheFoodDays = cacheFood;
    m_Stats.CacheDaysPerMember = caches > 0 ? perSum / caches : 0.0;
    m_Stats.CacheLowestDaysPerMember = lowest;
}

// Families are derived from humans' FamilyID (used after loading a saved world).
void SimulationEngine::RebuildFamilies() {
    m_Families.clear();
    for (const Human& h : Humans) {
        if (h.FamilyID < 0) continue;
        if (h.FamilyID >= (int)m_Families.size()) m_Families.resize(h.FamilyID + 1);
        SimFamily& f = m_Families[h.FamilyID];
        f.ID = h.FamilyID;
        f.HomeBuildingID = h.HomeBuildingID;
        f.Members.push_back(h.ID);
    }
}

// Summary of each human, read by the parallel human slices (which must not read other humans directly while
// those are being updated). Refreshed for everyone at the start of a step, then after each tick for the humans
// that tick updated, so every brief describes its human as of their last update.
void SimulationEngine::BuildHumanBriefs(const std::vector<int>* subset) {
    m_Brief.resize(Humans.size());
    const int count = subset ? (int)subset->size() : (int)Humans.size();
    ParallelFor(count, [&](int begin, int end, unsigned) { for (int k = begin; k < end; ++k) {
        const size_t i = subset ? (size_t)(*subset)[k] : k;
        const Human& h = Humans[i];
        HumanBrief& b = m_Brief[i];
        b.X = (float)h.X; b.Y = (float)h.Y;
        b.FamilyID = h.FamilyID;
        b.TopGroup = -1; b.TopAllegiance = 0.0f;
        for (int g = 0; g < h.NumGroups; ++g)
            if (h.Groups[g].Allegiance > b.TopAllegiance) { b.TopAllegiance = (float)h.Groups[g].Allegiance; b.TopGroup = h.Groups[g].GroupID; }
        b.Goal = h.Goal;
        b.GoalHumanID = h.GoalHumanID;
        b.SpeedFactor = (float)HumanSpeedFactor(h);
        b.Flags = 0;
        if (!h.IsActive) continue;
        b.Flags |= HB_ACTIVE;
        if (h.Sex == GENDER_FEMALE) b.Flags |= HB_FEMALE;
        if (h.Age < CHILD_AGE) b.Flags |= HB_CHILD;
        if (IsVulnerable(h)) b.Flags |= HB_VULNERABLE;
        double bx, by;
        BasePoint(h, bx, by);
        if (h.HasHome && FastHypot(bx - h.X, by - h.Y) <= FAMILY_HOME_RADIUS_METERS) b.Flags |= HB_HOME;
        b.DirX = (float)h.MoveDirX; b.DirY = (float)h.MoveDirY;
        b.Shelter = (h.Evasion == EVADE_RUN_TO_SHELTER || h.Evasion == EVADE_TO_BUILDING) ? h.ShelterTarget : -1;
        if (h.State != STATE_HIDING && h.Evasion != EVADE_HIDING && !IsInside(h) && FastHypot(h.X - h.PrevX, h.Y - h.PrevY) > 0.2) b.Flags |= HB_MOVING;
        if (h.Age >= 18 && !IsVulnerable(h)) b.Flags |= HB_LEADS;
    } });
}
