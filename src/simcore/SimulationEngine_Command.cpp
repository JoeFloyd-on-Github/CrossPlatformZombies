#include "SimulationEngine.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <unordered_set>

// --- PLAYER COMMANDS: groups and homes chosen in the UI (box selection, the Groups list) ---
// Every command takes the engine lock (PriorityLock, so it waits at most one step) and republishes the snapshot,
// so the map and panels show the change at once. Groups made here follow the same rules as groups people form
// themselves (allegiance, leaders, night shelters), except that a leader the player picks stays leader.

namespace {
bool PointInPoly(double x, double y, const std::vector<SimPoint>& poly) {
    bool in = false;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const SimPoint& a = poly[i]; const SimPoint& b = poly[j];
        if ((a.y > y) != (b.y > y) && x < (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x) in = !in;
    }
    return in;
}
const double kPlayerGroupAllegiance = 0.6;   // Start of a membership the player made (people's own groups: GROUP_JOIN_ALLEGIANCE)
}

std::vector<int> SimulationEngine::HumansInPolygon(const std::vector<SimPoint>& poly, size_t maxCount) {
    std::vector<int> out;
    if (poly.size() < 3) return out;
    PriorityLock lock(*this);
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    for (const SimPoint& p : poly) { x0 = (std::min)(x0, p.x); y0 = (std::min)(y0, p.y); x1 = (std::max)(x1, p.x); y1 = (std::max)(y1, p.y); }
    for (int i = 0; i < (int)Humans.size() && out.size() < maxCount; ++i) {
        const Human& h = Humans[i];
        if (!h.IsActive || h.X < x0 || h.X > x1 || h.Y < y0 || h.Y > y1) continue;
        if (PointInPoly(h.X, h.Y, poly)) out.push_back(i);
    }
    return out;
}

std::string SimulationEngine::GroupName(const SimGroup& g) const {
    if (!g.Name.empty()) return g.Name;
    // "Group 12 (Sager Avenue)": the street of the leader's (or first member's) home.
    int who = g.LeaderID >= 0 ? g.LeaderID : (g.Members.empty() ? -1 : g.Members[0]);
    std::string street;
    if (who >= 0 && who < (int)Humans.size()) {
        const int home = Humans[who].HomeID;
        if (home >= 0 && home < (int)m_Homes.size()) {
            street = m_Homes[home].Address;
            const size_t comma = street.find(',');
            if (comma != std::string::npos) street.resize(comma);
            const size_t sp = street.find(' ');
            if (sp != std::string::npos && sp > 0 && std::isdigit((unsigned char)street[0])) street = street.substr(sp + 1);
        }
    }
    return "Group " + std::to_string(g.ID) + (street.empty() ? "" : " (" + street + ")");
}

int SimulationEngine::CreateGroup(const std::vector<int>& humans, const std::string& name) {
    PriorityLock lock(*this);
    std::vector<int> who;
    for (int i : humans) if (i >= 0 && i < (int)Humans.size() && Humans[i].IsActive) who.push_back(i);
    if (who.size() < 2) return -1;
    SimGroup g;
    g.ID = (int)m_Groups.size();
    g.FoundedDay = m_Params.TotalSimDays + m_Params.CurrentTimeOfDay / 24.0;
    g.Name = name;
    g.PlayerMade = true;
    m_Groups.push_back(g);
    for (int i : who) {
        Human& h = Humans[i];
        // Make room: the player's group comes first, so the weakest other membership gives way.
        if (h.NumGroups >= MAX_GROUPS_PER_HUMAN) {
            int weakest = 0;
            for (int s = 1; s < h.NumGroups; ++s) if (h.Groups[s].Allegiance < h.Groups[weakest].Allegiance) weakest = s;
            LeaveGroup(h, weakest);
        }
        // Allegiance to the new group is taken from the others if need be.
        const double total = TotalAllegiance(h);
        if (total > 1.0 - kPlayerGroupAllegiance && total > 0) {
            const double scale = (std::max)(0.0, 1.0 - kPlayerGroupAllegiance) / total;
            for (int s = 0; s < h.NumGroups; ++s) h.Groups[s].Allegiance *= scale;
        }
        JoinGroup(h, g.ID, kPlayerGroupAllegiance);
    }
    RebuildGroupMembers();
    ElectLeaders();
    AssignNightShelters();
    ComputeSocialStats();
    PublishSnapshot();
    return m_Groups[g.ID].Active ? g.ID : -1;
}

int SimulationEngine::AddToGroup(int groupID, const std::vector<int>& humans) {
    PriorityLock lock(*this);
    if (groupID < 0 || groupID >= (int)m_Groups.size() || !m_Groups[groupID].Active) return 0;
    int joined = 0;
    for (int i : humans) {
        if (i < 0 || i >= (int)Humans.size() || !Humans[i].IsActive) continue;
        Human& h = Humans[i];
        bool already = false;
        for (int s = 0; s < h.NumGroups; ++s) already |= h.Groups[s].GroupID == groupID;
        if (already) continue;
        if (h.NumGroups >= MAX_GROUPS_PER_HUMAN) {
            int weakest = 0;
            for (int s = 1; s < h.NumGroups; ++s) if (h.Groups[s].Allegiance < h.Groups[weakest].Allegiance) weakest = s;
            LeaveGroup(h, weakest);
        }
        const double total = TotalAllegiance(h);
        if (total > 1.0 - kPlayerGroupAllegiance && total > 0) {
            const double scale = (std::max)(0.0, 1.0 - kPlayerGroupAllegiance) / total;
            for (int s = 0; s < h.NumGroups; ++s) h.Groups[s].Allegiance *= scale;
        }
        if (JoinGroup(h, groupID, kPlayerGroupAllegiance)) ++joined;
    }
    RebuildGroupMembers();
    ElectLeaders();
    ComputeSocialStats();
    PublishSnapshot();
    return joined;
}

int SimulationEngine::RemoveFromGroup(int groupID, const std::vector<int>& humans) {
    PriorityLock lock(*this);
    int removed = 0;
    for (int i : humans) {
        if (i < 0 || i >= (int)Humans.size()) continue;
        Human& h = Humans[i];
        for (int s = h.NumGroups - 1; s >= 0; --s)
            if (groupID < 0 || h.Groups[s].GroupID == groupID) { LeaveGroup(h, s); ++removed; }
        if (h.IsLeader && groupID < 0) h.IsLeader = false;
    }
    RebuildGroupMembers();
    ElectLeaders();
    ComputeSocialStats();
    PublishSnapshot();
    return removed;
}

bool SimulationEngine::DisbandGroup(int groupID) {
    PriorityLock lock(*this);
    if (groupID < 0 || groupID >= (int)m_Groups.size() || !m_Groups[groupID].Active) return false;
    SimGroup& g = m_Groups[groupID];
    for (Human& h : Humans)
        for (int s = h.NumGroups - 1; s >= 0; --s) if (h.Groups[s].GroupID == groupID) LeaveGroup(h, s);
    g.Active = false;
    g.Members.clear(); g.Shelters.clear();
    RebuildGroupMembers();
    ElectLeaders();
    ComputeSocialStats();
    PublishSnapshot();
    return true;
}

bool SimulationEngine::RenameGroup(int groupID, const std::string& name) {
    PriorityLock lock(*this);
    if (groupID < 0 || groupID >= (int)m_Groups.size() || !m_Groups[groupID].Active) return false;
    m_Groups[groupID].Name = name;
    PublishSnapshot();
    return true;
}

bool SimulationEngine::SetGroupLeader(int groupID, int human) {
    PriorityLock lock(*this);
    if (groupID < 0 || groupID >= (int)m_Groups.size() || !m_Groups[groupID].Active) return false;
    SimGroup& g = m_Groups[groupID];
    if (human < 0) { g.LeaderFixed = false; ElectLeaders(); PublishSnapshot(); return true; }
    if (std::find(g.Members.begin(), g.Members.end(), human) == g.Members.end()) return false;
    g.LeaderFixed = true;
    g.LeaderID = human;
    ElectLeaders();   // Keeps the fixed leader and sets IsLeader for everyone
    PublishSnapshot();
    return true;
}

int SimulationEngine::BuildingAtPoint(double x, double y) const {
    const int gi = GetGridIdx(x, y);
    int b = gi >= 0 ? WorldGrid[gi].BuildingRefID : -1;
    if (b >= 0) return b;
    // Small or narrow buildings may miss the 10 m cell: the nearest centre within 15 m.
    double best = 15.0;
    for (int dy = -2; dy <= 2; ++dy)
        for (int dx = -2; dx <= 2; ++dx) {
            const int g2 = GetGridIdx(x + dx * 10.0, y + dy * 10.0);
            if (g2 < 0) continue;
            const int c = WorldGrid[g2].BuildingRefID;
            if (c < 0) continue;
            const double d = FastHypot(m_Buildings[c].CenterX - x, m_Buildings[c].CenterY - y);
            if (d < best) { best = d; b = c; }
        }
    return b;
}

int SimulationEngine::SetHomes(const std::vector<int>& humans, int building) {
    PriorityLock lock(*this);
    if (building < 0 || building >= (int)m_Buildings.size()) return 0;
    SimBuilding& b = m_Buildings[building];
    ++b.Households;
    const int homeId = CreateHome(building);
    const SimHome& home = m_Homes[homeId];
    int moved = 0;
    for (int i : humans) {
        if (i < 0 || i >= (int)Humans.size() || !Humans[i].IsActive) continue;
        Human& h = Humans[i];
        h.HomeBuildingID = building;
        h.HomeID = homeId;
        h.HomeX = home.X; h.HomeY = home.Y;
        h.RealHomeX = home.X; h.RealHomeY = home.Y;
        h.HasHome = true;
        h.ShelterBuildingID = building;
        h.Route.clear(); h.RouteIndex = 0; h.RouteReplanCooldown = 0.0;   // Plan the way to the new home
        ++moved;
    }
    PublishSnapshot();
    return moved;
}

bool SimulationEngine::SetGroupShelter(int groupID, int building) {
    PriorityLock lock(*this);
    if (groupID < 0 || groupID >= (int)m_Groups.size() || !m_Groups[groupID].Active) return false;
    if (building < 0 || building >= (int)m_Buildings.size() || m_Buildings[building].IsDestroyed) return false;
    SimGroup& g = m_Groups[groupID];
    ++m_Buildings[building].Households;
    const int homeId = CreateHome(building);
    const SimHome& home = m_Homes[homeId];
    for (int i : g.Members) {
        Human& h = Humans[i];
        if (!h.IsActive) continue;
        h.HomeBuildingID = building; h.HomeID = homeId;
        h.HomeX = home.X; h.HomeY = home.Y; h.RealHomeX = home.X; h.RealHomeY = home.Y; h.HasHome = true;
        h.ShelterBuildingID = building;
        h.Route.clear(); h.RouteIndex = 0; h.RouteReplanCooldown = 0.0;
    }
    g.Shelters = { building };
    if (m_Params.UseGroupCaches) g.CacheBuildingID = building;
    PublishSnapshot();
    return true;
}

SelectedEntity SimulationEngine::DescribeGroup(int groupID) {
    PriorityLock lock(*this);
    SelectedEntity e{ SEL_GROUP, -1, 0, 0, "" };
    if (groupID < 0 || groupID >= (int)m_Groups.size() || !m_Groups[groupID].Active) return e;
    const SimGroup& g = m_Groups[groupID];
    e.ID = groupID;
    e.Name = GroupName(g);
    double cx = 0, cy = 0; int n = 0, armed = 0, inside = 0;
    double food = 0, water = 0;
    for (int i : g.Members) {
        const Human& h = Humans[i];
        if (!h.IsActive) continue;
        cx += h.X; cy += h.Y; ++n;
        armed += h.NumGuns > 0 ? 1 : 0;
        inside += IntactBuildingAt(h.X, h.Y) >= 0 ? 1 : 0;
        food += h.FoodDays; water += h.WaterDays;
    }
    if (n) { cx /= n; cy /= n; }
    e.X = cx; e.Y = cy;
    double spread = 0;
    for (int i : g.Members) spread = (std::max)(spread, FastHypot(Humans[i].X - cx, Humans[i].Y - cy));
    char buf[96];
    e.Attributes["Members"] = std::to_string(n);
    e.Attributes["Leader"] = g.LeaderID >= 0 ? DisplayName(Humans[g.LeaderID]) + (g.LeaderFixed ? " (chosen)" : " (elected)") : "-";
    e.Attributes["Made by"] = g.PlayerMade ? "You" : "Its members";
    std::snprintf(buf, sizeof buf, "Day %.1f", g.FoundedDay + 1.0);
    e.Attributes["Founded"] = buf;
    std::snprintf(buf, sizeof buf, "%.0f m round the middle", spread);
    e.Attributes["Spread"] = buf;
    e.Attributes["Armed"] = std::to_string(armed);
    e.Attributes["Indoors"] = std::to_string(inside);
    std::snprintf(buf, sizeof buf, "%.1f food, %.1f water (person-days, carried)", food, water);
    e.Attributes["Supplies"] = buf;
    std::string shelters;
    for (int b : g.Shelters) {
        const SimBuilding& sb = m_Buildings[b];
        std::string where = sb.HouseNumber.empty() ? "Building " + std::to_string(b) : sb.HouseNumber + " " + sb.Street;
        shelters += (shelters.empty() ? "" : "; ") + where;
        if (shelters.size() > 120) { shelters += "..."; break; }
    }
    e.Attributes["Night shelters"] = shelters.empty() ? "-" : shelters;
    if (g.CacheBuildingID >= 0) e.Attributes["Cache"] = "Building " + std::to_string(g.CacheBuildingID);
    std::snprintf(buf, sizeof buf, "%.2f", g.Pressure);
    e.Attributes["Zombie pressure"] = buf;
    // Members: leader first, then by allegiance.
    std::vector<std::pair<double, int>> order;
    for (int i : g.Members) {
        double a = 0;
        for (int s = 0; s < Humans[i].NumGroups; ++s) if (Humans[i].Groups[s].GroupID == groupID) a = Humans[i].Groups[s].Allegiance;
        order.push_back({ i == g.LeaderID ? 2.0 : a, i });
    }
    std::sort(order.rbegin(), order.rend());
    for (auto& [a, i] : order) {
        const Human& h = Humans[i];
        std::snprintf(buf, sizeof buf, ", %c%d, allegiance %.2f", h.Sex == GENDER_FEMALE ? 'F' : 'M', h.Age, i == g.LeaderID ? (a > 1.5 ? 1.0 : a) : a);
        std::string text = DisplayName(h) + buf;
        if (i == g.LeaderID) {
            double real = 0;
            for (int s = 0; s < h.NumGroups; ++s) if (h.Groups[s].GroupID == groupID) real = h.Groups[s].Allegiance;
            std::snprintf(buf, sizeof buf, ", %c%d, allegiance %.2f (leader)", h.Sex == GENDER_FEMALE ? 'F' : 'M', h.Age, real);
            text = DisplayName(h) + buf;
        }
        e.People.push_back({ i, text });
    }
    return e;
}
