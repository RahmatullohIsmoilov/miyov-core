// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Library mode (Layer 1 only): a borderless macOS-style window driven by a
// caller-owned `while (mv_poll_events())` loop.
//
//   * traffic lights top-left (close / minimize / zoom through the window's
//     hit test, so Windows 11 shows snap layouts on the green button),
//   * translucent sidebar (acrylic on Windows 11, compositor alpha on Linux),
//   * draggable unified title bar (double-click toggles maximize, Aero Snap),
//   * 8-edge resizing, per-monitor DPI.
//
// The loop animates at up to 120 Hz while something moves (the sidebar
// selection slides) and otherwise blocks in mv_wait_events(MV_WAIT_FOREVER):
// 0% CPU when idle. Every change invalidates only the rect it affects.
//
// Usage: hello_window [--frames N] [--measure-idle SECONDS] [--exercise]
//                     [--animate SECONDS] [--opaque] [--verbose]
//   --frames N            close after N painted frames (CI smoke test)
//   --startup             exit as soon as the first frame is presented
//                         (bench.startup.library times process start to
//                         this exit, without the window teardown)
//   --startup-trace       --startup, and print where the time went: ms
//                         since the process was created (Windows; Linux to
//                         the clock tick) at each step up to the present
//   --measure-idle S      after the first frame and a 2 s settle, idle S
//                         seconds, then print CPU time, wakeups of all
//                         threads and private resident memory (Windows:
//                         private working set; Linux: Private_Dirty);
//                         exit 3 if over budget (< 20 MB private working
//                         set when idle, the Task Manager "Memory" column;
//                         0.5% CPU; at most 1 wakeup per second)
//   --exercise            with --measure-idle: first maximize, animate the
//                         sidebar, restore, twice, then measure (memory
//                         must come back down after real use, not only at
//                         startup)
//   --mem-report          with --measure-idle: list where the private memory
//                         lives (Windows), biggest allocations first
//   --memory-info-only    with --measure-idle: report memory without
//                         failing on it (CPU must still be ~0%); used by
//                         tools/mem_matrix.cmd to compare GPU settings
//   --animate S           cycle the sidebar selection for S seconds, print fps
//   --opaque              no translucency
//
// Memory: one second after the last painted frame the loop calls
// mv_canvas_trim(), which releases renderer caches and GPU driver staging
// memory that a maximize, resize or animation left behind. It calls it
// again after MIYOV_GPU_IDLE_RELEASE_SECONDS (default 10) of idle, and one
// second after the window is minimized or loses focus: then the Direct2D
// backend also releases the GPU device (the next frame draws on the CPU at
// once while the GPU comes back in the background). --verbose prints the
// renderer line whenever that changes, with the measured times.
//
// Text rendering arrives in Phase 2 (miyov-text), so labels are drawn as
// placeholder bars.

#include <miyov/miyov.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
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

namespace {

// ---- MIYOV_STARTUP_REPORT ------------------------------------------------------

// bench_framework --startup sets MIYOV_STARTUP_REPORT=<file>: the first
// presented frame writes the steady clock's time there (the same clock in
// every process), so the benchmark stops at that frame, not at the exit.
void write_startup_stamp() {
    std::string path;
#if defined(_MSC_VER)
    char *env = nullptr;
    size_t len = 0;
    if (_dupenv_s(&env, &len, "MIYOV_STARTUP_REPORT") == 0 && env != nullptr) {
        path = env;
    }
    std::free(env);
#else
    if (const char *env = std::getenv("MIYOV_STARTUP_REPORT")) {
        path = env;
    }
#endif
    if (path.empty()) {
        return;
    }
    const auto ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch());
    std::ofstream out(path, std::ios::trunc);
    out << static_cast<long long>(ns.count()) << "\n";
}

// ---- --startup-trace ----------------------------------------------------------

// Milliseconds since the OS created this process.
double ms_since_process_start() {
#if defined(_WIN32)
    FILETIME created{};
    FILETIME unused1{};
    FILETIME unused2{};
    FILETIME unused3{};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &unused1, &unused2, &unused3)) {
        return -1.0;
    }
    FILETIME now{};
    GetSystemTimePreciseAsFileTime(&now);
    const auto ticks = [](const FILETIME &f) {
        return (static_cast<uint64_t>(f.dwHighDateTime) << 32U) | f.dwLowDateTime;
    };
    return static_cast<double>(ticks(now) - ticks(created)) / 1.0e4; // 100 ns units
#else
    // Field 22 of /proc/self/stat: start time in clock ticks since boot.
    FILE *f = std::fopen("/proc/self/stat", "r");
    if (f == nullptr) {
        return -1.0;
    }
    char buf[1024] = {};
    const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
    std::fclose(f);
    buf[n] = '\0';
    const char *p = std::strrchr(buf, ')'); // the name may hold spaces
    unsigned long long start = 0;
    if (p == nullptr || std::sscanf(p + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %*u %*u %*d %*d %*d %*d %*d %*d %llu",
                                    &start) != 1) {
        return -1.0;
    }
    timespec boot{};
    clock_gettime(CLOCK_BOOTTIME, &boot);
    const double hz = static_cast<double>(sysconf(_SC_CLK_TCK));
    return (static_cast<double>(boot.tv_sec) + static_cast<double>(boot.tv_nsec) / 1.0e9 -
            static_cast<double>(start) / hz) * 1000.0;
#endif
}

struct StartupTrace {
    bool on = false;
    struct Mark {
        const char *what;
        double ms;
    };
    Mark marks[12] = {};
    int count = 0;
    void mark(const char *what) {
        if (on && count < 12) {
            marks[count++] = Mark{what, ms_since_process_start()};
        }
    }
    void print() const {
        if (!on) {
            return;
        }
        std::printf("startup trace (ms since the process was created):\n");
        double prev = 0.0;
        for (int i = 0; i < count; ++i) {
            std::printf("  %-34s %7.1f ms  (+%.1f)\n", marks[i].what, marks[i].ms, marks[i].ms - prev);
            prev = marks[i].ms;
        }
        std::fflush(stdout);
    }
};
StartupTrace g_trace;

using Clock = std::chrono::steady_clock;

// ---- process statistics (budget checks) -----------------------------------

double process_cpu_seconds() {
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
    std::vector<ThreadSample> threads;
};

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

std::string thread_name(unsigned long id) {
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

// Windows: the messages the window thread handled during the idle
// measurement, so a wakeup over budget names its cause. A thread hook sees
// every message sent to the thread's windows (WH_CALLWNDPROC: from this
// thread, another thread or another process) and every posted message it
// removes from its queue (WH_GETMESSAGE). The hooks run inside the message
// handling the thread does anyway: they add no wakeups of their own.
#if defined(_WIN32)
struct MessageCount {
    UINT message = 0;
    bool sent = false;           // SendMessage (else posted)
    bool from_elsewhere = false; // sent by another thread or process
    unsigned count = 0;
};
std::vector<MessageCount> g_messages;
HHOOK g_sent_hook = nullptr;
HHOOK g_posted_hook = nullptr;

void tally_message(UINT message, bool sent, bool from_elsewhere) {
    for (MessageCount &m : g_messages) {
        if (m.message == message && m.sent == sent && m.from_elsewhere == from_elsewhere) {
            ++m.count;
            return;
        }
    }
    try {
        g_messages.push_back(MessageCount{message, sent, from_elsewhere, 1U});
    } catch (...) {
    }
}

LRESULT CALLBACK on_sent_message(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HC_ACTION) {
        const auto *cwp = reinterpret_cast<const CWPSTRUCT *>(lparam);
        tally_message(cwp->message, true, wparam == 0); // wparam: sent by this thread
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

LRESULT CALLBACK on_posted_message(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HC_ACTION && wparam == PM_REMOVE) {
        const auto *msg = reinterpret_cast<const MSG *>(lparam);
        tally_message(msg->message, false, false);
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

void start_message_tally() {
    g_messages.clear();
    const DWORD thread = GetCurrentThreadId();
    g_sent_hook = SetWindowsHookExW(WH_CALLWNDPROC, on_sent_message, nullptr, thread);
    g_posted_hook = SetWindowsHookExW(WH_GETMESSAGE, on_posted_message, nullptr, thread);
}

std::string message_name(UINT message) {
    struct Known {
        UINT id;
        const char *name;
    };
    static const Known known[] = {
        {0x0001, "WM_CREATE"},           {0x0005, "WM_SIZE"},
        {0x0006, "WM_ACTIVATE"},         {0x0007, "WM_SETFOCUS"},
        {0x0008, "WM_KILLFOCUS"},        {0x000F, "WM_PAINT"},
        {0x0014, "WM_ERASEBKGND"},       {0x001A, "WM_SETTINGCHANGE"},
        {0x001C, "WM_ACTIVATEAPP"},      {0x001E, "WM_TIMECHANGE"},
        {0x0020, "WM_SETCURSOR"},        {0x0024, "WM_GETMINMAXINFO"},
        {0x003D, "WM_GETOBJECT"},        {0x0046, "WM_WINDOWPOSCHANGING"},
        {0x0047, "WM_WINDOWPOSCHANGED"}, {0x0048, "WM_POWER"},
        {0x007E, "WM_DISPLAYCHANGE"},    {0x0081, "WM_NCCREATE"},
        {0x0083, "WM_NCCALCSIZE"},       {0x0084, "WM_NCHITTEST"},
        {0x0085, "WM_NCPAINT"},          {0x0086, "WM_NCACTIVATE"},
        {0x00AE, "WM_NCUAHDRAWCAPTION"}, {0x00AF, "WM_NCUAHDRAWFRAME"},
        {0x0113, "WM_TIMER"},            {0x0200, "WM_MOUSEMOVE"},
        {0x0218, "WM_POWERBROADCAST"},   {0x0219, "WM_DEVICECHANGE"},
        {0x0281, "WM_IME_SETCONTEXT"},   {0x0282, "WM_IME_NOTIFY"},
        {0x02A3, "WM_MOUSELEAVE"},       {0x02B1, "WM_WTSSESSION_CHANGE"},
        {0x02E0, "WM_DPICHANGED"},       {0x031A, "WM_THEMECHANGED"},
        {0x031E, "WM_DWMCOMPOSITIONCHANGED"}, {0x031F, "WM_DWMNCRENDERINGCHANGED"},
        {0x0320, "WM_DWMCOLORIZATIONCOLORCHANGED"}, {0x0321, "WM_DWMWINDOWMAXIMIZEDCHANGE"},
    };
    for (const Known &k : known) {
        if (k.id == message) {
            return k.name;
        }
    }
    char buf[160];
    if (message >= 0xC000U && message <= 0xFFFFU) {
        // A registered message (RegisterWindowMessage): its name is the atom's.
        wchar_t wide[96] = {0};
        if (GetClipboardFormatNameW(message, wide, 96) > 0) {
            char utf8[96] = {0};
            WideCharToMultiByte(CP_UTF8, 0, wide, -1, utf8, static_cast<int>(sizeof(utf8)), nullptr, nullptr);
            std::snprintf(buf, sizeof(buf), "registered 0x%04X \"%s\"", message, utf8);
            return buf;
        }
    }
    std::snprintf(buf, sizeof(buf), "0x%04X%s", message, message >= 0x0400U && message < 0x8000U ? " (WM_USER+)" : "");
    return buf;
}

void print_message_tally() {
    if (g_sent_hook != nullptr) {
        UnhookWindowsHookEx(g_sent_hook);
        g_sent_hook = nullptr;
    }
    if (g_posted_hook != nullptr) {
        UnhookWindowsHookEx(g_posted_hook);
        g_posted_hook = nullptr;
    }
    if (g_messages.empty()) {
        std::printf("  window thread messages: none (its wakeups were not window messages)\n");
        return;
    }
    std::printf("  window thread messages:");
    const char *sep = " ";
    for (const MessageCount &m : g_messages) {
        std::printf("%s%s x%u (%s)", sep, message_name(m.message).c_str(), m.count,
                    !m.sent ? "posted" : (m.from_elsewhere ? "sent by another thread or process" : "sent by this thread"));
        sep = ", ";
    }
    std::printf("\n");
}
#endif

WakeupSnapshot wakeup_snapshot(bool with_names) {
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

unsigned long current_thread_id() {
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
double resident_mb(double *shared_mb) {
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
// memory regression can be traced to a heap, a driver or our own code.
void print_memory_report() {
#if defined(_WIN32)
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const size_t page = info.dwPageSize;
    std::vector<ULONG_PTR> buffer(64 * 1024);
    bool ok = false;
    for (int attempt = 0; attempt < 8 && !ok; ++attempt) {
        const DWORD bytes = static_cast<DWORD>(buffer.size() * sizeof(ULONG_PTR));
        ok = QueryWorkingSet(GetCurrentProcess(), buffer.data(), bytes) != FALSE;
        if (!ok) {
            buffer.resize(std::max<size_t>(buffer.size() * 2, static_cast<size_t>(buffer[0]) + 1024U));
        }
    }
    if (!ok) {
        std::printf("  memory report: QueryWorkingSet failed\n");
        return;
    }
    std::vector<uintptr_t> pages;
    const size_t count = std::min<size_t>(buffer[0], buffer.size() - 1);
    for (size_t i = 1; i <= count; ++i) {
        if (((buffer[i] >> 8U) & 1U) == 0U) {
            pages.push_back(static_cast<uintptr_t>(buffer[i]) & ~static_cast<uintptr_t>(0xFFF));
        }
    }
    std::sort(pages.begin(), pages.end());
    std::vector<HANDLE> heaps(64);
    heaps.resize(GetProcessHeaps(static_cast<DWORD>(heaps.size()), heaps.data()));
    struct Group {
        uintptr_t base;
        DWORD type;
        size_t bytes;
    };
    std::vector<Group> groups;
    MEMORY_BASIC_INFORMATION mbi{};
    uintptr_t region_end = 0;
    for (const uintptr_t addr : pages) {
        if (addr >= region_end) {
            if (VirtualQuery(reinterpret_cast<const void *>(addr), &mbi, sizeof(mbi)) == 0) {
                continue;
            }
            region_end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        }
        const auto base = reinterpret_cast<uintptr_t>(mbi.AllocationBase);
        if (groups.empty() || groups.back().base != base) {
            groups.push_back(Group{base, mbi.Type, 0});
        }
        groups.back().bytes += page;
    }
    std::sort(groups.begin(), groups.end(), [](const Group &a, const Group &b) { return a.bytes > b.bytes; });
    std::printf("  memory report (private working set by allocation, biggest first):\n");
    for (size_t i = 0; i < groups.size() && i < 15; ++i) {
        const Group &g = groups[i];
        char what[MAX_PATH + 32] = "private memory (VirtualAlloc: driver, D3D, DComp)";
        if (g.type == MEM_IMAGE) {
            char path[MAX_PATH] = {};
            GetModuleFileNameA(reinterpret_cast<HMODULE>(g.base), path, MAX_PATH);
            const char *name = std::strrchr(path, '\\');
            std::snprintf(what, sizeof(what), "module data: %s", name != nullptr ? name + 1 : path);
        } else if (g.type == MEM_MAPPED) {
            std::snprintf(what, sizeof(what), "mapped section (shared GPU or file memory)");
        } else if (std::find(heaps.begin(), heaps.end(), reinterpret_cast<HANDLE>(g.base)) != heaps.end()) {
            std::snprintf(what, sizeof(what), "heap (malloc/new and system heaps)");
        }
        std::printf("    %7.2f MB  at %p  %s\n", static_cast<double>(g.bytes) / (1024.0 * 1024.0),
                    reinterpret_cast<void *>(g.base), what);
    }
    std::printf("  (%zu allocations hold private pages in total)\n", groups.size());
#else
    std::printf("  memory report: see /proc/%d/smaps for a breakdown on Linux\n", static_cast<int>(getpid()));
#endif
}

// ---- layout (logical pixels) ------------------------------------------------

constexpr int32_t kInitialWidth = 880;
constexpr int32_t kInitialHeight = 560;
constexpr float kTitleBarHeight = 52.0f;
constexpr float kSidebarWidth = 220.0f;
constexpr float kLightRadius = 6.0f;
constexpr float kLightX0 = 20.0f;
constexpr float kLightSpacing = 20.0f;
constexpr float kLightY = 26.0f;
constexpr float kRowTop = 60.0f;
constexpr float kRowHeight = 30.0f;
constexpr int kRowCount = 7;
constexpr float kWindowRadius = 10.0f;
constexpr double kFramePeriod = 1.0 / 120.0;
constexpr double kSlideSeconds = 0.18;

mv_color rgba(float r, float g, float b, float a = 1.0f) { return mv_color{r, g, b, a}; }
mv_color hex(uint32_t v, float a = 1.0f) {
    return mv_color{static_cast<float>((v >> 16U) & 0xFFU) / 255.0f,
                    static_cast<float>((v >> 8U) & 0xFFU) / 255.0f,
                    static_cast<float>(v & 0xFFU) / 255.0f, a};
}
mv_corner_radii radii(float tl, float tr, float br, float bl) { return mv_corner_radii{tl, tr, br, bl}; }
mv_corner_radii radii(float r) { return mv_corner_radii{r, r, r, r}; }

void fill(mv_canvas *c, const mv_rect &r, const mv_corner_radii &k, mv_color color) {
    mv_canvas_fill_rounded_rect(c, &r, &k, color);
}

void shadow(mv_canvas *c, const mv_rect &r, const mv_corner_radii &k, float blur, mv_point offset,
            mv_color color) {
    mv_canvas_draw_rounded_shadow(c, &r, &k, blur, offset, color);
}

bool contains(const mv_rect &r, mv_point p) {
    return p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height;
}

mv_rect lights_rect() {
    return mv_rect{kLightX0 - kLightRadius - 4.0f, kLightY - kLightRadius - 4.0f,
                   2.0f * kLightSpacing + 2.0f * kLightRadius + 8.0f, 2.0f * kLightRadius + 8.0f};
}

mv_rect light_rect(int i) {
    const float cx = kLightX0 + static_cast<float>(i) * kLightSpacing;
    return mv_rect{cx - kLightRadius, kLightY - kLightRadius, 2.0f * kLightRadius, 2.0f * kLightRadius};
}

mv_rect row_rect(int i) {
    return mv_rect{10.0f, kRowTop + static_cast<float>(i) * kRowHeight, kSidebarWidth - 20.0f,
                   kRowHeight - 4.0f};
}

mv_rect rows_area() {
    return mv_rect{0.0f, kRowTop - 2.0f, kSidebarWidth, static_cast<float>(kRowCount) * kRowHeight + 4.0f};
}

double ease_out(double t) {
    const double u = 1.0 - std::clamp(t, 0.0, 1.0);
    return 1.0 - u * u * u;
}

// ---- application -------------------------------------------------------------

struct App {
    mv_window *window = nullptr;
    mv_canvas *canvas = nullptr;
    bool want_transparency = true;
    bool os_rounds_corners = false; // Windows 11 DWM rounds the frame for us
    bool verbose = false;
    bool failed = false;

    int frames = 0;
    int input_events = 0; // mouse and keyboard, for --measure-idle
    int mouse_moves = 0;
    Clock::time_point last_frame_at{};
    int mouse_leaves = 0;
    int mouse_buttons = 0;
    int keys = 0;
    int trims = 0;
    int max_frames = 0;
    bool exit_after_first_frame = false;

    int hovered_light = -1; // 0 close, 1 minimize, 2 zoom
    bool lights_hover = false;
    int hovered_row = -1;
    bool saw_first_resize = false;
    bool trim_pending = false;
    Clock::time_point trim_at{};
    bool long_trim_pending = false; // the idle trim that may release the GPU
    Clock::time_point long_trim_at{};
    double gpu_release_after = 10.0; // MIYOV_GPU_IDLE_RELEASE_SECONDS, < 0 = off
    std::string renderer_line;

    void print_renderer_if_changed() {
        const char *now = mv_canvas_backend_description(canvas);
        if (verbose && now != nullptr && renderer_line != now) {
            renderer_line = now;
            std::printf("renderer: %s\n", now);
        }
    }

    // Trim soon (window minimized or in the background).
    void trim_soon() {
        const Clock::time_point at = Clock::now() + std::chrono::seconds(1);
        if (!trim_pending || at < trim_at) {
            trim_pending = true;
            trim_at = at;
        }
    }
    int selected_row = 0;
    double sel_from = 0.0;
    double sel_to = 0.0;
    double sel_y = 0.0;
    Clock::time_point sel_start{};
    bool sliding = false;

    // --animate
    double animate_seconds = 0.0;
    Clock::time_point animate_until{};
    Clock::time_point next_auto_step{};
    int animated_frames = 0;
    Clock::time_point animate_started{};

    bool animating() const { return sliding || animate_seconds > 0.0; }

    void select(int row, Clock::time_point now) {
        if (row == selected_row && !sliding) {
            return;
        }
        selected_row = row;
        sel_from = sel_y;
        sel_to = static_cast<double>(row);
        sel_start = now;
        sliding = true;
    }

    // Advance animations; invalidate only what moved.
    void tick(Clock::time_point now) {
        if (animate_seconds > 0.0) {
            if (now >= animate_until) {
                const double secs = std::chrono::duration<double>(now - animate_started).count();
                std::printf("animated %d frames in %.2f s: %.1f fps\n", animated_frames, secs,
                            static_cast<double>(animated_frames) / secs);
                animate_seconds = 0.0;
                mv_window_request_close(window);
                return;
            }
            if (now >= next_auto_step) {
                select((selected_row + 1) % kRowCount, now);
                next_auto_step = now + std::chrono::milliseconds(static_cast<int>(kSlideSeconds * 1000.0));
            }
        }
        if (sliding) {
            const double t = std::chrono::duration<double>(now - sel_start).count() / kSlideSeconds;
            sel_y = sel_from + (sel_to - sel_from) * ease_out(t);
            if (t >= 1.0) {
                sel_y = sel_to;
                sliding = false;
            }
            const mv_rect area = rows_area();
            mv_window_invalidate_rect(window, &area);
        }
    }

    void update_hover(mv_point p) {
        int light = -1;
        for (int i = 0; i < 3; ++i) {
            if (contains(light_rect(i), p)) {
                light = i;
            }
        }
        const bool group = contains(lights_rect(), p);
        if (light != hovered_light || group != lights_hover) {
            hovered_light = light;
            lights_hover = group;
            const mv_rect r = lights_rect();
            mv_window_invalidate_rect(window, &r);
        }
        int row = -1;
        for (int i = 0; i < kRowCount; ++i) {
            if (contains(row_rect(i), p)) {
                row = i;
            }
        }
        if (row != hovered_row) {
            // Repaint only the row losing and the row gaining the hover.
            for (int changed : {hovered_row, row}) {
                if (changed >= 0) {
                    const mv_rect r = row_rect(changed);
                    mv_window_invalidate_rect(window, &r);
                }
            }
            hovered_row = row;
        }
    }

    void paint(const mv_irect &damage);
};

void App::paint(const mv_irect &damage) {
    int32_t w_i = 0;
    int32_t h_i = 0;
    mv_window_get_size(window, &w_i, &h_i);
    const auto w = static_cast<float>(w_i);
    const auto h = static_cast<float>(h_i);
    const bool translucent = want_transparency && mv_canvas_supports_transparency(canvas);
    const bool maximized = mv_window_is_maximized(window);
    const bool focused = mv_window_is_focused(window);
    // Round the window ourselves only where the OS does not.
    const float wr = (translucent && !os_rounds_corners && !maximized) ? kWindowRadius : 0.0f;

    if (frames == 0) {
        g_trace.mark("first paint event");
    }
    if (mv_canvas_begin_frame(canvas, &damage) != MV_OK) {
        failed = true;
        return;
    }
    if (frames == 0) {
        g_trace.mark("frame begun (swap chain ready)");
    }
    mv_canvas_clear(canvas, translucent ? rgba(0, 0, 0, 0) : hex(0xECECEF));

    // Sidebar (translucent) and content (opaque).
    const mv_rect sidebar{0.0f, 0.0f, kSidebarWidth, h};
    const mv_rect content{kSidebarWidth, 0.0f, w - kSidebarWidth, h};
    // Over a blur (Windows 11 acrylic) a light tint is enough and lets the
    // colors behind come through; over an unblurred background (Linux
    // compositors, Windows 10) a denser tint keeps the sidebar readable.
    const float tint = mv_window_has_blur_backdrop(window) ? 0.35f : 0.62f;
    fill(canvas, sidebar, radii(wr, 0, 0, wr),
                                translucent ? rgba(0.94f, 0.94f, 0.96f, tint) : hex(0xE9E9EE));
    fill(canvas, content, radii(0, wr, wr, 0),
                                hex(0xFFFFFF));
    const float hairline = 1.0f / mv_window_get_dpi_scale(window);
    const mv_rect divider{kSidebarWidth - hairline, 0.0f, hairline, h};
    mv_canvas_fill_rect(canvas, &divider, rgba(0, 0, 0, 0.10f));
    const mv_rect title_line{kSidebarWidth, kTitleBarHeight - hairline, w - kSidebarWidth, hairline};
    mv_canvas_fill_rect(canvas, &title_line, rgba(0, 0, 0, 0.08f));

    // Traffic lights.
    const mv_color colors[3] = {hex(0xFF5F57), hex(0xFEBC2E), hex(0x28C840)};
    const mv_color rims[3] = {hex(0xE0443E), hex(0xDEA123), hex(0x1AAB29)};
    for (int i = 0; i < 3; ++i) {
        const mv_rect outer = light_rect(i);
        const mv_rect inner{outer.x + 0.5f, outer.y + 0.5f, outer.width - 1.0f, outer.height - 1.0f};
        const bool active = focused || lights_hover;
        fill(canvas, outer, radii(kLightRadius),
                                    active ? rims[i] : hex(0xD0D0D3));
        fill(canvas, inner, radii(kLightRadius - 0.5f),
                                    active ? colors[i] : hex(0xDCDCDF));
        if (lights_hover) {
            const float cx = outer.x + kLightRadius;
            const float cy = outer.y + kLightRadius;
            const mv_color glyph = rgba(0.0f, 0.0f, 0.0f, i == hovered_light ? 0.75f : 0.5f);
            if (i == 0) { // x: dots along both diagonals
                for (int k = -2; k <= 2; ++k) {
                    const float d = static_cast<float>(k) * 1.2f;
                    const mv_rect a{cx + d - 0.75f, cy + d - 0.75f, 1.5f, 1.5f};
                    const mv_rect b{cx + d - 0.75f, cy - d - 0.75f, 1.5f, 1.5f};
                    mv_canvas_fill_rect(canvas, &a, glyph);
                    mv_canvas_fill_rect(canvas, &b, glyph);
                }
            } else {
                const mv_rect bar{cx - 3.5f, cy - 0.75f, 7.0f, 1.5f};
                mv_canvas_fill_rect(canvas, &bar, glyph);
                if (i == 2) {
                    const mv_rect stem{cx - 0.75f, cy - 3.5f, 1.5f, 7.0f};
                    mv_canvas_fill_rect(canvas, &stem, glyph);
                }
            }
        }
    }

    // Sidebar rows: hover, sliding selection, placeholder icon + label.
    if (hovered_row >= 0 && hovered_row != selected_row) {
        const mv_rect r = row_rect(hovered_row);
        fill(canvas, r, radii(6), rgba(0, 0, 0, 0.06f));
    }
    {
        mv_rect sel = row_rect(0);
        sel.y = kRowTop + static_cast<float>(sel_y) * kRowHeight;
        fill(canvas, sel, radii(6),
                                    focused ? hex(0x0A84FF) : rgba(0, 0, 0, 0.12f));
    }
    for (int i = 0; i < kRowCount; ++i) {
        const mv_rect r = row_rect(i);
        const float cy = r.y + r.height * 0.5f;
        const bool on_selection = std::fabs(static_cast<double>(i) - sel_y) < 0.5;
        const mv_rect icon{r.x + 8.0f, cy - 8.0f, 16.0f, 16.0f};
        fill(canvas, icon, radii(4),
                                    on_selection && focused ? rgba(1, 1, 1, 0.9f) : hex(0x0A84FF, 0.85f));
        const mv_rect label{r.x + 32.0f, cy - 3.5f, 60.0f + static_cast<float>((i * 37) % 70), 7.0f};
        fill(canvas, label, radii(3.5f),
                                    on_selection && focused ? rgba(1, 1, 1, 0.85f) : rgba(0, 0, 0, 0.45f));
    }

    // Content, clipped to its own area.
    mv_canvas_push_clip(canvas, &content);
    {
        const float x0 = kSidebarWidth + 28.0f;
        const mv_rect title{x0, kTitleBarHeight * 0.5f - 5.0f, 140.0f, 10.0f};
        fill(canvas, title, radii(5), rgba(0, 0, 0, 0.7f));

        const float cw = std::max(120.0f, w - kSidebarWidth - 56.0f);
        const mv_rect banner{x0, kTitleBarHeight + 24.0f, cw, 132.0f};
        shadow(canvas, banner, radii(14), 28.0f,
                                      mv_point{0.0f, 10.0f}, rgba(0.04f, 0.1f, 0.3f, 0.28f));
        mv_canvas_push_clip(canvas, &banner);
        const mv_gradient_stop stops[3] = {{0.0f, hex(0x5E5CE6)}, {0.55f, hex(0x0A84FF)}, {1.0f, hex(0x64D2FF)}};
        mv_canvas_fill_linear_gradient(canvas, &banner, mv_point{banner.x, banner.y},
                                       mv_point{banner.x + banner.width, banner.y + banner.height}, stops, 3);
        mv_canvas_pop_clip(canvas);
        const mv_rect headline{banner.x + 24.0f, banner.y + 34.0f, 180.0f, 14.0f};
        fill(canvas, headline, radii(7), rgba(1, 1, 1, 0.92f));
        const mv_rect sub{banner.x + 24.0f, banner.y + 62.0f, 260.0f, 8.0f};
        fill(canvas, sub, radii(4), rgba(1, 1, 1, 0.6f));

        const float gap = 20.0f;
        const float card_w = (cw - 2.0f * gap) / 3.0f;
        const float card_y = banner.y + banner.height + 28.0f;
        for (int i = 0; i < 3; ++i) {
            const mv_rect card{x0 + static_cast<float>(i) * (card_w + gap), card_y, card_w, 150.0f};
            shadow(canvas, card, radii(12), 18.0f,
                                          mv_point{0.0f, 4.0f}, rgba(0, 0, 0, 0.14f));
            fill(canvas, card, radii(12), hex(0xFFFFFF));
            const mv_rect dot{card.x + 18.0f, card.y + 18.0f, 28.0f, 28.0f};
            fill(canvas, dot, radii(8), colors[i]);
            for (int line = 0; line < 3; ++line) {
                const mv_rect bar{card.x + 18.0f, card.y + 66.0f + static_cast<float>(line) * 20.0f,
                                  (card.width - 36.0f) * (line == 2 ? 0.55f : 0.9f), 7.0f};
                fill(canvas, bar, radii(3.5f),
                                            rgba(0, 0, 0, line == 0 ? 0.55f : 0.22f));
            }
        }
    }
    mv_canvas_pop_clip(canvas);

    if (frames == 0) {
        g_trace.mark("frame drawn");
    }
    if (mv_canvas_end_frame(canvas) != MV_OK) {
        failed = true;
    }
    if (frames == 0) {
        g_trace.mark("frame presented");
    }
    ++frames;
    last_frame_at = Clock::now();
    trim_pending = true;
    trim_at = Clock::now() + std::chrono::seconds(1);
    if (gpu_release_after >= 0.0) {
        long_trim_pending = true;
        long_trim_at = Clock::now() + std::chrono::duration_cast<Clock::duration>(
                                          std::chrono::duration<double>(gpu_release_after + 0.5));
    }
    print_renderer_if_changed();
    if (animate_seconds > 0.0) {
        ++animated_frames;
    }
    if (verbose) {
        std::printf("frame %d  damage %dx%d @ (%d,%d)\n", frames, damage.width, damage.height, damage.x,
                    damage.y);
    }
    if (exit_after_first_frame) {
        write_startup_stamp();
        g_trace.print();
        std::_Exit(0); // the startup benchmark times process start to here
    }
    if (max_frames > 0) {
        if (frames >= max_frames) {
            mv_window_request_close(window);
        } else {
            mv_window_invalidate_rect(window, nullptr); // keep painting until N frames
        }
    }
}

uint32_t hit_test(mv_window *window, mv_point p, void *) {
    static const uint32_t buttons[3] = {MV_HIT_CLOSE, MV_HIT_MINIMIZE, MV_HIT_MAXIMIZE};
    for (int i = 0; i < 3; ++i) {
        mv_rect r = light_rect(i);
        r.x -= 2.0f; // a slightly larger target than the visible circle
        r.y -= 2.0f;
        r.width += 4.0f;
        r.height += 4.0f;
        if (contains(r, p)) {
            return buttons[i];
        }
    }
    // Resize edges first, then the title-bar drag region.
    return mv_window_default_hit_test(window, p);
}

bool on_event(const mv_event *ev, void *userdata) {
    App &app = *static_cast<App *>(userdata);
    if (ev->type == MV_EVENT_MOUSE_MOVE || ev->type == MV_EVENT_MOUSE_BUTTON || ev->type == MV_EVENT_KEY ||
        ev->type == MV_EVENT_MOUSE_LEAVE) {
        ++app.input_events;
        app.mouse_moves += ev->type == MV_EVENT_MOUSE_MOVE ? 1 : 0;
        app.mouse_leaves += ev->type == MV_EVENT_MOUSE_LEAVE ? 1 : 0;
        app.mouse_buttons += ev->type == MV_EVENT_MOUSE_BUTTON ? 1 : 0;
        app.keys += ev->type == MV_EVENT_KEY ? 1 : 0;
    }
    switch (ev->type) {
    case MV_EVENT_RESIZE: {
        mv_surface_desc surface{};
        surface.struct_size = sizeof(surface);
        mv_window_get_surface(app.window, &surface);
        if (mv_canvas_resize(app.canvas, &surface) != MV_OK) {
            app.failed = true;
        }
        const mv_rect title_bar{0.0f, 0.0f, static_cast<float>(ev->data.resize.width), kTitleBarHeight};
        mv_window_set_drag_regions(app.window, &title_bar, 1);
        if (app.verbose) {
            std::printf("resize %dx%d logical, %dx%d physical\n", ev->data.resize.width,
                        ev->data.resize.height, ev->data.resize.pixel_width, ev->data.resize.pixel_height);
        }
        // The first resize must report the requested logical size at any
        // DPI (catches a window created at the wrong scale).
        if (!app.saw_first_resize) {
            app.saw_first_resize = true;
            if (ev->data.resize.width != kInitialWidth || ev->data.resize.height != kInitialHeight) {
                std::fprintf(stderr, "warning: window opened at %dx%d logical, expected %dx%d\n",
                             ev->data.resize.width, ev->data.resize.height, kInitialWidth,
                             kInitialHeight);
            }
        }
        break;
    }
    case MV_EVENT_DPI_CHANGED:
        if (app.verbose) {
            std::printf("dpi scale %.2f\n", static_cast<double>(ev->data.dpi.scale));
        }
        break;
    case MV_EVENT_PAINT:
        app.paint(ev->data.paint.damage);
        break;
    case MV_EVENT_FOCUS: {
        // Focus changes the traffic lights and the selected row's colors.
        const mv_rect lights = lights_rect();
        mv_window_invalidate_rect(app.window, &lights);
        const mv_rect selected = row_rect(app.selected_row);
        mv_window_invalidate_rect(app.window, &selected);
        if (!ev->data.focus.focused) {
            app.trim_soon(); // in the background: the GPU may go
        }
        break;
    }
    case MV_EVENT_WINDOW_STATE:
        // Maximize/restore arrives with a RESIZE (full repaint); minimize
        // and un-minimize keep the presented pixels.
        if (ev->data.state.minimized) {
            app.trim_soon(); // minimized: the GPU may go
        }
        break;
    case MV_EVENT_MOUSE_MOVE:
        app.update_hover(ev->data.mouse.position);
        break;
    case MV_EVENT_MOUSE_LEAVE:
        app.update_hover(mv_point{-1.0f, -1.0f});
        break;
    case MV_EVENT_MOUSE_BUTTON:
        if (ev->data.mouse.pressed && ev->data.mouse.button == MV_MOUSE_LEFT) {
            for (int i = 0; i < kRowCount; ++i) {
                if (contains(row_rect(i), ev->data.mouse.position)) {
                    app.select(i, Clock::now());
                }
            }
        }
        break;
    case MV_EVENT_KEY:
        if (ev->data.key.pressed && ev->data.key.keycode == MV_KEY_ESCAPE) {
            mv_window_request_close(app.window);
        } else if (ev->data.key.pressed && (ev->data.key.keycode == MV_KEY_DOWN || ev->data.key.keycode == MV_KEY_UP)) {
            const int step = ev->data.key.keycode == MV_KEY_DOWN ? 1 : kRowCount - 1;
            app.select((app.selected_row + step) % kRowCount, Clock::now());
        }
        break;
    default:
        break;
    }
    return true;
}

bool parse_number(int argc, char **argv, int &i, double &out) {
    if (i + 1 >= argc) {
        return false;
    }
    out = std::strtod(argv[++i], nullptr);
    return out > 0.0;
}

} // namespace

int main(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        g_trace.on = g_trace.on || std::strcmp(argv[i], "--startup-trace") == 0;
    }
    g_trace.mark("main() entered");
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    App app;
    double measure_idle = 0.0;
    bool exercise = false;
    bool mem_report = false;
    bool memory_info_only = false;
    for (int i = 1; i < argc; ++i) {
        double value = 0.0;
        if (std::strcmp(argv[i], "--frames") == 0 && parse_number(argc, argv, i, value)) {
            app.max_frames = static_cast<int>(value);
        } else if (std::strcmp(argv[i], "--measure-idle") == 0 && parse_number(argc, argv, i, value)) {
            measure_idle = value;
        } else if (std::strcmp(argv[i], "--animate") == 0 && parse_number(argc, argv, i, value)) {
            app.animate_seconds = value;
        } else if (std::strcmp(argv[i], "--mem-report") == 0) {
            mem_report = true;
        } else if (std::strcmp(argv[i], "--memory-info-only") == 0) {
            memory_info_only = true;
        } else if (std::strcmp(argv[i], "--exercise") == 0) {
            exercise = true;
        } else if (std::strcmp(argv[i], "--startup") == 0) {
            app.exit_after_first_frame = true;
        } else if (std::strcmp(argv[i], "--startup-trace") == 0) {
            app.exit_after_first_frame = true;
            g_trace.on = true;
        } else if (std::strcmp(argv[i], "--opaque") == 0) {
            app.want_transparency = false;
        } else if (std::strcmp(argv[i], "--verbose") == 0) {
            app.verbose = true;
        } else {
            std::fprintf(stderr,
                         "usage: %s [--frames N] [--startup] [--startup-trace] [--measure-idle SECONDS] [--exercise] [--mem-report] [--animate SECONDS] "
                         "[--opaque] [--verbose]\n",
                         argv[0]);
            return 2;
        }
    }

    if (!mv_api_version_compatible(MV_API_VERSION)) {
        std::fprintf(stderr, "MiyovUI runtime %s is incompatible with these headers\n",
                     mv_api_version_string());
        return 1;
    }

    // Start the GPU device now: it is made while the window is created.
    mv_render_prewarm(MV_RENDER_BACKEND_AUTO);

    mv_window_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.title = "Hello, MiyovUI";
    desc.width = kInitialWidth;
    desc.height = kInitialHeight;
    desc.flags = MV_WINDOW_BORDERLESS | MV_WINDOW_RESIZABLE | MV_WINDOW_ROUNDED | MV_WINDOW_SHADOW;
    if (app.want_transparency) {
        desc.flags |= MV_WINDOW_TRANSPARENT;
    }
    desc.chrome = MV_CHROME_MACOS;

    g_trace.mark("options read");
    mv_result r = mv_window_create(&desc, &app.window);
    g_trace.mark("window created");
    if (r != MV_OK) {
        std::fprintf(stderr, "mv_window_create: %s\n", mv_result_string(r));
        return 1;
    }
    app.os_rounds_corners = std::strcmp(mv_window_backend_name(), "win32") == 0;
    mv_window_set_hit_test_callback(app.window, hit_test, &app);

    mv_surface_desc canvas_surface{};
    canvas_surface.struct_size = sizeof(canvas_surface);
    mv_window_get_surface(app.window, &canvas_surface);
    mv_canvas_desc cdesc{};
    cdesc.struct_size = sizeof(cdesc);
    cdesc.backend = MV_RENDER_BACKEND_AUTO;
    cdesc.surface = &canvas_surface;
    r = mv_canvas_create(&cdesc, &app.canvas);
    g_trace.mark("canvas created (GPU device)");
    if (r != MV_OK) {
        std::fprintf(stderr, "mv_canvas_create: %s\n", mv_result_string(r));
        mv_window_destroy(app.window);
        return 1;
    }
    mv_window_set_event_callback(app.window, on_event, &app);
    const bool translucent = app.want_transparency && mv_canvas_supports_transparency(app.canvas);
    char backdrop[200] = {};
    mv_window_backdrop_description(app.window, backdrop, sizeof(backdrop));
    std::printf("MiyovUI %s, library mode: window=%s, renderer=%s, scale=%.2f, translucent=%s%s%s\n",
                mv_api_version_string(), mv_window_backend_name(),
                mv_canvas_backend_description(app.canvas),
                static_cast<double>(mv_window_get_dpi_scale(app.window)), translucent ? "yes" : "no",
                translucent ? ", backdrop=" : "", translucent ? backdrop : "");

    app.renderer_line = mv_canvas_backend_description(app.canvas);
    // Only the Direct2D backend releases the GPU on an idle trim.
    app.gpu_release_after = -1.0;
#if defined(_WIN32)
    if (mv_canvas_backend(app.canvas) == MV_RENDER_BACKEND_DIRECT2D) {
        app.gpu_release_after = 10.0;
        char env[32] = {};
        const DWORD len = GetEnvironmentVariableA("MIYOV_GPU_IDLE_RELEASE_SECONDS", env, sizeof(env));
        if (len > 0 && len < sizeof(env)) {
            char *end = nullptr;
            const double v = std::strtod(env, &end);
            if (std::strcmp(env, "off") == 0) {
                app.gpu_release_after = -1.0;
            } else if (end != env && v >= 0.0) {
                app.gpu_release_after = v;
            }
        }
    }
#endif

    const auto start = Clock::now();
    if (app.animate_seconds > 0.0) {
        app.animate_started = start;
        app.animate_until = start + std::chrono::duration_cast<Clock::duration>(
                                        std::chrono::duration<double>(app.animate_seconds));
        app.next_auto_step = start;
    }
    // --exercise: one step every 500 ms after the first frame.
    int exercise_step = exercise ? 0 : -1;
    Clock::time_point exercise_next{};
    bool measuring = false;
    double idle_cpu_start = 0.0;
    int idle_frames_start = 0;
    int idle_input_start = 0;
    int idle_moves_start = 0;
    int idle_leaves_start = 0;
    int idle_buttons_start = 0;
    int idle_keys_start = 0;
    int idle_wakeups = 0;
    WakeupSnapshot idle_threads_start;
    Clock::time_point idle_until{};
    Clock::time_point settle_until{};
    Clock::time_point next_frame = start;
    const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(kFramePeriod));

    // The caller-owned loop.
    while (mv_poll_events()) {
        const auto now = Clock::now();
        // Idle measurement: after the first frame, let one-off startup work
        // (compositor handshakes, driver threads) settle for 1 s, then
        // count CPU time and loop wakeups over the idle window.
        if (exercise_step >= 0 && app.frames > 0) {
            if (exercise_next == Clock::time_point{}) {
                exercise_next = now;
            }
            if (now >= exercise_next) {
                switch (exercise_step) {
                case 0:
                case 3:
                    mv_window_maximize(app.window);
                    break;
                case 1:
                case 4:
                    app.select((app.selected_row + 2) % kRowCount, now);
                    break;
                case 2:
                case 5:
                    mv_window_restore(app.window);
                    break;
                default:
                    break;
                }
                exercise_step = exercise_step >= 5 ? -1 : exercise_step + 1;
                exercise_next = now + std::chrono::milliseconds(500);
            }
        }
        if (app.trim_pending && now >= app.trim_at && !app.animating()) {
            app.trim_pending = false;
            mv_canvas_trim(app.canvas);
            ++app.trims;
            app.print_renderer_if_changed();
        }
        if (app.long_trim_pending && now >= app.long_trim_at && !app.animating()) {
            app.long_trim_pending = false;
            mv_canvas_trim(app.canvas);
            ++app.trims;
            app.print_renderer_if_changed();
        }
        if (measure_idle > 0.0 && app.frames > 0 && exercise_step < 0 && !measuring) {
            if (settle_until == Clock::time_point{}) {
                // Long enough for both trims: one second after the last
                // frame, and the idle one that may release the GPU.
                const double settle = std::max(2.0, app.gpu_release_after + 1.5);
                settle_until = now + std::chrono::duration_cast<Clock::duration>(
                                         std::chrono::duration<double>(settle));
            } else if (now >= settle_until) {
                measuring = true;
#if defined(_WIN32)
                start_message_tally();
#endif
                idle_threads_start = wakeup_snapshot(false);
                idle_cpu_start = process_cpu_seconds();
                idle_frames_start = app.frames;
                idle_input_start = app.input_events;
                idle_moves_start = app.mouse_moves;
                idle_leaves_start = app.mouse_leaves;
                idle_buttons_start = app.mouse_buttons;
                idle_keys_start = app.keys;
                idle_until = now + std::chrono::duration_cast<Clock::duration>(
                                       std::chrono::duration<double>(measure_idle));
            }
        } else if (measuring && now < idle_until) {
            ++idle_wakeups; // woken before the deadline: something did work
        }
        if (measuring && now >= idle_until) {
            // Read the thread counters first, before printing does any work.
            const WakeupSnapshot idle_threads_end = wakeup_snapshot(true);
            const double cpu = process_cpu_seconds() - idle_cpu_start;
            const double percent = 100.0 * cpu / measure_idle;
            double shared = 0.0;
            const double rss = resident_mb(&shared);
            // The window thread's own wakeup that ends the measurement is
            // not counted.
            const bool wakeups_known = idle_threads_start.ok && idle_threads_end.ok;
            const uint64_t raw_wakeups =
                wakeups_known && idle_threads_end.total > idle_threads_start.total
                    ? idle_threads_end.total - idle_threads_start.total
                    : 0U;
            const uint64_t all_wakeups = raw_wakeups > 0U ? raw_wakeups - 1U : 0U;
            const double wakeups_per_s = static_cast<double>(all_wakeups) / measure_idle;
            const bool cpu_ok = percent < 0.5;
            const bool wakeups_ok = !wakeups_known || wakeups_per_s <= 1.0;
            const bool memory_ok = rss > 0.0 && rss < 20.0;
            const bool ok = cpu_ok && wakeups_ok && (memory_ok || memory_info_only);
            std::printf("idle %.1f s%s: cpu %.3f s (%.3f%%), ", measure_idle,
                        exercise ? " after maximize/animate/restore" : "", cpu, percent);
            if (wakeups_known) {
                std::printf("%llu wakeups in all threads (%.1f/s; window loop %d), ",
                            static_cast<unsigned long long>(all_wakeups), wakeups_per_s, idle_wakeups);
            } else {
                std::printf("%d window loop wakeups, ", idle_wakeups);
            }
            std::printf("private working set %.1f MB", rss);
            if (shared > 0.0) {
                std::printf(" (+%.1f MB shared library pages, not counted)", shared);
            }
            if (memory_info_only) {
                std::printf(" -> %s (budget: ~0%% cpu, at most 1 wakeup/s; memory reported only)\n",
                            ok ? "PASS" : "FAIL");
            } else {
                std::printf(" -> %s (budget: < 20 MB private working set when idle, ~0%% cpu, at most 1 "
                            "wakeup/s)\n",
                            ok ? "PASS" : "FAIL");
            }
            if (wakeups_known && all_wakeups > 0U) {
                // Which threads woke: threads that started or ended during
                // the measurement show up as new or gone.
                const unsigned long self_id = current_thread_id();
                for (const ThreadSample &t : idle_threads_end.threads) {
                    uint64_t before = 0;
                    bool existed = false;
                    for (const ThreadSample &b : idle_threads_start.threads) {
                        if (b.id == t.id) {
                            before = b.switches;
                            existed = true;
                        }
                    }
                    uint64_t delta = t.switches > before ? t.switches - before : 0U;
                    if (t.id == self_id && delta > 0U) {
                        --delta; // the measurement's own end
                    }
                    if (delta > 0U || !existed) {
                        std::printf("  thread %lu%s%s%s: %llu wakeup(s)%s\n", t.id, t.name.empty() ? "" : " (",
                                    t.name.c_str(), t.name.empty() ? "" : ")", static_cast<unsigned long long>(delta),
                                    t.id == self_id ? ", window thread" : (existed ? "" : ", started meanwhile"));
                    }
                }
                for (const ThreadSample &b : idle_threads_start.threads) {
                    bool alive = false;
                    for (const ThreadSample &t : idle_threads_end.threads) {
                        alive = alive || t.id == b.id;
                    }
                    if (!alive) {
                        std::printf("  thread %lu: ended during the measurement\n", b.id);
                    }
                }
            }
#if defined(_WIN32)
            print_message_tally();
#endif
            const int idle_frames = app.frames - idle_frames_start;
            const int idle_input = app.input_events - idle_input_start;
            std::printf("  during the measurement: %d frames painted, %d mouse/keyboard events; "
                        "renderer memory released %d time(s) before it\n",
                        idle_frames, idle_input, app.trims);
            if (idle_input > 0) {
                std::printf("  input events: %d mouse moves, %d mouse leaves, %d mouse buttons, %d keys\n",
                            app.mouse_moves - idle_moves_start, app.mouse_leaves - idle_leaves_start,
                            app.mouse_buttons - idle_buttons_start, app.keys - idle_keys_start);
                std::printf("  note: the mouse or keyboard was used on the window during the measurement, so it "
                            "was not idle. Run it again with the cursor parked on the taskbar.\n");
            }
            if (!ok || idle_input > 0) {
                // Hover repaints before the measurement restart the GPU
                // release timer, so a GPU driver's memory can still be in
                // the process: say so instead of leaving it a mystery.
                const double since_frame =
                    std::chrono::duration<double>(Clock::now() - app.last_frame_at).count();
                const char *renderer_now = mv_canvas_backend_description(app.canvas);
                std::printf("  last frame %.1f s before the end of the measurement; renderer now: %s\n",
                            since_frame, renderer_now != nullptr ? renderer_now : "?");
                if (app.gpu_release_after >= 0.0 && since_frame < app.gpu_release_after + 0.5) {
                    std::printf("  note: a frame was drawn less than %.0f s ago, so the GPU device (and its driver "
                                "memory) is still held by design; it is released %.0f s after the last frame.\n",
                                app.gpu_release_after, app.gpu_release_after);
                }
            }
            if (mem_report) {
                print_memory_report();
            }
            mv_canvas_destroy(app.canvas);
            mv_window_destroy(app.window);
            return ok ? 0 : 3;
        }
        uint32_t timeout = MV_WAIT_FOREVER;
        if (app.animating()) {
            // 120 Hz frame clock: advance animations, then sleep until the
            // next frame is due. Present() additionally syncs to vblank.
            if (now >= next_frame) {
                app.tick(now);
                next_frame = std::max(next_frame + period, now);
            }
            timeout = static_cast<uint32_t>(std::max<int64_t>(
                0, std::chrono::duration_cast<std::chrono::milliseconds>(next_frame - Clock::now()).count()));
        } else {
            next_frame = now;
            // Sleep until the earliest pending deadline, or until an event.
            const auto wake_by = [&](Clock::time_point deadline) {
                const auto ms = static_cast<uint32_t>(std::max<int64_t>(
                    1, std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count() + 1));
                timeout = std::min(timeout, ms);
            };
            if (measuring || settle_until != Clock::time_point{}) {
                wake_by(measuring ? idle_until : settle_until);
            }
            if (app.trim_pending) {
                wake_by(app.trim_at);
            }
            if (app.long_trim_pending) {
                wake_by(app.long_trim_at);
            }
            if (exercise_step >= 0 && exercise_next != Clock::time_point{}) {
                wake_by(exercise_next);
            }
        }
        mv_wait_events(timeout); // blocks: 0% CPU while idle
        if (app.failed) {
            break;
        }
    }

    mv_canvas_destroy(app.canvas);
    mv_window_destroy(app.window);
    if (app.failed) {
        std::fprintf(stderr, "rendering failed\n");
        return 1;
    }
    std::printf("closed after %d frames\n", app.frames);
    return 0;
}
