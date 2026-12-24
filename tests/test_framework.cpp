// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Layer 2 (miyov-ui) behavior on the headless backend: the widget tree, the
// 12 core widgets driven only by keyboard events, Tab focus ring, overlays
// (dropdown, dialog, context menu), accessibility nodes, signals and
// bindings, chrome preset switching, custom (plugin) widgets, and the
// mv_app_run lifecycle. Uses only public headers.

#include "mv_test.hpp"

#include <miyov/miyov.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

// ---- event helpers -----------------------------------------------------------

mv_event make(uint32_t type) {
    mv_event e{};
    e.struct_size = sizeof(e);
    e.type = type;
    return e;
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

void click(mv_ui_window *w, mv_point p, uint32_t button = MV_MOUSE_LEFT, uint32_t clicks = 1) {
    mv_event m = make(MV_EVENT_MOUSE_MOVE);
    m.data.mouse.position = p;
    mv_ui_window_dispatch_event(w, &m);
    mv_event b = make(MV_EVENT_MOUSE_BUTTON);
    b.data.mouse.position = p;
    b.data.mouse.button = button;
    b.data.mouse.pressed = true;
    b.data.mouse.clicks = clicks;
    mv_ui_window_dispatch_event(w, &b);
    b.data.mouse.pressed = false;
    mv_ui_window_dispatch_event(w, &b);
    mv_ui_window_update(w);
}

std::string text_of(mv_widget *w) {
    char buf[256];
    mv_widget_get_text(w, buf, sizeof(buf));
    return buf;
}

std::string a11y_label(mv_widget *w) {
    char buf[256] = {0};
    mv_a11y_node_get_label(mv_widget_a11y_node(w), buf, sizeof(buf));
    return buf;
}

uint32_t a11y_state(mv_widget *w) { return mv_a11y_node_get_state(mv_widget_a11y_node(w)); }

struct Counter {
    int activate = 0;
    int change = 0;
    int submit = 0;
    int close = 0;
    double last_value = -100.0;
};

void on_any(mv_widget *w, uint32_t signal, void *userdata) {
    auto *c = static_cast<Counter *>(userdata);
    switch (signal) {
    case MV_WIDGET_EVENT_ACTIVATE:
        ++c->activate;
        c->last_value = mv_widget_get_value(w);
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
    default:
        break;
    }
}

void connect_all(mv_widget *w, Counter *c) {
    for (uint32_t s = MV_WIDGET_EVENT_ACTIVATE; s <= MV_WIDGET_EVENT_CLOSE; ++s) {
        MV_CHECK_EQ(mv_widget_connect(w, s, on_any, c, nullptr), MV_OK);
    }
}

size_t row_text(size_t index, char *buffer, size_t size, void *) {
    const int n = std::snprintf(buffer, size, "Row %zu", index + 1);
    return n < 0 ? 0U : static_cast<size_t>(n);
}

mv_widget *create(mv_widget *parent, uint32_t kind, const char *text = nullptr) {
    mv_widget *w = nullptr;
    MV_CHECK_EQ(mv_widget_create(parent, kind, &w), MV_OK);
    if (w != nullptr && text != nullptr) {
        mv_widget_set_text(w, text);
    }
    return w;
}

struct Fixture {
    mv_app *app = nullptr;
    mv_ui_window *win = nullptr;
    mv_widget *root = nullptr;

    explicit Fixture(uint32_t chrome = MV_CHROME_WIN11, int32_t width = 720, int32_t height = 900) {
        mv_app_desc ad{};
        ad.struct_size = sizeof(ad);
        ad.name = "test_framework";
        ad.chrome = chrome;
        MV_CHECK_EQ(mv_app_create(&ad, &app), MV_OK);
        mv_ui_window_desc wd{};
        wd.struct_size = sizeof(wd);
        wd.title = "Framework test";
        wd.width = width;
        wd.height = height;
        wd.chrome = MV_CHROME_APP_DEFAULT;
        MV_CHECK_EQ(mv_ui_window_create(app, &wd, &win), MV_OK);
        root = mv_ui_window_root(win);
        MV_CHECK(root != nullptr);
    }
    ~Fixture() { mv_app_destroy(app); } // destroys the window and its widgets
    Fixture(const Fixture &) = delete;
    Fixture &operator=(const Fixture &) = delete;
};

// ---- tests ----------------------------------------------------------------------

void test_tree_basics() {
    Fixture f;
    MV_CHECK_EQ(mv_widget_get_kind(f.root), static_cast<uint32_t>(MV_WIDGET_COLUMN));
    MV_CHECK(mv_widget_window(f.root) == f.win);
    mv_widget *row = create(f.root, MV_WIDGET_ROW);
    mv_widget *a = create(row, MV_WIDGET_LABEL, "A");
    mv_widget *b = create(row, MV_WIDGET_LABEL, "B");
    MV_CHECK_EQ(mv_widget_child_count(row), 2U);
    MV_CHECK(mv_widget_child_at(row, 1) == b);
    MV_CHECK(mv_widget_parent(a) == row);
    mv_widget *bad = nullptr;
    MV_CHECK_EQ(mv_widget_create(f.root, 99, &bad), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_widget_create(f.root, MV_WIDGET_CUSTOM, &bad), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK(bad == nullptr);
    MV_CHECK_EQ(mv_ui_window_update(f.win), MV_OK);

    // Layout: B sits to the right of A in the row, below the title bar.
    mv_rect fa{};
    mv_rect fb{};
    mv_widget_get_frame(a, &fa);
    mv_widget_get_frame(b, &fb);
    MV_CHECK(fb.x > fa.x + fa.width - 0.5f);
    MV_CHECK(fa.y >= 32.0f); // WIN11 caption height
    MV_CHECK(fa.width > 0.0f && fa.height > 0.0f);

    // Text round trip, snprintf-style.
    char small[2];
    MV_CHECK_EQ(mv_widget_get_text(a, small, sizeof(small)), 1U);
    MV_CHECK_EQ(mv_widget_set_text(a, "Hello, world"), MV_OK);
    MV_CHECK(text_of(a) == "Hello, world");
    MV_CHECK(a11y_label(a) == "Hello, world");
    MV_CHECK_EQ(mv_widget_set_accessible_label(a, "Greeting"), MV_OK);
    MV_CHECK(a11y_label(a) == "Greeting");

    // Visibility and enabled state reach accessibility.
    MV_CHECK_EQ(mv_widget_set_visible(b, false), MV_OK);
    mv_ui_window_update(f.win);
    MV_CHECK(!mv_widget_is_visible(b));
    MV_CHECK((a11y_state(b) & MV_A11Y_STATE_HIDDEN) != 0U);
    mv_widget *btn = create(f.root, MV_WIDGET_BUTTON, "Off");
    MV_CHECK_EQ(mv_widget_set_enabled(btn, false), MV_OK);
    MV_CHECK((a11y_state(btn) & MV_A11Y_STATE_DISABLED) != 0U);
    MV_CHECK_EQ(mv_widget_focus(btn), MV_ERROR_INVALID_STATE);

    // Destroying a subtree removes its nodes.
    const size_t nodes = mv_a11y_tree_node_count(mv_ui_window_a11y_tree(f.win));
    mv_widget_destroy(row);
    MV_CHECK_EQ(mv_a11y_tree_node_count(mv_ui_window_a11y_tree(f.win)), nodes - 3U);
    MV_CHECK_EQ(mv_widget_child_count(f.root), 1U);
    mv_ui_window_update(f.win);
}

// Every widget kind: role, focusability and keyboard operation.
void test_widgets_keyboard() {
    Fixture f;
    mv_widget *label = create(f.root, MV_WIDGET_LABEL, "Settings");
    mv_widget *button = create(f.root, MV_WIDGET_BUTTON, "Save");
    mv_widget *input = create(f.root, MV_WIDGET_TEXT_INPUT);
    mv_widget *check = create(f.root, MV_WIDGET_CHECKBOX, "Remember me");
    mv_widget *toggle = create(f.root, MV_WIDGET_TOGGLE, "Wi-Fi");
    mv_widget *radio = create(f.root, MV_WIDGET_RADIO_GROUP, "Size");
    mv_widget *slider = create(f.root, MV_WIDGET_SLIDER, "Volume");
    mv_widget *drop = create(f.root, MV_WIDGET_DROPDOWN, "Color");
    mv_widget *list = create(f.root, MV_WIDGET_LIST_VIEW, "Files");
    mv_widget *scroll = create(f.root, MV_WIDGET_SCROLL_VIEW, "Log");
    mv_widget *menu = create(f.root, MV_WIDGET_CONTEXT_MENU, "Edit");
    mv_widget *modal = create(f.root, MV_WIDGET_MODAL, "Confirm");

    mv_widget_set_placeholder(input, "Name");
    for (const char *s : {"Small", "Medium", "Large"}) {
        mv_widget_add_item(radio, s);
    }
    for (const char *s : {"Red", "Green", "Blue"}) {
        mv_widget_add_item(drop, s);
    }
    for (const char *s : {"Cut", "Copy", "Paste"}) {
        mv_widget_add_item(menu, s);
    }
    MV_CHECK_EQ(mv_widget_add_item(button, "x"), MV_ERROR_UNSUPPORTED);
    mv_list_view_set_source(list, 50, row_text, nullptr);
    mv_widget_set_size(list, 300.0f, 120.0f);
    mv_widget_set_size(scroll, 300.0f, 80.0f);
    for (int i = 0; i < 10; ++i) {
        create(scroll, MV_WIDGET_LABEL, "Log line");
    }
    mv_widget *ok = create(modal, MV_WIDGET_BUTTON, "OK");
    mv_widget *cancel = create(modal, MV_WIDGET_BUTTON, "Cancel");
    MV_CHECK_EQ(mv_widget_set_context_menu(input, menu), MV_OK);
    MV_CHECK_EQ(mv_widget_set_context_menu(input, button), MV_ERROR_INVALID_ARGUMENT);
    mv_ui_window_update(f.win);

    // Roles.
    const struct {
        mv_widget *w;
        uint32_t role;
    } roles[] = {
        {label, MV_A11Y_ROLE_LABEL},          {button, MV_A11Y_ROLE_BUTTON},
        {input, MV_A11Y_ROLE_TEXT_INPUT},     {check, MV_A11Y_ROLE_CHECKBOX},
        {toggle, MV_A11Y_ROLE_SWITCH},        {radio, MV_A11Y_ROLE_RADIO_GROUP},
        {slider, MV_A11Y_ROLE_SLIDER},        {drop, MV_A11Y_ROLE_COMBO_BOX},
        {list, MV_A11Y_ROLE_LIST},            {scroll, MV_A11Y_ROLE_SCROLL_VIEW},
        {menu, MV_A11Y_ROLE_MENU},            {modal, MV_A11Y_ROLE_DIALOG},
    };
    for (const auto &r : roles) {
        MV_CHECK(mv_widget_a11y_node(r.w) != nullptr);
        MV_CHECK_EQ(mv_a11y_node_get_role(mv_widget_a11y_node(r.w)), r.role);
    }
    MV_CHECK((a11y_state(modal) & MV_A11Y_STATE_HIDDEN) != 0U); // closed
    MV_CHECK((a11y_state(menu) & MV_A11Y_STATE_HIDDEN) != 0U);

    // Tab order: every interactive in-flow widget, in tree order, wrapping.
    mv_widget *expected[] = {button, input, check, toggle, radio, slider, drop, list, scroll};
    for (mv_widget *w : expected) {
        key(f.win, MV_KEY_TAB);
        MV_CHECK(mv_ui_window_get_focus(f.win) == w);
        MV_CHECK(mv_widget_has_focus(w));
        // Screen readers follow keyboard focus.
        const mv_a11y_node_id focus = mv_a11y_tree_get_focus(mv_ui_window_a11y_tree(f.win));
        MV_CHECK(focus != 0U);
        if ((a11y_state(w) & MV_A11Y_STATE_FOCUSABLE) == 0U) {
            std::fprintf(stderr, "not focusable for AT: kind %u\n", mv_widget_get_kind(w));
            MV_CHECK(false);
        }
    }
    key(f.win, MV_KEY_TAB);
    MV_CHECK(mv_ui_window_get_focus(f.win) == button); // wrapped
    key(f.win, MV_KEY_TAB, MV_MOD_SHIFT);
    MV_CHECK(mv_ui_window_get_focus(f.win) == scroll);

    Counter cb, ci, cc, ct, cr, cs, cd, cl, cm, cmod;
    connect_all(button, &cb);
    connect_all(input, &ci);
    connect_all(check, &cc);
    connect_all(toggle, &ct);
    connect_all(radio, &cr);
    connect_all(slider, &cs);
    connect_all(drop, &cd);
    connect_all(list, &cl);
    connect_all(menu, &cm);
    connect_all(modal, &cmod);

    // Button: Space and Enter.
    mv_widget_focus(button);
    key(f.win, MV_KEY_SPACE);
    key(f.win, MV_KEY_ENTER);
    MV_CHECK_EQ(cb.activate, 2);

    // Checkbox: Space toggles; Toggle: Space and Enter.
    mv_widget_focus(check);
    key(f.win, MV_KEY_SPACE);
    MV_CHECK(mv_widget_get_value(check) == 1.0);
    MV_CHECK((a11y_state(check) & MV_A11Y_STATE_CHECKED) != 0U);
    key(f.win, MV_KEY_SPACE);
    MV_CHECK(mv_widget_get_value(check) == 0.0);
    MV_CHECK_EQ(cc.change, 2);
    mv_widget_focus(toggle);
    key(f.win, MV_KEY_ENTER);
    MV_CHECK(mv_widget_get_value(toggle) == 1.0);
    MV_CHECK((a11y_state(toggle) & MV_A11Y_STATE_CHECKED) != 0U);

    // RadioGroup: arrows move the selection.
    mv_widget_focus(radio);
    key(f.win, MV_KEY_DOWN);
    MV_CHECK(mv_widget_get_value(radio) == 0.0);
    key(f.win, MV_KEY_DOWN);
    MV_CHECK(mv_widget_get_value(radio) == 1.0);
    key(f.win, MV_KEY_END);
    MV_CHECK(mv_widget_get_value(radio) == 2.0);
    key(f.win, MV_KEY_UP);
    MV_CHECK(mv_widget_get_value(radio) == 1.0);
    MV_CHECK(cr.change >= 3);

    // Slider: range, step, arrows, Home/End, numeric value for AT.
    MV_CHECK_EQ(mv_widget_set_range(slider, 0.0, 10.0, 1.0), MV_OK);
    MV_CHECK_EQ(mv_widget_set_range(slider, 5.0, 1.0, 1.0), MV_ERROR_INVALID_ARGUMENT);
    mv_widget_set_value(slider, 3.0);
    mv_widget_focus(slider);
    key(f.win, MV_KEY_RIGHT);
    MV_CHECK(mv_widget_get_value(slider) == 4.0);
    key(f.win, MV_KEY_LEFT);
    key(f.win, MV_KEY_LEFT);
    MV_CHECK(mv_widget_get_value(slider) == 2.0);
    key(f.win, MV_KEY_END);
    MV_CHECK(mv_widget_get_value(slider) == 10.0);
    key(f.win, MV_KEY_HOME);
    MV_CHECK(mv_widget_get_value(slider) == 0.0);
    mv_widget_set_value(slider, 99.0);
    MV_CHECK(mv_widget_get_value(slider) == 10.0); // clamped
    double numeric = -1.0;
    MV_CHECK_EQ(mv_a11y_node_get_numeric_value(mv_widget_a11y_node(slider), &numeric), MV_OK);
    MV_CHECK(numeric == 10.0);

    // Dropdown: arrows while closed; Space opens, arrows + Enter choose.
    mv_widget_focus(drop);
    MV_CHECK(mv_widget_get_value(drop) == -1.0);
    key(f.win, MV_KEY_DOWN);
    MV_CHECK(mv_widget_get_value(drop) == 0.0);
    key(f.win, MV_KEY_SPACE);
    MV_CHECK(mv_widget_is_open(drop));
    MV_CHECK((a11y_state(drop) & MV_A11Y_STATE_EXPANDED) != 0U);
    key(f.win, MV_KEY_DOWN);
    key(f.win, MV_KEY_DOWN);
    key(f.win, MV_KEY_ENTER);
    MV_CHECK(!mv_widget_is_open(drop));
    MV_CHECK(mv_widget_get_value(drop) == 2.0);
    MV_CHECK(mv_ui_window_get_focus(f.win) == drop);
    key(f.win, MV_KEY_DOWN, MV_MOD_ALT);
    MV_CHECK(mv_widget_is_open(drop));
    key(f.win, MV_KEY_ESCAPE);
    MV_CHECK(!mv_widget_is_open(drop));
    MV_CHECK(mv_widget_get_value(drop) == 2.0);
    MV_CHECK(mv_ui_window_get_focus(f.win) == drop);

    // ListView: selection, paging, activation.
    mv_widget_focus(list);
    key(f.win, MV_KEY_DOWN);
    MV_CHECK(mv_widget_get_value(list) == 0.0);
    key(f.win, MV_KEY_END);
    MV_CHECK(mv_widget_get_value(list) == 49.0);
    key(f.win, MV_KEY_PAGE_UP);
    MV_CHECK(mv_widget_get_value(list) < 49.0);
    key(f.win, MV_KEY_HOME);
    MV_CHECK(mv_widget_get_value(list) == 0.0);
    key(f.win, MV_KEY_ENTER);
    MV_CHECK_EQ(cl.activate, 1);

    // ScrollView: keys scroll; value = offset.
    mv_widget_focus(scroll);
    MV_CHECK(mv_widget_get_value(scroll) == 0.0);
    key(f.win, MV_KEY_PAGE_DOWN);
    MV_CHECK(mv_widget_get_value(scroll) > 0.0);
    key(f.win, MV_KEY_HOME);
    MV_CHECK(mv_widget_get_value(scroll) == 0.0);
    key(f.win, MV_KEY_END);
    const double bottom = mv_widget_get_value(scroll);
    MV_CHECK(bottom > 0.0);
    // Focusing the last label scrolls it into view: a no-op at the bottom.
    mv_widget *last = mv_widget_child_at(scroll, 9);
    MV_CHECK_EQ(mv_widget_scroll_into_view(mv_widget_child_at(scroll, 0)), MV_OK);
    mv_ui_window_update(f.win);
    MV_CHECK(mv_widget_get_value(scroll) == 0.0);
    MV_CHECK_EQ(mv_widget_scroll_into_view(last), MV_OK);
    mv_ui_window_update(f.win);
    MV_CHECK(mv_widget_get_value(scroll) > 0.0);

    // TextInput: typing, selection, clipboard, undo/redo, submit.
    mv_widget_focus(input);
    type_text(f.win, "hello");
    type_text(f.win, " ");
    type_text(f.win, "world");
    MV_CHECK(text_of(input) == "hello world");
    MV_CHECK(ci.change >= 3);
    key(f.win, MV_KEY_BACKSPACE, MV_MOD_CTRL); // delete word
    MV_CHECK(text_of(input) == "hello ");
    key(f.win, MV_KEY_Z, MV_MOD_CTRL);
    MV_CHECK(text_of(input) == "hello world");
    key(f.win, MV_KEY_Y, MV_MOD_CTRL);
    MV_CHECK(text_of(input) == "hello ");
    key(f.win, MV_KEY_Z, MV_MOD_CTRL);
    key(f.win, MV_KEY_HOME);
    key(f.win, MV_KEY_RIGHT, MV_MOD_SHIFT | MV_MOD_CTRL); // select "hello"
    key(f.win, MV_KEY_C, MV_MOD_CTRL);
    char clip[64] = {0};
    mv_clipboard_get_text(mv_ui_window_native(f.win), clip, sizeof(clip));
    MV_CHECK(std::strncmp(clip, "hello", 5) == 0);
    key(f.win, MV_KEY_END);
    key(f.win, MV_KEY_V, MV_MOD_CTRL);
    MV_CHECK(text_of(input).rfind("hello world", 0) == 0);
    MV_CHECK(text_of(input).size() > std::strlen("hello world"));
    key(f.win, MV_KEY_Z, MV_MOD_CTRL); // the paste alone is undone
    MV_CHECK(text_of(input) == "hello world");
    key(f.win, MV_KEY_Y, MV_MOD_CTRL);
    MV_CHECK(text_of(input).size() > std::strlen("hello world"));
    key(f.win, MV_KEY_A, MV_MOD_CTRL);
    key(f.win, MV_KEY_X, MV_MOD_CTRL);
    MV_CHECK(text_of(input).empty());
    key(f.win, MV_KEY_Z, MV_MOD_CTRL);
    MV_CHECK(!text_of(input).empty());
    key(f.win, MV_KEY_A, MV_MOD_CTRL);
    type_text(f.win, "é");
    MV_CHECK(text_of(input) == "é");
    key(f.win, MV_KEY_BACKSPACE);
    MV_CHECK(text_of(input).empty()); // a whole code point
    type_text(f.win, "done");
    key(f.win, MV_KEY_ENTER);
    MV_CHECK_EQ(ci.submit, 1);
    char value[64] = {0};
    mv_a11y_node_get_value(mv_widget_a11y_node(input), value, sizeof(value));
    MV_CHECK(std::strcmp(value, "done") == 0);

    // Context menu: Shift+F10 on the input, arrows, Enter.
    key(f.win, MV_KEY_F10, MV_MOD_SHIFT);
    MV_CHECK(mv_widget_is_open(menu));
    MV_CHECK((a11y_state(menu) & MV_A11Y_STATE_HIDDEN) == 0U);
    key(f.win, MV_KEY_DOWN);
    key(f.win, MV_KEY_ENTER);
    MV_CHECK(!mv_widget_is_open(menu));
    MV_CHECK_EQ(cm.activate, 1);
    MV_CHECK(cm.last_value == 1.0); // "Copy"
    MV_CHECK_EQ(cm.close, 1);
    MV_CHECK(mv_ui_window_get_focus(f.win) == input); // focus restored
    key(f.win, MV_KEY_F10, MV_MOD_SHIFT);
    key(f.win, MV_KEY_ESCAPE);
    MV_CHECK(!mv_widget_is_open(menu));
    MV_CHECK_EQ(cm.activate, 1);

    // Modal: focus moves in, Tab stays in, Escape closes and restores focus.
    mv_widget_focus(button);
    MV_CHECK_EQ(mv_widget_open(modal, nullptr), MV_OK);
    mv_ui_window_update(f.win);
    MV_CHECK(mv_widget_is_open(modal));
    MV_CHECK((a11y_state(modal) & MV_A11Y_STATE_MODAL) != 0U);
    MV_CHECK(mv_ui_window_get_focus(f.win) == ok);
    key(f.win, MV_KEY_TAB);
    MV_CHECK(mv_ui_window_get_focus(f.win) == cancel);
    key(f.win, MV_KEY_TAB);
    MV_CHECK(mv_ui_window_get_focus(f.win) == ok); // trapped
    key(f.win, MV_KEY_TAB, MV_MOD_SHIFT);
    MV_CHECK(mv_ui_window_get_focus(f.win) == cancel);
    // The window behind ignores the pointer.
    click(f.win, center(check));
    MV_CHECK(mv_widget_get_value(check) == 0.0);
    key(f.win, MV_KEY_ESCAPE);
    MV_CHECK(!mv_widget_is_open(modal));
    MV_CHECK_EQ(cmod.close, 1);
    MV_CHECK(mv_ui_window_get_focus(f.win) == button);
    MV_CHECK((a11y_state(modal) & MV_A11Y_STATE_HIDDEN) != 0U);

    // Pointer: click a button, a checkbox, pick a dropdown item.
    click(f.win, center(button));
    MV_CHECK_EQ(cb.activate, 3);
    click(f.win, center(check));
    MV_CHECK(mv_widget_get_value(check) == 1.0);
    click(f.win, center(drop));
    MV_CHECK(mv_widget_is_open(drop));
    click(f.win, mv_point{2.0f, 880.0f}); // outside: dismiss
    MV_CHECK(!mv_widget_is_open(drop));
    MV_CHECK(mv_widget_get_value(drop) == 2.0);
    click(f.win, center(input), MV_MOUSE_RIGHT);
    MV_CHECK(mv_widget_is_open(menu));
    key(f.win, MV_KEY_ESCAPE);

    mv_ui_frame_stats stats{};
    stats.struct_size = sizeof(stats);
    MV_CHECK_EQ(mv_ui_window_get_frame_stats(f.win, &stats), MV_OK);
    if (stats.frames <= 10U) {
        std::fprintf(stderr, "frames %llu\n", static_cast<unsigned long long>(stats.frames));
        MV_CHECK(false);
    }
}

// Only the visible rows of a huge list exist for assistive technology.
void test_list_virtualization() {
    Fixture f;
    mv_widget *list = create(f.root, MV_WIDGET_LIST_VIEW, "Big");
    mv_widget_set_size(list, 400.0f, 300.0f);
    mv_ui_window_update(f.win);
    mv_a11y_tree *tree = mv_ui_window_a11y_tree(f.win);
    const size_t before = mv_a11y_tree_node_count(tree);
    MV_CHECK_EQ(mv_list_view_set_source(list, 1000000, row_text, nullptr), MV_OK);
    mv_ui_window_update(f.win);
    const size_t rows = mv_a11y_tree_node_count(tree) - before;
    MV_CHECK(rows > 5U && rows < 40U);
    MV_CHECK_EQ(mv_list_view_scroll_to(list, 999999), MV_OK);
    MV_CHECK_EQ(mv_list_view_scroll_to(list, 1000000), MV_ERROR_INVALID_ARGUMENT);
    mv_ui_window_update(f.win);
    MV_CHECK(mv_a11y_tree_node_count(tree) - before <= rows + 1U);
    mv_widget_focus(list);
    key(f.win, MV_KEY_END);
    MV_CHECK(mv_widget_get_value(list) == 999999.0);
    // The focused node is the selected row, not the list.
    MV_CHECK(mv_a11y_tree_get_focus(tree) != mv_a11y_node_get_id(mv_widget_a11y_node(list)));
    MV_CHECK_EQ(mv_list_view_set_source(list, 0, nullptr, nullptr), MV_OK);
    mv_ui_window_update(f.win);
    MV_CHECK_EQ(mv_a11y_tree_node_count(tree), before);
}

// ---- signals ----------------------------------------------------------------------

void count_signal(mv_signal *, void *userdata) { ++*static_cast<int *>(userdata); }

void sum_compute(mv_signal *target, void *userdata) {
    auto **deps = static_cast<mv_signal **>(userdata);
    mv_signal_set_number(target, mv_signal_get_number(deps[0]) + mv_signal_get_number(deps[1]));
}

void label_compute(mv_signal *target, void *userdata) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "Volume %.0f", mv_signal_get_number(static_cast<mv_signal *>(userdata)));
    mv_signal_set_text(target, buf);
}

void test_signals() {
    Fixture f;
    mv_signal *a = nullptr;
    mv_signal *b = nullptr;
    MV_CHECK_EQ(mv_signal_create_number(f.app, 1.0, &a), MV_OK);
    MV_CHECK_EQ(mv_signal_create_number(f.app, 2.0, &b), MV_OK);
    mv_signal *deps[2] = {a, b};
    mv_signal *sum = nullptr;
    MV_CHECK_EQ(mv_signal_create_computed(f.app, MV_SIGNAL_NUMBER, deps, 2, sum_compute, deps, &sum), MV_OK);
    MV_CHECK(mv_signal_get_number(sum) == 3.0);
    int notified = 0;
    uint32_t sub = 0;
    MV_CHECK_EQ(mv_signal_subscribe(sum, count_signal, &notified, &sub), MV_OK);
    mv_signal_set_number(a, 10.0);
    MV_CHECK(mv_signal_get_number(sum) == 12.0);
    MV_CHECK_EQ(notified, 1);
    mv_signal_set_number(a, 10.0); // equal: nobody notified
    MV_CHECK_EQ(notified, 1);

    // Batches coalesce notifications.
    mv_app_batch_begin(f.app);
    mv_signal_set_number(a, 20.0);
    mv_signal_set_number(b, 30.0);
    MV_CHECK_EQ(notified, 1);
    mv_app_batch_end(f.app);
    MV_CHECK(mv_signal_get_number(sum) == 50.0);
    MV_CHECK(notified >= 2 && notified <= 3);
    MV_CHECK_EQ(mv_signal_set_text(a, "x"), MV_ERROR_INVALID_ARGUMENT);

    // Two-way binding: slider <-> signal -> computed text -> label.
    mv_widget *slider = create(f.root, MV_WIDGET_SLIDER, "Volume");
    mv_widget *label = create(f.root, MV_WIDGET_LABEL);
    mv_widget_set_range(slider, 0.0, 100.0, 1.0);
    mv_signal *volume = nullptr;
    MV_CHECK_EQ(mv_signal_create_number(f.app, 40.0, &volume), MV_OK);
    mv_signal *text = nullptr;
    MV_CHECK_EQ(mv_signal_create_computed(f.app, MV_SIGNAL_TEXT, &volume, 1, label_compute, volume, &text), MV_OK);
    MV_CHECK_EQ(mv_widget_bind(slider, MV_WIDGET_PROP_VALUE, volume), MV_OK);
    MV_CHECK_EQ(mv_widget_bind(label, MV_WIDGET_PROP_TEXT, text), MV_OK);
    MV_CHECK(mv_widget_get_value(slider) == 40.0);
    MV_CHECK(text_of(label) == "Volume 40");
    mv_signal_set_number(volume, 55.0);
    MV_CHECK(mv_widget_get_value(slider) == 55.0);
    MV_CHECK(text_of(label) == "Volume 55");
    mv_widget_focus(slider);
    key(f.win, MV_KEY_RIGHT);
    MV_CHECK(mv_signal_get_number(volume) == 56.0); // widget -> signal
    MV_CHECK(text_of(label) == "Volume 56");

    // ENABLED / VISIBLE bindings.
    mv_signal *on = nullptr;
    mv_signal_create_number(f.app, 0.0, &on);
    MV_CHECK_EQ(mv_widget_bind(slider, MV_WIDGET_PROP_ENABLED, on), MV_OK);
    MV_CHECK(!mv_widget_is_enabled(slider));
    mv_signal_set_number(on, 1.0);
    MV_CHECK(mv_widget_is_enabled(slider));
    MV_CHECK_EQ(mv_widget_bind(label, MV_WIDGET_PROP_VISIBLE, on), MV_OK);
    mv_signal_set_number(on, 0.0);
    MV_CHECK(!mv_widget_is_visible(label));

    // Destroying a bound widget or a dependency is safe.
    mv_widget_destroy(label);
    mv_signal_set_number(volume, 1.0);
    mv_signal_destroy(volume); // its computed text signal stops updating
    mv_signal_destroy(text);
    MV_CHECK_EQ(mv_signal_unsubscribe(sum, sub), MV_OK);
    const double frozen = mv_signal_get_number(sum);
    mv_signal_destroy(a);
    mv_signal_set_number(b, 1.0); // sum read `a`: it keeps its last value
    MV_CHECK(mv_signal_get_number(sum) == frozen);
    mv_ui_window_update(f.win);
    // The rest are destroyed with the app.
}

// ---- chrome presets ---------------------------------------------------------------

// The scale of headless windows created next; "" is the default again.
void set_headless_scale(const char *scale) {
#ifdef _WIN32
    _putenv_s("MIYOV_SCALE", scale);
#else
    if (*scale != '\0') {
        setenv("MIYOV_SCALE", scale, 1);
    } else {
        unsetenv("MIYOV_SCALE");
    }
#endif
}

// The macOS preset shows a symbol in each window button while the pointer is
// over the group. Each one stays well inside its 12 px disc at every scale.
void test_macos_button_symbols() {
    for (const char *scale : {"1", "1.25", "1.5", "1.75", "2"}) {
        set_headless_scale(scale);
        Fixture f(MV_CHROME_MACOS, 300, 200);
        const auto pixels = [&](int32_t *w, int32_t *h) {
            const uint8_t *px = nullptr;
            MV_CHECK_EQ(mv_canvas_read_pixels(mv_ui_window_canvas(f.win), &px, w, h), MV_OK);
            return px != nullptr ? std::vector<uint8_t>(px, px + static_cast<size_t>(*w) * static_cast<size_t>(*h) * 4U)
                                 : std::vector<uint8_t>();
        };
        int32_t w = 0;
        int32_t h = 0;
        mv_ui_window_update(f.win);
        const std::vector<uint8_t> plain = pixels(&w, &h);
        mv_event m = make(MV_EVENT_MOUSE_MOVE);
        m.data.mouse.position = mv_point{30.0f, 19.0f}; // between close and minimize
        mv_ui_window_dispatch_event(f.win, &m);
        mv_ui_window_update(f.win);
        const std::vector<uint8_t> hovered = pixels(&w, &h);
        MV_CHECK(!plain.empty() && plain.size() == hovered.size());
        if (plain.empty() || plain.size() != hovered.size()) {
            break;
        }
        const float s = static_cast<float>(w) / 300.0f;
        MV_CHECK(std::fabs(s - static_cast<float>(std::atof(scale))) < 0.01f);
        int inked[3] = {0, 0, 0};
        int outside = 0;
        for (int32_t y = 0; y < h; ++y) {
            for (int32_t x = 0; x < w; ++x) {
                const size_t at = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4U;
                if (std::memcmp(&plain[at], &hovered[at], 4) == 0) {
                    continue;
                }
                bool inside = false;
                for (int i = 0; i < 3; ++i) { // discs at x = 20, 40, 60
                    const float dx = static_cast<float>(x) + 0.5f - (20.0f + 20.0f * static_cast<float>(i)) * s;
                    const float dy = static_cast<float>(y) + 0.5f - 19.0f * s;
                    if (std::sqrt(dx * dx + dy * dy) <= 5.0f * s + 0.75f) {
                        ++inked[i];
                        inside = true;
                    }
                }
                outside += inside ? 0 : 1;
            }
        }
        MV_CHECK_EQ(outside, 0);
        MV_CHECK(inked[0] > 0 && inked[1] > 0 && inked[2] > 0);
    }
    set_headless_scale("");
}

void test_chrome_switching() {
    Fixture f(MV_CHROME_MACOS);
    mv_widget *label = create(f.root, MV_WIDGET_LABEL, "Body");
    mv_ui_window_update(f.win);
    MV_CHECK_EQ(mv_ui_window_get_chrome(f.win), static_cast<uint32_t>(MV_CHROME_MACOS));
    MV_CHECK(std::strcmp(mv_ui_window_theme(f.win), "macos-light") == 0);
    const size_t nodes = mv_a11y_tree_node_count(mv_ui_window_a11y_tree(f.win));
    mv_rect first{};
    mv_widget_get_frame(label, &first);

    const uint32_t presets[] = {MV_CHROME_WIN11, MV_CHROME_LINUX, MV_CHROME_MACOS, MV_CHROME_WIN11};
    const char *themes[] = {"win11-light", "linux-light", "macos-light", "win11-light"};
    for (size_t i = 0; i < 4; ++i) {
        mv_ui_window_reset_frame_stats(f.win);
        MV_CHECK_EQ(mv_ui_window_set_chrome(f.win, presets[i]), MV_OK);
        MV_CHECK_EQ(mv_ui_window_update(f.win), MV_OK);
        MV_CHECK_EQ(mv_ui_window_get_chrome(f.win), presets[i]);
        MV_CHECK(std::strcmp(mv_ui_window_theme(f.win), themes[i]) == 0);
        mv_rect fr{};
        mv_widget_get_frame(label, &fr);
        MV_CHECK(fr.y > 30.0f); // content stays below the new title bar
        // Same font and size with every preset: the text is not reflowed.
        MV_CHECK(fr.width == first.width && fr.height == first.height);
        // Caption buttons stay published, no node leaks.
        MV_CHECK_EQ(mv_a11y_tree_node_count(mv_ui_window_a11y_tree(f.win)), nodes);
        mv_ui_frame_stats st{};
        st.struct_size = sizeof(st);
        mv_ui_window_get_frame_stats(f.win, &st);
        MV_CHECK(st.worst_frame_ms < 100.0); // repainted at once, not rebuilt
    }
    // Dark scheme follows through the automatic theme.
    MV_CHECK_EQ(mv_app_set_color_scheme(f.app, MV_COLOR_SCHEME_DARK), MV_OK);
    MV_CHECK(std::strcmp(mv_ui_window_theme(f.win), "win11-dark") == 0);
    MV_CHECK_EQ(mv_app_set_theme(f.app, "macos-light"), MV_OK);
    MV_CHECK(std::strcmp(mv_ui_window_theme(f.win), "macos-light") == 0);
    MV_CHECK_EQ(mv_app_set_theme(f.app, nullptr), MV_OK);
    MV_CHECK(std::strcmp(mv_ui_window_theme(f.win), "win11-dark") == 0);
    MV_CHECK_EQ(mv_ui_window_set_chrome(f.win, 42), MV_ERROR_INVALID_ARGUMENT);
    mv_ui_window_update(f.win);
}

// ---- shortcuts, tasks, timers, run loop ----------------------------------------------

bool on_shortcut(mv_ui_window *, uint32_t, void *userdata) {
    ++*static_cast<int *>(userdata);
    return true;
}

void quit_task(mv_app *app, void *userdata) {
    ++*static_cast<int *>(userdata);
    mv_app_quit(app, 5);
}

void tick(mv_app *, void *userdata) { ++*static_cast<int *>(userdata); }

void test_shortcuts_and_run() {
    Fixture f;
    int window_hits = 0;
    int app_hits = 0;
    uint32_t id = 0;
    MV_CHECK_EQ(mv_ui_window_add_shortcut(f.win, MV_KEY_S, MV_MOD_CTRL, on_shortcut, &window_hits, &id), MV_OK);
    MV_CHECK_EQ(mv_app_add_shortcut(f.app, MV_KEY_Q, MV_MOD_CTRL, on_shortcut, &app_hits, nullptr), MV_OK);
    key(f.win, MV_KEY_S, MV_MOD_CTRL);
    key(f.win, MV_KEY_Q, MV_MOD_CTRL);
    key(f.win, MV_KEY_S); // no modifiers: not the shortcut
    MV_CHECK_EQ(window_hits, 1);
    MV_CHECK_EQ(app_hits, 1);
    // A focused text input keeps its own Ctrl+A etc. but not Ctrl+S.
    mv_widget *input = create(f.root, MV_WIDGET_TEXT_INPUT);
    mv_widget_focus(input);
    key(f.win, MV_KEY_S, MV_MOD_CTRL);
    MV_CHECK_EQ(window_hits, 2);
    MV_CHECK_EQ(mv_ui_window_remove_shortcut(f.win, id), MV_OK);
    key(f.win, MV_KEY_S, MV_MOD_CTRL);
    MV_CHECK_EQ(window_hits, 2);

    int ticks = 0;
    int ran = 0;
    uint32_t timer = 0;
    MV_CHECK_EQ(mv_app_add_timer(f.app, 1, 1, tick, &ticks, &timer), MV_OK);
    MV_CHECK_EQ(mv_app_add_timer(f.app, 30, 0, quit_task, &ran, nullptr), MV_OK);
    MV_CHECK_EQ(mv_app_run(f.app), 5);
    MV_CHECK_EQ(ran, 1);
    MV_CHECK(ticks >= 2);
    MV_CHECK_EQ(mv_app_remove_timer(f.app, timer), MV_OK);
    MV_CHECK_EQ(mv_app_remove_timer(f.app, timer), MV_ERROR_NOT_FOUND);

    ran = 0;
    MV_CHECK_EQ(mv_app_post(f.app, quit_task, &ran), MV_OK);
    MV_CHECK_EQ(mv_app_run(f.app), 5);
    MV_CHECK_EQ(ran, 1);

    // The same loop, one turn at a time.
    ran = 0;
    int32_t code = -1;
    MV_CHECK(mv_app_step(f.app, 0, &code)); // nothing pending: returns at once
    MV_CHECK_EQ(code, 0);
    MV_CHECK_EQ(mv_app_add_timer(f.app, 20, 0, quit_task, &ran, nullptr), MV_OK);
    int turns = 0;
    while (mv_app_step(f.app, 5, &code)) {
        MV_CHECK(++turns < 1000);
    }
    MV_CHECK(turns >= 2); // the waits ended after 5 ms, before the timer
    MV_CHECK_EQ(code, 5);
    MV_CHECK_EQ(ran, 1);
    MV_CHECK(mv_app_step(f.app, 0, nullptr)); // the quit was used up
    MV_CHECK(!mv_app_step(nullptr, 0, &code));

    // Closing the last window ends the run loop.
    mv_event close = make(MV_EVENT_CLOSE_REQUESTED);
    mv_ui_window_dispatch_event(f.win, &close);
    MV_CHECK(!mv_app_step(f.app, MV_WAIT_FOREVER, &code));
    MV_CHECK_EQ(code, 0);
    MV_CHECK_EQ(mv_app_run(f.app), 0);
}

// ---- custom (plugin) widgets ---------------------------------------------------------

struct Gauge {
    int paints = 0;
    int events = 0;
    mv_rect bounds{};
    mv_point wheel_at{};
    bool a11y = false;
};

void *gauge_create(void *, mv_widget *) { return new Gauge(); }
void gauge_destroy(void *instance) { delete static_cast<Gauge *>(instance); }
mv_result gauge_measure(void *, mv_size, mv_size *out) {
    *out = mv_size{120.0f, 24.0f};
    return MV_OK;
}
mv_result gauge_arrange(void *instance, const mv_rect *bounds) {
    static_cast<Gauge *>(instance)->bounds = *bounds;
    return MV_OK;
}
mv_result gauge_paint(void *instance, mv_canvas *canvas, const mv_rect *) {
    auto *g = static_cast<Gauge *>(instance);
    ++g->paints;
    mv_canvas_fill_rect(canvas, &g->bounds, mv_color{0.0f, 0.5f, 1.0f, 1.0f});
    return MV_OK;
}
bool gauge_event(void *instance, const mv_event *event) {
    if (event->type == MV_EVENT_MOUSE_WHEEL) {
        static_cast<Gauge *>(instance)->wheel_at = event->data.wheel.position;
        return true;
    }
    if (event->type == MV_EVENT_KEY || event->type == MV_EVENT_MOUSE_BUTTON) {
        ++static_cast<Gauge *>(instance)->events;
        return true;
    }
    return false;
}
mv_result gauge_a11y(void *instance, mv_a11y_node *node) {
    static_cast<Gauge *>(instance)->a11y = true;
    mv_a11y_node_set_numeric_value(node, 0.5, 0.0, 1.0, 0.0);
    return MV_OK;
}

void test_custom_widget() {
    mv_widget_class_vtable vt{};
    vt.struct_size = sizeof(vt);
    vt.abi_version = MV_API_VERSION;
    vt.class_name = "test.Gauge";
    vt.create = gauge_create;
    vt.destroy = gauge_destroy;
    vt.measure = gauge_measure;
    vt.arrange = gauge_arrange;
    vt.paint = gauge_paint;
    vt.handle_event = gauge_event;
    vt.build_a11y = gauge_a11y;
    mv_widget_class_id cls = 0;
    MV_CHECK_EQ(mv_register_widget_class(&vt, &cls), MV_OK);
    {
        Fixture f;
        mv_widget *w = nullptr;
        MV_CHECK_EQ(mv_widget_create_custom(f.root, cls, &w), MV_OK);
        mv_widget *missing = nullptr;
        MV_CHECK_EQ(mv_widget_create_custom(f.root, cls + 100, &missing), MV_ERROR_NOT_FOUND);
        MV_CHECK(w != nullptr);
        auto *g = static_cast<Gauge *>(mv_widget_custom_instance(w));
        MV_CHECK(g != nullptr);
        mv_ui_window_update(f.win);
        MV_CHECK(g->paints >= 1);
        MV_CHECK(g->bounds.width == 120.0f && g->bounds.height == 24.0f);
        MV_CHECK(g->a11y);
        double v = 0.0;
        MV_CHECK_EQ(mv_a11y_node_get_numeric_value(mv_widget_a11y_node(w), &v), MV_OK);
        MV_CHECK(v == 0.5);
        click(f.win, center(w));
        MV_CHECK(g->events >= 1);
        mv_event wheel{};
        wheel.struct_size = sizeof(wheel);
        wheel.type = MV_EVENT_MOUSE_WHEEL;
        wheel.data.wheel.delta_y = -1.0f;
        wheel.data.wheel.position = center(w);
        mv_ui_window_dispatch_event(f.win, &wheel);
        MV_CHECK(g->wheel_at.x == center(w).x && g->wheel_at.y == center(w).y);
        MV_CHECK_EQ(mv_widget_get_kind(w), static_cast<uint32_t>(MV_WIDGET_CUSTOM));
    }
    MV_CHECK_EQ(mv_unregister_widget_class(cls), MV_OK);
}

void test_window_lifecycle() {
    Fixture f(MV_CHROME_LINUX);
    mv_ui_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.width = 300;
    wd.height = 200;
    wd.flags = MV_WINDOW_HIDDEN;
    wd.chrome = MV_CHROME_NATIVE;
    mv_ui_window *second = nullptr;
    MV_CHECK_EQ(mv_ui_window_create(f.app, &wd, &second), MV_OK);
    MV_CHECK_EQ(mv_ui_window_get_chrome(second), static_cast<uint32_t>(MV_CHROME_NATIVE));
    MV_CHECK_EQ(mv_ui_window_show(second), MV_OK);
    MV_CHECK(mv_ui_window_app(second) == f.app);
    MV_CHECK_EQ(mv_ui_window_set_title(second, "Second"), MV_OK);
    create(mv_ui_window_root(second), MV_WIDGET_BUTTON, "Go");
    mv_ui_window_update(second);
    // Resize and DPI changes relayout and repaint.
    mv_event r = make(MV_EVENT_RESIZE);
    r.data.resize.width = 500;
    r.data.resize.height = 400;
    r.data.resize.pixel_width = 500;
    r.data.resize.pixel_height = 400;
    mv_ui_window_dispatch_event(f.win, &r);
    MV_CHECK_EQ(mv_ui_window_update(f.win), MV_OK);
    mv_ui_window_destroy(second);
    MV_CHECK(mv_ui_window_canvas(f.win) != nullptr);
    MV_CHECK(mv_ui_window_native(f.win) != nullptr);
}

} // namespace

int main() {
    test_tree_basics();
    test_widgets_keyboard();
    test_list_virtualization();
    test_signals();
    test_chrome_switching();
    test_macos_button_symbols();
    test_shortcuts_and_run();
    test_custom_widget();
    test_window_lifecycle();
    MV_TEST_MAIN_END();
}
