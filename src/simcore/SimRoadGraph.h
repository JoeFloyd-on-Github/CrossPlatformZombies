#pragma once
#include <functional>
#include <unordered_map>
#include <vector>
#include "SimTypes.h"

// Walking network built from the road polylines: nodes are where roads meet or end (OSM ways connect
// through shared vertices; roads crossing without a shared vertex, e.g. bridges, stay unconnected),
// edges are the road stretches between them with their geometry. Read-only after Build(), so routes can
// be planned from the parallel update slices.
class SimRoadGraph
{
public:
    // elevationAt (optional): terrain height in metres at a point. When given, every metre climbed or
    // descended along an edge adds climbCost metres to its cost (the walking-effort slope model).
    void Build(const std::vector<SimRoad>& roads, const std::function<double(double, double)>& elevationAt = nullptr, double climbCost = 0.0);
    void Clear();
    bool Empty() const { return m_NodeX.empty(); }
    size_t NodeCount() const { return m_NodeX.size(); }

    // Nearest node within maxMeters of (x, y), or -1.
    int NearestNode(double x, double y, double maxMeters) const;

    // Shortest walking route between two nodes (weighted A*). On success fills `points` with the
    // route's polyline from `from` to `to` and `lengthMeters` with its length. Gives up (returns false)
    // if the nodes aren't connected or the search exceeds maxExpansions.
    // nodeFactor (optional, >= 1) multiplies the cost of each edge by a factor for the node it leads to.
    bool FindPath(int from, int to, std::vector<SimPoint>& points, double& lengthMeters, int maxExpansions,
                  double* costOut = nullptr, int* expansionsOut = nullptr,
                  const std::function<double(int)>* nodeFactor = nullptr) const;
    // Up to k nodes within maxMeters of (x, y), nearest first.
    std::vector<int> NearestNodes(double x, double y, double maxMeters, int k) const;
    SimPoint NodePos(int n) const { return { m_NodeX[n], m_NodeY[n] }; }

    static void Simplify(std::vector<SimPoint>& pts, double toleranceMeters);

    // Every edge leaving node n: fn(to, lengthMeters, polyline from n to `to` including both ends).
    template <class F> void ForEachEdge(int n, F&& fn) const {
        std::vector<SimPoint> pts;
        for (int e = m_AdjStart[n]; e < m_AdjStart[n + 1]; ++e) {
            const Edge& ed = m_Edges[e];
            pts.clear();
            pts.push_back({ m_NodeX[n], m_NodeY[n] });
            if (ed.Reversed) for (int k = ed.GeomCount - 1; k >= 0; --k) pts.push_back(m_Geometry[ed.GeomStart + k]);
            else for (int k = 0; k < ed.GeomCount; ++k) pts.push_back(m_Geometry[ed.GeomStart + k]);
            pts.push_back({ m_NodeX[ed.To], m_NodeY[ed.To] });
            fn(ed.To, (double)ed.Length, (const std::vector<SimPoint>&)pts);
        }
    }

private:
    struct Edge {
        int To;
        float Cost;          // (Length + climb x climbCost) x road-type walking penalty
        float Length;
        int GeomStart;       // Interior points in m_Geometry
        int GeomCount;
        bool Reversed;       // Walk the interior points backwards
    };
    static long long CellKey(double x, double y);

    std::vector<double> m_NodeX, m_NodeY;
    std::vector<int> m_AdjStart;     // CSR: edges of node n are m_Edges[m_AdjStart[n] .. m_AdjStart[n+1])
    std::vector<Edge> m_Edges;
    std::vector<SimPoint> m_Geometry;
    std::unordered_map<long long, std::vector<int>> m_NodeCells;
};
