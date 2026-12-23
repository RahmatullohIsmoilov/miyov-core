// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Text input on Wayland, under a private headless sway started by
// wayland_session.sh (never your desktop). The test owns a second Wayland
// connection with two helpers that sway offers to clients:
//   - a virtual keyboard (zwp_virtual_keyboard_v1) with an xkb keymap of
//     three layouts, us / ru / us(intl), typing into the focused window;
//   - an input method (zwp_input_method_v2), standing in for IBus or Fcitx,
//     that sees text-input-v3 activate/deactivate and sends preedit and
//     commit strings.
// Checks:
//   - typed keys become MV_EVENT_TEXT_INPUT through xkbcommon (Shift, a
//     Cyrillic layout group, a dead key composed with the locale compose
//     table), and Ctrl+A / Enter / Backspace are not text;
//   - a held key auto-repeats (client-side timer) and stops on release;
//   - the input method is activated only while text input is enabled;
//   - preedit becomes MV_EVENT_IME_COMPOSITION, a commit becomes text and
//     ends the composition, disabling text input ends a composition.

#include <miyov/miyov.h>

#include "input-method-unstable-v2-client-protocol.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"

#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include <sys/mman.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

struct State {
    mv_window *window = nullptr;
    mv_canvas *canvas = nullptr; // a surface needs a buffer before sway maps and focuses it
    std::string text;
    int compositions = 0;
    int key_presses = 0;
    int key_repeats = 0;
};

bool on_event(const mv_event *ev, void *userdata) {
    auto &st = *static_cast<State *>(userdata);
    if (ev->type == MV_EVENT_TEXT_INPUT) {
        st.text += ev->data.text.utf8;
    } else if (ev->type == MV_EVENT_IME_COMPOSITION) {
        ++st.compositions;
    } else if (ev->type == MV_EVENT_RESIZE && st.canvas != nullptr) {
        mv_surface_desc surface{};
        surface.struct_size = sizeof(surface);
        mv_window_get_surface(st.window, &surface);
        mv_canvas_resize(st.canvas, &surface);
    } else if (ev->type == MV_EVENT_PAINT && st.canvas != nullptr) {
        if (mv_canvas_begin_frame(st.canvas, &ev->data.paint.damage) == MV_OK) {
            mv_canvas_clear(st.canvas, mv_color{1.0f, 1.0f, 1.0f, 1.0f});
            mv_canvas_end_frame(st.canvas);
        }
    } else if (ev->type == MV_EVENT_KEY && ev->data.key.pressed) {
        ++st.key_presses;
        st.key_repeats += ev->data.key.repeat ? 1 : 0;
    }
    return true;
}

int failures = 0;

void check(bool ok, const std::string &what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    std::fflush(stdout);
    failures += ok ? 0 : 1;
}

uint32_t now_ms() {
    return static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count());
}

// evdev key codes used below.
enum : uint32_t {
    KEY_1 = 2, KEY_BACKSPACE = 14, KEY_E = 18, KEY_I = 23, KEY_ENTER = 28, KEY_LEFTCTRL = 29,
    KEY_A = 30, KEY_H = 35, KEY_Z = 44, KEY_APOSTROPHE = 40, KEY_LEFTSHIFT = 42, KEY_X = 45, KEY_N = 49, KEY_O = 24,
    KEY_SPACE = 57
};

// The test's own connection: virtual keyboard + input method.
class Helper {
  public:
    ~Helper() {
        if (im_ != nullptr) {
            zwp_input_method_v2_destroy(im_);
        }
        if (im_manager_ != nullptr) {
            zwp_input_method_manager_v2_destroy(im_manager_);
        }
        if (kb_ != nullptr) {
            zwp_virtual_keyboard_v1_destroy(kb_);
        }
        if (kb_manager_ != nullptr) {
            zwp_virtual_keyboard_manager_v1_destroy(kb_manager_);
        }
        if (seat_ != nullptr) {
            wl_seat_destroy(seat_);
        }
        if (registry_ != nullptr) {
            wl_registry_destroy(registry_);
        }
        if (display_ != nullptr) {
            wl_display_disconnect(display_);
        }
        if (keymap_ != nullptr) {
            xkb_keymap_unref(keymap_);
        }
        if (xkb_ != nullptr) {
            xkb_context_unref(xkb_);
        }
    }

    bool open() {
        display_ = wl_display_connect(nullptr);
        if (display_ == nullptr) {
            return false;
        }
        registry_ = wl_display_get_registry(display_);
        static const wl_registry_listener listener = {
            .global = [](void *data, wl_registry *r, uint32_t name, const char *iface, uint32_t) {
                auto *self = static_cast<Helper *>(data);
                if (std::strcmp(iface, wl_seat_interface.name) == 0 && self->seat_ == nullptr) {
                    self->seat_ = static_cast<wl_seat *>(wl_registry_bind(r, name, &wl_seat_interface, 1));
                } else if (std::strcmp(iface, zwp_virtual_keyboard_manager_v1_interface.name) == 0) {
                    self->kb_manager_ = static_cast<zwp_virtual_keyboard_manager_v1 *>(
                        wl_registry_bind(r, name, &zwp_virtual_keyboard_manager_v1_interface, 1));
                } else if (std::strcmp(iface, zwp_input_method_manager_v2_interface.name) == 0) {
                    self->im_manager_ = static_cast<zwp_input_method_manager_v2 *>(
                        wl_registry_bind(r, name, &zwp_input_method_manager_v2_interface, 1));
                }
            },
            .global_remove = [](void *, wl_registry *, uint32_t) {},
        };
        wl_registry_add_listener(registry_, &listener, this);
        wl_display_roundtrip(display_);
        return seat_ != nullptr && kb_manager_ != nullptr && im_manager_ != nullptr;
    }

    bool create_keyboard() {
        xkb_ = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
        const xkb_rule_names names{"evdev", "pc105", "us,ru,us", ",,intl", ""};
        keymap_ = xkb_keymap_new_from_names(xkb_, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
        if (keymap_ == nullptr) {
            return false;
        }
        char *text = xkb_keymap_get_as_string(keymap_, XKB_KEYMAP_FORMAT_TEXT_V1);
        const size_t size = std::strlen(text) + 1;
        const int fd = memfd_create("miyov-test-keymap", MFD_CLOEXEC);
        bool ok = fd >= 0 && ftruncate(fd, static_cast<off_t>(size)) == 0 &&
                  write(fd, text, size) == static_cast<ssize_t>(size);
        std::free(text);
        if (!ok) {
            return false;
        }
        kb_ = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(kb_manager_, seat_);
        zwp_virtual_keyboard_v1_keymap(kb_, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, static_cast<uint32_t>(size));
        close(fd);
        wl_display_roundtrip(display_);
        return true;
    }

    void modifiers(uint32_t depressed, uint32_t group) {
        zwp_virtual_keyboard_v1_modifiers(kb_, depressed, 0, 0, group);
        flush();
    }
    void key(uint32_t code, bool pressed) {
        zwp_virtual_keyboard_v1_key(kb_, now_ms(), code,
                                    pressed ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
        flush();
    }

    void create_input_method() {
        static const zwp_input_method_v2_listener listener = {
            .activate = [](void *data, zwp_input_method_v2 *) { static_cast<Helper *>(data)->pending_active_ = true; },
            .deactivate = [](void *data, zwp_input_method_v2 *) {
                static_cast<Helper *>(data)->pending_active_ = false;
            },
            .surrounding_text = [](void *, zwp_input_method_v2 *, const char *, uint32_t, uint32_t) {},
            .text_change_cause = [](void *, zwp_input_method_v2 *, uint32_t) {},
            .content_type = [](void *, zwp_input_method_v2 *, uint32_t, uint32_t) {},
            .done = [](void *data, zwp_input_method_v2 *) {
                auto *self = static_cast<Helper *>(data);
                ++self->serial_;
                self->active = self->pending_active_;
            },
            .unavailable = [](void *data, zwp_input_method_v2 *) { static_cast<Helper *>(data)->unavailable = true; },
        };
        im_ = zwp_input_method_manager_v2_get_input_method(im_manager_, seat_);
        zwp_input_method_v2_add_listener(im_, &listener, this);
        wl_display_roundtrip(display_);
    }

    void preedit(const char *text, int32_t cursor) {
        zwp_input_method_v2_set_preedit_string(im_, text, cursor, cursor);
        zwp_input_method_v2_commit(im_, serial_);
        flush();
    }
    void commit(const char *text) {
        zwp_input_method_v2_commit_string(im_, text);
        zwp_input_method_v2_commit(im_, serial_);
        flush();
    }

    void flush() { wl_display_flush(display_); }
    void dispatch() {
        wl_display_flush(display_);
        wl_display_roundtrip(display_);
    }

    bool active = false;
    bool unavailable = false;

  private:
    wl_display *display_ = nullptr;
    wl_registry *registry_ = nullptr;
    wl_seat *seat_ = nullptr;
    zwp_virtual_keyboard_manager_v1 *kb_manager_ = nullptr;
    zwp_virtual_keyboard_v1 *kb_ = nullptr;
    zwp_input_method_manager_v2 *im_manager_ = nullptr;
    zwp_input_method_v2 *im_ = nullptr;
    xkb_context *xkb_ = nullptr;
    xkb_keymap *keymap_ = nullptr;
    bool pending_active_ = false;
    uint32_t serial_ = 0;
};

Helper *g_helper = nullptr;

void pump_for(int ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        mv_wait_events(5);
        g_helper->dispatch();
    }
}

void tap(Helper &h, uint32_t code) {
    h.key(code, true);
    h.key(code, false);
    pump_for(40);
}

std::string composition(mv_window *w, int32_t *cursor = nullptr) {
    char buf[64] = {};
    mv_window_get_ime_composition(w, buf, sizeof(buf), cursor);
    return buf;
}

} // namespace

// --fcitx: a real Fcitx 5 (started by fcitx5_session.sh inside this sway)
// is the input method instead of the stand-in: "nihao" typed on the
// virtual keyboard composes, Space commits 你好, and disabling text input
// lets keys through again. Its candidate popup (an input-popup surface
// placed by sway) is not visible to other clients, so its position is
// checked on X11 only.
int fcitx_test(Helper &helper, mv_window *window, State &st) {
    mv_window_set_text_input_enabled(window, true);
    const mv_rect caret{40.0f, 60.0f, 1.0f, 18.0f};
    mv_window_set_text_input_rect(window, &caret);
    pump_for(500);
    st.text.clear();
    st.compositions = 0;
    for (uint32_t k : {uint32_t{KEY_N}, uint32_t{KEY_I}, uint32_t{KEY_H}, uint32_t{KEY_A}, uint32_t{KEY_O}}) {
        tap(helper, k);
    }
    pump_for(700);
    const std::string pre = composition(window);
    check(st.compositions > 0 && !pre.empty() && st.text.empty(),
          "Fcitx 5: \"nihao\" is a composition, not committed text (preedit \"" + pre + "\")");
    tap(helper, KEY_SPACE);
    pump_for(500);
    check(st.text == "\xE4\xBD\xA0\xE5\xA5\xBD", "Fcitx 5: Space commits \xE4\xBD\xA0\xE5\xA5\xBD (got \"" + st.text + "\")");
    check(composition(window).empty(), "Fcitx 5: composition is empty after the commit");
    mv_window_set_text_input_enabled(window, false);
    pump_for(300);
    st.text.clear();
    tap(helper, KEY_N);
    pump_for(200);
    check(st.text == "n", "Fcitx 5: with text input disabled, keys type directly (got \"" + st.text + "\")");
    return 0;
}

int main(int argc, char **argv) {
    const bool fcitx = argc > 1 && std::strcmp(argv[1], "--fcitx") == 0;
    if (std::getenv("MIYOV_TEST_PRIVATE_DISPLAY") == nullptr) {
        std::puts("SKIP  run through tests/native/wayland_session.sh (private compositor only)");
        return 77;
    }
    Helper helper;
    g_helper = &helper;
    if (!helper.open()) {
        std::puts("SKIP  compositor lacks a seat, virtual keyboard or input method v2 (needs sway)");
        return 77;
    }
    check(helper.create_keyboard(), "virtual keyboard with us,ru,us(intl) keymap");

    mv_window_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.flags = MV_WINDOW_RESIZABLE;
    desc.title = "miyov text input test";
    desc.width = 400;
    desc.height = 200;
    mv_window *window = nullptr;
    if (mv_window_create(&desc, &window) != MV_OK) {
        std::puts("FAIL  mv_window_create");
        return 1;
    }
    State st;
    st.window = window;
    mv_surface_desc canvas_surface{};
    canvas_surface.struct_size = sizeof(canvas_surface);
    mv_window_get_surface(window, &canvas_surface);
    mv_canvas_desc cdesc{};
    cdesc.struct_size = sizeof(cdesc);
    cdesc.backend = MV_RENDER_BACKEND_SOFTWARE;
    cdesc.surface = &canvas_surface;
    if (mv_canvas_create(&cdesc, &st.canvas) != MV_OK) {
        std::puts("FAIL  mv_canvas_create");
        return 1;
    }
    mv_window_set_event_callback(window, on_event, &st);
    mv_window_show(window);
    pump_for(400);
    check(mv_window_is_focused(window), "window is focused in the private sway");
    if (fcitx) {
        fcitx_test(helper, window, st);
        mv_canvas_destroy(st.canvas);
        mv_window_destroy(window);
        std::printf("%d check(s) failed\n", failures);
        return failures == 0 ? 0 : 1;
    }

    // 1. Plain keys and Shift through the xkb keymap.
    st.text.clear();
    tap(helper, KEY_H);
    helper.key(KEY_LEFTSHIFT, true);
    helper.modifiers(1U /* Shift */, 0);
    tap(helper, KEY_I);
    helper.key(KEY_LEFTSHIFT, false);
    helper.modifiers(0, 0);
    tap(helper, KEY_SPACE);
    tap(helper, KEY_1);
    check(st.text == "hI 1", "typed \"hI 1\" arrives as text (got \"" + st.text + "\")");

    // 2. Shortcuts and control keys are not text.
    st.text.clear();
    helper.key(KEY_LEFTCTRL, true);
    helper.modifiers(4U /* Control */, 0);
    tap(helper, KEY_A);
    helper.key(KEY_LEFTCTRL, false);
    helper.modifiers(0, 0);
    tap(helper, KEY_ENTER);
    tap(helper, KEY_BACKSPACE);
    check(st.text.empty(), "Ctrl+A, Enter and Backspace produce no text");

    // 3. Second layout group (Russian): the "z" key types U+044F.
    st.text.clear();
    helper.modifiers(0, 1);
    pump_for(40);
    tap(helper, KEY_Z);
    helper.modifiers(0, 0);
    pump_for(40);
    check(st.text == "\xD1\x8F", "Russian layout group types Cyrillic (got \"" + st.text + "\")");

    // 4. Dead key in us(intl): ' then e composes to U+00E9.
    st.text.clear();
    helper.modifiers(0, 2);
    pump_for(40);
    tap(helper, KEY_APOSTROPHE);
    check(st.text.empty(), "a dead key alone types nothing");
    tap(helper, KEY_E);
    helper.modifiers(0, 0);
    pump_for(40);
    check(st.text == "\xC3\xA9", "dead_acute + e composes to U+00E9 (got \"" + st.text + "\")");

    // 5. Held key repeats on a client-side timer, and stops on release.
    st.text.clear();
    st.key_repeats = 0;
    helper.key(KEY_X, true);
    pump_for(1100); // default repeat: 600 ms delay, 25/s
    helper.key(KEY_X, false);
    pump_for(100);
    const std::string held = st.text;
    const int repeats = st.key_repeats;
    pump_for(300);
    check(repeats >= 2 && held.size() == static_cast<size_t>(repeats) + 1,
          "held X repeats (" + std::to_string(repeats) + " repeats, text \"" + held + "\")");
    check(st.text == held, "repeat stops when the key is released");

    // 6. The input method sees the field only while text input is enabled.
    helper.create_input_method();
    pump_for(200);
    check(!helper.unavailable, "input method v2 slot is free");
    check(!helper.active, "input method is not active while text input is disabled");
    mv_window_set_text_input_enabled(window, true);
    const mv_rect caret{40.0f, 60.0f, 1.0f, 18.0f};
    mv_window_set_text_input_rect(window, &caret);
    pump_for(200);
    check(helper.active, "enabling text input activates the input method");

    // 7. Preedit, then commit.
    st.text.clear();
    st.compositions = 0;
    helper.preedit("ni", 2);
    pump_for(150);
    int32_t cursor = -2;
    check(composition(window, &cursor) == "ni" && cursor == 2 && st.compositions >= 1,
          "preedit \"ni\" shows up as the composition with its cursor");
    helper.preedit("\xE4\xBD\xA0", 3); // 你
    pump_for(150);
    check(composition(window) == "\xE4\xBD\xA0", "preedit updates to a CJK character");
    helper.commit("\xE4\xBD\xA0\xE5\xA5\xBD"); // 你好, no preedit: composition ends
    pump_for(150);
    check(st.text == "\xE4\xBD\xA0\xE5\xA5\xBD", "commit string arrives as text (got \"" + st.text + "\")");
    check(composition(window).empty(), "composition is empty after the commit");

    // 8. Disabling text input ends a composition and deactivates the IME.
    helper.preedit("abc", 1);
    pump_for(150);
    check(composition(window) == "abc", "new composition in progress");
    st.text.clear();
    mv_window_set_text_input_enabled(window, false);
    pump_for(200);
    check(composition(window).empty() && st.text.empty(), "disabling text input drops the composition");
    check(!helper.active, "disabling text input deactivates the input method");
    tap(helper, KEY_H);
    check(st.text == "h", "keys type directly again while disabled");

    mv_canvas_destroy(st.canvas);
    mv_window_destroy(window);
    std::printf("%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
