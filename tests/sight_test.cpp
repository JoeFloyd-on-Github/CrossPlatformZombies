// Sight mask against the exact sight-line trace on a region pack:
//  - random outdoor viewer/target pairs within the day sight range, agreement on visible / blocked
//  - forest-adjusted distance error where both see the target
//  - time per check for both methods, and mask build time / memory
// usage: sight_test PACKDIR [pairs]
#include "RegionPack.h"
#include "SimulationEngine.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: sight_test PACKDIR [pairs]\n"); return 2; }
    const int pairs = argc > 2 ? std::atoi(argv[2]) : 200000;
    std::string err;
    auto pack = gisdata::RegionPackSource::Open(argv[1], &err);
    if (!pack) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    SimParams p;
    p.CenterLat = pack->GetManifest().centerLat; p.CenterLon = pack->GetManifest().centerLon;
    p.RadiusMeters = pack->GetManifest().radiusMeters;
    p.HumanCount = 100;
    p.UseSightMask = true;
    p.Source = pack;
    SimulationEngine e;
    e.InitializeWorld(p, [](int, const std::string&) {});

    std::mt19937 rng(12345);
    const double R = p.RadiusMeters * 0.9, range = 300.0;
    std::uniform_real_distribution<double> U(-R, R), A(0, 6.283185307), D(5.0, range);
    struct Pair { double ax, ay, bx, by; };
    std::vector<Pair> v;
    while ((int)v.size() < pairs) {
        Pair q; q.ax = U(rng); q.ay = U(rng);
        const double a = A(rng), d = D(rng);
        q.bx = q.ax + std::cos(a) * d; q.by = q.ay + std::sin(a) * d;
        if (e.IntactBuildingAtPublic(q.ax, q.ay) >= 0 || e.IntactBuildingAtPublic(q.bx, q.by) >= 0) continue;   // Outdoors
        v.push_back(q);
    }
    auto t0 = std::chrono::steady_clock::now();
    std::vector<double> ex(v.size()), mk(v.size());
    for (size_t i = 0; i < v.size(); ++i) ex[i] = e.SightCheck(v[i].ax, v[i].ay, v[i].bx, v[i].by, false);
    auto t1 = std::chrono::steady_clock::now();
    for (size_t i = 0; i < v.size(); ++i) mk[i] = e.SightCheck(v[i].ax, v[i].ay, v[i].bx, v[i].by, true);   // Builds chunks
    auto t2 = std::chrono::steady_clock::now();
    for (size_t i = 0; i < v.size(); ++i) mk[i] = e.SightCheck(v[i].ax, v[i].ay, v[i].bx, v[i].by, true);   // Built
    auto t3 = std::chrono::steady_clock::now();

    long both = 0, neither = 0, falseSee = 0, falseHide = 0; double errSum = 0;
    for (size_t i = 0; i < v.size(); ++i) {
        const bool se = ex[i] >= 0 && ex[i] <= range, sm = mk[i] >= 0 && mk[i] <= range;
        if (se && sm) { ++both; errSum += std::fabs(mk[i] - ex[i]); }
        else if (!se && !sm) ++neither;
        else if (sm) ++falseSee; else ++falseHide;
    }
    const double n = (double)v.size(), us = 1e6 / n;
    const double agree = (both + neither) / n;
    std::printf("pairs %zu: agree %.1f%% (both see %.1f%%, both blocked %.1f%%), mask sees but exact doesn't %.1f%%, mask hides but exact sees %.1f%%\n",
                v.size(), 100 * agree, 100 * both / n, 100 * neither / n, 100 * falseSee / n, 100 * falseHide / n);
    std::printf("mean |distance error| where both see: %.1f m\n", both ? errSum / both : 0.0);
    std::printf("exact %.2f us/check, mask %.3f us/check (first pass incl. building %.2f us), mask memory %.1f MB\n",
                std::chrono::duration<double>(t1 - t0).count() * us, std::chrono::duration<double>(t3 - t2).count() * us,
                std::chrono::duration<double>(t2 - t1).count() * us, e.SightMaskBytes() / 1048576.0);
    const bool ok = agree >= 0.85;
    std::printf("%s\n", ok ? "OK" : "FAILED (agreement under 85%)");
    return ok ? 0 : 1;
}
