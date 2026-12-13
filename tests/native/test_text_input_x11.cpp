// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Text input on X11 through XIM, driven with XTest on a private Xvfb (run
// via x11_session.sh, never on your desktop):
//   - plain keys and Shift give VX_EVENT_TEXT_INPUT with the right text;
//   - a non-Latin keysym (Cyrillic) arrives as UTF-8;
//   - while text input is enabled, a dead key + letter is composed by the
//     input method (XIM local compose table) into one character, and the
//     dead key itself types nothing;
//   - control characters (Ctrl+A, Enter, Backspace) are not text;
//   - text input enable/disable and the caret rect are accepted.
// The test remaps a few spare keycodes of the private server, so the
// keyboard layout of a real session is never touched.

#include <vexel/vexel.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace {

struct State {
    std::string text;
    int compositions = 0;
    bool focused = false;
};

bool on_event(const vx_event *ev, void *userdata) {
    auto &st = *static_cast<State *>(userdata);
    if (ev->type == VX_EVENT_TEXT_INPUT) {
        st.text += ev->data.text.utf8;
    } else if (ev->type == VX_EVENT_IME_COMPOSITION) {
        ++st.compositions;
    } else if (ev->type == VX_EVENT_FOCUS) {
        st.focused = ev->data.focus.focused;
    }
    return true;
}

void pump_for(int ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        vx_wait_events(10);
    }
}

int failures = 0;

void check(bool ok, const std::string &what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    std::fflush(stdout);
    failures += ok ? 0 : 1;
}

// Our own XTest connection (the library's display is private to it).
class Keyboard {
  public:
    explicit Keyboard(Display *d) : d_(d) {
        int min_code = 0;
        int max_code = 0;
        XDisplayKeycodes(d_, &min_code, &max_code);
        max_code_ = max_code;
    }

    // Bind `sym` to a spare keycode near the top of the range.
    KeyCode bind(KeySym sym) {
        const KeyCode code = static_cast<KeyCode>(max_code_ - next_++);
        KeySym syms[2] = {sym, sym};
        XChangeKeyboardMapping(d_, code, 2, syms, 1);
        XSync(d_, False);
        return code;
    }

    void tap(KeyCode code, KeyCode modifier = 0) {
        if (modifier != 0) {
            XTestFakeKeyEvent(d_, modifier, True, CurrentTime);
        }
        XTestFakeKeyEvent(d_, code, True, CurrentTime);
        XTestFakeKeyEvent(d_, code, False, CurrentTime);
        if (modifier != 0) {
            XTestFakeKeyEvent(d_, modifier, False, CurrentTime);
        }
        XSync(d_, False);
        pump_for(40);
    }

    KeyCode code(KeySym sym) const { return XKeysymToKeycode(d_, sym); }

  private:
    Display *d_;
    int max_code_ = 255;
    int next_ = 1;
};

} // namespace

int ibus_test(vx_window *window, Display *dpy, State &st);

int main(int argc, char **argv) {
    if (std::getenv("VEXEL_TEST_PRIVATE_DISPLAY") == nullptr) {
        std::puts("SKIP  run through tests/native/x11_session.sh (private Xvfb only)");
        return 77;
    }
    const bool ibus = argc > 1 && std::strcmp(argv[1], "--ibus") == 0;
    if (!ibus) {
        // The local compose table, not a session IBus/Fcitx.
        setenv("XMODIFIERS", "@im=none", 1);
    }
    setenv("VEXEL_WINDOW_BACKEND", "x11", 1);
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

    vx_window_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.flags = VX_WINDOW_RESIZABLE;
    desc.title = "vexel text input test";
    desc.width = 400;
    desc.height = 200;
    vx_window *window = nullptr;
    if (vx_window_create(&desc, &window) != VX_OK) {
        std::puts("FAIL  vx_window_create");
        return 1;
    }
    State st;
    vx_window_set_event_callback(window, on_event, &st);
    vx_window_show(window);
    pump_for(300);
    vx_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    vx_window_get_surface(window, &surface);
    const auto xid = static_cast<Window>(reinterpret_cast<uintptr_t>(surface.native_window));
    XSetInputFocus(dpy, xid, RevertToParent, CurrentTime);
    XSync(dpy, False);
    pump_for(200);
    check(vx_window_is_focused(window), "window has keyboard focus on the private server");

    if (ibus) {
        const int rc = ibus_test(window, dpy, st);
        vx_window_destroy(window);
        XCloseDisplay(dpy);
        return rc;
    }

    Keyboard kb(dpy);
    const KeyCode shift = kb.code(XK_Shift_L);
    const KeyCode ctrl = kb.code(XK_Control_L);

    // 1. ASCII with Shift.
    st.text.clear();
    kb.tap(kb.code(XK_h));
    kb.tap(kb.code(XK_i), shift);
    kb.tap(kb.code(XK_space));
    kb.tap(kb.code(XK_1));
    check(st.text == "hI 1", "typed \"hI 1\" arrives as text (got \"" + st.text + "\")");

    // 2. Control keys are key events, not text.
    st.text.clear();
    kb.tap(kb.code(XK_a), ctrl);
    kb.tap(kb.code(XK_Return));
    kb.tap(kb.code(XK_BackSpace));
    check(st.text.empty(), "Ctrl+A, Enter and Backspace produce no text");

    // 3. Non-Latin keysym -> UTF-8.
    st.text.clear();
    const KeyCode cyr = kb.bind(XK_Cyrillic_ya);
    const KeyCode hira = kb.bind(0x10030A2); // U+30A2 KATAKANA LETTER A (Unicode keysym)
    pump_for(100);
    kb.tap(cyr);
    kb.tap(hira);
    check(st.text == "\xD1\x8F\xE3\x82\xA2", "Cyrillic and Katakana keysyms arrive as UTF-8");

    // 5. Text input state API.
    check(!vx_window_is_text_input_enabled(window), "text input starts disabled");
    check(vx_window_set_text_input_enabled(window, true) == VX_OK && vx_window_is_text_input_enabled(window),
          "text input can be enabled");
    const vx_rect caret{40.0f, 60.0f, 1.0f, 18.0f};
    check(vx_window_set_text_input_rect(window, &caret) == VX_OK, "caret rect accepted");
    st.text.clear();
    kb.tap(kb.code(XK_x));
    check(st.text == "x", "typing still works with text input enabled");
    char preedit[16] = "junk";
    int32_t cursor = 7;
    check(vx_window_get_ime_composition(window, preedit, sizeof(preedit), &cursor) == 0 &&
              preedit[0] == '\0' && cursor == -1,
          "no composition without a composing input method");
    // 6. Dead key composed by the input method (needs text input enabled,
    //    which gives the input context keyboard focus).
    st.text.clear();
    const KeyCode dead = kb.bind(XK_dead_acute);
    pump_for(100);
    kb.tap(dead);
    check(st.text.empty(), "a dead key alone types nothing");
    kb.tap(kb.code(XK_e));
    check(st.text == "\xC3\xA9", "dead_acute + e composes to U+00E9 (got \"" + st.text + "\")");

    vx_window_set_text_input_enabled(window, false);

    vx_window_destroy(window);
    XCloseDisplay(dpy);
    std::printf("%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}

// Pinyin through IBus (ibus-libpinyin) over XIM, started by
// tests/native/ibus_session.sh on the private server: "ni" shows up as a
// composition, Space commits a CJK character, Escape commits nothing,
// disabling text input drops the composition.
int ibus_test(vx_window *window, Display *dpy, State &st) {
    Keyboard kb(dpy);
    vx_window_set_text_input_enabled(window, true);
    const vx_rect caret{40.0f, 60.0f, 1.0f, 18.0f};
    vx_window_set_text_input_rect(window, &caret);
    pump_for(500);
    st.text.clear();
    st.compositions = 0;
    kb.tap(kb.code(XK_n));
    kb.tap(kb.code(XK_i));
    pump_for(500);
    char preedit[64] = {};
    int32_t cursor = -1;
    const size_t length = vx_window_get_ime_composition(window, preedit, sizeof(preedit), &cursor);
    check(st.compositions > 0, "IBus sends composition updates");
    check(length > 0 && st.text.empty(),
          std::string("\"ni\" is a composition, not committed text (preedit \"") + preedit + "\")");
    check(cursor >= 0 && static_cast<size_t>(cursor) <= length, "composition caret inside the string");
    kb.tap(kb.code(XK_space));
    pump_for(500);
    const bool cjk = st.text.size() >= 3 && static_cast<unsigned char>(st.text[0]) >= 0xE3U;
    check(cjk, "Space commits CJK text (got \"" + st.text + "\")");
    check(vx_window_get_ime_composition(window, preedit, sizeof(preedit), nullptr) == 0,
          "composition is empty after the commit");
    // Escape cancels a composition without committing.
    st.text.clear();
    kb.tap(kb.code(XK_h));
    kb.tap(kb.code(XK_a));
    pump_for(300);
    kb.tap(kb.code(XK_Escape));
    pump_for(1000);
    check(st.text.empty(), "Escape commits nothing");
    // ibus-x11 hides the preedit after Escape without telling XIM clients;
    // disabling text input below resets it on our side.
    if (vx_window_get_ime_composition(window, nullptr, 0, nullptr) != 0) {
        std::puts("NOTE  ibus-x11 did not report the cleared preedit after Escape");
    }
    // Disabled: the composition is dropped and keys bypass the input method.
    vx_window_set_text_input_enabled(window, false);
    pump_for(200);
    check(vx_window_get_ime_composition(window, nullptr, 0, nullptr) == 0,
          "disabling text input clears the composition");
    st.text.clear();
    kb.tap(kb.code(XK_n));
    check(st.text == "n", "with text input disabled, keys type directly (got \"" + st.text + "\")");
    std::printf("%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
