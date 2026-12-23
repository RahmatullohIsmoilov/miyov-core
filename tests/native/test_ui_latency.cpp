// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Input latency of a Framework-mode window, measured from a real OS input
// event to the presented frame that shows its effect (Section 5.1 budget:
// 16.7 ms, one frame at 60 Hz).
//
// A mv_app window holds a focused TextInput next to a 10,000-row ListView.
// From a UI-thread timer the test reads the clock and injects a key press
// through the OS: XTest on a private Xvfb (run through native/x11_session.sh)
// or SendInput on Windows (only while the test window is the foreground
// window). The OS routes the key back to the window, mv_app_run handles it,
// lays out, paints the damaged rectangle and presents. The next timer tick
// (1 ms) reads the frame statistics: the latency is the present time of the
// frame that changed the text minus the injection time. Typing 'a' then
// Backspace alternately keeps the text short.
//
// Prints the median, p95 and worst sample. Built with MIYOV_BENCH_ENFORCE
// (optimized builds without sanitizers) the worst sample after two warm-up
// presses must be under 16.7 ms; otherwise the budget is reported only.

#include <miyov/miyov.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#endif

namespace {

constexpr int kSamples = 120;
constexpr int kWarmup = 2;
constexpr double kBudgetMs = 16.7;

uint64_t now_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count());
}

size_t list_text(size_t index, char *buffer, size_t size, void *) {
    const int n = std::snprintf(buffer, size, "Row %zu  latency probe", index + 1);
    return n > 0 ? static_cast<size_t>(n) : 0;
}

#if defined(_WIN32)
HWND native_handle(mv_ui_window *w) {
    mv_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    mv_window_get_surface(mv_ui_window_native(w), &surface);
    return static_cast<HWND>(surface.native_window);
}

void send_key(WORD vk) {
    // With the scan code, as a keyboard sends it: the backend maps keys by
    // scan code first (layout independent), so a zero scan code would not
    // read as Backspace.
    INPUT in[2]{};
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wVk = vk;
    in[0].ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    in[1] = in[0];
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

void bring_to_front(HWND hwnd) {
    // The process that sent the last input may take the foreground; a mouse
    // move of zero pixels counts as input and changes nothing.
    INPUT nudge{};
    nudge.type = INPUT_MOUSE;
    nudge.mi.dwFlags = MOUSEEVENTF_MOVE;
    SendInput(1, &nudge, sizeof(INPUT));
    SetForegroundWindow(hwnd);
    BringWindowToTop(hwnd);
}
#endif

struct Probe {
    mv_app *app = nullptr;
    mv_ui_window *window = nullptr;
    mv_widget *input = nullptr;
    uint32_t timer = 0;
    // What the next timer tick does.
    enum class Step { Settle, Layout, Idle, Waiting, Restore, Done };
    Step step = Step::Settle;
    uint64_t step_until_ns = 0; // deadline or end of the pause, steady clock
    uint64_t sent_ns = 0;
    uint64_t frames_before = 0;
    size_t length_before = 0;
    std::vector<double> samples;
    std::vector<double> frame_ms; // of each sample: layout, drawing and presenting
    int lost = 0;
    bool aborted = false;
    std::string abort_reason;
    std::string skip_reason;
#if defined(_WIN32)
    HWND hwnd = nullptr;
    HKL original_layout = nullptr;
    HKL test_layout = nullptr;
#else
    Display *dpy = nullptr;
    KeyCode key_a = 0;
    KeyCode key_back = 0;
#endif

    static uint64_t ms(uint64_t n) { return n * 1000000ULL; }

    size_t text_length() const { return mv_widget_get_text(input, nullptr, 0); }

    uint64_t frames() const {
        mv_ui_frame_stats st{};
        st.struct_size = sizeof(st);
        mv_ui_window_get_frame_stats(window, &st);
        return st.frames;
    }

    void quit(int code) {
        step = Step::Done;
        mv_app_quit(app, code);
    }

    void fail(const char *why) {
        aborted = true;
        abort_reason = why;
#if defined(_WIN32)
        restore_layout_now();
#endif
        quit(1);
    }

#if defined(_WIN32)
    // The keys must type plain letters. Where a keyboard with an input
    // method (Microsoft Pinyin, the Japanese IME) is the active one, and
    // Windows shares one input method between all apps, 'a' would start a
    // composition and the IME's windows can take the foreground. Switch
    // this window to an installed keyboard without an IME for the test (the
    // way the language bar does it) and switch back at the end. Nothing is
    // installed or removed.
    // ImmIsIME is no help here: with Text Services it answers TRUE for every
    // keyboard. The input methods that compose letters are the Chinese,
    // Japanese and Korean ones, so go by the keyboard's language.
    static bool composes_letters(HKL h) {
        const WORD primary = PRIMARYLANGID(LOWORD(reinterpret_cast<UINT_PTR>(h)));
        return primary == LANG_CHINESE || primary == LANG_JAPANESE || primary == LANG_KOREAN;
    }

    HKL plain_layout() const {
        const int n = GetKeyboardLayoutList(0, nullptr);
        std::vector<HKL> list(static_cast<size_t>(n > 0 ? n : 0));
        GetKeyboardLayoutList(n, list.data());
        HKL found = nullptr;
        for (HKL h : list) {
            if (composes_letters(h)) {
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

    void restore_layout_now() {
        if (original_layout != nullptr && test_layout != nullptr && original_layout != test_layout) {
            PostMessageW(hwnd, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(original_layout));
        }
    }
#endif

    // After the first frames: give the window keyboard focus and a plain
    // keyboard. Returns false (and sets a reason) when that cannot be done.
    bool prepare() {
#if defined(_WIN32)
        hwnd = native_handle(window);
        for (int i = 0; i < 5 && GetForegroundWindow() != hwnd; ++i) {
            bring_to_front(hwnd);
            Sleep(100);
        }
        if (GetForegroundWindow() != hwnd) {
            abort_reason = "the test window is not the foreground window, so no key was sent "
                           "(keep other windows out of the way and run it again)";
            return false;
        }
        original_layout = GetKeyboardLayout(0);
        test_layout = !composes_letters(original_layout) ? original_layout : plain_layout();
        if (test_layout == nullptr) {
            skip_reason = "only Chinese, Japanese or Korean keyboards are installed; this test types plain keys";
            return false;
        }
        if (test_layout != original_layout) {
            std::printf("NOTE  switching this window from an input-method keyboard to a plain one for the test\n");
            PostMessageW(hwnd, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(test_layout));
        }
#else
        mv_surface_desc surface{};
        surface.struct_size = sizeof(surface);
        mv_window_get_surface(mv_ui_window_native(window), &surface);
        const auto xid = static_cast<Window>(reinterpret_cast<uintptr_t>(surface.native_window));
        XSetInputFocus(dpy, xid, RevertToParent, CurrentTime);
        XSync(dpy, False);
        key_a = XKeysymToKeycode(dpy, XK_a);
        key_back = XKeysymToKeycode(dpy, XK_BackSpace);
        if (key_a == 0 || key_back == 0) {
            abort_reason = "no keycode for 'a' or BackSpace on the X server";
            return false;
        }
#endif
        return true;
    }

    bool layout_ready() const {
#if defined(_WIN32)
        return GetKeyboardLayout(0) == test_layout;
#else
        return true;
#endif
    }

    void inject(bool type_a) {
        frames_before = frames();
        length_before = text_length();
        sent_ns = now_ns();
#if defined(_WIN32)
        send_key(type_a ? static_cast<WORD>('A') : static_cast<WORD>(VK_BACK));
#else
        const KeyCode code = type_a ? key_a : key_back;
        XTestFakeKeyEvent(dpy, code, True, CurrentTime);
        XTestFakeKeyEvent(dpy, code, False, CurrentTime);
        XFlush(dpy);
#endif
        step = Step::Waiting;
        step_until_ns = now_ns() + ms(2000);
    }

    static void tick(mv_app *, void *userdata) {
        auto &p = *static_cast<Probe *>(userdata);
        p.on_tick();
    }

    void on_tick() {
        const uint64_t now = now_ns();
        if (step_until_ns == 0) {
            step_until_ns = now + ms(400); // map, focus and first frames
        }
        switch (step) {
        case Step::Settle:
            if (now < step_until_ns) {
                return;
            }
            if (!prepare()) {
                if (!skip_reason.empty()) {
                    quit(77);
                } else {
                    aborted = true;
                    quit(1);
                }
                return;
            }
            step = Step::Layout;
            step_until_ns = now + ms(3000);
            return;
        case Step::Layout:
            if (layout_ready()) {
                step = Step::Idle;
                step_until_ns = now + ms(100);
            } else if (now > step_until_ns) {
                fail("the keyboard did not switch to a plain layout within 3 s");
            }
            return;
        case Step::Waiting: {
            const bool changed = text_length() != length_before;
            if (changed && frames() > frames_before) {
                mv_ui_frame_stats st{};
                st.struct_size = sizeof(st);
                mv_ui_window_get_frame_stats(window, &st);
                samples.push_back(static_cast<double>(st.last_present_ns - sent_ns) / 1.0e6);
                frame_ms.push_back(st.last_frame_ms);
                step = Step::Idle;
                step_until_ns = now + ms(20); // leave the loop idle between presses
            } else if (now > step_until_ns) {
                ++lost;
                std::printf("NOTE  press %zu (%s) lost: text length %zu -> %zu, frames %llu -> %llu\n",
                            samples.size() + 1, samples.size() % 2 == 0 ? "a" : "Backspace", length_before,
                            text_length(), static_cast<unsigned long long>(frames_before),
                            static_cast<unsigned long long>(frames()));
                step = Step::Idle;
                step_until_ns = now;
                if (lost > 3) {
                    fail("key presses did not reach the focused TextInput");
                }
            }
            return;
        }
        case Step::Idle:
            if (now < step_until_ns) {
                return;
            }
            if (static_cast<int>(samples.size()) >= kSamples) {
#if defined(_WIN32)
                restore_layout_now();
#endif
                step = Step::Restore;
                step_until_ns = now + ms(3000);
                return;
            }
#if defined(_WIN32)
            if (GetForegroundWindow() != hwnd) {
                fail("another window took the foreground during the test; no more keys sent");
                return;
            }
#endif
            inject(samples.size() % 2 == 0);
            return;
        case Step::Restore:
#if defined(_WIN32)
            if (GetKeyboardLayout(0) != original_layout && now < step_until_ns) {
                return;
            }
#endif
            quit(0);
            return;
        case Step::Done:
            return;
        }
    }
};

// Not a constant: MSVC /W4 rejects a constant if-condition.
bool enforce_budget() {
#if defined(MIYOV_BENCH_ENFORCE)
    return true;
#else
    return false;
#endif
}

double percentile(std::vector<double> v, double q) {
    std::sort(v.begin(), v.end());
    const size_t i = std::min(v.size() - 1, static_cast<size_t>(q * static_cast<double>(v.size() - 1) + 0.5));
    return v[i];
}

} // namespace

int main() {
#if !defined(_WIN32)
    if (std::getenv("MIYOV_TEST_PRIVATE_DISPLAY") == nullptr) {
        std::puts("SKIP  run through tests/native/x11_session.sh (private Xvfb only)");
        return 77;
    }
    setenv("MIYOV_WINDOW_BACKEND", "x11", 1);
    Display *dpy = XOpenDisplay(nullptr);
    if (dpy == nullptr) {
        std::puts("SKIP  no X display");
        return 77;
    }
    int ev_base = 0;
    int err_base = 0;
    int major = 0;
    int minor = 0;
    if (XTestQueryExtension(dpy, &ev_base, &err_base, &major, &minor) == False) {
        std::puts("SKIP  XTest extension missing");
        XCloseDisplay(dpy);
        return 77;
    }
#endif

    mv_app_desc adesc{};
    adesc.struct_size = sizeof(adesc);
    adesc.name = "MiyovUI latency test";
#if defined(_WIN32)
    adesc.chrome = MV_CHROME_WIN11;
#else
    adesc.chrome = MV_CHROME_LINUX;
#endif
    Probe p;
    if (mv_app_create(&adesc, &p.app) != MV_OK) {
        std::puts("FAIL  mv_app_create");
        return 1;
    }
    mv_ui_window_desc wdesc{};
    wdesc.struct_size = sizeof(wdesc);
    wdesc.title = "MiyovUI latency test";
    wdesc.width = 640;
    wdesc.height = 480;
    wdesc.chrome = MV_CHROME_APP_DEFAULT;
    if (mv_ui_window_create(p.app, &wdesc, &p.window) != MV_OK) {
        std::puts("FAIL  mv_ui_window_create");
        mv_app_destroy(p.app);
        return 1;
    }
    mv_widget *root = mv_ui_window_root(p.window);
    mv_widget *label = nullptr;
    mv_widget_create(root, MV_WIDGET_LABEL, &label);
    mv_widget_set_text(label, "Type here:");
    mv_widget_create(root, MV_WIDGET_TEXT_INPUT, &p.input);
    mv_widget_set_accessible_label(p.input, "Latency probe");
    mv_widget *list = nullptr;
    mv_widget_create(root, MV_WIDGET_LIST_VIEW, &list);
    mv_list_view_set_source(list, 10000, list_text, nullptr);
    mv_widget_set_size(list, -1.0f, 300.0f);
    mv_widget_focus(p.input);
#if !defined(_WIN32)
    p.dpy = dpy;
#endif

    mv_app_add_timer(p.app, 1, 1, Probe::tick, &p, &p.timer);
    const int32_t rc = mv_app_run(p.app);
    mv_app_remove_timer(p.app, p.timer);

    int failures = 0;
    if (!p.skip_reason.empty()) {
        std::printf("SKIP  %s\n", p.skip_reason.c_str());
        mv_app_destroy(p.app);
        return 77;
    }
    if (p.aborted) {
        std::printf("FAIL  %s\n", p.abort_reason.c_str());
        failures = 1;
    } else if (rc != 0 || p.samples.size() < static_cast<size_t>(kSamples)) {
        std::printf("FAIL  only %zu of %d samples (exit %d)\n", p.samples.size(), kSamples, static_cast<int>(rc));
        failures = 1;
    } else {
        std::vector<double> measured(p.samples.begin() + kWarmup, p.samples.end());
        const double median = percentile(measured, 0.5);
        const double p95 = percentile(measured, 0.95);
        const double worst = *std::max_element(measured.begin(), measured.end());
        std::printf("NOTE  OS input event to presented frame, %zu presses (after %d warm-up): "
                    "median %.2f ms, p95 %.2f ms, worst %.2f ms; %d press(es) lost\n",
                    measured.size(), kWarmup, median, p95, worst, p.lost);
        const auto at = static_cast<size_t>(std::max_element(p.samples.begin() + kWarmup, p.samples.end()) - p.samples.begin());
        std::printf("NOTE  of the worst press, layout, drawing and presenting took %.2f ms\n", p.frame_ms[at]);
        std::printf("NOTE  warm-up presses: %.2f ms, %.2f ms\n", p.samples[0], p.samples[1]);
        const bool enforced = enforce_budget();
        const bool ok = worst < kBudgetMs;
        if (enforced) {
            std::printf("%s  worst input latency %.2f ms < %.1f ms\n", ok ? "PASS" : "FAIL", worst, kBudgetMs);
            failures += ok ? 0 : 1;
        } else {
            std::printf("NOTE  budget %.1f ms %s (report only in this build)\n", kBudgetMs,
                        ok ? "met" : "NOT met");
        }
        char text[64] = {};
        mv_widget_get_text(p.input, text, sizeof(text));
        std::printf("%s  each typed 'a' was erased by the Backspace after it: the TextInput ends empty (\"%s\")\n", std::strlen(text) == 0 ? "PASS" : "FAIL",
                    text);
        failures += std::strlen(text) == 0 ? 0 : 1;
    }

    mv_app_destroy(p.app);
#if !defined(_WIN32)
    XCloseDisplay(dpy);
#endif
    std::printf("%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
