// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Benchmarks: telling the frames the OS took the thread away from (VM or
// desktop preemption, writeback after a rebuild, another program) from the
// framework's own cost. A frame over budget is the OS's when its thread CPU
// time (user + kernel, page faults included) is under three quarters of the
// budget and the thread was off the CPU: without the interruption it would
// have been on time. CPU time over that is always the framework's. Linux
// counts the switches; Windows has no per-thread switch count, so there the
// wall time spent off the CPU is the evidence (CPU time from the thread's
// cycle count: GetThreadTimes ticks at 15.6 ms).

#pragma once

#include <algorithm>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace mv_bench {

// What the calling thread used so far: CPU time and how often it left the CPU.
struct ThreadUse {
    double cpu_ms = -1.0; // -1: not measured on this platform
    long switches = 0;    // voluntary + involuntary context switches; -1: not counted
    long major_faults = 0;
    long minor_faults = 0; // Linux: pages first touched (zeroed or mapped) by the thread
    double steal_ms = -1.0; // Linux: time the hypervisor ran another guest, all CPUs; -1: unknown
};

#if defined(__linux__)
// The "steal" column of /proc/stat (VMs with a steal clock; 0 elsewhere), in
// milliseconds summed over all CPUs. A VM's vCPU that the host paused while
// this thread ran counts that time as the thread's CPU time, so a frame's
// CPU time alone cannot tell; its steal can.
inline double steal_ms_now() {
    std::FILE *f = std::fopen("/proc/stat", "r");
    if (f == nullptr) {
        return -1.0;
    }
    char line[512] = {};
    double ms = -1.0;
    if (std::fgets(line, sizeof(line), f) != nullptr && std::strncmp(line, "cpu ", 4) == 0) {
        unsigned long long v[8] = {};
        const char *p = line + 4;
        for (int i = 0; i < 8; ++i) {
            char *end = nullptr;
            v[i] = std::strtoull(p, &end, 10);
            if (end == p) {
                break;
            }
            p = end;
        }
        const long hz = sysconf(_SC_CLK_TCK);
        ms = hz > 0 ? static_cast<double>(v[7]) * 1000.0 / static_cast<double>(hz) : -1.0;
    }
    std::fclose(f);
    return ms;
}
#endif

#if defined(_WIN32)
// Cycles of thread CPU time per millisecond: QueryThreadCycleTime counts the
// invariant TSC while the thread runs. Measured once by spinning 3 x 10 ms;
// the fastest spin is the one the OS didn't interrupt.
inline double thread_cycles_per_ms() {
    static const double rate = [] {
        LARGE_INTEGER freq{};
        QueryPerformanceFrequency(&freq);
        double best = 0.0;
        for (int i = 0; i < 3; ++i) {
            LARGE_INTEGER q0{};
            LARGE_INTEGER q1{};
            ULONG64 c0 = 0;
            ULONG64 c1 = 0;
            QueryPerformanceCounter(&q0);
            QueryThreadCycleTime(GetCurrentThread(), &c0);
            do {
                QueryPerformanceCounter(&q1);
            } while (static_cast<double>(q1.QuadPart - q0.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart) <
                     10.0);
            QueryThreadCycleTime(GetCurrentThread(), &c1);
            const double ms = static_cast<double>(q1.QuadPart - q0.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
            best = std::max(best, static_cast<double>(c1 - c0) / ms);
        }
        return best;
    }();
    return rate;
}
#endif

inline ThreadUse thread_use() {
    ThreadUse u;
#if defined(_WIN32)
    ULONG64 cycles = 0;
    const double rate = thread_cycles_per_ms();
    if (rate > 0.0 && QueryThreadCycleTime(GetCurrentThread(), &cycles)) {
        u.cpu_ms = static_cast<double>(cycles) / rate;
        u.switches = -1;
    }
#elif defined(__linux__)
    timespec ts{};
    rusage ru{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0 && getrusage(RUSAGE_THREAD, &ru) == 0) {
        u.cpu_ms = static_cast<double>(ts.tv_sec) * 1.0e3 + static_cast<double>(ts.tv_nsec) / 1.0e6;
        u.switches = ru.ru_nvcsw + ru.ru_nivcsw;
        u.major_faults = ru.ru_majflt;
        u.minor_faults = ru.ru_minflt;
    }
    u.steal_ms = steal_ms_now();
#endif
    return u;
}

// More than this many stalls in one run still fails it.
constexpr size_t kMaxStalls = 3;

// True when a frame over `budget_ms` was the OS's doing (see above).
inline bool os_stall(bool over, double budget_ms, double wall_ms, const ThreadUse &u0, const ThreadUse &u1) {
    if (!over || u0.cpu_ms < 0.0 || u1.cpu_ms < 0.0) {
        return false;
    }
    const double cpu_ms = u1.cpu_ms - u0.cpu_ms;
    const bool switched = u0.switches < 0 || u1.switches > u0.switches || u1.major_faults > u0.major_faults;
    return cpu_ms < budget_ms * 0.75 && wall_ms - cpu_ms > 2.0 && switched;
}

} // namespace mv_bench
