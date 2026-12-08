#include "SimulationEngine.h"

#include <algorithm>
#include <cmath>
#include <mutex>

// --- BUILDING ACCESS ---
// Walls protect only people who have actually gone in. Residents always get into their own home; other
// houses and apartment buildings are unlocked to outsiders with HOUSE_OPEN_TO_OUTSIDERS_CHANCE (fixed per
// building). A locked house can be forced (BREAK_IN_SECONDS at the door), which damages it and leaves a broken
// door that zombies exploit. Shops and offices (and other non-residential buildings) are open until the people
// sheltering in them barricade them; then only that family or group gets in.

namespace {
bool IsDwelling(const SimBuilding& b) { return b.type == SINGLE_FAMILY || b.type == APARTMENT; }
} // namespace

void SimulationEngine::InitializeBuildingAccess() {
    std::uniform_real_distribution<double> u(0.0, 1.0);
    for (SimBuilding& b : m_Buildings) {
        b.OpenToOutsiders = IsDwelling(b) && u(rng) < HOUSE_OPEN_TO_OUTSIDERS_CHANCE;
        b.DoorBroken = false;
        b.BarricadeFamily = b.BarricadeGroup = -1;
        b.BarricadeMinutes = 0;
    }
}

SimulationEngine::AccessResult SimulationEngine::AccessFor(const Human& h, int bi) const {
    if (bi < 0 || bi >= (int)m_Buildings.size()) return ACCESS_NO;
    const SimBuilding& b = m_Buildings[bi];
    if (b.IsDestroyed) return ACCESS_NO;
    if (!m_Params.UseBuildingAccess) return ACCESS_YES;
    const bool resident = bi == h.HomeBuildingID || bi == h.ShelterBuildingID;
    if (b.BarricadeFamily >= 0 || b.BarricadeGroup >= 0) {
        // Barricaded: only the family or group that holds it (and anyone who lives there).
        if (resident || (h.FamilyID >= 0 && h.FamilyID == b.BarricadeFamily)) return ACCESS_YES;
        for (int g = 0; g < h.NumGroups; ++g) if (h.Groups[g].GroupID >= 0 && h.Groups[g].GroupID == b.BarricadeGroup) return ACCESS_YES;
        return ACCESS_NO;
    }
    if (!IsDwelling(b)) return ACCESS_YES;   // Shops, offices, schools...: open until barricaded
    if (resident || b.OpenToOutsiders || b.DoorBroken) return ACCESS_YES;
    return ACCESS_BREAK_IN;
}

bool SimulationEngine::IsInside(const Human& h) const {
    if (!m_Params.UseBuildingAccess) return IntactBuildingAt(h.X, h.Y) >= 0;   // MFC rule: standing in a building
    return h.InsideBuilding >= 0 && IntactBuildingAt(h.X, h.Y) == h.InsideBuilding;
}

void SimulationEngine::EnterBuilding(Human& h, int bi) {
    const SimBuilding& b = m_Buildings[bi];
    // Into their own home point, else just inside the main door.
    if (bi == h.HomeBuildingID && h.HomeID >= 0) { h.X = h.HomeX; h.Y = h.HomeY; }
    else if (IntactBuildingAt(h.X, h.Y) != bi) { h.X = b.DoorX; h.Y = b.DoorY; }
    if (IntactBuildingAt(h.X, h.Y) != bi) { h.X = b.CenterX; h.Y = b.CenterY; }
    if (IntactBuildingAt(h.X, h.Y) != bi && !ClaimBuildingCell(bi, h.X, h.Y)) MoveToOwnCell(bi, b.DoorX, b.DoorY, h.X, h.Y);
    h.InsideBuilding = bi;
    h.BreakInBuilding = -1; h.BreakInSeconds = 0;
    h.Route.clear(); h.RouteIndex = 0;
}

// The point of building bi's own grid cells nearest (nearX, nearY), written to (x, y); false if it has none nearby.
bool SimulationEngine::MoveToOwnCell(int bi, double nearX, double nearY, double& x, double& y) const {
    const SimBuilding& b = m_Buildings[bi];
    double best = 1e300;
    const double step = m_CostGridCell;
    for (int ry = -8; ry <= 8; ++ry) for (int rx = -8; rx <= 8; ++rx) {
        const double cx = b.CenterX + rx * step, cy = b.CenterY + ry * step;
        if (IntactBuildingAt(cx, cy) != bi) continue;
        const double d = std::hypot(cx - nearX, cy - nearY);
        if (d < best) { best = d; x = cx; y = cy; }
    }
    return best < 1e299;
}

bool SimulationEngine::TryEnter(Human& h, int bi, double dtSeconds, bool allowBreakIn) {
    const AccessResult a = AccessFor(h, bi);
    if (a == ACCESS_YES) { EnterBuilding(h, bi); return true; }
    if (a != ACCESS_BREAK_IN || !allowBreakIn || h.Age < BREAK_IN_MIN_AGE) { h.BreakInBuilding = -1; h.BreakInSeconds = 0; return false; }
    if (h.BreakInBuilding != bi) { h.BreakInBuilding = bi; h.BreakInSeconds = 0; }
    h.BreakInSeconds += dtSeconds;
    if (h.BreakInSeconds < BREAK_IN_SECONDS) return false;
    {
        // Several slices can touch the same building in one step.
        std::lock_guard<std::mutex> lock(m_BuildingLocks[(size_t)bi % BUILDING_LOCK_STRIPES]);
        SimBuilding& b = m_Buildings[bi];
        if (!b.DoorBroken) {
            b.DoorBroken = true;
            b.Health -= b.MaxHealth * BREAK_IN_DAMAGE_FRACTION;
            ++m_BreakIns;
        }
        if (b.Health <= 0) return false;   // UpdateBuildings marks it destroyed
    }
    EnterBuilding(h, bi);
    return true;
}

int SimulationEngine::FindShelter(const Human& h, double maxMeters, const int* seen, int nSeen, bool allowBreakIn) const {
    auto nearestZombie = [&](double x, double y) {
        double d = 1e300;
        for (int k = 0; k < nSeen; ++k) d = std::min(d, std::hypot(Zombies[seen[k]].X - x, Zombies[seen[k]].Y - y));
        return d;
    };
    const double here = nearestZombie(h.X, h.Y);
    const double step = m_CostGridCell;
    const int rings = (int)(maxMeters / step);
    // Open buildings first; a locked one is forced only when nothing open is in reach.
    int best = -1, bestForced = -1; double bestD = maxMeters, bestForcedD = maxMeters;
    for (int ry = -rings; ry <= rings; ++ry)
        for (int rx = -rings; rx <= rings; ++rx) {
            const int gi = GetGridIdx(h.X + rx * step, h.Y + ry * step);
            if (gi < 0) continue;
            const int b = WorldGrid[gi].BuildingRefID;
            if (b < 0 || m_Buildings[b].IsDestroyed || m_Buildings[b].type == OUTBUILDING) continue;
            const AccessResult a = AccessFor(h, b);
            if (a == ACCESS_NO || (a == ACCESS_BREAK_IN && (!allowBreakIn || h.Age < BREAK_IN_MIN_AGE))) continue;
            const SimBuilding& bd = m_Buildings[b];
            const double d = std::hypot(bd.DoorX - h.X, bd.DoorY - h.Y);
            if (nearestZombie(bd.DoorX, bd.DoorY) < here - 5.0) continue;   // Not towards the zombies
            if (a == ACCESS_YES && d < bestD) { bestD = d; best = b; }
            if (a == ACCESS_BREAK_IN && d < bestForcedD) { bestForcedD = d; bestForced = b; }
        }
    return best >= 0 ? best : bestForced;
}

double SimulationEngine::RunToShelter(Human& h, int self, const std::pair<double, int>* inRange, int nInRange, double sprint, double dtSeconds) {
    SimProfile::Section_ prof(SimProfile::S_H_SHELTER);
    (void)self;
    int seen[8]; int nSeen = 0;
    for (int q = 0; q < nInRange && nSeen < 8; ++q) seen[nSeen++] = inRange[q].second;
    const double nearest = nInRange > 0 ? inRange[0].first : 1e300;
    const bool mayForce = nearest > BREAK_IN_SAFE_METERS;

    // A zombie hunting them at arm's length: no time for doors, just run.
    if (nearest < EVADE_TOO_CLOSE_METERS * 0.5) { h.Evasion = EVADE_NONE; h.ShelterTarget = -1; return -1.0; }

    if (h.Evasion != EVADE_RUN_TO_SHELTER || h.ShelterTarget < 0) {
        if ((h.ShelterRecheck -= dtSeconds) > 0.0) return -1.0;
        h.ShelterRecheck = FLEE_SHELTER_RECHECK_SECONDS;
        // 1. Home (or the group shelter), if near and not towards the zombies.
        int b = -1;
        double tx = 0, ty = 0;
        {
            const int base = h.ShelterBuildingID >= 0 ? h.ShelterBuildingID : h.HomeBuildingID;
            double bx, by;
            BasePoint(h, bx, by);
            double zNear = 1e300;
            for (int k = 0; k < nSeen; ++k) zNear = std::min(zNear, std::hypot(Zombies[seen[k]].X - bx, Zombies[seen[k]].Y - by));
            if (base >= 0 && AccessFor(h, base) == ACCESS_YES && std::hypot(bx - h.X, by - h.Y) <= FLEE_HOME_PREFER_METERS &&
                zNear >= nearest - 5.0) { b = base; tx = bx; ty = by; }
        }
        // 2. An open building; 3. a locked one, forced, only with a zombie near enough to be a real danger.
        if (b < 0) b = FindShelter(h, FLEE_OPEN_SEARCH_METERS, seen, nSeen, false);
        if (b < 0 && mayForce && nearest <= FLEE_FORCE_DANGER_METERS) b = FindShelter(h, FLEE_SHELTER_SEARCH_METERS, seen, nSeen, true);
        if (b < 0) return -1.0;
        if (b != h.HomeBuildingID && b != h.ShelterBuildingID) { tx = m_Buildings[b].DoorX; ty = m_Buildings[b].DoorY; }
        std::vector<SimPoint> route;
        double cost; int ex = 0;
        if (!GridPath(h.X, h.Y, tx, ty, 20000, route, cost, ex, nullptr, 60.0)) return -1.0;
        h.Evasion = EVADE_RUN_TO_SHELTER;
        h.ShelterTarget = b;
        h.EvadeRoute = std::move(route);
        h.EvadeIndex = 0;
    }

    // Run along the route (tired people slow towards walking pace, as when fleeing).
    const double walk = sprint * HUMAN_WALK_FRACTION;
    const double fresh = std::clamp(h.Energy / EXHAUSTED_FLEE_ENERGY, 0.0, 1.0);
    double remaining = walk + (sprint - walk) * fresh, effort = 0.0;
    while (remaining > 1e-6 && h.EvadeIndex < (int)h.EvadeRoute.size()) {
        const SimPoint wp = h.EvadeRoute[h.EvadeIndex];
        const double seg = std::hypot(wp.x - h.X, wp.y - h.Y);
        if (seg < 0.5) { h.EvadeIndex++; continue; }
        const double stepLen = std::min(remaining, seg);
        const double e0 = GetTerrainEffort(GetGridIdx(h.X, h.Y));
        h.MoveDirX = (wp.x - h.X) / seg; h.MoveDirY = (wp.y - h.Y) / seg;
        h.X += h.MoveDirX * stepLen; h.Y += h.MoveDirY * stepLen;
        effort += stepLen * 0.5 * (e0 + GetTerrainEffort(GetGridIdx(h.X, h.Y)));
        remaining -= stepLen;
        if (stepLen >= seg - 1e-6) h.EvadeIndex++;
    }
    ClampToWorld(h.X, h.Y, &h.MoveDirX, &h.MoveDirY);
    h.State = STATE_FLEEING;
    if (h.EvadeIndex < (int)h.EvadeRoute.size()) return effort;

    // At the door.
    if (TryEnter(h, h.ShelterTarget, dtSeconds, mayForce)) {
        h.Evasion = EVADE_NONE; h.ShelterTarget = -1; h.EvadeRoute.clear();
        h.State = STATE_HOME_STAY;   // Inside: walls protect
        return effort;
    }
    if (h.BreakInBuilding == h.ShelterTarget && mayForce) return effort;   // Still forcing the door
    // Locked out (or the zombies got too close to force it): look again next time.
    h.Evasion = EVADE_NONE; h.ShelterTarget = -1; h.EvadeRoute.clear(); h.ShelterRecheck = 0.0;
    return effort > 0 ? effort : -1.0;
}

// Called from the social update with, per building, (people sheltering, one of them). Families and groups
// sheltering in a shop, office or other non-residential building barricade it after enough person-time.
void SimulationEngine::UpdateBarricades(const std::unordered_map<int, std::pair<int, int>>& workers, double elapsedSeconds) {
    if (!m_Params.UseBuildingAccess) return;
    long barricaded = 0;
    for (const auto& [bi, w] : workers) {
        SimBuilding& b = m_Buildings[bi];
        if (IsDwelling(b) || b.BarricadeFamily >= 0 || b.BarricadeGroup >= 0) continue;
        b.BarricadeMinutes += w.first * elapsedSeconds / 60.0;
        if (b.BarricadeMinutes < BARRICADE_PERSON_MINUTES) continue;
        const Human& h = Humans[w.second];
        b.BarricadeFamily = h.FamilyID;
        double top = 0;
        for (int g = 0; g < h.NumGroups; ++g) if (h.Groups[g].Allegiance > top) { top = h.Groups[g].Allegiance; b.BarricadeGroup = h.Groups[g].GroupID; }
    }
    for (const SimBuilding& b : m_Buildings) if (b.BarricadeFamily >= 0 || b.BarricadeGroup >= 0) ++barricaded;
    m_Stats.BarricadedBuildings = barricaded;
}
