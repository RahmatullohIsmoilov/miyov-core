// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// docs/checklists/phase-3.md, steps 1-10 and 12, done on Windows the way a
// person does them: the test starts widget_gallery.exe (path in argv[1]),
// clicks, drags and types into it with SendInput, and reads the result the
// way Narrator does (UI Automation), from screen pixels and from the
// gallery's process counters.
//
//   1  Window style: each radio button switches the title bar at once
//      (caption buttons left for macOS, right for Windows 11 and Linux),
//      the widgets keep their size, Ctrl+Shift+M cycles the three.
//   2  For each style: drag the title bar, double-click it (maximize and
//      restore), resize from the bottom-right corner. With Windows 11 the
//      maximize button answers WM_NCHITTEST with HTMAXBUTTON, which is what
//      makes Windows show the snap layouts flyout on hover.
//   3  Minimize (and back, as the taskbar does it), Maximize, Restore with
//      the Windows 11 buttons and the macOS lights.
//   4  Dark mode: the switch turns the window and title bar dark, Ctrl+D
//      moves the switch back.
//   5  Keyboard only: the Tab ring order and Shift+Tab, Space, arrows,
//      Alt+Down and Enter in the dropdown, PageDown in Release notes and in
//      Files.
//   6  Typing, Shift+Left, Ctrl+C, End, Ctrl+V, Ctrl+Z, Ctrl+Y, Enter.
//   7  Right-click and Shift+F10 open the Name field's menu, Escape closes it.
//   8  Open dialog: the window dims, focus on "Keep editing", Tab stays in
//      the dialog, Escape closes it.
//   2b Snap layouts: hover the maximize button and look for the shell's
//      flyout window next to it. A normal-frame window, a minimal custom
//      title bar, the same with VexelUI's mouse tracking and a plain
//      VexelUI window are hovered first, so a missing flyout says where it
//      is lost (Windows 11 only).
//   9  Where a monitor with another scale is connected, the gallery is moved
//      there and back: the title bar and widgets scale with it.
//   9b Settings > Display > Scale: the display scale goes one step up (125%
//      -> 150%) through the same call Settings makes, the gallery follows
//      (title bar and widgets grow, never stretched by Windows), and the
//      scale is put back, also if the test stops early.
//  10  What Narrator reads: names, control types, toggle states, the slider
//      value, the selected Files row as "N of 10000".
//  12  Idle: 0% CPU, at most 1 wakeup per second across all threads, under
//      20 MB private working set.
//
// Run: ctest --preset windows-native -R native.gallery.win32
//
// Input safety, as in native.chrome.win32: before every mouse press the test
// checks that the window under the cursor is the gallery, and before every
// key that the gallery is the foreground window. Otherwise it sends nothing,
// prints ABORT, closes the gallery and exits 1. Leave the mouse and keyboard
// alone while it runs (about a minute).
//   - Keyboard: if the active keyboard has a Chinese, Japanese or Korean
//     input method, the gallery's window is switched to an installed plain
//     keyboard (US English when installed) and back at the end.
//   - Display scale: step 9b changes it for a few seconds and puts it back.
//   - Snap layouts: step 2b shows four small test windows on top of the
//     gallery, one at a time, and only moves the mouse over them.
//   - Clipboard: step 6 copies "mat". Text you had copied is put back at
//     the end; other clipboard contents (images, files) are not kept.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#include <ole2.h>
#include <psapi.h>
#include <uiautomation.h>

#include <vexel/window.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace {

int failures = 0;
int skipped_steps = 0;

void check(bool ok, const std::string &what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    std::fflush(stdout);
    failures += ok ? 0 : 1;
}

// For checks that wait: the message is built after the wait, so it shows
// the values the check ended with (argument order is unspecified).
template <typename F> void check_lazy(bool ok, F &&message) { check(ok, message()); }

void note(const std::string &what) {
    std::printf("NOTE  %s\n", what.c_str());
    std::fflush(stdout);
}

std::string fmt(const char *f, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof(buf), f, ap);
    va_end(ap);
    return buf;
}

template <typename F> bool wait_for(F &&cond, int ms = 3000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        if (cond()) {
            return true;
        }
        Sleep(40);
    }
    return cond();
}

// ---- COM and UI Automation ----------------------------------------------------

template <typename T> struct Com {
    T *p = nullptr;
    Com() = default;
    Com(const Com &o) : p(o.p) {
        if (p != nullptr) {
            p->AddRef();
        }
    }
    Com &operator=(const Com &o) {
        if (this != &o) {
            if (o.p != nullptr) {
                o.p->AddRef();
            }
            reset();
            p = o.p;
        }
        return *this;
    }
    ~Com() { reset(); }
    void reset() {
        if (p != nullptr) {
            p->Release();
            p = nullptr;
        }
    }
    T **out() {
        reset();
        return &p;
    }
    T *operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

using Element = Com<IUIAutomationElement>;

std::string narrow(const std::wstring &w) {
    if (w.empty()) {
        return {};
    }
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring take(BSTR b) {
    std::wstring out;
    if (b != nullptr) {
        out.assign(b, SysStringLen(b));
    }
    SysFreeString(b);
    return out;
}

std::wstring name_of(const Element &e) {
    BSTR b = nullptr;
    if (!e || FAILED(e->get_CurrentName(&b))) {
        return {};
    }
    return take(b);
}

CONTROLTYPEID type_of(const Element &e) {
    CONTROLTYPEID t = 0;
    if (e) {
        e->get_CurrentControlType(&t);
    }
    return t;
}

RECT rect_of(const Element &e) {
    RECT r{};
    if (e) {
        e->get_CurrentBoundingRectangle(&r);
    }
    return r;
}

POINT center_of(const Element &e) {
    const RECT r = rect_of(e);
    return POINT{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
}

long width(const RECT &r) { return r.right - r.left; }
long height(const RECT &r) { return r.bottom - r.top; }

template <typename P> Com<P> pattern(const Element &e, PATTERNID id) {
    Com<P> p;
    if (e) {
        e->GetCurrentPatternAs(id, __uuidof(P), reinterpret_cast<void **>(p.out()));
    }
    return p;
}

std::wstring value_of(const Element &e) {
    auto v = pattern<IUIAutomationValuePattern>(e, UIA_ValuePatternId);
    BSTR b = nullptr;
    if (!v || FAILED(v->get_CurrentValue(&b))) {
        return {};
    }
    return take(b);
}

// RangeValue (slider, scroll position), or NaN.
double range_of(const Element &e) {
    auto r = pattern<IUIAutomationRangeValuePattern>(e, UIA_RangeValuePatternId);
    double v = std::nan("");
    if (r) {
        r->get_CurrentValue(&v);
    }
    return v;
}

// Toggle pattern: 0 off, 1 on, 2 indeterminate, -1 none.
int toggle_of(const Element &e) {
    auto t = pattern<IUIAutomationTogglePattern>(e, UIA_TogglePatternId);
    ToggleState s = ToggleState_Off;
    if (!t || FAILED(t->get_CurrentToggleState(&s))) {
        return -1;
    }
    return static_cast<int>(s);
}

bool selected(const Element &e) {
    auto s = pattern<IUIAutomationSelectionItemPattern>(e, UIA_SelectionItemPatternId);
    BOOL on = FALSE;
    return s && SUCCEEDED(s->get_CurrentIsSelected(&on)) && on != FALSE;
}

int int_property(const Element &e, PROPERTYID id) {
    VARIANT v;
    VariantInit(&v);
    int out = -1;
    if (e && SUCCEEDED(e->GetCurrentPropertyValue(id, &v)) && v.vt == VT_I4) {
        out = v.lVal;
    }
    VariantClear(&v);
    return out;
}

struct Uia {
    Com<IUIAutomation> a;
    Com<IUIAutomationTreeWalker> walker;

    Com<IUIAutomationCondition> name_is(const wchar_t *name) const {
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_BSTR;
        v.bstrVal = SysAllocString(name);
        Com<IUIAutomationCondition> c;
        a->CreatePropertyCondition(UIA_NamePropertyId, v, c.out());
        VariantClear(&v);
        return c;
    }

    Com<IUIAutomationCondition> type_is(CONTROLTYPEID type) const {
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_I4;
        v.lVal = type;
        Com<IUIAutomationCondition> c;
        a->CreatePropertyCondition(UIA_ControlTypePropertyId, v, c.out());
        return c;
    }

    // First descendant of `root` with this name (and control type, if not 0).
    Element find(const Element &root, const wchar_t *name, CONTROLTYPEID type = 0) const {
        Element out;
        if (!root) {
            return out;
        }
        Com<IUIAutomationCondition> cond = name_is(name);
        if (type != 0) {
            Com<IUIAutomationCondition> both;
            a->CreateAndCondition(cond.p, type_is(type).p, both.out());
            cond = both;
        }
        root->FindFirst(TreeScope_Descendants, cond.p, out.out());
        return out;
    }

    // All descendants of a control type, in tree order.
    std::vector<Element> all(const Element &root, CONTROLTYPEID type) const {
        std::vector<Element> out;
        Com<IUIAutomationElementArray> found;
        if (!root || FAILED(root->FindAll(TreeScope_Descendants, type_is(type).p, found.out())) || !found) {
            return out;
        }
        int n = 0;
        found->get_Length(&n);
        for (int i = 0; i < n; ++i) {
            Element e;
            found->GetElement(i, e.out());
            out.push_back(e);
        }
        return out;
    }

    Element focused() const {
        Element e;
        a->GetFocusedElement(e.out());
        return e;
    }

    Element parent(const Element &e) const {
        Element p;
        if (e && walker) {
            walker->GetParentElement(e.p, p.out());
        }
        return p;
    }

    // The focused element's name and its parent's (a radio group or list
    // publishes its focused radio button or row).
    bool focus_is(const wchar_t *name) const {
        const Element f = focused();
        return name_of(f) == name || name_of(parent(f)) == name;
    }

    std::string focus_names() const {
        const Element f = focused();
        return narrow(name_of(f)) + "/" + narrow(name_of(parent(f)));
    }
};

// ---- the gallery process -------------------------------------------------------

struct WindowSearch {
    DWORD pid;
    HWND found;
};

BOOL CALLBACK find_window_proc(HWND hwnd, LPARAM lp) {
    auto *f = reinterpret_cast<WindowSearch *>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == f->pid && IsWindowVisible(hwnd) != FALSE && GetWindow(hwnd, GW_OWNER) == nullptr) {
        f->found = hwnd;
        return FALSE;
    }
    return TRUE;
}

struct Session {
    PROCESS_INFORMATION pi{};
    HWND hwnd = nullptr;
    DWORD gui_thread = 0;
    HKL original_layout = nullptr;
    HKL test_layout = nullptr;
    bool have_clipboard_text = false;
    std::wstring clipboard_text;
    // Display scale changed by step 9 (put back on every exit).
    bool scale_changed = false;
    LUID scale_adapter{};
    UINT32 scale_source = 0;
    int scale_original = 0;
};

bool set_display_scale(const LUID &adapter, UINT32 source, int percent);

Session *g_session = nullptr;

// ---- keyboard layout (see test_ui_latency.cpp) ---------------------------------

bool composes_letters(HKL h) {
    const WORD primary = PRIMARYLANGID(LOWORD(reinterpret_cast<UINT_PTR>(h)));
    return primary == LANG_CHINESE || primary == LANG_JAPANESE || primary == LANG_KOREAN;
}

bool types_latin(HKL h) { return MapVirtualKeyExW('A', MAPVK_VK_TO_CHAR, h) == 'A'; }

HKL plain_layout() {
    const int n = GetKeyboardLayoutList(0, nullptr);
    std::vector<HKL> list(static_cast<size_t>(n > 0 ? n : 0));
    GetKeyboardLayoutList(n, list.data());
    HKL found = nullptr;
    for (HKL h : list) {
        if (composes_letters(h) || !types_latin(h)) {
            continue;
        }
        if (LOWORD(reinterpret_cast<UINT_PTR>(h)) == 0x0409) {
            return h; // English (United States) when installed
        }
        if (found == nullptr) {
            found = h;
        }
    }
    return found;
}

void restore_layout(Session &s) {
    if (s.hwnd != nullptr && s.original_layout != nullptr && s.test_layout != nullptr &&
        s.original_layout != s.test_layout) {
        PostMessageW(s.hwnd, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(s.original_layout));
        wait_for([&] { return GetKeyboardLayout(s.gui_thread) == s.original_layout; }, 2000);
        note("the gallery's keyboard is back to the original one");
    }
    s.test_layout = s.original_layout; // once
}

// ---- clipboard (put back what the person had copied) ---------------------------

bool open_clipboard() {
    for (int i = 0; i < 20; ++i) {
        if (OpenClipboard(nullptr) != FALSE) {
            return true;
        }
        Sleep(25);
    }
    return false;
}

void save_clipboard(Session &s) {
    if (!open_clipboard()) {
        return;
    }
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto *text = static_cast<const wchar_t *>(GlobalLock(h))) {
            s.clipboard_text = text;
            s.have_clipboard_text = true;
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
}

void restore_clipboard(const Session &s) {
    if (!s.have_clipboard_text || !open_clipboard()) {
        return;
    }
    EmptyClipboard();
    const size_t bytes = (s.clipboard_text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        if (void *dst = GlobalLock(mem)) {
            std::memcpy(dst, s.clipboard_text.c_str(), bytes);
            GlobalUnlock(mem);
            if (SetClipboardData(CF_UNICODETEXT, mem) == nullptr) {
                GlobalFree(mem);
            }
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

// ---- stop safely ------------------------------------------------------------------

void finish_session(Session &s, bool close_gallery) {
    if (s.scale_changed) {
        set_display_scale(s.scale_adapter, s.scale_source, s.scale_original);
        s.scale_changed = false;
        note(fmt("display scale put back to %d%%", s.scale_original));
    }
    restore_layout(s);
    restore_clipboard(s);
    if (close_gallery && s.pi.hProcess != nullptr) {
        if (WaitForSingleObject(s.pi.hProcess, 0) == WAIT_TIMEOUT) {
            TerminateProcess(s.pi.hProcess, 1);
            WaitForSingleObject(s.pi.hProcess, 5000);
        }
    }
}

[[noreturn]] void abort_input(const std::string &what, HWND found) {
    wchar_t cls[128] = {};
    if (found != nullptr) {
        GetClassNameW(found, cls, 128);
    }
    std::printf("ABORT %s; the window there is class \"%ls\". Nothing was sent. Is another window covering "
                "the gallery? Keep other windows out of the way and run it again.\n",
                what.c_str(), cls);
    std::fflush(stdout);
    if (g_session != nullptr) {
        finish_session(*g_session, true);
    }
    std::exit(1);
}

// ---- synthetic input -----------------------------------------------------------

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

// The press about to be sent at (x, y) must land on the gallery, inside a
// monitor's work area (never on the taskbar: a click on the gallery's
// taskbar button would minimize it).
void require_target(HWND target, int x, int y) {
    const POINT p{x, y};
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    const HMONITOR m = MonitorFromPoint(p, MONITOR_DEFAULTTONULL);
    if (m == nullptr || GetMonitorInfoW(m, &mi) == FALSE || PtInRect(&mi.rcWork, p) == FALSE) {
        abort_input(fmt("a mouse press at (%d,%d) would land outside the screen's work area", x, y), nullptr);
    }
    const HWND under = GetAncestor(WindowFromPoint(p), GA_ROOT);
    if (under != target) {
        abort_input(fmt("a mouse press at (%d,%d) would not land on the gallery", x, y), under);
    }
}

// Keys go to the foreground window: it must be the gallery.
void require_foreground(HWND target, const char *what) {
    const HWND fg = GetForegroundWindow();
    if (fg != target) {
        abort_input(std::string(what) + " would go to another window", fg);
    }
}

void bring_to_front(HWND hwnd) {
    // The process that sent the last input may take the foreground; a mouse
    // move of zero pixels counts as input and changes nothing.
    INPUT nudge{};
    nudge.type = INPUT_MOUSE;
    nudge.mi.dwFlags = MOUSEEVENTF_MOVE;
    send({nudge});
    SetForegroundWindow(hwnd);
    BringWindowToTop(hwnd);
}

void click(HWND target, POINT p, bool right = false, int settle_ms = 150) {
    mouse_to(p.x, p.y);
    Sleep(60);
    require_target(target, p.x, p.y);
    const DWORD down = right ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN;
    const DWORD up = right ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP;
    send({mouse_input(p.x, p.y, down), mouse_input(p.x, p.y, up)});
    Sleep(settle_ms);
}

void double_click(HWND target, POINT p) {
    mouse_to(p.x, p.y);
    Sleep(60);
    require_target(target, p.x, p.y);
    send({mouse_input(p.x, p.y, MOUSEEVENTF_LEFTDOWN), mouse_input(p.x, p.y, MOUSEEVENTF_LEFTUP)});
    Sleep(50);
    send({mouse_input(p.x, p.y, MOUSEEVENTF_LEFTDOWN), mouse_input(p.x, p.y, MOUSEEVENTF_LEFTUP)});
    Sleep(500);
}

void drag(HWND target, POINT from, POINT to) {
    mouse_to(from.x, from.y);
    Sleep(100);
    require_target(target, from.x, from.y);
    send({mouse_input(from.x, from.y, MOUSEEVENTF_LEFTDOWN)});
    Sleep(120);
    for (int i = 1; i <= 10; ++i) {
        mouse_to(from.x + (to.x - from.x) * i / 10, from.y + (to.y - from.y) * i / 10);
        Sleep(30);
    }
    Sleep(100);
    send({mouse_input(to.x, to.y, MOUSEEVENTF_LEFTUP)});
    Sleep(500);
}

bool is_extended(WORD vk) {
    switch (vk) {
    case VK_LEFT:
    case VK_RIGHT:
    case VK_UP:
    case VK_DOWN:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
    case VK_INSERT:
    case VK_DELETE:
        return true;
    default:
        return false;
    }
}

INPUT key_input(WORD vk, bool up) {
    // With the scan code, as a keyboard sends it: the backend maps keys by
    // scan code first (layout independent).
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    in.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0U) | (is_extended(vk) ? KEYEVENTF_EXTENDEDKEY : 0U);
    return in;
}

void key(HWND target, WORD vk, std::vector<WORD> mods = {}, int settle_ms = 90) {
    require_foreground(target, "a key press");
    std::vector<INPUT> in;
    for (WORD m : mods) {
        in.push_back(key_input(m, false));
    }
    in.push_back(key_input(vk, false));
    in.push_back(key_input(vk, true));
    for (auto it = mods.rbegin(); it != mods.rend(); ++it) {
        in.push_back(key_input(*it, true));
    }
    send(in);
    Sleep(settle_ms);
}

const std::vector<WORD> kCtrl{VK_CONTROL};
const std::vector<WORD> kShift{VK_SHIFT};
const std::vector<WORD> kAlt{VK_MENU};

// ---- screen pixels -------------------------------------------------------------

double luminance_at(POINT p) {
    HDC screen = GetDC(nullptr);
    const COLORREF c = GetPixel(screen, p.x, p.y);
    ReleaseDC(nullptr, screen);
    if (c == CLR_INVALID) {
        return -1.0;
    }
    return 0.2126 * GetRValue(c) + 0.7152 * GetGValue(c) + 0.0722 * GetBValue(c);
}

// ---- the gallery as Narrator sees it ---------------------------------------------

struct Gallery {
    Uia &u;
    Session &s;
    HWND hwnd;
    Element win;
    std::map<std::string, Element> node;

    Gallery(Uia &uia, Session &session, const Element &window) : u(uia), s(session), hwnd(session.hwnd), win(window) {}

    bool collect() {
        struct Want {
            const char *key;
            const wchar_t *name;
            CONTROLTYPEID type;
            const char *what;
        };
        const Want wants[] = {
            {"save", L"Save", UIA_ButtonControlTypeId, "button"},
            {"open", L"Open dialog…", UIA_ButtonControlTypeId, "button"},
            {"name", L"Name", UIA_EditControlTypeId, "edit"},
            {"remember", L"Remember me", UIA_CheckBoxControlTypeId, "check box"},
            {"dark", L"Dark mode", UIA_ButtonControlTypeId, "toggle button"},
            {"style", L"Window style", UIA_GroupControlTypeId, "radio group"},
            {"volume", L"Volume", UIA_SliderControlTypeId, "slider"},
            {"color", L"Accent color", UIA_ComboBoxControlTypeId, "combo box"},
            {"list", L"Files", UIA_ListControlTypeId, "list"},
            {"notes", L"Release notes", 0, "widget"},
        };
        bool all = true;
        for (const Want &w : wants) {
            Element e;
            wait_for([&] {
                e = u.find(win, w.name, w.type);
                return static_cast<bool>(e);
            }, 5000);
            check(static_cast<bool>(e), fmt("Narrator finds %s \"%s\"", w.what, narrow(w.name).c_str()));
            node[w.key] = e;
            all = all && static_cast<bool>(e);
        }
        return all;
    }

    Element caption(const wchar_t *name) const { return u.find(win, name, UIA_ButtonControlTypeId); }
    Element radio(const wchar_t *label) const { return u.find(node.at("style"), label, UIA_RadioButtonControlTypeId); }

    RECT rect() const {
        RECT r{};
        GetWindowRect(hwnd, &r);
        return r;
    }

    // The last text in the window: the status line.
    std::wstring status() const {
        const auto texts = u.all(win, UIA_TextControlTypeId);
        return texts.empty() ? std::wstring() : name_of(texts.back());
    }

    bool status_has(const wchar_t *what) const { return status().find(what) != std::wstring::npos; }

    // An empty part of the title bar: right of the middle, left of the
    // caption buttons.
    POINT titlebar_spot() const {
        const RECT r = rect();
        const Element close = caption(L"Close");
        const long bar = close ? height(rect_of(close)) : 32;
        return POINT{r.left + width(r) * 6 / 10, r.top + std::max(4L, bar / 2)};
    }

    POINT background_spot() const {
        const RECT r = rect();
        return POINT{r.right - 30, r.bottom - 12};
    }

    void front() {
        for (int i = 0; i < 5 && GetForegroundWindow() != hwnd; ++i) {
            bring_to_front(hwnd);
            Sleep(100);
        }
    }

    bool pick_style(const wchar_t *label) {
        const Element r = radio(label);
        if (!r) {
            return false;
        }
        click(hwnd, center_of(r));
        const bool ok = wait_for([&] { return selected(radio(label)); });
        Sleep(250);
        return ok;
    }

    // Press Tab until `name` has focus (at most once round the ring).
    bool tab_to(const wchar_t *name) {
        for (int i = 0; i < 12; ++i) {
            if (u.focus_is(name)) {
                return true;
            }
            key(hwnd, VK_TAB);
            wait_for([&] { return u.focus_is(name); }, 150);
        }
        return u.focus_is(name);
    }
};

// ---- the checklist ---------------------------------------------------------------

void step1_chrome(Gallery &g) {
    std::puts("---- step 1: window style switch");
    const RECT name0 = rect_of(g.node["name"]);
    struct Style {
        const wchar_t *label;
        bool left;
    };
    for (const Style st : {Style{L"Windows 11", false}, Style{L"macOS", true}, Style{L"Linux", false}}) {
        const std::string label = narrow(st.label);
        check(g.pick_style(st.label), "clicking \"" + label + "\" selects it");
        const RECT w = g.rect();
        auto on_left = [&] { return center_of(g.caption(L"Close")).x < (w.left + w.right) / 2; };
        check_lazy(wait_for([&] { return on_left() == st.left; }),
              [&] { return std::string(label + ": caption buttons on the " + (st.left ? "left" : "right")); });
        const RECT n = rect_of(g.node["name"]);
        check(width(n) == width(name0) && height(n) == height(name0),
              fmt("%s: widgets keep their size (Name %ldx%ld, was %ldx%ld)", label.c_str(), width(n), height(n),
                  width(name0), height(name0)));
        check_lazy(wait_for([&] { return g.status_has(L"Window style"); }), [&] { return std::string(label + ": the status line reports the switch"); });
    }
    for (const wchar_t *label : {L"macOS", L"Windows 11", L"Linux"}) {
        key(g.hwnd, 'M', {VK_CONTROL, VK_SHIFT});
        check_lazy(wait_for([&] { return selected(g.radio(label)); }), [&] { return std::string("Ctrl+Shift+M cycles to \"" + narrow(label) + "\""); });
    }
}

void step2_drag_resize(Gallery &g) {
    std::puts("---- step 2: drag, double-click and resize with each style");
    for (const wchar_t *label : {L"macOS", L"Windows 11", L"Linux"}) {
        const std::string name = narrow(label);
        g.pick_style(label);
        const RECT r0 = g.rect();
        POINT spot = g.titlebar_spot();
        drag(g.hwnd, spot, POINT{spot.x + 90, spot.y + 50});
        check_lazy(wait_for([&] {
                  const RECT r = g.rect();
                  return std::labs(r.left - (r0.left + 90)) <= 2 && std::labs(r.top - (r0.top + 50)) <= 2;
              }),
              [&] { return std::string(fmt("%s: dragging the title bar moves the window by (90,50) (now at %ld,%ld, was %ld,%ld)", name.c_str(),
                  g.rect().left, g.rect().top, r0.left, r0.top)); });
        const RECT r1 = g.rect();
        double_click(g.hwnd, g.titlebar_spot());
        check_lazy(wait_for([&] { return IsZoomed(g.hwnd) != FALSE; }), [&] { return std::string(name + ": double-click on the title bar maximizes"); });
        check_lazy(wait_for([&] { return static_cast<bool>(g.caption(L"Restore")); }),
              [&] { return std::string(name + ": the maximize button now reads \"Restore\""); });
        double_click(g.hwnd, g.titlebar_spot());
        check_lazy(wait_for([&] {
                  const RECT r = g.rect();
                  return IsZoomed(g.hwnd) == FALSE && std::memcmp(&r, &r1, sizeof(r)) == 0;
              }),
              [&] { return std::string(name + ": a second double-click restores"); });
        if (std::wstring(label) == L"Windows 11") {
            const POINT max = center_of(g.caption(L"Maximize"));
            const auto hit = static_cast<UINT>(
                SendMessageW(g.hwnd, WM_NCHITTEST, 0, MAKELPARAM(static_cast<SHORT>(max.x), static_cast<SHORT>(max.y))));
            check(hit == HTMAXBUTTON,
                  fmt("Windows 11: the maximize button answers HTMAXBUTTON (got %u), so hovering it shows the snap "
                      "layouts flyout",
                      hit));
        }
        const RECT r = g.rect();
        drag(g.hwnd, POINT{r.right - 3, r.bottom - 3}, POINT{r.right + 57, r.bottom + 37});
        check_lazy(wait_for([&] {
                  const RECT n = g.rect();
                  return std::labs(width(n) - (width(r) + 60)) <= 2 && std::labs(height(n) - (height(r) + 40)) <= 2;
              }),
              [&] { return std::string(fmt("%s: dragging the bottom-right corner resizes by (60,40) (now %ldx%ld, was %ldx%ld)", name.c_str(),
                  width(g.rect()), height(g.rect()), width(r), height(r))); });
        // Back where it was, for the next style.
        SetWindowPos(g.hwnd, nullptr, r0.left, r0.top, width(r0), height(r0), SWP_NOZORDER | SWP_NOACTIVATE);
        wait_for([&] {
            const RECT n = g.rect();
            return std::memcmp(&n, &r0, sizeof(n)) == 0;
        });
        Sleep(200);
    }
}

void step3_captions(Gallery &g) {
    std::puts("---- step 3: caption buttons");
    for (const wchar_t *label : {L"Windows 11", L"macOS"}) {
        const std::string name = narrow(label);
        g.pick_style(label);
        const RECT r0 = g.rect();
        click(g.hwnd, center_of(g.caption(L"Minimize")));
        check_lazy(wait_for([&] { return IsIconic(g.hwnd) != FALSE; }), [&] { return std::string(name + ": Minimize minimizes"); });
        ShowWindow(g.hwnd, SW_RESTORE); // what clicking it in the taskbar does
        check_lazy(wait_for([&] { return IsIconic(g.hwnd) == FALSE; }), [&] { return std::string(name + ": the window comes back"); });
        Sleep(300);
        g.front();
        click(g.hwnd, center_of(g.caption(L"Maximize")));
        check_lazy(wait_for([&] { return IsZoomed(g.hwnd) != FALSE; }), [&] { return std::string(name + ": Maximize maximizes"); });
        const Element restore = g.caption(L"Restore");
        check(static_cast<bool>(restore), name + ": the button now reads \"Restore\"");
        if (restore) {
            click(g.hwnd, center_of(restore));
        }
        check_lazy(wait_for([&] {
                  const RECT r = g.rect();
                  return IsZoomed(g.hwnd) == FALSE && width(r) == width(r0) && height(r) == height(r0);
              }),
              [&] { return std::string(name + ": Restore restores the size"); });
    }
}

void step4_dark(Gallery &g) {
    std::puts("---- step 4: dark mode");
    const POINT bg = g.background_spot();
    const POINT bar = g.titlebar_spot();
    mouse_to(bg.x - 200, bg.y - 4); // not over the title bar or the corner
    Sleep(200);
    const double light_bg = luminance_at(bg);
    const double light_bar = luminance_at(bar);
    check(light_bg > 150 && light_bar > 150,
          fmt("light: background %.0f and title bar %.0f are light", light_bg, light_bar));
    const int before = toggle_of(g.node["dark"]);
    click(g.hwnd, center_of(g.node["dark"]));
    check_lazy(wait_for([&] { return toggle_of(g.node["dark"]) == 1; }),
          [&] { return std::string(fmt("clicking \"Dark mode\" switches it on (toggle %d -> %d)", before, toggle_of(g.node["dark"]))); });
    check_lazy(wait_for([&] { return luminance_at(bg) < 90 && luminance_at(bar) < 100; }),
          [&] { return std::string(fmt("dark: background %.0f and title bar %.0f turn dark", luminance_at(bg), luminance_at(bar))); });
    key(g.hwnd, 'D', kCtrl);
    check_lazy(wait_for([&] { return toggle_of(g.node["dark"]) == 0; }), [&] { return std::string("Ctrl+D moves the switch back"); });
    check_lazy(wait_for([&] { return luminance_at(bg) > 150; }), [&] { return std::string(fmt("light again after Ctrl+D (%.0f)", luminance_at(bg))); });
}

void step5_keyboard(Gallery &g) {
    std::puts("---- step 5: keyboard only");
    click(g.hwnd, center_of(g.node["save"]));
    const RECT r = g.rect();
    mouse_to(r.left + 8, r.bottom - 8); // the mouse goes away (over the status line)
    check_lazy(wait_for([&] { return g.u.focus_is(L"Save"); }), [&] { return std::string("clicking Save focuses it"); });
    const std::vector<const wchar_t *> order{L"Save",          L"Open dialog…", L"Name",     L"Remember me",
                                             L"Dark mode",     L"Window style",      L"Volume",   L"Accent color",
                                             L"Release notes", L"Files",             L"Save"};
    std::string seen = "Save";
    bool ring_ok = true;
    for (size_t i = 1; i < order.size(); ++i) {
        key(g.hwnd, VK_TAB);
        const bool ok = wait_for([&] { return g.u.focus_is(order[i]); }, 2000);
        ring_ok = ring_ok && ok;
        seen += ", " + (ok ? narrow(order[i]) : narrow(order[i]) + "?(" + g.u.focus_names() + ")");
    }
    check(ring_ok, "Tab visits " + seen);
    bool back_ok = true;
    for (size_t i = order.size() - 1; i-- > 0;) {
        key(g.hwnd, VK_TAB, kShift);
        if (!wait_for([&] { return g.u.focus_is(order[i]); }, 2000)) {
            check(false, "Shift+Tab goes back to " + narrow(order[i]) + " (focus on " + g.u.focus_names() + ")");
            back_ok = false;
            break;
        }
    }
    if (back_ok) {
        check(true, "Shift+Tab walks the same ring backwards");
    }

    check(g.tab_to(L"Remember me"), "Tab reaches Remember me");
    const int r0 = toggle_of(g.node["remember"]);
    key(g.hwnd, VK_SPACE);
    check_lazy(wait_for([&] { return toggle_of(g.node["remember"]) != r0; }), [&] { return std::string("Space toggles Remember me"); });
    key(g.hwnd, VK_SPACE);
    check(g.tab_to(L"Dark mode"), "Tab reaches Dark mode");
    key(g.hwnd, VK_SPACE);
    check_lazy(wait_for([&] { return toggle_of(g.node["dark"]) == 1; }), [&] { return std::string("Space switches Dark mode on"); });
    key(g.hwnd, VK_SPACE);
    check_lazy(wait_for([&] { return toggle_of(g.node["dark"]) == 0; }), [&] { return std::string("Space switches it off"); });

    check(g.tab_to(L"Window style"), "Tab reaches Window style");
    const wchar_t *styles[3] = {L"macOS", L"Windows 11", L"Linux"};
    int cur = 0;
    for (int i = 0; i < 3; ++i) {
        cur = selected(g.radio(styles[i])) ? i : cur;
    }
    const int nxt = (cur + 1) % 3;
    key(g.hwnd, VK_RIGHT);
    check_lazy(wait_for([&] { return selected(g.radio(styles[nxt])); }),
          [&] { return std::string("Right moves Window style from " + narrow(styles[cur]) + " to " + narrow(styles[nxt])); });
    key(g.hwnd, VK_LEFT);
    check_lazy(wait_for([&] { return selected(g.radio(styles[cur])); }), [&] { return std::string("Left moves it back to " + narrow(styles[cur])); });

    check(g.tab_to(L"Volume"), "Tab reaches Volume");
    const double v0 = range_of(g.node["volume"]);
    key(g.hwnd, VK_RIGHT);
    check_lazy(wait_for([&] { return range_of(g.node["volume"]) == v0 + 1.0; }),
          [&] { return std::string(fmt("Right raises Volume by 1 (%.0f -> %.0f)", v0, range_of(g.node["volume"]))); });
    key(g.hwnd, VK_LEFT);
    check_lazy(wait_for([&] { return range_of(g.node["volume"]) == v0; }), [&] { return std::string("Left lowers it back"); });

    check(g.tab_to(L"Accent color"), "Tab reaches Accent color");
    key(g.hwnd, VK_DOWN, kAlt);
    auto options = [&] { return g.u.all(g.node["color"], UIA_ListItemControlTypeId); };
    check_lazy(wait_for([&] { return options().size() == 5; }),
          [&] { return std::string(fmt("Alt+Down opens Accent color (%zu options)", options().size())); });
    auto highlighted = [&] {
        std::wstring out;
        int n = 0;
        for (const Element &o : options()) {
            if (selected(o)) {
                out = name_of(o);
                ++n;
            }
        }
        return n == 1 ? out : std::wstring();
    };
    const std::wstring first = highlighted();
    key(g.hwnd, VK_DOWN);
    check_lazy(wait_for([&] { return !highlighted().empty() && highlighted() != first; }),
          [&] { return std::string("Down moves the highlight (" + narrow(first) + " -> " + narrow(highlighted()) + ")"); });
    const std::wstring chosen = highlighted();
    key(g.hwnd, VK_RETURN);
    check_lazy(wait_for([&] { return options().empty(); }), [&] { return std::string("Enter closes the list"); });
    const wchar_t *colors[5] = {L"Blue", L"Green", L"Orange", L"Purple", L"Graphite"};
    std::wstring want = L"?";
    for (int i = 0; i < 5; ++i) {
        if (chosen == colors[i]) {
            want = L"Accent color = " + std::to_wstring(i);
        }
    }
    check_lazy(wait_for([&] { return g.status() == want; }),
          [&] { return std::string("Enter picks " + narrow(chosen) + " (status: " + narrow(g.status()) + ")"); });

    check(g.tab_to(L"Release notes"), "Tab reaches Release notes");
    const double n0 = range_of(g.node["notes"]);
    key(g.hwnd, VK_NEXT);
    check_lazy(wait_for([&] { return range_of(g.node["notes"]) > (std::isnan(n0) ? 0.0 : n0); }),
          [&] { return std::string(fmt("PageDown scrolls Release notes (%.0f -> %.0f)", n0, range_of(g.node["notes"]))); });
    key(g.hwnd, VK_HOME);

    check(g.tab_to(L"Files"), "Tab reaches Files");
    key(g.hwnd, VK_DOWN);
    key(g.hwnd, VK_DOWN);
    auto selected_rows = [&] {
        std::vector<std::wstring> out;
        for (const Element &row : g.u.all(g.node["list"], UIA_ListItemControlTypeId)) {
            if (selected(row)) {
                out.push_back(name_of(row));
            }
        }
        return out;
    };
    const auto sel = selected_rows();
    check(sel.size() == 1, "Down selects a row in Files (" + (sel.empty() ? std::string() : narrow(sel[0])) + ")");
    key(g.hwnd, VK_NEXT);
    const bool moved = wait_for([&] {
        const auto now = selected_rows();
        return now.size() == 1 && now != sel;
    });
    const auto sel2 = selected_rows();
    check(moved, "PageDown moves the selection (" + (sel2.empty() ? std::string() : narrow(sel2[0])) + ")");
}

void step6_typing(Gallery &g) {
    std::puts("---- step 6: typing, clipboard, undo");
    if (g.s.test_layout == nullptr) {
        note("no keyboard that types Latin letters is installed: typing skipped");
        ++skipped_steps;
        return;
    }
    const Element name = g.node["name"];
    click(g.hwnd, center_of(name));
    check_lazy(wait_for([&] { return g.u.focus_is(L"Name"); }), [&] { return std::string("clicking Name focuses it"); });
    key(g.hwnd, 'A', kCtrl);
    key(g.hwnd, VK_BACK);
    for (const char c : std::string("RAHMAT")) {
        key(g.hwnd, static_cast<WORD>(c), {}, 40);
    }
    check_lazy(wait_for([&] { return value_of(name) == L"rahmat"; }), [&] { return std::string("typed \"rahmat\" (\"" + narrow(value_of(name)) + "\")"); });
    for (int i = 0; i < 3; ++i) {
        key(g.hwnd, VK_LEFT, kShift);
    }
    key(g.hwnd, 'C', kCtrl);
    key(g.hwnd, VK_END);
    key(g.hwnd, 'V', kCtrl);
    check_lazy(wait_for([&] { return value_of(name) == L"rahmatmat"; }),
          [&] { return std::string("Shift+Left x3, Ctrl+C, End, Ctrl+V pastes \"mat\" (\"" + narrow(value_of(name)) + "\")"); });
    key(g.hwnd, 'Z', kCtrl);
    check_lazy(wait_for([&] { return value_of(name) == L"rahmat"; }),
          [&] { return std::string("Ctrl+Z undoes the paste (\"" + narrow(value_of(name)) + "\")"); });
    key(g.hwnd, 'Y', kCtrl);
    check_lazy(wait_for([&] { return value_of(name) == L"rahmatmat"; }),
          [&] { return std::string("Ctrl+Y redoes it (\"" + narrow(value_of(name)) + "\")"); });
    key(g.hwnd, VK_RETURN);
    check_lazy(wait_for([&] { return g.status() == L"Hello: rahmatmat"; }),
          [&] { return std::string("Enter greets in the status line (\"" + narrow(g.status()) + "\")"); });
}

void step7_menu(Gallery &g) {
    std::puts("---- step 7: context menu");
    auto items = [&] {
        std::string out;
        for (const Element &e : g.u.all(g.win, UIA_MenuItemControlTypeId)) {
            out += (out.empty() ? "" : ", ") + narrow(name_of(e));
        }
        return out;
    };
    click(g.hwnd, center_of(g.node["name"]), true, 400);
    check_lazy(wait_for([&] { return items() == "Cut, Copy, Paste, Select all"; }),
          [&] { return std::string("right-click on Name opens Cut, Copy, Paste, Select all (" + items() + ")"); });
    key(g.hwnd, VK_ESCAPE);
    check_lazy(wait_for([&] { return items().empty(); }), [&] { return std::string("Escape closes it"); });
    key(g.hwnd, VK_F10, kShift);
    check_lazy(wait_for([&] { return items() == "Cut, Copy, Paste, Select all"; }), [&] { return std::string("Shift+F10 opens the same menu"); });
    key(g.hwnd, VK_ESCAPE);
    check_lazy(wait_for([&] { return items().empty(); }), [&] { return std::string("Escape closes it again"); });
}

void step8_dialog(Gallery &g) {
    std::puts("---- step 8: dialog");
    const POINT bg = g.background_spot();
    const double before = luminance_at(bg);
    click(g.hwnd, center_of(g.node["open"]));
    check_lazy(wait_for([&] { return static_cast<bool>(g.u.find(g.win, L"Discard changes?")); }),
          [&] { return std::string("\"Open dialog…\" opens \"Discard changes?\""); });
    check_lazy(wait_for([&] { return luminance_at(bg) < before - 25; }),
          [&] { return std::string(fmt("the window dims (%.0f -> %.0f)", before, luminance_at(bg))); });
    check_lazy(wait_for([&] { return g.u.focus_is(L"Keep editing"); }), [&] { return std::string("focus is on \"Keep editing\" (" + g.u.focus_names() + ")"); });
    std::vector<std::wstring> ring;
    for (int i = 0; i < 4; ++i) {
        key(g.hwnd, VK_TAB, {}, 150);
        ring.push_back(name_of(g.u.focused()));
    }
    bool inside = true;
    bool both = false;
    std::string seen;
    for (const auto &n : ring) {
        inside = inside && (n == L"Keep editing" || n == L"Discard");
        both = both || n != ring.front();
        seen += (seen.empty() ? "" : ", ") + narrow(n);
    }
    check(inside && both, "Tab stays inside the dialog (" + seen + ")");
    key(g.hwnd, VK_ESCAPE);
    check_lazy(wait_for([&] { return !g.u.find(g.win, L"Discard changes?"); }), [&] { return std::string("Escape closes the dialog"); });
    check_lazy(wait_for([&] { return std::fabs(luminance_at(bg) - before) < 10.0; }), [&] { return std::string("the dim goes away"); });
}

struct MonitorList {
    std::vector<HMONITOR> list;
};

BOOL CALLBACK monitor_proc(HMONITOR m, HDC, LPRECT, LPARAM lp) {
    reinterpret_cast<MonitorList *>(lp)->list.push_back(m);
    return TRUE;
}

UINT monitor_dpi(HMONITOR m) {
    // GetDpiForMonitor lives in shcore; the window DPI after a move is what
    // counts, so read the monitor's through a probe point instead.
    using GetDpi = HRESULT(WINAPI *)(HMONITOR, int, UINT *, UINT *);
    static const auto get = reinterpret_cast<GetDpi>(
        reinterpret_cast<void *>(GetProcAddress(LoadLibraryW(L"shcore.dll"), "GetDpiForMonitor")));
    UINT x = 96;
    UINT y = 96;
    if (get != nullptr) {
        get(m, 0, &x, &y); // MDT_EFFECTIVE_DPI
    }
    return x;
}

void step9_dpi(Gallery &g) {
    std::puts("---- step 9: another monitor scale");
    const UINT dpi0 = GetDpiForWindow(g.hwnd);
    const HMONITOR here = MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTONEAREST);
    MonitorList ml;
    EnumDisplayMonitors(nullptr, nullptr, monitor_proc, reinterpret_cast<LPARAM>(&ml));
    HMONITOR other = nullptr;
    for (HMONITOR m : ml.list) {
        if (m != here && monitor_dpi(m) != dpi0) {
            other = m;
            break;
        }
    }
    if (other == nullptr) {
        note(fmt("only one monitor scale (%u dpi): moving between scales skipped; native.chrome.win32 checks "
                 "WM_DPICHANGED inside its own window",
                 dpi0));
        ++skipped_steps;
        return;
    }
    const UINT dpi1 = monitor_dpi(other);
    const RECT r0 = g.rect();
    const long cap0 = height(rect_of(g.caption(L"Close")));
    const long name0 = width(rect_of(g.node["name"]));
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(other, &mi);
    SetWindowPos(g.hwnd, nullptr, mi.rcWork.left + 40, mi.rcWork.top + 40, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    const double ratio = static_cast<double>(dpi1) / static_cast<double>(dpi0);
    check_lazy(wait_for([&] { return GetDpiForWindow(g.hwnd) == dpi1; }),
          [&] { return std::string(fmt("moved to the other monitor: %u dpi (was %u)", GetDpiForWindow(g.hwnd), dpi0)); });
    check_lazy(wait_for([&] { return std::fabs(height(rect_of(g.caption(L"Close"))) - cap0 * ratio) <= 2.0; }),
          [&] { return std::string(fmt("the title bar scales %.2fx (%ld, was %ld)", ratio, height(rect_of(g.caption(L"Close"))), cap0)); });
    check_lazy(wait_for([&] { return std::fabs(width(rect_of(g.node["name"])) - name0 * ratio) <= 3.0; }),
          [&] { return std::string(fmt("the Name field scales %.2fx (%ld, was %ld)", ratio, width(rect_of(g.node["name"])), name0)); });
    SetWindowPos(g.hwnd, nullptr, r0.left, r0.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    check_lazy(wait_for([&] {
              return GetDpiForWindow(g.hwnd) == dpi0 && height(rect_of(g.caption(L"Close"))) == cap0 &&
                     width(rect_of(g.node["name"])) == name0;
          }),
          [&] { return std::string("back on the first monitor the sizes return"); });
    SetWindowPos(g.hwnd, nullptr, r0.left, r0.top, width(r0), height(r0), SWP_NOZORDER | SWP_NOACTIVATE);
}

// ---- step 9b: the display scale in Settings (125% -> 150% -> 125%) ---------------------
//
// What Settings > System > Display > Scale does, through the same display
// configuration call (DisplayConfigSetDeviceInfo with the scale request
// Settings uses; not in the SDK headers). The scale is put back right after,
// and on every exit of the test.

constexpr int kScaleSteps[] = {100, 125, 150, 175, 200, 225, 250, 300, 350, 400, 450, 500};
constexpr int kScaleStepCount = static_cast<int>(sizeof(kScaleSteps) / sizeof(kScaleSteps[0]));

struct ScaleGet {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    int32_t min_rel;
    int32_t cur_rel;
    int32_t max_rel;
};

struct ScaleSet {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    int32_t rel;
};

// The scale requests are negative device-info types, outside the SDK's enum.
DISPLAYCONFIG_DEVICE_INFO_TYPE info_type(int32_t value) {
    static_assert(sizeof(DISPLAYCONFIG_DEVICE_INFO_TYPE) == sizeof(int32_t), "32-bit enum");
    DISPLAYCONFIG_DEVICE_INFO_TYPE t{};
    std::memcpy(&t, &value, sizeof(t));
    return t;
}

struct ScaleInfo {
    bool ok = false;
    LUID adapter{};
    UINT32 source = 0;
    int recommended_index = 0; // the "(Recommended)" entry, what rel 0 means
    int min_index = 0;
    int cur_index = 0;
    int max_index = 0;
};

ScaleInfo display_scale_of(HMONITOR monitor) {
    ScaleInfo info;
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(monitor, &mi) == FALSE) {
        return info;
    }
    UINT32 paths = 0;
    UINT32 modes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &modes) != ERROR_SUCCESS) {
        return info;
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> path(paths);
    std::vector<DISPLAYCONFIG_MODE_INFO> mode(modes);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, path.data(), &modes, mode.data(), nullptr) !=
        ERROR_SUCCESS) {
        return info;
    }
    for (UINT32 i = 0; i < paths; ++i) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME name{};
        name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        name.header.size = sizeof(name);
        name.header.adapterId = path[i].sourceInfo.adapterId;
        name.header.id = path[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS ||
            std::wcscmp(name.viewGdiDeviceName, mi.szDevice) != 0) {
            continue;
        }
        ScaleGet get{};
        get.header.type = info_type(-3); // get DPI scale
        get.header.size = sizeof(get);
        get.header.adapterId = path[i].sourceInfo.adapterId;
        get.header.id = path[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&get.header) != ERROR_SUCCESS) {
            return info;
        }
        info.adapter = path[i].sourceInfo.adapterId;
        info.source = path[i].sourceInfo.id;
        info.recommended_index = std::abs(get.min_rel);
        info.min_index = 0;
        info.cur_index = info.recommended_index + get.cur_rel;
        info.max_index = std::min(kScaleStepCount - 1, info.recommended_index + get.max_rel);
        info.ok = info.cur_index >= 0 && info.cur_index < kScaleStepCount;
        return info;
    }
    return info;
}

bool set_display_scale(const LUID &adapter, UINT32 source, int percent) {
    // The relative value counts from the recommended scale: read it again.
    ScaleGet get{};
    get.header.type = info_type(-3);
    get.header.size = sizeof(get);
    get.header.adapterId = adapter;
    get.header.id = source;
    if (DisplayConfigGetDeviceInfo(&get.header) != ERROR_SUCCESS) {
        return false;
    }
    int index = -1;
    for (int i = 0; i < kScaleStepCount; ++i) {
        index = kScaleSteps[i] == percent ? i : index;
    }
    if (index < 0) {
        return false;
    }
    ScaleSet set{};
    set.header.type = info_type(-4); // set DPI scale
    set.header.size = sizeof(set);
    set.header.adapterId = adapter;
    set.header.id = source;
    set.rel = index - std::abs(get.min_rel);
    return DisplayConfigSetDeviceInfo(&set.header) == ERROR_SUCCESS;
}

bool is_per_monitor_aware(HWND hwnd) {
    const DPI_AWARENESS_CONTEXT ctx = GetWindowDpiAwarenessContext(hwnd);
    return GetAwarenessFromDpiAwarenessContext(ctx) == DPI_AWARENESS_PER_MONITOR_AWARE;
}

void step9b_display_scale(Gallery &g) {
    std::puts("---- step 9b: Settings > Display > Scale, changed and put back");
    const HMONITOR monitor = MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTONEAREST);
    const ScaleInfo info = display_scale_of(monitor);
    if (!info.ok) {
        note("this display does not report its scale settings: skipped");
        ++skipped_steps;
        return;
    }
    const int from = kScaleSteps[info.cur_index];
    int to_index = info.cur_index + 1 <= info.max_index ? info.cur_index + 1 : info.cur_index - 1;
    if (to_index < info.min_index || to_index == info.cur_index) {
        note(fmt("the display offers only %d%%: skipped", from));
        ++skipped_steps;
        return;
    }
    const int to = kScaleSteps[to_index];
    check(is_per_monitor_aware(g.hwnd),
          "the gallery is per-monitor DPI aware, so Windows never stretches it (text stays sharp)");
    const UINT dpi0 = GetDpiForWindow(g.hwnd);
    const long cap0 = height(rect_of(g.caption(L"Close")));
    const long name0 = width(rect_of(g.node["name"]));
    const RECT r0 = g.rect();
    g.s.scale_adapter = info.adapter;
    g.s.scale_source = info.source;
    g.s.scale_original = from;
    g.s.scale_changed = set_display_scale(info.adapter, info.source, to);
    check(g.s.scale_changed, fmt("display scale %d%% -> %d%%", from, to));
    if (!g.s.scale_changed) {
        return;
    }
    const UINT dpi1 = static_cast<UINT>(std::lround(96.0 * to / 100.0));
    const double ratio = static_cast<double>(to) / static_cast<double>(from);
    check_lazy(wait_for([&] { return GetDpiForWindow(g.hwnd) == dpi1; }, 10000),
          [&] { return std::string(fmt("the gallery gets the new scale: %u dpi (was %u)", GetDpiForWindow(g.hwnd), dpi0)); });
    check_lazy(wait_for([&] { return std::fabs(height(rect_of(g.caption(L"Close"))) - cap0 * ratio) <= 2.0; }, 5000),
          [&] { return std::string(fmt("the title bar grows %.2fx (%ld px, was %ld)", ratio, height(rect_of(g.caption(L"Close"))), cap0)); });
    check_lazy(wait_for([&] { return std::fabs(width(rect_of(g.node["name"])) - name0 * ratio) <= 3.0; }, 5000),
          [&] { return std::string(fmt("the Name field grows %.2fx (%ld px, was %ld)", ratio, width(rect_of(g.node["name"])), name0)); });
    const bool back = set_display_scale(info.adapter, info.source, from);
    g.s.scale_changed = !back;
    check(back, fmt("display scale put back to %d%%", from));
    check_lazy(wait_for([&] {
              return GetDpiForWindow(g.hwnd) == dpi0 && height(rect_of(g.caption(L"Close"))) == cap0 &&
                     width(rect_of(g.node["name"])) == name0;
          },
                   10000),
          [&] { return std::string("back at the original scale the sizes return"); });
    SetWindowPos(g.hwnd, nullptr, r0.left, r0.top, width(r0), height(r0), SWP_NOZORDER | SWP_NOACTIVATE);
    Sleep(300);
}

// ---- step 2b: the snap layouts flyout ------------------------------------------------
//
// The flyout is shell UI with no API to ask for it, so the test looks for it
// the way a person does: hover the maximize button and watch for a window
// of another program (the shell's) to cover the area just below it, then
// move away and wait for it to close. Four windows are hovered first,
// so a missing flyout says where it is lost:
//   standard   a window with the normal Windows frame (is the flyout on here?)
//   custom     the minimal custom title bar from Microsoft's snap layouts
//              guide (WM_NCCALCSIZE 0, HTMAXBUTTON, everything else to
//              DefWindowProc)
//   custom+tme the same, tracking the non-client mouse leave like VexelUI
//   vexel      a plain Library-mode VexelUI window with a maximize region
// then the gallery itself.

DWORD windows_build() {
    using RtlGetVersion = LONG(WINAPI *)(OSVERSIONINFOW *);
    const auto get = reinterpret_cast<RtlGetVersion>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")));
    OSVERSIONINFOW v{};
    v.dwOSVersionInfoSize = sizeof(v);
    if (get != nullptr && get(&v) == 0) {
        return v.dwBuildNumber;
    }
    return 0;
}

std::string snap_setting() {
    DWORD value = 0;
    DWORD size = sizeof(value);
    const LSTATUS r = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
                                   L"EnableSnapAssistFlyout", RRF_RT_REG_DWORD, nullptr, &value, &size);
    if (r != ERROR_SUCCESS) {
        return "not set (default: on)";
    }
    return value != 0 ? "on" : "off";
}

std::string describe_window(HWND h) {
    wchar_t cls[128] = {};
    GetClassNameW(h, cls, 128);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    std::wstring exe = L"?";
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t path[MAX_PATH] = {};
        DWORD n = MAX_PATH;
        if (QueryFullProcessImageNameW(p, 0, path, &n) != FALSE) {
            exe = path;
            const size_t slash = exe.find_last_of(L"\\/");
            exe = slash == std::wstring::npos ? exe : exe.substr(slash + 1);
        }
        CloseHandle(p);
    }
    RECT r{};
    GetWindowRect(h, &r);
    return fmt("class \"%s\" of %s at %ld,%ld %ldx%ld", narrow(cls).c_str(), narrow(exe).c_str(), r.left, r.top,
               width(r), height(r));
}

// The top-level window at `p`, if it belongs to another process than this
// test and the gallery (the shell's flyout is a "Windows.UI.Core.CoreWindow"
// of another process). It is not a new window: the shell keeps it and only
// shows it, so the test looks at what is on top below the button.
HWND foreign_window_at(POINT p, DWORD gallery_pid) {
    const HWND h = GetAncestor(WindowFromPoint(p), GA_ROOT);
    if (h == nullptr) {
        return nullptr;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    return pid != GetCurrentProcessId() && pid != gallery_pid ? h : nullptr;
}

// Where the flyout opens: below the maximize button.
std::vector<POINT> flyout_probes(POINT button) {
    const float s = static_cast<float>(GetDpiForSystem()) / 96.0f;
    auto d = [s](float v) { return static_cast<LONG>(std::lround(v * s)); };
    return {POINT{button.x, button.y + d(40.0f)}, POINT{button.x - d(60.0f), button.y + d(70.0f)},
            POINT{button.x - d(120.0f), button.y + d(50.0f)}};
}

HWND flyout_over(POINT button, DWORD gallery_pid) {
    for (const POINT &p : flyout_probes(button)) {
        if (HWND h = foreign_window_at(p, gallery_pid)) {
            return h;
        }
    }
    return nullptr;
}

// Move the pointer well away (to `away`) and wait for a flyout to close.
bool flyout_closed(POINT button, POINT away, DWORD gallery_pid, const std::function<void(int)> &pump) {
    mouse_to(away.x, away.y);
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(4000);
    while (std::chrono::steady_clock::now() < end) {
        pump(100);
        if (flyout_over(button, gallery_pid) == nullptr) {
            return true;
        }
    }
    return false;
}

// Hover `button` (screen pixels) like a person: slide in along the title bar
// from the left, stop on the button, wait. Returns the window that showed up
// below it, or "" when none did. `away` is a point inside the hovered window
// far from the button (where the pointer goes afterwards); `pump` keeps the
// hovered window's thread responsive.
std::string hover_for_flyout(POINT button, POINT away, DWORD gallery_pid, const std::function<void(int)> &pump) {
    if (HWND already = flyout_over(button, gallery_pid)) {
        note("something of another program is already below the button (" + describe_window(already) +
             "); waiting for it to go");
        flyout_closed(button, away, gallery_pid, pump);
    }
    const float s = static_cast<float>(GetDpiForSystem()) / 96.0f;
    const POINT start{button.x - static_cast<LONG>(std::lround(160.0f * s)), button.y};
    mouse_to(start.x, start.y);
    pump(300);
    for (int i = 1; i <= 8; ++i) {
        mouse_to(start.x + (button.x - start.x) * i / 8, button.y);
        pump(25);
    }
    std::string found;
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
    while (found.empty() && std::chrono::steady_clock::now() < end) {
        pump(50);
        if (HWND h = flyout_over(button, gallery_pid)) {
            found = describe_window(h);
        }
    }
    if (!flyout_closed(button, away, gallery_pid, pump)) {
        note("the flyout is still open after the pointer moved away");
    }
    pump(300);
    return found;
}

void pump_messages(int ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    do {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE) != FALSE) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (vx_window_open_count() > 0) {
            vx_poll_events();
        }
        Sleep(10);
    } while (std::chrono::steady_clock::now() < end);
}

// Control windows. `features` (bits) says what each one does; 0 is a
// normal-frame window, and each bit adds one thing VexelUI's Win32 backend
// does, so the first window without a flyout names the culprit.
enum ControlFeature : int {
    kCustom = 1,      // WM_NCCALCSIZE 0 + HTMAXBUTTON (Microsoft's guide)
    kTrackLeave = 2,  // TrackMouseEvent(TME_LEAVE | TME_NONCLIENT) on WM_NCMOUSEMOVE
    kExtendFrame = 4, // DwmExtendFrameIntoClientArea 1 px on every side
    kExtendBottom = 64, // ... 1 px at the bottom only (what the backend does now)
    kExtendTop = 128,   // ... 1 px at the top only
    kExtendSheet = 256, // ... over the whole window, MARGINS{-1,-1,-1,-1} (the old Mica frame)
    kExtendTall = 512,  // ... over the whole window, up from the bottom (the Mica frame now)
    kRounded = 8,     // DWMWA_WINDOW_CORNER_PREFERENCE = round
    kStyles = 16,     // WS_CLIPCHILDREN, WS_EX_APPWINDOW, CS_DBLCLKS
    kNcActivate = 32, // WM_NCACTIVATE answered with DefWindowProc(..., -1)
};

constexpr int kCaptionHeight = 32;
constexpr int kButtonWidth = 46;

RECT max_button_client(HWND h) {
    RECT c{};
    GetClientRect(h, &c);
    const float s = static_cast<float>(GetDpiForWindow(h)) / 96.0f;
    const long bw = std::lround(kButtonWidth * s);
    const long bh = std::lround(kCaptionHeight * s);
    return RECT{c.right - 2 * bw, 0, c.right - bw, bh};
}

LRESULT CALLBACK control_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    const auto f = static_cast<int>(GetWindowLongPtrW(h, GWLP_USERDATA));
    const bool custom = (f & kCustom) != 0;
    switch (msg) {
    case WM_NCCALCSIZE:
        if (custom && wp == TRUE) {
            return 0;
        }
        break;
    case WM_NCHITTEST:
        if (custom) {
            POINT p{static_cast<SHORT>(LOWORD(lp)), static_cast<SHORT>(HIWORD(lp))};
            ScreenToClient(h, &p);
            const RECT b = max_button_client(h);
            if (PtInRect(&b, p) != FALSE) {
                return HTMAXBUTTON;
            }
            if (p.y >= 0 && p.y < b.bottom) {
                return HTCAPTION;
            }
            return HTCLIENT;
        }
        break;
    case WM_NCACTIVATE:
        if ((f & kNcActivate) != 0) {
            return DefWindowProcW(h, msg, wp, -1);
        }
        break;
    case WM_NCMOUSEMOVE:
        if ((f & kTrackLeave) != 0) {
            TRACKMOUSEEVENT t{};
            t.cbSize = sizeof(t);
            t.dwFlags = TME_LEAVE | TME_NONCLIENT;
            t.hwndTrack = h;
            TrackMouseEvent(&t);
        }
        break;
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONUP:
        if (custom && wp == HTMAXBUTTON) {
            return 0;
        }
        break;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(h, &ps);
        RECT c{};
        GetClientRect(h, &c);
        FillRect(dc, &c, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
        if (custom) {
            const RECT b = max_button_client(h);
            FillRect(dc, &b, static_cast<HBRUSH>(GetStockObject(LTGRAY_BRUSH)));
        }
        EndPaint(h, &ps);
        return 0;
    }
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

uint32_t vexel_control_hit(vx_window *w, vx_point p, void *) {
    int32_t width_l = 0;
    int32_t height_l = 0;
    vx_window_get_size(w, &width_l, &height_l);
    const auto right = static_cast<float>(width_l);
    if (p.y >= 0.0f && p.y < static_cast<float>(kCaptionHeight)) {
        if (p.x >= right - 2.0f * kButtonWidth && p.x < right - static_cast<float>(kButtonWidth)) {
            return VX_HIT_MAXIMIZE;
        }
        const uint32_t edge = vx_window_default_hit_test(w, p);
        return edge != VX_HIT_CLIENT ? edge : static_cast<uint32_t>(VX_HIT_CAPTION);
    }
    return vx_window_default_hit_test(w, p);
}

// Inside `h`, far from its maximize button: near the bottom-left corner.
POINT away_in(HWND h) {
    RECT r{};
    GetWindowRect(h, &r);
    return POINT{r.left + width(r) / 8, r.bottom - height(r) / 8};
}

std::string hover_window(HWND h, POINT button, DWORD gallery_pid, bool &hovered) {
    hovered = GetAncestor(WindowFromPoint(button), GA_ROOT) == h;
    return hovered ? hover_for_flyout(button, away_in(h), gallery_pid, pump_messages) : std::string();
}

// Hover the maximize button of a control window with these features.
std::string hover_control(int features, const RECT &place, DWORD gallery_pid, bool &hovered) {
    hovered = false;
    const bool styles = (features & kStyles) != 0;
    const wchar_t *cls = styles ? L"VexelSnapControlDbl" : L"VexelSnapControl";
    static bool registered[2] = {false, false};
    if (!registered[styles ? 1 : 0]) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = styles ? static_cast<UINT>(CS_DBLCLKS) : 0U;
        wc.lpfnWndProc = control_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
        wc.lpszClassName = cls;
        RegisterClassExW(&wc);
        registered[styles ? 1 : 0] = true;
    }
    const DWORD style = WS_OVERLAPPEDWINDOW | (styles ? static_cast<DWORD>(WS_CLIPCHILDREN) : 0U);
    const DWORD ex_style = styles ? static_cast<DWORD>(WS_EX_APPWINDOW) : 0U;
    HWND h = CreateWindowExW(ex_style, cls, L"VexelUI snap layouts control", style, place.left, place.top,
                             width(place), height(place), nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (h == nullptr) {
        return {};
    }
    SetWindowLongPtrW(h, GWLP_USERDATA, features);
    if ((features & kRounded) != 0) {
        const int round = 2; // DWMWCP_ROUND
        DwmSetWindowAttribute(h, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round));
    }
    if ((features & (kExtendFrame | kExtendBottom | kExtendTop | kExtendSheet | kExtendTall)) != 0) {
        const MARGINS m = (features & kExtendFrame) != 0    ? MARGINS{1, 1, 1, 1}
                          : (features & kExtendBottom) != 0 ? MARGINS{0, 0, 0, 1}
                          : (features & kExtendTop) != 0    ? MARGINS{0, 0, 1, 0}
                          : (features & kExtendSheet) != 0  ? MARGINS{-1, -1, -1, -1}
                                                            : MARGINS{0, 0, 0, 32767};
        DwmExtendFrameIntoClientArea(h, &m);
    }
    SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    bring_to_front(h);
    pump_messages(400);
    POINT button{};
    if ((features & kCustom) == 0) {
        TITLEBARINFOEX tb{};
        tb.cbSize = sizeof(tb);
        SendMessageW(h, WM_GETTITLEBARINFOEX, 0, reinterpret_cast<LPARAM>(&tb));
        const RECT &b = tb.rgrect[3]; // the maximize button
        button = POINT{(b.left + b.right) / 2, (b.top + b.bottom) / 2};
    } else {
        const RECT b = max_button_client(h);
        button = POINT{(b.left + b.right) / 2, (b.top + b.bottom) / 2};
        ClientToScreen(h, &button);
    }
    const std::string found = hover_window(h, button, gallery_pid, hovered);
    DestroyWindow(h);
    pump_messages(200);
    return found;
}

// The same with a plain Library-mode VexelUI window.
// `mica` makes it a transparent window with the Mica backdrop forced (the
// backend reads VEXEL_BACKDROP when the window is created); `backdrop`
// receives its backdrop description.
std::string hover_vexel_control(const RECT &place, DWORD gallery_pid, bool &hovered, bool mica = false,
                                std::string *backdrop = nullptr) {
    hovered = false;
    const float s = static_cast<float>(GetDpiForSystem()) / 96.0f;
    vx_window_desc d{};
    d.struct_size = sizeof(d);
    d.title = "VexelUI snap layouts control";
    d.width = static_cast<int32_t>(std::lround(static_cast<float>(width(place)) / s));
    d.height = static_cast<int32_t>(std::lround(static_cast<float>(height(place)) / s));
    d.flags = VX_WINDOW_BORDERLESS | VX_WINDOW_RESIZABLE | VX_WINDOW_ROUNDED | VX_WINDOW_SHADOW |
              (mica ? static_cast<uint32_t>(VX_WINDOW_TRANSPARENT) : 0U);
    vx_window *w = nullptr;
    if (mica) {
        _putenv_s("VEXEL_BACKDROP", "mica");
    }
    const vx_result created = vx_window_create(&d, &w);
    if (mica) {
        _putenv_s("VEXEL_BACKDROP", "");
    }
    if (created != VX_OK) {
        return {};
    }
    if (backdrop != nullptr) {
        char text[256] = {};
        vx_window_backdrop_description(w, text, sizeof(text));
        *backdrop = text;
    }
    vx_window_set_hit_test_callback(w, vexel_control_hit, nullptr);
    vx_window_show(w);
    vx_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    vx_window_get_surface(w, &surface);
    const auto h = static_cast<HWND>(surface.native_window);
    SetWindowPos(h, HWND_TOPMOST, place.left, place.top, 0, 0, SWP_NOSIZE | SWP_SHOWWINDOW);
    bring_to_front(h);
    pump_messages(400);
    RECT c{};
    GetClientRect(h, &c);
    const float ws = static_cast<float>(GetDpiForWindow(h)) / 96.0f;
    POINT button{c.right - std::lround(1.5f * kButtonWidth * ws), std::lround(0.5f * kCaptionHeight * ws)};
    ClientToScreen(h, &button);
    const auto ht = static_cast<UINT>(
        SendMessageW(h, WM_NCHITTEST, 0, MAKELPARAM(static_cast<SHORT>(button.x), static_cast<SHORT>(button.y))));
    if (ht != HTMAXBUTTON) {
        note(fmt("the plain VexelUI window answers %u at its maximize button", ht));
    }
    const std::string found = hover_window(h, button, gallery_pid, hovered);
    vx_window_destroy(w);
    pump_messages(200);
    return found;
}

void step2b_snap_layouts(Gallery &g) {
    std::puts("---- step 2b: snap layouts flyout on the maximize button");
    const DWORD build = windows_build();
    note(fmt("Windows build %lu; \"Show snap layouts when I hover over a window's maximize button\": %s", build,
             snap_setting().c_str()));
    if (build < 22000) {
        note("this Windows has no snap layouts flyout (Windows 11 only): skipped");
        ++skipped_steps;
        return;
    }
    const DWORD gpid = g.s.pi.dwProcessId;
    // The controls go where the gallery is, on top of it.
    const RECT gr = g.rect();
    const RECT place{gr.left + 40, gr.top + 40, gr.left + 40 + std::min(width(gr) - 80, 700L),
                     gr.top + 40 + std::min(height(gr) - 80, 420L)};
    struct Control {
        int features;
        const char *what;
    };
    const Control controls[] = {
        {0, "a window with the normal Windows frame"},
        {kCustom, "a minimal custom title bar (Microsoft's guide)"},
        {kCustom | kTrackLeave, "+ non-client mouse-leave tracking"},
        {kCustom | kTrackLeave | kExtendFrame, "+ DWM frame extended 1 px on every side (the old shadow)"},
        {kCustom | kTrackLeave | kExtendTop, "+ DWM frame extended 1 px at the top only"},
        {kCustom | kTrackLeave | kExtendBottom, "+ DWM frame extended 1 px at the bottom only (the shadow now)"},
        {kCustom | kTrackLeave | kRounded, "+ rounded corners"},
        {kCustom | kTrackLeave | kStyles, "+ WS_CLIPCHILDREN, WS_EX_APPWINDOW, CS_DBLCLKS"},
        {kCustom | kTrackLeave | kNcActivate, "+ WM_NCACTIVATE without repaint"},
        {kCustom | kTrackLeave | kExtendSheet, "+ DWM frame over the whole window, -1 on every side (the old Mica frame)"},
        {kCustom | kTrackLeave | kExtendTall, "+ DWM frame over the whole window, up from the bottom (the Mica frame now)"},
        {kCustom | kTrackLeave | kExtendBottom | kRounded | kStyles | kNcActivate,
         "+ all of these together, with the bottom-only frame"},
    };
    bool got_normal = false;
    bool got_minimal = false;
    std::string lost_by;
    for (const Control &c : controls) {
        bool hovered = false;
        const std::string found = hover_control(c.features, place, gpid, hovered);
        if (c.features == 0) {
            got_normal = !found.empty();
        } else if (c.features == kCustom) {
            got_minimal = !found.empty();
        } else if (hovered && found.empty() && lost_by.empty() &&
                   (c.features & (kExtendFrame | kExtendTop | kExtendSheet)) == 0) { // known to hide it
            lost_by = c.what;
        }
        note(fmt("%s: %s", c.what,
                 !hovered ? "could not hover its maximize button (another window was on top)"
                 : !found.empty() ? ("flyout (" + found + ")").c_str()
                                  : "no flyout"));
    }
    bool vexel_hovered = false;
    const bool got_vexel = !hover_vexel_control(place, gpid, vexel_hovered).empty();
    note(fmt("a plain Library-mode VexelUI window: %s",
             !vexel_hovered ? "could not hover its maximize button" : got_vexel ? "flyout" : "no flyout"));
    // A transparent window with Mica: its frame covers the whole window.
    bool mica_hovered = false;
    std::string mica_backdrop;
    const std::string mica_found = hover_vexel_control(place, gpid, mica_hovered, true, &mica_backdrop);
    note("transparent VexelUI window, backdrop: " + mica_backdrop);
    const bool mica_on = mica_backdrop.rfind("mica", 0) == 0;
    g.front();
    g.pick_style(L"Windows 11");
    const POINT max = center_of(g.caption(L"Maximize"));
    require_target(g.hwnd, max.x, max.y);
    const std::string found =
        hover_for_flyout(max, away_in(g.hwnd), gpid, [](int ms) { Sleep(static_cast<DWORD>(ms)); });
    if (!got_normal) {
        note(found.empty() ? "no flyout on the gallery either" : "the gallery got a flyout (" + found + ")");
        note("no flyout on the normal window either: snap layouts are off here (Settings > System > Multitasking > "
             "Snap windows) or the shell does not show them to synthetic input; nothing to compare, skipped");
        ++skipped_steps;
        return;
    }
    check(!found.empty(), "hovering the gallery's maximize button (Windows 11 style) shows the snap layouts flyout" +
                              (found.empty() ? std::string() : " (" + found + ")"));
    if (!mica_on) {
        note("Mica not accepted on this machine (Transparency effects off?): the transparent window check is skipped");
        ++skipped_steps;
    } else if (!mica_hovered) {
        note("could not hover the transparent window's maximize button: its check is skipped");
        ++skipped_steps;
    } else {
        check(mica_backdrop.find("frame: extended from the bottom") != std::string::npos,
              "the Mica window's frame is extended up from the bottom (" + mica_backdrop + ")");
        check(!mica_found.empty(), "a transparent window with Mica shows the snap layouts flyout too" +
                                       (mica_found.empty() ? std::string() : " (" + mica_found + ")"));
    }
    if (found.empty() || !got_vexel) {
        const std::string lost = !got_minimal ? std::string("already the minimal custom title bar has none: Windows "
                                                            "does not offer it to custom title bars on this build")
                                 : !lost_by.empty() ? "first lost with: " + lost_by
                                 : !got_vexel       ? std::string("lost inside the VexelUI window backend, by "
                                                                  "something not in the controls above")
                                                    : std::string("lost in the framework (the plain VexelUI window "
                                                                  "has it)");
        note("where the flyout is lost: " + lost);
    }
}

void step10_narrator(Gallery &g) {
    std::puts("---- step 10: what Narrator reads");
    check(toggle_of(g.node["remember"]) >= 0, fmt("\"Remember me, check box\" with a toggle state (%d)",
                                                 toggle_of(g.node["remember"])));
    check(toggle_of(g.node["dark"]) >= 0, fmt("\"Dark mode\" has a toggle state (%d)", toggle_of(g.node["dark"])));
    const double v = range_of(g.node["volume"]);
    check(!std::isnan(v), fmt("\"Volume, slider, %.0f\"", v));
    check(static_cast<bool>(pattern<IUIAutomationExpandCollapsePattern>(g.node["color"],
                                                                         UIA_ExpandCollapsePatternId)),
          "\"Accent color, combo box\" can be expanded and collapsed");
    check(static_cast<bool>(pattern<IUIAutomationValuePattern>(g.node["name"], UIA_ValuePatternId)),
          "\"Name, edit\" has a value Narrator reads");
    // Select row 5 of Files with the keyboard and read its position.
    click(g.hwnd, center_of(g.node["list"]));
    key(g.hwnd, VK_HOME);
    for (int i = 0; i < 4; ++i) {
        key(g.hwnd, VK_DOWN);
    }
    Element row;
    wait_for([&] {
        row = g.u.focused();
        return type_of(row) == UIA_ListItemControlTypeId && int_property(row, UIA_PositionInSetPropertyId) == 5;
    });
    const int pos = int_property(row, UIA_PositionInSetPropertyId);
    const int size = int_property(row, UIA_SizeOfSetPropertyId);
    check(type_of(row) == UIA_ListItemControlTypeId && pos == 5 && size == 10000,
          fmt("the selected Files row reads \"%s\", %d of %d (want 5 of 10000)", narrow(name_of(row)).c_str(), pos,
              size));
    check(selected(row), "that row is selected");
}

// ---- idle (step 12): the gallery's own counters ------------------------------------

double cpu_seconds(HANDLE process) {
    FILETIME create{};
    FILETIME exit{};
    FILETIME kernel{};
    FILETIME user{};
    GetProcessTimes(process, &create, &exit, &kernel, &user);
    auto secs = [](const FILETIME &f) {
        return static_cast<double>((static_cast<uint64_t>(f.dwHighDateTime) << 32U) | f.dwLowDateTime) * 1e-7;
    };
    return secs(kernel) + secs(user);
}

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

// Context switches of each thread of `pid` (NtQuerySystemInformation, as
// examples/common/process_probe.hpp does for its own process).
std::map<uintptr_t, ULONG> thread_switches(DWORD pid) {
    std::map<uintptr_t, ULONG> out;
    using Query = LONG(WINAPI *)(int, PVOID, ULONG, PULONG);
    static const auto query = reinterpret_cast<Query>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation")));
    if (query == nullptr) {
        return out;
    }
    constexpr int kSystemProcessInformation = 5;
    constexpr LONG kInfoLengthMismatch = static_cast<LONG>(0xC0000004L);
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
        return out;
    }
    size_t offset = 0;
    for (;;) {
        const unsigned char *entry = buffer.data() + offset;
        ULONG next = 0;
        ULONG count = 0;
        uintptr_t entry_pid = 0;
        std::memcpy(&next, entry, sizeof(next));
        std::memcpy(&count, entry + 4, sizeof(count));
        std::memcpy(&entry_pid, entry + kPidOffset, sizeof(entry_pid));
        if (entry_pid == pid) {
            for (ULONG i = 0; i < count; ++i) {
                NtThreadInfo t{};
                std::memcpy(&t, entry + kThreadsOffset + i * sizeof(NtThreadInfo), sizeof(t));
                out[reinterpret_cast<uintptr_t>(t.thread_id)] = t.context_switches;
            }
            break;
        }
        if (next == 0) {
            break;
        }
        offset += next;
    }
    return out;
}

// Private working set (Task Manager's "Memory" column), MB.
double private_mb(HANDLE process) {
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    std::vector<ULONG_PTR> buffer(64 * 1024);
    for (int attempt = 0; attempt < 8; ++attempt) {
        const DWORD bytes = static_cast<DWORD>(buffer.size() * sizeof(ULONG_PTR));
        if (QueryWorkingSet(process, buffer.data(), bytes) != FALSE) {
            const size_t count = std::min<size_t>(buffer[0], buffer.size() - 1);
            size_t private_pages = 0;
            for (size_t i = 1; i <= count; ++i) {
                private_pages += ((buffer[i] >> 8U) & 1U) == 0U ? 1U : 0U;
            }
            return static_cast<double>(private_pages) * static_cast<double>(info.dwPageSize) / (1024.0 * 1024.0);
        }
        if (GetLastError() != ERROR_BAD_LENGTH) {
            break;
        }
        buffer.resize(std::max<size_t>(buffer.size() * 2, static_cast<size_t>(buffer[0]) + 1024U));
    }
    return -1.0;
}

double settle_seconds() {
    // The gallery releases its GPU resources after this many idle seconds
    // (VEXEL_GPU_IDLE_RELEASE_SECONDS, default 10): measure after that.
    double release = 10.0;
    char value[32] = {};
    if (GetEnvironmentVariableA("VEXEL_GPU_IDLE_RELEASE_SECONDS", value, sizeof(value)) > 0) {
        release = std::strtod(value, nullptr);
    }
    return std::max(2.0, release + 1.5);
}

void step12_idle(Gallery &g) {
    const double settle = settle_seconds();
    std::printf("---- step 12: idle (settle %.1f s, then measure 10 s)\n", settle);
    std::fflush(stdout);
    Sleep(static_cast<DWORD>(settle * 1000.0));
    const HANDLE proc = g.s.pi.hProcess;
    const double c0 = cpu_seconds(proc);
    const auto s0 = thread_switches(g.s.pi.dwProcessId);
    const auto t0 = std::chrono::steady_clock::now();
    Sleep(10000);
    const double c1 = cpu_seconds(proc);
    const auto s1 = thread_switches(g.s.pi.dwProcessId);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    uint64_t wakeups = 0;
    for (const auto &[tid, n] : s1) {
        const auto before = s0.find(tid);
        wakeups += n - (before != s0.end() ? before->second : 0U); // a new thread counts from 0
    }
    const double cpu = (c1 - c0) / secs * 100.0;
    check(cpu <= 0.5, fmt("idle CPU %.2f%% over %.0f s (budget ~0%%; one 15.6 ms tick is %.2f%%)", cpu, secs,
                          1.5625 / secs));
    check(!s1.empty() && static_cast<double>(wakeups) / secs <= 1.0,
          fmt("idle wakeups %.2f/s across %zu threads (budget 1/s)", static_cast<double>(wakeups) / secs, s1.size()));
    const double mb = private_mb(proc);
    check(mb > 0.0 && mb < 20.0, fmt("private working set %.1f MB (budget 20 MB)", mb));
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::puts("usage: test_gallery_win32 <path to widget_gallery.exe>");
        return 2;
    }
    // Physical pixels everywhere, like Narrator and Task Manager.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    Session s;
    g_session = &s;
    save_clipboard(s);

    // Start with Linux so that step 1's first click (Windows 11) is a switch.
    std::string cmd = std::string("\"") + argv[1] + "\" --chrome linux";
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    if (CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &s.pi) == FALSE) {
        std::printf("FAIL  could not start %s (error %lu)\n", argv[1], GetLastError());
        return 1;
    }
    WaitForInputIdle(s.pi.hProcess, 10000);
    WindowSearch fw{s.pi.dwProcessId, nullptr};
    wait_for([&] {
        EnumWindows(find_window_proc, reinterpret_cast<LPARAM>(&fw));
        return fw.found != nullptr;
    }, 10000);
    check(fw.found != nullptr, "the gallery window is up");
    s.hwnd = fw.found;
    bool exited = false;

    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (s.hwnd != nullptr) {
        s.gui_thread = GetWindowThreadProcessId(s.hwnd, nullptr);
        // On the primary monitor's work area, away from the edges, and small
        // enough that step 2's move (+90,+50) and resize (+60,+40) stay in
        // it (CI runners have a 1024x768 screen).
        const HMONITOR primary = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(primary, &mi);
        RECT start{};
        GetWindowRect(s.hwnd, &start);
        const long room_w = width(mi.rcWork) - 60 - 90 - 60 - 30;
        const long room_h = height(mi.rcWork) - 60 - 50 - 40 - 30;
        SetWindowPos(s.hwnd, HWND_TOP, mi.rcWork.left + 60, mi.rcWork.top + 60,
                     static_cast<int>(std::min(width(start), room_w)), static_cast<int>(std::min(height(start), room_h)),
                     0);
        Uia u;
        CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation),
                         reinterpret_cast<void **>(u.a.out()));
        Element window;
        if (u.a) {
            u.a->get_ControlViewWalker(u.walker.out());
            u.a->ElementFromHandle(s.hwnd, window.out());
        }
        check(static_cast<bool>(window), "UI Automation element for the gallery window");
        Gallery g(u, s, window);
        g.front();
        if (GetForegroundWindow() != s.hwnd) {
            std::puts("ABORT the gallery is not the foreground window, so nothing was sent (keep other windows "
                      "out of the way and run it again)");
            finish_session(s, true);
            CoUninitialize();
            return 1;
        }
        // A keyboard that types plain letters (see the header).
        s.original_layout = GetKeyboardLayout(s.gui_thread);
        s.test_layout = (!composes_letters(s.original_layout) && types_latin(s.original_layout)) ? s.original_layout
                                                                                                  : plain_layout();
        if (s.test_layout != nullptr && s.test_layout != s.original_layout) {
            note("switching the gallery from an input-method keyboard to a plain one for the test");
            PostMessageW(s.hwnd, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(s.test_layout));
            check_lazy(wait_for([&] { return GetKeyboardLayout(s.gui_thread) == s.test_layout; }),
                  [&] { return std::string("the gallery now has a plain keyboard"); });
        }
        const RECT client_check = g.rect();
        note(fmt("gallery at %ld,%ld, %ldx%ld px, %u dpi", client_check.left, client_check.top, width(client_check),
                 height(client_check), GetDpiForWindow(s.hwnd)));

        if (window && g.collect()) {
            using Step = void (*)(Gallery &);
            const Step steps[] = {step1_chrome, step2_drag_resize, step3_captions, step4_dark,    step5_keyboard,
                                  step6_typing, step7_menu,        step8_dialog,   step9_dpi,     step9b_display_scale,
                                  step2b_snap_layouts, step10_narrator};
            for (Step step : steps) {
                g.front();
                step(g);
            }
            restore_layout(s);
            step12_idle(g);
            // Close with the window's own button, as a person would.
            g.front();
            const Element close = g.caption(L"Close");
            check(static_cast<bool>(close), "the Close button");
            if (close) {
                click(s.hwnd, center_of(close));
            }
            exited = WaitForSingleObject(s.pi.hProcess, 5000) == WAIT_OBJECT_0;
            DWORD code = 1;
            GetExitCodeProcess(s.pi.hProcess, &code);
            check(exited && code == 0, fmt("the gallery exits cleanly after Close (exit %lu)", code));
        }
    }
    CoUninitialize();
    finish_session(s, !exited);
    CloseHandle(s.pi.hThread);
    CloseHandle(s.pi.hProcess);
    if (skipped_steps > 0) {
        note(fmt("%d step(s) skipped on this machine (see the notes above)", skipped_steps));
    }
    std::printf("%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
