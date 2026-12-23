// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// docs/checklists/phase-6.md ("What still needs a person", steps 1-7) on
// Windows, done by a program: the test starts app_features_gallery.exe
// (argv[1]), clicks and types with SendInput, reads the gallery the way
// Narrator does (UI Automation: names, control types, expand/collapse and
// selection states, focus, live region events) and the way a person sees it
// (screen pixels):
//
//   1. Accent color: the Windows accent changes while the gallery runs and
//      the gallery follows; the Accent button cycles its presets, then back
//      to the system color.
//   2. Animations: Animate slides and fades the Shipping card out and back
//      in, and Details opens smoothly (frames in between on screen); with
//      Animation effects off, both jump straight to the end.
//   3. Languages: Deutsch, Francais, Russian, O'zbek and English: the
//      labels, the date, the currency, the row count with its plural forms
//      and the calendar's first weekday.
//   4. Printing: Ctrl+P, paging through the preview, the Windows print
//      dialog, "Microsoft Print to PDF" and its Save dialog: the PDF has the
//      preview's pages, in the preview's page shape.
//   5. Inspector: Ctrl+Shift+I, selecting a row outlines that widget in the
//      gallery and shows its properties; Pick; Ctrl+Shift+I closes it.
//   6. What Narrator reads: the toolbar with the arrow keys, Country with
//      Alt+Down, the calendar's days with their dates, Details as expanded,
//      the toast through a live region event.
//   then the idle budget with the UI Automation client connected, and Close.
//
//   test_features_win32 --hot-reload <python.exe> <PYTHONPATH>
//   7. Python hot reload: `python -m miyov.reload ui.py` on a real window;
//      ui.py is edited and saved: the window rebuilds in place and keeps
//      the focus; a syntax error prints the traceback and the app keeps
//      running.
//
// Run: ctest --preset windows-native -R native.features.win32
//      ctest --preset windows-python-native        (step 7)
//
// Your settings: steps 1 and 2 change two of your Windows settings while
// they run, the accent color (HKCU\...\Explorer\Accent\AccentColorMenu, the
// value Settings > Personalization > Colors writes, announced with the same
// WM_SETTINGCHANGE "ImmersiveColorSet") and Animation effects
// (SPI_SETCLIENTAREAANIMATION). Both are put back right after their step,
// and also when the test fails, aborts, is stopped with Ctrl+C or the
// console is closed. Their old values are kept in
// %TEMP%\miyov-features-settings.txt until they are restored, so if the
// test is killed (a ctest timeout), the next run puts them back first.
//
// Printing goes only to "Microsoft Print to PDF", chosen in the print
// dialog and checked before Print is pressed (never your default printer);
// without it, step 4 stops after the preview and says so. The PDF is
// written to %TEMP% and deleted.
//
// Input safety, as in native.pack.win32: before every mouse press the test
// checks that the window under the cursor is the expected one, and before
// every key that it is the foreground window; otherwise it sends nothing,
// prints ABORT, restores your settings, closes the gallery and exits 1.
// Leave the mouse and keyboard alone while it runs (about 2 minutes).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <ole2.h>
#include <psapi.h>
#include <uiautomation.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace {

int failures = 0;

bool check(bool ok, const std::string &what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    std::fflush(stdout);
    failures += ok ? 0 : 1;
    return ok;
}

// A condition and the message that reports it. The braces make the condition run first (a
// braced list is evaluated left to right; function arguments are not), so the message shows
// what the condition saw: MSVC evaluates arguments right to left.
struct Verdict {
    bool ok;
    std::string what;
};

bool check(const Verdict &v) { return check(v.ok, v.what); }

void note(const std::string &what) {
    std::printf("NOTE  %s\n", what.c_str());
    std::fflush(stdout);
}

std::string fmt(const char *f, ...) {
    char buf[2048];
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

std::string narrow(const std::wstring &w) {
    if (w.empty()) {
        return {};
    }
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring widen(const std::string &s) {
    if (s.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::wstring temp_dir() {
    wchar_t buf[MAX_PATH + 1] = {};
    const DWORD n = GetTempPathW(MAX_PATH + 1, buf);
    return std::wstring(buf, n);
}

bool write_file(const std::wstring &path, const std::string &data) {
    const HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const BOOL ok = WriteFile(f, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
    CloseHandle(f);
    return ok != FALSE && written == data.size();
}

bool read_file(const std::wstring &path, std::string &out) {
    out.clear();
    const HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        return false;
    }
    char buf[65536];
    DWORD got = 0;
    while (ReadFile(f, buf, sizeof(buf), &got, nullptr) != FALSE && got > 0) {
        out.append(buf, got);
    }
    CloseHandle(f);
    return true;
}

// ---- your Windows settings: changed for steps 1 and 2, always put back -----------------

const wchar_t *const kAccentKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent";
const wchar_t *const kAccentValue = L"AccentColorMenu";

struct Saved {
    bool valid = false;
    bool had_accent = false;
    DWORD accent = 0; // ABGR, as Windows stores it
    BOOL animations = TRUE;
};

Saved g_saved;
std::atomic<bool> g_changed{false};
std::mutex g_settings_mutex;

std::wstring backup_path() { return temp_dir() + L"miyov-features-settings.txt"; }

void announce_colors() {
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"),
                        SMTO_ABORTIFHUNG, 2000, nullptr);
}

bool read_accent(DWORD &abgr) {
    DWORD size = sizeof(abgr);
    return RegGetValueW(HKEY_CURRENT_USER, kAccentKey, kAccentValue, RRF_RT_REG_DWORD, nullptr, &abgr, &size) ==
           ERROR_SUCCESS;
}

bool write_accent(DWORD abgr) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kAccentKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS) {
        return false;
    }
    const LONG r = RegSetValueExW(key, kAccentValue, 0, REG_DWORD, reinterpret_cast<const BYTE *>(&abgr), sizeof(abgr));
    RegCloseKey(key);
    announce_colors();
    return r == ERROR_SUCCESS;
}

void delete_accent() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kAccentKey, 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
        RegDeleteValueW(key, kAccentValue);
        RegCloseKey(key);
    }
    announce_colors();
}

BOOL read_animations() {
    BOOL on = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
    return on;
}

bool write_animations(BOOL on) {
    // pvParam carries the value itself for this setting.
    return SystemParametersInfoW(SPI_SETCLIENTAREAANIMATION, 0, reinterpret_cast<PVOID>(static_cast<uintptr_t>(on)),
                                 SPIF_UPDATEINIFILE | SPIF_SENDCHANGE) != FALSE;
}

void restore_settings() {
    std::lock_guard<std::mutex> lock(g_settings_mutex);
    if (!g_saved.valid || !g_changed.exchange(false)) {
        return;
    }
    if (g_saved.had_accent) {
        write_accent(g_saved.accent);
    } else {
        delete_accent();
    }
    write_animations(g_saved.animations);
    DeleteFileW(backup_path().c_str());
    std::printf("NOTE  your accent color and Animation effects are back to what they were (accent %s, "
                "animation effects %s)\n",
                g_saved.had_accent ? fmt("0x%08lX", static_cast<unsigned long>(g_saved.accent)).c_str() : "not set",
                g_saved.animations != FALSE ? "on" : "off");
    std::fflush(stdout);
}

// A run that was killed left its backup: put those values back first.
void restore_left_over() {
    std::string text;
    if (!read_file(backup_path(), text)) {
        return;
    }
    // "had_accent=1 accent=ff8c40d9 animations=1"
    auto field = [&text](const char *name, int base, unsigned long &out) {
        const size_t at = text.find(name);
        if (at == std::string::npos) {
            return false;
        }
        char *end = nullptr;
        const char *start = text.c_str() + at + std::strlen(name);
        out = std::strtoul(start, &end, base);
        return end != start;
    };
    unsigned long had = 0;
    unsigned long accent = 0;
    unsigned long anim = 1;
    if (field("had_accent=", 10, had) && field(" accent=", 16, accent) && field("animations=", 10, anim)) {
        if (had != 0) {
            write_accent(static_cast<DWORD>(accent));
        } else {
            delete_accent();
        }
        write_animations(anim != 0 ? TRUE : FALSE);
        note("an earlier run was stopped before it put your settings back: restored them from " +
             narrow(backup_path()));
    }
    DeleteFileW(backup_path().c_str());
}

// Called before the first change: remember, on disk too.
void save_settings() {
    std::lock_guard<std::mutex> lock(g_settings_mutex);
    if (g_saved.valid) {
        return;
    }
    g_saved.had_accent = read_accent(g_saved.accent);
    g_saved.animations = read_animations();
    g_saved.valid = true;
    write_file(backup_path(), fmt("had_accent=%d accent=%lx animations=%d\n", g_saved.had_accent ? 1 : 0,
                                  static_cast<unsigned long>(g_saved.accent), g_saved.animations != FALSE ? 1 : 0));
}

void set_accent(DWORD abgr) {
    save_settings();
    g_changed = true;
    write_accent(abgr);
}

void set_animations(bool on) {
    save_settings();
    g_changed = true;
    write_animations(on ? TRUE : FALSE);
}

BOOL WINAPI on_console_event(DWORD) {
    restore_settings();
    return FALSE; // and let the default handler end the process
}

DWORD abgr_of(double r, double g, double b) {
    auto c = [](double v) { return static_cast<DWORD>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0)); };
    return 0xFF000000UL | (c(b) << 16) | (c(g) << 8) | c(r);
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

std::string uname(const Element &e) { return narrow(name_of(e)); }

// UI Automation's Culture: the LCID of the element's language, or 0.
long culture_of(const Element &e) {
    VARIANT v;
    VariantInit(&v);
    if (!e || FAILED(e->GetCurrentPropertyValue(UIA_CulturePropertyId, &v))) {
        return 0;
    }
    const long lcid = v.vt == VT_I4 ? v.lVal : 0;
    VariantClear(&v);
    return lcid;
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

// ExpandCollapse: 0 collapsed, 1 expanded, 2 partially, 3 leaf, -1 none.
int expand_state(const Element &e) {
    auto x = pattern<IUIAutomationExpandCollapsePattern>(e, UIA_ExpandCollapsePatternId);
    ExpandCollapseState s = ExpandCollapseState_LeafNode;
    if (!x || FAILED(x->get_CurrentExpandCollapseState(&s))) {
        return -1;
    }
    return static_cast<int>(s);
}

bool is_selected(const Element &e) {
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

bool invoke(const Element &e) {
    auto i = pattern<IUIAutomationInvokePattern>(e, UIA_InvokePatternId);
    return i && SUCCEEDED(i->Invoke());
}

struct Uia {
    Com<IUIAutomation> a;
    Com<IUIAutomationTreeWalker> walker;

    Com<IUIAutomationCondition> name_is(const std::wstring &name) const {
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_BSTR;
        v.bstrVal = SysAllocString(name.c_str());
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

    Element find(const Element &root, const std::wstring &name, CONTROLTYPEID type = 0) const {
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

    std::vector<Element> collect(const Element &root, TreeScope scope, IUIAutomationCondition *cond) const {
        std::vector<Element> out;
        Com<IUIAutomationElementArray> found;
        if (!root || FAILED(root->FindAll(scope, cond, found.out())) || !found) {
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

    std::vector<Element> all(const Element &root, CONTROLTYPEID type) const {
        return collect(root, TreeScope_Descendants, type_is(type).p);
    }

    std::vector<Element> everything(const Element &root) const {
        Com<IUIAutomationCondition> yes;
        a->CreateTrueCondition(yes.out());
        return collect(root, TreeScope_Descendants, yes.p);
    }

    std::vector<Element> children(const Element &root) const {
        Com<IUIAutomationCondition> yes;
        a->CreateTrueCondition(yes.out());
        return collect(root, TreeScope_Children, yes.p);
    }

    Element parent(const Element &e) const {
        Element p;
        if (e && walker) {
            walker->GetParentElement(e.p, p.out());
        }
        return p;
    }

    Element focused() const {
        Element e;
        a->GetFocusedElement(e.out());
        return e;
    }
    std::string focus_name() const { return uname(focused()); }

    Element of(HWND hwnd) const {
        Element e;
        if (hwnd != nullptr) {
            a->ElementFromHandle(hwnd, e.out());
        }
        return e;
    }
};

// Live region events: what makes Narrator read a toast it was not focused on.
class EventLog : public IUIAutomationEventHandler {
  public:
    EventLog() = default;
    EventLog(const EventLog &) = delete;
    EventLog &operator=(const EventLog &) = delete;
    virtual ~EventLog() = default;
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs_)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG n = InterlockedDecrement(&refs_);
        if (n == 0) {
            delete this;
        }
        return static_cast<ULONG>(n);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IUIAutomationEventHandler)) {
            *out = static_cast<IUIAutomationEventHandler *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE HandleAutomationEvent(IUIAutomationElement *sender, EVENTID id) override {
        BSTR b = nullptr;
        std::wstring name;
        if (sender != nullptr && SUCCEEDED(sender->get_CurrentName(&b))) {
            name = take(b);
        }
        std::lock_guard<std::mutex> lock(mutex_);
        seen_.emplace_back(id, name);
        return S_OK;
    }
    std::vector<std::pair<EVENTID, std::wstring>> seen() {
        std::lock_guard<std::mutex> lock(mutex_);
        return seen_;
    }
    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        seen_.clear();
    }

  private:
    LONG refs_ = 1;
    std::mutex mutex_;
    std::vector<std::pair<EVENTID, std::wstring>> seen_;
};

// ---- processes and windows ----------------------------------------------------

struct TopWindows {
    DWORD pid = 0; // 0: any process
    std::vector<std::pair<HWND, std::wstring>> found;
};

BOOL CALLBACK collect_windows(HWND hwnd, LPARAM lp) {
    auto *t = reinterpret_cast<TopWindows *>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if ((t->pid == 0 || pid == t->pid) && IsWindowVisible(hwnd) != FALSE) {
        wchar_t title[512] = {};
        GetWindowTextW(hwnd, title, 512);
        t->found.emplace_back(hwnd, title);
    }
    return TRUE;
}

HWND window_titled(DWORD pid, const std::wstring &prefix) {
    TopWindows t;
    t.pid = pid;
    EnumWindows(collect_windows, reinterpret_cast<LPARAM>(&t));
    for (const auto &[hwnd, title] : t.found) {
        if (title.compare(0, prefix.size(), prefix) == 0) {
            return hwnd;
        }
    }
    return nullptr;
}

HWND main_window_of(DWORD pid) {
    TopWindows t;
    t.pid = pid;
    EnumWindows(collect_windows, reinterpret_cast<LPARAM>(&t));
    for (const auto &[hwnd, title] : t.found) {
        if (GetWindow(hwnd, GW_OWNER) == nullptr && !title.empty()) {
            return hwnd;
        }
    }
    return nullptr;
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

void use_plain_keyboard(Session &s) {
    s.original_layout = GetKeyboardLayout(s.gui_thread);
    s.test_layout = (!composes_letters(s.original_layout) && types_latin(s.original_layout)) ? s.original_layout
                                                                                              : plain_layout();
    if (s.test_layout != nullptr && s.test_layout != s.original_layout) {
        note("switching the app from an input-method keyboard to a plain one for the test");
        PostMessageW(s.hwnd, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(s.test_layout));
        wait_for([&] { return GetKeyboardLayout(s.gui_thread) == s.test_layout; });
    }
}

void restore_layout(Session &s) {
    if (s.hwnd != nullptr && s.original_layout != nullptr && s.test_layout != nullptr &&
        s.original_layout != s.test_layout && IsWindow(s.hwnd) != FALSE) {
        PostMessageW(s.hwnd, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(s.original_layout));
        wait_for([&] { return GetKeyboardLayout(s.gui_thread) == s.original_layout; }, 2000);
        note("the app's keyboard is back to the original one");
    }
    s.test_layout = s.original_layout;
}

void finish_session(Session &s, bool close_app) {
    restore_layout(s);
    restore_settings();
    if (close_app && s.pi.hProcess != nullptr && WaitForSingleObject(s.pi.hProcess, 0) == WAIT_TIMEOUT) {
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
    } else {
        restore_settings();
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

void send(std::vector<INPUT> inputs) { SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT)); }

void move_to(HWND target, POINT p) {
    send({mouse_input(p.x, p.y, 0)});
    Sleep(60);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    const HMONITOR m = MonitorFromPoint(p, MONITOR_DEFAULTTONULL);
    if (m == nullptr || GetMonitorInfoW(m, &mi) == FALSE || PtInRect(&mi.rcWork, p) == FALSE) {
        abort_input(fmt("a mouse press at (%ld,%ld) would land outside the screen's work area", p.x, p.y));
    }
    if (GetAncestor(WindowFromPoint(p), GA_ROOT) != target) {
        abort_input(fmt("a mouse press at (%ld,%ld) would not land on the expected window", p.x, p.y));
    }
}

void press(POINT p) {
    send({mouse_input(p.x, p.y, MOUSEEVENTF_LEFTDOWN), mouse_input(p.x, p.y, MOUSEEVENTF_LEFTUP)});
}

void click(HWND target, POINT p) {
    move_to(target, p);
    press(p);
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
const std::vector<WORD> kCtrlShift{VK_CONTROL, VK_SHIFT};
const std::vector<WORD> kAlt{VK_MENU};

void bring_to_front(HWND hwnd) {
    INPUT nudge{};
    nudge.type = INPUT_MOUSE;
    nudge.mi.dwFlags = MOUSEEVENTF_MOVE;
    send({nudge});
    SetForegroundWindow(hwnd);
    BringWindowToTop(hwnd);
}

void front(HWND hwnd) {
    for (int i = 0; i < 5 && GetForegroundWindow() != hwnd; ++i) {
        bring_to_front(hwnd);
        Sleep(100);
    }
}

// ---- screen pixels -------------------------------------------------------------

struct Rgb {
    int r = 0;
    int g = 0;
    int b = 0;
};

struct Shot {
    int w = 0;
    int h = 0;
    std::vector<uint32_t> px; // 0x00RRGGBB, top-down
    Rgb at(int x, int y) const {
        const uint32_t p = px[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
        return Rgb{static_cast<int>((p >> 16) & 0xFFU), static_cast<int>((p >> 8) & 0xFFU), static_cast<int>(p & 0xFFU)};
    }
    bool empty() const { return px.empty(); }
};

Shot grab(const RECT &r) {
    Shot s;
    const int w = static_cast<int>(width(r));
    const int h = static_cast<int>(height(r));
    if (w <= 0 || h <= 0) {
        return s;
    }
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bmp != nullptr && bits != nullptr) {
        HGDIOBJ old = SelectObject(mem, bmp);
        if (BitBlt(mem, 0, 0, w, h, screen, r.left, r.top, SRCCOPY) != FALSE) {
            s.w = w;
            s.h = h;
            const auto *p = static_cast<const uint32_t *>(bits);
            s.px.assign(p, p + static_cast<size_t>(w) * static_cast<size_t>(h));
            for (uint32_t &v : s.px) {
                v &= 0x00FFFFFFU;
            }
        }
        SelectObject(mem, old);
        DeleteObject(bmp);
    }
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return s;
}

bool close_to(const Rgb &a, const Rgb &b, int tol) {
    return std::abs(a.r - b.r) <= tol && std::abs(a.g - b.g) <= tol && std::abs(a.b - b.b) <= tol;
}

// Share of sampled pixels that differ between two grabs of one rect.
double differ(const Shot &a, const Shot &b, int step = 6, int tol = 24) {
    if (a.empty() || b.empty() || a.w != b.w || a.h != b.h) {
        return 1.0;
    }
    int n = 0;
    int d = 0;
    for (int y = 0; y < a.h; y += step) {
        for (int x = 0; x < a.w; x += step) {
            ++n;
            d += close_to(a.at(x, y), b.at(x, y), tol) ? 0 : 1;
        }
    }
    return n > 0 ? static_cast<double>(d) / n : 1.0;
}

struct Hsl {
    double h = 0.0;
    double s = 0.0;
    double l = 0.0;
};

Hsl hsl_of(const Rgb &c) {
    const double r = c.r / 255.0;
    const double g = c.g / 255.0;
    const double b = c.b / 255.0;
    const double mx = std::max({r, g, b});
    const double mn = std::min({r, g, b});
    Hsl out;
    out.l = (mx + mn) / 2.0;
    const double d = mx - mn;
    if (d < 1e-9) {
        return out;
    }
    out.s = out.l > 0.5 ? d / (2.0 - mx - mn) : d / (mx + mn);
    double h = 0.0;
    if (mx == r) {
        h = (g - b) / d + (g < b ? 6.0 : 0.0);
    } else if (mx == g) {
        h = (b - r) / d + 2.0;
    } else {
        h = (r - g) / d + 4.0;
    }
    out.h = h * 60.0;
    return out;
}

// The most common saturated color of a grab: the accent fill, not the
// white surface or the digits.
bool dominant(const Shot &s, Rgb &out) {
    std::map<uint32_t, int> counts;
    for (int y = 0; y < s.h; y += 2) {
        for (int x = 0; x < s.w; x += 2) {
            const Rgb c = s.at(x, y);
            const Hsl h = hsl_of(c);
            if (h.s < 0.3 || h.l < 0.12 || h.l > 0.92) {
                continue;
            }
            ++counts[(static_cast<uint32_t>(c.r / 8) << 16) | (static_cast<uint32_t>(c.g / 8) << 8) |
                     static_cast<uint32_t>(c.b / 8)];
        }
    }
    if (counts.empty()) {
        return false;
    }
    const auto best = std::max_element(counts.begin(), counts.end(),
                                       [](const auto &a, const auto &b) { return a.second < b.second; });
    out = Rgb{static_cast<int>((best->first >> 16) * 8 + 4), static_cast<int>(((best->first >> 8) & 0xFFU) * 8 + 4),
              static_cast<int>((best->first & 0xFFU) * 8 + 4)};
    return true;
}

// The theme keeps the accent's hue and may darken it (3:1 against the
// window: light accents such as orange are drawn a little darker).
bool same_hue(const Rgb &a, const Rgb &b, double tol = 12.0) {
    const double d = std::fabs(hsl_of(a).h - hsl_of(b).h);
    return std::min(d, 360.0 - d) <= tol;
}

Rgb rgb_of(double r, double g, double b) {
    return Rgb{static_cast<int>(std::lround(r * 255.0)), static_cast<int>(std::lround(g * 255.0)),
               static_cast<int>(std::lround(b * 255.0))};
}

std::string hex(const Rgb &c) { return fmt("#%02X%02X%02X", c.r, c.g, c.b); }

// ---- the gallery as Narrator sees it -----------------------------------------------

struct Gallery {
    Uia &u;
    Session &s;
    HWND hwnd;
    Element win;

    Element find(const std::wstring &name, CONTROLTYPEID type = 0, int ms = 3000) const {
        Element e;
        wait_for([&] {
            e = u.find(win, name, type);
            return static_cast<bool>(e);
        }, ms);
        return e;
    }
    Element find_now(const std::wstring &name, CONTROLTYPEID type = 0) const { return u.find(win, name, type); }

    void front_() { front(hwnd); }
    void k(WORD vk, std::vector<WORD> mods = {}) { key(hwnd, vk, std::move(mods)); }
    bool focus_is(const std::string &name, int ms = 2000) const {
        return wait_for([&] { return u.focus_name() == name; }, ms);
    }

    Element toolbar() const { return u.find(win, L"Main", UIA_ToolBarControlTypeId); }
    Element button(const std::wstring &name) const { return u.find(toolbar(), name); }

    std::vector<std::string> toolbar_names() const {
        std::vector<std::string> out;
        for (const Element &e : u.children(toolbar())) {
            if (type_of(e) != UIA_SeparatorControlTypeId) {
                out.push_back(uname(e));
            }
        }
        return out;
    }

    // The card is the group that holds the Country box.
    Element card() const {
        const Element country = u.find(win, L"Country", UIA_ComboBoxControlTypeId);
        Element p = country ? u.parent(country) : Element();
        return p;
    }

    // The calendar's days: the descendant of the card with 42 children.
    Element grid() const {
        const Element c = card();
        if (!c) {
            return Element();
        }
        for (const Element &e : u.everything(c)) {
            if (u.children(e).size() >= 35U) {
                return e;
            }
        }
        return Element();
    }

    Element selected_day() const {
        for (const Element &e : u.children(grid())) {
            if (is_selected(e)) {
                return e;
            }
        }
        return Element();
    }

    Element status_bar() const {
        for (const Element &e : u.all(win, UIA_StatusBarControlTypeId)) {
            if (u.find(e, L"Phase 6")) {
                return e;
            }
        }
        return Element();
    }

    std::string count_label() const {
        const auto texts = u.all(status_bar(), UIA_TextControlTypeId);
        return texts.empty() ? std::string() : uname(texts.front());
    }

    // The date and the amount under the Language box.
    std::vector<std::string> language_labels() const {
        std::vector<std::string> out;
        const Element box = u.find(win, L"Language", UIA_ComboBoxControlTypeId);
        for (const Element &e : u.children(u.parent(box))) {
            if (type_of(e) == UIA_TextControlTypeId) {
                out.push_back(uname(e));
            }
        }
        return out;
    }
};

// ---- 1. the accent color ----------------------------------------------------------------

bool day_color(Gallery &g, Rgb &out) {
    const Element day = g.selected_day();
    if (!day) {
        return false;
    }
    return dominant(grab(rect_of(day)), out);
}

bool day_follows(Gallery &g, const Rgb &want, Rgb &seen, int ms) {
    return wait_for([&] { return day_color(g, seen) && same_hue(seen, want); }, ms);
}

void step_accent(Gallery &g) {
    std::puts("---- 1. the Windows accent color, followed while the gallery runs");
    const Element day = g.selected_day();
    if (!check(Verdict{static_cast<bool>(day), fmt("the calendar has a selected day (%s)", uname(day).c_str())})) {
        return;
    }
    struct Want {
        const char *name;
        double r, g, b;
    };
    const Want desktop[] = {{"purple", 0.55, 0.25, 0.85}, {"teal", 0.05, 0.50, 0.55}};
    Rgb seen;
    for (const Want &w : desktop) {
        set_accent(abgr_of(w.r, w.g, w.b));
        const Rgb want = rgb_of(w.r, w.g, w.b);
        check(Verdict{day_follows(g, want, seen, 4000),
              fmt("the accent changes to %s %s: the selected day follows (%s)", w.name, hex(want).c_str(),
                  hex(seen).c_str())});
    }
    // The Accent button: three presets, then the system color (teal) again.
    const Want presets[] = {{"pink", 0.85, 0.20, 0.45},
                            {"green", 0.10, 0.55, 0.35},
                            {"orange", 0.95, 0.55, 0.10},
                            {"the system's teal again", 0.05, 0.50, 0.55}};
    for (const Want &w : presets) {
        const Element accent = g.button(L"Accent");
        if (!accent) {
            check(false, "the Accent button");
            return;
        }
        click(g.hwnd, center_of(accent));
        const Rgb want = rgb_of(w.r, w.g, w.b);
        check(Verdict{day_follows(g, want, seen, 3000),
              fmt("Accent: %s %s (the selected day: %s)", w.name, hex(want).c_str(), hex(seen).c_str())});
    }
    // Back to your own accent, and the gallery follows that too.
    restore_settings();
    DWORD abgr = 0;
    if (read_accent(abgr)) {
        const Rgb mine{static_cast<int>(abgr & 0xFFU), static_cast<int>((abgr >> 8) & 0xFFU),
                       static_cast<int>((abgr >> 16) & 0xFFU)};
        if (hsl_of(mine).s >= 0.3) {
            check(Verdict{day_follows(g, mine, seen, 4000),
                  fmt("your own accent %s is back, and the gallery follows it (%s)", hex(mine).c_str(),
                      hex(seen).c_str())});
        } else {
            note(fmt("your accent %s is a grey: not compared by hue", hex(mine).c_str()));
        }
    }
}

// ---- 2. animations ----------------------------------------------------------------------

std::vector<Shot> film(const RECT &r, int ms) {
    std::vector<Shot> frames;
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        frames.push_back(grab(r));
    }
    return frames;
}

// Frames that look like neither the first nor the last picture. When the two differ only a
// little (a white card on a light window is mostly text), a frame counts as in between once it
// is a quarter of that away from both.
int between(const std::vector<Shot> &frames, const Shot &first, const Shot &last) {
    const double tol = std::min(0.03, differ(first, last) / 4.0);
    int n = 0;
    for (const Shot &f : frames) {
        n += differ(f, first) > tol && differ(f, last) > tol ? 1 : 0;
    }
    return n;
}

// A grab copies what DWM has composed, one whole frame at a time, so a jump
// to the end shows no picture in between: with Animation effects off that
// must be none at all. With them on, any picture in between means the card
// moved through its animation. How many the grabs catch depends on how many
// frames the machine draws in the 220 ms: on a CI runner drawing on the CPU
// (WARP) that has been as few as one.
void expect_motion(bool reduced, int mid, size_t frames, const char *what) {
    if (reduced) {
        check(mid == 0, fmt("%s at once: %d of %zu grabs in between", what, mid, frames));
    } else {
        check(mid >= 1, fmt("%s smoothly: %d of %zu grabs in between", what, mid, frames));
    }
}

void step_animations(Gallery &g, bool reduced) {
    std::printf("---- 2. %s\n", reduced ? "Animation effects off: everything jumps to the end" : "animations");
    std::fflush(stdout);
    g.front_();
    const Element card = g.card();
    if (!check(Verdict{static_cast<bool>(card), fmt("the Shipping card is shown (%s)", uname(card).c_str())})) {
        return;
    }
    const RECT rect = rect_of(card);
    const Shot shown = grab(rect);
    const Element animate = g.button(L"Animate");
    if (!check(static_cast<bool>(animate), "the Animate button")) {
        return;
    }
    const POINT at = center_of(animate);
    move_to(g.hwnd, at);
    Sleep(200);
    press(at);
    std::vector<Shot> frames = film(rect, 700);
    const Shot gone = grab(rect);
    int mid = between(frames, shown, gone);
    check(wait_for([&] { return !g.card(); }, 2000), "Animate: the card is gone for Narrator too");
    check(Verdict{differ(shown, gone) > 0.03, fmt("and from the screen (%.0f%% of it changed)", 100.0 * differ(shown, gone))});
    expect_motion(reduced, mid, frames.size(), "it slides and fades out");
    move_to(g.hwnd, at);
    press(at);
    frames = film(rect, 700);
    const Shot back = grab(rect);
    mid = between(frames, gone, back);
    check(wait_for([&] { return static_cast<bool>(g.card()); }, 2000), "Animate again: the card is back");
    check(Verdict{differ(back, shown) < 0.03, fmt("and looks as before (%.1f%% differs)", 100.0 * differ(back, shown))});
    expect_motion(reduced, mid, frames.size(), "it comes back");
    // Details.
    const Element details = g.find(L"Details", UIA_ButtonControlTypeId);
    if (!check(static_cast<bool>(details) && expand_state(details) == 0, "Details reads collapsed")) {
        return;
    }
    RECT area = rect_of(details);
    area.bottom = area.top + 150 * (area.bottom - area.top) / 32;
    const Shot closed = grab(area);
    const POINT dat = center_of(details);
    move_to(g.hwnd, dat);
    Sleep(200);
    press(dat);
    frames = film(area, 600);
    const Shot opened = grab(area);
    mid = between(frames, closed, opened);
    check(wait_for([&] { return expand_state(g.find_now(L"Details", UIA_ButtonControlTypeId)) == 1; }, 2000),
          "Details reads expanded");
    check(static_cast<bool>(g.find(L"Gift wrap", 0, 2000)), "its Gift wrap box is shown");
    expect_motion(reduced, mid, frames.size(), "Details opens");
    press(dat);
    check(wait_for([&] { return expand_state(g.find_now(L"Details", UIA_ButtonControlTypeId)) == 0; }, 2000),
          "and closes again");
    Sleep(600);
}

void step_motion(Gallery &g) {
    set_animations(true);
    Sleep(400);
    note("Animation effects: on");
    step_animations(g, false);
    set_animations(false);
    Sleep(400);
    note("Animation effects: off");
    step_animations(g, true);
    restore_settings();
}

// ---- 3. languages ----------------------------------------------------------------------

struct Language {
    const char *code;
    const char *name;
    const char *toolbar[6];
    const char *card;
    const char *counts[4]; // 5,000, 10, 3 and 1 rows
    const char *money;
    const char *months[12];
    const char *weekdays[7]; // Monday first
    const char *first_weekday;
};

const char *const kFilters[4] = {"", "file_000", "3307", "file_0001."};

const Language kLanguages[] = {
    {"de", "Deutsch", {"Animieren", "Akzent", "Größerer Text", "Benachrichtigen", "Drucken", "Inspektor"}, "Versand",
     {"5.000 Dateien", "10 Dateien", "3 Dateien", "1 Datei"}, "1.234.567,89\u00a0€",
     {"Januar", "Februar", "März", "April", "Mai", "Juni", "Juli", "August", "September", "Oktober", "November",
      "Dezember"},
     {"Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag", "Samstag", "Sonntag"}, "Montag"},
    {"fr", "Français", {"Animer", "Accent", "Texte plus grand", "Notifier", "Imprimer", "Inspecteur"}, "Livraison",
     {"5\u202f000 fichiers", "10 fichiers", "3 fichiers", "1 fichier"}, "1\u202f234\u202f567,89\u00a0€",
     {"janvier", "février", "mars", "avril", "mai", "juin", "juillet", "août", "septembre", "octobre", "novembre",
      "décembre"},
     {"lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi", "dimanche"}, "lundi"},
    {"ru", "Русский", {"Анимация", "Акцент", "Крупнее", "Уведомить", "Печать", "Инспектор"}, "Доставка",
     {"5\u00a0000 файлов", "10 файлов", "3 файла", "1 файл"}, "1\u00a0234\u00a0567,89\u00a0€",
     {"января", "февраля", "марта", "апреля", "мая", "июня", "июля", "августа", "сентября", "октября", "ноября",
      "декабря"},
     {"понедельник", "вторник", "среда", "четверг", "пятница", "суббота", "воскресенье"}, "понедельник"},
    {"uz", "O'zbek", {"Animatsiya", "Urg'u", "Kattaroq matn", "Xabar berish", "Chop etish", "Inspektor"}, "Yetkazish",
     {"5\u00a0000 fayl", "10 fayl", "3 fayl", "1 fayl"}, "1\u00a0234\u00a0567,89\u00a0€",
     {"yanvar", "fevral", "mart", "aprel", "may", "iyun", "iyul", "avgust", "sentabr", "oktabr", "noyabr", "dekabr"},
     {"dushanba", "seshanba", "chorshanba", "payshanba", "juma", "shanba", "yakshanba"}, "dushanba"},
    {"en", "English", {"Animate", "Accent", "Bigger text", "Notify", "Print", "Inspector"}, "Shipping",
     {"5,000 files", "10 files", "3 files", "1 file"}, "€1,234,567.89",
     {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November",
      "December"},
     {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"}, "Sunday"},
};

std::string lower_ascii(std::string s) {
    for (char &c : s) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return s;
}

bool contains(const std::string &s, const std::string &part) { return s.find(part) != std::string::npos; }

// Today, as the calendar shows it (local time).
std::tm today() {
    const std::time_t now = std::time(nullptr);
    std::tm t{};
    localtime_s(&t, &now);
    return t;
}

bool pick_language(Gallery &g, const char *name) {
    const Element box = g.find(L"Language", UIA_ComboBoxControlTypeId);
    if (!box) {
        return false;
    }
    click(g.hwnd, center_of(box));
    Element item;
    const std::wstring wname = widen(name);
    const bool listed = wait_for([&] {
        for (CONTROLTYPEID t : {UIA_ListItemControlTypeId, UIA_MenuItemControlTypeId}) {
            item = g.u.find(g.win, wname, t);
            if (item) {
                return true;
            }
        }
        return false;
    }, 2000);
    if (!listed) {
        g.k(VK_ESCAPE);
        return false;
    }
    click(g.hwnd, center_of(item));
    return wait_for([&] { return value_of(g.find_now(L"Language", UIA_ComboBoxControlTypeId)) == wname ||
                                 name_of(g.find_now(L"Language", UIA_ComboBoxControlTypeId)) == wname; },
                    2000);
}

void type_filter(Gallery &g, const char *text) {
    const Element search = g.find(L"Filter files", UIA_EditControlTypeId);
    if (!search) {
        return;
    }
    click(g.hwnd, center_of(search));
    g.k('A', kCtrl);
    g.k(VK_BACK);
    type(g.hwnd, text);
    Sleep(100);
}

void step_languages(Gallery &g) {
    std::puts("---- 3. languages: labels, plurals, date, currency, first weekday");
    const std::tm t = today();
    const int wd = (t.tm_wday + 6) % 7; // Monday first
    for (const Language &l : kLanguages) {
        g.front_();
        if (!check(Verdict{pick_language(g, l.name), fmt("%s chosen in the Language box", l.name)})) {
            continue;
        }
        const std::vector<std::string> want(l.toolbar, l.toolbar + 6);
        std::vector<std::string> names;
        check(Verdict{wait_for([&] {
            names = g.toolbar_names();
            return names == want;
        }, 2000),
              fmt("%s: the toolbar reads %s", l.code, [&] {
                  std::string s;
                  for (const auto &n : names) {
                      s += (s.empty() ? "" : " | ") + n;
                  }
                  return s;
              }().c_str())});
        // The language Narrator picks its voice from, inherited from the window.
        const LCID want_lcid = LocaleNameToLCID(widen(l.code).c_str(), LOCALE_ALLOW_NEUTRAL_NAMES);
        for (const Element &e : {g.win, g.card()}) {
            const long lcid = culture_of(e);
            check(Verdict{want_lcid != 0 && lcid == static_cast<long>(want_lcid),
                  fmt("%s: \"%s\" says it is in it (culture 0x%04lX)", l.code, uname(e).c_str(), lcid)});
        }
        check(Verdict{uname(g.card()) == l.card, fmt("%s: the card is \"%s\"", l.code, uname(g.card()).c_str())});
        const auto labels = g.language_labels();
        const std::string date = labels.empty() ? std::string() : labels[0];
        check(Verdict{contains(date, l.months[t.tm_mon]) && contains(lower_ascii(date), lower_ascii(l.weekdays[wd])) &&
                  contains(date, std::to_string(t.tm_year + 1900)) && contains(date, std::to_string(t.tm_mday)),
              fmt("%s: the date \"%s\" (%s, %s)", l.code, date.c_str(), l.weekdays[wd], l.months[t.tm_mon])});
        const std::string money = labels.size() > 1 ? labels[1] : std::string();
        check(money == l.money, fmt("%s: the amount \"%s\" (want \"%s\")", l.code, money.c_str(), l.money));
        // The second week is all in the month: its first day is the first weekday.
        const auto days = g.u.children(g.grid());
        const std::string first = days.size() > 7 ? uname(days[7]) : std::string();
        check(Verdict{lower_ascii(first).rfind(lower_ascii(l.first_weekday), 0) == 0,
              fmt("%s: the calendar's weeks start on %s (\"%s\")", l.code, l.first_weekday, first.c_str())});
        for (int i = 0; i < 4; ++i) {
            if (i > 0 || l.code != kLanguages[0].code) {
                type_filter(g, kFilters[i]);
            }
            std::string got;
            check(Verdict{wait_for([&] {
                got = g.count_label();
                return got == l.counts[i];
            }, 2000),
                  fmt("%s: filter \"%s\": \"%s\" (want \"%s\")", l.code, kFilters[i], got.c_str(), l.counts[i])});
        }
        type_filter(g, "");
    }
    check(wait_for([&] { return g.count_label() == "5,000 files"; }, 2000), "back in English with all 5,000 rows");
}

// ---- 4. printing -----------------------------------------------------------------------

size_t pdf_pages(const std::string &pdf) {
    // "/Type /Page" (also "/Type/Page"), not "/Type /Pages".
    size_t n = 0;
    for (size_t i = pdf.find("/Type"); i != std::string::npos; i = pdf.find("/Type", i + 5)) {
        size_t j = i + 5;
        while (j < pdf.size() && (pdf[j] == ' ' || pdf[j] == '\r' || pdf[j] == '\n')) {
            ++j;
        }
        if (pdf.compare(j, 5, "/Page") == 0 && (j + 5 >= pdf.size() || !std::isalnum(static_cast<unsigned char>(pdf[j + 5])))) {
            ++n;
        }
    }
    return n;
}

// The first page's MediaBox [x0 y0 x1 y1]: width / height.
double pdf_aspect(const std::string &pdf) {
    const size_t i = pdf.find("/MediaBox");
    if (i == std::string::npos) {
        return 0.0;
    }
    const size_t open = pdf.find('[', i);
    if (open == std::string::npos) {
        return 0.0;
    }
    double v[4] = {};
    const char *at = pdf.c_str() + open + 1;
    for (double &x : v) {
        char *end = nullptr;
        x = std::strtod(at, &end);
        if (end == at) {
            return 0.0;
        }
        at = end;
    }
    if (v[3] == v[1]) {
        return 0.0;
    }
    return (v[2] - v[0]) / (v[3] - v[1]);
}

// Light-blue row bars (2 px or more) and the dark-blue banner down a column.
std::pair<int, int> bands(const Shot &s, int x) {
    int dark = 0;
    int light = 0;
    int run = 0;
    int kind = 0;
    auto flush = [&] {
        if (run >= 2) {
            dark += kind == 1 ? 1 : 0;
            light += kind == 2 ? 1 : 0;
        }
    };
    for (int y = 0; y < s.h; ++y) {
        const Rgb p = s.at(x, y);
        const int k = close_to(p, Rgb{38, 89, 191}, 30) ? 1 : close_to(p, Rgb{217, 224, 242}, 20) ? 2 : 0;
        if (k == kind) {
            ++run;
        } else {
            flush();
            kind = k;
            run = 1;
        }
    }
    flush();
    return {dark, light};
}

int banner_column(const Shot &s) {
    for (int y = 0; y < s.h / 4; ++y) {
        for (int x = 0; x < s.w; ++x) {
            if (close_to(s.at(x, y), Rgb{38, 89, 191}, 30)) {
                return std::min(s.w - 1, x + 2);
            }
        }
    }
    return s.w / 8;
}

std::string page_label(Uia &u, const Element &preview) {
    for (const Element &e : u.all(preview, UIA_TextControlTypeId)) {
        const std::string n = uname(e);
        if (n.rfind("Page ", 0) == 0) {
            return n;
        }
    }
    return {};
}

void step_print(Gallery &g) {
    std::puts("---- 4. printing: preview, the Windows print dialog, Microsoft Print to PDF");
    g.front_();
    g.k('P', kCtrl);
    HWND preview_hwnd = nullptr;
    if (!check(wait_for([&] {
            preview_hwnd = window_titled(g.s.pi.dwProcessId, L"Print preview");
            return preview_hwnd != nullptr;
        }, 5000),
               "Ctrl+P opens the print preview")) {
        return;
    }
    front(preview_hwnd);
    const Element preview = g.u.of(preview_hwnd);
    std::string page;
    check(Verdict{wait_for([&] {
        page = page_label(g.u, preview);
        return page == "Page 1 of 20";
    }, 3000),
          fmt("it shows \"%s\" (5,000 rows, 40 a page, 20 at most)", page.c_str())});
    for (const char *want : {"Page 2 of 20", "Page 3 of 20"}) {
        key(preview_hwnd, VK_NEXT);
        check(Verdict{wait_for([&] {
            page = page_label(g.u, preview);
            return page == want;
        }, 2000),
              fmt("Page Down: %s", page.c_str())});
    }
    key(preview_hwnd, VK_PRIOR);
    key(preview_hwnd, VK_PRIOR);
    check(wait_for([&] { return page_label(g.u, preview) == "Page 1 of 20"; }, 2000), "Page Up twice: page 1");
    // At the size it opens, every toolbar control is inside the window, where
    // the mouse can reach it (long printer names wrap the row).
    {
        RECT client{};
        GetClientRect(preview_hwnd, &client);
        POINT origin{0, 0};
        ClientToScreen(preview_hwnd, &origin);
        const RECT inside{origin.x, origin.y, origin.x + client.right, origin.y + client.bottom};
        std::string out;
        for (const wchar_t *name : {L"Printer", L"Copies", L"Orientation", L"First page", L"Last page", L"Zoom out",
                                    L"Zoom in", L"System dialog\u2026", L"Print", L"Close"}) {
            const Element e = g.u.find(preview, name);
            const RECT r = e ? rect_of(e) : RECT{};
            if (!e || r.left < inside.left || r.right > inside.right || r.top < inside.top || r.bottom > inside.bottom ||
                r.right <= r.left) {
                char one[160];
                std::snprintf(one, sizeof(one), "%s%ls", out.empty() ? "" : ", ", name);
                out += one;
            }
        }
        check(Verdict{out.empty(), fmt("every preview toolbar control is inside the window%s%s",
                                         out.empty() ? "" : "; outside: ", out.c_str())});
    }
    // As tall as the screen allows (it opens 960x760), so the whole page is
    // on screen to compare with the PDF; zoomed out only if it still does
    // not fit.
    MONITORINFO pm{};
    pm.cbSize = sizeof(pm);
    GetMonitorInfoW(MonitorFromWindow(preview_hwnd, MONITOR_DEFAULTTONEAREST), &pm);
    RECT win{};
    GetWindowRect(preview_hwnd, &win);
    SetWindowPos(preview_hwnd, HWND_TOP, win.left, pm.rcWork.top, static_cast<int>(width(win)),
                 static_cast<int>(height(pm.rcWork)), 0);
    Sleep(500);
    GetWindowRect(preview_hwnd, &win);
    Element image;
    for (int i = 0; i < 5; ++i) {
        const auto images = g.u.all(preview, UIA_ImageControlTypeId);
        image = images.empty() ? Element() : images.front();
        if (!image || rect_of(image).bottom <= win.bottom - 40) {
            break;
        }
        key(preview_hwnd, VK_OEM_MINUS, kCtrl);
        Sleep(300);
    }
    Sleep(300);
    const RECT image_rect = rect_of(image);
    const Shot page1 = image ? grab(image_rect) : Shot();
    std::pair<int, int> screen_bands{0, 0};
    if (page1.h < 600) {
        note(fmt("the page is only %d px tall on this screen: its 40 rows are too thin to count", page1.h));
    } else {
        screen_bands = bands(page1, banner_column(page1));
        check(Verdict{screen_bands == std::make_pair(1, 40),
              fmt("the preview's page 1 on screen: the banner and 40 rows (%d, %d)", screen_bands.first,
                  screen_bands.second)});
    }
    // The Windows print dialog, through the System dialog… button (Left of
    // Print in the preview's toolbar, where the focus starts).
    check(Verdict{wait_for([&] { return g.u.focus_name() == "Print"; }, 2000),
          fmt("focus starts on Print (%s)", g.u.focus_name().c_str())});
    key(preview_hwnd, VK_LEFT);
    if (!check(Verdict{wait_for([&] { return g.u.focus_name() == "System dialog\xE2\x80\xA6"; }, 2000),
               fmt("Left: System dialog\xE2\x80\xA6 (%s)", g.u.focus_name().c_str())})) {
        key(preview_hwnd, VK_ESCAPE);
        return;
    }
    key(preview_hwnd, VK_RETURN);
    HWND dialog = nullptr;
    if (!check(wait_for([&] {
            TopWindows t;
            t.pid = g.s.pi.dwProcessId;
            EnumWindows(collect_windows, reinterpret_cast<LPARAM>(&t));
            for (const auto &[h, title] : t.found) {
                wchar_t cls[64] = {};
                GetClassNameW(h, cls, 64);
                if (std::wcscmp(cls, L"#32770") == 0 && title == L"Print") {
                    dialog = h;
                    return true;
                }
            }
            return false;
        }, 8000),
               "Enter: the Windows print dialog opens")) {
        front(preview_hwnd);
        key(preview_hwnd, VK_ESCAPE);
        return;
    }
    const Element dlg = g.u.of(dialog);
    const Element pdf_printer = g.u.find(dlg, L"Microsoft Print to PDF", UIA_ListItemControlTypeId);
    const Element cancel = g.u.find(dlg, L"Cancel", UIA_ButtonControlTypeId);
    if (!pdf_printer) {
        note("\"Microsoft Print to PDF\" is not installed here (Windows Features > Microsoft Print to PDF): the "
             "PDF part of this step is skipped");
        invoke(cancel);
        wait_for([&] { return IsWindow(dialog) == FALSE; }, 3000);
        front(preview_hwnd);
        key(preview_hwnd, VK_ESCAPE);
        return;
    }
    auto sel = pattern<IUIAutomationSelectionItemPattern>(pdf_printer, UIA_SelectionItemPatternId);
    if (sel) {
        sel->Select();
    }
    // Never print to anything else: Print is pressed only with it selected.
    if (!check(wait_for([&] { return is_selected(pdf_printer); }, 2000), "Microsoft Print to PDF is selected")) {
        invoke(cancel);
        return;
    }
    Element print_button;
    for (const Element &b : g.u.all(dlg, UIA_ButtonControlTypeId)) {
        if (name_of(b) == L"Print") {
            print_button = b;
        }
    }
    const std::wstring out = temp_dir() + L"miyov-features-" + std::to_wstring(GetCurrentProcessId()) + L".pdf";
    DeleteFileW(out.c_str());
    if (!check(static_cast<bool>(print_button) && is_selected(pdf_printer) && invoke(print_button),
               "Print in the dialog")) {
        invoke(cancel);
        return;
    }
    // The printer's own Save dialog (any process: the driver may host it).
    HWND save = nullptr;
    check(wait_for([&] {
        save = window_titled(0, L"Save Print Output As");
        return save != nullptr;
    }, 20000),
          "Microsoft Print to PDF asks where to save");
    if (save == nullptr) {
        return;
    }
    const Element sd = g.u.of(save);
    Element name_box;
    for (const Element &e : g.u.all(sd, UIA_EditControlTypeId)) {
        if (name_of(e).find(L"File name") != std::wstring::npos) {
            name_box = e;
        }
    }
    auto value = pattern<IUIAutomationValuePattern>(name_box, UIA_ValuePatternId);
    BSTR path = SysAllocString(out.c_str());
    const bool named = value && SUCCEEDED(value->SetValue(path));
    SysFreeString(path);
    Element save_button;
    for (const Element &b : g.u.all(sd, UIA_ButtonControlTypeId)) {
        if (name_of(b) == L"Save") {
            save_button = b;
        }
    }
    check(named && invoke(save_button), "the file name is set and Save pressed");
    std::string pdf;
    size_t last = 0;
    const bool written = wait_for([&] {
        if (!read_file(out, pdf) || pdf.size() < 100 || pdf.find("%%EOF") == std::string::npos) {
            return false;
        }
        const bool stable = pdf.size() == last;
        last = pdf.size();
        return stable;
    }, 60000);
    check(written, fmt("the PDF is written (%zu bytes)", pdf.size()));
    check(wait_for([&] { return window_titled(g.s.pi.dwProcessId, L"Print preview") == nullptr; }, 5000),
          "the preview closes once it printed");
    if (written) {
        check(pdf.compare(0, 5, "%PDF-") == 0, "it is a PDF");
        check(Verdict{pdf_pages(pdf) == 20U, fmt("with the preview's 20 pages (%zu)", pdf_pages(pdf))});
        const double aspect = pdf_aspect(pdf);
        const double preview_aspect =
            height(image_rect) > 0 ? static_cast<double>(width(image_rect)) / static_cast<double>(height(image_rect)) : 0.0;
        check(Verdict{aspect > 0.0 && std::fabs(aspect - preview_aspect) < 0.02,
              fmt("in the preview's page shape (PDF %.3f, preview %.3f)", aspect, preview_aspect)});
    }
    DeleteFileW(out.c_str());
}

// ---- 5. the inspector ------------------------------------------------------------------

std::string props_text(Uia &u, const Element &inspector) {
    for (const Element &e : u.all(inspector, UIA_TextControlTypeId)) {
        const std::string n = uname(e);
        if (contains(n, "Bounds:")) {
            return n;
        }
    }
    return {};
}

// The accent outline just outside the widget's top edge, where the gallery
// is not covered by another window.
double outline_share(HWND gallery, const Element &node, const Rgb &accent) {
    const RECT r = rect_of(node);
    double best = 0.0;
    for (long y = r.top - 3; y <= r.top + 1; ++y) {
        const RECT row{r.left + 4, y, r.right - 4, y + 1};
        const Shot s = grab(row);
        int n = 0;
        int hits = 0;
        for (int x = 0; x < s.w; x += 2) {
            const POINT p{row.left + x, y};
            if (GetAncestor(WindowFromPoint(p), GA_ROOT) != gallery) {
                continue;
            }
            ++n;
            hits += close_to(s.at(x, 0), accent, 40) ? 1 : 0;
        }
        if (n > 20) {
            best = std::max(best, static_cast<double>(hits) / n);
        }
    }
    return best;
}

void step_inspector(Gallery &g) {
    std::puts("---- 5. the inspector");
    g.front_();
    g.k('I', kCtrlShift);
    HWND ih = nullptr;
    if (!check(wait_for([&] {
            ih = window_titled(g.s.pi.dwProcessId, L"Inspector");
            return ih != nullptr;
        }, 5000),
               "Ctrl+Shift+I opens the inspector")) {
        return;
    }
    // Out of the way of the toolbar and the Country box, as a person would.
    RECT gr{};
    GetWindowRect(g.hwnd, &gr);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    const long iw = std::min<long>(560, width(mi.rcWork) / 3);
    const long ihh = std::min<long>(480, height(mi.rcWork) / 2);
    SetWindowPos(ih, HWND_TOP, mi.rcWork.right - iw, mi.rcWork.bottom - ihh, static_cast<int>(iw),
                 static_cast<int>(ihh), SWP_NOACTIVATE);
    Sleep(400);
    const Element inspector = g.u.of(ih);
    const Element tree = g.u.find(inspector, L"Widget tree", UIA_TreeControlTypeId);
    if (!check(static_cast<bool>(tree), "with its widget tree")) {
        return;
    }
    Element row;
    check(Verdict{wait_for([&] {
        for (const Element &e : g.u.all(tree, UIA_TreeItemControlTypeId)) {
            if (name_of(e).rfind(L"Toolbar", 0) == 0) {
                row = e;
                return true;
            }
        }
        return false;
    }, 3000),
          fmt("the tree lists the Toolbar (%s)", uname(row).c_str())});
    if (!row) {
        return;
    }
    front(ih);
    click(ih, center_of(row));
    std::string text;
    check(Verdict{wait_for([&] {
        text = props_text(g.u, inspector);
        return text.rfind("Toolbar", 0) == 0;
    }, 3000),
          fmt("selecting it shows its properties (%s)", text.substr(0, std::min<size_t>(text.size(), 60)).c_str())});
    check(contains(text, "Accessibility: toolbar"), "with its role (toolbar)");
    const size_t at = text.find("accent #");
    Rgb accent;
    const bool has_accent = at != std::string::npos && text.size() >= at + 14;
    if (check(has_accent, "and the theme's accent")) {
        const unsigned long v = std::strtoul(text.substr(at + 8, 6).c_str(), nullptr, 16);
        accent = Rgb{static_cast<int>((v >> 16) & 0xFFU), static_cast<int>((v >> 8) & 0xFFU), static_cast<int>(v & 0xFFU)};
        double share = 0.0;
        check(Verdict{wait_for([&] {
            share = outline_share(g.hwnd, g.toolbar(), accent);
            return share >= 0.6;
        }, 3000),
              fmt("the gallery outlines the toolbar in that accent %s (%.0f%% of its top edge)", hex(accent).c_str(),
                  100.0 * share)});
    }
    // Pick: the next click in the gallery selects what it lands on.
    const Element pick = g.u.find(inspector, L"Pick", UIA_ButtonControlTypeId);
    const Element country = g.find(L"Country", UIA_ComboBoxControlTypeId);
    if (check(pick && country, "Pick, then a click on the Country box")) {
        click(ih, center_of(pick));
        click(g.hwnd, center_of(country));
        check(Verdict{wait_for([&] {
            text = props_text(g.u, inspector);
            return text.rfind("ComboBox", 0) == 0 || text.rfind("TextInput", 0) == 0;
        }, 3000),
              fmt("the properties show it (%s)", text.substr(0, text.find('\n')).c_str())});
    }
    g.front_();
    g.k('I', kCtrlShift);
    check(wait_for([&] { return window_titled(g.s.pi.dwProcessId, L"Inspector") == nullptr; }, 3000),
          "Ctrl+Shift+I in the gallery closes it");
    if (has_accent) {
        check(wait_for([&] { return outline_share(g.hwnd, g.toolbar(), accent) < 0.3; }, 2000), "and the outline is gone");
    }
}

// ---- 6. what Narrator reads ---------------------------------------------------------------

bool tab_to(Gallery &g, const std::function<bool()> &pred, int tries = 40) {
    std::string seen;
    for (int i = 0; i < tries; ++i) {
        if (wait_for(pred, 150)) {
            return true;
        }
        seen += (seen.empty() ? "" : " > ") + g.u.focus_name();
        g.k(VK_TAB);
    }
    if (wait_for(pred, 500)) {
        return true;
    }
    note("focus went through: " + seen);
    return false;
}

std::string date_label(const std::tm &t) {
    static const char *const kDays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char *const kMonths[] = {"January", "February", "March",     "April",   "May",      "June",
                                          "July",    "August",   "September", "October", "November", "December"};
    return fmt("%s, %s %d, %d", kDays[t.tm_wday], kMonths[t.tm_mon], t.tm_mday, t.tm_year + 1900);
}

// The date named like "Tuesday, December 22, 2026", moved by `days`.
std::string shifted(const std::string &label, int days) {
    static const char *const kMonths[] = {"January", "February", "March",     "April",   "May",      "June",
                                          "July",    "August",   "September", "October", "November", "December"};
    const size_t comma = label.find(", ");
    if (comma == std::string::npos) {
        return {};
    }
    // "December 22, 2026"
    const std::string rest = label.substr(comma + 2);
    const size_t space = rest.find(' ');
    if (space == std::string::npos) {
        return {};
    }
    const std::string month = rest.substr(0, space);
    char *end = nullptr;
    const long day = std::strtol(rest.c_str() + space + 1, &end, 10);
    if (end == nullptr || *end != ',') {
        return {};
    }
    const long year = std::strtol(end + 1, nullptr, 10);
    std::tm t{};
    for (int m = 0; m < 12; ++m) {
        if (month == kMonths[m]) {
            t.tm_mon = m;
        }
    }
    t.tm_mday = static_cast<int>(day) + days;
    t.tm_year = static_cast<int>(year) - 1900;
    t.tm_hour = 12;
    std::mktime(&t);
    return date_label(t);
}

void step_reader(Gallery &g, EventLog *log) {
    std::puts("---- 6. what Narrator reads");
    g.front_();
    const Element animate = g.button(L"Animate");
    if (!animate) {
        check(false, "the Animate button");
        return;
    }
    click(g.hwnd, center_of(animate)); // the card goes, and comes back on Enter
    g.k(VK_RETURN);
    wait_for([&] { return static_cast<bool>(g.card()); }, 2000);
    Sleep(600);
    check(Verdict{g.focus_is("Animate"), fmt("focus on Animate in the toolbar (%s)", g.u.focus_name().c_str())});
    struct Move {
        WORD vk;
        const char *want;
    };
    const Move moves[] = {{VK_RIGHT, "Accent"}, {VK_RIGHT, "Bigger text"},
                          {VK_RIGHT, "Notify"}, {VK_RIGHT, "Print"},
                          {VK_LEFT, "Notify"},  {VK_END, "Inspector"},
                          {VK_HOME, "Animate"}};
    for (const auto &[vk, want] : moves) {
        g.k(vk);
        check(Verdict{g.focus_is(want), fmt("%s: %s", vk == VK_RIGHT ? "Right" : vk == VK_LEFT ? "Left" : vk == VK_END ? "End" : "Home",
                                    g.u.focus_name().c_str())});
    }
    g.k(VK_TAB);
    check(Verdict{wait_for([&] {
        const std::string f = g.u.focus_name();
        return f != "Animate" && f != "Accent" && f != "Bigger text" && f != "Notify" && f != "Print" &&
               f != "Inspector";
    }, 2000),
          fmt("Tab leaves the toolbar in one step (%s)", g.u.focus_name().c_str())});
    // Country.
    check(tab_to(g, [&] { return g.u.focus_name() == "Country"; }), "Tab reaches the Country box");
    g.k(VK_DOWN, kAlt);
    check(wait_for([&] { return expand_state(g.find_now(L"Country", UIA_ComboBoxControlTypeId)) == 1; }, 2000),
          "Alt+Down: Country reads expanded");
    size_t listed = 0;
    check(Verdict{wait_for([&] {
        listed = g.u.all(g.win, UIA_ListItemControlTypeId).size();
        return listed >= 6U;
    }, 2000),
          fmt("and lists %zu countries", listed)});
    g.k(VK_DOWN);
    check(Verdict{wait_for([&] {
        const Element u = g.u.find(g.win, L"Uzbekistan", UIA_ListItemControlTypeId);
        return g.u.focus_name() == "Uzbekistan" || is_selected(u);
    }, 2000),
          fmt("Down: Uzbekistan (%s)", g.u.focus_name().c_str())});
    g.k(VK_ESCAPE);
    check(wait_for([&] { return expand_state(g.find_now(L"Country", UIA_ComboBoxControlTypeId)) == 0; }, 2000),
          "Escape closes it");
    // The calendar.
    check(Verdict{tab_to(g, [&] { return contains(g.u.focus_name(), ", 20"); }),
          fmt("Tab reaches the calendar: \"%s\"", g.u.focus_name().c_str())});
    const std::string start = g.u.focus_name();
    check(Verdict{start == uname(g.selected_day()), fmt("on the selected day, read with its date (\"%s\")", start.c_str())});
    struct Step {
        WORD vk;
        int delta;
    };
    const Step steps[] = {{VK_RIGHT, 1}, {VK_DOWN, 8}, {VK_LEFT, 7}, {VK_UP, 0}};
    for (const auto &[vk, delta] : steps) {
        g.k(vk);
        const std::string want = shifted(start, delta);
        check(Verdict{g.focus_is(want), fmt("%s: \"%s\"",
                                    vk == VK_RIGHT ? "Right" : vk == VK_DOWN ? "Down" : vk == VK_LEFT ? "Left" : "Up",
                                    g.u.focus_name().c_str())});
    }
    // Details.
    check(tab_to(g, [&] { return g.u.focus_name() == "Details"; }), "Tab reaches Details");
    g.k(VK_SPACE);
    check(wait_for([&] { return expand_state(g.u.focused()) == 1; }, 2000), "Space: Details reads expanded");
    g.k(VK_SPACE);
    check(wait_for([&] { return expand_state(g.u.focused()) == 0; }, 2000), "Space again: collapsed");
    // Notify: the toast, through a live region.
    if (log != nullptr) {
        log->clear();
    }
    const Element notify = g.button(L"Notify");
    if (notify) {
        click(g.hwnd, center_of(notify));
    }
    Element toast;
    check(Verdict{wait_for([&] {
        for (const Element &e : g.u.everything(g.win)) {
            if (contains(uname(e), "Saved") && !g.u.find(e, L"Phase 6") && type_of(e) != UIA_TextControlTypeId) {
                toast = e;
                return true;
            }
        }
        return false;
    }, 3000),
          fmt("Notify: a toast \"%s\"", uname(toast).c_str())});
    const int live = int_property(toast, UIA_LiveSettingPropertyId);
    check(live == 1 || live == 2, fmt("it is a live region (%s)", live == 1 ? "polite" : live == 2 ? "assertive" : "off"));
    if (log != nullptr) {
        check(wait_for([&] {
            for (const auto &[id, name] : log->seen()) {
                if (id == UIA_LiveRegionChangedEventId && name.find(L"Saved") != std::wstring::npos) {
                    return true;
                }
            }
            return false;
        }, 3000),
              "and raises the live region event Narrator reads it from");
    }
    const Element bar = g.status_bar();
    check(Verdict{contains(uname(bar), "Saved"), fmt("the status bar reads \"%s\"", uname(bar).c_str())});
    g.k(VK_F6);
    g.k(VK_ESCAPE);
    check(wait_for([&] {
        for (const Element &e : g.u.everything(g.win)) {
            if (contains(uname(e), "Saved") && !g.u.find(e, L"Phase 6") && type_of(e) != UIA_TextControlTypeId) {
                return false;
            }
        }
        return true;
    }, 6000),
          "F6 then Escape dismisses the toast");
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

void step_idle(Gallery &g) {
    double release = 10.0;
    char value[32] = {};
    if (GetEnvironmentVariableA("MIYOV_GPU_IDLE_RELEASE_SECONDS", value, sizeof(value)) > 0) {
        release = std::strtod(value, nullptr);
    }
    const double settle = std::max(2.0, release + 1.5);
    std::printf("---- idle after all of it, with the UI Automation client connected (settle %.1f s, measure 10 s)\n",
                settle);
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
        wakeups += n - (before != s0.end() ? before->second : 0U);
    }
    const double cpu = (c1 - c0) / secs * 100.0;
    check(cpu <= 0.5, fmt("idle CPU %.2f%% over %.0f s", cpu, secs));
    check(Verdict{!s1.empty() && static_cast<double>(wakeups) / secs <= 1.0,
          fmt("idle wakeups %.2f/s across %zu threads (budget 1/s)", static_cast<double>(wakeups) / secs, s1.size())});
    // After every feature was used: budget.load.app_features_gallery's 30 MB.
    const double mb = private_mb(proc);
    check(mb > 0.0 && mb < 30.0, fmt("private working set %.1f MB after using everything (budget 30 MB)", mb));
}

// ---- 7. Python hot reload --------------------------------------------------------------

const char *const kUi = "import miyov\n\ndef build(root):\n    root.add(miyov.Kind.LABEL, \"%s\")\n"
                        "    root.add(miyov.Kind.BUTTON, \"Click me\")\n";
const char *const kBroken = "import miyov\n\ndef build(root)\n    root.add(miyov.Kind.LABEL, \"never shown\")\n";

// What an editor does on save: a new file moved over the old one.
bool save_file(const std::wstring &path, const std::string &text) {
    const std::wstring tmp = path + L".tmp";
    return write_file(tmp, text) && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE;
}

std::vector<std::string> labels_of(Uia &u, const Element &win) {
    std::vector<std::string> out;
    for (const Element &e : u.all(win, UIA_TextControlTypeId)) {
        out.push_back(uname(e));
    }
    return out;
}

bool has(const std::vector<std::string> &v, const std::string &s) { return std::find(v.begin(), v.end(), s) != v.end(); }

std::string joined(const std::vector<std::string> &v) {
    std::string s;
    for (const auto &x : v) {
        s += (s.empty() ? "" : ", ") + x;
    }
    return s;
}

int hot_reload(const char *python, const char *pythonpath) {
    std::puts("---- 7. Python hot reload: python -m miyov.reload ui.py on a real window");
    const std::wstring folder = temp_dir() + L"miyov-reload-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(folder.c_str(), nullptr);
    const std::wstring ui = folder + L"\\ui.py";
    const std::wstring err = folder + L"\\stderr.txt";
    save_file(ui, fmt(kUi, "Hello"));
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    const HANDLE err_file = CreateFileW(err.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                                        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    SetEnvironmentVariableW(L"PYTHONPATH", widen(pythonpath).c_str());
    SetEnvironmentVariableW(L"PYTHONDONTWRITEBYTECODE", L"1");
    SetEnvironmentVariableW(L"PYTHONUTF8", L"1");
    const std::wstring title = L"Hot reload check";
    std::wstring cmd = L"\"" + widen(python) + L"\" -m miyov.reload \"" + ui + L"\" \"" + title + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = err_file;
    Session s;
    g_session = &s;
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, folder.c_str(), &si, &s.pi) == FALSE) {
        check(false, fmt("could not start %s (error %lu)", python, GetLastError()));
        CloseHandle(err_file);
        return 1;
    }
    CloseHandle(err_file);
    check(wait_for([&] {
        s.hwnd = window_titled(s.pi.dwProcessId, title);
        return s.hwnd != nullptr || WaitForSingleObject(s.pi.hProcess, 0) == WAIT_OBJECT_0;
    }, 20000) && s.hwnd != nullptr,
          "python -m miyov.reload ui.py opens its window");
    std::string errors;
    if (s.hwnd == nullptr) {
        read_file(err, errors);
        std::printf("---- its stderr\n%s\n", errors.c_str());
        finish_session(s, true);
        return 1;
    }
    s.gui_thread = GetWindowThreadProcessId(s.hwnd, nullptr);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        Uia u;
        CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation),
                         reinterpret_cast<void **>(u.a.out()));
        if (u.a) {
            u.a->get_ControlViewWalker(u.walker.out());
        }
        const Element win = u.of(s.hwnd);
        check(Verdict{wait_for([&] { return has(labels_of(u, win), "Hello"); }, 5000),
              fmt("it shows Hello (%s)", joined(labels_of(u, win)).c_str())});
        front(s.hwnd);
        if (GetForegroundWindow() != s.hwnd) {
            std::puts("ABORT the window is not the foreground window, so nothing was sent");
            finish_session(s, true);
            CoUninitialize();
            return 1;
        }
        use_plain_keyboard(s);
        for (int i = 0; i < 4 && u.focus_name() != "Click me"; ++i) {
            key(s.hwnd, VK_TAB);
            wait_for([&] { return u.focus_name() == "Click me"; }, 500);
        }
        check(Verdict{u.focus_name() == "Click me", fmt("Tab: focus on Click me (%s)", u.focus_name().c_str())});
        save_file(ui, fmt(kUi, "Hello again"));
        check(Verdict{wait_for([&] { return has(labels_of(u, win), "Hello again"); }, 5000),
              fmt("saved with \"Hello again\": the window shows it (%s)", joined(labels_of(u, win)).c_str())});
        check(WaitForSingleObject(s.pi.hProcess, 0) == WAIT_TIMEOUT &&
                  window_titled(s.pi.dwProcessId, title) == s.hwnd,
              "in the same window: rebuilt in place, not restarted");
        check(Verdict{wait_for([&] { return u.focus_name() == "Click me"; }, 2000),
              fmt("the focus stayed on Click me (%s)", u.focus_name().c_str())});
        save_file(ui, kBroken);
        check(wait_for([&] {
            read_file(err, errors);
            return contains(errors, "SyntaxError");
        }, 5000),
              "a syntax error prints the traceback (SyntaxError on stderr)");
        Sleep(500);
        check(WaitForSingleObject(s.pi.hProcess, 0) == WAIT_TIMEOUT, "and the app keeps running");
        const auto kept = labels_of(u, win);
        check(Verdict{has(kept, "Hello again") && !has(kept, "never shown"), fmt("with the last good UI (%s)", joined(kept).c_str())});
        save_file(ui, fmt(kUi, "Hello, fixed"));
        check(Verdict{wait_for([&] { return has(labels_of(u, win), "Hello, fixed"); }, 5000),
              fmt("fixing the file rebuilds it (%s)", joined(labels_of(u, win)).c_str())});
        check(Verdict{wait_for([&] { return u.focus_name() == "Click me"; }, 2000),
              fmt("and the focus is still on Click me (%s)", u.focus_name().c_str())});
        restore_layout(s);
        PostMessageW(s.hwnd, WM_CLOSE, 0, 0);
        const bool exited = WaitForSingleObject(s.pi.hProcess, 5000) == WAIT_OBJECT_0;
        check(exited, "closing the window ends the app");
    }
    CoUninitialize();
    finish_session(s, true);
    CloseHandle(s.pi.hThread);
    CloseHandle(s.pi.hProcess);
    DeleteFileW(ui.c_str());
    DeleteFileW(err.c_str());
    RemoveDirectoryW(folder.c_str());
    std::printf("%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char **argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SetConsoleCtrlHandler(on_console_event, TRUE);
    std::atexit(restore_settings);
    if (argc >= 4 && std::strcmp(argv[1], "--hot-reload") == 0) {
        return hot_reload(argv[2], argv[3]);
    }
    if (argc < 2) {
        std::puts("usage: test_features_win32 <path to app_features_gallery.exe>\n"
                  "       test_features_win32 --hot-reload <python.exe> <PYTHONPATH>");
        return 2;
    }
    restore_left_over();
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
    wait_for([&] {
        s.hwnd = main_window_of(s.pi.dwProcessId);
        return s.hwnd != nullptr;
    }, 10000);
    check(s.hwnd != nullptr, "the gallery window is up");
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
        SetWindowPos(s.hwnd, HWND_TOP, mi.rcWork.left + 20, mi.rcWork.top + 20,
                     static_cast<int>(std::min(width(start), width(mi.rcWork) - 40)),
                     static_cast<int>(std::min(height(start), height(mi.rcWork) - 40)), 0);
        Uia u;
        CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation),
                         reinterpret_cast<void **>(u.a.out()));
        Element window;
        if (u.a) {
            u.a->get_ControlViewWalker(u.walker.out());
            u.a->ElementFromHandle(s.hwnd, window.out());
        }
        check(static_cast<bool>(window), "UI Automation element for the window");
        auto *log = new EventLog();
        if (u.a && window) {
            u.a->AddAutomationEventHandler(UIA_LiveRegionChangedEventId, window.p, static_cast<TreeScope>(TreeScope_Element | TreeScope_Descendants), nullptr, log);
        }
        Gallery g{u, s, s.hwnd, window};
        g.front_();
        if (GetForegroundWindow() != s.hwnd) {
            std::puts("ABORT the gallery is not the foreground window, so nothing was sent");
            if (u.a) {
                u.a->RemoveAllEventHandlers();
            }
            log->Release();
            finish_session(s, true);
            CoUninitialize();
            return 1;
        }
        use_plain_keyboard(s);
        if (window) {
            using Step = void (*)(Gallery &);
            const Step steps[] = {step_accent, step_motion, step_languages, step_print, step_inspector};
            for (Step step : steps) {
                g.front_();
                step(g);
                restore_settings(); // after steps 1 and 2 at the latest
                g.front_();
                key(s.hwnd, VK_ESCAPE); // nothing left open for the next step
            }
            g.front_();
            step_reader(g, log);
            restore_layout(s);
            step_idle(g);
            g.front_();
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
        if (u.a) {
            u.a->RemoveAllEventHandlers();
        }
        log->Release();
    }
    CoUninitialize();
    finish_session(s, !exited);
    CloseHandle(s.pi.hThread);
    CloseHandle(s.pi.hProcess);
    std::printf("%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
