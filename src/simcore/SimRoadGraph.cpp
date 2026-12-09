#include "SimRoadGraph.h"
#include <algorithm>
#include <cmath>
#include <queue>

namespace {
    const double kNodeCellMeters = 200.0;
    const double kHeuristicWeight = 1.3;   // > 1: much faster search, routes at most ~30% longer than optimal

    long long PointKey(const SimPoint& p) {
        long long x = (long long)std::llround(p.x), y = (long long)std::llround(p.y);
        return ((x & 0xFFFFFFFLL) << 28) | (y & 0xFFFFFFFLL);
    }
    float RoadPenalty(RoadType t) { return t == INTERSTATE ? 1.5f : t == PATH ? (float)ROUTE_COST_PATH : 1.0f; }   // Interstates are slow going; paths a little rougher than streets
}

long long SimRoadGraph::CellKey(double x, double y) {
    long long cx = (long long)std::floor(x / kNodeCellMeters), cy = (long long)std::floor(y / kNodeCellMeters);
    return ((cx & 0x1FFFFF) << 21) | (cy & 0x1FFFFF);
}

void SimRoadGraph::Clear() {
    m_NodeX.clear(); m_NodeY.clear(); m_AdjStart.clear(); m_Edges.clear(); m_Geometry.clear(); m_NodeCells.clear();
}

void SimRoadGraph::Build(const std::vector<SimRoad>& roads, const std::function<double(double, double)>& elevationAt, double climbCost) {
    Clear();

    // 1. How many road ends/passes use each (1 m-snapped) vertex: anything but a simple pass-through is a node.
    std::unordered_map<long long, int> uses;
    uses.reserve(roads.size() * 8);
    for (const SimRoad& r : roads) {
        const auto& g = r.geometry;
        if (g.size() < 2) continue;
        for (size_t i = 0; i < g.size(); ++i) uses[PointKey(g[i])] += (i == 0 || i + 1 == g.size()) ? 1 : 2;
    }
    std::unordered_map<long long, int> nodeOf;
    auto nodeFor = [&](const SimPoint& p) {
        long long k = PointKey(p);
        auto it = nodeOf.find(k);
        if (it != nodeOf.end()) return it->second;
        int id = (int)m_NodeX.size();
        m_NodeX.push_back(p.x); m_NodeY.push_back(p.y);
        nodeOf.emplace(k, id);
        return id;
    };

    // 2. Split every road at its nodes into edges (stored once, expanded to both directions below);
    //    each edge keeps the road's interior points between its two nodes.
    struct RawEdge { int A, B; float Cost, Length; int GeomStart, GeomCount; };
    std::vector<RawEdge> raw;
    raw.reserve(roads.size() * 3);
    for (const SimRoad& r : roads) {
        const auto& g = r.geometry;
        if (g.size() < 2) continue;
        int from = nodeFor(g[0]);
        double length = 0.0, climb = 0.0;
        double prevZ = elevationAt ? elevationAt(g[0].x, g[0].y) : 0.0;
        int interiorStart = (int)m_Geometry.size();
        for (size_t i = 1; i < g.size(); ++i) {
            length += FastHypot(g[i].x - g[i - 1].x, g[i].y - g[i - 1].y);
            if (elevationAt) { const double z = elevationAt(g[i].x, g[i].y); climb += std::abs(z - prevZ); prevZ = z; }
            const bool isNode = (i + 1 == g.size()) || uses[PointKey(g[i])] != 2;
            if (!isNode) { m_Geometry.push_back(g[i]); continue; }
            const int to = nodeFor(g[i]);
            const int interiorCount = (int)m_Geometry.size() - interiorStart;
            if (to != from && length > 0.0)
                raw.push_back({ from, to, (float)((length + climb * climbCost) * RoadPenalty(r.type)), (float)length, interiorStart, interiorCount });
            from = to;
            length = 0.0; climb = 0.0;
            interiorStart = (int)m_Geometry.size();
        }
    }

    // 3. Adjacency (CSR), both directions.
    const int n = (int)m_NodeX.size();
    std::vector<int> degree(n + 1, 0);
    for (const RawEdge& e : raw) { degree[e.A]++; degree[e.B]++; }
    m_AdjStart.assign(n + 1, 0);
    for (int i = 0; i < n; ++i) m_AdjStart[i + 1] = m_AdjStart[i] + degree[i];
    m_Edges.resize(m_AdjStart[n]);
    std::vector<int> fill(m_AdjStart.begin(), m_AdjStart.end() - 1);
    for (const RawEdge& e : raw) {
        m_Edges[fill[e.A]++] = { e.B, e.Cost, e.Length, e.GeomStart, e.GeomCount, false };
        m_Edges[fill[e.B]++] = { e.A, e.Cost, e.Length, e.GeomStart, e.GeomCount, true };
    }

    // 4. Spatial index of nodes that have at least one edge.
    for (int i = 0; i < n; ++i)
        if (m_AdjStart[i + 1] > m_AdjStart[i]) m_NodeCells[CellKey(m_NodeX[i], m_NodeY[i])].push_back(i);
}

int SimRoadGraph::NearestNode(double x, double y, double maxMeters) const {
    if (m_NodeX.empty()) return -1;
    const int reach = (int)std::ceil(maxMeters / kNodeCellMeters);
    const long long cx = (long long)std::floor(x / kNodeCellMeters), cy = (long long)std::floor(y / kNodeCellMeters);
    int best = -1; double bestD = maxMeters;
    for (long long dx = -reach; dx <= reach; ++dx)
        for (long long dy = -reach; dy <= reach; ++dy) {
            auto it = m_NodeCells.find((((cx + dx) & 0x1FFFFF) << 21) | ((cy + dy) & 0x1FFFFF));
            if (it == m_NodeCells.end()) continue;
            for (int node : it->second) {
                double d = FastHypot(m_NodeX[node] - x, m_NodeY[node] - y);
                if (d <= bestD) { bestD = d; best = node; }
            }
        }
    return best;
}

std::vector<int> SimRoadGraph::NearestNodes(double x, double y, double maxMeters, int k) const {
    std::vector<std::pair<double, int>> found;
    if (m_NodeX.empty()) return {};
    const int reach = (int)std::ceil(maxMeters / kNodeCellMeters);
    const long long cx = (long long)std::floor(x / kNodeCellMeters), cy = (long long)std::floor(y / kNodeCellMeters);
    for (long long dx = -reach; dx <= reach; ++dx)
        for (long long dy = -reach; dy <= reach; ++dy) {
            auto it = m_NodeCells.find((((cx + dx) & 0x1FFFFF) << 21) | ((cy + dy) & 0x1FFFFF));
            if (it == m_NodeCells.end()) continue;
            for (int node : it->second) {
                const double d = FastHypot(m_NodeX[node] - x, m_NodeY[node] - y);
                if (d <= maxMeters) found.push_back({ d, node });
            }
        }
    std::sort(found.begin(), found.end());
    std::vector<int> out;
    for (int i = 0; i < (int)found.size() && i < k; ++i) out.push_back(found[i].second);
    return out;
}

bool SimRoadGraph::FindPath(int from, int to, std::vector<SimPoint>& points, double& lengthMeters, int maxExpansions,
                            double* costOut, int* expansionsOut, const std::function<double(int)>* nodeFactor) const {
    points.clear();
    lengthMeters = 0.0;
    if (costOut) *costOut = 0.0;
    if (expansionsOut) *expansionsOut = 0;
    const int n = (int)m_NodeX.size();
    if (from < 0 || to < 0 || from >= n || to >= n) return false;
    if (from == to) { points.push_back({ m_NodeX[to], m_NodeY[to] }); return true; }

    // Per-thread scratch, reset lazily with a generation stamp.
    thread_local std::vector<float> g;
    thread_local std::vector<int> cameFromEdge;
    thread_local std::vector<unsigned> stamp;
    thread_local unsigned generation = 0;
    if ((int)g.size() != n) { g.assign(n, 0.0f); cameFromEdge.assign(n, -1); stamp.assign(n, 0u); generation = 0; }
    if (++generation == 0) { std::fill(stamp.begin(), stamp.end(), 0u); generation = 1; }

    const double tx = m_NodeX[to], ty = m_NodeY[to];
    auto h = [&](int node) { return (float)(kHeuristicWeight * FastHypot(m_NodeX[node] - tx, m_NodeY[node] - ty)); };
    typedef std::pair<float, int> QItem;
    std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> open;
    stamp[from] = generation; g[from] = 0.0f; cameFromEdge[from] = -1;
    open.push({ h(from), from });

    int expansions = 0;
    bool found = false;
    while (!open.empty()) {
        const QItem top = open.top(); open.pop();
        const int u = top.second;
        if (top.first > g[u] + h(u) + 1e-3f) continue;   // Stale entry
        if (u == to) { found = true; break; }
        if (++expansions > maxExpansions) break;
        for (int e = m_AdjStart[u]; e < m_AdjStart[u + 1]; ++e) {
            const Edge& edge = m_Edges[e];
            const int v = edge.To;
            const float cand = g[u] + (nodeFactor ? (float)(edge.Cost * (*nodeFactor)(v)) : edge.Cost);
            if (stamp[v] != generation || cand < g[v]) {
                stamp[v] = generation; g[v] = cand; cameFromEdge[v] = e;
                open.push({ cand + h(v), v });
            }
        }
    }
    if (expansionsOut) *expansionsOut = expansions;
    if (!found) return false;
    if (costOut) *costOut = g[to];

    // Walk back from the goal, emitting each edge's points in travel order (reversed at the end).
    std::vector<SimPoint>& out = points;
    out.push_back({ tx, ty });
    for (int v = to; v != from; ) {
        const int e = cameFromEdge[v];
        const Edge& edge = m_Edges[e];
        // Find the node we came from: the edge is stored on the predecessor's adjacency list.
        int u = (int)(std::upper_bound(m_AdjStart.begin(), m_AdjStart.end(), e) - m_AdjStart.begin()) - 1;
        lengthMeters += edge.Length;
        // Interior points run A->B in storage; travel u->v. Emit them in reverse travel order.
        if (!edge.Reversed) for (int k = edge.GeomCount - 1; k >= 0; --k) out.push_back(m_Geometry[edge.GeomStart + k]);
        else for (int k = 0; k < edge.GeomCount; ++k) out.push_back(m_Geometry[edge.GeomStart + k]);
        out.push_back({ m_NodeX[u], m_NodeY[u] });
        v = u;
    }
    std::reverse(out.begin(), out.end());
    Simplify(out, 4.0);
    return true;
}

// Douglas-Peucker: drop points within toleranceMeters of the simplified line (routes are kept per person).
void SimRoadGraph::Simplify(std::vector<SimPoint>& pts, double toleranceMeters) {
    if (pts.size() < 3) return;
    std::vector<char> keep(pts.size(), 0);
    keep.front() = keep.back() = 1;
    std::vector<std::pair<size_t, size_t>> stack;
    stack.push_back({ 0, pts.size() - 1 });
    while (!stack.empty()) {
        auto seg = stack.back(); stack.pop_back();
        const SimPoint& a = pts[seg.first]; const SimPoint& b = pts[seg.second];
        const double dx = b.x - a.x, dy = b.y - a.y, len = FastHypot(dx, dy);
        double worst = -1.0; size_t worstIdx = 0;
        for (size_t i = seg.first + 1; i < seg.second; ++i) {
            double d = (len > 1e-9) ? std::abs(dy * (pts[i].x - a.x) - dx * (pts[i].y - a.y)) / len
                                    : FastHypot(pts[i].x - a.x, pts[i].y - a.y);
            if (d > worst) { worst = d; worstIdx = i; }
        }
        if (worst > toleranceMeters) {
            keep[worstIdx] = 1;
            stack.push_back({ seg.first, worstIdx });
            stack.push_back({ worstIdx, seg.second });
        }
    }
    size_t w = 0;
    for (size_t i = 0; i < pts.size(); ++i) if (keep[i]) pts[w++] = pts[i];
    pts.resize(w);
}
