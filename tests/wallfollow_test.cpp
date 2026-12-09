// Wall following (UseWallFollowing) on a region pack's real buildings: a body on one side of a building walks to
// a point on the far side in 1.4 m moves (about a second of walking, as in the app), and must
//  - get there (in nearly every case; clusters of buildings can take long ways round),
//  - never stand inside an outline,
//  - not bounce: few moves that reverse the previous one,
//  - walk a reasonable distance (not round and round).
// The same cases without following (the push-and-slide rule) are printed for comparison.
// usage: wallfollow_test PACKDIR
#include "RegionPack.h"
#include "SimulationEngine.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>

namespace {
struct Result { int cases = 0, reached = 0, inWall = 0, reversals = 0; double walked = 0.0, direct = 0.0; };

// dump (CPZ_WF_DUMP=file): the first cases' paths, and in the first pass the outlines near them, for plotting.
Result Run(const SimulationEngine& e, bool print, FILE* dump, const char* mode) {
    Result r;
    const char* dbg = std::getenv("CPZ_WF_DEBUG");   // A building index: trace that case's moves
    const int debugBuilding = dbg ? std::atoi(dbg) : -1;
    const auto& blds = e.GetBuildings();
    const int stride = std::max<int>(1, (int)blds.size() / 600);
    for (int bi = 0; bi < (int)blds.size() && r.cases < 300; bi += stride) {
        const SimBuilding& b = blds[bi];
        if (b.IsDestroyed || b.geometry.size() < 4) continue;
        double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
        for (const SimPoint& p : b.geometry) { x0 = std::min(x0, p.x); y0 = std::min(y0, p.y); x1 = std::max(x1, p.x); y1 = std::max(y1, p.y); }
        const double half = 0.5 * std::hypot(x1 - x0, y1 - y0);
        if (half < 4.0 || half > 30.0) continue;
        const double a = bi * 2.39996, ux = std::cos(a), uy = std::sin(a);
        const double cx = 0.5 * (x0 + x1), cy = 0.5 * (y0 + y1);
        double x = cx + ux * (half + 3.0), y = cy + uy * (half + 3.0);
        const double tx = cx - ux * (half + 8.0), ty = cy - uy * (half + 8.0);
        if (e.WallAtPublic(x, y) >= 0 || e.WallAtPublic(tx, ty) >= 0) continue;
        bool crosses = false;   // The straight line must run into this building
        for (double s = 0.0, L = std::hypot(tx - x, ty - y); s < L && !crosses; s += 0.5)
            crosses = e.WallAtPublic(x + (tx - x) / L * s, y + (ty - y) / L * s) == bi;
        if (!crosses) continue;

        ++r.cases;
        r.direct += std::hypot(tx - x, ty - y);
        const bool dumping = dump && r.cases <= 24;
        if (dumping) {
            std::fprintf(dump, "target,%s,%d,%.2f,%.2f\n", mode, bi, tx, ty);
            std::fprintf(dump, "path,%s,%d,%.2f,%.2f\n", mode, bi, x, y);
            if (!print)   // First pass: the outlines round this case
                for (int o = 0; o < (int)blds.size(); ++o) {
                    const SimBuilding& ob = blds[o];
                    if (ob.IsDestroyed || ob.geometry.size() < 3 || std::hypot(ob.CenterX - cx, ob.CenterY - cy) > 60.0) continue;
                    for (const SimPoint& p : ob.geometry) std::fprintf(dump, "outline,%d,%d,%.2f,%.2f\n", bi, o, p.x, p.y);
                }
        }
        WallFollow wf; MoveTrack track;
        double px = 0, py = 0, walked = 0; bool havePrev = false; int rev = 0, inWall = 0;
        bool reached = false;
        for (int it = 0; it < 1200 && !reached; ++it) {
            const double ox = x, oy = y;
            int wall = -1;
            const double went = e.MoveOutdoorsForTest(x, y, tx, ty, 1.4, wf, track, wall);
            walked += went;
            if (e.WallAtPublic(x, y) >= 0) ++inWall;
            const double mx = x - ox, my = y - oy, ml = std::hypot(mx, my);
            if (ml > 0.2) {
                if (havePrev && (mx * px + my * py) / ml < -0.5) ++rev;   // Turned back on itself
                px = mx / ml; py = my / ml; havePrev = true;
            }
            reached = std::hypot(tx - x, ty - y) < 1.0;
            if (dumping) std::fprintf(dump, "path,%s,%d,%.2f,%.2f\n", mode, bi, x, y);
            if (print && bi == debugBuilding && it < 80)
                std::fprintf(stderr, "    %3d (%.2f,%.2f) went %.2f wall %d follow %d side %d walked %.1f/%.1f hit %.1f dist %.1f\n", it, x, y, went, wall,
                             wf.Building, wf.Side, wf.Walked, wf.Limit, wf.HitDist, std::hypot(tx - x, ty - y));
        }
        if (print && bi == debugBuilding) {
            std::fprintf(stderr, "    target (%.2f,%.2f); outline:", tx, ty);
            for (const SimPoint& p : b.geometry) std::fprintf(stderr, " (%.2f,%.2f)", p.x, p.y);
            std::fprintf(stderr, "\n");
        }
        r.reached += reached;
        r.inWall += inWall > 0;
        r.reversals += rev;
        r.walked += walked;
        if (print && (!reached || rev > 2 || inWall))
            std::fprintf(stderr, "  building %d: %s, %d reversals, %d moves in a wall, walked %.0f m\n", bi, reached ? "reached" : "NOT reached",
                         rev, inWall, walked);
    }
    return r;
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: wallfollow_test PACKDIR\n"); return 2; }
    std::string err;
    auto pack = gisdata::RegionPackSource::Open(argv[1], &err);
    if (!pack) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    auto load = [&](bool follow) {
        SimParams p;
        p.CenterLat = pack->GetManifest().centerLat; p.CenterLon = pack->GetManifest().centerLon;
        p.RadiusMeters = pack->GetManifest().radiusMeters;
        p.HumanCount = 10; p.ZombieCount = 1;
        p.UseWallFollowing = follow;
        p.Source = pack;
        auto e = std::make_unique<SimulationEngine>();
        e->InitializeWorld(p, [](int, const std::string&) {});
        return e;
    };
    auto report = [](const char* name, const Result& r) {
        std::printf("%-22s %d cases: reached %d (%.0f%%), %d ever in a wall, %.2f reversals per case, walked %.2f x the straight line\n", name,
                    r.cases, r.reached, 100.0 * r.reached / std::max(1, r.cases), r.inWall, (double)r.reversals / std::max(1, r.cases),
                    r.walked / std::max(1e-9, r.direct));
    };
    const char* dumpPath = std::getenv("CPZ_WF_DUMP");
    FILE* dump = dumpPath ? std::fopen(dumpPath, "w") : nullptr;
    const Result off = Run(*load(false), false, dump, "off");
    report("push and slide (off):", off);
    const Result on = Run(*load(true), true, dump, "on");
    if (dump) std::fclose(dump);
    report("wall following (on):", on);

    int failures = 0;
    auto check = [&](bool ok, const char* what) { if (!ok) { std::fprintf(stderr, "FAIL %s\n", what); ++failures; } };
    check(on.cases >= 50, "enough cases");
    check(on.reached >= 0.95 * on.cases, "95% reach the far side");
    check(on.inWall == 0, "nobody ends a move inside an outline");
    check(on.reversals <= 0.2 * on.cases, "few reversals (no bouncing)");
    check(on.walked <= 4.0 * on.direct, "reasonable ways round");
    std::printf("%s\n", failures ? "FAILED" : "OK");
    return failures ? 1 : 0;
}
