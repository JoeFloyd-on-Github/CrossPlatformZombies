#include "SimulationEngine.h"

#include <algorithm>
#include <cmath>
#include <queue>

// --- ROUTING ON A COST GRID WITH ROAD PREFERENCE ---
// The 10 m sim grid becomes a walking-cost grid: streets 1.0 per metre, paths 1.15, open ground ~1.4,
// woods/wetland/sand more (GetTerrainEffort), all times the slope factor; buildings and water blocked.
// A trip is planned in two levels: grid A* from the start to a good road node, the road graph between
// nodes, grid A* from a road node to the goal. Short trips also get a direct grid plan, and the cheaper
// of the two is walked. Stuck people re-plan locally around the obstacle.

namespace {
constexpr unsigned char kBlocked = 255;
constexpr double kCostScale = 20.0;   // Stored cost = multiplier x 20 (1.0 .. 12.7)
} // namespace

void SimulationEngine::BuildCostGrid() {
    const int gs = (int)std::sqrt((double)WorldGrid.size());
    m_CostGrid.assign(WorldGrid.size(), kBlocked);
    if (gs < 3) return;
    const double cell = 2.0 * m_Params.RadiusMeters / gs;

    // Which road cells carry only paths (footways, trails): sample every road segment.
    std::vector<unsigned char> roadKind(WorldGrid.size(), 0);   // 1 = path, 2 = street
    for (const SimRoad& r : m_Roads) {
        const unsigned char kind = r.type == PATH ? 1 : 2;
        for (size_t i = 0; i + 1 < r.geometry.size(); ++i) {
            const SimPoint& a = r.geometry[i]; const SimPoint& b = r.geometry[i + 1];
            const int n = std::max(1, (int)std::ceil(FastHypot(b.x - a.x, b.y - a.y) / (cell * 0.5)));
            for (int k = 0; k <= n; ++k) {
                const int gi = GetGridIdx(a.x + (b.x - a.x) * k / n, a.y + (b.y - a.y) * k / n);
                if (gi >= 0) roadKind[gi] = std::max(roadKind[gi], kind);
            }
        }
    }
    const bool slope = m_HasElevation && m_Params.UseElevation;
    for (int gy = 0; gy < gs; ++gy)
        for (int gx = 0; gx < gs; ++gx) {
            const int idx = gy * gs + gx;
            const GridNode& n = WorldGrid[idx];
            double c;
            if (n.IsRoad) c = roadKind[idx] == 1 ? ROUTE_COST_PATH : 1.0;   // Roads cross water on bridges
            else if (n.BuildingRefID >= 0 || n.IsWater || n.Terrain == WATER) continue;   // Blocked
            else c = GetTerrainEffort(idx);   // Includes slope already
            if (n.IsRoad && slope && gx > 0 && gy > 0 && gx < gs - 1 && gy < gs - 1) {
                const double dzdx = (WorldGrid[idx + 1].Elevation - WorldGrid[idx - 1].Elevation) / (2.0 * cell);
                const double dzdy = (WorldGrid[idx + gs].Elevation - WorldGrid[idx - gs].Elevation) / (2.0 * cell);
                c *= 1.0 + TERRAIN_EFFORT_PER_GRADE * FastHypot(dzdx, dzdy);
            }
            m_CostGrid[idx] = (unsigned char)std::clamp((int)std::lround(c * kCostScale), 1, 254);
        }
    m_CostGridSize = gs;
    m_CostGridCell = cell;
    InitSightMask();
    UpdateAmbientLight();
}

// Cost per metre of cell idx (< 0 = impassable). Destroyed buildings are rubble; the start and goal buildings
// can be crossed (people leave and enter through them).
double SimulationEngine::CellCost(int idx, int startBuilding, int goalBuilding) const {
    const unsigned char c = m_CostGrid[idx];
    if (c != kBlocked) return c / kCostScale;
    const int b = WorldGrid[idx].BuildingRefID;
    if (b >= 0) {
        if (b == startBuilding || b == goalBuilding) return ROUTE_COST_OWN_BUILDING;
        if (m_Buildings[b].IsDestroyed) return ROUTE_COST_RUBBLE;
    }
    return -1.0;
}

bool SimulationEngine::GridPath(double sx, double sy, double tx, double ty, int maxExpansions, std::vector<SimPoint>& out,
                                double& costOut, int& expansionsOut, const std::function<double(int)>* extraCost, double marginMeters) const {
    out.clear(); costOut = 0; expansionsOut = 0;
    const int gs = m_CostGridSize;
    if (gs < 3) return false;
    const double R = m_Params.RadiusMeters, cell = m_CostGridCell;
    auto toCell = [&](double v) { return std::clamp((int)((v + R) / cell), 0, gs - 1); };
    const int sxC = toCell(sx), syC = toCell(sy), txC = toCell(tx), tyC = toCell(ty);
    int startB = WorldGrid[syC * gs + sxC].BuildingRefID, goalB = WorldGrid[tyC * gs + txC].BuildingRefID;
    if (SolidWalls()) {
        // The buildings the trip really starts and ends in (by outline): a traveller standing beside a building, in
        // one of its 10 m cells, must go round it, not through it. The goal cell itself is always enterable.
        startB = WallAt(sx, sy, -1, -1);
        goalB = WallAt(tx, ty, -1, -1);
    }
    const int goalCell = tyC * gs + txC;

    // Search window: the start/goal box plus a margin, capped.
    const int margin = (int)(marginMeters / cell);
    int x0 = std::max(0, std::min(sxC, txC) - margin), x1 = std::min(gs - 1, std::max(sxC, txC) + margin);
    int y0 = std::max(0, std::min(syC, tyC) - margin), y1 = std::min(gs - 1, std::max(syC, tyC) + margin);
    if (x1 - x0 + 1 > ROUTE_GRID_MAX_WINDOW_CELLS || y1 - y0 + 1 > ROUTE_GRID_MAX_WINDOW_CELLS) return false;
    const int W = x1 - x0 + 1, H = y1 - y0 + 1;

    thread_local std::vector<float> g;
    thread_local std::vector<int> parent;
    thread_local std::vector<unsigned> stamp;
    thread_local unsigned generation = 0;
    if ((int)g.size() < W * H) { g.assign((size_t)W * H, 0.f); parent.assign((size_t)W * H, -1); stamp.assign((size_t)W * H, 0u); generation = 0; }
    if (++generation == 0) { std::fill(stamp.begin(), stamp.end(), 0u); generation = 1; }

    auto local = [&](int cx, int cy) { return (cy - y0) * W + (cx - x0); };
    auto heur = [&](int cx, int cy) {   // Octile distance at street cost, slightly inflated
        const int dx = std::abs(cx - txC), dy = std::abs(cy - tyC);
        return (float)(1.1 * cell * (std::max(dx, dy) + 0.41421356 * std::min(dx, dy)));
    };
    auto cost = [&](int idx) {
        double c = CellCost(idx, startB, goalB);
        if (c < 0 && idx == goalCell) c = ROUTE_COST_OWN_BUILDING;
        if (c >= 0 && extraCost) c *= (*extraCost)(idx);
        return c;
    };
    typedef std::pair<float, int> QItem;
    std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> open;
    const int s = local(sxC, syC), t = local(txC, tyC);
    stamp[s] = generation; g[s] = 0; parent[s] = -1;
    open.push({ heur(sxC, syC), s });
    static const int dxs[8] = { 1, -1, 0, 0, 1, 1, -1, -1 }, dys[8] = { 0, 0, 1, -1, 1, -1, 1, -1 };
    bool found = false;
    while (!open.empty()) {
        const QItem top = open.top(); open.pop();
        const int u = top.second, ux = u % W + x0, uy = u / W + y0;
        if (top.first > g[u] + heur(ux, uy) + 1e-3f) continue;
        if (u == t) { found = true; break; }
        if (++expansionsOut > maxExpansions) break;
        for (int k = 0; k < 8; ++k) {
            const int vx = ux + dxs[k], vy = uy + dys[k];
            if (vx < x0 || vx > x1 || vy < y0 || vy > y1) continue;
            const int gidx = vy * gs + vx;
            const double c = cost(gidx);
            if (c < 0) continue;
            if (k >= 4 && (cost(uy * gs + vx) < 0 || cost(vy * gs + ux) < 0)) continue;   // No corner cutting
            const int v = local(vx, vy);
            const float cand = g[u] + (float)(c * cell * (k >= 4 ? 1.41421356 : 1.0));
            if (stamp[v] != generation || cand < g[v]) {
                stamp[v] = generation; g[v] = cand; parent[v] = u;
                open.push({ cand + heur(vx, vy), v });
            }
        }
    }
    if (!found) return false;
    costOut = g[t];

    // Cells start -> goal, then string-pulled: keep a straight shortcut when every cell it crosses is
    // passable and it costs no more than the cells it replaces.
    std::vector<int> cells;
    for (int v = t; v >= 0; v = parent[v]) cells.push_back(v);
    std::reverse(cells.begin(), cells.end());
    auto centre = [&](int v) { return SimPoint{ (v % W + x0 + 0.5) * cell - R, (v / W + y0 + 0.5) * cell - R }; };
    auto lineCost = [&](const SimPoint& a, const SimPoint& b) {
        const double len = FastHypot(b.x - a.x, b.y - a.y);
        const int n = std::max(1, (int)std::ceil(len / (cell * 0.5)));
        double sum = 0;
        for (int k = 0; k < n; ++k) {
            const double f = (k + 0.5) / n;
            const int cx = toCell(a.x + (b.x - a.x) * f), cy = toCell(a.y + (b.y - a.y) * f);
            const double c = cost(cy * gs + cx);
            if (c < 0) return -1.0;
            sum += c * len / n;
        }
        return sum;
    };
    // With solid walls a shortcut must also stay clear of the real outlines (the 10 m cells only approximate them),
    // apart from the buildings the trip starts and ends in.
    const bool walls = SolidWalls();
    const int startWall = walls ? startB : -1, goalWall = walls ? goalB : -1;
    auto clearOfWalls = [&](const SimPoint& a, const SimPoint& b) {
        if (!walls) return true;
        const double len = FastHypot(b.x - a.x, b.y - a.y);
        const int n = std::max(1, (int)std::ceil(len / WALL_PROBE_METERS));
        for (int k = 1; k < n; ++k)
            if (WallAt(a.x + (b.x - a.x) * k / n, a.y + (b.y - a.y) * k / n, startWall, goalWall) >= 0) return false;
        return true;
    };
    out.push_back({ sx, sy });
    size_t anchor = 0;
    SimPoint anchorPt{ sx, sy };
    while (anchor + 1 < cells.size()) {
        size_t best = anchor + 1;
        for (size_t j = anchor + 2; j < cells.size(); ++j) {
            const double lc = lineCost(anchorPt, centre(cells[j]));
            if (lc < 0 || lc > (g[cells[j]] - g[cells[anchor]]) * 1.02 + cell * 0.5) break;
            if (!clearOfWalls(anchorPt, centre(cells[j]))) break;
            best = j;
        }
        anchor = best;
        anchorPt = centre(cells[anchor]);
        if (anchor + 1 < cells.size()) out.push_back(anchorPt);
    }
    out.push_back({ tx, ty });
    return true;
}

// Plans h's trip to (gx, gy) into h.Route. Returns false when no plan was made: either the search budget for
// this step is used up (deferred = true; try again shortly) or nothing connects (deferred = false).
bool SimulationEngine::PlanTrip(Human& h, double gx, double gy, bool& deferred) {
    deferred = false;
    if (m_PlanBudget.load(std::memory_order_relaxed) <= 0) { deferred = true; return false; }
    long long used = 0;
    const double d = FastHypot(gx - h.X, gy - h.Y);

    // A moan or gunshot heard recently (UseHearingAvoidance): routes keep clear of it, unless the trip ends there.
    std::function<double(int)> gridAvoid, nodeAvoid;
    const std::function<double(int)>* pGrid = nullptr;
    const std::function<double(int)>* pNode = nullptr;
    if (m_Params.UseHearingAvoidance) {
        const double age = SimSeconds() - h.HeardSeconds;
        const double hx = h.HeardX, hy = h.HeardY;
        if (age < HEARD_MEMORY_SECONDS && FastHypot(gx - hx, gy - hy) > HEARD_AVOID_METERS) {
            const double k = HEARD_ROUTE_COST * (1.0 - age / HEARD_MEMORY_SECONDS), invR = 1.0 / HEARD_AVOID_METERS;
            auto pen = [hx, hy, k, invR](double x, double y) {
                const double t = 1.0 - FastHypot(x - hx, y - hy) * invR;
                return t > 0.0 ? 1.0 + k * t * t : 1.0;
            };
            const int gs = m_CostGridSize;
            const double cell = m_CostGridCell, R = m_Params.RadiusMeters;
            gridAvoid = [pen, gs, cell, R](int idx) { return pen((idx % gs + 0.5) * cell - R, (idx / gs + 0.5) * cell - R); };
            nodeAvoid = [pen, this](int node) { const SimPoint p = m_RoadGraph.NodePos(node); return pen(p.x, p.y); };
            pGrid = &gridAvoid; pNode = &nodeAvoid;
        }
    }

    // Option 1: straight over the grid (short trips only).
    std::vector<SimPoint> direct;
    double directCost = 1e300;
    if (d <= ROUTE_GRID_DIRECT_MAX_METERS) {
        double c; int ex;
        if (GridPath(h.X, h.Y, gx, gy, ROUTE_GRID_MAX_EXPANSIONS, direct, c, ex, pGrid)) directCost = c;
        used += ex;
    }

    // Option 2: grid to a road node, the road graph, grid from a road node.
    std::vector<SimPoint> viaRoads;
    double roadCost = 1e300;
    if (!m_RoadGraph.Empty() && d > DIRECT_APPROACH_METERS) {
        const auto starts = m_RoadGraph.NearestNodes(h.X, h.Y, ROUTE_SNAP_METERS, ROUTE_ACCESS_CANDIDATES);
        const auto ends = m_RoadGraph.NearestNodes(gx, gy, ROUTE_SNAP_METERS, ROUTE_ACCESS_CANDIDATES);
        if (!starts.empty() && !ends.empty()) {
            // Good access nodes: close to us, and not leading away from the goal.
            auto pick = [&](const std::vector<int>& nodes, double ax, double ay, double bx, double by) {
                int best = nodes[0]; double bestScore = 1e300;
                for (int n : nodes) {
                    const SimPoint p = m_RoadGraph.NodePos(n);
                    const double score = 1.3 * FastHypot(p.x - ax, p.y - ay) + FastHypot(bx - p.x, by - p.y);
                    if (score < bestScore) { bestScore = score; best = n; }
                }
                return best;
            };
            const int a = pick(starts, h.X, h.Y, gx, gy), b = pick(ends, gx, gy, h.X, h.Y);
            const SimPoint pa = m_RoadGraph.NodePos(a), pb = m_RoadGraph.NodePos(b);
            std::vector<SimPoint> access, road, egress;
            double ca, cr = 0, ce, len; int ex1 = 0, ex2 = 0, ex3 = 0;
            const bool okA = GridPath(h.X, h.Y, pa.x, pa.y, ROUTE_GRID_MAX_EXPANSIONS, access, ca, ex1, pGrid);
            const bool okR = okA && (a == b ? (road = { pa }, true) : m_RoadGraph.FindPath(a, b, road, len, ROUTE_MAX_EXPANSIONS, &cr, &ex2, pNode));
            const bool okE = okR && GridPath(pb.x, pb.y, gx, gy, ROUTE_GRID_MAX_EXPANSIONS, egress, ce, ex3, pGrid);
            used += ex1 + ex2 + ex3;
            if (okE) {
                roadCost = ca + cr + ce;
                viaRoads = std::move(access);
                viaRoads.insert(viaRoads.end(), road.begin(), road.end());
                viaRoads.insert(viaRoads.end(), egress.begin(), egress.end());
            }
        }
    }
    m_PlanBudget.fetch_sub(used, std::memory_order_relaxed);
    ++m_PlansThisStep;
    if (directCost >= 1e299 && roadCost >= 1e299) return false;

    h.Route = roadCost <= directCost ? std::move(viaRoads) : std::move(direct);
    h.RouteIndex = 0;
    h.RouteGoalX = gx; h.RouteGoalY = gy;
    double length = 0;
    for (size_t i = 1; i < h.Route.size(); ++i) length += FastHypot(h.Route[i].x - h.Route[i - 1].x, h.Route[i].y - h.Route[i - 1].y);
    if (d > 50.0) { m_DetourSumMilli += (long long)(1000.0 * length / d); ++m_DetourCount; }
    return true;
}

// Stuck: plan around the obstacle to a point ROUTE_LOCAL_REPLAN_METERS further along the route (or the goal).
bool SimulationEngine::ReplanLocally(Human& h, double gx, double gy) {
    if (m_PlanBudget.load(std::memory_order_relaxed) <= 0) return false;
    int target = (int)h.Route.size() - 1;
    double acc = 0;
    SimPoint prev{ h.X, h.Y };
    for (int i = h.RouteIndex; i < (int)h.Route.size(); ++i) {
        acc += FastHypot(h.Route[i].x - prev.x, h.Route[i].y - prev.y);
        prev = h.Route[i];
        if (acc >= ROUTE_LOCAL_REPLAN_METERS) { target = i; break; }
    }
    const SimPoint aim = target >= 0 && target < (int)h.Route.size() ? h.Route[target] : SimPoint{ gx, gy };
    std::vector<SimPoint> detour;
    double c; int ex;
    const bool ok = GridPath(h.X, h.Y, aim.x, aim.y, ROUTE_GRID_MAX_EXPANSIONS, detour, c, ex);
    m_PlanBudget.fetch_sub(ex, std::memory_order_relaxed);
    ++m_ReplansThisStep;
    if (!ok) return false;
    std::vector<SimPoint> rest(target >= 0 && target + 1 < (int)h.Route.size() ? h.Route.begin() + target + 1 : h.Route.end(), h.Route.end());
    h.Route = std::move(detour);
    h.Route.insert(h.Route.end(), rest.begin(), rest.end());
    h.RouteIndex = 0;
    return true;
}
