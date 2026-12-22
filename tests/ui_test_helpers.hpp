// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Shared helpers for the framework tests on the headless backend: input
// events as a keyboard and mouse send them, and accessibility reads the
// way a screen reader sees the tree. Uses only public headers.

#pragma once

#include "vx_test.hpp"

#include <vexel/vexel.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

// Compare strings and show both on failure.
#define VX_CHECK_STR(a, b)                                                                         \
    do {                                                                                           \
        const std::string vx_a_ = (a);                                                             \
        const std::string vx_b_ = (b);                                                             \
        if (vx_a_ != vx_b_) {                                                                      \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s == %s (\"%s\" vs \"%s\")\n", __FILE__, __LINE__, #a, \
                         #b, vx_a_.c_str(), vx_b_.c_str());                                        \
            ++vx_test::failures();                                                                 \
        }                                                                                          \
    } while (0)

namespace vx_ui_test {

// ---- process environment -------------------------------------------------------

inline void set_env(const char *name, const char *value) {
#if defined(_WIN32)
    _putenv_s(name, value != nullptr ? value : "");
#else
    if (value != nullptr) {
        setenv(name, value, 1);
    } else {
        unsetenv(name);
    }
#endif
}

inline std::string temp_dir() {
    std::string d = vx_test::test_env("TMPDIR");
    if (d.empty()) {
        d = vx_test::test_env("TEMP");
    }
    if (d.empty()) {
        d = vx_test::test_env("TMP");
    }
#if defined(_WIN32)
    if (d.empty()) {
        d = ".";
    }
#else
    if (d.empty()) {
        d = "/tmp";
    }
#endif
    return d;
}

inline std::FILE *open_file(const std::string &path, const char *mode) {
#if defined(_MSC_VER)
    std::FILE *f = nullptr;
    return fopen_s(&f, path.c_str(), mode) == 0 ? f : nullptr;
#else
    return std::fopen(path.c_str(), mode);
#endif
}

inline std::string read_file(const std::string &path) {
    std::string out;
    std::FILE *f = open_file(path, "rb");
    if (f == nullptr) {
        return out;
    }
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
        out.append(buf, n);
    }
    std::fclose(f);
    return out;
}

inline bool write_file(const std::string &path, const std::string &data) {
    std::FILE *f = open_file(path, "wb");
    if (f == nullptr) {
        return false;
    }
    const bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    return std::fclose(f) == 0 && ok;
}

// ---- event helpers -------------------------------------------------------------

inline vx_event make(uint32_t type) {
    vx_event e{};
    e.struct_size = sizeof(e);
    e.type = type;
    return e;
}

inline void key_event(vx_ui_window *w, uint32_t keycode, bool pressed, uint32_t mods) {
    vx_event e = make(VX_EVENT_KEY);
    e.data.key.keycode = keycode;
    e.data.key.pressed = pressed;
    e.data.key.modifiers = mods;
    vx_ui_window_dispatch_event(w, &e);
}

inline void key(vx_ui_window *w, uint32_t keycode, uint32_t mods = 0) {
    key_event(w, keycode, true, mods);
    key_event(w, keycode, false, mods);
    vx_ui_window_update(w);
}

inline void type_text(vx_ui_window *w, const char *s) {
    vx_event e = make(VX_EVENT_TEXT_INPUT);
    std::snprintf(e.data.text.utf8, sizeof(e.data.text.utf8), "%s", s);
    vx_ui_window_dispatch_event(w, &e);
    vx_ui_window_update(w);
}

inline void move_to(vx_ui_window *w, vx_point p) {
    vx_event m = make(VX_EVENT_MOUSE_MOVE);
    m.data.mouse.position = p;
    vx_ui_window_dispatch_event(w, &m);
}

inline void click(vx_ui_window *w, vx_point p, uint32_t clicks = 1) {
    move_to(w, p);
    vx_event b = make(VX_EVENT_MOUSE_BUTTON);
    b.data.mouse.position = p;
    b.data.mouse.button = VX_MOUSE_LEFT;
    b.data.mouse.pressed = true;
    b.data.mouse.clicks = clicks;
    vx_ui_window_dispatch_event(w, &b);
    b.data.mouse.pressed = false;
    vx_ui_window_dispatch_event(w, &b);
    vx_ui_window_update(w);
}

inline vx_rect frame_of(vx_widget *w) {
    vx_rect f{};
    vx_widget_get_frame(w, &f);
    return f;
}

inline vx_point center_of(vx_widget *w) {
    const vx_rect f = frame_of(w);
    return vx_point{f.x + f.width * 0.5f, f.y + f.height * 0.5f};
}

// ---- accessibility helpers ---------------------------------------------------------

inline std::string label(const vx_a11y_node *n) {
    char buf[256] = {0};
    if (n != nullptr) {
        vx_a11y_node_get_label(n, buf, sizeof(buf));
    }
    return buf;
}

inline std::string value(const vx_a11y_node *n) {
    char buf[256] = {0};
    if (n != nullptr) {
        vx_a11y_node_get_value(n, buf, sizeof(buf));
    }
    return buf;
}

inline uint32_t role(const vx_a11y_node *n) { return n != nullptr ? vx_a11y_node_get_role(n) : 0xFFFFFFFFU; }
inline uint32_t state(const vx_a11y_node *n) { return n != nullptr ? vx_a11y_node_get_state(n) : 0U; }

inline vx_a11y_node *focused(vx_ui_window *w) {
    vx_a11y_tree *t = vx_ui_window_a11y_tree(w);
    return vx_a11y_tree_find(t, vx_a11y_tree_get_focus(t));
}

inline void collect(vx_a11y_node *n, uint32_t r, std::vector<vx_a11y_node *> &out) {
    for (size_t i = 0; i < vx_a11y_node_child_count(n); ++i) {
        vx_a11y_node *c = vx_a11y_node_child_at(n, i);
        if (vx_a11y_node_get_role(c) == r) {
            out.push_back(c);
        }
        collect(c, r, out);
    }
}

// Every node with role `r` under the widget's node, depth first.
inline std::vector<vx_a11y_node *> nodes(vx_widget *w, uint32_t r) {
    std::vector<vx_a11y_node *> out;
    collect(vx_widget_a11y_node(w), r, out);
    return out;
}

inline void a11y_do(vx_ui_window *w, vx_a11y_node *target, uint32_t action, const char *val = nullptr) {
    vx_a11y_action_request r{};
    r.struct_size = sizeof(r);
    r.action = action;
    r.target = vx_a11y_node_get_id(target);
    r.value_utf8 = val;
    VX_CHECK_EQ(vx_a11y_tree_dispatch_action(vx_ui_window_a11y_tree(w), &r), VX_OK);
    vx_ui_window_update(w);
}

// ---- signal counters -------------------------------------------------------------

struct Counter {
    int activate = 0;
    int change = 0;
    int submit = 0;
    int close = 0;
    int select = 0;
};

inline void on_any(vx_widget *w, uint32_t signal, void *userdata) {
    (void)w;
    auto *c = static_cast<Counter *>(userdata);
    switch (signal) {
    case VX_WIDGET_ON_ACTIVATE:
        ++c->activate;
        break;
    case VX_WIDGET_ON_CHANGE:
        ++c->change;
        break;
    case VX_WIDGET_ON_SUBMIT:
        ++c->submit;
        break;
    case VX_WIDGET_ON_CLOSE:
        ++c->close;
        break;
    case VX_WIDGET_ON_SELECT:
        ++c->select;
        break;
    default:
        break;
    }
}

inline void connect(vx_widget *w, uint32_t signal, Counter *c) {
    VX_CHECK_EQ(vx_widget_connect(w, signal, on_any, c, nullptr), VX_OK);
}

inline vx_widget *create(vx_widget *parent, uint32_t kind, const char *text = nullptr) {
    vx_widget *w = nullptr;
    VX_CHECK_EQ(vx_widget_create(parent, kind, &w), VX_OK);
    if (w != nullptr && text != nullptr) {
        vx_widget_set_text(w, text);
    }
    return w;
}

inline std::string text_of(const vx_widget *w) {
    char buf[512] = {0};
    vx_widget_get_text(w, buf, sizeof(buf));
    return buf;
}

inline vx_app_stats stats_of(const vx_app *app) {
    vx_app_stats s{};
    s.struct_size = sizeof(s);
    VX_CHECK_EQ(vx_app_get_stats(app, &s), VX_OK);
    return s;
}

// Run the real loop for `ms` (timers, posted tasks, print threads).
inline void quit_task(vx_app *app, void *userdata) {
    (void)userdata;
    vx_app_quit(app, 0);
}

inline void run_for(vx_app *app, uint32_t ms) {
    uint32_t id = 0;
    VX_CHECK_EQ(vx_app_add_timer(app, ms, 0, quit_task, nullptr, &id), VX_OK);
    vx_app_run(app);
}

struct Fixture {
    vx_app *app = nullptr;
    vx_ui_window *win = nullptr;
    vx_widget *root = nullptr;

    explicit Fixture(int32_t width = 900, int32_t height = 900, const char *name = "vexel_test") {
        vx_app_desc ad{};
        ad.struct_size = sizeof(ad);
        ad.name = name;
        ad.chrome = VX_CHROME_WIN11;
        VX_CHECK_EQ(vx_app_create(&ad, &app), VX_OK);
        vx_ui_window_desc wd{};
        wd.struct_size = sizeof(wd);
        wd.title = "Phase 6 test";
        wd.width = width;
        wd.height = height;
        wd.chrome = VX_CHROME_APP_DEFAULT;
        VX_CHECK_EQ(vx_ui_window_create(app, &wd, &win), VX_OK);
        root = vx_ui_window_root(win);
    }
    ~Fixture() { vx_app_destroy(app); }
    Fixture(const Fixture &) = delete;
    Fixture &operator=(const Fixture &) = delete;

    void update() { vx_ui_window_update(win); }
    vx_widget *focus() const { return vx_ui_window_get_focus(win); }
};

} // namespace vx_ui_test
