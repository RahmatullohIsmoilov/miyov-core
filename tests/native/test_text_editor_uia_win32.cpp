// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// The text_editor example, read from another process through UI Automation,
// the way Narrator and Accessibility Insights read it. The test starts
// text_editor.exe (path in argv[1]) and checks:
//   - the window's name ("VexelUI text editor") and its children with
//     their roles: buttons "Clear", "Minimize", "Maximize", "Close" and the
//     edit "Document" holding the sample text;
//   - the order Narrator's Caps+Right walks them in;
//   - bounding rectangles at the window's real DPI (what the Narrator and
//     Accessibility Insights highlight boxes show);
//   - the document's TextPattern (what Narrator reads by character, word
//     and line): its text, the caret, line and word ranges, a line's
//     rectangle on screen, and Select moving the editor's real selection;
//   - Invoke on "Clear" empties the document, Invoke on "Maximize" maximizes
//     (and the button becomes "Restore"), Invoke on "Close" exits.
// Nothing is typed or clicked: every action goes through UI Automation
// patterns to the editor's own window.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <ole2.h>
#include <uiautomation.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

int failures = 0;

void check(bool ok, const std::string &what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    std::fflush(stdout);
    failures += ok ? 0 : 1;
}

template <typename T> struct Com {
    T *p = nullptr;
    Com() = default;
    Com(const Com &) = delete;
    Com &operator=(const Com &) = delete;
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

std::string narrow(const std::wstring &w) {
    if (w.empty()) {
        return {};
    }
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring name_of(IUIAutomationElement *e) {
    BSTR b = nullptr;
    std::wstring out;
    if (SUCCEEDED(e->get_CurrentName(&b)) && b != nullptr) {
        out.assign(b, SysStringLen(b));
    }
    SysFreeString(b);
    return out;
}

std::wstring value_of(IUIAutomationElement *e) {
    Com<IUIAutomationValuePattern> value;
    e->GetCurrentPatternAs(UIA_ValuePatternId, __uuidof(IUIAutomationValuePattern),
                           reinterpret_cast<void **>(value.out()));
    std::wstring out;
    BSTR b = nullptr;
    if (value && SUCCEEDED(value->get_CurrentValue(&b)) && b != nullptr) {
        out.assign(b, SysStringLen(b));
    }
    SysFreeString(b);
    return out;
}

std::wstring text_of(IUIAutomationTextRange *r) {
    BSTR b = nullptr;
    std::wstring out;
    if (r != nullptr && SUCCEEDED(r->GetText(-1, &b)) && b != nullptr) {
        out.assign(b, SysStringLen(b));
    }
    SysFreeString(b);
    return out;
}

// The current selection's only range, or false.
bool selection_of(IUIAutomationTextPattern *text, Com<IUIAutomationTextRange> &out) {
    Com<IUIAutomationTextRangeArray> ranges;
    int n = 0;
    if (FAILED(text->GetSelection(ranges.out())) || !ranges || FAILED(ranges->get_Length(&n)) || n != 1) {
        return false;
    }
    return SUCCEEDED(ranges->GetElement(0, out.out())) && out;
}

// First rectangle of a range, in screen pixels.
bool first_rect_of(IUIAutomationTextRange *r, RECT &out) {
    SAFEARRAY *a = nullptr;
    if (FAILED(r->GetBoundingRectangles(&a)) || a == nullptr) {
        return false;
    }
    bool ok = false;
    LONG lo = 0;
    LONG hi = -1;
    SafeArrayGetLBound(a, 1, &lo);
    SafeArrayGetUBound(a, 1, &hi);
    if (hi - lo + 1 >= 4) {
        double v[4] = {};
        for (LONG i = 0; i < 4; ++i) {
            LONG at = lo + i;
            SafeArrayGetElement(a, &at, &v[i]);
        }
        out = RECT{std::lround(v[0]), std::lround(v[1]), std::lround(v[0] + v[2]), std::lround(v[1] + v[3])};
        ok = true;
    }
    SafeArrayDestroy(a);
    return ok;
}

std::wstring trim(std::wstring s) {
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\n' || s.back() == L'\r')) {
        s.pop_back();
    }
    return s;
}

CONTROLTYPEID type_of(IUIAutomationElement *e) {
    CONTROLTYPEID t = 0;
    e->get_CurrentControlType(&t);
    return t;
}

bool find_by_name(IUIAutomation *uia, IUIAutomationElement *root, const wchar_t *name, Com<IUIAutomationElement> &out) {
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_BSTR;
    v.bstrVal = SysAllocString(name);
    Com<IUIAutomationCondition> cond;
    const HRESULT hr = uia->CreatePropertyCondition(UIA_NamePropertyId, v, cond.out());
    VariantClear(&v);
    if (FAILED(hr)) {
        return false;
    }
    for (int i = 0; i < 50; ++i) { // the provider builds its tree on first contact
        if (SUCCEEDED(root->FindFirst(TreeScope_Descendants, cond.p, out.out())) && out) {
            return true;
        }
        Sleep(100);
    }
    return false;
}

bool invoke(IUIAutomationElement *e) {
    Com<IUIAutomationInvokePattern> inv;
    e->GetCurrentPatternAs(UIA_InvokePatternId, __uuidof(IUIAutomationInvokePattern),
                           reinterpret_cast<void **>(inv.out()));
    return inv && SUCCEEDED(inv->Invoke());
}

template <typename F> bool wait_for(F &&cond, int ms = 5000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        if (cond()) {
            return true;
        }
        Sleep(50);
    }
    return cond();
}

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

// Logical rectangle -> expected screen rectangle at the window's DPI.
void check_rect(IUIAutomationElement *e, HWND hwnd, float x, float y, float w, float h, const char *what) {
    const float scale = static_cast<float>(GetDpiForWindow(hwnd)) / 96.0f;
    POINT origin{0, 0};
    ClientToScreen(hwnd, &origin);
    const long ex = origin.x + std::lround(x * scale);
    const long ey = origin.y + std::lround(y * scale);
    const long ew = std::lround(w * scale);
    const long eh = std::lround(h * scale);
    RECT r{};
    e->get_CurrentBoundingRectangle(&r);
    char msg[220];
    std::snprintf(msg, sizeof(msg), "%s box at scale %.2f (got %ld,%ld %ldx%ld, want %ld,%ld %ldx%ld)", what,
                  static_cast<double>(scale), r.left, r.top, r.right - r.left, r.bottom - r.top, ex, ey, ew, eh);
    check(std::labs(r.left - ex) <= 2 && std::labs(r.top - ey) <= 2 && std::labs((r.right - r.left) - ew) <= 2 &&
              std::labs((r.bottom - r.top) - eh) <= 2,
          msg);
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::puts("usage: test_text_editor_uia_win32 <path to text_editor.exe>");
        return 2;
    }
    // Read coordinates in physical pixels, like Narrator and Accessibility
    // Insights (both per-monitor DPI aware).
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    std::string cmd = std::string("\"") + argv[1] + "\" --chrome win11";
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi) == FALSE) {
        std::printf("FAIL  could not start %s (error %lu)\n", argv[1], GetLastError());
        return 1;
    }
    WaitForInputIdle(pi.hProcess, 10000);
    WindowSearch fw{pi.dwProcessId, nullptr};
    wait_for([&] {
        EnumWindows(find_window_proc, reinterpret_cast<LPARAM>(&fw));
        return fw.found != nullptr;
    }, 10000);
    check(fw.found != nullptr, "text_editor window is up");
    bool exited = false;

    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (fw.found != nullptr) {
        const HWND hwnd = fw.found;
        Com<IUIAutomation> uia;
        CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation),
                         reinterpret_cast<void **>(uia.out()));
        Com<IUIAutomationElement> window;
        if (uia) {
            uia->ElementFromHandle(hwnd, window.out());
        }
        check(static_cast<bool>(window), "UI Automation element for the editor window");
        if (window) {
            check(name_of(window.p) == L"VexelUI text editor", "window name is \"VexelUI text editor\"");
            Com<IUIAutomationElement> clear, doc, minimize, maximize, close;
            check(find_by_name(uia.p, window.p, L"Clear", clear), "finds button \"Clear\"");
            check(find_by_name(uia.p, window.p, L"Document", doc), "finds edit \"Document\"");
            check(find_by_name(uia.p, window.p, L"Minimize", minimize), "finds button \"Minimize\"");
            check(find_by_name(uia.p, window.p, L"Maximize", maximize), "finds button \"Maximize\"");
            check(find_by_name(uia.p, window.p, L"Close", close), "finds button \"Close\"");
            if (clear && doc && minimize && maximize && close) {
                check(type_of(clear.p) == UIA_ButtonControlTypeId, "\"Clear\" is a button");
                check(type_of(doc.p) == UIA_EditControlTypeId, "\"Document\" is an edit");
                check(type_of(close.p) == UIA_ButtonControlTypeId, "\"Close\" is a button");
                check(value_of(doc.p).rfind(L"VexelUI text editor: type", 0) == 0,
                      "the document's value is the sample text");

                // The order Narrator's Caps+Right (next item) walks.
                std::vector<std::wstring> order;
                Com<IUIAutomationTreeWalker> walker;
                uia->get_ControlViewWalker(walker.out());
                if (walker) {
                    Com<IUIAutomationElement> child;
                    walker->GetFirstChildElement(window.p, child.out());
                    while (child && order.size() < 16) {
                        order.push_back(name_of(child.p));
                        Com<IUIAutomationElement> next;
                        walker->GetNextSiblingElement(child.p, next.out());
                        std::swap(child.p, next.p);
                    }
                }
                std::string seen;
                for (const auto &n : order) {
                    seen += (seen.empty() ? "" : ", ") + narrow(n);
                }
                const std::vector<std::wstring> want{L"Clear", L"Document", L"Minimize", L"Maximize", L"Close"};
                check(order == want, "reading order: " + seen);

                // Highlight boxes (Win11 chrome: 32 px title bar, 44 px toolbar).
                RECT client{};
                GetClientRect(hwnd, &client);
                const float scale = static_cast<float>(GetDpiForWindow(hwnd)) / 96.0f;
                const float w = static_cast<float>(client.right) / scale;
                const float h = static_cast<float>(client.bottom) / scale;
                check_rect(clear.p, hwnd, 12.0f, 40.0f, 88.0f, 28.0f, "\"Clear\"");
                check_rect(doc.p, hwnd, 0.0f, 76.0f, w, h - 76.0f, "\"Document\"");
                check_rect(close.p, hwnd, w - 46.0f, 0.0f, 46.0f, 32.0f, "\"Close\"");
                check_rect(minimize.p, hwnd, w - 138.0f, 0.0f, 46.0f, 32.0f, "\"Minimize\"");

                // Keyboard focus is in the document when the window is active.
                if (GetForegroundWindow() == hwnd) {
                    BOOL focus = FALSE;
                    wait_for([&] { return SUCCEEDED(doc->get_CurrentHasKeyboardFocus(&focus)) && focus != FALSE; },
                             2000);
                    check(focus != FALSE, "the document has keyboard focus");
                } else {
                    std::puts("NOTE  the editor is not the foreground window here; focus not checked");
                }

                // TextPattern: what Narrator reads by character, word and line.
                Com<IUIAutomationTextPattern> text;
                doc->GetCurrentPatternAs(UIA_TextPatternId, __uuidof(IUIAutomationTextPattern),
                                         reinterpret_cast<void **>(text.out()));
                check(static_cast<bool>(text), "\"Document\" supports the Text pattern");
                if (text) {
                    Com<IUIAutomationTextRange> all;
                    text->get_DocumentRange(all.out());
                    const std::wstring whole = text_of(all.p);
                    check(!whole.empty() && whole == value_of(doc.p),
                          "the text pattern holds the whole document (" + std::to_string(whole.size()) +
                              " UTF-16 units)");
                    Com<IUIAutomationTextRange> sel;
                    int at_end = 1;
                    check(selection_of(text.p, sel) &&
                              SUCCEEDED(sel->CompareEndpoints(TextPatternRangeEndpoint_Start, all.p,
                                                              TextPatternRangeEndpoint_End, &at_end)) &&
                              at_end == 0 && text_of(sel.p).empty(),
                          "the caret is at the end of the document");

                    // First line and first word, from a caret at the start.
                    Com<IUIAutomationTextRange> line;
                    all->Clone(line.out());
                    if (line) {
                        line->MoveEndpointByRange(TextPatternRangeEndpoint_End, line.p,
                                                  TextPatternRangeEndpoint_Start);
                        line->ExpandToEnclosingUnit(TextUnit_Line);
                        const std::wstring first = text_of(line.p);
                        check(trim(first) == L"VexelUI text editor: type, select, and use your input method here.",
                              "the first line reads as one line (\"" + narrow(trim(first)) + "\")");
                        // Its box: x 16, y 32 + 44 + 16 logical, inside the document.
                        RECT lr{};
                        POINT origin{0, 0};
                        ClientToScreen(hwnd, &origin);
                        const bool have = first_rect_of(line.p, lr);
                        char msg[200];
                        std::snprintf(msg, sizeof(msg),
                                      "the first line's box is where it is drawn (got %ld,%ld %ldx%ld)", lr.left,
                                      lr.top, lr.right - lr.left, lr.bottom - lr.top);
                        check(have && std::labs(lr.left - (origin.x + std::lround(16.0f * scale))) <= 3 &&
                                  std::labs(lr.top - (origin.y + std::lround(92.0f * scale))) <= 3 &&
                                  lr.right - lr.left > std::lround(200.0f * scale) &&
                                  lr.bottom - lr.top >= std::lround(10.0f * scale),
                              msg);
                    }
                    Com<IUIAutomationTextRange> word;
                    all->Clone(word.out());
                    if (word) {
                        word->MoveEndpointByRange(TextPatternRangeEndpoint_End, word.p,
                                                  TextPatternRangeEndpoint_Start);
                        word->ExpandToEnclosingUnit(TextUnit_Word);
                        check(trim(text_of(word.p)) == L"VexelUI",
                              "the first word is \"VexelUI\" (\"" + narrow(text_of(word.p)) + "\")");
                        // Select moves the editor's own selection there.
                        check(SUCCEEDED(word->Select()), "Select on the first word");
                        const std::wstring want_sel = text_of(word.p);
                        check(wait_for([&] {
                                  Com<IUIAutomationTextRange> now;
                                  return selection_of(text.p, now) && text_of(now.p) == want_sel;
                              }),
                              "the editor selected the first word");
                    }
                }

                check(invoke(clear.p), "Invoke on \"Clear\"");
                check(wait_for([&] { return value_of(doc.p).empty(); }), "the document is empty after \"Clear\"");
                if (text) {
                    Com<IUIAutomationTextRange> all;
                    text->get_DocumentRange(all.out());
                    check(all && text_of(all.p).empty(), "the text pattern is empty after \"Clear\"");
                }

                check(invoke(maximize.p), "Invoke on \"Maximize\"");
                check(wait_for([&] { return IsZoomed(hwnd) != FALSE; }), "the window is maximized");
                check(wait_for([&] { return name_of(maximize.p) == L"Restore"; }),
                      "the maximize button is now named \"Restore\"");
                check(invoke(maximize.p), "Invoke on \"Restore\"");
                check(wait_for([&] { return IsZoomed(hwnd) == FALSE; }), "the window is restored");

                check(invoke(close.p), "Invoke on \"Close\"");
                exited = WaitForSingleObject(pi.hProcess, 5000) == WAIT_OBJECT_0;
                DWORD code = 1;
                GetExitCodeProcess(pi.hProcess, &code);
                check(exited && code == 0, "the editor exits cleanly after \"Close\"");
            }
        }
    }
    CoUninitialize();
    if (!exited) {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    std::printf("%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
