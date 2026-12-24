// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Comparison benchmark: starts the same small window made with each toolkit
// and measures all of them in the same way, from outside, over every process
// that the app starts.
//
//   Startup   from CreateProcess until the blue button is seen on the screen.
//   Memory    private working set, Task Manager's "Memory" column: 2 s after
//             the start, and when idle.
//   CPU       time used while idle.
//   Wakeups   context switches of all threads while idle, per second.
//   Size      of the files that have to be shipped.
//
// Usage: compare [folder with apps.txt] [--starts N] [--idle-runs N]
//                [--settle SECONDS] [--idle SECONDS] [--only NAME,...]
// Writes results.md and results.json into the folder. Do not touch the
// mouse and the keyboard while it runs.

#ifndef UNICODE
#define UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <timeapi.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct CloseIt {
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};
using Handle = std::unique_ptr<void, CloseIt>;

// ---- the processes of an app -----------------------------------------------

struct Process {
    uintptr_t id = 0;
    uintptr_t parent = 0;
    int64_t created = 0;
    int64_t cpu = 0; // 100 ns
    int64_t private_bytes = 0;
    std::map<uintptr_t, uint32_t> switches; // per thread
};

template <typename T> T read_at(const unsigned char *data, size_t offset) {
    T value{};
    std::memcpy(&value, data + offset, sizeof(value));
    return value;
}

// Every process of the computer, from one system call, so that measuring
// disturbs little. The offsets are SYSTEM_PROCESS_INFORMATION's on 64 bits.
std::vector<Process> all_processes() {
    using Query = LONG(WINAPI *)(int, PVOID, ULONG, PULONG);
    static const auto query = reinterpret_cast<Query>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation")));
    static_assert(sizeof(void *) == 8, "build it for 64 bits");
    constexpr LONG kTooSmall = static_cast<LONG>(0xC0000004L);
    static std::vector<unsigned char> buffer(1U << 20U);
    LONG status = kTooSmall;
    while (status == kTooSmall) {
        ULONG needed = 0;
        status = query(5, buffer.data(), static_cast<ULONG>(buffer.size()), &needed);
        if (status == kTooSmall) {
            buffer.resize(std::max<size_t>(buffer.size() * 2, needed));
        }
    }
    std::vector<Process> out;
    if (status < 0) {
        return out;
    }
    const unsigned char *entry = buffer.data();
    for (;;) {
        Process process;
        process.private_bytes = read_at<int64_t>(entry, 0x08);
        process.created = read_at<int64_t>(entry, 0x20);
        process.cpu = read_at<int64_t>(entry, 0x28) + read_at<int64_t>(entry, 0x30);
        process.id = read_at<uintptr_t>(entry, 0x50);
        process.parent = read_at<uintptr_t>(entry, 0x58);
        const auto threads = read_at<uint32_t>(entry, 0x04);
        for (uint32_t i = 0; i < threads; ++i) {
            const unsigned char *thread = entry + 0x100 + static_cast<size_t>(i) * 0x50;
            process.switches[read_at<uintptr_t>(thread, 0x30)] = read_at<uint32_t>(thread, 0x40);
        }
        out.push_back(std::move(process));
        const auto next = read_at<uint32_t>(entry, 0);
        if (next == 0) {
            return out;
        }
        entry += next;
    }
}

// The process and everything it started (WebView2 and Chromium use several
// processes). A process id can be used again, so a child has to be younger.
std::vector<Process> tree_of(DWORD root) {
    const std::vector<Process> all = all_processes();
    std::vector<Process> out;
    for (const Process &process : all) {
        if (process.id == root) {
            out.push_back(process);
        }
    }
    for (size_t at = 0; at < out.size(); ++at) {
        for (const Process &process : all) {
            if (process.parent == out[at].id && process.created >= out[at].created && process.id != out[at].id) {
                out.push_back(process);
            }
        }
    }
    return out;
}

struct Idle {
    double early_mb = 0; // 2 s after the start
    double mb = 0;
    double cpu_percent = 0; // of one core
    double wakeups = 0;     // per second
    size_t processes = 0;
};

double private_mb(const std::vector<Process> &tree) {
    int64_t bytes = 0;
    for (const Process &process : tree) {
        bytes += process.private_bytes;
    }
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

double now() {
    LARGE_INTEGER count{};
    LARGE_INTEGER frequency{};
    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&frequency);
    return static_cast<double>(count.QuadPart) / static_cast<double>(frequency.QuadPart);
}

// ---- the screen -------------------------------------------------------------

// Covers the desktop, so that nothing blue is behind the window that starts.
class Backdrop {
  public:
    Backdrop() {
        WNDCLASSEXW type{};
        type.cbSize = sizeof(type);
        type.lpfnWndProc = DefWindowProcW;
        type.hInstance = GetModuleHandleW(nullptr);
        type.hbrBackground = static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH));
        type.lpszClassName = L"MiyovCompareBackdrop";
        RegisterClassExW(&type);
        window_ = CreateWindowExW(WS_EX_TOOLWINDOW, type.lpszClassName, L"Comparison benchmark", WS_POPUP | WS_VISIBLE,
                                  0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), nullptr, nullptr,
                                  type.hInstance, nullptr);
        front();
    }
    ~Backdrop() { DestroyWindow(window_); }
    Backdrop(const Backdrop &) = delete;
    Backdrop &operator=(const Backdrop &) = delete;

    void front() {
        SetForegroundWindow(window_);
        SetCursorPos(GetSystemMetrics(SM_CXSCREEN) - 1, GetSystemMetrics(SM_CYSCREEN) / 2);
        pump();
    }
    static void pump() {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }

  private:
    HWND window_ = nullptr;
};

// Whether the screen shows the blue button in the left upper part of the
// window. It counts from the first frame of the opening animation on.
bool button_visible(HWND window) {
    RECT area{};
    POINT corner{};
    if (GetClientRect(window, &area) == 0 || ClientToScreen(window, &corner) == 0) {
        return false;
    }
    const int width = std::min<int>(area.right, MulDiv(200, static_cast<int>(GetDpiForWindow(window)), 96));
    const int height = std::min<int>(area.bottom, MulDiv(140, static_cast<int>(GetDpiForWindow(window)), 96));
    if (width <= 0 || height <= 0) {
        return false;
    }
    HDC screen = GetDC(nullptr);
    HDC memory = CreateCompatibleDC(screen);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void *bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    int blue = 0;
    if (bitmap != nullptr) {
        HGDIOBJ before = SelectObject(memory, bitmap);
        BitBlt(memory, 0, 0, width, height, screen, corner.x, corner.y, SRCCOPY);
        GdiFlush();
        const auto *pixel = static_cast<const unsigned char *>(bits);
        for (int i = 0; i < width * height; ++i, pixel += 4) {
            blue += pixel[0] - pixel[2] > 60 ? 1 : 0;
        }
        SelectObject(memory, before);
        DeleteObject(bitmap);
    }
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    return blue >= 500;
}

HWND app_window() {
    HWND window = nullptr;
    while ((window = FindWindowExW(nullptr, window, nullptr, L"Compare")) != nullptr) {
        // The search ignores upper and lower case, so it also finds a File
        // Explorer window that shows a folder called "compare".
        wchar_t type[32] = L"";
        wchar_t title[16] = L"";
        GetClassNameW(window, type, 32);
        GetWindowTextW(window, title, 16);
        if (IsWindowVisible(window) != 0 && std::wcscmp(title, L"Compare") == 0 &&
            std::wcscmp(type, L"CabinetWClass") != 0) {
            return window;
        }
    }
    return nullptr;
}

// ---- one app ------------------------------------------------------------------

struct App {
    std::string name;
    fs::path program;
    std::wstring arguments;
    fs::path folder;
    std::string note;
    std::vector<double> starts; // ms
    std::vector<Idle> idles;
    uintmax_t bytes = 0;
    std::string error;
};

class Running {
  public:
    explicit Running(const App &app) {
        std::wstring command = L"\"" + app.program.wstring() + L"\" " + app.arguments;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        started_ = now();
        if (CreateProcessW(app.program.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                           app.folder.c_str(), &startup, &process) == 0) {
            return;
        }
        CloseHandle(process.hThread);
        process_.reset(process.hProcess);
        id_ = process.dwProcessId;
        AllowSetForegroundWindow(id_);
    }

    // Milliseconds until the button is on the screen.
    std::optional<double> wait_for_window() {
        while (process_ && now() - started_ < 60.0) {
            Backdrop::pump();
            window_ = app_window();
            if (window_ != nullptr && button_visible(window_)) {
                return (now() - started_) * 1000.0;
            }
            Sleep(1);
        }
        return std::nullopt;
    }

    Idle measure_idle(double settle, double seconds) {
        Idle out;
        sleep_until(started_ + 2.0);
        out.early_mb = private_mb(tree_of(id_));
        sleep_until(started_ + settle);
        const std::vector<Process> before = tree_of(id_);
        const double from = now();
        sleep_until(from + seconds);
        const std::vector<Process> after = tree_of(id_);
        const double passed = now() - from;
        int64_t cpu = 0;
        uint64_t switches = 0;
        for (const Process &process : after) {
            const auto old = std::find_if(before.begin(), before.end(),
                                          [&](const Process &other) { return other.id == process.id; });
            cpu += process.cpu - (old != before.end() ? old->cpu : 0);
            for (const auto &[thread, count] : process.switches) {
                uint32_t first = 0;
                if (old != before.end()) {
                    const auto same = old->switches.find(thread);
                    first = same != old->switches.end() ? same->second : 0;
                }
                switches += count - first;
            }
        }
        out.mb = private_mb(after);
        out.processes = after.size();
        out.cpu_percent = static_cast<double>(cpu) / 1.0e7 / passed * 100.0;
        out.wakeups = static_cast<double>(switches) / passed;
        return out;
    }

    ~Running() {
        if (!process_) {
            return;
        }
        const std::vector<Process> tree = tree_of(id_);
        if (window_ != nullptr) {
            PostMessageW(window_, WM_CLOSE, 0, 0);
            WaitForSingleObject(process_.get(), 5000);
        }
        for (const Process &process : tree) {
            const Handle handle(OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                            static_cast<DWORD>(process.id)));
            FILETIME created{};
            FILETIME unused{};
            if (!handle || GetProcessTimes(handle.get(), &created, &unused, &unused, &unused) == 0 ||
                ((static_cast<int64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime) != process.created) {
                continue; // it is gone, and its number belongs to another one
            }
            if (WaitForSingleObject(handle.get(), 3000) == WAIT_TIMEOUT) {
                TerminateProcess(handle.get(), 1);
                WaitForSingleObject(handle.get(), 3000);
            }
        }
    }
    Running(const Running &) = delete;
    Running &operator=(const Running &) = delete;

  private:
    static void sleep_until(double when) {
        while (now() < when) {
            Backdrop::pump();
            Sleep(static_cast<DWORD>(std::clamp((when - now()) * 1000.0, 1.0, 100.0)));
        }
    }

    Handle process_;
    DWORD id_ = 0;
    HWND window_ = nullptr;
    double started_ = 0;
};

// ---- results --------------------------------------------------------------------

double median(std::vector<double> values) {
    if (values.empty()) {
        return 0;
    }
    std::sort(values.begin(), values.end());
    const size_t half = values.size() / 2;
    return values.size() % 2 == 1 ? values[half] : (values[half - 1] + values[half]) / 2.0;
}

template <typename Value> double median_idle(const App &app, Value value) {
    std::vector<double> values;
    for (const Idle &idle : app.idles) {
        values.push_back(static_cast<double>(value(idle)));
    }
    return median(std::move(values));
}

std::string utf8(const std::wstring &text) {
    std::string out(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                                            nullptr, 0, nullptr, nullptr)),
                    '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(),
                        static_cast<int>(out.size()), nullptr, nullptr);
    return out;
}

std::wstring wide(const std::string &text) {
    std::wstring out(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                                             nullptr, 0)),
                     L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(),
                        static_cast<int>(out.size()));
    return out;
}

std::string registry(const wchar_t *key, const wchar_t *name) {
    wchar_t value[256] = L"";
    DWORD size = sizeof(value);
    RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ, nullptr, value, &size);
    std::string text = utf8(value);
    text.erase(text.find_last_not_of(' ') + 1);
    return text;
}

std::string computer() {
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    GlobalMemoryStatusEx(&memory);
    DISPLAY_DEVICEW display{};
    display.cb = sizeof(display);
    std::string graphics = "unknown graphics";
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &display, 0) != 0; ++i) {
        if ((display.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) != 0) {
            graphics = utf8(display.DeviceString);
        }
    }
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode);
    std::ostringstream out;
    out << registry(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString") << ", "
        << (memory.ullTotalPhys + (1ULL << 29U)) / (1ULL << 30U) << " GB, " << graphics << ", " << mode.dmPelsWidth
        << " x " << mode.dmPelsHeight << " at " << mode.dmDisplayFrequency << " Hz and "
        << GetDpiForSystem() * 100 / 96 << "%, Windows build "
        << registry(L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuildNumber");
    return out.str();
}

std::string number(double value, int digits) {
    char text[64];
    std::snprintf(text, sizeof(text), "%.*f", digits, value);
    return text;
}

std::string json_text(const std::string &text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += static_cast<unsigned char>(c) < 0x20 ? ' ' : c;
    }
    return out + "\"";
}

void write_results(const fs::path &folder, const std::vector<App> &apps, const std::string &machine) {
    std::ostringstream table;
    table << "Measured on: " << machine << "\n\n"
          << "| Toolkit | Idle memory (MB) | Memory after 2 s (MB) | Idle CPU (% of a core) | Idle wakeups per second | "
             "Startup (ms) | First startup (ms) | Size to ship (MB) | Processes |\n"
          << "|---|---:|---:|---:|---:|---:|---:|---:|---:|\n";
    std::ostringstream json;
    json << "{\n  \"machine\": " << json_text(machine) << ",\n  \"apps\": [";
    std::ostringstream notes;
    bool first_app = true;
    for (const App &app : apps) {
        const double mb = median_idle(app, [](const Idle &idle) { return idle.mb; });
        const double early = median_idle(app, [](const Idle &idle) { return idle.early_mb; });
        const double cpu = median_idle(app, [](const Idle &idle) { return idle.cpu_percent; });
        const double wakeups = median_idle(app, [](const Idle &idle) { return idle.wakeups; });
        const double processes = median_idle(app, [](const Idle &idle) { return idle.processes; });
        const std::vector<double> warm(app.starts.begin() + (app.starts.size() > 1 ? 1 : 0), app.starts.end());
        const double first = app.starts.empty() ? 0.0 : app.starts.front();
        const double size = static_cast<double>(app.bytes) / 1.0e6;
        if (app.error.empty()) {
            table << "| " << app.name << " | " << number(mb, 1) << " | " << number(early, 1) << " | " << number(cpu, 2)
                  << " | " << number(wakeups, 1) << " | " << number(median(warm), 0) << " | " << number(first, 0)
                  << " | " << number(size, 1) << " | " << number(processes, 0) << " |\n";
        } else {
            table << "| " << app.name << " | " << app.error << " | | | | | | | |\n";
        }
        if (!app.note.empty()) {
            notes << "- " << app.name << ": " << app.note << "\n";
        }
        json << (first_app ? "\n" : ",\n") << "    {\"name\": " << json_text(app.name)
             << ", \"error\": " << json_text(app.error) << ", \"bytes\": " << app.bytes << ", \"starts_ms\": [";
        for (size_t i = 0; i < app.starts.size(); ++i) {
            json << (i > 0 ? ", " : "") << number(app.starts[i], 1);
        }
        json << "], \"idle\": [";
        for (size_t i = 0; i < app.idles.size(); ++i) {
            const Idle &idle = app.idles[i];
            json << (i > 0 ? ", " : "") << "{\"mb\": " << number(idle.mb, 2) << ", \"mb_after_2s\": "
                 << number(idle.early_mb, 2) << ", \"cpu_percent\": " << number(idle.cpu_percent, 3)
                 << ", \"wakeups\": " << number(idle.wakeups, 2) << ", \"processes\": " << idle.processes << "}";
        }
        json << "]}";
        first_app = false;
    }
    json << "\n  ]\n}\n";
    if (!notes.str().empty()) {
        table << "\n" << notes.str();
    }
    std::ofstream(folder / "results.md", std::ios::binary) << table.str();
    std::ofstream(folder / "results.json", std::ios::binary) << json.str();
    std::printf("\n%s", table.str().c_str());
}

// apps.txt: name, program, arguments, note; separated by tabs. The folder of
// the program is what has to be shipped.
std::vector<App> read_apps(const fs::path &folder) {
    std::vector<App> apps;
    std::ifstream file(folder / "apps.txt", std::ios::binary);
    std::string line;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        std::vector<std::string> parts;
        std::istringstream in(line);
        std::string part;
        while (std::getline(in, part, '\t')) {
            parts.push_back(part);
        }
        if (parts.size() < 2) {
            continue;
        }
        parts.resize(4);
        App app;
        app.name = parts[0];
        app.program = folder / fs::path(wide(parts[1])).make_preferred();
        app.folder = app.program.parent_path();
        app.arguments = wide(parts[2]);
        app.note = parts[3];
        for (const fs::directory_entry &entry : fs::recursive_directory_iterator(app.folder)) {
            app.bytes += entry.is_regular_file() ? entry.file_size() : 0;
        }
        apps.push_back(std::move(app));
    }
    return apps;
}

int run(int argc, wchar_t **argv) {
    wchar_t own[MAX_PATH] = L"";
    GetModuleFileNameW(nullptr, own, MAX_PATH);
    fs::path folder = fs::path(own).parent_path();
    int starts = 11;
    int idle_runs = 3;
    double settle = 20.0;
    double idle_seconds = 10.0;
    std::string only;
    for (int i = 1; i < argc; ++i) {
        const std::wstring option = argv[i];
        const bool more = i + 1 < argc;
        if (option == L"--starts" && more) {
            starts = std::max(1, _wtoi(argv[++i]));
        } else if (option == L"--idle-runs" && more) {
            idle_runs = std::max(1, _wtoi(argv[++i]));
        } else if (option == L"--settle" && more) {
            settle = std::max(3.0, _wtof(argv[++i]));
        } else if (option == L"--idle" && more) {
            idle_seconds = std::max(1.0, _wtof(argv[++i]));
        } else if (option == L"--only" && more) {
            only = "," + utf8(argv[++i]) + ",";
        } else if (!option.empty() && option[0] != L'-') {
            folder = fs::absolute(option);
        } else {
            std::printf("unknown option %s\n", utf8(option).c_str());
            return 2;
        }
    }
    std::vector<App> apps = read_apps(folder);
    if (!only.empty()) {
        apps.erase(std::remove_if(apps.begin(), apps.end(),
                                  [&](const App &app) { return only.find("," + app.name + ",") == std::string::npos; }),
                   apps.end());
    }
    if (apps.empty()) {
        std::printf("there are no apps in %s\n", utf8((folder / "apps.txt").wstring()).c_str());
        return 2;
    }
    if (app_window() != nullptr) {
        std::printf("a window called \"Compare\" is open; close it first\n");
        return 2;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    timeBeginPeriod(1);
    const std::string machine = computer();
    std::printf("%s\nAbout %.0f minutes. Please leave the mouse and the keyboard alone.\n", machine.c_str(),
                static_cast<double>(apps.size()) * (idle_runs * (settle + idle_seconds + 2) + starts * 3.0) / 60.0);
    {
        Backdrop backdrop;
        // In rounds, so that something slow on the computer hits all alike.
        for (int round = 0; round < starts + idle_runs; ++round) {
            const bool idle = round >= starts;
            for (App &app : apps) {
                if (!app.error.empty()) {
                    continue;
                }
                backdrop.front();
                Sleep(500);
                Running running(app);
                const std::optional<double> ms = running.wait_for_window();
                if (!ms) {
                    app.error = "no window after 60 s";
                    std::printf("%-28s %s\n", app.name.c_str(), app.error.c_str());
                    continue;
                }
                if (!idle) {
                    app.starts.push_back(*ms);
                    std::printf("%-28s started in %.0f ms\n", app.name.c_str(), *ms);
                    Sleep(700); // let it finish starting before it is closed
                } else {
                    const Idle result = running.measure_idle(settle, idle_seconds);
                    app.idles.push_back(result);
                    std::printf("%-28s %.1f MB (%.1f MB after 2 s), %.2f%% CPU, %.1f wakeups/s, %zu process(es)\n",
                                app.name.c_str(), result.mb, result.early_mb, result.cpu_percent, result.wakeups,
                                result.processes);
                }
                std::fflush(stdout);
            }
        }
    }
    timeEndPeriod(1);
    write_results(folder, apps, machine);
    return std::any_of(apps.begin(), apps.end(), [](const App &app) { return !app.error.empty(); }) ? 1 : 0;
}

} // namespace

int wmain(int argc, wchar_t **argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception &error) {
        std::printf("failed: %s\n", error.what());
        return 1;
    }
}
