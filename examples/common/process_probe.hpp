// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Process statistics for the budget checks of the framework-mode examples
// and benchmarks: CPU time, wakeups of every thread, private resident
// memory. Same measurements as examples/library_mode/hello_window.cpp
// (Windows: private working set, the Task Manager "Memory" column; Linux:
// Private_Dirty), so Library and Framework mode are judged alike.

#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#else
#include <dirent.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace mv_probe {

// ---- process statistics (budget checks) -----------------------------------

inline double process_cpu_seconds() {
#if defined(_WIN32)
    FILETIME create{};
    FILETIME exit{};
    FILETIME kernel{};
    FILETIME user{};
    GetProcessTimes(GetCurrentProcess(), &create, &exit, &kernel, &user);
    auto to_s = [](const FILETIME &t) {
        const ULONGLONG v = (static_cast<ULONGLONG>(t.dwHighDateTime) << 32U) | t.dwLowDateTime;
        return static_cast<double>(v) / 1.0e7;
    };
    return to_s(kernel) + to_s(user);
#else
    rusage u{};
    getrusage(RUSAGE_SELF, &u);
    return static_cast<double>(u.ru_utime.tv_sec + u.ru_stime.tv_sec) +
           static_cast<double>(u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1.0e6;
#endif
}

// Wakeups of every thread in the process (window thread, GPU restart
// thread, driver and compositor threads, timers): each time a thread that
// was blocked runs again. Frequent wakeups keep the CPU out of its deep
// sleep states even when the CPU time stays near 0%, so the budget counts
// them. Windows: per-thread context switches (NtQuerySystemInformation);
// Linux: voluntary context switches (a thread blocked, then woke), from
// getrusage for the total (exited threads included) and /proc per thread.
struct ThreadSample {
    unsigned long id = 0;
    std::string name;
    uint64_t switches = 0;
};
struct WakeupSnapshot {
    bool ok = false;
    uint64_t total = 0;
    uint64_t page_reads = 0; // times a thread waited for memory from the disk; each also counts as a wakeup
    std::vector<ThreadSample> threads;
};

// When a measurement found too many wakeups and nothing else, it is taken
// again, at most this many times in all. What the app does by itself comes
// back every time and still fails; what the system did once does not.
inline constexpr int kIdleMeasurements = 3;

#if defined(_WIN32)
// Documented layout of SYSTEM_THREAD_INFORMATION (winternl.h hides the
// context switch count in a reserved field).
struct NtThreadInfo {
    LARGE_INTEGER kernel_time;
    LARGE_INTEGER user_time;
    LARGE_INTEGER create_time;
    ULONG wait_time;
    PVOID start_address;
    HANDLE process_id;
    HANDLE thread_id;
    LONG priority;
    LONG base_priority;
    ULONG context_switches;
    ULONG thread_state;
    ULONG wait_reason;
};
static_assert(sizeof(NtThreadInfo) == (sizeof(void *) == 8 ? 0x50 : 0x40), "SYSTEM_THREAD_INFORMATION layout");

inline std::string thread_name(unsigned long id) {
    using GetDescription = HRESULT(WINAPI *)(HANDLE, PWSTR *);
    static const auto get = reinterpret_cast<GetDescription>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription")));
    std::string out;
    HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, id);
    if (h == nullptr) {
        return out;
    }
    PWSTR desc = nullptr;
    if (get != nullptr && SUCCEEDED(get(h, &desc)) && desc != nullptr) {
        for (const wchar_t *c = desc; *c != 0; ++c) {
            out.push_back(*c < 128 ? static_cast<char>(*c) : '?');
        }
        LocalFree(desc);
    }
    CloseHandle(h);
    return out;
}
#endif

inline WakeupSnapshot wakeup_snapshot(bool with_names) {
    WakeupSnapshot snap;
#if defined(_WIN32)
    using Query = LONG(WINAPI *)(int, PVOID, ULONG, PULONG);
    static const auto query = reinterpret_cast<Query>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation")));
    if (query == nullptr) {
        return snap;
    }
    constexpr int kSystemProcessInformation = 5;
    constexpr LONG kInfoLengthMismatch = static_cast<LONG>(0xC0000004L);
    // Offsets in SYSTEM_PROCESS_INFORMATION (documented layout).
    constexpr size_t kPidOffset = sizeof(void *) == 8 ? 0x50 : 0x44;
    constexpr size_t kThreadsOffset = sizeof(void *) == 8 ? 0x100 : 0xB8;
    std::vector<unsigned char> buffer(512 * 1024);
    LONG status = kInfoLengthMismatch;
    for (int attempt = 0; attempt < 8 && status == kInfoLengthMismatch; ++attempt) {
        ULONG needed = 0;
        status = query(kSystemProcessInformation, buffer.data(), static_cast<ULONG>(buffer.size()), &needed);
        if (status == kInfoLengthMismatch) {
            buffer.resize(std::max<size_t>(buffer.size() * 2, static_cast<size_t>(needed) + 64U * 1024U));
        }
    }
    if (status < 0) {
        return snap;
    }
    const auto self = static_cast<uintptr_t>(GetCurrentProcessId());
    size_t offset = 0;
    for (;;) {
        const unsigned char *entry = buffer.data() + offset;
        ULONG next = 0;
        ULONG count = 0;
        HANDLE pid = nullptr;
        std::memcpy(&next, entry, sizeof(next));
        std::memcpy(&count, entry + 4, sizeof(count));
        std::memcpy(&pid, entry + kPidOffset, sizeof(pid));
        if (reinterpret_cast<uintptr_t>(pid) == self) {
            for (ULONG i = 0; i < count; ++i) {
                NtThreadInfo t{};
                std::memcpy(&t, entry + kThreadsOffset + i * sizeof(NtThreadInfo), sizeof(t));
                ThreadSample sample;
                sample.id = static_cast<unsigned long>(reinterpret_cast<uintptr_t>(t.thread_id));
                sample.switches = t.context_switches;
                snap.total += sample.switches;
                snap.threads.push_back(std::move(sample));
            }
            ULONG page_reads = 0;
            std::memcpy(&page_reads, entry + 0x10, sizeof(page_reads)); // HardFaultCount
            snap.page_reads = page_reads;
            snap.ok = true;
            break;
        }
        if (next == 0) {
            break;
        }
        offset += next;
    }
    if (with_names) {
        for (ThreadSample &t : snap.threads) {
            t.name = thread_name(t.id);
        }
    }
#else
    rusage u{};
    if (getrusage(RUSAGE_SELF, &u) != 0) {
        return snap;
    }
    snap.total = static_cast<uint64_t>(u.ru_nvcsw);
    snap.page_reads = static_cast<uint64_t>(u.ru_majflt);
    snap.ok = true;
    DIR *dir = opendir("/proc/self/task");
    if (dir == nullptr) {
        return snap;
    }
    while (const dirent *e = readdir(dir)) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') {
            continue;
        }
        ThreadSample sample;
        sample.id = std::strtoul(e->d_name, nullptr, 10);
        const std::string base = std::string("/proc/self/task/") + e->d_name;
        if (std::FILE *f = std::fopen((base + "/status").c_str(), "r")) {
            char line[256];
            while (std::fgets(line, sizeof(line), f) != nullptr) {
                if (std::strncmp(line, "voluntary_ctxt_switches:", 24) == 0) {
                    sample.switches = std::strtoull(line + 24, nullptr, 10);
                }
            }
            std::fclose(f);
        }
        if (with_names) {
            if (std::FILE *f = std::fopen((base + "/comm").c_str(), "r")) {
                char line[64] = {};
                if (std::fgets(line, sizeof(line), f) != nullptr) {
                    sample.name = line;
                    while (!sample.name.empty() && (sample.name.back() == '\n' || sample.name.back() == '\r')) {
                        sample.name.pop_back();
                    }
                }
                std::fclose(f);
            }
        }
        snap.threads.push_back(std::move(sample));
    }
    closedir(dir);
#endif
    return snap;
}

inline unsigned long current_thread_id() {
#if defined(_WIN32)
    return GetCurrentThreadId();
#else
    return static_cast<unsigned long>(gettid());
#endif
}

// Private resident memory in MB, measured the same way on both platforms.
// Windows: the private working set (Task Manager's "Memory" column).
// Linux: Private_Dirty from /proc/self/smaps_rollup. `shared_mb` receives
// the shareable rest of the resident set (library and driver code mapped
// from files, shared with other processes), reported but not budgeted.
inline double resident_mb(double *shared_mb) {
    *shared_mb = 0.0;
#if defined(_WIN32)
    // Walk the working set: pages without the "shareable" bit are the
    // private working set. (PROCESS_MEMORY_COUNTERS_EX2 would give it
    // directly, but returns 0 on some Windows Server builds.)
    constexpr double kMb = 1024.0 * 1024.0;
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const double page = static_cast<double>(info.dwPageSize);
    std::vector<ULONG_PTR> buffer(64 * 1024);
    for (int attempt = 0; attempt < 8; ++attempt) {
        const DWORD bytes = static_cast<DWORD>(buffer.size() * sizeof(ULONG_PTR));
        if (QueryWorkingSet(GetCurrentProcess(), buffer.data(), bytes) != FALSE) {
            // Layout: PSAPI_WORKING_SET_INFORMATION = count, then one
            // PSAPI_WORKING_SET_BLOCK per page; bit 8 is "Shared".
            const size_t count = std::min<size_t>(buffer[0], buffer.size() - 1);
            size_t private_pages = 0;
            for (size_t i = 1; i <= count; ++i) {
                private_pages += ((buffer[i] >> 8U) & 1U) == 0U ? 1U : 0U;
            }
            *shared_mb = static_cast<double>(count - private_pages) * page / kMb;
            return static_cast<double>(private_pages) * page / kMb;
        }
        if (GetLastError() != ERROR_BAD_LENGTH) {
            break;
        }
        buffer.resize(std::max<size_t>(buffer.size() * 2, static_cast<size_t>(buffer[0]) + 1024U));
    }
    PROCESS_MEMORY_COUNTERS pmc{}; // fallback: whole working set
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)) == FALSE) {
        return -1.0;
    }
    return static_cast<double>(pmc.WorkingSetSize) / kMb;
#else
    // Same split as Windows: private = pages only this process uses
    // (Private_Dirty: heap, anonymous memory, written library data);
    // shared = clean or shared file-backed pages (library code, fonts).
    std::FILE *f = std::fopen("/proc/self/smaps_rollup", "r");
    if (f == nullptr) {
        return -1.0;
    }
    char line[256];
    double rss_kb = -1.0;
    double private_kb = -1.0;
    while (std::fgets(line, sizeof(line), f) != nullptr) {
        if (std::strncmp(line, "Rss:", 4) == 0) {
            rss_kb = std::strtod(line + 4, nullptr);
        } else if (std::strncmp(line, "Private_Dirty:", 14) == 0) {
            private_kb = std::strtod(line + 14, nullptr);
        }
    }
    std::fclose(f);
    if (rss_kb < 0.0 || private_kb < 0.0) {
        return -1.0;
    }
    *shared_mb = (rss_kb - private_kb) / 1024.0;
    return private_kb / 1024.0;
#endif
}

// --mem-report: where the private working set lives, biggest first, so a

// Private memory only (MB), or -1 when it cannot be measured.
inline double private_mb() {
    double shared = 0.0;
    return resident_mb(&shared);
}

} // namespace mv_probe
