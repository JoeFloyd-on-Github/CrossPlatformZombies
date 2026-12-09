#include "SimulationEngine.h"

#include <algorithm>
#include <cmath>

// --- CROWD DYNAMICS ---
// - Bodies don't overlap: after each tick's movement, people (outdoors) and zombies closer than their minimum
//   separation are pushed apart, half each, never into buildings or water.
// - Wandering zombies spread out like a diffusing gas: a correlated random walk plus a gentle push away from
//   zombies nearby.
// - Families and groups move together: travelling home, the one in front waits and the one behind catches up;
//   fleeing, they steer back towards each other and run at the slowest one's pace.

template <class Fn>
void SimulationEngine::ForEachCompanion(const Human& h, int self, double maxMeters, Fn&& fn) const {
    auto visit = [&](int j) {
        if (j == self || j < 0 || j >= (int)m_Brief.size()) return;
        const HumanBrief& o = m_Brief[j];
        if (!(o.Flags & HB_ACTIVE)) return;
        const double d = FastHypot(o.X - h.X, o.Y - h.Y);
        if (d <= maxMeters) fn(j, o, d);
    };
    if (h.FamilyID >= 0 && h.FamilyID < (int)m_Families.size())
        for (int j : m_Families[h.FamilyID].Members) visit(j);
    // Strongest group, if loyal enough to look out for its members (family members are skipped: already visited).
    int top = -1; double best = 0;
    for (int g = 0; g < h.NumGroups; ++g) if (h.Groups[g].Allegiance > best) { best = h.Groups[g].Allegiance; top = h.Groups[g].GroupID; }
    if (top >= 0 && top < (int)m_Groups.size() && m_Groups[top].Active && best >= PROTECT_MIN_ALLEGIANCE)
        for (int j : m_Groups[top].Members) if (j >= 0 && j < (int)m_Brief.size() && (m_Brief[j].FamilyID != h.FamilyID || h.FamilyID < 0)) visit(j);
}

double SimulationEngine::CompanionPace(const Human& h, int self, double gx, double gy, double walk) {
    if (!m_Params.UseCrowdDynamics) return walk;
    // Companions heading the same way (home or to the shelter) nearby.
    double cx = 0, cy = 0, slowest = 1e9;
    int n = 0;
    ForEachCompanion(h, self, TRAVEL_COMPANION_METERS, [&](int, const HumanBrief& o, double) {
        if (o.Goal != GOAL_GO_HOME && o.Goal != GOAL_GO_SHELTER && o.Goal != GOAL_FOLLOW) return;
        cx += o.X; cy += o.Y; slowest = std::min(slowest, (double)o.SpeedFactor); ++n;
    });
    if (n == 0) return walk;
    ++m_TogetherThisStep;
    cx /= n; cy /= n;
    // Where am I relative to the companions, along the way to the goal?
    const double gl = FastHypot(gx - h.X, gy - h.Y);
    if (gl < 1e-6) return walk;
    const double ahead = ((h.X - cx) * (gx - h.X) + (h.Y - cy) * (gy - h.Y)) / gl;
    const double mine = std::max(0.05, HumanSpeedFactor(h));
    const double together = walk * std::min(1.0, slowest / mine);      // The group's pace
    if (ahead > TRAVEL_LEAD_METERS) return 0.0;                         // Wait for them
    if (ahead < -TRAVEL_LEAD_METERS) return walk * TRAVEL_CATCH_UP;     // Catch up
    return together;
}

void SimulationEngine::FleeTogether(const Human& h, int self, double& dirX, double& dirY, double& dist, double sprint) {
    if (!m_Params.UseCrowdDynamics) return;
    double cx = 0, cy = 0, slowest = 1e9;
    int n = 0;
    ForEachCompanion(h, self, FLEE_COMPANION_METERS, [&](int, const HumanBrief& o, double) {
        cx += o.X; cy += o.Y; slowest = std::min(slowest, (double)o.SpeedFactor); ++n;
    });
    if (n == 0) return;
    ++m_TogetherThisStep;
    cx /= n; cy /= n;
    if (m_Params.UseKinAlignment) {
        // Head the way the others are running (adults count double), so the family doesn't scatter.
        double ax = 0, ay = 0;
        ForEachCompanion(h, self, FLEE_COMPANION_METERS, [&](int, const HumanBrief& o, double) {
            if (!(o.Flags & HB_MOVING)) return;
            const double w = (o.Flags & HB_LEADS) ? 2.0 : 1.0;
            ax += w * o.DirX; ay += w * o.DirY;
        });
        const double al = FastHypot(ax, ay);
        if (al > 1e-9) {
            const double bx = dirX + KIN_ALIGN_WEIGHT * ax / al, by = dirY + KIN_ALIGN_WEIGHT * ay / al, bl = FastHypot(bx, by);
            if (bl > 1e-9) { dirX = bx / bl; dirY = by / bl; }
        }
    }
    // Run at the slowest companion's pace, and steer back towards the others when drifting apart.
    const double mine = std::max(0.05, HumanSpeedFactor(h));
    dist = std::min(dist, sprint / mine * slowest);
    const double gap = FastHypot(cx - h.X, cy - h.Y);
    if (gap > FLEE_REGROUP_METERS) {
        const double w = std::min(2.0, gap / FLEE_REGROUP_METERS - 1.0 + 0.5);
        const double bx = dirX + w * (cx - h.X) / gap, by = dirY + w * (cy - h.Y) / gap, bl = FastHypot(bx, by);
        if (bl > 1e-9) { dirX = bx / bl; dirY = by / bl; }
    }
}

void SimulationEngine::RebuildZombieFineGrid(const std::vector<int>* visZ) {
    m_ZombieFineGrid.Reset(ZOMBIE_SPREAD_METERS * 1.25);
    const int n = visZ ? (int)visZ->size() : (int)Zombies.size();
    for (int k = 0; k < n; ++k) {
        const int j = visZ ? (*visZ)[k] : k;
        const Zombie& z = Zombies[j];
        if (z.IsActive) m_ZombieFineGrid.Insert(j, z.PrevX, z.PrevY);
    }
    m_ZombieFineGrid.Finalize();
}

void SimulationEngine::ZombieWander(Zombie& z, int self, double distance, double dtSeconds, std::mt19937& rng) {
    // Keep a heading (RoadDirX/Y) and turn a little each step; zombies nearby push it away from them. Other
    // zombies are read at their start-of-tick positions (PrevX/PrevY), which don't change during this phase.
    double hx = z.RoadDirX, hy = z.RoadDirY, hl = FastHypot(hx, hy);
    std::uniform_real_distribution<double> ang(0.0, 2.0 * PI);
    double a = hl > 1e-9 ? std::atan2(hy, hx) : ang(rng);
    double turnSD = ZOMBIE_WANDER_TURN_SD;   // Per tick, whatever its length (original model)
    if (m_Params.UseZombieHeading) {
        // Random walk in angle at a rate per second; the habit of going straight fades after a purposeful move.
        const double habit = std::exp(-z.WanderSeconds / ZOMBIE_HEADING_PERSIST_SECONDS);   // 1 just after
        turnSD = std::sqrt(ZOMBIE_TURN_RATE * dtSeconds * (1.0 - (1.0 - ZOMBIE_TURN_FLOOR) * habit));
        z.WanderSeconds += dtSeconds;
    }
    if (turnSD > 0.0) a += std::normal_distribution<double>(0.0, turnSD)(rng);
    double dx = std::cos(a), dy = std::sin(a), rx = 0, ry = 0;
    if (m_Params.UseCrowdDynamics) m_ZombieFineGrid.ForEachNear(z.PrevX, z.PrevY, ZOMBIE_SPREAD_METERS, [&](int j) {
        if (j == self) return;
        const Zombie& o = Zombies[j];
        const double ox = z.PrevX - o.PrevX, oy = z.PrevY - o.PrevY, d = FastHypot(ox, oy);
        if (d >= ZOMBIE_SPREAD_METERS) return;
        const double w = 1.0 - d / ZOMBIE_SPREAD_METERS;
        if (d > 1e-6) { rx += w * ox / d; ry += w * oy / d; }
        else { rx += w * std::cos(self * 2.39996); ry += w * std::sin(self * 2.39996); }
    }, SimProfile::Q_ZOMBIE_SPREAD);
    dx += ZOMBIE_SPREAD_WEIGHT * rx; dy += ZOMBIE_SPREAD_WEIGHT * ry;
    const double l = FastHypot(dx, dy);
    if (l < 1e-9) return;
    dx /= l; dy /= l;
    z.RoadDirX = dx; z.RoadDirY = dy;
    const double x0 = z.X, y0 = z.Y;
    const double went = MoveWalled(z.X, z.Y, dx, dy, distance, -1, &z.WallBuilding, &z.Track, -1, -1, true, &z.Follow);
    if (z.WallBuilding >= 0) {
        // Bumped into a building: keep going the way it slid, or turn round in a corner.
        const double mx = z.X - x0, my = z.Y - y0, ml = FastHypot(mx, my);
        if (ml > 0.25 * went && ml > 1e-6) { z.RoadDirX = mx / ml; z.RoadDirY = my / ml; }
        else { z.RoadDirX = -dx; z.RoadDirY = -dy; }
    }
}

// Overlaps are checked only for bodies that moved this tick (movedH / movedZ: the tick's update lists, nullptr =
// everyone), against everyone outdoors in the persistent separation grids: a body that hasn't moved can't have
// walked into anyone, and anyone who walked into it is a mover and gets pushed off. Each tick level keeps its
// own clock, so every body is checked about every SEPARATION_INTERVAL_SECONDS of its own time.
void SimulationEngine::SeparateBodies(const std::vector<int>* movedH, const std::vector<int>* movedZ, double dtSeconds) {
    if (!m_Params.UseCrowdDynamics) return;
    const int level = dtSeconds <= FINE_STEP_SECONDS + 1e-9 ? 0 : (dtSeconds <= AWARE_STEP_SECONDS + 1e-9 ? 1 : 2);
    if ((m_SeparationClock[level] += dtSeconds) < SEPARATION_INTERVAL_SECONDS) return;
    m_SeparationClock[level] = 0.0;
    const int nH = (int)Humans.size();
    std::vector<int> ids;
    const int ch = movedH ? (int)movedH->size() : nH, cz = movedZ ? (int)movedZ->size() : (int)Zombies.size();
    ids.reserve(ch + cz);
    for (int k = 0; k < ch; ++k) {
        const int i = movedH ? (*movedH)[k] : k;
        if (m_SepHumans.CellOf(i) >= 0) ids.push_back(i);   // Outdoors, active, not infected (as of the last sync)
    }
    for (int k = 0; k < cz; ++k) {
        const int j = movedZ ? (*movedZ)[k] : k;
        if (j < (int)Zombies.size() && Zombies[j].IsActive) ids.push_back(nH + j);
    }
    if (ids.empty()) return;
    // Who is in this pass: a pair of movers each take half the overlap; a mover against someone who isn't
    // (and so won't move this pass) takes all of it.
    m_SepPassStamp.resize(nH + Zombies.size(), 0);
    const unsigned pass = ++m_SepPass;
    for (int id : ids) m_SepPassStamp[id] = pass;

    // Corrections from current positions (read only), then applied together.
    const double maxR = std::max({ SEPARATION_HUMAN_METERS, SEPARATION_ZOMBIE_METERS, SEPARATION_MIXED_METERS });
    std::vector<float> push(ids.size() * 2, 0.0f);
    std::vector<long> overlapsP(m_pWorkers ? m_pWorkers->Size() : 1u, 0);
    auto posOf = [&](int id, double& x, double& y) {
        if (id < nH) { x = Humans[id].X; y = Humans[id].Y; } else { x = Zombies[id - nH].X; y = Zombies[id - nH].Y; }
    };
    ParallelFor((int)ids.size(), [&](int b, int e, unsigned s) {
        for (int k = b; k < e; ++k) {
            const int id = ids[k];
            double x, y;
            posOf(id, x, y);
            double px = 0, py = 0;
            int handled = 0;
            auto consider = [&](int other) {
                if (other == id || handled >= SEPARATION_MAX_NEIGHBOURS) return;
                double ox, oy;
                posOf(other, ox, oy);
                const bool zA = id >= nH, zB = other >= nH;
                const double minD = zA && zB ? SEPARATION_ZOMBIE_METERS : (zA || zB ? SEPARATION_MIXED_METERS : SEPARATION_HUMAN_METERS);
                double dx = x - ox, dy = y - oy, d = FastHypot(dx, dy);
                if (d >= minD) return;
                if (zB ? !Zombies[other - nH].IsActive : (!Humans[other].IsActive || Humans[other].IsInfected)) return;
                if (id < other) overlapsP[s]++;
                ++handled;
                if (d < 1e-6) {   // Same spot: split along a direction fixed by the pair
                    const double a = (std::min(id, other) * 7919 + std::max(id, other)) * 2.39996;
                    dx = std::cos(a) * (id < other ? 1 : -1); dy = std::sin(a) * (id < other ? 1 : -1); d = 1.0;
                    px += dx * minD * 0.5; py += dy * minD * 0.5;
                    return;
                }
                const double share = (m_SepPassStamp[other] == pass ? 0.5 : 1.0) * (minD - d);   // Half each, or all if the other stays put
                px += dx / d * share; py += dy / d * share;
            };
            m_SepHumans.ForEachNear(x, y, maxR, consider, SimProfile::Q_SEPARATION);
            m_SepZombies.ForEachNear(x, y, maxR, [&](int j) { consider(nH + j); }, SimProfile::Q_SEPARATION);
            const double pl = FastHypot(px, py);
            if (pl > SEPARATION_MAX_PUSH_METERS) { px *= SEPARATION_MAX_PUSH_METERS / pl; py *= SEPARATION_MAX_PUSH_METERS / pl; }
            push[k * 2] = (float)px; push[k * 2 + 1] = (float)py;
        }
    });
    long overlaps = 0;
    for (long o : overlapsP) overlaps += o;
    m_OverlapsThisStep += overlaps;

    // Apply, but never into a building or water (a blocked cell on the cost grid).
    ParallelFor((int)ids.size(), [&](int b, int e, unsigned) {
        for (int k = b; k < e; ++k) {
            const double px = push[k * 2], py = push[k * 2 + 1];
            if (px == 0.0 && py == 0.0) continue;
            const int id = ids[k];
            double& x = id < nH ? Humans[id].X : Zombies[id - nH].X;
            double& y = id < nH ? Humans[id].Y : Zombies[id - nH].Y;
            const int to = GetGridIdx(x + px, y + py);
            if (SolidWalls()) {   // Not into another building's outline (anyone already in one may get out)
                const int own = id < nH ? Humans[id].InsideBuilding : -1;
                if (WallAt(x + px, y + py, own, WallAt(x, y, own, -1)) >= 0) continue;
            }
            if (to < 0 || m_CostGrid.empty() || CellCost(to, -1, -1) < 0) {
                const int from = GetGridIdx(x, y);
                if (to == from || to < 0) continue;   // Stay put rather than step into a wall or the water
                if (!m_CostGrid.empty() && from >= 0 && CellCost(from, -1, -1) >= 0) continue;
            }
            x += px; y += py;
            ClampToWorld(x, y);   // Never pushed off the map
        }
    });
    std::vector<int> movedHumans, movedZombies;
    for (size_t k = 0; k < ids.size(); ++k) {
        if (push[k * 2] == 0.0f && push[k * 2 + 1] == 0.0f) continue;
        if (ids[k] < nH) movedHumans.push_back(ids[k]); else movedZombies.push_back(ids[k] - nH);
    }
    SyncHumanGrids(&movedHumans);
    SyncZombieGrids(&movedZombies);
}

// Mean distance from each wandering zombie to its nearest wandering neighbour (diffusion check, for the stats).
void SimulationEngine::UpdateZombieSpacing() {
    std::vector<int> wanderers;
    for (int j = 0; j < (int)Zombies.size(); ++j) if (Zombies[j].IsActive && Zombies[j].State == Z_WANDERING) wanderers.push_back(j);
    if (wanderers.size() < 2) { m_Stats.ZombieSpacing = 0; return; }
    SimSpatialGrid g;
    g.Reset(100.0);
    for (int j : wanderers) g.Insert(j, Zombies[j].X, Zombies[j].Y);
    g.Finalize();
    double sum = 0; int n = 0;
    for (int j : wanderers) {
        double best = 1e300;
        for (double r = 100.0; r <= 3200.0 && best > r; r *= 2.0)
            g.ForEachNear(Zombies[j].X, Zombies[j].Y, r, [&](int o) {
                if (o == j || Zombies[o].State != Z_WANDERING) return;
                best = std::min(best, FastHypot(Zombies[o].X - Zombies[j].X, Zombies[o].Y - Zombies[j].Y));
            });
        if (best < 1e299) { sum += best; ++n; }
    }
    m_Stats.ZombieSpacing = n ? sum / n : 0;
}

long SimulationEngine::CountOverlaps() const {
    const int nH = (int)Humans.size();
    SimSpatialGrid g;
    g.Reset(4.0);
    for (int i = 0; i < nH; ++i) if (Humans[i].IsActive && !Humans[i].IsInfected && !IsInside(Humans[i])) g.Insert(i, Humans[i].X, Humans[i].Y);
    for (int j = 0; j < (int)Zombies.size(); ++j) if (Zombies[j].IsActive) g.Insert(nH + j, Zombies[j].X, Zombies[j].Y);
    g.Finalize();
    long n = 0;
    auto at = [&](int id, double& x, double& y) { if (id < nH) { x = Humans[id].X; y = Humans[id].Y; } else { x = Zombies[id - nH].X; y = Zombies[id - nH].Y; } };
    auto each = [&](int id) {
        double x, y; at(id, x, y);
        g.ForEachNear(x, y, SEPARATION_ZOMBIE_METERS, [&](int o) {
            if (o <= id) return;
            double ox, oy; at(o, ox, oy);
            const bool zA = id >= nH, zB = o >= nH;
            const double minD = zA && zB ? SEPARATION_ZOMBIE_METERS : (zA || zB ? SEPARATION_MIXED_METERS : SEPARATION_HUMAN_METERS);
            if (FastHypot(x - ox, y - oy) < minD * 0.9) ++n;   // 10% slack: pushes are capped per tick
        });
    };
    for (int i = 0; i < nH; ++i) if (Humans[i].IsActive && !Humans[i].IsInfected && !IsInside(Humans[i])) each(i);
    for (int j = 0; j < (int)Zombies.size(); ++j) if (Zombies[j].IsActive) each(nH + j);
    return n;
}
