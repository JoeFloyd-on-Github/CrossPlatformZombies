// Spatial index benchmark on the simulation's own workload shapes (no data needed):
//   - N people, half spread over a 16 km square, half in crowds (homes, schools, shops);
//   - N/200 zombies spread out;
//   - per tick, 10 % of entities move a few metres, then every mover makes a query.
// Compares, per structure: update cost, radius queries (all within R), and k-nearest queries.
//   Grid   : SimOccupancyGrid (fixed cells, linked lists, two-level nearest-first search)
//   KdTree : static k-d tree rebuilt from scratch each tick (nth_element build, O(n log n))
//   Quad   : bucket PR quadtree, updated incrementally (remove + insert per mover), leaf capacity 16
// Run: build/tests/spatial_bench [N]
#include "SimOccupancyGrid.h"
#include "SimSpatialGrid.h"
#include "SimLinearQuadtree.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <vector>

struct P { float X, Y; };

// ---- k-d tree (implicit, rebuilt) ----
class KdTree {
public:
    void Build(const std::vector<P>& pts)
    {
        m_P = &pts;
        m_Idx.resize(pts.size());
        for (size_t i = 0; i < pts.size(); ++i) m_Idx[i] = (int)i;
        BuildRec(0, (int)m_Idx.size(), 0);
    }
    template <class Fn> void Radius(float x, float y, float r, Fn&& fn) const { RadiusRec(0, (int)m_Idx.size(), 0, x, y, r, fn); }
    // k nearest within maxR: results in a max-heap of (d, i)
    void Nearest(float x, float y, float maxR, int k, std::vector<std::pair<float, int>>& heap) const
    {
        heap.clear();
        float bound = maxR;
        NearestRec(0, (int)m_Idx.size(), 0, x, y, k, bound, heap);
    }
private:
    void BuildRec(int lo, int hi, int depth)
    {
        if (hi - lo <= 8) return;
        const int mid = (lo + hi) / 2;
        const auto& p = *m_P;
        std::nth_element(m_Idx.begin() + lo, m_Idx.begin() + mid, m_Idx.begin() + hi,
            [&](int a, int b) { return depth & 1 ? p[a].Y < p[b].Y : p[a].X < p[b].X; });
        BuildRec(lo, mid, depth + 1); BuildRec(mid + 1, hi, depth + 1);
    }
    template <class Fn> void RadiusRec(int lo, int hi, int depth, float x, float y, float r, Fn& fn) const
    {
        const auto& p = *m_P;
        if (hi - lo <= 8) {
            for (int k = lo; k < hi; ++k) { const P& q = p[m_Idx[k]]; if ((q.X - x) * (q.X - x) + (q.Y - y) * (q.Y - y) <= r * r) fn(m_Idx[k]); }
            return;
        }
        const int mid = (lo + hi) / 2;
        const P& m = p[m_Idx[mid]];
        if ((m.X - x) * (m.X - x) + (m.Y - y) * (m.Y - y) <= r * r) fn(m_Idx[mid]);
        const float split = depth & 1 ? m.Y : m.X, v = depth & 1 ? y : x;
        if (v - r <= split) RadiusRec(lo, mid, depth + 1, x, y, r, fn);
        if (v + r >= split) RadiusRec(mid + 1, hi, depth + 1, x, y, r, fn);
    }
    void Offer(int i, float d, int k, float& bound, std::vector<std::pair<float, int>>& heap) const
    {
        if (d > bound) return;
        if ((int)heap.size() < k) { heap.push_back({ d, i }); std::push_heap(heap.begin(), heap.end()); }
        else { std::pop_heap(heap.begin(), heap.end()); heap.back() = { d, i }; std::push_heap(heap.begin(), heap.end()); }
        if ((int)heap.size() == k) bound = heap.front().first;
    }
    void NearestRec(int lo, int hi, int depth, float x, float y, int k, float& bound, std::vector<std::pair<float, int>>& heap) const
    {
        const auto& p = *m_P;
        if (hi - lo <= 8) {
            for (int j = lo; j < hi; ++j) { const P& q = p[m_Idx[j]]; Offer(m_Idx[j], std::sqrt((q.X - x) * (q.X - x) + (q.Y - y) * (q.Y - y)), k, bound, heap); }
            return;
        }
        const int mid = (lo + hi) / 2;
        const P& m = p[m_Idx[mid]];
        Offer(m_Idx[mid], std::sqrt((m.X - x) * (m.X - x) + (m.Y - y) * (m.Y - y)), k, bound, heap);
        const float split = depth & 1 ? m.Y : m.X, v = depth & 1 ? y : x;
        const bool left = v < split;
        if (left) NearestRec(lo, mid, depth + 1, x, y, k, bound, heap); else NearestRec(mid + 1, hi, depth + 1, x, y, k, bound, heap);
        if (std::abs(v - split) <= bound) { if (left) NearestRec(mid + 1, hi, depth + 1, x, y, k, bound, heap); else NearestRec(lo, mid, depth + 1, x, y, k, bound, heap); }
    }
    const std::vector<P>* m_P = nullptr;
    std::vector<int> m_Idx;
};

// ---- bucket PR quadtree (incremental) ----
class QuadTree {
public:
    QuadTree(float x0, float y0, float size) { m_Nodes.push_back({ x0, y0, size, -1, {} }); }
    void Insert(int i, const std::vector<P>& p) { InsertAt(0, i, p, 0); }
    void Remove(int i, const std::vector<P>& p)
    {
        int n = 0;
        while (m_Nodes[n].Child >= 0) n = m_Nodes[n].Child + Quadrant(m_Nodes[n], p[i].X, p[i].Y);
        auto& it = m_Nodes[n].Items;
        it.erase(std::find(it.begin(), it.end(), i));   // Leaves hold <= 16 (no merging; fine for a benchmark)
    }
    template <class Fn> void Radius(float x, float y, float r, const std::vector<P>& p, Fn&& fn) const { RadiusRec(0, x, y, r, p, fn); }
    void Nearest(float x, float y, float maxR, int k, const std::vector<P>& p, std::vector<std::pair<float, int>>& heap) const
    {
        heap.clear();
        float bound = maxR;
        NearestRec(0, x, y, k, bound, p, heap);
    }
private:
    struct Node { float X0, Y0, Size; int Child; std::vector<int> Items; };
    static constexpr int CAP = 16;
    static int Quadrant(const Node& n, float x, float y) { const float h = n.Size * 0.5f; return (x >= n.X0 + h ? 1 : 0) + (y >= n.Y0 + h ? 2 : 0); }
    void InsertAt(int n, int i, const std::vector<P>& p, int depth)
    {
        while (m_Nodes[n].Child >= 0) n = m_Nodes[n].Child + Quadrant(m_Nodes[n], p[i].X, p[i].Y), ++depth;
        m_Nodes[n].Items.push_back(i);
        if ((int)m_Nodes[n].Items.size() > CAP && depth < 20) {
            const Node nd = m_Nodes[n];
            const int c = (int)m_Nodes.size();
            const float h = nd.Size * 0.5f;
            for (int q = 0; q < 4; ++q) m_Nodes.push_back({ nd.X0 + (q & 1 ? h : 0), nd.Y0 + (q & 2 ? h : 0), h, -1, {} });
            m_Nodes[n].Child = c;
            std::vector<int> items; items.swap(m_Nodes[n].Items);
            for (int j : items) m_Nodes[c + Quadrant(m_Nodes[n], p[j].X, p[j].Y)].Items.push_back(j);
        }
    }
    static float RectDist(const Node& n, float x, float y)
    {
        const float dx = x < n.X0 ? n.X0 - x : (x > n.X0 + n.Size ? x - n.X0 - n.Size : 0);
        const float dy = y < n.Y0 ? n.Y0 - y : (y > n.Y0 + n.Size ? y - n.Y0 - n.Size : 0);
        return std::sqrt(dx * dx + dy * dy);
    }
    template <class Fn> void RadiusRec(int n, float x, float y, float r, const std::vector<P>& p, Fn& fn) const
    {
        const Node& nd = m_Nodes[n];
        if (RectDist(nd, x, y) > r) return;
        if (nd.Child < 0) { for (int i : nd.Items) if ((p[i].X - x) * (p[i].X - x) + (p[i].Y - y) * (p[i].Y - y) <= r * r) fn(i); return; }
        for (int q = 0; q < 4; ++q) RadiusRec(nd.Child + q, x, y, r, p, fn);
    }
    void NearestRec(int n, float x, float y, int k, float& bound, const std::vector<P>& p, std::vector<std::pair<float, int>>& heap) const
    {
        const Node& nd = m_Nodes[n];
        if (RectDist(nd, x, y) > bound) return;
        if (nd.Child < 0) {
            for (int i : nd.Items) {
                const float d = std::sqrt((p[i].X - x) * (p[i].X - x) + (p[i].Y - y) * (p[i].Y - y));
                if (d > bound) continue;
                if ((int)heap.size() < k) { heap.push_back({ d, i }); std::push_heap(heap.begin(), heap.end()); }
                else { std::pop_heap(heap.begin(), heap.end()); heap.back() = { d, i }; std::push_heap(heap.begin(), heap.end()); }
                if ((int)heap.size() == k) bound = heap.front().first;
            }
            return;
        }
        // Nearest child first.
        int order[4] = { 0, 1, 2, 3 };
        float dist[4];
        for (int q = 0; q < 4; ++q) dist[q] = RectDist(m_Nodes[nd.Child + q], x, y);
        std::sort(order, order + 4, [&](int a, int b) { return dist[a] < dist[b]; });
        for (int q : order) NearestRec(nd.Child + q, x, y, k, bound, p, heap);
    }
    std::vector<Node> m_Nodes;
};

using Clock = std::chrono::steady_clock;
static double Ms(Clock::time_point a) { return std::chrono::duration<double, std::milli>(Clock::now() - a).count(); }

int main(int argc, char** argv)
{
    const int N = argc > 1 ? std::atoi(argv[1]) : 120000;
    const float W = 8000.0f;
    std::mt19937 rng(42);
    std::uniform_real_distribution<float> pos(-W, W), u(0, 1);
    std::normal_distribution<float> crowd(0.0f, 15.0f);
    std::vector<P> people(N), zombies(N / 200);
    std::vector<P> centres(N / 200);
    for (auto& c : centres) c = { pos(rng), pos(rng) };
    for (int i = 0; i < N; ++i) {
        if (i % 2) people[i] = { pos(rng), pos(rng) };
        else { const P& c = centres[i % centres.size()]; people[i] = { std::clamp(c.X + crowd(rng), -W, W), std::clamp(c.Y + crowd(rng), -W, W) }; }
    }
    for (auto& z : zombies) z = { pos(rng), pos(rng) };
    std::vector<int> movers;
    for (int i = 0; i < N; i += 10) movers.push_back(i);

    struct Row { const char* Name; double Update, Radius50, Knn16, ZombieKnn32; long Found; };
    std::vector<Row> rows;
    const int ticks = 20;
    std::vector<std::pair<float, int>> heap;
    std::uniform_real_distribution<float> step(-3, 3);
    auto moveSome = [&](std::vector<P>& pts) { for (int i : movers) { pts[i].X = std::clamp(pts[i].X + step(rng), -W, W); pts[i].Y = std::clamp(pts[i].Y + step(rng), -W, W); } };

    // Each structure gets the same starting points and moves.
    const std::vector<P> start = people;
    for (int which = 0; which < 6; ++which) {
        people = start;
        rng.seed(7);
        Row r{ which == 0 ? "grid 32 m (+blocks)" : which == 1 ? "grid 300 m" : which == 2 ? "k-d tree (rebuild)" : which == 3 ? "quadtree (incremental)" : which == 4 ? "sorted grid 32m (rebuild)" : "linear quadtree (merge)", 0, 0, 0, 0, 0 };
        SimOccupancyGrid g, gz;
        KdTree kd, kdz;
        SimSpatialGrid sg, sgz;   // Cell-sorted contiguous arrays, rebuilt each tick
        SimLinearQuadtree lq, lqz;
        if (which == 5) {
            lq.Init(2.0, -W - 1, W + 1); lqz.Init(2.0, -W - 1, W + 1);
            for (int i = 0; i < N; ++i) lq.Place(i, people[i].X, people[i].Y, true);
            for (int i = 0; i < (int)zombies.size(); ++i) lqz.Place(i, zombies[i].X, zombies[i].Y, true);
            lq.Commit(); lqz.Commit();
        }
        std::unique_ptr<QuadTree> qt, qz;
        const double cell = which == 1 ? 300.0 : 32.0;
        if (which <= 1) {
            g.Init(cell, -W - 1, W + 1); gz.Init(which == 1 ? 250.0 : 128.0, -W - 1, W + 1);
            for (int i = 0; i < N; ++i) g.Place(i, people[i].X, people[i].Y, true);
            for (int i = 0; i < (int)zombies.size(); ++i) gz.Place(i, zombies[i].X, zombies[i].Y, true);
        } else if (which == 2) { kdz.Build(zombies); }
        else if (which == 4) { sgz.Reset(128.0); for (int i = 0; i < (int)zombies.size(); ++i) sgz.Insert(i, zombies[i].X, zombies[i].Y); sgz.Finalize(); }
        if (which == 3) {
            qt = std::make_unique<QuadTree>(-W - 1, -W - 1, 2 * W + 2); qz = std::make_unique<QuadTree>(-W - 1, -W - 1, 2 * W + 2);
            for (int i = 0; i < N; ++i) qt->Insert(i, people);
            for (int i = 0; i < (int)zombies.size(); ++i) qz->Insert(i, zombies);
        }
        for (int t = 0; t < ticks; ++t) {
            // Update
            auto t0 = Clock::now();
            if (which == 3) { for (int i : movers) qt->Remove(i, people); }
            moveSome(people);
            if (which <= 1) for (int i : movers) g.Place(i, people[i].X, people[i].Y, true);
            else if (which == 2) kd.Build(people);
            else if (which == 5) { for (int i : movers) lq.Place(i, people[i].X, people[i].Y, true); lq.Commit(); }
            else if (which == 4) { sg.Reset(32.0); sg.StageResize(N); for (int i = 0; i < N; ++i) sg.StageAt(i, i, people[i].X, people[i].Y); sg.Finalize(); }
            else for (int i : movers) qt->Insert(i, people);
            r.Update += Ms(t0);
            // Radius 50 m (protect-style), from every mover
            t0 = Clock::now();
            long found = 0;
            for (int i : movers) {
                const float x = people[i].X, y = people[i].Y;
                if (which <= 1) g.ForEachNear(x, y, 50.0, [&](int j) { const float dx = g.X(j) - x, dy = g.Y(j) - y; found += dx * dx + dy * dy <= 2500.0f; });
                else if (which == 2) kd.Radius(x, y, 50.0f, [&](int) { ++found; });
                else if (which == 5) lq.ForEachNear(x, y, 50.0, [&](int j) { const float dx = lq.X(j) - x, dy = lq.Y(j) - y; found += dx * dx + dy * dy <= 2500.0f; });
                else if (which == 4) sg.ForEachNear(x, y, 50.0, [&](int j) { const float dx = people[j].X - x, dy = people[j].Y - y; found += dx * dx + dy * dy <= 2500.0f; });
                else qt->Radius(x, y, 50.0f, people, [&](int) { ++found; });
            }
            r.Radius50 += Ms(t0);
            r.Found += found;
            // 16 nearest people within 300 m (zombie looking for people)
            t0 = Clock::now();
            for (size_t z = 0; z < zombies.size(); ++z) {
                const float x = zombies[z].X, y = zombies[z].Y;
                if (which <= 1) {
                    heap.clear();
                    g.ForEachNearest(x, y, 300.0, [&](int j, double d) {
                        if ((int)heap.size() < 16) { heap.push_back({ (float)d, j }); std::push_heap(heap.begin(), heap.end()); }
                        else if (d < heap.front().first) { std::pop_heap(heap.begin(), heap.end()); heap.back() = { (float)d, j }; std::push_heap(heap.begin(), heap.end()); }
                        return heap.size() < 16 ? 300.0 : (double)heap.front().first;
                    });
                } else if (which == 2) kd.Nearest(x, y, 300.0f, 16, heap);
                else if (which == 5) { heap.clear(); lq.ForEachNearest(x, y, 300.0, [&](int j, double d) {
                        if ((int)heap.size() < 16) { heap.push_back({ (float)d, j }); std::push_heap(heap.begin(), heap.end()); }
                        else if (d < heap.front().first) { std::pop_heap(heap.begin(), heap.end()); heap.back() = { (float)d, j }; std::push_heap(heap.begin(), heap.end()); }
                        return heap.size() < 16 ? 300.0 : (double)heap.front().first; }); }
                else if (which == 4) { heap.clear(); sg.ForEachNear(x, y, 300.0, [&](int j) { const float d = std::hypot(people[j].X - x, people[j].Y - y); if (d > 300) return;
                        if ((int)heap.size() < 16) { heap.push_back({ d, j }); std::push_heap(heap.begin(), heap.end()); }
                        else if (d < heap.front().first) { std::pop_heap(heap.begin(), heap.end()); heap.back() = { d, j }; std::push_heap(heap.begin(), heap.end()); } }); }
                else qt->Nearest(x, y, 300.0f, 16, people, heap);
            }
            r.Knn16 += Ms(t0);
            // 32 nearest zombies within 500 m, from every mover (person looking for zombies)
            t0 = Clock::now();
            for (int i : movers) {
                const float x = people[i].X, y = people[i].Y;
                if (which <= 1) {
                    heap.clear();
                    gz.ForEachNearest(x, y, 500.0, [&](int j, double d) {
                        if ((int)heap.size() < 32) { heap.push_back({ (float)d, j }); std::push_heap(heap.begin(), heap.end()); }
                        else if (d < heap.front().first) { std::pop_heap(heap.begin(), heap.end()); heap.back() = { (float)d, j }; std::push_heap(heap.begin(), heap.end()); }
                        return heap.size() < 32 ? 500.0 : (double)heap.front().first;
                    });
                } else if (which == 2) kdz.Nearest(x, y, 500.0f, 32, heap);
                else if (which == 5) { heap.clear(); lqz.ForEachNearest(x, y, 500.0, [&](int j, double d) {
                        if ((int)heap.size() < 32) { heap.push_back({ (float)d, j }); std::push_heap(heap.begin(), heap.end()); }
                        else if (d < heap.front().first) { std::pop_heap(heap.begin(), heap.end()); heap.back() = { (float)d, j }; std::push_heap(heap.begin(), heap.end()); }
                        return heap.size() < 32 ? 500.0 : (double)heap.front().first; }); }
                else if (which == 4) { heap.clear(); sgz.ForEachNear(x, y, 500.0, [&](int j) { const float d = std::hypot(zombies[j].X - x, zombies[j].Y - y); if (d > 500) return;
                        if ((int)heap.size() < 32) { heap.push_back({ d, j }); std::push_heap(heap.begin(), heap.end()); }
                        else if (d < heap.front().first) { std::pop_heap(heap.begin(), heap.end()); heap.back() = { d, j }; std::push_heap(heap.begin(), heap.end()); } }); }
                else qz->Nearest(x, y, 500.0f, 32, zombies, heap);
            }
            r.ZombieKnn32 += Ms(t0);
        }
        rows.push_back(r);
    }
    std::printf("N = %d people, %zu zombies, %zu movers/tick, %d ticks; ms per tick (single thread)\n", N, zombies.size(), movers.size(), ticks);
    std::printf("%-24s %10s %12s %12s %14s %10s\n", "structure", "update", "radius 50m", "16-NN ppl", "32-NN zombies", "total");
    for (auto& r : rows)
        std::printf("%-24s %10.2f %12.2f %12.2f %14.2f %10.2f   (found %ld)\n", r.Name, r.Update / ticks, r.Radius50 / ticks, r.Knn16 / ticks, r.ZombieKnn32 / ticks,
            (r.Update + r.Radius50 + r.Knn16 + r.ZombieKnn32) / ticks, r.Found / ticks);
    return 0;
}
