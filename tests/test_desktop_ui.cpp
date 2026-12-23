// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Phase 5, Layer 2 (miyov-ui) on the headless backend, public headers only:
//
//   - several windows per app, owned windows, window bookkeeping;
//   - mv_widget_reparent across windows (state, connections, focus and the
//     accessibility subtree move with the widget);
//   - pop-out windows: mv_widget_pop_out / mv_widget_dock / the close
//     button docks, ON_DOCK both ways;
//   - widget drag and drop with the pointer (inside a window, and out of it
//     as an OS drag that another window of the app takes), the drop-target
//     highlight, and the keyboard alternative (Ctrl+Shift+D, Tab, Enter,
//     Escape);
//   - drops from the OS (files) routed to the widget under the pointer;
//   - the built-in dialogs (MIYOV_DIALOG_BACKEND=builtin) driven by keys,
//     with the parent window blocked meanwhile;
//   - mv_app_run returning when the last window closes, and not when told
//     not to.

#include "mv_test.hpp"

#include <miyov/miyov.h>
#include <miyov/testing.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

// ---- helpers -------------------------------------------------------------------------

mv_event make(uint32_t type) {
    mv_event e{};
    e.struct_size = sizeof(e);
    e.type = type;
    return e;
}

void update_all(mv_app *app) {
    mv_poll_events();
    for (size_t i = 0; i < mv_app_window_count(app); ++i) {
        mv_ui_window_update(mv_app_window_at(app, i));
    }
}

void key(mv_ui_window *w, uint32_t keycode, uint32_t mods = 0) {
    mv_event e = make(MV_EVENT_KEY);
    e.data.key.keycode = keycode;
    e.data.key.pressed = true;
    e.data.key.modifiers = mods;
    mv_ui_window_dispatch_event(w, &e);
    e.data.key.pressed = false;
    mv_ui_window_dispatch_event(w, &e);
    mv_ui_window_update(w);
}

void type_text(mv_ui_window *w, const char *s) {
    mv_event e = make(MV_EVENT_TEXT_INPUT);
    std::snprintf(e.data.text.utf8, sizeof(e.data.text.utf8), "%s", s);
    mv_ui_window_dispatch_event(w, &e);
    mv_ui_window_update(w);
}

mv_point center(mv_widget *widget) {
    mv_rect f{};
    mv_widget_get_frame(widget, &f);
    return mv_point{f.x + f.width * 0.5f, f.y + f.height * 0.5f};
}

void mouse_move(mv_ui_window *w, mv_point p) {
    mv_event m = make(MV_EVENT_MOUSE_MOVE);
    m.data.mouse.position = p;
    mv_ui_window_dispatch_event(w, &m);
}

void mouse_button(mv_ui_window *w, mv_point p, bool pressed) {
    mv_event b = make(MV_EVENT_MOUSE_BUTTON);
    b.data.mouse.position = p;
    b.data.mouse.button = MV_MOUSE_LEFT;
    b.data.mouse.pressed = pressed;
    b.data.mouse.clicks = 1;
    mv_ui_window_dispatch_event(w, &b);
}

void click(mv_ui_window *w, mv_point p) {
    mouse_move(w, p);
    mouse_button(w, p, true);
    mouse_button(w, p, false);
    mv_ui_window_update(w);
}

mv_widget *create(mv_widget *parent, uint32_t kind, const char *text = nullptr) {
    mv_widget *w = nullptr;
    MV_CHECK_EQ(mv_widget_create(parent, kind, &w), MV_OK);
    if (w != nullptr && text != nullptr) {
        mv_widget_set_text(w, text);
    }
    return w;
}

mv_ui_window *make_window(mv_app *app, const char *title) {
    mv_ui_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.title = title;
    wd.width = 480;
    wd.height = 360;
    wd.chrome = MV_CHROME_APP_DEFAULT;
    mv_ui_window *w = nullptr;
    MV_CHECK_EQ(mv_ui_window_create(app, &wd, &w), MV_OK);
    return w;
}

mv_app *make_app() {
    mv_app_desc ad{};
    ad.struct_size = sizeof(ad);
    ad.name = "test_desktop_ui";
    ad.chrome = MV_CHROME_WIN11;
    mv_app *app = nullptr;
    MV_CHECK_EQ(mv_app_create(&ad, &app), MV_OK);
    return app;
}

struct Signals {
    int activate = 0;
    int dock = 0;
};

void on_signal(mv_widget *, uint32_t signal, void *userdata) {
    auto *s = static_cast<Signals *>(userdata);
    if (signal == MV_WIDGET_EVENT_ACTIVATE) {
        ++s->activate;
    } else if (signal == MV_WIDGET_EVENT_DOCK) {
        ++s->dock;
    }
}

bool in_a11y_tree(mv_ui_window *w, mv_widget *widget) {
    mv_a11y_node *node = mv_widget_a11y_node(widget);
    if (node == nullptr) {
        return false;
    }
    mv_a11y_node *top = node;
    while (mv_a11y_node_parent(top) != nullptr) {
        top = mv_a11y_node_parent(top);
    }
    return top == mv_a11y_tree_root(mv_ui_window_a11y_tree(w));
}

// ---- windows, reparenting, pop-outs -------------------------------------------------

void test_windows_and_reparent() {
    mv_app *app = make_app();
    mv_ui_window *w1 = make_window(app, "One");
    mv_ui_window *w2 = make_window(app, "Two");
    MV_CHECK_EQ(mv_app_window_count(app), 2U);
    MV_CHECK(mv_app_window_at(app, 0) == w1 && mv_app_window_at(app, 1) == w2);
    MV_CHECK(mv_app_window_at(app, 2) == nullptr);

    MV_CHECK_EQ(mv_ui_window_set_owner(w2, w1), MV_OK);
    MV_CHECK(mv_ui_window_get_owner(w2) == w1);
    MV_CHECK(mv_window_get_owner(mv_ui_window_native(w2)) == mv_ui_window_native(w1));
    MV_CHECK_EQ(mv_ui_window_set_owner(w1, w2), MV_ERROR_INVALID_ARGUMENT); // a cycle
    MV_CHECK_EQ(mv_ui_window_set_owner(w2, nullptr), MV_OK);
    MV_CHECK(mv_ui_window_get_owner(w2) == nullptr);

    mv_widget *panel = create(mv_ui_window_root(w1), MV_WIDGET_COLUMN);
    mv_widget_set_accessible_label(panel, "Inspector");
    mv_widget *button = create(panel, MV_WIDGET_BUTTON, "Apply");
    mv_widget *input = create(panel, MV_WIDGET_TEXT_INPUT, "kept");
    Signals sig;
    MV_CHECK_EQ(mv_widget_connect(button, MV_WIDGET_EVENT_ACTIVATE, on_signal, &sig, nullptr), MV_OK);
    update_all(app);
    MV_CHECK(mv_widget_window(panel) == w1);
    MV_CHECK(in_a11y_tree(w1, button));
    MV_CHECK_EQ(mv_widget_focus(input), MV_OK);
    const size_t nodes1 = mv_a11y_tree_node_count(mv_ui_window_a11y_tree(w1));

    // Invalid moves.
    MV_CHECK_EQ(mv_widget_reparent(panel, button, SIZE_MAX), MV_ERROR_INVALID_ARGUMENT); // into itself
    MV_CHECK_EQ(mv_widget_reparent(mv_ui_window_root(w1), mv_ui_window_root(w2), 0), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_widget_reparent(nullptr, panel, 0), MV_ERROR_INVALID_ARGUMENT);

    // Move the subtree to the other window.
    MV_CHECK_EQ(mv_widget_reparent(panel, mv_ui_window_root(w2), SIZE_MAX), MV_OK);
    update_all(app);
    MV_CHECK(mv_widget_window(panel) == w2 && mv_widget_window(button) == w2 && mv_widget_window(input) == w2);
    MV_CHECK(in_a11y_tree(w2, button) && in_a11y_tree(w2, input));
    MV_CHECK(!in_a11y_tree(w1, button));
    MV_CHECK(mv_a11y_tree_node_count(mv_ui_window_a11y_tree(w1)) + 3U == nodes1);
    char text[64] = {};
    mv_widget_get_text(input, text, sizeof(text));
    MV_CHECK_EQ(std::string(text), std::string("kept"));
    MV_CHECK(mv_ui_window_get_focus(w2) == input);  // focus followed
    MV_CHECK(mv_ui_window_get_focus(w1) != input);
    click(w2, center(button)); // the connection moved with it
    MV_CHECK_EQ(sig.activate, 1);
    click(w1, center(button)); // nothing there any more in w1
    MV_CHECK_EQ(sig.activate, 1);

    // And back, at index 0.
    mv_widget *first = create(mv_ui_window_root(w1), MV_WIDGET_LABEL, "first");
    MV_CHECK_EQ(mv_widget_reparent(panel, mv_ui_window_root(w1), 0), MV_OK);
    update_all(app);
    MV_CHECK(mv_widget_child_at(mv_ui_window_root(w1), 0) == panel);
    MV_CHECK(mv_widget_child_at(mv_ui_window_root(w1), 1) == first);
    MV_CHECK(in_a11y_tree(w1, button));

    // Closing a window leaves the other one running.
    mv_ui_window_destroy(w2);
    MV_CHECK_EQ(mv_app_window_count(app), 1U);
    mv_app_destroy(app);
}

void test_pop_out() {
    mv_app *app = make_app();
    mv_ui_window *w = make_window(app, "Main");
    mv_widget *root = mv_ui_window_root(w);
    create(root, MV_WIDGET_LABEL, "above");
    mv_widget *panel = create(root, MV_WIDGET_COLUMN);
    mv_widget_set_accessible_label(panel, "Layers");
    mv_widget *button = create(panel, MV_WIDGET_BUTTON, "Add layer");
    create(root, MV_WIDGET_LABEL, "below");
    Signals sig;
    MV_CHECK_EQ(mv_widget_connect(panel, MV_WIDGET_EVENT_DOCK, on_signal, &sig, nullptr), MV_OK);
    MV_CHECK_EQ(mv_widget_connect(button, MV_WIDGET_EVENT_ACTIVATE, on_signal, &sig, nullptr), MV_OK);
    update_all(app);

    MV_CHECK_EQ(mv_widget_pop_out(root, nullptr, nullptr), MV_ERROR_INVALID_ARGUMENT); // a window root
    mv_ui_window *pw = nullptr;
    MV_CHECK_EQ(mv_widget_pop_out(panel, nullptr, &pw), MV_OK);
    MV_CHECK(pw != nullptr);
    update_all(app);
    MV_CHECK_EQ(sig.dock, 1);
    MV_CHECK_EQ(mv_app_window_count(app), 2U);
    MV_CHECK(mv_widget_popout_window(panel) == pw);
    MV_CHECK(mv_widget_window(button) == pw);
    MV_CHECK(mv_ui_window_get_owner(pw) == w);
    MV_CHECK(mv_widget_child_count(root) == 2U);
    MV_CHECK_EQ(mv_widget_pop_out(panel, nullptr, nullptr), MV_ERROR_INVALID_STATE); // already out
    click(pw, center(button));
    MV_CHECK_EQ(sig.activate, 1);

    // Dock: back between "above" and "below".
    MV_CHECK_EQ(mv_widget_dock(panel), MV_OK);
    update_all(app);
    MV_CHECK_EQ(sig.dock, 2);
    MV_CHECK(mv_widget_popout_window(panel) == nullptr);
    MV_CHECK(mv_widget_window(panel) == w);
    MV_CHECK(mv_widget_child_at(root, 1) == panel);
    MV_CHECK_EQ(mv_app_window_count(app), 1U);
    MV_CHECK_EQ(mv_widget_dock(panel), MV_ERROR_INVALID_STATE);

    // A titled pop-out closed with its close button docks too.
    mv_ui_window_desc d{};
    d.struct_size = sizeof(d);
    d.title = "Layers (popped out)";
    d.width = 300;
    d.height = 200;
    d.chrome = MV_CHROME_APP_DEFAULT;
    MV_CHECK_EQ(mv_widget_pop_out(panel, &d, &pw), MV_OK);
    update_all(app);
    MV_CHECK_EQ(mv_app_window_count(app), 2U);
    mv_event close = make(MV_EVENT_CLOSE_REQUESTED);
    mv_ui_window_dispatch_event(pw, &close);
    update_all(app);
    MV_CHECK_EQ(sig.dock, 4);
    MV_CHECK(mv_widget_popout_window(panel) == nullptr);
    MV_CHECK(mv_widget_window(button) == w);
    MV_CHECK(mv_widget_child_at(root, 1) == panel);

    // Destroying a popped-out widget closes its window.
    MV_CHECK_EQ(mv_widget_pop_out(panel, nullptr, &pw), MV_OK);
    update_all(app);
    mv_widget_destroy(panel);
    update_all(app);
    MV_CHECK_EQ(mv_app_window_count(app), 1U);
    mv_app_destroy(app);
}

// ---- drag and drop ---------------------------------------------------------------------

struct SourceLog {
    int provided = 0;
    int finished = 0;
    uint32_t last_action = 99;
};

bool provide(mv_widget *, mv_drag_data *data, uint32_t *actions, void *userdata) {
    ++static_cast<SourceLog *>(userdata)->provided;
    data->text = "dragged text";
    data->text_length = SIZE_MAX;
    *actions = MV_DRAG_ACTION_COPY | MV_DRAG_ACTION_MOVE;
    return true;
}

void finished(mv_widget *, uint32_t action, void *userdata) {
    auto *s = static_cast<SourceLog *>(userdata);
    ++s->finished;
    s->last_action = action;
}

struct TargetLog {
    uint32_t answer = MV_DRAG_ACTION_COPY;
    std::vector<uint32_t> types;
    std::string text;
    std::vector<std::string> files;
    bool from_keyboard = false;
    bool from_self = false;
    mv_widget *source = nullptr;
    int drops = 0;
};

uint32_t on_drop(mv_widget *, const mv_drop_event *ev, void *userdata) {
    auto *t = static_cast<TargetLog *>(userdata);
    t->types.push_back(ev->type);
    t->from_keyboard = ev->from_keyboard;
    t->from_self = ev->from_self;
    t->source = ev->source;
    if (ev->type == MV_EVENT_DROP) {
        ++t->drops;
        t->text = ev->text != nullptr ? ev->text : "";
        t->files.clear();
        for (uint32_t i = 0; i < ev->file_count; ++i) {
            t->files.emplace_back(ev->files[i]);
        }
    }
    return t->answer;
}

bool saw(const TargetLog &t, uint32_t type) {
    for (const uint32_t x : t.types) {
        if (x == type) {
            return true;
        }
    }
    return false;
}

void test_drag_and_drop() {
    mv_app *app = make_app();
    mv_ui_window *w1 = make_window(app, "Drag source");
    mv_ui_window *w2 = make_window(app, "Other window");
    mv_widget *r1 = mv_ui_window_root(w1);
    mv_widget *source = create(r1, MV_WIDGET_BUTTON, "Drag me");
    mv_widget *target = create(r1, MV_WIDGET_COLUMN);
    mv_widget_set_accessible_label(target, "Drop zone");
    create(target, MV_WIDGET_LABEL, "Drop here");
    mv_widget *files_only = create(r1, MV_WIDGET_COLUMN);
    mv_widget_set_accessible_label(files_only, "Files only");
    create(files_only, MV_WIDGET_LABEL, "Files here");
    mv_widget *target2 = create(mv_ui_window_root(w2), MV_WIDGET_COLUMN);
    mv_widget_set_accessible_label(target2, "Second drop zone");
    create(target2, MV_WIDGET_LABEL, "Or here");

    SourceLog slog;
    mv_drag_source_desc sd{};
    sd.struct_size = sizeof(sd);
    sd.provide = provide;
    sd.finished = finished;
    sd.userdata = &slog;
    MV_CHECK_EQ(mv_widget_set_drag_source(source, &sd), MV_OK);
    TargetLog t1;
    TargetLog t2;
    TargetLog tf;
    MV_CHECK_EQ(mv_widget_set_drop_target(target, MV_DRAG_FORMAT_TEXT, on_drop, &t1), MV_OK);
    MV_CHECK_EQ(mv_widget_set_drop_target(target2, MV_DRAG_FORMAT_TEXT, on_drop, &t2), MV_OK);
    MV_CHECK_EQ(mv_widget_set_drop_target(files_only, MV_DRAG_FORMAT_FILES, on_drop, &tf), MV_OK);
    Signals clicks;
    MV_CHECK_EQ(mv_widget_connect(source, MV_WIDGET_EVENT_ACTIVATE, on_signal, &clicks, nullptr), MV_OK);
    update_all(app);

    // 1. Pointer drag inside the window.
    const mv_point s = center(source);
    const mv_point t = center(target);
    mouse_move(w1, s);
    mouse_button(w1, s, true);
    mouse_move(w1, mv_point{s.x + 2.0f, s.y}); // under the 4 px threshold: no drag yet
    MV_CHECK(!mv_app_drag_active(app));
    mouse_move(w1, mv_point{s.x + 10.0f, s.y + 10.0f});
    MV_CHECK(mv_app_drag_active(app));
    MV_CHECK_EQ(slog.provided, 1);
    mouse_move(w1, t);
    mouse_move(w1, mv_point{t.x + 1.0f, t.y});
    mv_ui_window_update(w1);
    MV_CHECK(saw(t1, MV_EVENT_DRAG_ENTER) && saw(t1, MV_EVENT_DRAG_OVER));
    MV_CHECK(mv_ui_window_drop_highlight(w1) == target);
    mouse_move(w1, center(files_only)); // text over a files-only target: not offered
    MV_CHECK(saw(t1, MV_EVENT_DRAG_LEAVE));
    MV_CHECK(tf.types.empty());
    MV_CHECK(mv_ui_window_drop_highlight(w1) == nullptr);
    mouse_move(w1, t);
    mouse_button(w1, t, false);
    update_all(app);
    MV_CHECK_EQ(t1.drops, 1);
    MV_CHECK_EQ(t1.text, std::string("dragged text"));
    MV_CHECK(t1.from_self && !t1.from_keyboard && t1.source == source);
    MV_CHECK_EQ(slog.finished, 1);
    MV_CHECK_EQ(slog.last_action, static_cast<uint32_t>(MV_DRAG_ACTION_COPY));
    MV_CHECK(!mv_app_drag_active(app));
    MV_CHECK(mv_ui_window_drop_highlight(w1) == nullptr);
    MV_CHECK_EQ(clicks.activate, 0); // a press that became a drag is not a click

    // 2. Escape cancels a pointer drag.
    t1 = TargetLog{};
    mouse_move(w1, s);
    mouse_button(w1, s, true);
    mouse_move(w1, mv_point{s.x + 10.0f, s.y + 10.0f});
    mouse_move(w1, t);
    key(w1, MV_KEY_ESCAPE);
    MV_CHECK(!mv_app_drag_active(app));
    MV_CHECK_EQ(slog.last_action, static_cast<uint32_t>(MV_DRAG_ACTION_NONE));
    mouse_button(w1, t, false);
    update_all(app);
    MV_CHECK_EQ(t1.drops, 0);
    MV_CHECK(saw(t1, MV_EVENT_DRAG_LEAVE));

    // 3. Out of the window: the drag becomes an OS drag, and the other
    // window of the app takes it.
    t2 = TargetLog{};
    mouse_move(w1, s);
    mouse_button(w1, s, true);
    mouse_move(w1, mv_point{s.x + 10.0f, s.y + 10.0f});
    mouse_move(w1, mv_point{-5.0f, s.y});
    update_all(app);
    MV_CHECK(mv_app_drag_active(app));
    mv_window *native2 = mv_ui_window_native(w2);
    const mv_point t2p = center(target2);
    MV_CHECK_EQ(mv_window_simulate_drop(native2, MV_EVENT_DRAG_ENTER, t2p, nullptr, 0), MV_OK);
    update_all(app);
    MV_CHECK(saw(t2, MV_EVENT_DRAG_ENTER));
    MV_CHECK(mv_ui_window_drop_highlight(w2) == target2);
    MV_CHECK_EQ(mv_window_simulate_drop(native2, MV_EVENT_DROP, t2p, nullptr, 0), MV_OK);
    update_all(app);
    update_all(app);
    MV_CHECK_EQ(t2.drops, 1);
    MV_CHECK_EQ(t2.text, std::string("dragged text"));
    MV_CHECK(t2.from_self && t2.source == source);
    MV_CHECK_EQ(slog.finished, 3);
    MV_CHECK_EQ(slog.last_action, static_cast<uint32_t>(MV_DRAG_ACTION_COPY));
    mouse_button(w1, mv_point{-5.0f, s.y}, false);
    update_all(app);
    MV_CHECK(!mv_app_drag_active(app));

    // 4. Keyboard: Ctrl+Shift+D, Tab across windows, Enter.
    t1 = TargetLog{};
    t2 = TargetLog{};
    MV_CHECK_EQ(mv_widget_focus(source), MV_OK);
    key(w1, MV_KEY_D, MV_MOD_CTRL | MV_MOD_SHIFT);
    MV_CHECK(mv_app_drag_active(app));
    update_all(app);
    MV_CHECK(mv_ui_window_drop_highlight(w1) == target); // the first target that takes text
    MV_CHECK(saw(t1, MV_EVENT_DRAG_ENTER) && t1.from_keyboard);
    key(w1, MV_KEY_TAB);
    update_all(app);
    MV_CHECK(mv_ui_window_drop_highlight(w1) == nullptr);
    MV_CHECK(mv_ui_window_drop_highlight(w2) == target2); // next window's target
    MV_CHECK(saw(t1, MV_EVENT_DRAG_LEAVE));
    key(w1, MV_KEY_TAB, MV_MOD_SHIFT);
    update_all(app);
    MV_CHECK(mv_ui_window_drop_highlight(w1) == target);
    key(w1, MV_KEY_ENTER);
    update_all(app);
    MV_CHECK_EQ(t1.drops, 1);
    MV_CHECK(t1.from_keyboard && t1.text == "dragged text");
    MV_CHECK(!mv_app_drag_active(app));
    MV_CHECK_EQ(clicks.activate, 0); // Enter dropped; it did not press the button

    // Escape cancels a keyboard drag; a refusing target is skipped.
    t1 = TargetLog{};
    t1.answer = MV_DRAG_ACTION_NONE;
    MV_CHECK_EQ(mv_widget_start_keyboard_drag(source), MV_OK);
    update_all(app);
    MV_CHECK(mv_ui_window_drop_highlight(w1) == nullptr);
    MV_CHECK(mv_ui_window_drop_highlight(w2) == target2);
    key(w1, MV_KEY_ESCAPE);
    MV_CHECK(!mv_app_drag_active(app));
    MV_CHECK_EQ(slog.last_action, static_cast<uint32_t>(MV_DRAG_ACTION_NONE));
    MV_CHECK(mv_ui_window_drop_highlight(w2) == nullptr);
    MV_CHECK_EQ(mv_widget_start_keyboard_drag(target), MV_ERROR_INVALID_ARGUMENT); // not a source

    // 5. Files from the OS, routed to the widget under the pointer.
    tf = TargetLog{};
    t1 = TargetLog{};
    const char *paths[] = {"/home/user/photo one.png", "/home/user/notes.txt"};
    mv_drag_data os{};
    os.struct_size = sizeof(os);
    os.files = paths;
    os.file_count = 2;
    mv_window *native1 = mv_ui_window_native(w1);
    const mv_point fp = center(files_only);
    MV_CHECK_EQ(mv_window_simulate_drop(native1, MV_EVENT_DRAG_ENTER, fp, &os, MV_DRAG_ACTION_COPY), MV_OK);
    update_all(app);
    MV_CHECK(saw(tf, MV_EVENT_DRAG_ENTER) && !tf.from_self && tf.source == nullptr);
    MV_CHECK(mv_ui_window_drop_highlight(w1) == files_only);
    MV_CHECK_EQ(mv_window_simulate_drop(native1, MV_EVENT_DRAG_OVER, t, nullptr, MV_DRAG_ACTION_COPY), MV_OK);
    update_all(app);
    MV_CHECK(saw(tf, MV_EVENT_DRAG_LEAVE)); // the text-only zone does not take files
    MV_CHECK(t1.types.empty());
    MV_CHECK_EQ(mv_window_simulate_drop(native1, MV_EVENT_DRAG_OVER, fp, nullptr, MV_DRAG_ACTION_COPY), MV_OK);
    update_all(app);
    MV_CHECK_EQ(mv_window_simulate_drop(native1, MV_EVENT_DROP, fp, &os, MV_DRAG_ACTION_COPY), MV_OK);
    update_all(app);
    MV_CHECK_EQ(tf.drops, 1);
    MV_CHECK(tf.files.size() == 2 && tf.files[0] == paths[0] && tf.files[1] == paths[1]);
    MV_CHECK(mv_ui_window_drop_highlight(w1) == nullptr);

    // No longer a target: the window stops taking files.
    MV_CHECK_EQ(mv_widget_set_drop_target(files_only, 0, nullptr, nullptr), MV_OK);
    update_all(app);
    MV_CHECK(mv_window_simulate_drop(native1, MV_EVENT_DRAG_ENTER, fp, &os, MV_DRAG_ACTION_COPY) != MV_OK);

    // Destroying the source mid-drag: the payload was copied, so the drag
    // goes on; Escape still ends it and clears the highlight.
    MV_CHECK_EQ(mv_widget_start_keyboard_drag(source), MV_OK);
    mv_widget_destroy(source);
    update_all(app);
    MV_CHECK(mv_app_drag_active(app));
    key(w1, MV_KEY_ESCAPE);
    MV_CHECK(!mv_app_drag_active(app));
    MV_CHECK(mv_ui_window_drop_highlight(w1) == nullptr && mv_ui_window_drop_highlight(w2) == nullptr);
    mv_app_destroy(app);
}

// ---- built-in dialogs -------------------------------------------------------------------

struct DialogResult {
    bool called = false;
    mv_result status = MV_OK;
    std::string backend;
    std::vector<std::string> paths;
    uint32_t button = 0;
};

void on_dialog(const mv_dialog_result *r, void *userdata) {
    auto *out = static_cast<DialogResult *>(userdata);
    out->called = true;
    out->status = r->status;
    out->backend = r->backend != nullptr ? r->backend : "";
    out->button = r->button;
    out->paths.clear();
    for (uint32_t i = 0; i < r->path_count; ++i) {
        out->paths.emplace_back(r->paths[i]);
    }
}

mv_ui_window *newest(mv_app *app) { return mv_app_window_at(app, mv_app_window_count(app) - 1U); }

void test_builtin_dialogs() {
#if defined(_WIN32)
    _putenv_s("MIYOV_DIALOG_BACKEND", "builtin");
#else
    setenv("MIYOV_DIALOG_BACKEND", "builtin", 1);
#endif
    namespace fs = std::filesystem;
    mv_app *app = make_app();
    mv_ui_window *w = make_window(app, "Editor");
    mv_widget *button = create(mv_ui_window_root(w), MV_WIDGET_BUTTON, "Behind");
    Signals behind;
    MV_CHECK_EQ(mv_widget_connect(button, MV_WIDGET_EVENT_ACTIVATE, on_signal, &behind, nullptr), MV_OK);
    update_all(app);

    // Message box: Enter takes the default (Yes), Escape cancels.
    mv_message_box_desc m{};
    m.struct_size = sizeof(m);
    m.title = "Save changes?";
    m.message = "Save changes to notes.txt?";
    m.buttons = MV_MESSAGE_BUTTONS_YES_NO_CANCEL;
    m.icon = MV_MESSAGE_QUESTION;
    DialogResult r;
    MV_CHECK_EQ(mv_ui_message_box_show(app, w, &m, on_dialog, &r), MV_OK);
    update_all(app);
    MV_CHECK_EQ(mv_app_window_count(app), 2U);
    mv_ui_window *box = newest(app);
    MV_CHECK(mv_ui_window_get_owner(box) == w);
    click(w, center(button)); // the parent is blocked
    MV_CHECK_EQ(behind.activate, 0);
    key(box, MV_KEY_ENTER);
    update_all(app);
    MV_CHECK(r.called && r.status == MV_OK && r.button == MV_MESSAGE_BUTTON_YES && r.backend == "builtin");
    MV_CHECK_EQ(mv_app_window_count(app), 1U);
    click(w, center(button)); // unblocked again
    MV_CHECK_EQ(behind.activate, 1);

    r = DialogResult{};
    m.default_button = MV_MESSAGE_BUTTON_NO;
    MV_CHECK_EQ(mv_ui_message_box_show(app, w, &m, on_dialog, &r), MV_OK);
    update_all(app);
    box = newest(app);
    key(box, MV_KEY_TAB); // No -> Cancel
    key(box, MV_KEY_ENTER);
    update_all(app);
    MV_CHECK(r.called && r.button == MV_MESSAGE_BUTTON_CANCEL);

    r = DialogResult{};
    m.buttons = MV_MESSAGE_BUTTONS_YES_NO;
    m.default_button = MV_MESSAGE_BUTTON_NONE;
    MV_CHECK_EQ(mv_ui_message_box_show(app, w, &m, on_dialog, &r), MV_OK);
    update_all(app);
    key(newest(app), MV_KEY_ESCAPE); // no Cancel button: Escape answers No
    update_all(app);
    MV_CHECK(r.called && r.status == MV_OK && r.button == MV_MESSAGE_BUTTON_NO);

    // File dialog: type a name and press Enter.
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "miyov_ui_dialog_test";
    fs::create_directories(dir / "sub", ec);
    std::ofstream(dir / "a.txt") << "a";
    std::ofstream(dir / "b.txt") << "b";
    const std::string dir_s = dir.string();
    mv_file_dialog_desc fd{};
    fd.struct_size = sizeof(fd);
    fd.kind = MV_FILE_DIALOG_OPEN;
    fd.folder = dir_s.c_str();
    r = DialogResult{};
    MV_CHECK_EQ(mv_ui_file_dialog_show(app, w, &fd, on_dialog, &r), MV_OK);
    update_all(app);
    mv_ui_window *dlg = newest(app);
    MV_CHECK(dlg != w);
    type_text(dlg, "a.txt");
    key(dlg, MV_KEY_ENTER);
    update_all(app);
    MV_CHECK(r.called && r.status == MV_OK && r.backend == "builtin");
    MV_CHECK(r.paths.size() == 1 && fs::path(r.paths[0]) == (dir / "a.txt").lexically_normal());

    // Several files at once.
    r = DialogResult{};
    fd.flags = MV_FILE_DIALOG_MULTIPLE;
    MV_CHECK_EQ(mv_ui_file_dialog_show(app, w, &fd, on_dialog, &r), MV_OK);
    update_all(app);
    dlg = newest(app);
    type_text(dlg, "a.txt; b.txt");
    key(dlg, MV_KEY_ENTER);
    update_all(app);
    MV_CHECK(r.called && r.status == MV_OK && r.paths.size() == 2);

    // A missing file stays open with a message; Escape cancels.
    r = DialogResult{};
    fd.flags = 0;
    MV_CHECK_EQ(mv_ui_file_dialog_show(app, w, &fd, on_dialog, &r), MV_OK);
    update_all(app);
    dlg = newest(app);
    type_text(dlg, "missing.txt");
    key(dlg, MV_KEY_ENTER);
    update_all(app);
    MV_CHECK(!r.called);
    MV_CHECK_EQ(mv_app_window_count(app), 2U);
    key(dlg, MV_KEY_ESCAPE);
    update_all(app);
    MV_CHECK(r.called && r.status == MV_ERROR_CANCELLED && r.paths.empty());

    // Save over an existing file asks first; Enter takes the default (No).
    r = DialogResult{};
    fd.kind = MV_FILE_DIALOG_SAVE;
    fd.file_name = "a.txt";
    MV_CHECK_EQ(mv_ui_file_dialog_show(app, w, &fd, on_dialog, &r), MV_OK);
    update_all(app);
    dlg = newest(app);
    key(dlg, MV_KEY_ENTER);
    update_all(app);
    MV_CHECK_EQ(mv_app_window_count(app), 3U); // the "replace?" box
    key(newest(app), MV_KEY_ENTER);             // No
    update_all(app);
    MV_CHECK(!r.called);
    key(dlg, MV_KEY_ENTER);
    update_all(app);
    key(newest(app), MV_KEY_TAB, MV_MOD_SHIFT); // No -> Yes
    key(newest(app), MV_KEY_ENTER);
    update_all(app);
    MV_CHECK(r.called && r.status == MV_OK && r.paths.size() == 1);

    // Folder picker: Enter on the start folder chooses it.
    r = DialogResult{};
    fd.kind = MV_FILE_DIALOG_FOLDER;
    fd.file_name = nullptr;
    MV_CHECK_EQ(mv_ui_file_dialog_show(app, w, &fd, on_dialog, &r), MV_OK);
    update_all(app);
    dlg = newest(app);
    type_text(dlg, "sub");
    key(dlg, MV_KEY_ENTER);
    update_all(app);
    MV_CHECK(r.called && r.status == MV_OK && r.paths.size() == 1 &&
             fs::path(r.paths[0]) == (dir / "sub").lexically_normal());

    // Destroying the app dismisses open dialogs: each callback still runs once.
    r = DialogResult{};
    m.buttons = MV_MESSAGE_BUTTONS_OK_CANCEL;
    MV_CHECK_EQ(mv_ui_message_box_show(app, w, &m, on_dialog, &r), MV_OK);
    DialogResult rf;
    fd.kind = MV_FILE_DIALOG_OPEN;
    MV_CHECK_EQ(mv_ui_file_dialog_show(app, nullptr, &fd, on_dialog, &rf), MV_OK);
    update_all(app);
    mv_app_destroy(app);
    MV_CHECK(r.called && r.status == MV_OK && r.button == MV_MESSAGE_BUTTON_CANCEL);
    MV_CHECK(rf.called && rf.status == MV_ERROR_CANCELLED);
    fs::remove_all(dir, ec);
#if defined(_WIN32)
    _putenv_s("MIYOV_DIALOG_BACKEND", "");
#else
    unsetenv("MIYOV_DIALOG_BACKEND");
#endif
}

// ---- mv_app_run and the last window ----------------------------------------------------------

void close_all_later(void *userdata) {
    auto *app = static_cast<mv_app *>(userdata);
    while (mv_app_window_count(app) > 0) {
        mv_ui_window_destroy(mv_app_window_at(app, 0));
    }
}

void quit_later(void *userdata) { mv_app_quit(static_cast<mv_app *>(userdata), 0); }

void test_run_and_last_window() {
    mv_app *app = make_app();
    make_window(app, "A");
    make_window(app, "B");
    MV_CHECK_EQ(mv_loop_post(close_all_later, app), MV_OK);
    MV_CHECK_EQ(mv_app_run(app), 0); // returns: the last window closed
    MV_CHECK_EQ(mv_app_window_count(app), 0U);

    make_window(app, "C");
    MV_CHECK_EQ(mv_app_set_quit_on_last_window_closed(app, false), MV_OK);
    MV_CHECK_EQ(mv_loop_post(close_all_later, app), MV_OK);
    MV_CHECK_EQ(mv_loop_post(quit_later, app), MV_OK);
    MV_CHECK_EQ(mv_app_run(app), 0); // ran until mv_app_quit
    MV_CHECK_EQ(mv_app_window_count(app), 0U);
    mv_app_destroy(app);
}

// A screen reader presses a button whose callback opens a window (a
// pop-out) while mv_app_run walks its windows to answer such requests.
struct A11yPopOut {
    mv_app *app = nullptr;
    mv_ui_window *win = nullptr;
    mv_widget *button = nullptr;
    mv_widget *panel = nullptr;
    int popped = 0;
};

void pop_panel(mv_widget *, uint32_t, void *userdata) {
    auto *t = static_cast<A11yPopOut *>(userdata);
    mv_ui_window *pw = nullptr;
    if (mv_widget_pop_out(t->panel, nullptr, &pw) == MV_OK && pw != nullptr) {
        ++t->popped;
    }
}

void press_from_screen_reader(void *userdata) {
    auto *t = static_cast<A11yPopOut *>(userdata);
    mv_a11y_action_request r{};
    r.struct_size = sizeof(r);
    r.action = MV_A11Y_ACTION_CLICK;
    r.target = mv_a11y_node_get_id(mv_widget_a11y_node(t->button));
    MV_CHECK_EQ(mv_a11y_tree_dispatch_action(mv_ui_window_a11y_tree(t->win), &r), MV_OK);
}

void check_popped_then_quit(void *userdata) {
    auto *t = static_cast<A11yPopOut *>(userdata);
    if (t->popped == 0 && mv_app_window_count(t->app) < 2) {
        MV_CHECK_EQ(mv_loop_post(check_popped_then_quit, t), MV_OK); // not handled yet
        return;
    }
    mv_app_quit(t->app, 0);
}

void test_a11y_action_opens_window_in_run() {
    A11yPopOut t;
    t.app = make_app();
    t.win = make_window(t.app, "Main");
    mv_widget *root = mv_ui_window_root(t.win);
    t.button = create(root, MV_WIDGET_BUTTON, "Pop out");
    t.panel = create(root, MV_WIDGET_COLUMN);
    mv_widget_set_accessible_label(t.panel, "Panel");
    create(t.panel, MV_WIDGET_LABEL, "inside");
    MV_CHECK_EQ(mv_widget_connect(t.button, MV_WIDGET_EVENT_ACTIVATE, pop_panel, &t, nullptr), MV_OK);
    mv_ui_window_update(t.win);
    MV_CHECK_EQ(mv_loop_post(press_from_screen_reader, &t), MV_OK);
    MV_CHECK_EQ(mv_loop_post(check_popped_then_quit, &t), MV_OK);
    MV_CHECK_EQ(mv_app_run(t.app), 0);
    MV_CHECK_EQ(t.popped, 1);
    MV_CHECK_EQ(mv_app_window_count(t.app), 2U);
    mv_app_destroy(t.app);
}

} // namespace

int main() {
    test_windows_and_reparent();
    test_pop_out();
    test_drag_and_drop();
    test_builtin_dialogs();
    test_run_and_last_window();
    test_a11y_action_opens_window_in_run();
    MV_TEST_MAIN_END();
}
