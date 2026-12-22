// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// docs/checklists/phase-5.md on Windows, done by a program: the test starts
// desktop_demo.exe (path in argv[1]) and uses it the way a person would,
// with SendInput and UI Automation, reading back what the shell and the
// demo show:
//
//   1. the real file dialogs (IFileDialog): the "Text files" filter, two
//      files chosen at once, "basket.txt" suggested, the overwrite question
//      answered, a folder picked; the main window disabled meanwhile while
//      its UI thread keeps answering;
//   2. the message box (TaskDialog): Yes / No / Cancel, No focused by
//      default, Escape answers Cancel, Yes empties the basket;
//   3. the tray icon in Explorer's notification area: found by its tooltip,
//      clicked, its menu read (Show windows, Send a notification, Quit) and
//      Quit chosen at the end;
//   5. drags with the real mouse: a fruit into the Basket (outlined while
//      the pointer is over it), Cherry into another process's RichEdit
//      control (Windows' own text control, as in WordPad), and two files
//      from another process's DoDragDrop into the Basket;
//   6. the keyboard drag: Ctrl+Shift+D, Tab, Enter, with UI Automation's
//      focus on the highlighted target (what Narrator reads);
//   7. Notes is owned by the main window (stays above it, no taskbar
//      button, hides when it is minimized); the Inspector pops out into an
//      owned window and its close button docks it.
//
// Run: ctest --preset windows-native -R native.desktop_demo
//
// Input safety: before every mouse press the test checks that the window
// under the cursor is one of the demo's or the helper's (or the taskbar and
// its hidden-icons flyout, for the tray icon), and before every key that the
// demo or one of its dialogs is in front; otherwise it sends nothing and
// fails (ABORT, exit 1, except for the tray icon). Leave the mouse and
// keyboard alone while it runs (about 40 seconds).
//
// `test_desktop_demo_win32 --helper` is the "other app" (started by the
// test itself): a RichEdit drop target and a DoDragDrop file source.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <ole2.h>
#include <richedit.h>
#include <shellapi.h>
#include <shlobj.h>
#include <uiautomation.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cwctype>
#include <cstdlib>
#include <cstring>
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

template <typename F> bool wait_for(F &&cond, int ms = 4000) {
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

bool contains(const std::wstring &s, const std::wstring &part) { return s.find(part) != std::wstring::npos; }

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

bool set_value(const Element &e, const std::wstring &text) {
    auto v = pattern<IUIAutomationValuePattern>(e, UIA_ValuePatternId);
    if (!v) {
        return false;
    }
    BSTR b = SysAllocString(text.c_str());
    const HRESULT hr = v->SetValue(b);
    SysFreeString(b);
    return SUCCEEDED(hr);
}

bool invoke(const Element &e) {
    auto i = pattern<IUIAutomationInvokePattern>(e, UIA_InvokePatternId);
    if (i) {
        return SUCCEEDED(i->Invoke());
    }
    auto l = pattern<IUIAutomationLegacyIAccessiblePattern>(e, UIA_LegacyIAccessiblePatternId);
    return l && SUCCEEDED(l->DoDefaultAction());
}

struct Uia {
    Com<IUIAutomation> a;

    Com<IUIAutomationCondition> type_is(CONTROLTYPEID type) const {
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_I4;
        v.lVal = type;
        Com<IUIAutomationCondition> c;
        a->CreatePropertyCondition(UIA_ControlTypePropertyId, v, c.out());
        return c;
    }

    std::vector<Element> all(const Element &root, CONTROLTYPEID type = 0) const {
        std::vector<Element> out;
        if (!root) {
            return out;
        }
        Com<IUIAutomationCondition> cond;
        if (type != 0) {
            cond = type_is(type);
        } else {
            a->CreateTrueCondition(cond.out());
        }
        Com<IUIAutomationElementArray> found;
        if (FAILED(root->FindAll(TreeScope_Descendants, cond.p, found.out())) || !found) {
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

    // First descendant whose name is `name` (or starts with it when
    // `prefix`), of `type` when non-zero.
    Element find(const Element &root, const std::wstring &name, CONTROLTYPEID type = 0, bool prefix = false) const {
        for (const Element &e : all(root, type)) {
            const std::wstring n = name_of(e);
            if (prefix ? n.rfind(name, 0) == 0 : n == name) {
                return e;
            }
        }
        return {};
    }

    Element of(HWND hwnd) const {
        Element e;
        if (hwnd != nullptr) {
            a->ElementFromHandle(hwnd, e.out());
        }
        return e;
    }

    Element focused() const {
        Element e;
        a->GetFocusedElement(e.out());
        return e;
    }
};

// ---- windows of a process ---------------------------------------------------------

struct Found {
    DWORD pid;
    std::wstring title;
    bool prefix;
    HWND hwnd;
};

std::wstring title_of(HWND hwnd) {
    wchar_t buf[512] = {};
    GetWindowTextW(hwnd, buf, 512);
    return buf;
}

BOOL CALLBACK find_proc(HWND hwnd, LPARAM lp) {
    auto *f = reinterpret_cast<Found *>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != f->pid || IsWindowVisible(hwnd) == FALSE) {
        return TRUE;
    }
    const std::wstring t = title_of(hwnd);
    if (f->prefix ? t.rfind(f->title, 0) == 0 : t == f->title) {
        f->hwnd = hwnd;
        return FALSE;
    }
    return TRUE;
}

HWND window_of(DWORD pid, const std::wstring &title, bool prefix = false) {
    Found f{pid, title, prefix, nullptr};
    EnumWindows(find_proc, reinterpret_cast<LPARAM>(&f));
    return f.hwnd;
}

HWND wait_window(DWORD pid, const std::wstring &title, int ms = 6000, bool prefix = false) {
    HWND h = nullptr;
    wait_for([&] {
        h = window_of(pid, title, prefix);
        return h != nullptr;
    }, ms);
    return h;
}

// Every visible top-level window of `pid` except `skip`, with its title.
std::vector<HWND> windows_of(DWORD pid) {
    struct Ctx {
        DWORD pid;
        std::vector<HWND> out;
    } ctx{pid, {}};
    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto *c = reinterpret_cast<Ctx *>(lp);
            DWORD p = 0;
            GetWindowThreadProcessId(hwnd, &p);
            if (p == c->pid && IsWindowVisible(hwnd) != FALSE) {
                c->out.push_back(hwnd);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    return ctx.out;
}

// The UI thread of `hwnd` answers within a second (no modal loop of ours
// is stuck on it).
bool responsive(HWND hwnd) {
    DWORD_PTR r = 0;
    return SendMessageTimeoutW(hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 1000, &r) != 0;
}

// `above` comes before `below` in the z-order.
bool is_above(HWND above, HWND below) {
    for (HWND h = GetWindow(above, GW_HWNDNEXT); h != nullptr; h = GetWindow(h, GW_HWNDNEXT)) {
        if (h == below) {
            return true;
        }
    }
    return false;
}

// ---- synthetic input -------------------------------------------------------------

std::vector<DWORD> g_pids; // processes the test may press keys and buttons in

[[noreturn]] void abort_input(const std::string &what) {
    std::printf("ABORT %s. Nothing was sent. Keep other windows out of the way and run it again.\n", what.c_str());
    std::fflush(stdout);
    for (DWORD pid : g_pids) {
        if (HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid)) {
            TerminateProcess(h, 1);
            CloseHandle(h);
        }
    }
    std::exit(1);
}

bool ours(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetAncestor(hwnd, GA_ROOT), &pid);
    return std::find(g_pids.begin(), g_pids.end(), pid) != g_pids.end();
}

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

void mouse(POINT p, DWORD flags = 0) {
    INPUT in = mouse_input(p.x, p.y, flags);
    SendInput(1, &in, sizeof(INPUT));
}

void press_check(POINT p) {
    mouse(p);
    Sleep(80);
    if (!ours(WindowFromPoint(p))) {
        abort_input(fmt("a mouse press at (%ld,%ld) would not land on the demo", p.x, p.y));
    }
}

// Press at `from`, glide to `to` in steps (calling `during` over the
// target), release. A drag that leaves the demo's window runs in OLE's
// modal DoDragDrop loop, which follows these moves.
// Ctrl held or released (copy_key drags: the way a person asks for a copy).
void ctrl_key(bool down) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = VK_CONTROL;
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(VK_CONTROL, MAPVK_VK_TO_VSC));
    in.ki.dwFlags = down ? 0U : static_cast<DWORD>(KEYEVENTF_KEYUP);
    SendInput(1, &in, sizeof(INPUT));
}

template <typename F> void drag(POINT from, POINT to, F &&during, bool copy_key = false) {
    press_check(from);
    mouse(from, MOUSEEVENTF_LEFTDOWN);
    Sleep(200);
    if (copy_key) {
        ctrl_key(true);
    }
    for (int i = 1; i <= 20; ++i) {
        mouse(POINT{from.x + (to.x - from.x) * i / 20, from.y + (to.y - from.y) * i / 20});
        Sleep(40);
    }
    Sleep(250);
    mouse(to);
    Sleep(200);
    during();
    mouse(to, MOUSEEVENTF_LEFTUP);
    if (copy_key) {
        ctrl_key(false);
    }
    Sleep(400);
}

INPUT key_input(WORD vk, bool up) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0U;
    return in;
}

void key(WORD vk, std::vector<WORD> mods = {}) {
    if (!ours(GetForegroundWindow())) {
        abort_input("a key press would go to another app's window");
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
    SendInput(static_cast<UINT>(in.size()), in.data(), sizeof(INPUT));
    Sleep(150);
}

// Types text as keyboard input (KEYEVENTF_UNICODE), like a person at the keyboard.
void type_text(const std::wstring &text) {
    if (!ours(GetForegroundWindow())) {
        abort_input("typing would go to another app's window");
    }
    std::vector<INPUT> in;
    for (const wchar_t c : text) {
        for (const bool up : {false, true}) {
            INPUT i{};
            i.type = INPUT_KEYBOARD;
            i.ki.wScan = c;
            i.ki.dwFlags = KEYEVENTF_UNICODE | (up ? static_cast<DWORD>(KEYEVENTF_KEYUP) : 0U);
            in.push_back(i);
        }
    }
    SendInput(static_cast<UINT>(in.size()), in.data(), sizeof(INPUT));
    Sleep(300);
}

void front(HWND hwnd) {
    for (int i = 0; i < 5 && GetForegroundWindow() != hwnd; ++i) {
        INPUT nudge{};
        nudge.type = INPUT_MOUSE;
        nudge.mi.dwFlags = MOUSEEVENTF_MOVE;
        SendInput(1, &nudge, sizeof(INPUT));
        SetForegroundWindow(hwnd);
        BringWindowToTop(hwnd);
        Sleep(100);
    }
}

COLORREF screen_pixel(POINT p) {
    HDC dc = GetDC(nullptr);
    const COLORREF c = GetPixel(dc, p.x, p.y);
    ReleaseDC(nullptr, dc);
    return c;
}

// ---- the "other app": RichEdit target and DoDragDrop file source ----------------------

class FileData final : public IDataObject {
  public:
    explicit FileData(std::wstring list) : list_(std::move(list)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override {
        if (out == nullptr) {
            return E_POINTER;
        }
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDataObject)) {
            *out = static_cast<IDataObject *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refs_;
        if (n == 0) {
            delete this;
        }
        return n;
    }
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC *fe, STGMEDIUM *medium) override {
        if (QueryGetData(fe) != S_OK) {
            return DV_E_FORMATETC;
        }
        const size_t bytes = sizeof(DROPFILES) + list_.size() * sizeof(wchar_t);
        medium->tymed = TYMED_HGLOBAL;
        medium->pUnkForRelease = nullptr;
        medium->hGlobal = GlobalAlloc(GHND, bytes);
        auto *df = static_cast<DROPFILES *>(GlobalLock(medium->hGlobal));
        df->pFiles = sizeof(DROPFILES);
        df->fWide = TRUE;
        std::memcpy(reinterpret_cast<char *>(df) + sizeof(DROPFILES), list_.data(), list_.size() * sizeof(wchar_t));
        GlobalUnlock(medium->hGlobal);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC *, STGMEDIUM *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC *fe) override {
        if (fe == nullptr || (fe->tymed & TYMED_HGLOBAL) == 0 || fe->dwAspect != DVASPECT_CONTENT) {
            return DV_E_FORMATETC;
        }
        return fe->cfFormat == CF_HDROP ? S_OK : DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC *, FORMATETC *out) override {
        if (out != nullptr) {
            out->ptd = nullptr;
        }
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC *, STGMEDIUM *, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC **out) override {
        if (direction != DATADIR_GET) {
            return E_NOTIMPL;
        }
        FORMATETC f[1] = {{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}};
        return SHCreateStdEnumFmtEtc(1, f, out);
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC *, DWORD, IAdviseSink *, DWORD *) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA **) override { return OLE_E_ADVISENOTSUPPORTED; }

  private:
    std::wstring list_;
    std::atomic<ULONG> refs_{1};
};

class Source final : public IDropSource {
  public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override {
        if (out == nullptr) {
            return E_POINTER;
        }
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDropSource)) {
            *out = static_cast<IDropSource *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refs_;
        if (n == 0) {
            delete this;
        }
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escape, DWORD keys) override {
        if (escape != FALSE) {
            return DRAGDROP_S_CANCEL;
        }
        return (keys & MK_LBUTTON) == 0 ? DRAGDROP_S_DROP : S_OK;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }

  private:
    std::atomic<ULONG> refs_{1};
};

std::wstring g_helper_files; // double-NUL-terminated list

LRESULT CALLBACK source_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_LBUTTONDOWN) {
        auto *data = new FileData(g_helper_files);
        auto *source = new Source();
        DWORD effect = 0;
        DoDragDrop(data, source, DROPEFFECT_COPY, &effect);
        source->Release();
        data->Release();
        SetWindowTextW(hwnd, effect == DROPEFFECT_COPY ? L"Miyov helper source: copied" : L"Miyov helper source: none");
        return 0;
    }
    if (msg == WM_CLOSE) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int run_helper(int x, int y, const std::wstring &file1, const std::wstring &file2) {
    OleInitialize(nullptr);
    g_helper_files = file1 + L'\0' + file2 + L'\0' + L'\0';
    LoadLibraryW(L"Msftedit.dll");
    WNDCLASSW wc{};
    wc.lpfnWndProc = source_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"MiyovDemoHelper";
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH));
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
    RegisterClassW(&wc);
    HWND target = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"Miyov helper target",
                                  WS_POPUP | WS_VISIBLE | WS_BORDER, x, y, 320, 160, nullptr, nullptr, wc.hInstance,
                                  nullptr);
    // Windows' own rich text control (WordPad's): it takes text drops by itself.
    HWND edit = CreateWindowExW(0, MSFTEDIT_CLASS, L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE, 4, 4, 310, 150, target,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(1)), wc.hInstance, nullptr);
    SetWindowTextW(edit, L"");
    HWND source = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"Miyov helper source",
                                  WS_POPUP | WS_VISIBLE | WS_BORDER, x, y + 180, 320, 120, nullptr, nullptr,
                                  wc.hInstance, nullptr);
    (void)source;
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    OleUninitialize();
    return 0;
}

// ---- the demo as Narrator sees it ---------------------------------------------------

struct Demo {
    explicit Demo(Uia &uia) : u(uia) {}
    Uia &u;
    PROCESS_INFORMATION pi{};
    HWND main = nullptr;
    HWND notes = nullptr;
    Element win;
    Element notes_win;

    Element find(const std::wstring &name, CONTROLTYPEID type = 0, int ms = 4000) const {
        Element e;
        wait_for([&] {
            e = u.find(win, name, type);
            return static_cast<bool>(e);
        }, ms);
        return e;
    }
    // The status line: the main window's last text.
    std::wstring status() const {
        const auto texts = u.all(win, UIA_TextControlTypeId);
        return texts.empty() ? std::wstring() : name_of(texts.back());
    }
    bool status_has(const std::wstring &part, int ms = 6000) const {
        return wait_for([&] { return contains(status(), part); }, ms);
    }
    bool press(const std::wstring &button) const {
        const Element b = find(button, UIA_ButtonControlTypeId);
        return b && invoke(b);
    }
    // Texts inside the widget named `zone` (the Basket or Notes).
    std::vector<std::wstring> texts_in(const Element &window, const std::wstring &zone) const {
        std::vector<std::wstring> out;
        const Element z = u.find(window, zone);
        for (const Element &t : u.all(z, UIA_TextControlTypeId)) {
            out.push_back(name_of(t));
        }
        return out;
    }
    bool zone_has(const Element &window, const std::wstring &zone, const std::wstring &part) const {
        return wait_for([&] {
            for (const std::wstring &t : texts_in(window, zone)) {
                if (contains(t, part)) {
                    return true;
                }
            }
            return false;
        });
    }
};

// 7. Owned windows and the pop-out.
void step_windows(Demo &d) {
    std::puts("---- 7. windows: Notes owned by the main window, the Inspector pop-out");
    check(GetWindow(d.notes, GW_OWNER) == d.main, "Notes is owned by the main window (GW_OWNER)");
    check((GetWindowLongPtrW(d.notes, GWL_EXSTYLE) & WS_EX_APPWINDOW) == 0,
          "Notes has no taskbar button of its own (owned, no WS_EX_APPWINDOW)");
    front(d.main);
    Sleep(300);
    check(is_above(d.notes, d.main), "Notes stays above the main window after the main window is activated");
    ShowWindow(d.main, SW_MINIMIZE);
    check(wait_for([&] { return IsWindowVisible(d.notes) == FALSE; }), "minimizing the main window hides Notes");
    ShowWindow(d.main, SW_RESTORE);
    check(wait_for([&] { return IsWindowVisible(d.notes) != FALSE; }), "restoring it shows Notes again");
    front(d.main);

    check(d.press(L"Pop out / dock Inspector"), "\"Pop out / dock Inspector\" pressed");
    const HWND insp = wait_window(d.pi.dwProcessId, L"Inspector");
    check(insp != nullptr, "the Inspector opens in its own window");
    // The owner is set right after the window appears: wait for it, not the first look.
    check(insp != nullptr && wait_for([&] { return GetWindow(insp, GW_OWNER) == d.main; }),
          "the Inspector window is owned by the main window");
    check(d.status_has(L"Inspector popped out"), "status: Inspector popped out");
    check(insp != nullptr && d.u.find(d.u.of(insp), L"Pop me out into my own window and back.",
                                      UIA_TextControlTypeId),
          "the Inspector's text is in the new window (UI Automation)");
    if (insp != nullptr) {
        PostMessageW(insp, WM_SYSCOMMAND, SC_CLOSE, 0); // what its close button sends
        check(wait_for([&] { return IsWindow(insp) == FALSE || IsWindowVisible(insp) == FALSE; }),
              "its close button closes the window");
        check(d.status_has(L"Inspector docked"), "status: Inspector docked");
        check(static_cast<bool>(d.find(L"Pop me out into my own window and back.", UIA_TextControlTypeId)),
              "the Inspector is back in the main window");
    }
}

// 6. Keyboard drag, read like Narrator does.
void step_keyboard_drag(Demo &d) {
    std::puts("---- 6. keyboard drag: Ctrl+Shift+D, Tab, Enter");
    front(d.main);
    const Element apple = d.find(L"Apple", UIA_ButtonControlTypeId);
    check(apple && SUCCEEDED(apple->SetFocus()), "focus on Apple");
    Sleep(200);
    key('D', {VK_CONTROL, VK_SHIFT});
    check(wait_for([&] { return name_of(d.u.focused()) == L"Basket"; }),
          "Ctrl+Shift+D: Narrator's focus is on the Basket (" + narrow(name_of(d.u.focused())) + ")");
    key(VK_TAB);
    // The target is in the Notes window: it is activated, so Narrator follows.
    check(wait_for([&] { return name_of(d.u.focused()) == L"Notes"; }),
          "Tab: Narrator's focus moves to Notes, in the other window (" + narrow(name_of(d.u.focused())) + ")");
    check(wait_for([&] { return GetForegroundWindow() == d.notes; }), "the Notes window is activated with it");
    key(VK_TAB);
    check(wait_for([&] { return name_of(d.u.focused()) == L"Basket"; }), "Tab again: back to the Basket");
    key(VK_ESCAPE);
    check(d.status_has(L"Drag cancelled"), "Escape cancels (status: Drag cancelled)");
    check(apple && SUCCEEDED(apple->SetFocus()), "focus on Apple again");
    Sleep(200);
    key('D', {VK_CONTROL, VK_SHIFT});
    key(VK_TAB);
    key(VK_RETURN);
    check(d.status_has(L"Dropped into Notes with the keyboard"), "Enter drops into Notes (status line)");
    check(d.zone_has(d.notes_win, L"Notes", L"Apple"), "Notes lists Apple");
    check(wait_for([&] { return GetForegroundWindow() == d.main; }),
          "the main window, where the drag started, is active again");
}

// 5. Drags with the real mouse.
void step_pointer_drags(Demo &d, HWND helper_target, HWND helper_source, const std::wstring &file1) {
    std::puts("---- 5. drag and drop with the mouse");
    front(d.main);
    const Element banana = d.find(L"Banana", UIA_ButtonControlTypeId);
    const Element basket = d.find(L"Basket");
    check(banana && basket, "Banana and the Basket");
    if (!banana || !basket) {
        return;
    }
    const RECT br = rect_of(basket);
    const POINT edge{br.left + 1, (br.top + br.bottom) / 2};
    const COLORREF before = screen_pixel(edge);
    COLORREF during = before;
    drag(center_of(banana), center_of(basket), [&] { during = screen_pixel(edge); });
    check(during != before, fmt("the Basket is outlined while the pointer is over it (pixel %06lX -> %06lX)",
                                static_cast<unsigned long>(before), static_cast<unsigned long>(during)));
    check(d.status_has(L"Dropped into Basket"), "Banana dropped into the Basket (status line)");
    check(d.zone_has(d.win, L"Basket", L"Banana"), "the Basket lists Banana");
    Sleep(300);
    // The Basket grew a line: look along its whole left edge for the outline's color.
    const RECT after = rect_of(basket);
    bool outline_left = false;
    for (LONG y = after.top + 1; y < after.bottom - 1; y += 2) {
        outline_left = outline_left || screen_pixel(POINT{after.left + 1, y}) == during;
    }
    check(!outline_left, "the outline is gone after the drop");

    // Out of the app: Cherry into another process's RichEdit.
    if (helper_target != nullptr) {
        HWND edit = GetDlgItem(helper_target, 1);
        RECT er{};
        GetWindowRect(edit, &er);
        const Element cherry = d.find(L"Cherry", UIA_ButtonControlTypeId);
        front(d.main);
        // With Ctrl, as a person asks for a copy: RichEdit proposes a move otherwise, which a
        // copy-only source (the fruit stays) refuses.
        drag(center_of(cherry), POINT{(er.left + er.right) / 2, (er.top + er.bottom) / 2}, [] {}, true);
        wchar_t text[256] = {};
        wait_for([&] {
            // GetWindowTextW reads only captions of other processes' windows: ask the
            // control itself.
            DWORD_PTR got = 0;
            SendMessageTimeoutW(edit, WM_GETTEXT, 256, reinterpret_cast<LPARAM>(text), SMTO_ABORTIFHUNG, 2000, &got);
            return contains(text, L"Cherry");
        });
        check(d.status_has(L"Copied Cherry to another app"),
              "the demo learns the other app took a copy (status: " + narrow(d.status()) + ")");
        check(contains(text, L"Cherry"), "another app (RichEdit) received \"Cherry\": \"" + narrow(text) +
                                             "\" (status: " + narrow(d.status()) + ")");
    }
    // Into the app: files from another process's DoDragDrop.
    if (helper_source != nullptr) {
        RECT sr{};
        GetWindowRect(helper_source, &sr);
        drag(POINT{(sr.left + sr.right) / 2, (sr.top + sr.bottom) / 2}, center_of(basket), [] {});
        check(d.status_has(L"Dropped into Basket from another app"), "files from another app dropped into the Basket");
        check(d.zone_has(d.win, L"Basket", file1), "the Basket lists the dropped file's path");
        check(wait_for([&] { return title_of(helper_source) == L"Miyov helper source: copied"; }),
              "the other app's DoDragDrop reports a copy");
    }
}

// 2. The message box.
void step_message_box(Demo &d) {
    std::puts("---- 2. message box");
    const DWORD pid = d.pi.dwProcessId;
    for (int round = 0; round < 2; ++round) {
        check(d.press(L"Empty basket..."), "\"Empty basket...\" pressed");
        const HWND box = wait_window(pid, L"Empty the basket?");
        check(box != nullptr, "the message box is up");
        if (box == nullptr) {
            return;
        }
        const Element e = d.u.of(box);
        check(d.u.find(e, L"Yes", UIA_ButtonControlTypeId) && d.u.find(e, L"No", UIA_ButtonControlTypeId) &&
                  d.u.find(e, L"Cancel", UIA_ButtonControlTypeId),
              "it asks with Yes, No and Cancel");
        check(wait_for([&] { return IsWindowEnabled(d.main) == FALSE; }), "the main window takes no input meanwhile");
        check(responsive(d.main), "but its UI thread keeps running (the dialog has its own thread)");
        if (round == 0) {
            front(box);
            check(wait_for([&] { return name_of(d.u.focused()) == L"No"; }),
                  "No is the default button (focused: " + narrow(name_of(d.u.focused())) + ")");
            key(VK_ESCAPE);
            check(d.status_has(L"Answered Cancel"), "Escape answers Cancel (status: " + narrow(d.status()) + ")");
        } else {
            check(invoke(d.u.find(e, L"Yes", UIA_ButtonControlTypeId)), "Yes pressed");
            check(d.status_has(L"Answered Yes"), "status: Answered Yes");
            check(wait_for([&] { return d.texts_in(d.win, L"Basket").size() == 1; }),
                  "Yes empties the basket (only its caption is left)");
        }
        check(wait_for([&] { return IsWindowEnabled(d.main) != FALSE; }), "the main window takes input again");
    }
}

// The file name box of an IFileDialog.
Element file_name_box(Uia &u, const Element &dialog) {
    for (const Element &e : u.all(dialog, UIA_EditControlTypeId)) {
        const std::wstring n = name_of(e);
        if (n == L"File name:" || n == L"Folder:") {
            return e;
        }
    }
    return {};
}

// 1. The real file dialogs.
void step_dialogs(Demo &d, const std::wstring &dir) {
    std::puts("---- 1. file dialogs");
    const DWORD pid = d.pi.dwProcessId;
    struct Done {
        HWND dialog;
        Element e;
    };
    auto open_dialog = [&](const wchar_t *button, const wchar_t *title) -> Done {
        check(d.press(button), "\"" + narrow(button) + "\" pressed");
        const HWND h = wait_window(pid, title, 10000);
        check(h != nullptr, "the system dialog \"" + narrow(title) + "\" is up");
        if (h != nullptr) {
            check(wait_for([&] { return IsWindowEnabled(d.main) == FALSE; }), "the main window takes no input meanwhile");
            check(responsive(d.main), "and keeps running (the dialog is on its own thread)");
        }
        return Done{h, d.u.of(h)};
    };
    // A step that went wrong must not leave its dialog up for the next one: say what is on
    // screen, then cancel it.
    auto close_if_open = [&](const Done &dl, const char *what) {
        if (IsWindow(dl.dialog) == FALSE || IsWindowVisible(dl.dialog) == FALSE) {
            return;
        }
        std::printf("NOTE  \"%s\" is still open; its windows:\n", what);
        for (HWND h : windows_of(pid)) {
            if (h == dl.dialog || GetWindow(h, GW_OWNER) == dl.dialog) {
                std::printf("NOTE    \"%s\"\n", narrow(title_of(h)).c_str());
                for (const Element &e : d.u.all(d.u.of(h))) {
                    const std::wstring n = name_of(e);
                    if (!n.empty() && h != dl.dialog) {
                        std::printf("NOTE      %s\n", narrow(n).c_str());
                    }
                }
            }
        }
        const Element box = file_name_box(d.u, dl.e);
        std::printf("NOTE    file name box: \"%s\"\n", narrow(value_of(box)).c_str());
        for (HWND h : windows_of(pid)) {
            if (GetWindow(h, GW_OWNER) == dl.dialog) {
                PostMessageW(h, WM_CLOSE, 0, 0);
            }
        }
        Sleep(300);
        PostMessageW(dl.dialog, WM_CLOSE, 0, 0);
        d.status_has(L"Cancelled");
    };
    auto accept = [&](const Done &dl) {
        // The folder picker's Select Folder takes UI Automation's Invoke. The Open and Save
        // buttons (a split button in Open) ignore it, so those get the dialog's default
        // command, as Enter in the file name box sends: WM_COMMAND IDOK.
        const Element folder = d.u.find(dl.e, L"Select Folder", UIA_ButtonControlTypeId);
        if (folder) {
            return invoke(folder);
        }
        for (const wchar_t *name : {L"Open", L"Save"}) {
            for (const CONTROLTYPEID t : {UIA_ButtonControlTypeId, UIA_SplitButtonControlTypeId}) {
                if (d.u.find(dl.e, name, t)) {
                    return PostMessageW(dl.dialog, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0) != FALSE;
                }
            }
        }
        return false;
    };

    // Open: the filter, then two files at once.
    {
        Done dl = open_dialog(L"Open...", L"Open files");
        if (dl.dialog != nullptr) {
            bool filter = false;
            for (const Element &e : d.u.all(dl.e)) {
                if (contains(name_of(e), L"Text files") || contains(value_of(e), L"Text files")) {
                    filter = true;
                    break;
                }
            }
            check(filter, "the \"Text files\" filter is offered");
            const Element box = file_name_box(d.u, dl.e);
            check(box && set_value(box, dir), "the folder typed into the file name box");
            check(accept(dl), "Open (goes to the folder)");
            // "a" when Explorer hides known extensions (the default).
            check(wait_for([&] { return d.u.find(dl.e, L"a.txt") || d.u.find(dl.e, L"a"); }, 6000),
                  "the folder's a.txt is listed");
            const Element box2 = file_name_box(d.u, dl.e); // re-read: the dialog may rebuild it
            check(box2 && set_value(box2, L"\"a.txt\" \"b.txt\""), "two files typed: \"a.txt\" \"b.txt\"");
            check(accept(dl), "Open");
            check(d.status_has(L"Chose 2 files"), "two files chosen at once (status: " + narrow(d.status()) + ")");
            check(contains(d.status(), L"(ifiledialog)"), "shown by IFileDialog");
            close_if_open(dl, "Open files");
        }
    }
    // Save: the suggested name, the overwrite question.
    {
        Done dl = open_dialog(L"Save as...", L"Save basket");
        if (dl.dialog != nullptr) {
            // "basket" when Explorer hides known extensions (the default).
            // The box is looked up again each time: the dialog may build it
            // (or fill it in) after it first shows, and an element read too
            // early stays empty. The message is built after the wait (MSVC
            // evaluates arguments right to left).
            std::wstring suggested;
            const bool ok = wait_for([&] {
                const Element box = file_name_box(d.u, dl.e);
                suggested = box ? value_of(box) : std::wstring();
                return suggested == L"basket.txt" || suggested == L"basket";
            }, 6000);
            check(ok, "basket.txt is suggested (" + narrow(suggested) + ")");
            // Typed, as a person does: Alt+N (the File name box), select all, the path, Enter.
            // Setting the box through UI Automation is not seen by the Save dialog.
            front(dl.dialog);
            key('N', {VK_MENU});
            key('A', {VK_CONTROL});
            type_text(dir + L"\\existing.txt");
            check(value_of(file_name_box(d.u, dl.e)) == dir + L"\\existing.txt",
                  "an existing file typed (" + narrow(value_of(file_name_box(d.u, dl.e))) + ")");
            key(VK_RETURN);
            check(true, "Save (Enter)");
            HWND confirm = nullptr;
            wait_for([&] {
                for (HWND h : windows_of(pid)) {
                    if (h != dl.dialog && h != d.main && h != d.notes && GetWindow(h, GW_OWNER) == dl.dialog) {
                        confirm = h;
                        return true;
                    }
                }
                return false;
            });
            check(confirm != nullptr, "it asks before replacing the file (" + narrow(title_of(confirm)) + ")");
            if (confirm != nullptr) {
                check(invoke(d.u.find(d.u.of(confirm), L"Yes", UIA_ButtonControlTypeId)), "Yes, replace it");
            }
            check(d.status_has(L"existing.txt"), "the chosen file is on the status line (" + narrow(d.status()) + ")");
            close_if_open(dl, "Save basket");
        }
    }
    // Folder.
    {
        Done dl = open_dialog(L"Choose folder...", L"Choose a folder");
        if (dl.dialog != nullptr) {
            const Element box = file_name_box(d.u, dl.e);
            check(box && set_value(box, dir + L"\\pick me"), "a folder typed");
            check(accept(dl), "Select Folder");
            if (IsWindow(dl.dialog) != FALSE && IsWindowVisible(dl.dialog) != FALSE) {
                Sleep(800); // it went into the folder: select it
                accept(dl);
            }
            check(d.status_has(L"pick me"), "the folder is on the status line (" + narrow(d.status()) + ")");
        }
    }
    check(wait_for([&] { return IsWindowEnabled(d.main) != FALSE; }), "the main window takes input again");
}

// 3. The tray icon in Explorer's notification area.
constexpr const wchar_t *kTaskbarClass = L"Shell_TrayWnd";
// The "Show hidden icons" flyout: Windows 10, Windows 11.
constexpr const wchar_t *kFlyoutClasses[] = {L"NotifyIconOverflowWindow", L"TopLevelWindowForOverflowXamlIsland"};

bool has_class(HWND hwnd, const wchar_t *name) {
    wchar_t cls[64] = {};
    GetClassNameW(hwnd, cls, 64);
    return std::wcscmp(cls, name) == 0;
}

std::vector<HWND> windows_of_class(const wchar_t *cls) {
    std::vector<HWND> out;
    for (HWND h = FindWindowExW(nullptr, nullptr, cls, nullptr); h != nullptr;
         h = FindWindowExW(nullptr, h, cls, nullptr)) {
        out.push_back(h);
    }
    return out;
}

// The point is on the taskbar or on the flyout, not on a window over them.
bool on_tray(POINT p) {
    const HWND root = GetAncestor(WindowFromPoint(p), GA_ROOT);
    return has_class(root, kTaskbarClass) || has_class(root, kFlyoutClasses[0]) || has_class(root, kFlyoutClasses[1]);
}

// The flyout while it is open. Explorer keeps the window, hidden, once it has been used.
HWND open_flyout() {
    for (const wchar_t *cls : kFlyoutClasses) {
        for (HWND h : windows_of_class(cls)) {
            if (IsWindowVisible(h) != FALSE) {
                return h;
            }
        }
    }
    return nullptr;
}

// Moves the pointer to `p` and presses there, if that is on the tray.
bool press_on_tray(POINT p, bool right) {
    mouse(p);
    Sleep(80);
    if (!on_tray(p)) {
        return false;
    }
    mouse(p, right ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN);
    mouse(p, right ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP);
    Sleep(200);
    return true;
}

// Finds the demo's icon the way a person would: on the taskbar, or behind
// its "Show hidden icons" chevron (^), where Windows 11 puts a new app's icon
// until the user pins it. Explorer can be slow to list its buttons or to open
// the flyout, so every step is looked at again until a deadline.
class TrayIcon {
  public:
    explicit TrayIcon(const Demo &d) : d_(d) {}

    // The icon, on screen and no longer moving (the flyout slides in).
    Element find(int ms = 25000) {
        const ULONGLONG start = GetTickCount64();
        Element icon;
        wait_for([&] {
            icon = visible_icon();
            // Explorer gets a moment to place the icon before the flyout is tried.
            if (!icon && GetTickCount64() - start > 2000 && open_flyout() == nullptr) {
                press_chevron();
                icon = visible_icon();
            }
            if (!icon) {
                return false;
            }
            const RECT before = rect_of(icon);
            Sleep(120);
            const RECT after = rect_of(icon);
            return after.right > after.left && after.bottom > after.top && EqualRect(&before, &after) != FALSE;
        }, ms);
        return icon;
    }

    // Finds the icon again (the flyout closes when another window comes to
    // the front) and clicks it. Waits for a window lying over it, such as a
    // notification, to go away; a click that was sent is never repeated.
    //
    // A demo that was killed (an earlier run that failed) leaves its icon
    // behind, with the same tooltip. Explorer removes such an icon when the
    // pointer rests on it, so the click waits until resting there changes nothing.
    bool click(bool right) {
        for (int i = 0; i < 10; ++i) {
            const Element icon = find();
            if (!icon) {
                return false;
            }
            const size_t count = visible_icons().size();
            const RECT before = rect_of(icon);
            const POINT p = center_of(icon);
            mouse(p);
            Sleep(600);
            const std::vector<Element> now = visible_icons();
            const RECT after = now.empty() ? RECT{} : rect_of(now.front());
            if (now.size() != count || EqualRect(&before, &after) == FALSE) {
                note(fmt("the icons changed under the pointer (%zu at %ld,%ld, now %zu at %ld,%ld): looking again", count,
                         before.left, before.top, now.size(), after.left, after.top));
                continue;
            }
            if (press_on_tray(p, right)) {
                return true;
            }
            Sleep(1000);
        }
        return false;
    }

    // What the search saw, for a failed run's log.
    void explain() const {
        size_t elements = 0;
        const std::vector<HWND> bars = windows_of_class(kTaskbarClass);
        for (HWND h : bars) {
            elements += d_.u.all(d_.u.of(h)).size();
        }
        note(fmt("taskbars: %zu, with %zu UI Automation elements; \"Show hidden icons\" button: seen %d time(s), "
                 "pressed %d time(s); flyout: opened %d time(s), %s now",
                 bars.size(), elements, seen_, pressed_, opened_, open_flyout() != nullptr ? "open" : "closed"));
        for (HWND h : windows_of_class(L"MiyovUITrayWindow")) {
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            if (pid == d_.pi.dwProcessId) {
                NOTIFYICONIDENTIFIER id{};
                id.cbSize = sizeof(id);
                id.hWnd = h;
                id.uID = 1; // kTrayIconId in desktop_win32.cpp
                RECT r{};
                const HRESULT hr = Shell_NotifyIconGetRect(&id, &r);
                note(fmt("Explorer %s the demo's icon (Shell_NotifyIconGetRect 0x%08lX, at %ld,%ld)",
                         SUCCEEDED(hr) ? "has" : "does not have", static_cast<unsigned long>(hr), r.left, r.top));
                return;
            }
        }
        note("the demo has no tray window");
    }

  private:
    // The whole tooltip, not a prefix: the demo's own taskbar button may be
    // called "MiyovUI desktop demo - 1 running window".
    std::vector<Element> visible_icons() const {
        std::vector<Element> out;
        std::vector<HWND> places = windows_of_class(kTaskbarClass);
        if (HWND flyout = open_flyout()) {
            places.push_back(flyout);
        }
        for (HWND h : places) {
            for (const Element &e : d_.u.all(d_.u.of(h))) {
                // The tooltip that hovering brings up has the same name.
                if (name_of(e) == L"MiyovUI desktop demo" && type_of(e) != UIA_ToolTipControlTypeId) {
                    out.push_back(e);
                }
            }
        }
        return out;
    }

    Element visible_icon() const {
        const std::vector<Element> icons = visible_icons();
        return icons.empty() ? Element() : icons.front();
    }

    Element chevron() const {
        for (HWND h : windows_of_class(kTaskbarClass)) {
            for (const Element &e : d_.u.all(d_.u.of(h), UIA_ButtonControlTypeId)) {
                std::wstring n = name_of(e);
                for (wchar_t &c : n) {
                    c = static_cast<wchar_t>(towlower(c));
                }
                // The button has a different name on each taskbar: "Show Hidden Icons" on
                // Windows 11 22H2 and later, "Notification Chevron" on Windows 10's.
                if (contains(n, L"hidden icons") || contains(n, L"notification chevron")) {
                    return e;
                }
            }
        }
        return {};
    }

    // One try at opening the flyout: through UI Automation, and every second
    // time (or when that is refused) with a real click.
    void press_chevron() {
        const Element e = chevron();
        if (!e) {
            return;
        }
        ++seen_;
        const bool by_mouse = seen_ % 2 == 0;
        if ((!by_mouse && invoke(e)) || press_on_tray(center_of(e), false)) {
            ++pressed_;
            // Long enough that the next try does not close a flyout that is still opening.
            if (wait_for([] { return open_flyout() != nullptr; }, 3000)) {
                ++opened_;
                note("the icon is behind the taskbar's \"" + narrow(name_of(e)) + "\" button: opened the flyout");
            }
        }
    }

    const Demo &d_;
    int seen_ = 0;
    int pressed_ = 0;
    int opened_ = 0;
};

void step_tray(Demo &d) {
    std::puts("---- 3. tray icon");
    TrayIcon tray(d);
    const Element icon = tray.find();
    check(static_cast<bool>(icon), "the tray icon is in the notification area, named by its tooltip (\"" +
                                       narrow(name_of(icon)) + "\")");
    if (!icon) {
        tray.explain();
        return;
    }
    const bool clicked = tray.click(false);
    check(clicked && d.status_has(L"Tray icon clicked"), "clicking it reaches the app (status: Tray icon clicked)");
    if (!clicked || !tray.click(true)) {
        check(false, "the tray icon can be clicked (nothing lies over it)");
        tray.explain();
        return;
    }
    HWND menu = nullptr;
    wait_for([&] {
        menu = FindWindowW(L"#32768", nullptr);
        return menu != nullptr && IsWindowVisible(menu) != FALSE;
    });
    check(menu != nullptr, "its menu opens");
    if (menu == nullptr) {
        return;
    }
    const Element m = d.u.of(menu);
    std::vector<std::wstring> items;
    for (const Element &e : d.u.all(m, UIA_MenuItemControlTypeId)) {
        items.push_back(name_of(e));
    }
    std::wstring joined;
    for (const std::wstring &s : items) {
        joined += (joined.empty() ? L"" : L", ") + s;
    }
    const bool has = std::find(items.begin(), items.end(), L"Show windows") != items.end() &&
                     std::find(items.begin(), items.end(), L"Send a notification") != items.end() &&
                     std::find(items.begin(), items.end(), L"Quit") != items.end();
    check(has, "menu items: " + narrow(joined));
    const Element quit = d.u.find(m, L"Quit", UIA_MenuItemControlTypeId);
    check(quit && invoke(quit), "Quit chosen from the tray menu");
    DWORD code = 1;
    const bool exited = WaitForSingleObject(d.pi.hProcess, 8000) == WAIT_OBJECT_0;
    GetExitCodeProcess(d.pi.hProcess, &code);
    check(exited && code == 0, fmt("the demo exits cleanly (exit %lu)", code));
}

void write_file(const std::wstring &path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD n = 0;
        WriteFile(h, "miyov\n", 6, &n, nullptr);
        CloseHandle(h);
    }
}

} // namespace

int main(int argc, char **argv) {
    if (argc == 6 && std::strcmp(argv[1], "--helper") == 0) {
        auto w = [](const char *s) {
            const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
            std::wstring out(static_cast<size_t>(n > 0 ? n - 1 : 0), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), n);
            return out;
        };
        return run_helper(std::atoi(argv[2]), std::atoi(argv[3]), w(argv[4]), w(argv[5]));
    }
    if (argc < 2) {
        std::puts("usage: test_desktop_demo_win32 <path to desktop_demo.exe>");
        return 2;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // Files for the dialogs and the file drag.
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring dir = std::wstring(tmp) + L"miyov demo " + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(dir.c_str(), nullptr);
    CreateDirectoryW((dir + L"\\pick me").c_str(), nullptr);
    for (const wchar_t *f : {L"a.txt", L"b.txt", L"existing.txt", L"dropped.txt"}) {
        write_file(dir + L"\\" + f);
    }

    const HMONITOR primary = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(primary, &mi);
    const RECT work = mi.rcWork;

    Uia u;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation),
                     reinterpret_cast<void **>(u.a.out()));
    if (!u.a) {
        std::puts("FAIL  no UI Automation");
        return 1;
    }

    Demo d(u);
    std::string cmd = std::string("\"") + argv[1] + "\"";
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    if (CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &d.pi) == FALSE) {
        std::printf("FAIL  could not start %s (error %lu)\n", argv[1], GetLastError());
        return 1;
    }
    g_pids.push_back(d.pi.dwProcessId);
    WaitForInputIdle(d.pi.hProcess, 10000);
    d.main = wait_window(d.pi.dwProcessId, L"MiyovUI desktop demo", 15000);
    d.notes = wait_window(d.pi.dwProcessId, L"Notes", 5000);
    check(d.main != nullptr && d.notes != nullptr, "the demo's main window and Notes are up");

    // The other app, to the right of the demo.
    const std::wstring file1 = dir + L"\\dropped.txt";
    const std::wstring file2 = dir + L"\\a.txt";
    PROCESS_INFORMATION hpi{};
    HWND helper_target = nullptr;
    HWND helper_source = nullptr;
    if (d.main != nullptr) {
        SetWindowPos(d.main, HWND_TOP, work.left + 20, work.top + 20, 900, 520, 0);
        SetWindowPos(d.notes, nullptr, work.left + 20, work.top + 560, 360, 220, SWP_NOZORDER);
        char self[MAX_PATH] = {};
        GetModuleFileNameA(nullptr, self, MAX_PATH);
        std::string hcmd = fmt("\"%s\" --helper %ld %ld \"%s\" \"%s\"", self, work.left + 960, work.top + 40,
                               narrow(file1).c_str(), narrow(file2).c_str());
        STARTUPINFOA hsi{};
        hsi.cb = sizeof(hsi);
        if (CreateProcessA(nullptr, hcmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &hsi, &hpi) != FALSE) {
            g_pids.push_back(hpi.dwProcessId);
            helper_target = wait_window(hpi.dwProcessId, L"Miyov helper target");
            helper_source = wait_window(hpi.dwProcessId, L"Miyov helper source");
        }
        check(helper_target != nullptr && helper_source != nullptr, "the other app (RichEdit target, file source) is up");
    }

    if (d.main != nullptr && d.notes != nullptr) {
        d.win = u.of(d.main);
        d.notes_win = u.of(d.notes);
        check(d.win && d.notes_win, "UI Automation elements for both windows");
        front(d.main);
        if (!ours(GetForegroundWindow())) {
            std::puts("ABORT the demo is not the foreground window, so nothing was sent");
            TerminateProcess(d.pi.hProcess, 1);
            return 1;
        }
        step_windows(d);
        step_keyboard_drag(d);
        step_pointer_drags(d, helper_target, helper_source, file1);
        step_message_box(d);
        step_dialogs(d, dir);
        step_tray(d); // ends with Quit from the tray menu
    }

    if (hpi.hProcess != nullptr) {
        if (helper_target != nullptr) {
            PostMessageW(helper_target, WM_CLOSE, 0, 0);
        }
        if (WaitForSingleObject(hpi.hProcess, 3000) != WAIT_OBJECT_0) {
            TerminateProcess(hpi.hProcess, 0);
        }
        CloseHandle(hpi.hThread);
        CloseHandle(hpi.hProcess);
    }
    if (WaitForSingleObject(d.pi.hProcess, 0) == WAIT_TIMEOUT) {
        TerminateProcess(d.pi.hProcess, 1);
    }
    CloseHandle(d.pi.hThread);
    CloseHandle(d.pi.hProcess);
    for (const wchar_t *f : {L"a.txt", L"b.txt", L"existing.txt", L"dropped.txt"}) {
        DeleteFileW((dir + L"\\" + f).c_str());
    }
    RemoveDirectoryW((dir + L"\\pick me").c_str());
    RemoveDirectoryW(dir.c_str());
    u.a.reset();
    CoUninitialize();
    std::printf("%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
