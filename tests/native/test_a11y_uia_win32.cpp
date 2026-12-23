// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// AccessKit -> Windows UI Automation end to end, the way Narrator and
// Accessibility Insights read a window. The test's own window gets an
// accessibility tree (button, check box, text input, disabled button) and is
// attached before it is shown; a UI Automation client on a second thread
// (UIA must not be called from the provider's own UI thread):
//   - finds the window's element from its HWND and the nodes by name;
//   - checks control types, the description (FullDescription), the toggle state,
//     IsEnabled, IsKeyboardFocusable and the on-screen bounding rectangle
//     (client origin + logical bounds x DPI scale);
//   - invokes the button: the action handler runs, the app renames the
//     button on its UI thread and publishes, and the client sees the name.
// Nothing is sent to the desktop or to other windows.

#include <miyov/a11y.h>
#include <miyov/miyov.h>

#include <windows.h>
#include <ole2.h>
#include <uiautomation.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace {

std::vector<std::string> g_lines; // written by the client thread only
std::atomic<int> g_failures{0};

void check(bool ok, const std::string &what) {
    g_lines.push_back(std::string(ok ? "PASS  " : "FAIL  ") + what);
    if (!ok) {
        g_failures.fetch_add(1);
    }
}

struct Shared {
    HWND hwnd = nullptr;
    mv_rect button_rect{};
    float scale = 1.0f;
    POINT client_origin{};
    std::atomic<int> clicks{0};
    std::atomic<bool> client_done{false};
    // Display scale change, done on the window thread on request.
    std::atomic<UINT> dpi_request{0};
    std::atomic<bool> dpi_done{false};
    // The window's scale as MiyovUI sees it. A synthesized WM_DPICHANGED
    // does not change what GetDpiForWindow reports (the monitor's DPI).
    std::atomic<float> live_scale{1.0f};
};

// Asks the window thread for a WM_DPICHANGED to `dpi` (what Windows sends
// when the window moves to a monitor with another scale) and waits for it.
bool change_dpi(Shared *s, UINT dpi) {
    s->dpi_done.store(false);
    s->dpi_request.store(dpi);
    mv_wake_event_loop();
    for (int i = 0; i < 100 && !s->dpi_done.load(); ++i) {
        Sleep(50);
    }
    return s->dpi_done.load();
}

// The button's bounding rectangle, polled until it matches the window's
// current DPI and position (the provider answers from the latest tree).
void check_bounds_at_current_dpi(IUIAutomationElement *button, Shared *s, const char *when) {
    const float scale = s->live_scale.load();
    POINT origin{0, 0};
    ClientToScreen(s->hwnd, &origin);
    const long ex = origin.x + std::lround(s->button_rect.x * scale);
    const long ey = origin.y + std::lround(s->button_rect.y * scale);
    const long ew = std::lround(s->button_rect.width * scale);
    const long eh = std::lround(s->button_rect.height * scale);
    RECT r{};
    bool ok = false;
    for (int i = 0; i < 50 && !ok; ++i) {
        button->get_CurrentBoundingRectangle(&r);
        ok = std::labs(r.left - ex) <= 1 && std::labs(r.top - ey) <= 1 && std::labs((r.right - r.left) - ew) <= 1 &&
             std::labs((r.bottom - r.top) - eh) <= 1;
        if (!ok) {
            Sleep(100);
        }
    }
    char msg[200];
    std::snprintf(msg, sizeof(msg), "bounding rectangle %s, scale %.2f (got %ld,%ld %ldx%ld, want %ld,%ld %ldx%ld)",
                  when, static_cast<double>(scale), r.left, r.top, r.right - r.left, r.bottom - r.top, ex, ey, ew,
                  eh);
    check(ok, msg);
}

void on_action(const mv_a11y_action_request *request, void *userdata) {
    auto &s = *static_cast<Shared *>(userdata);
    if (request->action == MV_A11Y_ACTION_CLICK) {
        s.clicks.fetch_add(1);
        mv_wake_event_loop();
    }
}

template <typename T> struct Com {
    T *p = nullptr;
    ~Com() {
        if (p != nullptr) {
            p->Release();
        }
    }
    T **out() { return &p; }
    T *operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

std::wstring widen(const char *s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n - 1 : 0), L'\0');
    if (n > 1) {
        MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    }
    return w;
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

bool find_by_name(IUIAutomation *uia, IUIAutomationElement *root, const wchar_t *name,
                  IUIAutomationElement **out) {
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_BSTR;
    v.bstrVal = SysAllocString(name);
    Com<IUIAutomationCondition> cond;
    HRESULT hr = uia->CreatePropertyCondition(UIA_NamePropertyId, v, cond.out());
    VariantClear(&v);
    if (FAILED(hr)) {
        return false;
    }
    // The provider builds its tree on first contact: retry briefly.
    for (int i = 0; i < 50; ++i) {
        if (SUCCEEDED(root->FindFirst(TreeScope_Descendants, cond.p, out)) && *out != nullptr) {
            return true;
        }
        Sleep(100);
    }
    return false;
}

void client(Shared *s) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        Com<IUIAutomation> uia;
        HRESULT hr = CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER,
                                      __uuidof(IUIAutomation), reinterpret_cast<void **>(uia.out()));
        check(SUCCEEDED(hr), "UI Automation client created");
        Com<IUIAutomationElement> window;
        if (uia) {
            hr = uia->ElementFromHandle(s->hwnd, window.out());
        }
        check(window && SUCCEEDED(hr), "element for the window's HWND");
        Com<IUIAutomationElement> button;
        Com<IUIAutomationElement> box;
        Com<IUIAutomationElement> entry;
        Com<IUIAutomationElement> disabled;
        if (window) {
            check(find_by_name(uia.p, window.p, L"Save changes", button.out()), "finds button \"Save changes\"");
            check(find_by_name(uia.p, window.p, L"Wrap lines", box.out()), "finds check box \"Wrap lines\"");
            check(find_by_name(uia.p, window.p, widen("Search").c_str(), entry.out()), "finds text input \"Search\"");
            check(find_by_name(uia.p, window.p, L"Disabled", disabled.out()), "finds the disabled button");
        }
        if (button && box && entry && disabled) {
            CONTROLTYPEID type = 0;
            button->get_CurrentControlType(&type);
            check(type == UIA_ButtonControlTypeId, "button control type");
            box->get_CurrentControlType(&type);
            check(type == UIA_CheckBoxControlTypeId, "check box control type");
            entry->get_CurrentControlType(&type);
            check(type == UIA_EditControlTypeId, "text input is an Edit control");

            // AccessKit maps the description to FullDescription (HelpText
            // carries the placeholder), which is what Narrator reads.
            VARIANT desc;
            VariantInit(&desc);
            entry->GetCurrentPropertyValue(UIA_FullDescriptionPropertyId, &desc);
            check(desc.vt == VT_BSTR && desc.bstrVal != nullptr &&
                      std::wstring(desc.bstrVal, SysStringLen(desc.bstrVal)) == L"Find in document",
                  "description is exposed as FullDescription");
            VariantClear(&desc);

            // The language set on the window, inherited by what is in it:
            // Culture is the LCID Narrator picks its voice from.
            for (IUIAutomationElement *e : {window.p, button.p, entry.p}) {
                VARIANT culture;
                VariantInit(&culture);
                e->GetCurrentPropertyValue(UIA_CulturePropertyId, &culture);
                const long lcid = culture.vt == VT_I4 ? culture.lVal : 0L;
                char text[96];
                std::snprintf(text, sizeof(text), "Culture is Portuguese (Brazil), 0x0416 (got 0x%04lX)", lcid);
                check(lcid == 0x0416L, text);
                VariantClear(&culture);
            }

            Com<IUIAutomationTogglePattern> toggle;
            box->GetCurrentPatternAs(UIA_TogglePatternId, __uuidof(IUIAutomationTogglePattern),
                                     reinterpret_cast<void **>(toggle.out()));
            ToggleState state = ToggleState_Indeterminate;
            check(toggle && SUCCEEDED(toggle->get_CurrentToggleState(&state)) && state == ToggleState_On,
                  "check box toggle state is On");

            BOOL enabled = TRUE;
            disabled->get_CurrentIsEnabled(&enabled);
            check(enabled == FALSE, "disabled button reports IsEnabled = false");
            BOOL focusable = FALSE;
            button->get_CurrentIsKeyboardFocusable(&focusable);
            check(focusable != FALSE, "button is keyboard focusable");

            RECT r{};
            button->get_CurrentBoundingRectangle(&r);
            const long ex = s->client_origin.x + std::lround(s->button_rect.x * s->scale);
            const long ey = s->client_origin.y + std::lround(s->button_rect.y * s->scale);
            const long ew = std::lround(s->button_rect.width * s->scale);
            const long eh = std::lround(s->button_rect.height * s->scale);
            char msg[160];
            std::snprintf(msg, sizeof(msg), "bounding rectangle (got %ld,%ld %ldx%ld, want %ld,%ld %ldx%ld)",
                          r.left, r.top, r.right - r.left, r.bottom - r.top, ex, ey, ew, eh);
            check(std::labs(r.left - ex) <= 1 && std::labs(r.top - ey) <= 1 &&
                      std::labs((r.right - r.left) - ew) <= 1 && std::labs((r.bottom - r.top) - eh) <= 1,
                  msg);

            Com<IUIAutomationInvokePattern> invoke;
            button->GetCurrentPatternAs(UIA_InvokePatternId, __uuidof(IUIAutomationInvokePattern),
                                        reinterpret_cast<void **>(invoke.out()));
            check(invoke && SUCCEEDED(invoke->Invoke()), "Invoke pattern on the button");
            bool renamed = false;
            for (int i = 0; i < 50 && !renamed; ++i) {
                renamed = name_of(button.p) == L"Saved";
                if (!renamed) {
                    Sleep(100);
                }
            }
            check(renamed, "incremental update renames the button to \"Saved\"");

            // Another display scale: the boxes Narrator and Accessibility
            // Insights draw must follow.
            const UINT base = static_cast<UINT>(std::lround(s->live_scale.load() * 96.0f));
            const UINT other = base >= 144 ? 96 : base + 48; // e.g. 100% -> 150%, 125% -> 175%
            check(change_dpi(s, other) &&
                      std::fabs(s->live_scale.load() - static_cast<float>(other) / 96.0f) < 0.01f,
                  "WM_DPICHANGED handled on the window thread: window scale follows");
            check_bounds_at_current_dpi(button.p, s, "after a DPI change");
            check(change_dpi(s, base), "WM_DPICHANGED back to the original DPI");
            check_bounds_at_current_dpi(button.p, s, "after changing back");
        }
    }
    CoUninitialize();
    s->client_done.store(true);
    mv_wake_event_loop();
}

} // namespace

int main() {
    mv_window_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.title = "MiyovUI a11y test";
    desc.width = 400;
    desc.height = 240;
    desc.flags = MV_WINDOW_HIDDEN; // AccessKit must attach before the first show
    mv_window *window = nullptr;
    if (mv_window_create(&desc, &window) != MV_OK) {
        std::puts("FAIL  mv_window_create");
        return 1;
    }
    mv_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    mv_window_get_surface(window, &surface);

    Shared shared;
    shared.hwnd = static_cast<HWND>(surface.native_window);
    shared.scale = surface.dpi_scale > 0.0f ? surface.dpi_scale : 1.0f;
    shared.live_scale.store(shared.scale);
    shared.button_rect = mv_rect{10.0f, 20.0f, 120.0f, 30.0f};

    mv_a11y_tree *tree = nullptr;
    mv_a11y_tree_create(&tree);
    mv_a11y_node *root = mv_a11y_tree_root(tree);
    mv_a11y_node_set_language(root, "pt-BR");
    mv_a11y_node_set_label(root, "MiyovUI a11y test");
    mv_a11y_node *button = nullptr;
    mv_a11y_node_add_child(root, MV_A11Y_ROLE_BUTTON, &button);
    mv_a11y_node_set_label(button, "Save changes");
    mv_a11y_node_set_bounds(button, &shared.button_rect);
    mv_a11y_node_set_state(button, MV_A11Y_STATE_FOCUSABLE);
    mv_a11y_node_add_action(button, MV_A11Y_ACTION_CLICK);
    mv_a11y_node *box = nullptr;
    mv_a11y_node_add_child(root, MV_A11Y_ROLE_CHECKBOX, &box);
    mv_a11y_node_set_label(box, "Wrap lines");
    mv_a11y_node_set_state(box, MV_A11Y_STATE_FOCUSABLE | MV_A11Y_STATE_CHECKED);
    mv_a11y_node *entry = nullptr;
    mv_a11y_node_add_child(root, MV_A11Y_ROLE_TEXT_INPUT, &entry);
    mv_a11y_node_set_label(entry, "Search");
    mv_a11y_node_set_description(entry, "Find in document");
    mv_a11y_node_set_value(entry, "\xE4\xBD\xA0\xE5\xA5\xBD world");
    mv_a11y_node *disabled = nullptr;
    mv_a11y_node_add_child(root, MV_A11Y_ROLE_BUTTON, &disabled);
    mv_a11y_node_set_label(disabled, "Disabled");
    mv_a11y_node_set_state(disabled, MV_A11Y_STATE_DISABLED);
    mv_a11y_tree_set_focus(tree, mv_a11y_node_get_id(button));
    mv_a11y_tree_set_action_handler(tree, on_action, &shared);

    int failures = 0;
    auto local = [&](bool ok, const char *what) {
        std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
        failures += ok ? 0 : 1;
    };
    const mv_result attached = mv_a11y_tree_attach(tree, &surface);
    std::printf("INFO  attach: %s\n", mv_result_string(attached));
    local(attached == MV_OK, "attach before the first show (UIA provider)");
    local(mv_a11y_tree_attach(tree, &surface) == MV_ERROR_ALREADY_EXISTS, "second attach is refused");
    {
        // UI Automation runs the provider on its own threads; they must
        // report physical pixels like the window, at any display scale.
        // (CI monitors are at 100%, where a DPI-unaware process would pass
        // the bounds check below by accident, so check the cause directly.)
        const DPI_AWARENESS awareness = GetAwarenessFromDpiAwarenessContext(GetThreadDpiAwarenessContext());
        std::printf("INFO  display scale %.2f, thread DPI awareness %d\n", static_cast<double>(shared.scale),
                    static_cast<int>(awareness));
        local(awareness == DPI_AWARENESS_PER_MONITOR_AWARE,
              "process is per-monitor DPI aware after attach (UIA threads report physical pixels)");
    }
    mv_window_show(window);
    for (int i = 0; i < 20; ++i) {
        mv_wait_events(10);
    }
    ClientToScreen(shared.hwnd, &shared.client_origin);

    // A second tree cannot attach to a window that is already visible.
    mv_a11y_tree *late = nullptr;
    mv_a11y_tree_create(&late);
    local(mv_a11y_tree_attach(late, &surface) == MV_ERROR_INVALID_STATE, "attach after show is refused");
    mv_a11y_tree_destroy(late);

    std::thread t(client, &shared);
    bool renamed = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!shared.client_done.load() && std::chrono::steady_clock::now() < deadline) {
        mv_wait_events(20); // UIA calls arrive as window messages on this thread
        if (const UINT dpi = shared.dpi_request.exchange(0); dpi != 0) {
            const UINT old_dpi = static_cast<UINT>(std::lround(shared.live_scale.load() * 96.0f));
            RECT g{};
            GetWindowRect(shared.hwnd, &g);
            RECT suggested{g.left, g.top, g.left + MulDiv(g.right - g.left, static_cast<int>(dpi), static_cast<int>(old_dpi)),
                           g.top + MulDiv(g.bottom - g.top, static_cast<int>(dpi), static_cast<int>(old_dpi))};
            SendMessageW(shared.hwnd, WM_DPICHANGED, MAKEWPARAM(dpi, dpi), reinterpret_cast<LPARAM>(&suggested));
            for (int i = 0; i < 10; ++i) {
                mv_wait_events(10);
            }
            // What an app does on MV_EVENT_DPI_CHANGED (see text_editor).
            shared.live_scale.store(mv_window_get_dpi_scale(window));
            mv_a11y_tree_set_scale(tree, shared.live_scale.load());
            mv_a11y_tree_publish(tree);
            shared.dpi_done.store(true);
        }
        if (!renamed && shared.clicks.load() > 0) {
            renamed = true;
            mv_a11y_node_set_label(button, "Saved");
        }
        mv_a11y_tree_publish(tree);
    }
    if (!shared.client_done.load()) {
        local(false, "UI Automation client timed out");
        t.detach();
        std::fflush(stdout);
        std::_Exit(1);
    }
    t.join();
    for (const std::string &line : g_lines) {
        std::puts(line.c_str());
    }
    failures += g_failures.load();
    local(shared.clicks.load() == 1, "click action reached the handler");
    local(mv_a11y_tree_is_active(tree), "adapter is active while a UIA client reads it");
    local(mv_a11y_tree_detach(tree) == MV_OK, "detach");
    mv_a11y_tree_destroy(tree);
    mv_window_destroy(window);
    std::printf("%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
