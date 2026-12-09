#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// Optional work counters for the step loop (zsim --profile). Every neighbour query reports its site, the
// number of grid cells it scanned and the candidates it handed to the caller: that is the number of
// "checks" the simulation performs. Counts are kept per thread (no shared cache lines) and summed when read.
// When profiling is off each query pays one predictable branch.
namespace SimProfile {

enum Site : int {
    Q_ADAPT_H, Q_ADAPT_Z, Q_FINE_VIS_H, Q_FINE_VIS_Z,
    Q_HUMAN_SEE_Z, Q_HUMAN_PROTECT, Q_HUMAN_REUNITE, Q_HUMAN_CLASSMATES, Q_HUMAN_OTHER,
    Q_ZOMBIE_SEE_H, Q_ZOMBIE_SPREAD,
    Q_COMBAT_SCAN, Q_COMBAT_RESOLVE, Q_SEPARATION, Q_FOCUS, Q_SOUND, Q_OTHER,
    SITE_COUNT
};
inline const char* SiteName(int s)
{
    static const char* names[SITE_COUNT] = {
        "adaptive: human->zombies", "adaptive: zombie->humans", "fine vis: human->fine zombies", "fine vis: zombie->fine humans",
        "human sees zombies", "human protect", "human reunite", "human classmates", "human other",
        "zombie sees humans", "zombie spread",
        "combat scan", "combat resolve", "body separation", "focus check", "sounds heard", "other" };
    return names[s];
}

enum Timer : int {
    T_FIELDS, T_CLASSIFY, T_PREV, T_GRID_Z, T_GRID_H, T_BRIEFS, T_HUMANS, T_ZGRID_FINE, T_ZOMBIES,
    T_SEPARATION, T_SOUND, T_COMBAT, T_POST, T_SOCIAL, TIMER_COUNT
};
inline const char* TimerName(int t)
{
    static const char* names[TIMER_COUNT] = { "distance fields", "level classify", "prev positions", "zombie grid",
        "human grid", "human briefs", "human update", "zombie fine grid", "zombie update", "body separation", "sounds", "combat",
        "post", "social" };
    return names[t];
}

// Sections of the parallel entity updates, timed per thread (CPU time summed over threads).
enum Section : int { S_H_START, S_H_SEE, S_H_PROTECT, S_H_EVADE, S_H_SHELTER, S_H_GOAL, S_H_FLEE, S_Z_SEE, S_Z_MOVE, SECTION_COUNT };
inline const char* SectionName(int s)
{
    static const char* names[SECTION_COUNT] = { "human: needs+scavenge", "human: see zombies", "human: protect",
        "human: evade/cover", "human: run to shelter", "human: pursue goal", "human: flee", "zombie: detect", "zombie: move" };
    return names[s];
}

struct ThreadCounts {
    std::array<uint64_t, SITE_COUNT> Queries{}, Cells{}, Candidates{};
    std::array<uint64_t, SECTION_COUNT> Ns{}, Calls{};
};

struct State {
    std::atomic<bool> Enabled{ false };
    std::mutex Mutex;
    std::vector<std::unique_ptr<ThreadCounts>> Threads;
    std::array<double, TIMER_COUNT> Ms{};          // Sim thread only
    uint64_t Ticks = 0, TickEntities = 0;          // Ticks run and entities updated in them
    uint64_t GridBuilds = 0, GridItems = 0;
};
inline State& Get() { static State s; return s; }
inline bool On() { return Get().Enabled.load(std::memory_order_relaxed); }

inline ThreadCounts& Local()
{
    thread_local ThreadCounts* p = nullptr;
    if (!p) {
        State& s = Get();
        std::lock_guard<std::mutex> lock(s.Mutex);
        s.Threads.push_back(std::make_unique<ThreadCounts>());
        p = s.Threads.back().get();
    }
    return *p;
}

inline void CountQuery(int site, uint64_t cells, uint64_t candidates)
{
    ThreadCounts& t = Local();
    t.Queries[site]++; t.Cells[site] += cells; t.Candidates[site] += candidates;
}

inline ThreadCounts Totals()
{
    State& s = Get();
    std::lock_guard<std::mutex> lock(s.Mutex);
    ThreadCounts sum;
    for (auto& t : s.Threads)
    {
        for (int i = 0; i < SITE_COUNT; ++i) { sum.Queries[i] += t->Queries[i]; sum.Cells[i] += t->Cells[i]; sum.Candidates[i] += t->Candidates[i]; }
        for (int i = 0; i < SECTION_COUNT; ++i) { sum.Ns[i] += t->Ns[i]; sum.Calls[i] += t->Calls[i]; }
    }
    return sum;
}

// Adds the time from construction to destruction to a timer (sim thread only).
struct Scope {
    int T; std::chrono::steady_clock::time_point Start;
    explicit Scope(int t) : T(t), Start(On() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point()) {}
    ~Scope() { if (On()) Get().Ms[T] += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count(); }
};

// Times a section of an entity update on the calling thread.
struct Section_ {
    int S; std::chrono::steady_clock::time_point Start; bool Active;
    explicit Section_(int s) : S(s), Active(On()) { if (Active) Start = std::chrono::steady_clock::now(); }
    ~Section_() { Stop(); }
    void Stop()
    {
        if (!Active) return;
        Active = false;
        ThreadCounts& t = Local();
        t.Ns[S] += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - Start).count();
        t.Calls[S]++;
    }
};

}  // namespace SimProfile
