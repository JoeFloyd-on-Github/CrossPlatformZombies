// Spatial grid tests (no data needed): every ForEachNear must return exactly the entities in the cells
// overlapping the query square, so a brute-force distance filter over the candidates gives the same set
// as a brute-force scan of everyone. Covers SimSpatialGrid in its dense and sparse layouts and
// SimOccupancyGrid through random moves, removals and additions.
#include "SimOccupancyGrid.h"
#include "SimLinearQuadtree.h"
#include "SimSpatialGrid.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

static int g_Failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); std::fprintf(stderr, __VA_ARGS__); std::fprintf(stderr, "\n"); ++g_Failures; } } while (0)

struct Pt { double X, Y; bool Present; };

template <class Grid>
static void CompareQueries(const Grid& g, const std::vector<Pt>& pts, std::mt19937& rng, double extent, const char* what)
{
    std::uniform_real_distribution<double> pos(-extent, extent), rad(0.0, extent * 0.2);
    for (int q = 0; q < 300; ++q) {
        const double x = pos(rng), y = pos(rng), r = rad(rng);
        std::vector<int> got, want;
        std::vector<int> seen(pts.size(), 0);
        bool dup = false;
        g.ForEachNear(x, y, r, [&](int i) {
            if (seen[i]++) dup = true;
            if (std::hypot(pts[i].X - x, pts[i].Y - y) <= r) got.push_back(i);
        });
        for (int i = 0; i < (int)pts.size(); ++i)
            if (pts[i].Present && std::hypot(pts[i].X - x, pts[i].Y - y) <= r) want.push_back(i);
        std::sort(got.begin(), got.end());
        CHECK(!dup, "%s: an entity was returned twice", what);
        CHECK(got == want, "%s: query (%.1f, %.1f, r %.1f) found %zu, brute force %zu", what, x, y, r, got.size(), want.size());
    }
}

static void TestSpatialGrid(double cell, int n, double extent, bool clustered)
{
    std::mt19937 rng(1234 + n);
    std::uniform_real_distribution<double> pos(-extent, extent);
    std::normal_distribution<double> blob(0.0, extent * 0.01);
    std::vector<Pt> pts(n);
    for (auto& p : pts) {
        if (clustered) { const double cx = pos(rng) * 0.1, cy = pos(rng) * 0.1; p = { cx + blob(rng), cy + blob(rng), true }; }
        else p = { pos(rng), pos(rng), true };
    }
    // Leave a few out, as the engine does with inactive entities.
    for (int i = 0; i < n; i += 7) pts[i].Present = false;
    SimSpatialGrid g;
    g.Reset(cell);
    g.StageResize(n);
    for (int i = 0; i < n; ++i) if (pts[i].Present) g.StageAt(i, i, pts[i].X, pts[i].Y);
    g.Finalize();
    char what[96];
    std::snprintf(what, sizeof what, "SimSpatialGrid cell %.0f n %d extent %.0f%s", cell, n, extent, clustered ? " clustered" : "");
    CompareQueries(g, pts, rng, extent, what);
}

static void TestOccupancyGrid()
{
    std::mt19937 rng(99);
    const double extent = 3000.0;
    std::uniform_real_distribution<double> pos(-extent, extent), step(-40.0, 40.0), u(0.0, 1.0);
    for (double cell : { 8.0, 32.0, 300.0 }) {
        SimOccupancyGrid g;
        g.Init(cell, -extent - 100, extent + 100);
        std::vector<Pt> pts(2000);
        for (int i = 0; i < (int)pts.size(); ++i) { pts[i] = { pos(rng), pos(rng), true }; g.Place(i, pts[i].X, pts[i].Y, true); }
        char what[64];
        std::snprintf(what, sizeof what, "SimOccupancyGrid cell %.0f", cell);
        for (int round = 0; round < 20; ++round) {
            // Move some, remove some, bring some back, add a few.
            for (int i = 0; i < (int)pts.size(); ++i) {
                const double r = u(rng);
                if (r < 0.3) { pts[i].X = std::clamp(pts[i].X + step(rng), -extent, extent); pts[i].Y = std::clamp(pts[i].Y + step(rng), -extent, extent); }
                else if (r < 0.32) pts[i].Present = !pts[i].Present;
                else continue;
                g.Place(i, pts[i].X, pts[i].Y, pts[i].Present);
            }
            for (int k = 0; k < 10; ++k) { pts.push_back({ pos(rng), pos(rng), true }); g.Place((int)pts.size() - 1, pts.back().X, pts.back().Y, true); }
            size_t present = 0;
            for (const Pt& p : pts) present += p.Present;
            CHECK(g.Count() == present, "%s: count %zu, expected %zu", what, g.Count(), present);
            CompareQueries(g, pts, rng, extent, what);
        }
    }
    // A cell size that would need too many cells grows instead of allocating them.
    SimOccupancyGrid big;
    big.Init(1.0, -50000, 50000, 1u << 20);
    CHECK(big.CellSize() >= 97.0, "oversized grid kept a %.1f m cell", big.CellSize());
}

// k-nearest with ForEachNearest must match a brute-force sort, for any k and radius.
static void TestNearest()
{
    std::mt19937 rng(7);
    const double extent = 4000.0;
    std::uniform_real_distribution<double> pos(-extent, extent), u(0.0, 1.0);
    std::normal_distribution<double> blob(0.0, 30.0);
    for (double cell : { 8.0, 32.0, 64.0, 300.0 }) {
        SimOccupancyGrid g;
        g.Init(cell, -extent - 100, extent + 100);
        std::vector<Pt> pts(6000);
        for (int i = 0; i < (int)pts.size(); ++i) {
            // Half spread out, half in tight crowds (the case that made range scans quadratic).
            if (i % 2) pts[i] = { pos(rng), pos(rng), true };
            else { const double cx = std::round(pos(rng) / 500) * 500, cy = std::round(pos(rng) / 500) * 500; pts[i] = { cx + blob(rng), cy + blob(rng), true }; }
            pts[i].X = std::clamp(pts[i].X, -extent, extent); pts[i].Y = std::clamp(pts[i].Y, -extent, extent);
            g.Place(i, pts[i].X, pts[i].Y, true);
        }
        for (int q = 0; q < 400; ++q) {
            const double x = pos(rng), y = pos(rng), maxR = 20.0 + u(rng) * 600.0;
            const int k = 1 + (int)(u(rng) * 32);
            std::vector<std::pair<double, int>> heap;
            g.ForEachNearest(x, y, maxR, [&](int i, double d) {
                if ((int)heap.size() < k) { heap.push_back({ d, i }); std::push_heap(heap.begin(), heap.end()); }
                else if (d < heap.front().first) { std::pop_heap(heap.begin(), heap.end()); heap.back() = { d, i }; std::push_heap(heap.begin(), heap.end()); }
                return (int)heap.size() < k ? maxR : heap.front().first;
            });
            std::vector<double> got, want;
            for (auto& p : heap) got.push_back(p.first);
            for (const Pt& p : pts) { const double d = std::hypot(p.X - x, p.Y - y); if (d <= maxR) want.push_back(d); }
            std::sort(got.begin(), got.end()); std::sort(want.begin(), want.end());
            if ((int)want.size() > k) want.resize(k);
            bool same = got.size() == want.size();
            for (size_t i = 0; same && i < got.size(); ++i) same = std::abs(got[i] - want[i]) < 0.01;   // Positions stored as float
            CHECK(same, "nearest cell %.0f k %d r %.0f: got %zu, want %zu", cell, k, maxR, got.size(), want.size());
        }
    }
}

// The linear quadtree through the same churn, checked with radius and k-nearest queries after each commit.
static void TestLinearQuadtree()
{
    std::mt19937 rng(123);
    const double extent = 5000.0;
    std::uniform_real_distribution<double> pos(-extent, extent), step(-40.0, 40.0), u(0.0, 1.0);
    std::normal_distribution<double> blob(0.0, 20.0);
    for (double cell : { 1.0, 2.0, 16.0 }) {
        SimLinearQuadtree t;
        t.Init(cell, -extent - 100, extent + 100);
        std::vector<Pt> pts(5000);
        for (int i = 0; i < (int)pts.size(); ++i) {
            if (i % 3 == 0) { const double cx = std::round(pos(rng) / 700) * 700, cy = std::round(pos(rng) / 700) * 700; pts[i] = { std::clamp(cx + blob(rng), -extent, extent), std::clamp(cy + blob(rng), -extent, extent), true }; }
            else pts[i] = { pos(rng), pos(rng), true };
            t.Place(i, pts[i].X, pts[i].Y, true);
        }
        t.Commit();
        char what[64];
        std::snprintf(what, sizeof what, "SimLinearQuadtree cell %.0f", cell);
        for (int round = 0; round < 15; ++round) {
            for (int i = 0; i < (int)pts.size(); ++i) {
                const double r = u(rng);
                if (r < 0.3) { pts[i].X = std::clamp(pts[i].X + step(rng), -extent, extent); pts[i].Y = std::clamp(pts[i].Y + step(rng), -extent, extent); }
                else if (r < 0.33) pts[i].Present = !pts[i].Present;
                else if (r < 0.34) { /* placed twice before a commit: the later one wins */ t.Place(i, 0, 0, true); }
                else continue;
                t.Place(i, pts[i].X, pts[i].Y, pts[i].Present);
            }
            for (int k = 0; k < 20; ++k) { pts.push_back({ pos(rng), pos(rng), true }); t.Place((int)pts.size() - 1, pts.back().X, pts.back().Y, true); }
            t.Commit();
            size_t present = 0;
            for (const Pt& p : pts) present += p.Present;
            CHECK(t.Count() == present, "%s: count %zu, expected %zu", what, t.Count(), present);
            CompareQueries(t, pts, rng, extent, what);
            for (int q = 0; q < 200; ++q) {
                const double x = pos(rng), y = pos(rng), maxR = 10.0 + u(rng) * 800.0;
                const int k = 1 + (int)(u(rng) * 32);
                std::vector<std::pair<double, int>> heap;
                t.ForEachNearest(x, y, maxR, [&](int i, double d) {
                    if ((int)heap.size() < k) { heap.push_back({ d, i }); std::push_heap(heap.begin(), heap.end()); }
                    else if (d < heap.front().first) { std::pop_heap(heap.begin(), heap.end()); heap.back() = { d, i }; std::push_heap(heap.begin(), heap.end()); }
                    return (int)heap.size() < k ? maxR : heap.front().first;
                });
                std::vector<double> got, want;
                for (auto& p : heap) got.push_back(p.first);
                for (const Pt& p : pts) if (p.Present) { const double d = std::hypot(p.X - x, p.Y - y); if (d <= maxR) want.push_back(d); }
                std::sort(got.begin(), got.end()); std::sort(want.begin(), want.end());
                if ((int)want.size() > k) want.resize(k);
                bool same = got.size() == want.size();
                for (size_t i = 0; same && i < got.size(); ++i) same = std::abs(got[i] - want[i]) < 0.01;
                CHECK(same, "%s nearest k %d r %.0f: got %zu, want %zu", what, k, maxR, got.size(), want.size());
            }
        }
    }
}

int main()
{
    TestSpatialGrid(300.0, 5000, 8000.0, false);    // Dense: big cells
    TestSpatialGrid(8.0, 5000, 8000.0, false);      // Sparse: tiny cells over a large area
    TestSpatialGrid(8.0, 20000, 8000.0, true);      // Sparse, crowded cells
    TestSpatialGrid(32.0, 3000, 500.0, true);       // Dense, crowded
    TestOccupancyGrid();
    TestNearest();
    TestLinearQuadtree();
    if (g_Failures) { std::fprintf(stderr, "%d failure(s)\n", g_Failures); return 1; }
    std::printf("grid tests passed\n");
    return 0;
}
