// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Shared helpers for the framework tests on the headless backend: input
// events as a keyboard and mouse send them, and accessibility reads the
// way a screen reader sees the tree. Uses only public headers.

#pragma once

#include "mv_test.hpp"

#include <miyov/miyov.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

// Compare strings and show both on failure.
#define MV_CHECK_STR(a, b)                                                                         \
    do {                                                                                           \
        const std::string mv_a_ = (a);                                                             \
        const std::string mv_b_ = (b);                                                             \
        if (mv_a_ != mv_b_) {                                                                      \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s == %s (\"%s\" vs \"%s\")\n", __FILE__, __LINE__, #a, \
                         #b, mv_a_.c_str(), mv_b_.c_str());                                        \
            ++mv_test::failures();                                                                 \
        }                                                                                          \
    } while (0)

namespace mv_ui_test {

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
    std::string d = mv_test::test_env("TMPDIR");
    if (d.empty()) {
        d = mv_test::test_env("TEMP");
    }
    if (d.empty()) {
        d = mv_test::test_env("TMP");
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

inline mv_event make(uint32_t type) {
    mv_event e{};
    e.struct_size = sizeof(e);
    e.type = type;
    return e;
}

inline void key_event(mv_ui_window *w, uint32_t keycode, bool pressed, uint32_t mods) {
    mv_event e = make(MV_EVENT_KEY);
    e.data.key.keycode = keycode;
    e.data.key.pressed = pressed;
    e.data.key.modifiers = mods;
    mv_ui_window_dispatch_event(w, &e);
}

inline void key(mv_ui_window *w, uint32_t keycode, uint32_t mods = 0) {
    key_event(w, keycode, true, mods);
    key_event(w, keycode, false, mods);
    mv_ui_window_update(w);
}

inline void type_text(mv_ui_window *w, const char *s) {
    mv_event e = make(MV_EVENT_TEXT_INPUT);
    std::snprintf(e.data.text.utf8, sizeof(e.data.text.utf8), "%s", s);
    mv_ui_window_dispatch_event(w, &e);
    mv_ui_window_update(w);
}

inline void move_to(mv_ui_window *w, mv_point p) {
    mv_event m = make(MV_EVENT_MOUSE_MOVE);
    m.data.mouse.position = p;
    mv_ui_window_dispatch_event(w, &m);
}

inline void click(mv_ui_window *w, mv_point p, uint32_t clicks = 1) {
    move_to(w, p);
    mv_event b = make(MV_EVENT_MOUSE_BUTTON);
    b.data.mouse.position = p;
    b.data.mouse.button = MV_MOUSE_LEFT;
    b.data.mouse.pressed = true;
    b.data.mouse.clicks = clicks;
    mv_ui_window_dispatch_event(w, &b);
    b.data.mouse.pressed = false;
    mv_ui_window_dispatch_event(w, &b);
    mv_ui_window_update(w);
}

inline mv_rect frame_of(mv_widget *w) {
    mv_rect f{};
    mv_widget_get_frame(w, &f);
    return f;
}

inline mv_point center_of(mv_widget *w) {
    const mv_rect f = frame_of(w);
    return mv_point{f.x + f.width * 0.5f, f.y + f.height * 0.5f};
}

// ---- accessibility helpers ---------------------------------------------------------

inline std::string label(const mv_a11y_node *n) {
    char buf[256] = {0};
    if (n != nullptr) {
        mv_a11y_node_get_label(n, buf, sizeof(buf));
    }
    return buf;
}

inline std::string value(const mv_a11y_node *n) {
    char buf[256] = {0};
    if (n != nullptr) {
        mv_a11y_node_get_value(n, buf, sizeof(buf));
    }
    return buf;
}

inline uint32_t role(const mv_a11y_node *n) { return n != nullptr ? mv_a11y_node_get_role(n) : 0xFFFFFFFFU; }
inline uint32_t state(const mv_a11y_node *n) { return n != nullptr ? mv_a11y_node_get_state(n) : 0U; }

inline mv_a11y_node *focused(mv_ui_window *w) {
    mv_a11y_tree *t = mv_ui_window_a11y_tree(w);
    return mv_a11y_tree_find(t, mv_a11y_tree_get_focus(t));
}

inline void collect(mv_a11y_node *n, uint32_t r, std::vector<mv_a11y_node *> &out) {
    for (size_t i = 0; i < mv_a11y_node_child_count(n); ++i) {
        mv_a11y_node *c = mv_a11y_node_child_at(n, i);
        if (mv_a11y_node_get_role(c) == r) {
            out.push_back(c);
        }
        collect(c, r, out);
    }
}

// Every node with role `r` under the widget's node, depth first.
inline std::vector<mv_a11y_node *> nodes(mv_widget *w, uint32_t r) {
    std::vector<mv_a11y_node *> out;
    collect(mv_widget_a11y_node(w), r, out);
    return out;
}

inline void a11y_do(mv_ui_window *w, mv_a11y_node *target, uint32_t action, const char *val = nullptr) {
    mv_a11y_action_request r{};
    r.struct_size = sizeof(r);
    r.action = action;
    r.target = mv_a11y_node_get_id(target);
    r.value_utf8 = val;
    MV_CHECK_EQ(mv_a11y_tree_dispatch_action(mv_ui_window_a11y_tree(w), &r), MV_OK);
    mv_ui_window_update(w);
}

// ---- signal counters -------------------------------------------------------------

struct Counter {
    int activate = 0;
    int change = 0;
    int submit = 0;
    int close = 0;
    int select = 0;
};

inline void on_any(mv_widget *w, uint32_t signal, void *userdata) {
    (void)w;
    auto *c = static_cast<Counter *>(userdata);
    switch (signal) {
    case MV_WIDGET_EVENT_ACTIVATE:
        ++c->activate;
        break;
    case MV_WIDGET_EVENT_CHANGE:
        ++c->change;
        break;
    case MV_WIDGET_EVENT_SUBMIT:
        ++c->submit;
        break;
    case MV_WIDGET_EVENT_CLOSE:
        ++c->close;
        break;
    case MV_WIDGET_EVENT_SELECT:
        ++c->select;
        break;
    default:
        break;
    }
}

inline void connect(mv_widget *w, uint32_t signal, Counter *c) {
    MV_CHECK_EQ(mv_widget_connect(w, signal, on_any, c, nullptr), MV_OK);
}

inline mv_widget *create(mv_widget *parent, uint32_t kind, const char *text = nullptr) {
    mv_widget *w = nullptr;
    MV_CHECK_EQ(mv_widget_create(parent, kind, &w), MV_OK);
    if (w != nullptr && text != nullptr) {
        mv_widget_set_text(w, text);
    }
    return w;
}

inline std::string text_of(const mv_widget *w) {
    char buf[512] = {0};
    mv_widget_get_text(w, buf, sizeof(buf));
    return buf;
}

inline mv_app_stats stats_of(const mv_app *app) {
    mv_app_stats s{};
    s.struct_size = sizeof(s);
    MV_CHECK_EQ(mv_app_get_stats(app, &s), MV_OK);
    return s;
}

// Run the real loop for `ms` (timers, posted tasks, print threads).
inline void quit_task(mv_app *app, void *userdata) {
    (void)userdata;
    mv_app_quit(app, 0);
}

inline void run_for(mv_app *app, uint32_t ms) {
    uint32_t id = 0;
    MV_CHECK_EQ(mv_app_add_timer(app, ms, 0, quit_task, nullptr, &id), MV_OK);
    mv_app_run(app);
}

struct Fixture {
    mv_app *app = nullptr;
    mv_ui_window *win = nullptr;
    mv_widget *root = nullptr;

    explicit Fixture(int32_t width = 900, int32_t height = 900, const char *name = "miyov_test") {
        mv_app_desc ad{};
        ad.struct_size = sizeof(ad);
        ad.name = name;
        ad.chrome = MV_CHROME_WIN11;
        MV_CHECK_EQ(mv_app_create(&ad, &app), MV_OK);
        mv_ui_window_desc wd{};
        wd.struct_size = sizeof(wd);
        wd.title = "Phase 6 test";
        wd.width = width;
        wd.height = height;
        wd.chrome = MV_CHROME_APP_DEFAULT;
        MV_CHECK_EQ(mv_ui_window_create(app, &wd, &win), MV_OK);
        root = mv_ui_window_root(win);
    }
    ~Fixture() { mv_app_destroy(app); }
    Fixture(const Fixture &) = delete;
    Fixture &operator=(const Fixture &) = delete;

    void update() { mv_ui_window_update(win); }
    mv_widget *focus() const { return mv_ui_window_get_focus(win); }
};

} // namespace mv_ui_test
