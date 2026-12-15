// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Real IME typing on Windows: the installed Microsoft Japanese IME and
// Microsoft Pinyin, driven with real key presses (SendInput), as a person
// types them:
//   Japanese  n i h o n g o  -> inline composition にほんご at the caret;
//             Space          -> converts to 日本語;
//             Space          -> the candidate list opens next to the caret
//                               (not at the top-left of the screen);
//             Enter          -> commits the selected conversion.
//   Pinyin    n i h a o      -> inline composition;
//             1              -> commits 你好.
// A keyboard that is listed but composes nothing (its "Basic typing"
// feature never downloaded) is skipped with that reason, except in CI.
// Each part runs only when that keyboard language is installed (an
// argument, "japanese" or "pinyin", runs just one) (Settings >
// Time & language > Language & region); otherwise it is skipped with a
// note, and with neither installed the test is skipped (exit code 77).
//
// VEXEL_TEST_REQUIRE_IME=1 (the "Windows IME typing" CI job, which installs
// both keyboards) turns every skip into a failure: both IMEs must be there,
// the window must reach the foreground, and the candidate list must be
// found.
//
// Input safety: keys are sent only while the test's own window is the
// foreground window, checked before every key. If another window takes the
// foreground, nothing more is sent and the test stops with "ABORT". Keep
// your hands off the keyboard and mouse while it runs (about 10 seconds).
// The keyboard layout is switched for the test's own window only (as the
// language bar does); it ends with the test's thread.

#include <vexel/vexel.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <imm.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

int failures = 0;

void check(bool ok, const std::string &what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    std::fflush(stdout);
    failures += ok ? 0 : 1;
}

// Watchdog: an IME call that never returns (a text service waiting on
// something) would otherwise only show up as a ctest timeout. Each step
// names itself; if one takes over 30 s the watchdog prints it and ends the
// process.
std::atomic<const char *> g_step{"start"};
std::atomic<long long> g_step_at{0};

long long now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void step(const char *name) {
    g_step.store(name);
    g_step_at.store(now_ms());
}

void start_watchdog() {
    step("start");
    std::thread([] {
        for (;;) {
            Sleep(1000);
            if (now_ms() - g_step_at.load() > 30000) {
                wchar_t cls[128] = {};
                if (HWND fg = GetForegroundWindow(); fg != nullptr) {
                    GetClassNameW(fg, cls, 128);
                }
                std::printf("FAIL  stuck for 30 s in step \"%s\" (foreground window class \"%ls\")\n",
                            g_step.load(), cls);
                std::fflush(stdout);
                ExitProcess(1);
            }
        }
    }).detach();
}

void note(const std::string &what) {
    std::printf("NOTE  %s\n", what.c_str());
    std::fflush(stdout);
}

struct State {
    std::string committed;
    std::string last_composition;
};

vx_window *g_window = nullptr;

bool on_event(const vx_event *ev, void *userdata) {
    auto &st = *static_cast<State *>(userdata);
    if (ev->type == VX_EVENT_TEXT_INPUT) {
        st.committed += ev->data.text.utf8;
    } else if (ev->type == VX_EVENT_IME_COMPOSITION) {
        char buf[256] = {};
        vx_window_get_ime_composition(g_window, buf, sizeof(buf), nullptr);
        if (buf[0] != '\0') {
            st.last_composition = buf;
        }
    }
    return true;
}

void pump_for(int ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        if (g_window != nullptr) {
            vx_wait_events(10);
        } else { // the plain control window: a bare message loop
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE) != FALSE) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
    }
}

std::string composition() {
    char buf[256] = {};
    vx_window_get_ime_composition(g_window, buf, sizeof(buf), nullptr);
    return buf;
}

HWND g_hwnd = nullptr;

[[noreturn]] void abort_input(HWND found) {
    wchar_t cls[128] = {};
    if (found != nullptr) {
        GetClassNameW(found, cls, 128);
    }
    std::printf("ABORT the test window is not in the foreground (window class \"%ls\" is), so no key was sent. "
                "Keep other windows and the keyboard alone while it runs, then run it again.\n",
                cls);
    std::fflush(stdout);
    std::exit(1);
}

// One key press and release, only into our own foreground window.
void key(WORD vk) {
    const HWND fg = GetForegroundWindow();
    if (fg != g_hwnd) {
        abort_input(fg);
    }
    INPUT in[2] = {};
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wVk = vk;
    in[0].ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    in[1] = in[0];
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
    pump_for(60);
}

void type_letters(const char *letters) {
    for (const char *p = letters; *p != 0; ++p) {
        key(static_cast<WORD>(*p >= 'a' && *p <= 'z' ? *p - 'a' + 'A' : *p));
    }
    pump_for(300);
}

void bring_to_front() {
    // The process that sent the last input may take the foreground; a mouse
    // move of zero pixels counts as input and changes nothing.
    INPUT nudge{};
    nudge.type = INPUT_MOUSE;
    nudge.mi.dwFlags = MOUSEEVENTF_MOVE;
    SendInput(1, &nudge, sizeof(INPUT));
    SetForegroundWindow(g_hwnd);
    BringWindowToTop(g_hwnd);
    SetFocus(g_hwnd);
    pump_for(300);
}

bool ime_required() {
    char v[4] = {};
    const DWORD n = GetEnvironmentVariableA("VEXEL_TEST_REQUIRE_IME", v, sizeof(v));
    return n == 1 && v[0] == '1';
}

HKL installed_layout(WORD language) {
    const int n = GetKeyboardLayoutList(0, nullptr);
    std::vector<HKL> list(static_cast<size_t>((std::max)(n, 0)));
    GetKeyboardLayoutList(n, list.data());
    for (HKL h : list) {
        if (LOWORD(reinterpret_cast<UINT_PTR>(h)) == language) {
            return h;
        }
    }
    return nullptr;
}

std::set<HWND> visible_top_level_windows() {
    std::set<HWND> out;
    EnumWindows(
        [](HWND h, LPARAM lp) -> BOOL {
            if (IsWindowVisible(h) != FALSE) {
                reinterpret_cast<std::set<HWND> *>(lp)->insert(h);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&out));
    return out;
}

// Switches this thread's keyboard the way the language bar does: a
// WM_INPUTLANGCHANGEREQUEST to our own window, handled by DefWindowProc,
// while we keep pumping messages. A direct ActivateKeyboardLayout call can
// block for good on a text service (Microsoft Pinyin on a fresh profile)
// that needs this thread's message loop to finish switching.
bool switch_layout(HKL hkl) {
    PostMessageW(g_hwnd, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(hkl));
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (std::chrono::steady_clock::now() < end) {
        pump_for(20);
        if (GetKeyboardLayout(0) == hkl) {
            pump_for(200);
            return true;
        }
    }
    return false;
}

// Turns the IME on in its native mode (hiragana / Chinese).
void open_ime() {
    HIMC imc = ImmGetContext(g_hwnd);
    if (imc != nullptr) {
        ImmSetOpenStatus(imc, TRUE);
        DWORD conversion = 0;
        DWORD sentence = 0;
        ImmGetConversionStatus(imc, &conversion, &sentence);
        ImmSetConversionStatus(imc, conversion | IME_CMODE_NATIVE | IME_CMODE_FULLSHAPE, sentence);
        ImmReleaseContext(g_hwnd, imc);
    }
    pump_for(200);
}

// Where we asked the IME to put its windows: the caret, in client pixels.
void check_ime_placement(const vx_rect &caret, float scale, const char *ime) {
    HIMC imc = ImmGetContext(g_hwnd);
    if (imc == nullptr) {
        check(false, std::string(ime) + ": input context while composing");
        return;
    }
    COMPOSITIONFORM cf{};
    ImmGetCompositionWindow(imc, &cf);
    const LONG x = std::lround(caret.x * scale);
    const LONG y = std::lround(caret.y * scale);
    check(std::labs(cf.ptCurrentPos.x - x) <= 1 && std::labs(cf.ptCurrentPos.y - y) <= 1,
          std::string(ime) + ": composition placed at the caret");
    CANDIDATEFORM cand{};
    ImmGetCandidateWindow(imc, 0, &cand);
    check(cand.dwStyle == CFS_EXCLUDE && std::labs(cand.rcArea.left - x) <= 1 && std::labs(cand.rcArea.top - y) <= 1,
          std::string(ime) + ": candidate window anchored at the caret");
    ImmReleaseContext(g_hwnd, imc);
}

} // namespace

// Control run for the CI job, "japanese-plain": the same Japanese typing
// in a bare Win32 window (DefWindowProc only, no VexelUI), then
// DestroyWindow. If this hangs as well, the hang is the IME or the
// machine, not VexelUI's window.
LRESULT CALLBACK plain_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int plain_japanese(HKL japanese) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = plain_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"VexelImePlainWindow";
    RegisterClassW(&wc);
    g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"Plain IME control window", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                             100, 100, 520, 220, nullptr, nullptr, wc.hInstance, nullptr);
    check(g_hwnd != nullptr, "plain window: created");
    if (g_hwnd == nullptr) {
        return 1;
    }
    bring_to_front();
    if (GetForegroundWindow() != g_hwnd) {
        std::puts("FAIL  plain window: could not reach the foreground");
        return 1;
    }
    step("plain window: switch the keyboard");
    check(switch_layout(japanese), "plain window: keyboard switched to the Microsoft IME");
    step("plain window: turn the IME on");
    open_ime();
    step("plain window: type nihongo, Space, Space, Enter");
    type_letters("nihongo");
    key(VK_SPACE);
    pump_for(300);
    key(VK_SPACE);
    pump_for(600);
    key(VK_UP);
    pump_for(300);
    key(VK_RETURN);
    pump_for(400);
    step("plain window: turn the IME off");
    if (HIMC imc = ImmGetContext(g_hwnd); imc != nullptr) {
        ImmSetOpenStatus(imc, FALSE);
        ImmReleaseContext(g_hwnd, imc);
    }
    step("plain window: DestroyWindow");
    DestroyWindow(g_hwnd);
    check(true, "plain window: DestroyWindow returned");
    std::printf("%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}

int main(int argc, char **argv) {
    // Optional argument: "japanese" or "pinyin" runs only that part.
    const std::string only = argc > 1 ? argv[1] : "";
    const bool run_japanese = only.empty() || only == "japanese";
    const bool run_pinyin = only.empty() || only == "pinyin";
    start_watchdog();
    const HKL japanese = installed_layout(0x0411);
    const HKL chinese = installed_layout(0x0804);
    const bool required = ime_required();
    if (required && ((run_japanese && japanese == nullptr) || (run_pinyin && chinese == nullptr))) {
        std::printf("FAIL  VEXEL_TEST_REQUIRE_IME=1 but Japanese %s and Chinese (Simplified) %s\n",
                    japanese != nullptr ? "is installed" : "is NOT installed",
                    chinese != nullptr ? "is installed" : "is NOT installed");
        return 1;
    }
    if (only == "japanese-plain") {
        if (japanese == nullptr) {
            std::puts("SKIP  Japanese is not installed");
            return 77;
        }
        return plain_japanese(japanese);
    }
    if (japanese == nullptr && chinese == nullptr) {
        std::puts("SKIP  neither Japanese nor Chinese (Simplified) is installed as a keyboard language");
        return 77;
    }

    vx_window_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.title = "VexelUI IME typing test";
    desc.width = 520;
    desc.height = 220;
    if (vx_window_create(&desc, &g_window) != VX_OK) {
        std::puts("FAIL  vx_window_create");
        return 1;
    }
    State st;
    vx_window_set_event_callback(g_window, on_event, &st);
    vx_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    vx_window_get_surface(g_window, &surface);
    g_hwnd = static_cast<HWND>(surface.native_window);
    const float scale = vx_window_get_dpi_scale(g_window);
    vx_window_set_text_input_enabled(g_window, true);
    const vx_rect caret{60.0f, 80.0f, 1.0f, 20.0f};
    vx_window_set_text_input_rect(g_window, &caret);
    bring_to_front();
    if (GetForegroundWindow() != g_hwnd) {
        std::printf("%s  could not bring the test window to the foreground (is the screen locked?)\n",
                    required ? "FAIL" : "SKIP");
        vx_window_destroy(g_window);
        return required ? 1 : 77;
    }

    // Windows shares one input method between all apps unless "Let me use
    // a different input method for each app window" is on, so a switch made
    // here outlives the test: put the keyboard back afterwards.
    const HKL original_layout = GetKeyboardLayout(0);

    int parts_run = 0;     // IMEs that composed text
    int parts_skipped = 0; // listed but not usable (outside CI only)

    // ---- Chinese (Microsoft Pinyin) ---------------------------------------------
    if (chinese != nullptr && run_pinyin) {
        step("Pinyin: switch the keyboard");
        check(switch_layout(chinese), "Pinyin: keyboard switched to Microsoft Pinyin");
        step("Pinyin: turn the IME on");
        open_ime();
        step("Pinyin: type nihao");
        st = State{};
        type_letters("nihao");
        const std::string pre = composition();
        if (pre.empty() && !required) {
            // Listed in Language settings but not usable: typically the
            // language's "Basic typing" feature never downloaded.
            std::printf("SKIP  Pinyin: the keyboard is listed but typing nihao composes nothing (got \"%s\"). "
                        "Its Basic typing feature is probably not installed (Settings > Time & language > "
                        "Language & region > Chinese (Simplified) > Language options).\n",
                        st.committed.c_str());
            ++parts_skipped;
        } else {
            ++parts_run;
            check(!pre.empty() && st.committed.empty(),
                  "Pinyin: typing nihao composes inline (got \"" + pre + "\")");
        }
        if (!pre.empty()) {
            check_ime_placement(caret, scale, "Pinyin");
            step("Pinyin: 1 picks the first candidate");
            key('1');
            pump_for(400);
            check(st.committed == "\xE4\xBD\xA0\xE5\xA5\xBD" && composition().empty(),
                  "Pinyin: 1 picks \xE4\xBD\xA0\xE5\xA5\xBD from the candidate list (got \"" + st.committed + "\")");
        }
        step("Pinyin: turn the IME off");
        if (HIMC imc = ImmGetContext(g_hwnd); imc != nullptr) {
            ImmSetOpenStatus(imc, FALSE);
            ImmReleaseContext(g_hwnd, imc);
        }
        // Japanese (next) switches again; switching away from it can hang,
        // so the original keyboard comes back here only when it does not run.
        if (!(japanese != nullptr && run_japanese) && original_layout != chinese) {
            step("Pinyin: switch back to the original keyboard");
            check(switch_layout(original_layout), "Pinyin: the original keyboard is back");
        }
    } else if (run_pinyin) {
        note("Chinese (Simplified) keyboard language not installed: Pinyin part skipped");
    }

    // ---- Japanese ------------------------------------------------------------
    if (japanese != nullptr && run_japanese) {
        step("Japanese: switch the keyboard");
        check(switch_layout(japanese), "Japanese: keyboard switched to the Microsoft IME");
        step("Japanese: turn the IME on");
        open_ime();
        step("Japanese: type nihongo");
        st = State{};
        type_letters("nihongo");
        const std::string reading = composition();
        if (reading.empty() && !required) {
            std::printf("SKIP  Japanese: the keyboard is listed but typing nihongo composes nothing (got \"%s\"). "
                        "Its Basic typing feature is probably not installed (Settings > Time & language > "
                        "Language & region > Japanese > Language options).\n",
                        st.committed.c_str());
            ++parts_skipped;
        } else {
            ++parts_run;
        }
        if (!reading.empty() || required) {
            check(reading == "\xE3\x81\xAB\xE3\x81\xBB\xE3\x82\x93\xE3\x81\x94",
                  "Japanese: typing nihongo composes \xE3\x81\xAB\xE3\x81\xBB\xE3\x82\x93\xE3\x81\x94 inline (got \"" +
                      reading + "\")");
            check(st.committed.empty(), "Japanese: nothing is committed while composing");
        }
        if (!reading.empty()) {
            check_ime_placement(caret, scale, "Japanese");
            step("Japanese: Space converts");
            key(VK_SPACE);
            pump_for(300);
            const std::string converted = composition();
            check(converted == "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E",
                  "Japanese: Space converts to \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E (got \"" + converted + "\")");

            // Second Space opens the candidate list: a window that was not
            // visible before, next to the caret.
            const std::set<HWND> before = visible_top_level_windows();
            key(VK_SPACE);
            pump_for(600);
            POINT origin{0, 0};
            ClientToScreen(g_hwnd, &origin);
            const LONG cx = origin.x + std::lround(caret.x * scale);
            const LONG cy = origin.y + std::lround((caret.y + caret.height) * scale);
            bool found = false;
            bool close_to_caret = false;
            RECT where{};
            for (HWND h : visible_top_level_windows()) {
                if (before.count(h) != 0 || h == g_hwnd) {
                    continue;
                }
                RECT r{};
                GetWindowRect(h, &r);
                if (r.right - r.left < 20 || r.bottom - r.top < 20) {
                    continue;
                }
                found = true;
                where = r;
                // Below the caret (or above it when there is no room), and
                // horizontally around it.
                const bool x_ok = r.left >= cx - 80 && r.left <= cx + 300;
                const bool y_ok = (r.top >= cy - 10 && r.top <= cy + 120) ||
                                  (r.bottom <= cy && r.bottom >= cy - std::lround(caret.height * scale) - 120);
                close_to_caret = close_to_caret || (x_ok && y_ok);
            }
            if (found) {
                char msg[200];
                std::snprintf(msg, sizeof(msg),
                              "Japanese: the candidate list opens next to the caret (list at %ld,%ld, caret at %ld,%ld)",
                              where.left, where.top, cx, cy);
                check(close_to_caret, msg);
            } else if (required) {
                check(false, "Japanese: the candidate list appeared after the second Space");
            } else {
                note("Japanese: no new candidate window appeared after the second Space (this IME version "
                     "may show it later or inside another window); look at it by hand");
            }
            // The second Space moved the selection to the next candidate. Go
            // back up to the first one before committing: the IME learns
            // what is committed, and the next run (same user profile) must
            // see 日本語 first again.
            if (composition() != converted) {
                step("Japanese: Up selects the first candidate");
                key(VK_UP);
                pump_for(300);
            }
            const std::string selected = composition();
            step("Japanese: Enter commits");
            key(VK_RETURN);
            pump_for(400);
            check(!st.committed.empty() && st.committed == selected && composition().empty(),
                  "Japanese: Enter commits the selected conversion (got \"" + st.committed + "\")");
            check(st.committed == converted,
                  "Japanese: the committed text is the first candidate " + converted + " (got \"" + st.committed +
                      "\")");
        }
        // Leave the IME off so the next part starts clean.
        step("Japanese: turn the IME off");
        if (HIMC imc = ImmGetContext(g_hwnd); imc != nullptr) {
            ImmSetOpenStatus(imc, FALSE);
            ImmReleaseContext(g_hwnd, imc);
        }
    } else if (run_japanese) {
        note("Japanese keyboard language not installed: Japanese part skipped");
    }

    // After Japanese the keyboard stays as it is: switching away from the
    // Microsoft Japanese IME after typing never returned on the CI runner
    // (Windows Server 2022), so Pinyin runs first and nothing is switched
    // after Japanese. Where Windows shares the input method between apps,
    // switch back with Win+Space; native.latency.win32 switches its own
    // window to a plain keyboard either way.
    std::printf("%d check(s) failed\n", failures);
    const int exit_code = failures != 0 ? 1 : (parts_run == 0 && parts_skipped > 0 ? 77 : 0);
    std::fflush(stdout);
    if (japanese != nullptr && run_japanese) {
        // After Japanese typing, DestroyWindow never returns on the CI
        // runner (Windows Server 2022): the Microsoft Japanese IME blocks
        // while it detaches from the window. A bare Win32 window with
        // DefWindowProc only hangs the same way ("japanese-plain" mode), so
        // it is the IME, not VexelUI. End the process instead; Windows
        // frees the window with it.
        note("window left to process exit (the Japanese IME can block DestroyWindow)");
        ExitProcess(static_cast<UINT>(exit_code));
    }
    step("destroy the window");
    vx_window_destroy(g_window);
    return exit_code;
}
