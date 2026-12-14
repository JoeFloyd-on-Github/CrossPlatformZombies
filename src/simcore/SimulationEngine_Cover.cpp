#include "SimulationEngine.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

// --- COVER AND CONCEALMENT ---
// Sight lines run over the 10 m grid: standing buildings block them, so does terrain rising above the line
// between two people's eyes, and forest uses up sight range faster than open ground. Zombies (and people)
// only detect what they can see. Someone who spots a zombie picks the cheapest safe response: keep still if
// already concealed, slip out of sight, get into a nearby standing building, or run.

double SimulationEngine::SightDistance(double ax, double ay, double bx, double by, int ignoreA, int ignoreB) const {
    // The mask treats the viewer's own building as see-through (as ignoreA does); a target inside a building
    // needs that building ignored too, which only the exact trace can do.
    if (!m_Barriers.empty()) {   // Tall solid barriers block the view
        int b, e;
        if (BarrierCrossed(ax, ay, bx, by, b, e, true)) return -1.0;
    }
    if (m_Params.UseSightMask && m_SightChunks && ignoreB < 0) return SightDistanceMask(ax, ay, bx, by);
    return SightDistanceExact(ax, ay, bx, by, ignoreA, ignoreB);
}

double SimulationEngine::SightDistanceExact(double ax, double ay, double bx, double by, int ignoreA, int ignoreB) const {
    const double len = FastHypot(bx - ax, by - ay);
    if (len < SIGHT_SAMPLE_METERS) return len;
    // Direct cell arithmetic (GetGridIdx recomputes the grid size each call; this runs millions of times a step).
    const int gs = m_CostGridSize;
    const double R = m_Params.RadiusMeters, inv = 1.0 / m_CostGridCell;
    auto cellOf = [&](double x, double y) {
        const int cx = (int)((x + R) * inv), cy = (int)((y + R) * inv);
        return (cx < 0 || cy < 0 || cx >= gs || cy >= gs) ? -1 : cy * gs + cx;
    };
    const int ia = cellOf(ax, ay), ib = cellOf(bx, by);
    const bool terrain = m_HasElevation && m_Params.UseElevation && ia >= 0 && ib >= 0;
    const double za = terrain ? WorldGrid[ia].Elevation + SIGHT_EYE_HEIGHT_METERS : 0.0;
    const double zb = terrain ? WorldGrid[ib].Elevation + SIGHT_EYE_HEIGHT_METERS : 0.0;
    const int n = (int)(len / SIGHT_SAMPLE_METERS);
    double extra = 0.0;
    int last = -1;
    for (int k = 1; k < n; ++k) {
        const double t = (double)k / n;
        const int gi = cellOf(ax + (bx - ax) * t, ay + (by - ay) * t);
        if (gi < 0 || gi == last) continue;
        last = gi;
        if (gi == ia || gi == ib) continue;
        const GridNode& c = WorldGrid[gi];
        const int b = c.BuildingRefID;
        if (b >= 0 && b != ignoreA && b != ignoreB && !m_Buildings[b].IsDestroyed) return -1.0;
        if (terrain && c.Elevation > za + (zb - za) * t) return -1.0;
        if (c.Terrain == FOREST) extra += SIGHT_SAMPLE_METERS * (SIGHT_FOREST_COST - 1.0) * std::min(1.0, c.VegetationDensity / 0.9);
    }
    return len + extra;
}

double SimulationEngine::Evade(Human& h, int self, const int* seen, int nSeen, double sprint, double walk, double dtSeconds, bool& moved) {
    SimProfile::Section_ prof(SimProfile::S_H_EVADE);
    moved = false;   // With no zombie in sight any more, people hiding stay hidden and those on the way to cover carry on
    const double zombieRange = m_Params.Config.ZombieDetect_Open;
    const int myBuilding = IntactBuildingAt(h.X, h.Y);

    // Threat: a zombie closing in or already hunting this person leaves only running.
    double nearest = 1e300;
    bool threat = false;
    for (int k = 0; k < nSeen; ++k) {
        const Zombie& z = Zombies[seen[k]];
        const double d = FastHypot(z.X - h.X, z.Y - h.Y);
        nearest = std::min(nearest, d);
        if (d < EVADE_TOO_CLOSE_METERS || (z.State == Z_HUNTING && z.TargetHumanID == self)) threat = true;
    }
    if (threat) { h.Evasion = EVADE_NONE; h.EvadeRoute.clear(); h.EvadeTimer = EVADE_REDECIDE_SECONDS; return -1.0; }
    // Already decided to run: keep running for a while before weighing cover again (the decision is costly).
    if (h.Evasion == EVADE_NONE && h.EvadeTimer > 0.0) { h.EvadeTimer -= dtSeconds; return -1.0; }

    // Concealed at (x, y) from every zombie seen: out of their sight, or too far to be noticed keeping still.
    auto concealed = [&](double x, double y) {
        const int bAt = IntactBuildingAt(x, y);
        for (int k = 0; k < nSeen; ++k) {
            const Zombie& z = Zombies[seen[k]];
            const double sd = SightDistance(z.X, z.Y, x, y, -1, bAt);
            if (sd >= 0 && sd <= (std::min)(zombieRange, LightRange(x, y)) * HIDE_DETECT_FACTOR) return false;
        }
        return true;
    };
    auto nearestZombie = [&](double x, double y) {
        double d = 1e300;
        for (int k = 0; k < nSeen; ++k) d = std::min(d, FastHypot(Zombies[seen[k]].X - x, Zombies[seen[k]].Y - y));
        return d;
    };

    // Carry on with an evasion already under way.
    // People hide only while they have seen a zombie in the last HIDE_SIGHTING_WINDOW_SECONDS.
    const bool recentSighting = SimSeconds() - h.LastZombieSeenSeconds <= HIDE_SIGHTING_WINDOW_SECONDS;
    if (h.Evasion == EVADE_HIDING) {
        if (!concealed(h.X, h.Y)) { h.Evasion = EVADE_NONE; return -1.0; }
        if (m_Params.UseHidingPasserby) {
            // Someone walking past within 50 m: if they can be out and about, so can I. Come out at once.
            bool passer = false;
            m_HumanNearGrid.ForEachNear(h.X, h.Y, HIDE_PASSERBY_METERS, [&](int j) {
                if (passer || j == self || j >= (int)m_Brief.size()) return;
                const HumanBrief& o = m_Brief[j];
                if ((o.Flags & (HB_ACTIVE | HB_MOVING)) == (HB_ACTIVE | HB_MOVING) && FastHypot(o.X - h.X, o.Y - h.Y) <= HIDE_PASSERBY_METERS) passer = true;
            }, SimProfile::Q_OTHER);
            if (passer) {
                h.Evasion = EVADE_NONE; h.EvadeTimer = 0.0;
                h.MoveOnSeconds = MOVE_ON_SECONDS; h.RefugeTimer = 0.0; h.IsPanicked = false;
                m_HideBreaksThisStep.fetch_add(1, std::memory_order_relaxed);
                return -2.0;
            }
        }
        if (!recentSighting) h.EvadeTimer = 0.0;   // No zombie seen for 15 minutes: stop hiding
        if ((h.EvadeTimer -= dtSeconds) <= 0.0) {
            // Hidden long enough and nothing is coming: carry on, ignoring zombies too far off to notice.
            h.Evasion = EVADE_NONE; h.EvadeTimer = 0.0;
            h.MoveOnSeconds = MOVE_ON_SECONDS; h.RefugeTimer = 0.0; h.IsPanicked = false;
            return -2.0;
        }
        h.State = STATE_HIDING;
        return 0.0;
    }
    if (h.Evasion == EVADE_TO_COVER || h.Evasion == EVADE_TO_BUILDING) {
        double remaining = walk + (sprint - walk) * EVADE_MOVE_SPEED_FRACTION, effort = 0.0;
        while (remaining > 1e-6 && h.EvadeIndex < (int)h.EvadeRoute.size()) {
            const SimPoint wp = h.EvadeRoute[h.EvadeIndex];
            const double seg = FastHypot(wp.x - h.X, wp.y - h.Y);
            if (seg < 0.5) { h.EvadeIndex++; continue; }
            const double stepLen = std::min(remaining, seg);
            const double e0 = GetTerrainEffort(GetGridIdx(h.X, h.Y));
            h.MoveDirX = (wp.x - h.X) / seg; h.MoveDirY = (wp.y - h.Y) / seg;
            int wall = -1;
            // Into cover hugs walls (no push); to a building, its wall is the door.
            const bool toCover = h.Evasion == EVADE_TO_COVER;
            // (Into cover isn't walked round: a wall in the way is the cover.)
            const double went = MoveWalled(h.X, h.Y, h.MoveDirX, h.MoveDirY, stepLen, h.InsideBuilding, &wall, &h.Track,
                                           toCover ? -1 : h.ShelterTarget, -1, !toCover, toCover ? nullptr : &h.Follow, &wp);
            effort += went * 0.5 * (e0 + GetTerrainEffort(GetGridIdx(h.X, h.Y)));
            if (wall >= 0) {
                h.WallBuilding = wall;
                if (wall == h.ShelterTarget) { h.EvadeIndex = (int)h.EvadeRoute.size(); break; }   // At its wall: the door
                if (h.Evasion == EVADE_TO_COVER && went < stepLen - 1e-6) { h.EvadeIndex = (int)h.EvadeRoute.size(); break; }   // Against a wall: cover
            }
            if (!toCover && m_Params.UseWallFollowing && SolidWalls()) {   // Round a building on the way to the door
                remaining -= went;
                if (FastHypot(wp.x - h.X, wp.y - h.Y) < WALL_FOLLOW_ARRIVE_METERS) { h.EvadeIndex++; continue; }
                if (went < stepLen - 1e-6) break;   // Blocked this tick
                continue;
            }
            remaining -= stepLen;
            if (wall >= 0 && went < stepLen - 1e-6) break;                                          // Blocked this tick
            if (stepLen >= seg - 1e-6) h.EvadeIndex++;
        }
        ClampToWorld(h.X, h.Y, &h.MoveDirX, &h.MoveDirY);
        moved = effort > 0;
        if (h.EvadeIndex >= (int)h.EvadeRoute.size()) {
            if (h.Evasion == EVADE_TO_BUILDING) {
                // At the door: in if allowed (forcing a locked house only with the zombies well away).
                if (h.ShelterTarget >= 0 && !TryEnter(h, h.ShelterTarget, dtSeconds, nearest > BREAK_IN_SAFE_METERS)) {
                    if (h.BreakInBuilding == h.ShelterTarget && nearest > BREAK_IN_SAFE_METERS) { h.State = STATE_HIDING; return effort; }
                    h.Evasion = EVADE_NONE; h.ShelterTarget = -1; h.EvadeRoute.clear();
                    return effort > 0 ? effort : -1.0;   // Locked out: choose again (or run)
                }
                h.EvadeRoute.clear();
                h.Evasion = EVADE_NONE; h.ShelterTarget = -1; h.State = STATE_HOME_STAY;   // Inside: walls protect
                return effort;
            }
            h.EvadeRoute.clear();
            h.Evasion = EVADE_HIDING; h.State = STATE_HIDING; h.EvadeTimer = HIDE_MAX_SECONDS;
        } else {
            h.State = STATE_HIDING;   // Shown as taking cover
        }
        return effort;
    }

    // New decision. Costs are "metres of exposure": distance to cover, scaled by how close the zombies are.
    const double closeness = std::clamp(zombieRange / std::max(1.0, nearest), 0.0, 3.0);
    const double costFlee = EVADE_FLEE_COST_METERS * (1.0 + closeness);
    if (!recentSighting) return -1.0;   // Nothing seen lately: no reason to hide
    if (concealed(h.X, h.Y)) { h.Evasion = EVADE_HIDING; h.State = STATE_HIDING; h.EvadeTimer = HIDE_MAX_SECONDS; return 0.0; }   // Freeze: costs nothing

    // Cover-aware evasion: cells a zombie can see cost more (visibility cached per cell for this search).
    std::unordered_map<int, bool> visibleCache;
    const std::function<double(int)> coverCost = [&](int idx) {
        auto it = visibleCache.find(idx);
        bool visible;
        if (it != visibleCache.end()) visible = it->second;
        else {
            const int gs = m_CostGridSize;
            const double cx = (idx % gs + 0.5) * m_CostGridCell - m_Params.RadiusMeters, cy = (idx / gs + 0.5) * m_CostGridCell - m_Params.RadiusMeters;
            visible = !concealed(cx, cy);
            visibleCache.emplace(idx, visible);
        }
        return visible ? EVADE_VISIBLE_CELL_COST : 1.0;
    };
    auto planTo = [&](double tx, double ty, std::vector<SimPoint>& route, double& cost) {
        int ex = 0;
        const bool ok = GridPath(h.X, h.Y, tx, ty, 4000, route, cost, ex, &coverCost, EVADE_SEARCH_METERS);
        return ok;
    };

    // Option: a concealed spot nearby that isn't closer to the zombies.
    double bestCost = costFlee;
    int choice = EVADE_NONE;
    double bestX = 0, bestY = 0;
    const double here = nearestZombie(h.X, h.Y);
    for (double r : { 10.0, 20.0, EVADE_SEARCH_METERS }) {
        for (int a = 0; a < 16; ++a) {
            const double ang = a * PI / 8.0, x = h.X + std::cos(ang) * r, y = h.Y + std::sin(ang) * r;
            const int gi = GetGridIdx(x, y);
            if (gi < 0 || m_CostGrid.empty() || CellCost(gi, -1, -1) < 0) continue;
            if (nearestZombie(x, y) < here - 2.0 || !concealed(x, y)) continue;
            const double c = r * (1.0 + 2.0 * closeness);
            if (c < bestCost) { bestCost = c; choice = EVADE_TO_COVER; bestX = x; bestY = y; }
        }
        if (choice == EVADE_TO_COVER) break;   // Nearest ring with a hiding place wins
    }
    // Option: the door of a standing building nearby, not towards the zombies.
    {
        const double step = m_CostGridCell;
        const int rings = (int)(EVADE_BUILDING_METERS / step);
        int bestB = -1; double bestD = 1e300;
        for (int ry = -rings; ry <= rings; ++ry)
            for (int rx = -rings; rx <= rings; ++rx) {
                const int gi = GetGridIdx(h.X + rx * step, h.Y + ry * step);
                if (gi < 0) continue;
                const int b = WorldGrid[gi].BuildingRefID;
                if (b < 0 || b == myBuilding || m_Buildings[b].IsDestroyed || m_Buildings[b].type == OUTBUILDING) continue;
                const AccessResult acc = AccessFor(h, b);
                if (acc == ACCESS_NO || (acc == ACCESS_BREAK_IN && nearest <= BREAK_IN_SAFE_METERS)) continue;
                const double extra = acc == ACCESS_BREAK_IN ? BREAK_IN_COST_METERS : 0.0;   // Forcing a door: last resort
                const double d = FastHypot(m_Buildings[b].DoorX - h.X, m_Buildings[b].DoorY - h.Y) + extra;
                if (d < bestD && nearestZombie(m_Buildings[b].DoorX, m_Buildings[b].DoorY) >= here - 5.0) { bestD = d; bestB = b; }
            }
        if (bestB >= 0) {
            const double c = bestD * (1.0 + 2.0 * closeness) * EVADE_BUILDING_PREFERENCE;
            if (c < bestCost) { bestCost = c; choice = EVADE_TO_BUILDING; bestX = m_Buildings[bestB].DoorX; bestY = m_Buildings[bestB].DoorY; h.ShelterTarget = bestB; }
        }
    }
    if (choice == EVADE_NONE) { h.EvadeTimer = EVADE_REDECIDE_SECONDS; return -1.0; }   // Running is cheapest
    std::vector<SimPoint> route;
    double c;
    if (!planTo(bestX, bestY, route, c)) { h.EvadeTimer = EVADE_REDECIDE_SECONDS; return -1.0; }
    h.Evasion = (unsigned char)choice;
    h.EvadeRoute = std::move(route);
    h.EvadeIndex = 0;
    h.State = STATE_HIDING;
    return 0.0;
}
