// Zombie pressure, knowledge of other groups and standing between groups (SimParams::UseGroupStanding;
// docs/GROUP-POLITICS-DECISIONS.md P1, P2, R3, T1; BEHAVIOR.md A.16). Step 2 of the group-politics plan: these are
// measured at each social update and shown in the stats, but nothing acts on them yet.
//   - Pressure: how much a group has to do with zombies (members seeing them, besieged, bitten), smoothed over days,
//     plus a small world-wide term (zombie strength per survivor).
//   - Knowledge: a group learns of another only when one of its members sees that group's people outdoors, one of
//     its shelters or its cache. It remembers when and where.
//   - Standing: -1 (hostile) .. +1 (allied) toward each group it knows. Shared danger and help against zombies raise
//     it; theft, wounding, killing and setting out to scavenge its cache or shelters lower it; it drifts back toward neutral.
#include "SimulationEngine.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace {
long long CellKey(double x, double y, double cell) {
    const long long cx = (long long)std::floor(x / cell), cy = (long long)std::floor(y / cell);
    return (cx + (1LL << 30)) * (1LL << 31) + (cy + (1LL << 30));
}
}

int SimulationEngine::TopGroupOf(const Human& h) const {
    int top = -1; double best = 0.0;
    for (int s = 0; s < h.NumGroups; ++s) {
        const int gid = h.Groups[s].GroupID;
        if (gid < 0 || gid >= (int)m_Groups.size() || !m_Groups[gid].Active) continue;
        if (top < 0 || h.Groups[s].Allegiance > best) { best = h.Groups[s].Allegiance; top = gid; }
    }
    return top;
}

SimGroup::Contact& SimulationEngine::ContactOf(SimGroup& g, int other) {
    for (SimGroup::Contact& c : g.Contacts) if (c.Group == other) return c;
    SimGroup::Contact c;
    c.Group = other;
    c.FirstDay = c.LastDay = NowDay();
    g.Contacts.push_back(c);
    return g.Contacts.back();
}

void SimulationEngine::NoteStanding(int fromGroup, int towardGroup, double delta, float x, float y) {
    if (!m_Params.UseGroupStanding || fromGroup == towardGroup) return;
    if (fromGroup < 0 || fromGroup >= (int)m_Groups.size() || !m_Groups[fromGroup].Active) return;
    if (towardGroup < 0 || towardGroup >= (int)m_Groups.size() || !m_Groups[towardGroup].Active) return;
    SimGroup::Contact& c = ContactOf(m_Groups[fromGroup], towardGroup);   // Being helped or robbed by them is knowing them
    c.Standing = std::clamp(c.Standing + delta, -1.0, 1.0);
    c.LastDay = NowDay(); c.LastX = x; c.LastY = y;
    c.Saw |= SimGroup::SAW_PEOPLE;
}

void SimulationEngine::ForgetGroupStanding() {
    for (SimGroup& g : m_Groups) { g.Pressure = 0.0; g.BitesSinceUpdate = 0; g.Contacts.clear(); }
    m_HelpEvents.clear();
    m_Stats.WorldPressure = m_Stats.AvgGroupPressure = m_Stats.MaxGroupPressure = 0.0;
    m_Stats.CalmGroups = m_Stats.GroupContacts = m_Stats.HostileContacts = m_Stats.AlliedContacts = m_Stats.GroupsKnowingOthers = 0;
}

void SimulationEngine::UpdateGroupStanding(double elapsedSeconds) {
    if (!m_Params.UseGroupStanding) { m_HelpEvents.clear(); return; }
    ++m_StandingStamp;
    const double days = elapsedSeconds / SECONDS_PER_DAY;
    const double now = NowDay();
    const double nowSec = SimSeconds();
    const double sinceSec = nowSec - elapsedSeconds - 1.0;   // A zombie seen since the last update

    // World term (P2): zombie strength (1 - decay each) against the living.
    double strength = 0.0; long survivors = 0;
    for (const Zombie& z : Zombies) if (z.IsActive) strength += (std::max)(0.0, 1.0 - z.Degradation);
    for (const Human& h : Humans) if (h.IsActive) ++survivors;
    m_Stats.WorldPressure = strength + survivors > 0 ? WORLD_PRESSURE_MAX * strength / (strength + (double)survivors) : 0.0;

    std::vector<int> top(Humans.size(), -1);
    for (size_t i = 0; i < Humans.size(); ++i) if (Humans[i].IsActive) top[i] = TopGroupOf(Humans[i]);

    // Local pressure (P1) and the drift of standing.
    const double keep = std::exp(-days / PRESSURE_SMOOTH_DAYS);
    const double drift = std::exp(-days / STANDING_DRIFT_DAYS);
    for (SimGroup& g : m_Groups) {
        if (!g.Active) { g.Pressure = 0.0; g.BitesSinceUpdate = 0; g.Contacts.clear(); continue; }
        int n = 0, saw = 0, besieged = 0;
        for (int i : g.Members) {
            if (i < 0 || i >= (int)Humans.size() || !Humans[i].IsActive) continue;
            const Human& h = Humans[i];
            ++n;
            if (h.LastZombieSeenSeconds >= sinceSec) ++saw;
            const int b = ShelterBuildingOf(h);
            if (b >= 0 && m_Buildings[b].Besiegers > 0) ++besieged;
        }
        double x = 0.0;
        if (n > 0) x = (saw + PRESSURE_SIEGE_WEIGHT * besieged) / (double)n + PRESSURE_BITE_WEIGHT * g.BitesSinceUpdate / (double)n / (std::max)(days, 1e-6);
        g.Pressure = x + (g.Pressure - x) * keep;
        g.BitesSinceUpdate = 0;
        g.Contacts.erase(std::remove_if(g.Contacts.begin(), g.Contacts.end(), [&](const SimGroup::Contact& c) {
            return c.Group < 0 || c.Group >= (int)m_Groups.size() || !m_Groups[c.Group].Active; }), g.Contacts.end());
        for (SimGroup::Contact& c : g.Contacts) c.Standing *= drift;
    }

    // Help against zombies since the last update.
    for (const HelpEvent& e : m_HelpEvents) {
        if (e.Helped < 0 || e.Helped >= (int)Humans.size() || e.Helper < 0 || e.Helper >= (int)Humans.size()) continue;
        const Human& k = Humans[e.Helper];
        NoteStanding(TopGroupOf(Humans[e.Helped]), TopGroupOf(k), STANDING_HELP, (float)k.X, (float)k.Y);
    }
    m_HelpEvents.clear();

    // What each group can see of the others (R3).
    const double cell = SIGHT_RANGE_DAY_METERS;
    const double sight = IsNight() ? SIGHT_RANGE_NIGHT_METERS : SIGHT_RANGE_DAY_METERS;
    std::unordered_map<long long, std::vector<int>> people;
    for (size_t i = 0; i < Humans.size(); ++i) {
        if (top[i] < 0 || IsInside(Humans[i])) continue;   // Only people outdoors are seen
        people[CellKey(Humans[i].X, Humans[i].Y, cell)].push_back((int)i);
    }
    struct Place { int Building, Group; unsigned char Kind; };
    std::unordered_map<long long, std::vector<Place>> places;
    std::vector<std::vector<int>> compound(m_Groups.size());   // Each group's cache and shelters (trespass)
    auto addPlace = [&](int b, int g, unsigned char kind) {
        if (b < 0 || b >= (int)m_Buildings.size() || m_Buildings[b].IsDestroyed) return;
        places[CellKey(m_Buildings[b].CenterX, m_Buildings[b].CenterY, cell)].push_back({ b, g, kind });
        compound[g].push_back(b);
    };
    for (const SimGroup& g : m_Groups) {
        if (!g.Active) continue;
        addPlace(g.CacheBuildingID, g.ID, SimGroup::SAW_CACHE);
        for (int b : g.Shelters) if (b != g.CacheBuildingID) addPlace(b, g.ID, SimGroup::SAW_COMPOUND);
    }
    auto ours = [&](int g, int b) { return b >= 0 && std::find(compound[g].begin(), compound[g].end(), b) != compound[g].end(); };
    auto findContact = [](SimGroup& g, int other) -> SimGroup::Contact* {
        for (SimGroup::Contact& c : g.Contacts) if (c.Group == other) return &c;
        return nullptr;
    };

    for (size_t i = 0; i < Humans.size(); ++i) {
        const int g = top[i];
        const Human& h = Humans[i];
        if (g < 0 || h.Age < CHILD_AGE) continue;
        SimGroup& mine = m_Groups[g];
        const int from = IsInside(h) ? h.InsideBuilding : -1;
        const bool sawZombie = h.LastZombieSeenSeconds >= sinceSec;
        const long long cx = (long long)std::floor(h.X / cell), cy = (long long)std::floor(h.Y / cell);
        int checks = 0;
        for (long long ox = -1; ox <= 1 && checks < GROUP_SIGHT_CHECKS; ++ox) for (long long oy = -1; oy <= 1 && checks < GROUP_SIGHT_CHECKS; ++oy) {
            const double px = (cx + ox) * cell + 0.5 * cell, py = (cy + oy) * cell + 0.5 * cell;
            const long long key = CellKey(px, py, cell);
            if (auto it = people.find(key); it != people.end()) for (int j : it->second) {
                const int o = top[j];
                if (o == g || checks >= GROUP_SIGHT_CHECKS) continue;
                const Human& t = Humans[j];
                if (FastHypot(t.X - h.X, t.Y - h.Y) > sight) continue;
                SimGroup::Contact* known = findContact(mine, o);
                if (known && known->Stamp == m_StandingStamp && (known->Saw & SimGroup::SAW_PEOPLE)) continue;   // Already seen this update
                if (m_Params.UseLineOfSight) { ++checks; if (SightDistance(h.X, h.Y, t.X, t.Y, from, -1) < 0) continue; }
                SimGroup::Contact& c = ContactOf(mine, o);
                c.Stamp = m_StandingStamp; c.LastDay = now; c.LastX = (float)t.X; c.LastY = (float)t.Y;
                c.Saw |= SimGroup::SAW_PEOPLE;
                int count = 0;   // How many of them are out here
                for (int k : it->second) if (top[k] == o && FastHypot(Humans[k].X - h.X, Humans[k].Y - h.Y) <= sight) ++count;
                c.MostSeen = (std::max)(c.MostSeen, count);
                if (sawZombie) c.Standing = (std::min)(1.0, c.Standing + STANDING_SHARED_DANGER_PER_DAY * days);   // Facing the same danger
                if (t.Goal == GOAL_SCAVENGE && ours(g, IntactBuildingAt(t.GoalX, t.GoalY))) c.Standing = (std::max)(-1.0, c.Standing + STANDING_TRESPASS);
            }
            if (auto it = places.find(key); it != places.end()) for (const Place& p : it->second) {
                if (p.Group == g || checks >= GROUP_SIGHT_CHECKS) continue;
                const SimBuilding& b = m_Buildings[p.Building];
                if (FastHypot(b.CenterX - h.X, b.CenterY - h.Y) > sight) continue;
                SimGroup::Contact* known = findContact(mine, p.Group);
                if (known && known->Stamp == m_StandingStamp && (known->Saw & p.Kind)) continue;
                if (m_Params.UseLineOfSight) { ++checks; if (SightDistance(h.X, h.Y, b.CenterX, b.CenterY, from, p.Building) < 0) continue; }
                SimGroup::Contact& c = ContactOf(mine, p.Group);
                c.Stamp = m_StandingStamp;
                if (!(c.Saw & SimGroup::SAW_PEOPLE) || c.LastDay < now) { c.LastX = (float)b.CenterX; c.LastY = (float)b.CenterY; }
                c.LastDay = now;
                c.Saw |= p.Kind;
            }
        }
    }

    // Stats.
    double weighted = 0.0, maxP = 0.0; long members = 0, calm = 0, contacts = 0, hostile = 0, allied = 0, knowing = 0;
    for (const SimGroup& g : m_Groups) {
        if (!g.Active) continue;
        long n = 0;
        for (int i : g.Members) if (i >= 0 && i < (int)Humans.size() && Humans[i].IsActive) ++n;
        const double p = GroupPressure(g);
        weighted += p * n; members += n;
        maxP = (std::max)(maxP, p);
        if (p < PRESSURE_CALM) ++calm;
        if (!g.Contacts.empty()) ++knowing;
        for (const SimGroup::Contact& c : g.Contacts) {
            ++contacts;
            if (c.Standing <= STANDING_HOSTILE) ++hostile;
            else if (c.Standing >= STANDING_ALLIED) ++allied;
        }
    }
    m_Stats.AvgGroupPressure = members > 0 ? weighted / members : 0.0;
    m_Stats.MaxGroupPressure = maxP;
    m_Stats.CalmGroups = calm;
    m_Stats.GroupContacts = contacts;
    m_Stats.HostileContacts = hostile;
    m_Stats.AlliedContacts = allied;
    m_Stats.GroupsKnowingOthers = knowing;
}
