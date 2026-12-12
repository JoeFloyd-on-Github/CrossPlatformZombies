#pragma once
// Minimal in-process sampling profiler for zsim (CPZ_SAMPLE=1, Linux only). A SIGPROF timer on process CPU time
// interrupts whichever thread is running; the handler records its call stack. At exit the stacks are symbolised
// with addr2line and printed as "self" (top frame) and "total" (anywhere on the stack) shares, per function.
// For machines where perf is unavailable (perf_event_paranoid, no root). Build with frame pointers or unwind
// tables (RelWithDebInfo) for useful stacks.
#if defined(__linux__)
#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <cxxabi.h>
#include <execinfo.h>
#include <link.h>
#include <map>
#include <set>
#include <string>
#include <sys/time.h>
#include <unistd.h>
#include <vector>

namespace SampleProfiler {

constexpr int kDepth = 24;
constexpr int kMaxSamples = 400000;
struct Sample { int N; void* Pc[kDepth]; };
inline Sample* g_Samples = nullptr;
inline std::atomic<int> g_Count{ 0 };

inline void Handler(int)
{
    const int i = g_Count.fetch_add(1, std::memory_order_relaxed);
    if (i >= kMaxSamples) return;
    Sample& s = g_Samples[i];
    s.N = backtrace(s.Pc, kDepth);
}

inline void Start(int hz = 997)
{
    g_Samples = (Sample*)std::calloc(kMaxSamples, sizeof(Sample));
    void* warm[4];
    backtrace(warm, 4);   // Loads libgcc before the first signal (not async-signal-safe the first time)
    struct sigaction sa {};
    sa.sa_handler = Handler;
    sa.sa_flags = SA_RESTART;
    sigaction(SIGPROF, &sa, nullptr);
    itimerval t {};
    t.it_interval.tv_usec = 1000000 / hz;
    t.it_value = t.it_interval;
    setitimer(ITIMER_PROF, &t, nullptr);
}

inline uintptr_t ExeBase()
{
    uintptr_t base = 0;
    dl_iterate_phdr([](dl_phdr_info* info, size_t, void* data) {
        if (info->dlpi_name == nullptr || info->dlpi_name[0] == 0) { *(uintptr_t*)data = info->dlpi_addr; return 1; }
        return 0;
    }, &base);
    return base;
}

inline void Report(int top = 40)
{
    itimerval off {};
    setitimer(ITIMER_PROF, &off, nullptr);
    const int n = (std::min)(g_Count.load(), kMaxSamples);
    if (n == 0) return;
    const uintptr_t base = ExeBase();
    char exe[4096] = {};
    if (readlink("/proc/self/exe", exe, sizeof exe - 1) <= 0) return;
    // Symbolise every distinct address in one addr2line run.
    std::set<uintptr_t> addrs;
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < g_Samples[i].N; ++k) addrs.insert((uintptr_t)g_Samples[i].Pc[k] - base - (k ? 1 : 0));
    char tmp[] = "/tmp/zsim_sample_XXXXXX";
    const int fd = mkstemp(tmp);
    if (fd < 0) return;
    FILE* f = fdopen(fd, "w");
    for (uintptr_t a : addrs) std::fprintf(f, "%#lx\n", (unsigned long)a);
    std::fclose(f);
    const std::string cmd = std::string("addr2line -f -C -e '") + exe + "' < " + tmp;
    FILE* p = popen(cmd.c_str(), "r");
    std::map<uintptr_t, std::string> name;
    char line[8192];
    for (uintptr_t a : addrs) {
        if (!p || !std::fgets(line, sizeof line, p)) break;
        std::string fn = line;
        fn.erase(fn.find_last_not_of("\r\n") + 1);
        if (fn.size() > 110) fn = fn.substr(0, 110);
        if (!std::fgets(line, sizeof line, p)) break;   // file:line
        name[a] = fn;
    }
    if (p) pclose(p);
    std::remove(tmp);
    std::map<std::string, int> self, total;
    for (int i = 0; i < n; ++i) {
        std::set<std::string> seen;
        for (int k = 0; k < g_Samples[i].N; ++k) {
            const auto it = name.find((uintptr_t)g_Samples[i].Pc[k] - base - (k ? 1 : 0));
            std::string fn = it == name.end() ? "??" : it->second;
            if (fn == "??") {
                Dl_info di {};
                if (dladdr(g_Samples[i].Pc[k], &di) && di.dli_sname) {
                    int st = 0;
                    char* dm = abi::__cxa_demangle(di.dli_sname, nullptr, nullptr, &st);
                    fn = std::string(st == 0 && dm ? dm : di.dli_sname).substr(0, 110);
                    std::free(dm);
                } else fn = std::string("(") + (di.dli_fname ? di.dli_fname : "?") + ")";
            }
            if (k == 2) self[fn]++;   // Frames 0-1 are the handler and the signal trampoline
            if (k >= 2 && seen.insert(fn).second) total[fn]++;
        }
    }
    auto print = [&](const char* title, const std::map<std::string, int>& m) {
        std::vector<std::pair<int, std::string>> v;
        for (auto& [k, c] : m) v.push_back({ c, k });
        std::sort(v.rbegin(), v.rend());
        std::fprintf(stderr, "\n%s (%d samples)\n", title, n);
        for (int i = 0; i < (int)v.size() && i < top; ++i) std::fprintf(stderr, "%6.2f%%  %s\n", 100.0 * v[i].first / n, v[i].second.c_str());
    };
    print("CPU samples by function, self", self);
    print("CPU samples by function, total (on the stack)", total);
}

}  // namespace SampleProfiler
#endif
