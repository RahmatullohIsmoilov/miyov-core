// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// docs/checklists/phase-4.md on Windows: the test starts
// widget_pack_gallery.exe (path in argv[1]), presses keys and clicks with
// SendInput, and reads every one of the 12 pack widgets the way Narrator
// does, through UI Automation: control types, names, values, ranges,
// expand/collapse states, tree levels and positions, menu access keys and
// accelerators, tooltips as descriptions, selection, text. Then the idle
// budget from the gallery's own process counters, and Close.
//
// Run: ctest --preset windows-native -R native.pack.win32
//
// Input safety, as in native.gallery.win32: before every mouse press the
// test checks that the window under the cursor is the gallery, and before
// every key that the gallery is the foreground window; otherwise it sends
// nothing, prints ABORT, closes the gallery and exits 1. If the active
// keyboard has an input method (Microsoft Pinyin), the gallery is switched
// to a plain keyboard for the test and back. Leave the mouse and keyboard
// alone while it runs (about 40 seconds).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <ole2.h>
#include <psapi.h>
#include <uiautomation.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

int failures = 0;

void check(bool ok, const std::string &what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    std::fflush(stdout);
    failures += ok ? 0 : 1;
}

void note(const std::string &what) {
    std::printf("NOTE  %s\n", what.c_str());
    std::fflush(stdout);
}

std::string fmt(const char *f, ...) {
    char buf[1024];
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

const char *type_name(CONTROLTYPEID t) {
    switch (t) {
    case UIA_ButtonControlTypeId: return "button";
    case UIA_ComboBoxControlTypeId: return "combo box";
    case UIA_EditControlTypeId: return "edit";
    case UIA_ImageControlTypeId: return "image";
    case UIA_MenuBarControlTypeId: return "menu bar";
    case UIA_MenuControlTypeId: return "menu";
    case UIA_MenuItemControlTypeId: return "menu item";
    case UIA_ProgressBarControlTypeId: return "progress bar";
    case UIA_SpinnerControlTypeId: return "spinner";
    case UIA_TabControlTypeId: return "tab";
    case UIA_TabItemControlTypeId: return "tab item";
    case UIA_TreeControlTypeId: return "tree";
    case UIA_TreeItemControlTypeId: return "tree item";
    case UIA_TableControlTypeId: return "table";
    case UIA_DataGridControlTypeId: return "data grid";
    case UIA_DataItemControlTypeId: return "data item";
    case UIA_HeaderItemControlTypeId: return "header item";
    case UIA_ToolTipControlTypeId: return "tool tip";
    case UIA_ThumbControlTypeId: return "thumb";
    case UIA_SeparatorControlTypeId: return "separator";
    case UIA_SliderControlTypeId: return "slider";
    case UIA_PaneControlTypeId: return "pane";
    case UIA_GroupControlTypeId: return "group";
    case UIA_TextControlTypeId: return "text";
    case UIA_ListItemControlTypeId: return "list item";
    case UIA_CustomControlTypeId: return "custom";
    default: return "other";
    }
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

double range_of(const Element &e) {
    auto r = pattern<IUIAutomationRangeValuePattern>(e, UIA_RangeValuePatternId);
    double v = std::nan("");
    if (r) {
        r->get_CurrentValue(&v);
    }
    return v;
}

double range_min(const Element &e) {
    auto r = pattern<IUIAutomationRangeValuePattern>(e, UIA_RangeValuePatternId);
    double v = std::nan("");
    if (r) {
        r->get_CurrentMinimum(&v);
    }
    return v;
}

double range_max(const Element &e) {
    auto r = pattern<IUIAutomationRangeValuePattern>(e, UIA_RangeValuePatternId);
    double v = std::nan("");
    if (r) {
        r->get_CurrentMaximum(&v);
    }
    return v;
}

// ExpandCollapse: 0 collapsed, 1 expanded, 2 partially, 3 leaf, -1 none.
int expand_state(const Element &e) {
    auto x = pattern<IUIAutomationExpandCollapsePattern>(e, UIA_ExpandCollapsePatternId);
    ExpandCollapseState s = ExpandCollapseState_LeafNode;
    if (!x || FAILED(x->get_CurrentExpandCollapseState(&s))) {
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

std::wstring string_property(const Element &e, PROPERTYID id) {
    VARIANT v;
    VariantInit(&v);
    std::wstring out;
    if (e && SUCCEEDED(e->GetCurrentPropertyValue(id, &v)) && v.vt == VT_BSTR && v.bstrVal != nullptr) {
        out.assign(v.bstrVal, SysStringLen(v.bstrVal));
    }
    VariantClear(&v);
    return out;
}

bool bool_property(const Element &e, PROPERTYID id) {
    VARIANT v;
    VariantInit(&v);
    bool out = false;
    if (e && SUCCEEDED(e->GetCurrentPropertyValue(id, &v)) && v.vt == VT_BOOL) {
        out = v.boolVal != VARIANT_FALSE;
    }
    VariantClear(&v);
    return out;
}

// Narrator reads a tooltip as the element's description: FullDescription
// on Windows 10 1703 and later, help text before that.
std::wstring description_of(const Element &e) {
    std::wstring d = string_property(e, UIA_FullDescriptionPropertyId);
    return d.empty() ? string_property(e, UIA_HelpTextPropertyId) : d;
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
    std::wstring focus_name() const { return name_of(focused()); }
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
};

Session *g_session = nullptr;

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
            return h;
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
    s.test_layout = s.original_layout;
}

void finish_session(Session &s, bool close_gallery) {
    restore_layout(s);
    if (close_gallery && s.pi.hProcess != nullptr && WaitForSingleObject(s.pi.hProcess, 0) == WAIT_TIMEOUT) {
        TerminateProcess(s.pi.hProcess, 1);
        WaitForSingleObject(s.pi.hProcess, 5000);
    }
}

[[noreturn]] void abort_input(const std::string &what) {
    std::printf("ABORT %s. Nothing was sent. Is another window covering the gallery? Keep other windows out "
                "of the way and run it again.\n",
                what.c_str());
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

void click(HWND target, POINT p) {
    send({mouse_input(p.x, p.y, 0)});
    Sleep(60);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    const HMONITOR m = MonitorFromPoint(p, MONITOR_DEFAULTTONULL);
    if (m == nullptr || GetMonitorInfoW(m, &mi) == FALSE || PtInRect(&mi.rcWork, p) == FALSE) {
        abort_input(fmt("a mouse press at (%ld,%ld) would land outside the screen's work area", p.x, p.y));
    }
    if (GetAncestor(WindowFromPoint(p), GA_ROOT) != target) {
        abort_input(fmt("a mouse press at (%ld,%ld) would not land on the gallery", p.x, p.y));
    }
    send({mouse_input(p.x, p.y, MOUSEEVENTF_LEFTDOWN), mouse_input(p.x, p.y, MOUSEEVENTF_LEFTUP)});
    Sleep(150);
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
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    in.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0U) | (is_extended(vk) ? KEYEVENTF_EXTENDEDKEY : 0U);
    return in;
}

void key(HWND target, WORD vk, std::vector<WORD> mods = {}, int settle_ms = 90) {
    if (GetForegroundWindow() != target) {
        abort_input("a key press would go to another window");
    }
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

void type(HWND target, const char *letters) {
    for (const char *c = letters; *c != '\0'; ++c) {
        const SHORT vk = VkKeyScanW(static_cast<WCHAR>(*c));
        key(target, static_cast<WORD>(vk & 0xFF), (vk & 0x100) != 0 ? std::vector<WORD>{VK_SHIFT} : std::vector<WORD>{});
    }
}

const std::vector<WORD> kCtrl{VK_CONTROL};
const std::vector<WORD> kShift{VK_SHIFT};
const std::vector<WORD> kAlt{VK_MENU};

void bring_to_front(HWND hwnd) {
    INPUT nudge{};
    nudge.type = INPUT_MOUSE;
    nudge.mi.dwFlags = MOUSEEVENTF_MOVE;
    send({nudge});
    SetForegroundWindow(hwnd);
    BringWindowToTop(hwnd);
}

// ---- the pack as Narrator sees it ----------------------------------------------

struct Pack {
    Uia &u;
    Session &s;
    HWND hwnd;
    Element win;

    Element find(const wchar_t *name, CONTROLTYPEID type = 0, int ms = 3000) const {
        Element e;
        wait_for([&] {
            e = u.find(win, name, type);
            return static_cast<bool>(e);
        }, ms);
        return e;
    }

    // The status line: the last text of the window.
    std::wstring status() const {
        const auto texts = u.all(win, UIA_TextControlTypeId);
        return texts.empty() ? std::wstring() : name_of(texts.back());
    }
    bool status_is(const wchar_t *what) const {
        return wait_for([&] { return status() == what; });
    }

    void front() {
        for (int i = 0; i < 5 && GetForegroundWindow() != hwnd; ++i) {
            bring_to_front(hwnd);
            Sleep(100);
        }
    }
    void k(WORD vk, std::vector<WORD> mods = {}) { key(hwnd, vk, std::move(mods)); }
    bool focus_is(const wchar_t *name, int ms = 2000) const {
        return wait_for([&] { return u.focus_name() == name; }, ms);
    }
    bool focus_has(const wchar_t *part, int ms = 2000) const {
        return wait_for([&] { return u.focus_name().find(part) != std::wstring::npos; }, ms);
    }
    std::string focus() const { return narrow(u.focus_name()); }
};

void step_find_all(Pack &p) {
    std::puts("---- the 12 pack widgets, as Narrator finds them");
    struct Want {
        const wchar_t *name;
        CONTROLTYPEID type; // 0: report whatever it is
        const char *widget;
    };
    const Want wants[] = {
        {L"Main menu", UIA_MenuBarControlTypeId, "MenuBar"},
        {L"File", UIA_MenuItemControlTypeId, "Menu (title)"},
        {L"Project", UIA_TreeControlTypeId, "TreeView"},
        {L"src", UIA_TreeItemControlTypeId, "TreeView row"},
        {L"Project and sections", UIA_SeparatorControlTypeId, "Splitter divider"},
        {L"Controls", UIA_TabItemControlTypeId, "TabView tab"},
        {L"Upload progress", UIA_ProgressBarControlTypeId, "ProgressBar"},
        {L"Port", UIA_SpinnerControlTypeId, "SpinBox / NumberInput"},
        {L"Due date", UIA_ComboBoxControlTypeId, "DatePicker"},
        {L"Accent color", UIA_ComboBoxControlTypeId, "ColorPicker"},
        {L"Blue gradient with a white ring", UIA_ImageControlTypeId, "Image"},
    };
    for (const Want &w : wants) {
        const Element e = p.find(w.name, w.type);
        check(static_cast<bool>(e), fmt("%s: \"%s\" as %s", w.widget, narrow(w.name).c_str(),
                                        w.type != 0 ? type_name(w.type) : type_name(type_of(p.find(w.name)))));
    }
}

void step_menu(Pack &p) {
    std::puts("---- MenuBar and Menu");
    const Element file = p.find(L"File", UIA_MenuItemControlTypeId);
    check(expand_state(file) == 0, fmt("File reads collapsed (%d)", expand_state(file)));
    // AccessKey and AcceleratorKey come from MiyovUI's AccessKit patch
    // (third_party/accesskit).
    check(string_property(file, UIA_AccessKeyPropertyId) == L"Alt+F",
          fmt("File's access key is Alt+F (\"%s\")", narrow(string_property(file, UIA_AccessKeyPropertyId)).c_str()));
    p.k('F', kAlt);
    check(wait_for([&] { return expand_state(p.find(L"File", UIA_MenuItemControlTypeId)) == 1; }),
          "Alt+F: File reads expanded");
    const Element neu = p.find(L"New", UIA_MenuItemControlTypeId);
    check(static_cast<bool>(neu), "the File menu's items are published while it is open");
    check(p.focus_is(L"New"), fmt("focus on New (%s)", p.focus().c_str()));
    const std::wstring accel = string_property(neu, UIA_AcceleratorKeyPropertyId);
    check(accel == L"Ctrl+N", fmt("New's shortcut reads \"%s\" (want Ctrl+N)", narrow(accel).c_str()));
    check(string_property(neu, UIA_AccessKeyPropertyId) == L"N",
          fmt("New's access key is N (\"%s\")", narrow(string_property(neu, UIA_AccessKeyPropertyId)).c_str()));
    check(!p.find(L"Find…", UIA_MenuItemControlTypeId, 200), "separators and other menus are not read");
    p.k(VK_DOWN);
    check(p.focus_is(L"Open…"), "Down: Open…");
    p.k('S');
    check(p.status_is(L"File: Save"), fmt("mnemonic S chooses Save (%s)", narrow(p.status()).c_str()));
    check(wait_for([&] { return !p.u.find(p.win, L"New", UIA_MenuItemControlTypeId); }), "the menu closes");
    p.k('N', kCtrl);
    check(p.status_is(L"File: New"), "Ctrl+N fires New from anywhere");
    p.k(VK_F10);
    check(p.focus_is(L"New"), "F10 opens the first menu");
    p.k(VK_RIGHT);
    check(p.focus_is(L"Select all notes"), fmt("Right: Edit, skipping the disabled Find (%s)", p.focus().c_str()));
    p.k(VK_RIGHT);
    check(p.focus_is(L"Dark mode"), "Right: View on Dark mode");
    // AccessKit publishes a checkable menu item (menuitemcheckbox) as a
    // check box control with the Toggle pattern.
    const Element dark = p.find(L"Dark mode");
    check(static_cast<bool>(pattern<IUIAutomationTogglePattern>(dark, UIA_TogglePatternId)),
          fmt("Dark mode is a checkable menu item (%s, \"%s\")", type_name(type_of(dark)),
              narrow(string_property(dark, UIA_LocalizedControlTypePropertyId)).c_str()));
    auto toggle = pattern<IUIAutomationTogglePattern>(dark, UIA_TogglePatternId);
    ToggleState ts = ToggleState_Indeterminate;
    check(toggle && SUCCEEDED(toggle->get_CurrentToggleState(&ts)) && ts == ToggleState_Off,
          "Dark mode reads unchecked");
    p.k(VK_RETURN);
    check(p.status_is(L"Dark mode: on"), "Enter turns dark mode on");
    p.k('D', kCtrl);
    check(p.status_is(L"Dark mode: off"), "Ctrl+D turns it off");
}

void step_tree(Pack &p) {
    std::puts("---- TreeView");
    const Element tree = p.find(L"Project", UIA_TreeControlTypeId);
    const auto rows = p.u.all(tree, UIA_TreeItemControlTypeId);
    check(!rows.empty() && rows.size() < 60, fmt("%zu of 2,040 nodes published (only the visible rows)", rows.size()));
    const Element src = p.find(L"src", UIA_TreeItemControlTypeId);
    const Element f1 = p.find(L"file_01.cpp", UIA_TreeItemControlTypeId);
    check(expand_state(src) == 1, fmt("src reads expanded (%d)", expand_state(src)));
    check(expand_state(f1) == 3, fmt("file_01.cpp reads as a leaf (%d)", expand_state(f1)));
    check(int_property(src, UIA_LevelPropertyId) == 1 && int_property(f1, UIA_LevelPropertyId) == 2,
          fmt("levels: src %d, file_01.cpp %d", int_property(src, UIA_LevelPropertyId),
              int_property(f1, UIA_LevelPropertyId)));
    check(int_property(src, UIA_PositionInSetPropertyId) == 1 && int_property(src, UIA_SizeOfSetPropertyId) == 40,
          fmt("src is %d of %d (want 1 of 40)", int_property(src, UIA_PositionInSetPropertyId),
              int_property(src, UIA_SizeOfSetPropertyId)));
    check(int_property(f1, UIA_PositionInSetPropertyId) == 1 && int_property(f1, UIA_SizeOfSetPropertyId) == 50,
          fmt("file_01.cpp is %d of %d (want 1 of 50)", int_property(f1, UIA_PositionInSetPropertyId),
              int_property(f1, UIA_SizeOfSetPropertyId)));
    click(p.hwnd, center_of(f1));
    check(p.focus_is(L"file_01.cpp"), "clicking a row focuses it");
    check(p.status_is(L"Selected: file_01.cpp"), "and selects it");
    check(selected(p.find(L"file_01.cpp", UIA_TreeItemControlTypeId)), "the row reads selected");
    p.k(VK_DOWN);
    check(p.focus_is(L"file_02.h"), "Down: file_02.h");
    p.k(VK_LEFT);
    check(p.focus_is(L"src"), "Left: back to the folder");
    p.k(VK_LEFT);
    check(wait_for([&] { return expand_state(p.find(L"src", UIA_TreeItemControlTypeId)) == 0; }),
          "Left again collapses src");
    auto xc = pattern<IUIAutomationExpandCollapsePattern>(p.find(L"src", UIA_TreeItemControlTypeId),
                                                          UIA_ExpandCollapsePatternId);
    if (xc) {
        xc->Expand();
    }
    check(wait_for([&] { return static_cast<bool>(p.u.find(p.win, L"file_01.cpp", UIA_TreeItemControlTypeId)); }),
          "Narrator's Expand opens it again");
    p.k(VK_RETURN);
    check(p.status_is(L"Opened: src"), "Enter activates the row");
}

void step_splitter(Pack &p) {
    std::puts("---- Splitter");
    // The Splitter is a group named after its label; its divider is the
    // separator with the position as its range value.
    Element div = p.find(L"Project and sections", UIA_SeparatorControlTypeId);
    check(range_of(div) == 260.0, fmt("the divider reads 260 (%.0f) as %s", range_of(div), type_name(type_of(div))));
    p.k(VK_TAB, kShift); // from the tree back to the divider
    check(wait_for([&] { return name_of(p.u.focused()) == L"Project and sections"; }), "Shift+Tab reaches it");
    p.k(VK_RIGHT);
    p.k(VK_RIGHT);
    check(wait_for([&] { return range_of(p.find(L"Project and sections", UIA_SeparatorControlTypeId)) == 280.0; }),
          fmt("Right x2: 280 (%.0f)", range_of(p.find(L"Project and sections", UIA_SeparatorControlTypeId))));
    p.k(VK_RETURN);
    check(wait_for([&] { return range_of(p.find(L"Project and sections", UIA_SeparatorControlTypeId)) == 0.0; }),
          "Enter collapses the pane");
    p.k(VK_RETURN);
    check(wait_for([&] { return range_of(p.find(L"Project and sections", UIA_SeparatorControlTypeId)) == 280.0; }),
          "Enter restores it");
}

bool select_tab(Pack &p, const wchar_t *name) {
    auto s = pattern<IUIAutomationSelectionItemPattern>(p.find(name, UIA_TabItemControlTypeId),
                                                        UIA_SelectionItemPatternId);
    if (s) {
        s->Select();
    }
    return wait_for([&] { return selected(p.find(name, UIA_TabItemControlTypeId)); });
}

void step_tabs(Pack &p) {
    std::puts("---- TabView");
    check(selected(p.find(L"Controls", UIA_TabItemControlTypeId)), "Controls reads selected");
    click(p.hwnd, center_of(p.find(L"Controls", UIA_TabItemControlTypeId)));
    p.k(VK_RIGHT);
    check(wait_for([&] { return selected(p.find(L"Notes", UIA_TabItemControlTypeId)); }), "Right selects Notes");
    check(p.status_is(L"Tab: Notes"), "the app hears it");
    p.k(VK_TAB, kCtrl);
    check(wait_for([&] { return selected(p.find(L"Data", UIA_TabItemControlTypeId)); }), "Ctrl+Tab: Data");
    check(select_tab(p, L"Controls"), "Narrator's Select goes back to Controls");
}

void step_controls(Pack &p) {
    std::puts("---- ProgressBar, Tooltip, SpinBox, DatePicker, ColorPicker, Image");
    const Element bar = p.find(L"Upload progress", UIA_ProgressBarControlTypeId);
    check(range_of(bar) == 40.0 && range_max(bar) == 100.0, fmt("progress reads %.0f of %.0f", range_of(bar),
                                                                range_max(bar)));
    const Element upload = p.find(L"Upload more", UIA_ButtonControlTypeId);
    check(description_of(upload).find(L"Adds 10%") != std::wstring::npos,
          fmt("the button's tooltip is its description (\"%s\")", narrow(description_of(upload)).c_str()));
    click(p.hwnd, center_of(upload));
    check(wait_for([&] { return range_of(p.find(L"Upload progress", UIA_ProgressBarControlTypeId)) == 50.0; }),
          "Upload more: 50");

    p.k(VK_TAB);
    check(p.focus_is(L"Port"), fmt("Tab reaches Port (%s)", p.focus().c_str()));
    const Element port = p.find(L"Port", UIA_SpinnerControlTypeId);
    check(range_of(port) == 8080.0 && range_min(port) == 1.0 && range_max(port) == 65535.0,
          fmt("Port reads %.0f in %.0f..%.0f", range_of(port), range_min(port), range_max(port)));
    check(description_of(port).find(L"TCP port") != std::wstring::npos, "Port's tooltip is its description");
    check(wait_for([&] { return static_cast<bool>(p.u.all(p.win, UIA_ToolTipControlTypeId).size()); }, 1500),
          "the tooltip shows on keyboard focus");
    p.k(VK_UP);
    check(wait_for([&] { return range_of(p.find(L"Port", UIA_SpinnerControlTypeId)) == 8081.0; }), "Up: 8081");
    type(p.hwnd, "443");
    p.k(VK_RETURN);
    check(wait_for([&] { return range_of(p.find(L"Port", UIA_SpinnerControlTypeId)) == 443.0; }),
          "typing 443 and Enter: 443");
    p.k(VK_ESCAPE);

    p.k(VK_TAB);
    check(p.focus_is(L"Due date"), "Tab reaches Due date");
    const Element date = p.find(L"Due date", UIA_ComboBoxControlTypeId);
    check(value_of(date) == L"2026-12-15", fmt("Due date reads \"%s\"", narrow(value_of(date)).c_str()));
    check(expand_state(date) == 0, "and collapsed");
    p.k(VK_DOWN, kAlt);
    check(wait_for([&] { return expand_state(p.find(L"Due date", UIA_ComboBoxControlTypeId)) == 1; }),
          "Alt+Down: expanded");
    check(p.focus_has(L"15 December 2026"), fmt("the focused day reads \"%s\"", p.focus().c_str()));
    p.k(VK_RIGHT);
    check(p.focus_has(L"16 December 2026"), "Right: the next day");
    p.k(VK_NEXT);
    check(p.focus_has(L"16 January 2027"), "Page Down: a month later");
    p.k(VK_RETURN);
    check(p.status_is(L"Due date: 2027-01-16"), "Enter picks it");
    check(wait_for([&] { return value_of(p.find(L"Due date", UIA_ComboBoxControlTypeId)) == L"2027-01-16"; }),
          "and it reads 2027-01-16");

    p.k(VK_TAB);
    check(p.focus_is(L"Accent color"), "Tab reaches Accent color");
    const Element color = p.find(L"Accent color", UIA_ComboBoxControlTypeId);
    check(value_of(color) == L"Blue #3366FF", fmt("Accent color reads \"%s\"", narrow(value_of(color)).c_str()));
    p.k(VK_F4);
    check(p.focus_has(L"Blue"), fmt("F4 opens the palette on Blue (%s)", p.focus().c_str()));
    p.k(VK_HOME);
    check(p.focus_has(L"Red"), fmt("Home: the first of the row, Red (%s)", p.focus().c_str()));
    p.k(VK_RETURN);
    check(wait_for([&] { return value_of(p.find(L"Accent color", UIA_ComboBoxControlTypeId)).rfind(L"Red", 0) == 0; }),
          fmt("Enter picks Red (%s)", narrow(value_of(p.find(L"Accent color", UIA_ComboBoxControlTypeId))).c_str()));

    const Element image = p.find(L"Blue gradient with a white ring", UIA_ImageControlTypeId);
    check(static_cast<bool>(image) && !bool_property(image, UIA_IsKeyboardFocusablePropertyId),
          "Image reads its alternative text and is not a Tab stop");
}

void step_text_area(Pack &p) {
    std::puts("---- TextArea");
    check(select_tab(p, L"Notes"), "Notes selected");
    const Element area = p.find(L"Notes", UIA_EditControlTypeId);
    check(static_cast<bool>(area), "Notes reads as an edit");
    check(value_of(area).rfind(L"Phase 4 notes", 0) == 0, "its value is the text");
    check(static_cast<bool>(pattern<IUIAutomationTextPattern>(area, UIA_TextPatternId)),
          "with the Text pattern (Narrator reads it by line and word)");
    click(p.hwnd, center_of(area));
    check(p.focus_is(L"Notes"), "clicking it focuses it");
    p.k(VK_END, kCtrl);
    type(p.hwnd, "hello");
    p.k(VK_RETURN);
    type(p.hwnd, "world");
    auto ends = [&](const wchar_t *tail) {
        std::wstring v = value_of(p.find(L"Notes", UIA_EditControlTypeId));
        v.erase(std::remove(v.begin(), v.end(), L'\r'), v.end());
        const std::wstring t(tail);
        return v.size() >= t.size() && v.compare(v.size() - t.size(), t.size(), t) == 0;
    };
    check(wait_for([&] { return ends(L"hello\nworld"); }), "typed two lines");
    p.k('Z', kCtrl);
    check(wait_for([&] { return !ends(L"world"); }), "Ctrl+Z undoes the last word");
    p.k('Y', kCtrl);
    check(wait_for([&] { return ends(L"hello\nworld"); }), "Ctrl+Y redoes it");
}

void step_table(Pack &p) {
    std::puts("---- Table");
    check(select_tab(p, L"Data"), "Data selected");
    Element table = p.find(L"Files", UIA_TableControlTypeId, 1500);
    if (!table) {
        table = p.find(L"Files", UIA_DataGridControlTypeId, 1500);
    }
    if (!table) {
        table = p.find(L"Files");
    }
    check(static_cast<bool>(table), fmt("Files reads as %s", type_name(type_of(table))));
    auto grid = pattern<IUIAutomationGridPattern>(table, UIA_GridPatternId);
    int rows = 0;
    int cols = 0;
    if (grid) {
        grid->get_CurrentRowCount(&rows);
        grid->get_CurrentColumnCount(&cols);
    }
    // Grid, Table, GridItem and TableItem come from MiyovUI's AccessKit patch:
    // Narrator reads "row 2 of 100001, column 1 of 4, Name".
    check(rows == 100001 && cols == 4, fmt("Grid: %d rows x %d columns (want 100,001 with the header, 4)", rows, cols));
    Element first;
    if (grid) {
        grid->GetItem(1, 0, first.out());
    }
    check(name_of(first).rfind(L"file_", 0) == 0,
          fmt("GetItem(1, 0) is the first file (%s)", narrow(name_of(first)).c_str()));
    auto gi = pattern<IUIAutomationGridItemPattern>(first, UIA_GridItemPatternId);
    int row = -1;
    int col = -1;
    if (gi) {
        gi->get_CurrentRow(&row);
        gi->get_CurrentColumn(&col);
    }
    check(row == 1 && col == 0, fmt("its GridItem position is (%d, %d)", row, col));
    auto ti = pattern<IUIAutomationTableItemPattern>(first, UIA_TableItemPatternId);
    std::wstring header;
    if (ti) {
        Com<IUIAutomationElementArray> headers;
        ti->GetCurrentColumnHeaderItems(headers.out());
        int n = 0;
        if (headers) {
            headers->get_Length(&n);
        }
        if (n > 0) {
            Element h;
            headers->GetElement(0, h.out());
            header = name_of(h);
        }
    }
    check(header == L"Name", fmt("and its column header is Name (%s)", narrow(header).c_str()));
    auto tp = pattern<IUIAutomationTablePattern>(table, UIA_TablePatternId);
    int column_headers = 0;
    if (tp) {
        Com<IUIAutomationElementArray> headers;
        tp->GetCurrentColumnHeaders(headers.out());
        if (headers) {
            headers->get_Length(&column_headers);
        }
    }
    check(column_headers == 4, fmt("Table pattern: %d column headers", column_headers));
    const auto items = p.u.all(table, UIA_DataItemControlTypeId);
    check(!items.empty() && items.size() < 400, fmt("%zu cells published (only the visible rows)", items.size()));
    if (!items.empty()) {
        click(p.hwnd, center_of(items[items.size() / 2]));
    }
    check(wait_for([&] { return p.status().rfind(L"Selected: row", 0) == 0; }), "clicking a row selects it");
    p.k(VK_END, kCtrl);
    check(p.status_is(L"Selected: row 100000"), "Ctrl+End: the last of 100,000 rows");
    p.k(VK_HOME, kCtrl);
    check(p.status_is(L"Selected: row 1"), "Ctrl+Home: the first");
    p.k(VK_HOME); // the first cell of the row; Right is then Size
    p.k(VK_RIGHT);
    check(wait_for([&] { return p.u.focus_name().find(L"KB") != std::wstring::npos; }),
          fmt("Right: the Size cell (%s)", p.focus().c_str()));
    p.k(VK_RETURN);
    check(p.status_is(L"Opened: row 1"), "Enter activates the row");
    select_tab(p, L"Controls");
}

// ---- idle: the gallery's own counters ---------------------------------------------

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

// "module+0xoffset" for the address a thread of `process` started at.
std::string thread_start(HANDLE process, uintptr_t tid) {
    using QueryThread = LONG(WINAPI *)(HANDLE, int, PVOID, ULONG, PULONG);
    static const auto query = reinterpret_cast<QueryThread>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread")));
    constexpr int kThreadQuerySetWin32StartAddress = 9;
    HANDLE thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, static_cast<DWORD>(tid));
    if (thread == nullptr || query == nullptr) {
        if (thread != nullptr) {
            CloseHandle(thread);
        }
        return "?";
    }
    uintptr_t start = 0;
    const LONG status = query(thread, kThreadQuerySetWin32StartAddress, &start, sizeof(start), nullptr);
    CloseHandle(thread);
    if (status < 0) {
        return "?";
    }
    std::vector<HMODULE> modules(1024);
    DWORD bytes = 0;
    if (EnumProcessModulesEx(process, modules.data(), static_cast<DWORD>(modules.size() * sizeof(HMODULE)), &bytes,
                             LIST_MODULES_ALL) != FALSE) {
        modules.resize(std::min<size_t>(modules.size(), bytes / sizeof(HMODULE)));
        for (HMODULE m : modules) {
            MODULEINFO info{};
            if (GetModuleInformation(process, m, &info, sizeof(info)) == FALSE) {
                continue;
            }
            const auto base = reinterpret_cast<uintptr_t>(info.lpBaseOfDll);
            if (start >= base && start < base + info.SizeOfImage) {
                char name[MAX_PATH] = {};
                GetModuleBaseNameA(process, m, name, MAX_PATH);
                return fmt("%s+0x%llx", name, static_cast<unsigned long long>(start - base));
            }
        }
    }
    return fmt("0x%llx", static_cast<unsigned long long>(start));
}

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

void step_idle(Pack &p) {
    double release = 10.0;
    char value[32] = {};
    if (GetEnvironmentVariableA("MIYOV_GPU_IDLE_RELEASE_SECONDS", value, sizeof(value)) > 0) {
        release = std::strtod(value, nullptr);
    }
    const double settle = std::max(2.0, release + 1.5);
    std::printf("---- idle with Narrator's client connected (settle %.1f s, then measure 10 s)\n", settle);
    std::fflush(stdout);
    Sleep(static_cast<DWORD>(settle * 1000.0));
    const HANDLE proc = p.s.pi.hProcess;
    const double c0 = cpu_seconds(proc);
    const auto s0 = thread_switches(p.s.pi.dwProcessId);
    const auto t0 = std::chrono::steady_clock::now();
    Sleep(10000);
    const double c1 = cpu_seconds(proc);
    const auto s1 = thread_switches(p.s.pi.dwProcessId);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    uint64_t wakeups = 0;
    for (const auto &[tid, n] : s1) {
        const auto before = s0.find(tid);
        wakeups += n - (before != s0.end() ? before->second : 0U);
    }
    if (static_cast<double>(wakeups) / secs > 1.0) {
        // Which threads woke, by where they started (driver, a11y, ours).
        for (const auto &[tid, n] : s1) {
            const auto before = s0.find(tid);
            const ULONG d = n - (before != s0.end() ? before->second : 0U);
            if (d > 0) {
                note(fmt("thread %llu woke %lu times, started at %s", static_cast<unsigned long long>(tid),
                         static_cast<unsigned long>(d), thread_start(proc, tid).c_str()));
            }
        }
    }
    const double cpu = (c1 - c0) / secs * 100.0;
    check(cpu <= 0.5, fmt("idle CPU %.2f%% over %.0f s (one 15.6 ms tick is %.2f%%)", cpu, secs, 1.5625 / secs));
    check(!s1.empty() && static_cast<double>(wakeups) / secs <= 1.0,
          fmt("idle wakeups %.2f/s across %zu threads (budget 1/s)", static_cast<double>(wakeups) / secs, s1.size()));
    const double mb = private_mb(proc);
    check(mb > 0.0 && mb < 20.0, fmt("private working set %.1f MB (budget 20 MB)", mb));
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::puts("usage: test_pack_gallery_win32 <path to widget_pack_gallery.exe>");
        return 2;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Session s;
    g_session = &s;
    std::string cmd = std::string("\"") + argv[1] + "\" --chrome win11";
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
    check(fw.found != nullptr, "the widget pack window is up");
    s.hwnd = fw.found;
    bool exited = false;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (s.hwnd != nullptr) {
        s.gui_thread = GetWindowThreadProcessId(s.hwnd, nullptr);
        const HMONITOR primary = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(primary, &mi);
        RECT start{};
        GetWindowRect(s.hwnd, &start);
        SetWindowPos(s.hwnd, HWND_TOP, mi.rcWork.left + 40, mi.rcWork.top + 40,
                     static_cast<int>(std::min(width(start), width(mi.rcWork) - 80)),
                     static_cast<int>(std::min(height(start), height(mi.rcWork) - 80)), 0);
        Uia u;
        CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation),
                         reinterpret_cast<void **>(u.a.out()));
        Element window;
        if (u.a) {
            u.a->get_ControlViewWalker(u.walker.out());
            u.a->ElementFromHandle(s.hwnd, window.out());
        }
        check(static_cast<bool>(window), "UI Automation element for the window");
        Pack p{u, s, s.hwnd, window};
        p.front();
        if (GetForegroundWindow() != s.hwnd) {
            std::puts("ABORT the gallery is not the foreground window, so nothing was sent");
            finish_session(s, true);
            CoUninitialize();
            return 1;
        }
        s.original_layout = GetKeyboardLayout(s.gui_thread);
        s.test_layout = (!composes_letters(s.original_layout) && types_latin(s.original_layout)) ? s.original_layout
                                                                                                  : plain_layout();
        if (s.test_layout != nullptr && s.test_layout != s.original_layout) {
            note("switching the gallery from an input-method keyboard to a plain one for the test");
            PostMessageW(s.hwnd, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(s.test_layout));
            wait_for([&] { return GetKeyboardLayout(s.gui_thread) == s.test_layout; });
        }
        if (window) {
            using Step = void (*)(Pack &);
            const Step steps[] = {step_find_all, step_menu,     step_tree,      step_splitter,
                                  step_tabs,     step_controls, step_text_area, step_table};
            for (Step step : steps) {
                p.front();
                step(p);
                p.front();
                key(s.hwnd, VK_ESCAPE); // nothing left open for the next step
            }
            restore_layout(s);
            step_idle(p);
            p.front();
            const Element close = u.find(window, L"Close", UIA_ButtonControlTypeId);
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
    std::printf("%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
