// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Text input on Win32. Nothing here is sent to the desktop: characters are
// posted straight to the test's own window (WM_CHAR, as TranslateMessage
// produces them), and IME compositions are set on the window's own input
// context with ImmSetCompositionStringW.
//   - WM_CHAR text, including a surrogate pair (emoji), becomes
//     MV_EVENT_TEXT_INPUT; control characters do not;
//   - with an IME (Japanese, Chinese or Korean) available, a composition
//     string shows up through MV_EVENT_IME_COMPOSITION and completing it
//     commits the text; disabling text input detaches the IME.
// The IME part needs an IME keyboard layout. It uses the active one when it
// is an IME; with MIYOV_TEST_LOAD_IME=1 (CI) it loads the Microsoft Japanese
// IME for this thread. Otherwise that part is skipped with a note.

#include <miyov/miyov.h>

#include <windows.h>
#include <imm.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

struct State {
    std::string text;
    int compositions = 0;
};

bool on_event(const mv_event *ev, void *userdata) {
    auto &st = *static_cast<State *>(userdata);
    if (ev->type == MV_EVENT_TEXT_INPUT) {
        st.text += ev->data.text.utf8;
    } else if (ev->type == MV_EVENT_IME_COMPOSITION) {
        ++st.compositions;
    }
    return true;
}

void pump_for(int ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        mv_wait_events(10);
    }
}

int failures = 0;

bool load_ime_allowed() {
    char *value = nullptr;
    size_t length = 0;
    const bool set = _dupenv_s(&value, &length, "MIYOV_TEST_LOAD_IME") == 0 && value != nullptr &&
                     std::strcmp(value, "1") == 0;
    std::free(value);
    return set;
}

void check(bool ok, const std::string &what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    std::fflush(stdout);
    failures += ok ? 0 : 1;
}

void note(const std::string &what) {
    std::printf("NOTE  %s\n", what.c_str());
    std::fflush(stdout);
}

void post_chars(HWND hwnd, const wchar_t *text) {
    for (const wchar_t *p = text; *p != 0; ++p) {
        PostMessageW(hwnd, WM_CHAR, static_cast<WPARAM>(*p), 1);
    }
    pump_for(100);
}

std::string composition(mv_window *window, int32_t *cursor = nullptr) {
    char buf[128] = {};
    mv_window_get_ime_composition(window, buf, sizeof(buf), cursor);
    return buf;
}

} // namespace

int main() {
    mv_window_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.title = "miyov text input test";
    desc.width = 400;
    desc.height = 200;
    desc.flags = MV_WINDOW_RESIZABLE;
    mv_window *window = nullptr;
    if (mv_window_create(&desc, &window) != MV_OK) {
        std::puts("FAIL  mv_window_create");
        return 1;
    }
    State st;
    mv_window_set_event_callback(window, on_event, &st);
    mv_window_show(window);
    pump_for(200);
    mv_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    mv_window_get_surface(window, &surface);
    const HWND hwnd = static_cast<HWND>(surface.native_window);

    // 1. WM_CHAR -> text, with a surrogate pair and control characters.
    post_chars(hwnd, L"Héя你");
    post_chars(hwnd, L"\U0001F600"); // two WM_CHARs: high then low surrogate
    post_chars(hwnd, L"\b\r\t\x1b");
    check(st.text == "H\xC3\xA9\xD1\x8F\xE4\xBD\xA0\xF0\x9F\x98\x80",
          "WM_CHAR text (Latin, Cyrillic, CJK, emoji pair) arrives as UTF-8, control characters do not");

    // 2. Text input state.
    check(!mv_window_is_text_input_enabled(window), "text input starts disabled");
    check(ImmGetContext(hwnd) == nullptr, "no IME context while text input is disabled");
    mv_window_set_text_input_enabled(window, true);
    const mv_rect caret{40.0f, 60.0f, 1.0f, 18.0f};
    check(mv_window_set_text_input_rect(window, &caret) == MV_OK, "caret rect accepted");
    HIMC imc = ImmGetContext(hwnd);
    check(imc != nullptr, "IME context attached while text input is enabled");

    // 3. A real composition, when an IME is available.
    HKL layout = GetKeyboardLayout(0);
    HKL loaded = nullptr;
    if (ImmIsIME(layout) == FALSE && load_ime_allowed()) {
        loaded = LoadKeyboardLayoutW(L"00000411", KLF_ACTIVATE); // Japanese (this thread)
        layout = GetKeyboardLayout(0);
    }
    if (imc != nullptr && ImmIsIME(layout) != FALSE) {
        ImmSetOpenStatus(imc, TRUE);
        const wchar_t *reading = L"にほん"; // にほん
        const BOOL set = ImmSetCompositionStringW(imc, SCS_SETSTR, const_cast<wchar_t *>(reading),
                                                  static_cast<DWORD>(std::wcslen(reading) * sizeof(wchar_t)),
                                                  nullptr, 0);
        pump_for(300);
        if (set == FALSE) {
            note("this IME does not accept ImmSetCompositionStringW: composition part skipped");
        } else {
            int32_t cursor = -2;
            const std::string pre = composition(window, &cursor);
            check(st.compositions > 0 && pre == "\xE3\x81\xAB\xE3\x81\xBB\xE3\x82\x93",
                  "composition string arrives as MV_EVENT_IME_COMPOSITION (got \"" + pre + "\")");
            check(cursor >= -1 && cursor <= static_cast<int32_t>(pre.size()), "composition caret in range");
            st.text.clear();
            ImmNotifyIME(imc, NI_COMPOSITIONSTR, CPS_COMPLETE, 0);
            pump_for(300);
            check(!st.text.empty() && composition(window).empty(),
                  "completing the composition commits text (got \"" + st.text + "\") and clears it");
            // Cancel: nothing is committed.
            ImmSetCompositionStringW(imc, SCS_SETSTR, const_cast<wchar_t *>(reading),
                                     static_cast<DWORD>(std::wcslen(reading) * sizeof(wchar_t)), nullptr, 0);
            pump_for(200);
            st.text.clear();
            ImmNotifyIME(imc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
            pump_for(300);
            check(st.text.empty() && composition(window).empty(), "cancelling commits nothing");
        }
    } else {
        note("no IME keyboard layout active: composition part skipped "
             "(set MIYOV_TEST_LOAD_IME=1 to load the Japanese IME for this thread)");
    }
    if (imc != nullptr) {
        ImmReleaseContext(hwnd, imc);
    }
    if (loaded != nullptr) {
        UnloadKeyboardLayout(loaded);
    }

    // 4. Disable: context detached, composition cleared, WM_CHAR still works.
    mv_window_set_text_input_enabled(window, false);
    pump_for(100);
    check(ImmGetContext(hwnd) == nullptr && composition(window).empty(),
          "disabling text input detaches the IME and clears the composition");
    st.text.clear();
    post_chars(hwnd, L"ok");
    check(st.text == "ok", "typed text still arrives with text input disabled");

    mv_window_destroy(window);
    std::printf("%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
