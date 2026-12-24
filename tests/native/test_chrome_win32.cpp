// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Automated version of the Windows part of docs/checklists/phase-1.md.
// Opens real borderless windows, drives them with SendInput (mouse and
// keyboard) and checks the result through Win32/DWM: window rects, window
// state, WM_NCHITTEST answers at computed points, DWM caption button bounds
// and screen pixels captured from the desktop.
//
// Mixed DPI without a second monitor: the test sends the window the same
// WM_DPICHANGED message Windows sends when it moves to a 150% monitor (with
// the suggested rect), checks logical size and hitboxes, then goes back to
// the original DPI.
//
// Run: ctest --preset windows-native  (or run test_chrome_win32.exe). Keep
// the mouse and keyboard still while it runs; it moves the real cursor.
//
// Input safety: it never types text and never sends F2 or Enter. The only
// keys are Win+Up/Down/Left (only while its own window is in the
// foreground) and Escape (only to its own window or to the shell's Snap
// Assist). Before every mouse press it checks that the window under the
// cursor is the test's own window; if not, or if a key would go to another
// app, it sends nothing and stops with "ABORT" (exit code 1).

#include "native_harness.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <cwchar>
#include <thread>
#include <vector>

using namespace mv_native;

namespace {

// Logical size for the DPI change test: 1.5x of it fits a 1024x768 screen.
constexpr int32_t kDpiWidth = 560;
constexpr int32_t kDpiHeight = 400;

bool within(long a, long b, long tolerance) { return std::labs(a - b) <= tolerance; }

RECT window_rect(HWND hwnd) {
    RECT r{};
    GetWindowRect(hwnd, &r);
    return r;
}

long width(const RECT &r) { return r.right - r.left; }
long height(const RECT &r) { return r.bottom - r.top; }

// ---- synthetic input --------------------------------------------------------

INPUT mouse_input(int x, int y, DWORD flags) {
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = std::max(2, GetSystemMetrics(SM_CXVIRTUALSCREEN));
    const int vh = std::max(2, GetSystemMetrics(SM_CYVIRTUALSCREEN));
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dx = static_cast<LONG>((static_cast<long long>(x - vx) * 65535LL + (vw - 1) / 2) / (vw - 1));
    in.mi.dy = static_cast<LONG>((static_cast<long long>(y - vy) * 65535LL + (vh - 1) / 2) / (vh - 1));
    in.mi.dwFlags = flags | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK | MOUSEEVENTF_MOVE;
    return in;
}

void send(std::vector<INPUT> inputs) {
    SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
}

void mouse_to(int x, int y) { send({mouse_input(x, y, 0)}); }

HWND hwnd_of(const App &app) {
    mv_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    mv_window_get_surface(app.window, &surface);
    return static_cast<HWND>(surface.native_window);
}

// Watches an idle window: every message the window thread gets for it
// (posted ones through WH_GETMESSAGE, sent ones through WH_CALLWNDPROC),
// so a frame that should not have come names what came before it.
class IdleWatch {
  public:
    IdleWatch(const App &app) : app_(app), hwnd_(hwnd_of(app)), start_ms_(App::steady_ms()) {
        active_ = this;
        get_ = SetWindowsHookExW(WH_GETMESSAGE, on_get, nullptr, GetCurrentThreadId());
        call_ = SetWindowsHookExW(WH_CALLWNDPROC, on_call, nullptr, GetCurrentThreadId());
    }
    ~IdleWatch() {
        if (get_ != nullptr) {
            UnhookWindowsHookEx(get_);
        }
        if (call_ != nullptr) {
            UnhookWindowsHookEx(call_);
        }
        active_ = nullptr;
    }
    IdleWatch(const IdleWatch &) = delete;
    IdleWatch &operator=(const IdleWatch &) = delete;

    // For each paint since the watch began: when, what it repainted, and the
    // messages for the window in the 300 ms before it.
    std::string explain() const {
        std::string out;
        char line[256];
        for (const App::PaintNote &p : app_.paint_log) {
            if (p.at_ms < start_ms_) {
                continue;
            }
            std::snprintf(line, sizeof(line), "\n      frame at +%.0f ms, damage %dx%d at (%d,%d), after:",
                          p.at_ms - start_ms_, static_cast<int>(p.damage.width), static_cast<int>(p.damage.height),
                          static_cast<int>(p.damage.x), static_cast<int>(p.damage.y));
            out += line;
            std::string seen;
            UINT last = 0;
            int repeat = 0;
            const auto flush = [&] {
                if (repeat > 0) {
                    seen += " " + name(last);
                    if (repeat > 1) {
                        std::snprintf(line, sizeof(line), " x%d", repeat);
                        seen += line;
                    }
                }
            };
            for (const Seen &m : seen_) {
                if (m.at_ms > p.at_ms || m.at_ms < p.at_ms - 300.0) {
                    continue;
                }
                if (m.msg == last) {
                    ++repeat;
                    continue;
                }
                flush();
                last = m.msg;
                repeat = 1;
            }
            flush();
            out += seen.empty() ? std::string(" no message for the window in the 300 ms before") : seen;
        }
        POINT cursor{};
        GetCursorPos(&cursor);
        const HWND under = GetAncestor(WindowFromPoint(cursor), GA_ROOT);
        std::snprintf(line, sizeof(line), "\n      now: the test window is %sthe foreground window, the cursor is %sover it",
                      GetForegroundWindow() == hwnd_ ? "" : "not ", under == hwnd_ ? "" : "not ");
        out += line;
        return out;
    }

  private:
    struct Seen {
        double at_ms;
        UINT msg;
    };

    static std::string name(UINT m) {
        switch (m) {
        case WM_PAINT: return "WM_PAINT";
        case WM_NCPAINT: return "WM_NCPAINT";
        case WM_ERASEBKGND: return "WM_ERASEBKGND";
        case WM_SIZE: return "WM_SIZE";
        case WM_MOVE: return "WM_MOVE";
        case WM_WINDOWPOSCHANGING: return "WM_WINDOWPOSCHANGING";
        case WM_WINDOWPOSCHANGED: return "WM_WINDOWPOSCHANGED";
        case WM_GETMINMAXINFO: return "WM_GETMINMAXINFO";
        case WM_NCCALCSIZE: return "WM_NCCALCSIZE";
        case WM_ENTERSIZEMOVE: return "WM_ENTERSIZEMOVE";
        case WM_EXITSIZEMOVE: return "WM_EXITSIZEMOVE";
        case WM_SETTINGCHANGE: return "WM_SETTINGCHANGE";
        case WM_THEMECHANGED: return "WM_THEMECHANGED";
        case WM_DWMCOMPOSITIONCHANGED: return "WM_DWMCOMPOSITIONCHANGED";
        case WM_DWMCOLORIZATIONCOLORCHANGED: return "WM_DWMCOLORIZATIONCOLORCHANGED";
        case WM_DWMNCRENDERINGCHANGED: return "WM_DWMNCRENDERINGCHANGED";
        case WM_DISPLAYCHANGE: return "WM_DISPLAYCHANGE";
        case WM_DPICHANGED: return "WM_DPICHANGED";
        case WM_ACTIVATE: return "WM_ACTIVATE";
        case WM_ACTIVATEAPP: return "WM_ACTIVATEAPP";
        case WM_NCACTIVATE: return "WM_NCACTIVATE";
        case WM_SETFOCUS: return "WM_SETFOCUS";
        case WM_KILLFOCUS: return "WM_KILLFOCUS";
        case WM_MOUSEMOVE: return "WM_MOUSEMOVE";
        case WM_NCMOUSEMOVE: return "WM_NCMOUSEMOVE";
        case WM_MOUSELEAVE: return "WM_MOUSELEAVE";
        case WM_NCMOUSELEAVE: return "WM_NCMOUSELEAVE";
        case WM_SETCURSOR: return "WM_SETCURSOR";
        case WM_NCHITTEST: return "WM_NCHITTEST";
        case WM_LBUTTONDOWN: return "WM_LBUTTONDOWN";
        case WM_LBUTTONUP: return "WM_LBUTTONUP";
        case WM_NCLBUTTONDOWN: return "WM_NCLBUTTONDOWN";
        case WM_CAPTURECHANGED: return "WM_CAPTURECHANGED";
        case WM_TIMER: return "WM_TIMER";
        case WM_SYSCOMMAND: return "WM_SYSCOMMAND";
        case WM_GETOBJECT: return "WM_GETOBJECT";
        case WM_GETICON: return "WM_GETICON";
        case WM_GETTEXT: return "WM_GETTEXT";
        case WM_USER: return "WM_USER";
        default: {
            char hex[16];
            std::snprintf(hex, sizeof(hex), "0x%04X", m);
            return hex;
        }
        }
    }

    void note(HWND h, UINT msg) {
        if (h != hwnd_ || seen_.size() >= 20000) {
            return;
        }
        seen_.push_back(Seen{App::steady_ms(), msg});
    }
    static LRESULT CALLBACK on_get(int code, WPARAM wp, LPARAM lp) {
        if (code >= 0 && active_ != nullptr && wp == static_cast<WPARAM>(PM_REMOVE)) {
            const MSG *m = reinterpret_cast<const MSG *>(lp);
            active_->note(m->hwnd, m->message);
        }
        return CallNextHookEx(nullptr, code, wp, lp);
    }
    static LRESULT CALLBACK on_call(int code, WPARAM wp, LPARAM lp) {
        if (code >= 0 && active_ != nullptr) {
            const CWPSTRUCT *m = reinterpret_cast<const CWPSTRUCT *>(lp);
            active_->note(m->hwnd, m->message);
        }
        return CallNextHookEx(nullptr, code, wp, lp);
    }

    static inline IdleWatch *active_ = nullptr;
    const App &app_;
    HWND hwnd_;
    double start_ms_;
    HHOOK get_ = nullptr;
    HHOOK call_ = nullptr;
    std::vector<Seen> seen_;
};

[[noreturn]] void abort_input(const char *what, HWND found) {
    wchar_t cls[128] = {};
    if (found != nullptr) {
        GetClassNameW(found, cls, 128);
    }
    std::printf("ABORT %s; the window there is class \"%ls\". Nothing was sent. Is another window covering "
                "the test window? Keep other windows out of the way and run it again.\n",
                what, cls);
    std::fflush(stdout);
    std::exit(1);
}

// The press about to be sent at (x, y) must land on the test window `target`
// (the top-level window under the cursor), or nothing is sent.
void require_target(HWND target, int x, int y) {
    const HWND under = GetAncestor(WindowFromPoint(POINT{x, y}), GA_ROOT);
    if (under != target) {
        abort_input(fmt("mouse press at (%.0f,%.0f) would not land on the test window", x, y).c_str(), under);
    }
}

// Keys go to the foreground window: it must be the test window.
void require_foreground(HWND target, const char *what) {
    const HWND fg = GetForegroundWindow();
    if (fg != target) {
        abort_input((std::string(what) + " would go to another window").c_str(), fg);
    }
}

// Press at (x0,y0), move in steps to (x1,y1), release. Sent as one batch: the
// modal move/size loop that starts on the press consumes the rest.
void drag(const App &app, int x0, int y0, int x1, int y1) {
    mouse_to(x0, y0);
    app.pump(80);
    require_target(hwnd_of(app), x0, y0);
    std::vector<INPUT> seq;
    seq.push_back(mouse_input(x0, y0, MOUSEEVENTF_LEFTDOWN));
    for (int i = 1; i <= 10; ++i) {
        seq.push_back(mouse_input(x0 + (x1 - x0) * i / 10, y0 + (y1 - y0) * i / 10, 0));
    }
    seq.push_back(mouse_input(x1, y1, MOUSEEVENTF_LEFTUP));
    send(seq);
    app.pump(500);
}

void click(const App &app, int x, int y, int count = 1) {
    mouse_to(x, y);
    app.pump(80);
    require_target(hwnd_of(app), x, y);
    std::vector<INPUT> seq;
    for (int i = 0; i < count; ++i) {
        seq.push_back(mouse_input(x, y, MOUSEEVENTF_LEFTDOWN));
        seq.push_back(mouse_input(x, y, MOUSEEVENTF_LEFTUP));
    }
    send(seq);
    app.pump(500);
}

INPUT key(WORD vk, bool up) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0U;
    if (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN || vk == VK_LWIN) {
        in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    }
    return in;
}

void win_plus(const App &app, WORD vk) {
    require_foreground(hwnd_of(app), "Win+arrow");
    send({key(VK_LWIN, false), key(vk, false), key(vk, true), key(VK_LWIN, true)});
    app.pump(700);
}

// Escape after a half snap closes Snap Assist. It is only sent to the test
// window or to Snap Assist (an Explorer shell window that is not a File
// Explorer folder, the desktop or the taskbar); otherwise it is skipped.
void dismiss_snap_assist(const App &app) {
    const HWND fg = GetForegroundWindow();
    bool ok = fg == hwnd_of(app);
    if (!ok && fg != nullptr) {
        DWORD pid = 0;
        GetWindowThreadProcessId(fg, &pid);
        wchar_t path[MAX_PATH] = {};
        DWORD len = MAX_PATH;
        HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (proc != nullptr) {
            QueryFullProcessImageNameW(proc, 0, path, &len);
            CloseHandle(proc);
        }
        const wchar_t *exe = std::wcsrchr(path, L'\\');
        wchar_t cls[128] = {};
        GetClassNameW(fg, cls, 128);
        const bool shell = exe != nullptr && _wcsicmp(exe + 1, L"explorer.exe") == 0;
        const bool folder_or_desktop = std::wcscmp(cls, L"CabinetWClass") == 0 ||
                                       std::wcscmp(cls, L"ExploreWClass") == 0 || std::wcscmp(cls, L"Progman") == 0 ||
                                       std::wcscmp(cls, L"WorkerW") == 0 || std::wcscmp(cls, L"Shell_TrayWnd") == 0;
        ok = shell && !folder_or_desktop;
    }
    if (ok) {
        send({key(VK_ESCAPE, false), key(VK_ESCAPE, true)});
    }
    app.pump(300);
}

// Bring our window to the foreground so input reaches it.
void focus(HWND hwnd) {
    // The process that sent the last input may take the foreground. A mouse
    // move of zero pixels counts as input and has no side effects. (An Alt
    // tap would also work, but when our window already has focus it starts
    // the modal system menu loop and the test hangs.)
    INPUT nudge{};
    nudge.type = INPUT_MOUSE;
    nudge.mi.dwFlags = MOUSEEVENTF_MOVE;
    send({nudge});
    SetForegroundWindow(hwnd);
    BringWindowToTop(hwnd);
}

// ---- screen capture -----------------------------------------------------------

Rgb screen_pixel(int x, int y) {
    HDC screen = GetDC(nullptr);
    const COLORREF c = GetPixel(screen, x, y);
    ReleaseDC(nullptr, screen);
    return Rgb{GetRValue(c), GetGValue(c), GetBValue(c)};
}

UINT nc_hit(HWND hwnd, int x, int y) {
    return static_cast<UINT>(SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(x, y)));
}

const char *ht_name(UINT ht) {
    switch (ht) {
    case HTCLIENT: return "HTCLIENT";
    case HTCAPTION: return "HTCAPTION";
    case HTLEFT: return "HTLEFT";
    case HTRIGHT: return "HTRIGHT";
    case HTTOP: return "HTTOP";
    case HTBOTTOM: return "HTBOTTOM";
    case HTTOPLEFT: return "HTTOPLEFT";
    case HTTOPRIGHT: return "HTTOPRIGHT";
    case HTBOTTOMLEFT: return "HTBOTTOMLEFT";
    case HTBOTTOMRIGHT: return "HTBOTTOMRIGHT";
    case HTMINBUTTON: return "HTMINBUTTON";
    case HTMAXBUTTON: return "HTMAXBUTTON";
    case HTCLOSE: return "HTCLOSE";
    default: return "other";
    }
}

// Hit test every region at the window's current scale.
void check_hitboxes(Report &report, const App &app, HWND hwnd, const char *when) {
    const RECT r = window_rect(hwnd);
    const float s = app.scale();
    auto px = [s](float v) { return static_cast<int>(std::lround(v * s)); };
    const int b = std::max(1, px(kResizeBorder) / 2);
    const int mx = (r.left + r.right) / 2;
    const int my = (r.top + r.bottom) / 2;
    struct Probe {
        const char *what;
        int x;
        int y;
        UINT expect;
    };
    std::vector<Probe> probes = {
        {"left edge", r.left + b, my, HTLEFT},
        {"right edge", r.right - 1 - b, my, HTRIGHT},
        {"top edge", mx, r.top + b, HTTOP},
        {"bottom edge", mx, r.bottom - 1 - b, HTBOTTOM},
        {"top-left corner", r.left + b, r.top + b, HTTOPLEFT},
        {"top-right corner", r.right - 1 - b, r.top + b, HTTOPRIGHT},
        {"bottom-left corner", r.left + b, r.bottom - 1 - b, HTBOTTOMLEFT},
        {"bottom-right corner", r.right - 1 - b, r.bottom - 1 - b, HTBOTTOMRIGHT},
        {"title bar", mx, r.top + px(kTitleBarHeight / 2.0f), HTCAPTION},
        {"content", mx, my, HTCLIENT},
        {"just inside the resize band", r.left + px(kResizeBorder) + 2, my, HTCLIENT},
    };
    static const UINT kLights[3] = {HTCLOSE, HTMINBUTTON, HTMAXBUTTON};
    static const char *const kLightNames[3] = {"red light", "yellow light", "green light"};
    for (int i = 0; i < 3; ++i) {
        const mv_rect l = App::light_rect(i);
        probes.push_back({kLightNames[i], r.left + px(l.x + l.width / 2.0f), r.top + px(l.y + l.height / 2.0f),
                          kLights[i]});
    }
    int wrong = 0;
    for (const Probe &p : probes) {
        const UINT got = nc_hit(hwnd, p.x, p.y);
        if (got != p.expect) {
            ++wrong;
            report.note(std::string(when) + ": " + p.what + " -> " + ht_name(got) + ", expected " +
                        ht_name(p.expect));
        }
    }
    report.check(wrong == 0, std::string("WM_NCHITTEST matches the drawing for all 8 edges, title bar, "
                                         "traffic lights and content (") +
                                 when + fmt(", scale %.2f)", static_cast<double>(s)));
}

// mv_window_get_screen_bounds (queried on each call) matches what Windows
// says about the client area (physical pixels; borderless, so the frame is
// the client area).
void check_screen_bounds(Report &report, const App &app, HWND hwnd, const char *when) {
    RECT client{};
    GetClientRect(hwnd, &client);
    POINT origin{0, 0};
    ClientToScreen(hwnd, &origin);
    mv_irect c{};
    mv_irect f{};
    const mv_result r = mv_window_get_screen_bounds(app.window, &c, &f);
    report.check(r == MV_OK && c.x == origin.x && c.y == origin.y && c.width == width(client) &&
                     c.height == height(client) && f.x == c.x && f.y == c.y && f.width == c.width &&
                     f.height == c.height,
                 fmt("screen bounds = client area at (%.0f,%.0f) %.0fx%.0f", origin.x, origin.y, width(client),
                     height(client)) +
                     " (" + when + ")");
}

void check_pixels(Report &report, const App &app, HWND hwnd, const char *when) {
    focus(hwnd);
    app.pump(250);
    const RECT r = window_rect(hwnd);
    const float s = app.scale();
    const Rgb side = screen_pixel(r.left + static_cast<int>(kSidebarWidth * s / 2.0f), (r.top + r.bottom) / 2);
    const Rgb content = screen_pixel(r.right - static_cast<int>(40.0f * s), r.bottom - static_cast<int>(40.0f * s));
    report.check(near_color(side, kSidebar) && near_color(content, kContent),
                 std::string("captured sidebar and content pixels correct, no black areas (") + when + ")");
}

// Partial redraws keep the rest of the window. Repaints small rects one
// frame at a time (each a separate present, so both swap chain buffers are
// used) and then captures points that were not repainted since the last
// full frame. Checks after an odd and an even number of frames, because a
// two-buffer flip chain alternates between two back buffers.
void check_partial_redraws(Report &report, App &app, HWND hwnd, const char *when) {
    focus(hwnd);
    app.pump(300);
    const RECT r = window_rect(hwnd);
    const float s = app.scale();
    auto at = [&](float lx, float ly) {
        return screen_pixel(r.left + static_cast<int>(lx * s), r.top + static_cast<int>(ly * s));
    };
    struct Probe {
        float x;
        float y;
        mv_color expect;
    };
    const Probe probes[] = {
        {kSidebarWidth / 2.0f, 300.0f, kSidebar},      // sidebar
        {500.0f, kTitleBarHeight / 2.0f, kTitle},      // title bar
        {700.0f, 420.0f, kContent},                    // content, bottom right
        {300.0f, 120.0f, kContent},                    // content, top left
    };
    // Small rects away from every probe.
    const mv_rect spots[] = {
        {20.0f, 80.0f, 30.0f, 30.0f},  {400.0f, 250.0f, 30.0f, 30.0f}, {600.0f, 100.0f, 30.0f, 30.0f},
        {100.0f, 450.0f, 30.0f, 30.0f}, {450.0f, 400.0f, 30.0f, 30.0f}, {300.0f, 5.0f, 30.0f, 30.0f},
        {650.0f, 300.0f, 30.0f, 30.0f}, {150.0f, 200.0f, 30.0f, 30.0f},
    };
    int frames_done = 0;
    for (int round = 0; round < 2; ++round) {
        const int count = round == 0 ? 7 : 1; // 7 then 8 partial frames in total
        for (int i = 0; i < count; ++i) {
            const int before = app.paints;
            mv_window_invalidate_rect(app.window, &spots[frames_done % 8]);
            const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
            while (app.paints == before && std::chrono::steady_clock::now() < end) {
                mv_wait_events(5);
            }
            app.pump(40);
            ++frames_done;
        }
        app.pump(150);
        int wrong = 0;
        for (const Probe &p : probes) {
            const Rgb got = at(p.x, p.y);
            if (!near_color(got, p.expect)) {
                ++wrong;
                report.note(std::string(when) +
                            fmt(": pixel at logical (%.0f,%.0f) is %.0f,%.0f", p.x, p.y, got.r, got.g) +
                            fmt(",%.0f after %.0f partial frames", got.b, frames_done));
            }
        }
        report.check(wrong == 0, std::string("undamaged pixels survive partial redraws (") + when +
                                     fmt(", %.0f frames)", frames_done));
    }
}

// A plain colored popup that never takes focus, placed right below `above`
// in the z-order: something known for the acrylic backdrop to blur.
HWND color_window(const RECT &r, COLORREF color, HWND above) {
    wchar_t name[48];
    std::swprintf(name, 48, L"MiyovBackdropProbe%06lX", static_cast<unsigned long>(color));
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hbrBackground = CreateSolidBrush(color);
    wc.lpszClassName = name;
    RegisterClassExW(&wc); // fails harmlessly if already registered
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, name, L"", WS_POPUP, r.left, r.top,
                                width(r), height(r), nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    SetWindowPos(hwnd, above, r.left, r.top, width(r), height(r), SWP_NOACTIVATE | SWP_SHOWWINDOW);
    return hwnd;
}

// Windows 11 acrylic: make the sidebar fully transparent, put a red|blue
// edge behind it and capture. The colors must show through (translucency
// works) and the edge must be smeared (it is a blur, not plain glass).
DWORD windows_build() {
    using RtlGetVersionFn = LONG(WINAPI *)(OSVERSIONINFOW *);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto fn = ntdll != nullptr
                  ? reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void *>(GetProcAddress(ntdll, "RtlGetVersion")))
                  : nullptr;
    OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    return fn != nullptr && fn(&info) == 0 ? info.dwBuildNumber : 0;
}

bool transparency_effects_on() {
    DWORD value = 1;
    DWORD size = sizeof(value);
    const LSTATUS status =
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &value, &size);
    return status != ERROR_SUCCESS || value != 0;
}

struct BlurProbe {
    bool through = false;
    bool blurred = false;
    std::string text;
};

// Make the sidebar fully transparent over a red|blue edge, capture.
BlurProbe probe_blur(App &glass, HWND hwnd) {
    const RECT r = window_rect(hwnd);
    const float s = glass.scale();
    const int edge = r.left + static_cast<int>(kSidebarWidth * s / 2.0f);
    const int top = r.top + static_cast<int>(80.0f * s);
    const int bottom = r.bottom - static_cast<int>(20.0f * s);
    HWND red = color_window(RECT{r.left - 60, top, edge, bottom}, RGB(255, 0, 0), hwnd);
    HWND blue = color_window(RECT{edge, top, r.left + static_cast<int>(kSidebarWidth * s) + 60, bottom},
                             RGB(0, 0, 255), hwnd);
    glass.sidebar_alpha = 0.0f;
    mv_window_invalidate_rect(glass.window, nullptr);
    // Acrylic turns into a solid color while the window is inactive, and the
    // red/blue windows just created can take the foreground: retry focus.
    focus(hwnd);
    glass.pump(1000);
    for (int attempt = 0; attempt < 3 && GetForegroundWindow() != hwnd; ++attempt) {
        focus(hwnd);
        glass.pump(700);
    }
    const int y = (top + bottom) / 2;
    Rgb far_red = screen_pixel(r.left + static_cast<int>(10.0f * s), y);
    Rgb far_blue = screen_pixel(r.left + static_cast<int>((kSidebarWidth - 10.0f) * s), y);
    Rgb near_edge = screen_pixel(edge - 2, y);
    std::string how;
    if (!(far_red.r > far_red.b + 40 && far_blue.b > far_blue.r + 40)) {
        // DWM sometimes keeps the inactive (solid) acrylic after a
        // programmatic activation: a real click on the title bar activates
        // the window the way a user does. Then look again.
        click(glass, r.right - static_cast<int>(120.0f * s), r.top + static_cast<int>(kTitleBarHeight * s / 2.0f));
        glass.pump(1000);
        far_red = screen_pixel(r.left + static_cast<int>(10.0f * s), y);
        far_blue = screen_pixel(r.left + static_cast<int>((kSidebarWidth - 10.0f) * s), y);
        near_edge = screen_pixel(edge - 2, y);
        how = "after a click on the title bar, ";
    }
    BlurProbe p;
    p.text = std::string(GetForegroundWindow() == hwnd ? "" : "window NOT active, ") + how +
             fmt("far red side %.0f,%.0f,%.0f", far_red.r, far_red.g, far_red.b) +
             fmt(", far blue side %.0f,%.0f,%.0f", far_blue.r, far_blue.g, far_blue.b) +
             fmt(", 2 px left of the edge %.0f,%.0f,%.0f", near_edge.r, near_edge.g, near_edge.b);
    p.through = far_red.r > far_red.b + 40 && far_blue.b > far_blue.r + 40;
    p.blurred = near_edge.b > far_red.b + 20 && near_edge.r > far_blue.r + 20;
    DestroyWindow(red);
    DestroyWindow(blue);
    glass.sidebar_alpha = 1.0f;
    mv_window_invalidate_rect(glass.window, nullptr);
    glass.pump(300);
    return p;
}

void check_acrylic(Report &report, App &glass, HWND hwnd) {
    char description[200] = {};
    mv_window_backdrop_description(glass.window, description, sizeof(description));
    report.note(std::string("backdrop: ") + description);
    const DWORD build = windows_build();
    const bool blur = mv_window_has_blur_backdrop(glass.window);
    if (!blur) {
        // Every Windows 10 and 11 build has at least the accent blur.
        const bool expected = build >= 10240 && transparency_effects_on();
        report.check(!expected, fmt("a blur backdrop on Windows build %.0f with Transparency effects on",
                                    static_cast<double>(build)));
        if (!expected) {
            report.note("Transparency effects are off in Settings; blur pixel check skipped");
        }
        return;
    }
    const BlurProbe p = probe_blur(glass, hwnd);
    report.note(p.text);
    report.check(p.through, "acrylic: colors behind the window show through a transparent sidebar");
    report.check(p.blurred, "acrylic: a sharp red|blue edge behind the window comes out blurred");
}

// GPU release while idle (backend_d2d.cpp, "GPU release"). The policy and
// the user-visible behavior:
//   - not used by a window that draws a frame now and then (typing);
//   - used for a stream of frames, and not released right after it stops;
//   - released after the idle time, when minimized, or in the background;
//   - the window keeps showing its last frame through the release;
//   - the first frame after it draws on the CPU at once (no stall), and for
//     a stream of frames the GPU comes back from a background thread without
//     a blank frame.
// MIYOV_GPU_RELEASE_ON_WARP=1 lets machines without a GPU (CI) run it too.
bool has(const char *text, const char *part) { return std::strstr(text, part) != nullptr; }

// Handles the messages of all windows of this thread for a while.
void pump_messages(int ms) {
    const ULONGLONG end = GetTickCount64() + static_cast<ULONGLONG>(ms);
    while (GetTickCount64() < end) {
        MSG m{};
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE) != FALSE) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        Sleep(10);
    }
}

// How many corners of a window show the plain color window behind it: 4 when
// they are round, 0 when they are square.
int round_corners(HWND hwnd) {
    SetWindowPos(hwnd, HWND_TOPMOST, 120, 120, 0, 0, SWP_NOSIZE | SWP_SHOWWINDOW);
    pump_messages(400);
    RECT r{};
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r)))) {
        r = window_rect(hwnd);
    }
    HWND behind = color_window(RECT{r.left - 40, r.top - 40, r.right + 40, r.bottom + 40}, RGB(255, 0, 255), hwnd);
    pump_messages(400);
    int seen = 0;
    for (const POINT p : {POINT{r.left + 1, r.top + 1}, POINT{r.right - 2, r.top + 1}, POINT{r.left + 1, r.bottom - 2},
                          POINT{r.right - 2, r.bottom - 2}}) {
        // The shadow darkens the color, but it stays without green.
        const Rgb c = screen_pixel(p.x, p.y);
        seen += c.r > 90 && c.b > 90 && c.g < c.r / 3 ? 1 : 0;
    }
    DestroyWindow(behind);
    return seen;
}

// A window with the title bar of the OS has the corners that Windows gives
// every program: round on Windows 11, square before it.
void check_native_corners(Report &report) {
    HWND plain = CreateWindowExW(0, L"STATIC", L"Plain", WS_OVERLAPPEDWINDOW, 120, 120, 400, 300, nullptr, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
    const int expected = round_corners(plain);
    DestroyWindow(plain);

    mv_window_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.title = "Native title bar";
    desc.width = 400;
    desc.height = 300;
    desc.flags = MV_WINDOW_RESIZABLE;
    desc.chrome = MV_CHROME_NATIVE;
    mv_window *window = nullptr;
    if (mv_window_create(&desc, &window) != MV_OK) {
        report.check(false, "could not open the window with the title bar of the OS");
        return;
    }
    mv_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    mv_window_get_surface(window, &surface);
    const int got = round_corners(static_cast<HWND>(surface.native_window));
    mv_window_destroy(window);
    report.check(got == expected, fmt("a window with the title bar of the OS has %.0f round corners, a plain Win32 "
                                      "window %.0f",
                                      got, expected));
}

void check_gpu_release(Report &report, uint32_t flags, const char *which) {
    _putenv_s("MIYOV_GPU_IDLE_RELEASE_SECONDS", "3");
    _putenv_s("MIYOV_GPU_RELEASE_ON_WARP", "1");
    App app;
    if (!app.open(flags)) {
        report.check(false, std::string("could not open the window for the GPU release test (") + which + ")");
        return;
    }
    mv_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    mv_window_get_surface(app.window, &surface);
    HWND hwnd = static_cast<HWND>(surface.native_window);
    SetWindowPos(hwnd, nullptr, 60, 60, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    const bool opaque = (flags & MV_WINDOW_TRANSPARENT) == 0U;
    const std::string w = std::string(" (") + which + ")";
    auto desc = [&] { return std::string(mv_canvas_backend_description(app.canvas)); };
    auto released = [&] { return has(mv_canvas_backend_description(app.canvas), "GPU released while idle"); };
    auto redraw_spot = [&] {
        const mv_rect spot{400.0f, 250.0f, 30.0f, 30.0f};
        const int before = app.paints;
        mv_window_invalidate_rect(app.window, &spot);
        for (int i = 0; i < 50 && app.paints == before; ++i) {
            app.pump(10);
        }
        return app.paints > before;
    };

    // Frames without a pause until the GPU is there.
    auto stream = [&] {
        for (int i = 0; i < 200 && has(desc().c_str(), "(warp, GPU"); ++i) {
            redraw_spot();
        }
        return !has(desc().c_str(), "(warp, GPU");
    };

    focus(hwnd);
    app.pump(600);
    for (int i = 0; i < 8; ++i) {
        redraw_spot();
        app.pump(150);
    }
    report.check(has(desc().c_str(), "GPU not needed yet"), "eight frames with pauses draw without the GPU: " + desc() + w);
    if (opaque) {
        check_pixels(report, app, hwnd, "without the GPU: pixels intact");
    }
    report.check(stream(), "a stream of frames gets the GPU: " + desc() + w);
    if (opaque) {
        check_pixels(report, app, hwnd, "with the GPU: pixels intact");
    }
    focus(hwnd);
    mv_canvas_trim(app.canvas);
    report.check(!released(), "GPU kept right after drawing stops, window in the foreground" + w);

    // Idle in the foreground past MIYOV_GPU_IDLE_RELEASE_SECONDS.
    focus(hwnd);
    app.pump(3300);
    focus(hwnd);
    mv_canvas_trim(app.canvas);
    report.check(released() && has(desc().c_str(), "last when idle"),
                 "GPU released after the idle time: " + desc() + w);
    if (opaque) {
        check_pixels(report, app, hwnd, "GPU released: last frame still shown");
    }

    // The first frame after the release: drawn on the CPU, no stall.
    // (The GPU can be back within the same pump, so read the backend's own
    // measurement of that first frame rather than the last paint.)
    const bool drew = redraw_spot();
    const std::string after = desc();
    const char *cpu = std::strstr(after.c_str(), "first frame after it drawn on the CPU in ");
    const double first_ms = cpu != nullptr ? std::atof(cpu + std::strlen("first frame after it drawn on the CPU in ")) : -1.0;
    report.check(drew && cpu != nullptr,
                 fmt("first frame after the release drawn at once on the CPU (%.1f ms)", first_ms) + w);
    report.check(first_ms >= 0.0 && first_ms < 50.0,
                 fmt("no stall on the first frame after the release (%.1f ms, limit 50 ms)", first_ms) + w);

    // The GPU comes back for a stream of frames, from a background thread.
    report.check(stream() && has(desc().c_str(), "GPU came back"), "GPU came back: " + desc() + w);
    {
        const std::string back = desc();
        const char *blocked = std::strstr(back.c_str(), "window thread blocked ");
        const double block_ms = blocked != nullptr ? std::atof(blocked + std::strlen("window thread blocked ")) : -1.0;
        report.check(block_ms >= 0.0 && block_ms < 50.0,
                     fmt("switching back to the GPU blocks the window thread briefly (%.1f ms, limit 50 ms)",
                         block_ms) + w);
    }
    if (opaque) {
        check_pixels(report, app, hwnd, "GPU came back: pixels intact");
    }
    report.check(redraw_spot() && !released(), "drawing continues on the GPU after it came back" + w);

    // Minimized: released at the next trim, without the idle time.
    ShowWindow(hwnd, SW_MINIMIZE);
    app.pump(400);
    mv_canvas_trim(app.canvas);
    report.check(released() && has(desc().c_str(), "last when minimized"), "GPU released when minimized" + w);
    ShowWindow(hwnd, SW_RESTORE);
    app.pump(600);
    stream();
    report.check(!released(), "GPU back after restoring from minimized" + w);
    if (opaque) {
        check_pixels(report, app, hwnd, "restored after a GPU release");
    }

    // In the background: released at the next trim, without the idle time.
    redraw_spot();
    const RECT r = window_rect(hwnd);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH));
    wc.lpszClassName = L"MiyovForegroundProbe";
    RegisterClassExW(&wc); // fails harmlessly if already registered
    HWND other = CreateWindowExW(0, wc.lpszClassName, L"other app", WS_POPUP | WS_VISIBLE, r.right + 10, r.top,
                                 200, 200, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    for (int i = 0; i < 3 && GetForegroundWindow() != other; ++i) {
        focus(other);
        app.pump(200);
    }
    app.pump(400);
    mv_canvas_trim(app.canvas);
    report.check(GetForegroundWindow() != hwnd && released() && has(desc().c_str(), "last when in the background"),
                 "GPU released when the window is in the background" + w);
    DestroyWindow(other);
    focus(hwnd);
    app.pump(300);
    stream();
    report.check(!released(), "GPU back when the window is used again" + w);
    report.note("renderer after the GPU release test" + w + ": " + desc());
    report.check(!app.failed, "no rendering errors through GPU release and return" + w);
    app.close();
    _putenv_s("MIYOV_GPU_IDLE_RELEASE_SECONDS", "");
    _putenv_s("MIYOV_GPU_RELEASE_ON_WARP", "");
}

// Which backdrop works on this machine: every tier, with and without the
// redirection bitmap, through the same pixel probe. Reported, not gated;
// it tells which tier the default selection should use on this build.
void backdrop_matrix(Report &report) {
    static const char *const kTiers[] = {"system", "accent-acrylic", "accent-blur", "mica"};
    for (const char *tier : kTiers) {
        for (int redirection = 0; redirection < 2; ++redirection) {
            _putenv_s("MIYOV_BACKDROP", tier);
            _putenv_s("MIYOV_WIN32_REDIRECTION", redirection != 0 ? "1" : "0");
            App glass;
            if (!glass.open(MV_WINDOW_TRANSPARENT)) {
                report.note(std::string("matrix ") + tier + ": could not open the window");
                continue;
            }
            mv_surface_desc surface{};
            surface.struct_size = sizeof(surface);
            mv_window_get_surface(glass.window, &surface);
            HWND hwnd = static_cast<HWND>(surface.native_window);
            SetWindowPos(hwnd, nullptr, 60, 60, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
            glass.pump(300);
            char description[200] = {};
            mv_window_backdrop_description(glass.window, description, sizeof(description));
            std::string line = std::string("matrix ") + tier + (redirection != 0 ? " +redirection" : "") + ": " +
                               description;
            if (mv_window_has_blur_backdrop(glass.window)) {
                const BlurProbe p = probe_blur(glass, hwnd);
                line += std::string(" -> shows through: ") + (p.through ? "yes" : "no") +
                        ", blurred: " + (p.blurred ? "yes" : "no") + " (" + p.text + ")";
            } else {
                line += " -> not applied";
            }
            report.note(line);
            glass.close();
        }
    }
    _putenv_s("MIYOV_BACKDROP", "");
    _putenv_s("MIYOV_WIN32_REDIRECTION", "");
}

} // namespace

int main() {
    // A test that waits forever (a modal loop nobody ends) should fail with
    // a reason, before ctest's timeout kills it without one.
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(240));
        std::puts("FAIL  watchdog: no finish after 240 s; the last line above is the last step that completed");
        std::fflush(stdout);
        ExitProcess(1);
    }).detach();

    // Same awareness as the window, so all coordinates here are physical.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Report report;

    // ===== opaque window: geometry, input, DPI ===============================
    App app;
    if (!app.open()) {
        std::puts("FAIL  could not open window and canvas");
        return 1;
    }
    report.check(std::strcmp(mv_window_backend_name(), "win32") == 0, "window backend is win32");
    report.check(mv_canvas_backend(app.canvas) == MV_RENDER_BACKEND_DIRECT2D,
                 std::string("renderer is Direct2D: ") + mv_canvas_backend_description(app.canvas));
    mv_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    mv_window_get_surface(app.window, &surface);
    HWND hwnd = static_cast<HWND>(surface.native_window);
    SetWindowPos(hwnd, nullptr, 60, 60, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    focus(hwnd);
    app.pump(600);
    const float s0 = app.scale();
    auto px = [&app](float v) { return static_cast<int>(std::lround(v * app.scale())); };
    report.note(fmt("monitor scale %.2f", static_cast<double>(s0)));

    // Size: requested logical size at any scale (this caught a 1.25x bug).
    {
        RECT client{};
        GetClientRect(hwnd, &client);
        int32_t lw = 0;
        int32_t lh = 0;
        mv_window_get_size(app.window, &lw, &lh);
        report.check(lw == kWidth && lh == kHeight && within(width(client), px(kWidth), 1) &&
                         within(height(client), px(kHeight), 1),
                     fmt("opens at logical 800x500 = %.0fx%.0f px (client %.0fx%.0f)", px(kWidth),
                         px(kHeight), width(client), height(client)));
        report.check(width(client) == width(window_rect(hwnd)), "borderless: no visible OS frame");
    }

    // DWM: Windows 11 rounded corners (attribute accepted on build 22000+).
    {
        const int round = 2; // DWMWCP_ROUND
        const HRESULT hr = DwmSetWindowAttribute(hwnd, 33, &round, sizeof(round));
        if (SUCCEEDED(hr)) {
            report.check(true, "DWM accepts rounded corners (Windows 11)");
        } else {
            report.note("rounded corners not supported by this Windows build (Windows 10 / Server 2022)");
        }
        BOOL composition = FALSE;
        DwmIsCompositionEnabled(&composition);
        report.check(composition != FALSE, "DWM composition on (drop shadow, snap previews)");
    }

    check_hitboxes(report, app, hwnd, "initial");
    check_pixels(report, app, hwnd, "initial");
    check_screen_bounds(report, app, hwnd, "initial");

    // Title bar drag.
    {
        const int moves_before = app.moves;
        const RECT before = window_rect(hwnd);
        const int sx = before.left + px(400.0f);
        const int sy = before.top + px(kTitleBarHeight / 2.0f);
        drag(app, sx, sy, sx + 120, sy + 60);
        const RECT after = window_rect(hwnd);
        report.check(within(after.left - before.left, 120, 4) && within(after.top - before.top, 60, 4) &&
                         width(after) == width(before),
                     fmt("title bar drag moves window by (120,60) (got %.0f,%.0f)", after.left - before.left,
                         after.top - before.top));
        report.check(app.moves == moves_before, "no MV_EVENT_MOVE on Windows (the position is queried)");
        check_screen_bounds(report, app, hwnd, "after the drag");
    }

    // Double-click maximize / restore.
    {
        const RECT before = window_rect(hwnd);
        click(app, before.left + px(400.0f), before.top + px(kTitleBarHeight / 2.0f), 2);
        HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(mon, &mi);
        RECT client{};
        GetClientRect(hwnd, &client);
        POINT origin{0, 0};
        ClientToScreen(hwnd, &origin);
        const bool fills = origin.x == mi.rcWork.left && origin.y == mi.rcWork.top &&
                           width(client) == width(mi.rcWork) && height(client) == height(mi.rcWork);
        report.check(IsZoomed(hwnd) != FALSE && mv_window_is_maximized(app.window),
                     "double-click on title bar maximizes");
        report.check(fills, "maximized client fills the work area exactly (taskbar not covered)");
        check_pixels(report, app, hwnd, "maximized");
        check_screen_bounds(report, app, hwnd, "maximized");
        report.check(nc_hit(hwnd, mi.rcWork.left + 1, (mi.rcWork.top + mi.rcWork.bottom) / 2) == HTCLIENT,
                     "no resize edges while maximized");
        const RECT max = window_rect(hwnd);
        click(app, max.left + px(400.0f), max.top + px(kTitleBarHeight / 2.0f), 2);
        const RECT restored = window_rect(hwnd);
        report.check(IsZoomed(hwnd) == FALSE && width(restored) == width(before) &&
                         height(restored) == height(before),
                     "second double-click restores the previous size");
    }

    // Aero Snap with the keyboard.
    {
        focus(hwnd);
        app.pump(200);
        const RECT before = window_rect(hwnd);
        // Win+Up and Win+Down from the normal state. (From a half snap,
        // Win+Up makes a quarter snap instead, so this goes first.)
        win_plus(app, VK_UP);
        report.check(IsZoomed(hwnd) != FALSE, "Win+Up maximizes");
        focus(hwnd);
        win_plus(app, VK_DOWN);
        const RECT back = window_rect(hwnd);
        report.check(IsZoomed(hwnd) == FALSE && IsIconic(hwnd) == FALSE && width(back) == width(before) &&
                         height(back) == height(before),
                     "Win+Down restores the previous size");
        focus(hwnd);
        win_plus(app, VK_LEFT);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        const RECT snapped = window_rect(hwnd);
        report.check(within(snapped.left, mi.rcWork.left, 16) && within(width(snapped), width(mi.rcWork) / 2, 24) &&
                         within(height(snapped), height(mi.rcWork), 24),
                     fmt("Win+Left snaps to the left half (%.0fx%.0f of work area %.0fx%.0f)", width(snapped),
                         height(snapped), width(mi.rcWork), height(mi.rcWork)));
        // After a half snap Windows may show Snap Assist (thumbnails of other
        // windows for the other half). Escape closes it; otherwise it eats
        // the next mouse clicks.
        dismiss_snap_assist(app);
        ShowWindow(hwnd, SW_RESTORE);
        SetWindowPos(hwnd, nullptr, before.left, before.top, width(before), height(before),
                     SWP_NOZORDER | SWP_NOACTIVATE);
        focus(hwnd);
        app.pump(400);
    }

    // 8-edge resize with the real mouse.
    struct Edge {
        const char *name;
        float fx;
        float fy;
        int dx;
        int dy;
        long dw;
        long dh;
        bool moves_x;
        bool moves_y;
    };
    const Edge edges[] = {
        {"right", 1.0f, 0.5f, 40, 0, 40, 0, false, false},
        {"bottom", 0.5f, 1.0f, 0, 40, 0, 40, false, false},
        {"left", 0.0f, 0.5f, -40, 0, 40, 0, true, false},
        {"top", 0.5f, 0.0f, 0, -40, 0, 40, false, true},
        {"bottom-right", 1.0f, 1.0f, -30, -30, -30, -30, false, false},
        {"top-left", 0.0f, 0.0f, 30, 30, -30, -30, true, true},
        {"top-right", 1.0f, 0.0f, 30, -30, 30, 30, false, true},
        {"bottom-left", 0.0f, 1.0f, -30, 30, 30, 30, true, false},
    };
    for (const Edge &e : edges) {
        const RECT g = window_rect(hwnd);
        const int inset = std::max(1, px(kResizeBorder) / 2);
        const int sx = e.fx == 0.0f ? g.left + inset : (e.fx == 1.0f ? g.right - 1 - inset : (g.left + g.right) / 2);
        const int sy = e.fy == 0.0f ? g.top + inset : (e.fy == 1.0f ? g.bottom - 1 - inset : (g.top + g.bottom) / 2);
        drag(app, sx, sy, sx + e.dx, sy + e.dy);
        const RECT a = window_rect(hwnd);
        const bool size_ok = within(width(a) - width(g), e.dw, 3) && within(height(a) - height(g), e.dh, 3);
        const bool pos_ok = (e.moves_x ? within(a.left - g.left, -e.dw, 3) : a.left == g.left) &&
                            (e.moves_y ? within(a.top - g.top, -e.dh, 3) : a.top == g.top);
        report.check(size_ok && pos_ok,
                     std::string("resize from ") + e.name +
                         fmt(" edge (size change %.0fx%.0f, move %.0f,%.0f)", width(a) - width(g),
                             height(a) - height(g), a.left - g.left, a.top - g.top));
    }
    check_pixels(report, app, hwnd, "after 8 resizes");

    // Minimum size: drag the corner far inwards.
    {
        const RECT g = window_rect(hwnd);
        const int inset = std::max(1, px(kResizeBorder) / 2);
        drag(app, g.right - 1 - inset, g.bottom - 1 - inset, g.left + 20, g.top + 20);
        RECT client{};
        GetClientRect(hwnd, &client);
        report.check(within(width(client), px(static_cast<float>(kMinWidth)), 1) &&
                         within(height(client), px(static_cast<float>(kMinHeight)), 1),
                     fmt("minimum size is 160x100 logical (client %.0fx%.0f)", width(client), height(client)));
        // Paints stop as soon as input stops, even pinned at the minimum.
        app.pump(300);
        const int before = app.paints;
        std::string why;
        {
            const IdleWatch watch(app);
            app.pump(1500);
            why = app.paints == before ? std::string() : watch.explain();
        }
        report.check(app.paints == before,
                     fmt("no repaints while idle at minimum size (%.0f frames in 1.5 s)", app.paints - before) + why);
        // Small enough that 1.5x still fits on a 1024x768 CI screen
        // (Windows clamps a window to about the screen size).
        SetWindowPos(hwnd, nullptr, 20, 20, px(static_cast<float>(kDpiWidth)), px(static_cast<float>(kDpiHeight)),
                     SWP_NOZORDER);
        app.pump(400);
    }

    // Mixed DPI: the message Windows sends when moving to a 150% monitor.
    {
        const float base = app.scale();
        const UINT base_dpi = static_cast<UINT>(std::lround(base * 96.0f));
        const UINT high_dpi = static_cast<UINT>(std::lround(base * 96.0f * 1.5f));
        const float high = static_cast<float>(high_dpi) / 96.0f;
        RECT g = window_rect(hwnd);
        RECT suggested{g.left, g.top, g.left + static_cast<LONG>(std::lround(kDpiWidth * high)),
                       g.top + static_cast<LONG>(std::lround(kDpiHeight * high))};
        SendMessageW(hwnd, WM_DPICHANGED, MAKEWPARAM(high_dpi, high_dpi), reinterpret_cast<LPARAM>(&suggested));
        app.pump(500);
        int32_t lw = 0;
        int32_t lh = 0;
        int32_t pw = 0;
        int32_t ph = 0;
        mv_window_get_size(app.window, &lw, &lh);
        mv_window_get_pixel_size(app.window, &pw, &ph);
        report.check(std::fabs(app.scale() - high) < 0.01f && lw == kDpiWidth && lh == kDpiHeight &&
                         within(pw, width(suggested), 1) && within(ph, height(suggested), 1),
                     fmt("WM_DPICHANGED to %.2fx: logical size kept, %.0fx%.0f px", static_cast<double>(high),
                         pw, ph));
        check_hitboxes(report, app, hwnd, "after DPI change up");
        check_pixels(report, app, hwnd, "after DPI change up");
        g = window_rect(hwnd);
        suggested = RECT{g.left, g.top, g.left + static_cast<LONG>(std::lround(kDpiWidth * base)),
                         g.top + static_cast<LONG>(std::lround(kDpiHeight * base))};
        SendMessageW(hwnd, WM_DPICHANGED, MAKEWPARAM(base_dpi, base_dpi), reinterpret_cast<LPARAM>(&suggested));
        app.pump(500);
        mv_window_get_size(app.window, &lw, &lh);
        report.check(std::fabs(app.scale() - base) < 0.01f && lw == kDpiWidth && lh == kDpiHeight,
                     "WM_DPICHANGED back: original scale and logical size");
        check_hitboxes(report, app, hwnd, "after DPI change back");
    }

    // Partial redraws at the normal size.
    SetWindowPos(hwnd, nullptr, 60, 60, px(kWidth), px(kHeight), SWP_NOZORDER);
    app.pump(400);
    check_partial_redraws(report, app, hwnd, "opaque window");

    // Traffic lights.
    auto click_light = [&](int index) {
        // From the client origin: a maximized window's rect extends past the
        // screen by the hidden frame, the client area does not.
        POINT o{0, 0};
        ClientToScreen(hwnd, &o);
        const mv_rect l = App::light_rect(index);
        click(app, o.x + px(l.x + l.width / 2.0f), o.y + px(l.y + l.height / 2.0f));
    };
    focus(hwnd);
    click_light(2);
    report.check(IsZoomed(hwnd) != FALSE, "green traffic light maximizes");
    focus(hwnd);
    click_light(2);
    report.check(IsZoomed(hwnd) == FALSE, "green traffic light restores");
    click_light(1);
    report.check(IsIconic(hwnd) != FALSE, "yellow traffic light minimizes");
    ShowWindow(hwnd, SW_RESTORE);
    app.pump(600);
    report.check(IsIconic(hwnd) == FALSE, "window restores from minimized");

    app.pump(300);
    const int paints_before = app.paints;
    std::string why_idle;
    {
        const IdleWatch watch(app);
        app.pump(1500);
        why_idle = app.paints == paints_before ? std::string() : watch.explain();
    }
    report.check(app.paints == paints_before,
                 fmt("no repaints while idle after interaction (%.0f frames in 1.5 s)", app.paints - paints_before) +
                     why_idle);

    focus(hwnd);
    click_light(0);
    report.check(app.close_requested, "red traffic light requests close");
    report.check(!app.failed, "no rendering errors (opaque window)");
    app.close();

    // ===== transparent (acrylic) window: no DWM caption glyphs ===============
    App glass;
    if (glass.open(MV_WINDOW_TRANSPARENT)) {
        mv_window_get_surface(glass.window, &surface);
        HWND ghwnd = static_cast<HWND>(surface.native_window);
        glass.pump(500);
        report.check(mv_canvas_supports_transparency(glass.canvas),
                     std::string("transparent window composes with alpha: ") +
                         mv_canvas_backend_description(glass.canvas));
        // The DirectComposition path: the window the demo uses.
        SetWindowPos(ghwnd, nullptr, 60, 60, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
        glass.pump(300);
        check_partial_redraws(report, glass, ghwnd, "transparent window");
        check_acrylic(report, glass, ghwnd);
        const LONG_PTR style = GetWindowLongPtrW(ghwnd, GWL_STYLE);
        report.check((style & WS_SYSMENU) == 0,
                     "transparent window has no WS_SYSMENU, so DWM draws no caption glyphs");
        RECT bounds{};
        const HRESULT hr = DwmGetWindowAttribute(ghwnd, DWMWA_CAPTION_BUTTON_BOUNDS, &bounds, sizeof(bounds));
        report.check(FAILED(hr) || width(bounds) <= 0,
                     fmt("DWM caption button bounds are empty (width %.0f)", width(bounds)));
        // Also at the minimum size, where the user first saw them.
        SetWindowPos(ghwnd, nullptr, 0, 0, 1, 1, SWP_NOMOVE | SWP_NOZORDER);
        glass.pump(400);
        RECT small_bounds{};
        const HRESULT hr2 =
            DwmGetWindowAttribute(ghwnd, DWMWA_CAPTION_BUTTON_BOUNDS, &small_bounds, sizeof(small_bounds));
        report.check(FAILED(hr2) || width(small_bounds) <= 0, "no DWM caption glyphs at the minimum size either");
        report.check((style & (WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME | WS_CAPTION)) ==
                         (WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME | WS_CAPTION),
                     "transparent window keeps the styles Aero Snap and minimize animations need");
        report.check(!glass.failed, "no rendering errors (transparent window)");
        glass.close();
    } else {
        report.check(false, "could not open the transparent window");
    }

    check_native_corners(report);
    check_gpu_release(report, 0U, "opaque window");
    check_gpu_release(report, MV_WINDOW_TRANSPARENT, "transparent window");
    backdrop_matrix(report);
    return report.finish();
}
