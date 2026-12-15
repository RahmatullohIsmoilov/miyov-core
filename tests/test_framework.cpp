// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Layer 2 (vexel-ui) behavior on the headless backend: the widget tree, the
// 12 core widgets driven only by keyboard events, Tab focus ring, overlays
// (dropdown, dialog, context menu), accessibility nodes, signals and
// bindings, chrome preset switching, custom (plugin) widgets, and the
// vx_app_run lifecycle. Uses only public headers.

#include "vx_test.hpp"

#include <vexel/vexel.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

// ---- event helpers -----------------------------------------------------------

vx_event make(uint32_t type) {
    vx_event e{};
    e.struct_size = sizeof(e);
    e.type = type;
    return e;
}

void key(vx_ui_window *w, uint32_t keycode, uint32_t mods = 0) {
    vx_event e = make(VX_EVENT_KEY);
    e.data.key.keycode = keycode;
    e.data.key.pressed = true;
    e.data.key.modifiers = mods;
    vx_ui_window_dispatch_event(w, &e);
    e.data.key.pressed = false;
    vx_ui_window_dispatch_event(w, &e);
    vx_ui_window_update(w);
}

void type_text(vx_ui_window *w, const char *s) {
    vx_event e = make(VX_EVENT_TEXT_INPUT);
    std::snprintf(e.data.text.utf8, sizeof(e.data.text.utf8), "%s", s);
    vx_ui_window_dispatch_event(w, &e);
    vx_ui_window_update(w);
}

vx_point center(vx_widget *widget) {
    vx_rect f{};
    vx_widget_get_frame(widget, &f);
    return vx_point{f.x + f.width * 0.5f, f.y + f.height * 0.5f};
}

void click(vx_ui_window *w, vx_point p, uint32_t button = VX_MOUSE_LEFT, uint32_t clicks = 1) {
    vx_event m = make(VX_EVENT_MOUSE_MOVE);
    m.data.mouse.position = p;
    vx_ui_window_dispatch_event(w, &m);
    vx_event b = make(VX_EVENT_MOUSE_BUTTON);
    b.data.mouse.position = p;
    b.data.mouse.button = button;
    b.data.mouse.pressed = true;
    b.data.mouse.clicks = clicks;
    vx_ui_window_dispatch_event(w, &b);
    b.data.mouse.pressed = false;
    vx_ui_window_dispatch_event(w, &b);
    vx_ui_window_update(w);
}

std::string text_of(vx_widget *w) {
    char buf[256];
    vx_widget_get_text(w, buf, sizeof(buf));
    return buf;
}

std::string a11y_label(vx_widget *w) {
    char buf[256] = {0};
    vx_a11y_node_get_label(vx_widget_a11y_node(w), buf, sizeof(buf));
    return buf;
}

uint32_t a11y_state(vx_widget *w) { return vx_a11y_node_get_state(vx_widget_a11y_node(w)); }

struct Counter {
    int activate = 0;
    int change = 0;
    int submit = 0;
    int close = 0;
    double last_value = -100.0;
};

void on_any(vx_widget *w, uint32_t signal, void *userdata) {
    auto *c = static_cast<Counter *>(userdata);
    switch (signal) {
    case VX_WIDGET_ON_ACTIVATE:
        ++c->activate;
        c->last_value = vx_widget_get_value(w);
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
    default:
        break;
    }
}

void connect_all(vx_widget *w, Counter *c) {
    for (uint32_t s = VX_WIDGET_ON_ACTIVATE; s <= VX_WIDGET_ON_CLOSE; ++s) {
        VX_CHECK_EQ(vx_widget_connect(w, s, on_any, c, nullptr), VX_OK);
    }
}

size_t row_text(size_t index, char *buffer, size_t size, void *) {
    const int n = std::snprintf(buffer, size, "Row %zu", index + 1);
    return n < 0 ? 0U : static_cast<size_t>(n);
}

vx_widget *create(vx_widget *parent, uint32_t kind, const char *text = nullptr) {
    vx_widget *w = nullptr;
    VX_CHECK_EQ(vx_widget_create(parent, kind, &w), VX_OK);
    if (w != nullptr && text != nullptr) {
        vx_widget_set_text(w, text);
    }
    return w;
}

struct Fixture {
    vx_app *app = nullptr;
    vx_ui_window *win = nullptr;
    vx_widget *root = nullptr;

    explicit Fixture(uint32_t chrome = VX_CHROME_WIN11, int32_t width = 720, int32_t height = 900) {
        vx_app_desc ad{};
        ad.struct_size = sizeof(ad);
        ad.name = "test_framework";
        ad.chrome = chrome;
        VX_CHECK_EQ(vx_app_create(&ad, &app), VX_OK);
        vx_ui_window_desc wd{};
        wd.struct_size = sizeof(wd);
        wd.title = "Framework test";
        wd.width = width;
        wd.height = height;
        wd.chrome = VX_CHROME_APP_DEFAULT;
        VX_CHECK_EQ(vx_ui_window_create(app, &wd, &win), VX_OK);
        root = vx_ui_window_root(win);
        VX_CHECK(root != nullptr);
    }
    ~Fixture() { vx_app_destroy(app); } // destroys the window and its widgets
    Fixture(const Fixture &) = delete;
    Fixture &operator=(const Fixture &) = delete;
};

// ---- tests ----------------------------------------------------------------------

void test_tree_basics() {
    Fixture f;
    VX_CHECK_EQ(vx_widget_get_kind(f.root), static_cast<uint32_t>(VX_WIDGET_COLUMN));
    VX_CHECK(vx_widget_window(f.root) == f.win);
    vx_widget *row = create(f.root, VX_WIDGET_ROW);
    vx_widget *a = create(row, VX_WIDGET_LABEL, "A");
    vx_widget *b = create(row, VX_WIDGET_LABEL, "B");
    VX_CHECK_EQ(vx_widget_child_count(row), 2U);
    VX_CHECK(vx_widget_child_at(row, 1) == b);
    VX_CHECK(vx_widget_parent(a) == row);
    vx_widget *bad = nullptr;
    VX_CHECK_EQ(vx_widget_create(f.root, 99, &bad), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_widget_create(f.root, VX_WIDGET_CUSTOM, &bad), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK(bad == nullptr);
    VX_CHECK_EQ(vx_ui_window_update(f.win), VX_OK);

    // Layout: B sits to the right of A in the row, below the title bar.
    vx_rect fa{};
    vx_rect fb{};
    vx_widget_get_frame(a, &fa);
    vx_widget_get_frame(b, &fb);
    VX_CHECK(fb.x > fa.x + fa.width - 0.5f);
    VX_CHECK(fa.y >= 32.0f); // WIN11 caption height
    VX_CHECK(fa.width > 0.0f && fa.height > 0.0f);

    // Text round trip, snprintf-style.
    char small[2];
    VX_CHECK_EQ(vx_widget_get_text(a, small, sizeof(small)), 1U);
    VX_CHECK_EQ(vx_widget_set_text(a, "Hello, world"), VX_OK);
    VX_CHECK(text_of(a) == "Hello, world");
    VX_CHECK(a11y_label(a) == "Hello, world");
    VX_CHECK_EQ(vx_widget_set_accessible_label(a, "Greeting"), VX_OK);
    VX_CHECK(a11y_label(a) == "Greeting");

    // Visibility and enabled state reach accessibility.
    VX_CHECK_EQ(vx_widget_set_visible(b, false), VX_OK);
    vx_ui_window_update(f.win);
    VX_CHECK(!vx_widget_is_visible(b));
    VX_CHECK((a11y_state(b) & VX_A11Y_STATE_HIDDEN) != 0U);
    vx_widget *btn = create(f.root, VX_WIDGET_BUTTON, "Off");
    VX_CHECK_EQ(vx_widget_set_enabled(btn, false), VX_OK);
    VX_CHECK((a11y_state(btn) & VX_A11Y_STATE_DISABLED) != 0U);
    VX_CHECK_EQ(vx_widget_focus(btn), VX_ERROR_INVALID_STATE);

    // Destroying a subtree removes its nodes.
    const size_t nodes = vx_a11y_tree_node_count(vx_ui_window_a11y_tree(f.win));
    vx_widget_destroy(row);
    VX_CHECK_EQ(vx_a11y_tree_node_count(vx_ui_window_a11y_tree(f.win)), nodes - 3U);
    VX_CHECK_EQ(vx_widget_child_count(f.root), 1U);
    vx_ui_window_update(f.win);
}

// Every widget kind: role, focusability and keyboard operation.
void test_widgets_keyboard() {
    Fixture f;
    vx_widget *label = create(f.root, VX_WIDGET_LABEL, "Settings");
    vx_widget *button = create(f.root, VX_WIDGET_BUTTON, "Save");
    vx_widget *input = create(f.root, VX_WIDGET_TEXT_INPUT);
    vx_widget *check = create(f.root, VX_WIDGET_CHECKBOX, "Remember me");
    vx_widget *toggle = create(f.root, VX_WIDGET_TOGGLE, "Wi-Fi");
    vx_widget *radio = create(f.root, VX_WIDGET_RADIO_GROUP, "Size");
    vx_widget *slider = create(f.root, VX_WIDGET_SLIDER, "Volume");
    vx_widget *drop = create(f.root, VX_WIDGET_DROPDOWN, "Color");
    vx_widget *list = create(f.root, VX_WIDGET_LIST_VIEW, "Files");
    vx_widget *scroll = create(f.root, VX_WIDGET_SCROLL_VIEW, "Log");
    vx_widget *menu = create(f.root, VX_WIDGET_CONTEXT_MENU, "Edit");
    vx_widget *modal = create(f.root, VX_WIDGET_MODAL, "Confirm");

    vx_widget_set_placeholder(input, "Name");
    for (const char *s : {"Small", "Medium", "Large"}) {
        vx_widget_add_item(radio, s);
    }
    for (const char *s : {"Red", "Green", "Blue"}) {
        vx_widget_add_item(drop, s);
    }
    for (const char *s : {"Cut", "Copy", "Paste"}) {
        vx_widget_add_item(menu, s);
    }
    VX_CHECK_EQ(vx_widget_add_item(button, "x"), VX_ERROR_UNSUPPORTED);
    vx_list_view_set_source(list, 50, row_text, nullptr);
    vx_widget_set_size(list, 300.0f, 120.0f);
    vx_widget_set_size(scroll, 300.0f, 80.0f);
    for (int i = 0; i < 10; ++i) {
        create(scroll, VX_WIDGET_LABEL, "Log line");
    }
    vx_widget *ok = create(modal, VX_WIDGET_BUTTON, "OK");
    vx_widget *cancel = create(modal, VX_WIDGET_BUTTON, "Cancel");
    VX_CHECK_EQ(vx_widget_set_context_menu(input, menu), VX_OK);
    VX_CHECK_EQ(vx_widget_set_context_menu(input, button), VX_ERROR_INVALID_ARGUMENT);
    vx_ui_window_update(f.win);

    // Roles.
    const struct {
        vx_widget *w;
        uint32_t role;
    } roles[] = {
        {label, VX_A11Y_ROLE_LABEL},          {button, VX_A11Y_ROLE_BUTTON},
        {input, VX_A11Y_ROLE_TEXT_INPUT},     {check, VX_A11Y_ROLE_CHECKBOX},
        {toggle, VX_A11Y_ROLE_SWITCH},        {radio, VX_A11Y_ROLE_RADIO_GROUP},
        {slider, VX_A11Y_ROLE_SLIDER},        {drop, VX_A11Y_ROLE_COMBO_BOX},
        {list, VX_A11Y_ROLE_LIST},            {scroll, VX_A11Y_ROLE_SCROLL_VIEW},
        {menu, VX_A11Y_ROLE_MENU},            {modal, VX_A11Y_ROLE_DIALOG},
    };
    for (const auto &r : roles) {
        VX_CHECK(vx_widget_a11y_node(r.w) != nullptr);
        VX_CHECK_EQ(vx_a11y_node_get_role(vx_widget_a11y_node(r.w)), r.role);
    }
    VX_CHECK((a11y_state(modal) & VX_A11Y_STATE_HIDDEN) != 0U); // closed
    VX_CHECK((a11y_state(menu) & VX_A11Y_STATE_HIDDEN) != 0U);

    // Tab order: every interactive in-flow widget, in tree order, wrapping.
    vx_widget *expected[] = {button, input, check, toggle, radio, slider, drop, list, scroll};
    for (vx_widget *w : expected) {
        key(f.win, VX_KEY_TAB);
        VX_CHECK(vx_ui_window_get_focus(f.win) == w);
        VX_CHECK(vx_widget_has_focus(w));
        // Screen readers follow keyboard focus.
        const vx_a11y_node_id focus = vx_a11y_tree_get_focus(vx_ui_window_a11y_tree(f.win));
        VX_CHECK(focus != 0U);
        if ((a11y_state(w) & VX_A11Y_STATE_FOCUSABLE) == 0U) {
            std::fprintf(stderr, "not focusable for AT: kind %u\n", vx_widget_get_kind(w));
            VX_CHECK(false);
        }
    }
    key(f.win, VX_KEY_TAB);
    VX_CHECK(vx_ui_window_get_focus(f.win) == button); // wrapped
    key(f.win, VX_KEY_TAB, VX_MOD_SHIFT);
    VX_CHECK(vx_ui_window_get_focus(f.win) == scroll);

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
    vx_widget_focus(button);
    key(f.win, VX_KEY_SPACE);
    key(f.win, VX_KEY_ENTER);
    VX_CHECK_EQ(cb.activate, 2);

    // Checkbox: Space toggles; Toggle: Space and Enter.
    vx_widget_focus(check);
    key(f.win, VX_KEY_SPACE);
    VX_CHECK(vx_widget_get_value(check) == 1.0);
    VX_CHECK((a11y_state(check) & VX_A11Y_STATE_CHECKED) != 0U);
    key(f.win, VX_KEY_SPACE);
    VX_CHECK(vx_widget_get_value(check) == 0.0);
    VX_CHECK_EQ(cc.change, 2);
    vx_widget_focus(toggle);
    key(f.win, VX_KEY_ENTER);
    VX_CHECK(vx_widget_get_value(toggle) == 1.0);
    VX_CHECK((a11y_state(toggle) & VX_A11Y_STATE_CHECKED) != 0U);

    // RadioGroup: arrows move the selection.
    vx_widget_focus(radio);
    key(f.win, VX_KEY_DOWN);
    VX_CHECK(vx_widget_get_value(radio) == 0.0);
    key(f.win, VX_KEY_DOWN);
    VX_CHECK(vx_widget_get_value(radio) == 1.0);
    key(f.win, VX_KEY_END);
    VX_CHECK(vx_widget_get_value(radio) == 2.0);
    key(f.win, VX_KEY_UP);
    VX_CHECK(vx_widget_get_value(radio) == 1.0);
    VX_CHECK(cr.change >= 3);

    // Slider: range, step, arrows, Home/End, numeric value for AT.
    VX_CHECK_EQ(vx_widget_set_range(slider, 0.0, 10.0, 1.0), VX_OK);
    VX_CHECK_EQ(vx_widget_set_range(slider, 5.0, 1.0, 1.0), VX_ERROR_INVALID_ARGUMENT);
    vx_widget_set_value(slider, 3.0);
    vx_widget_focus(slider);
    key(f.win, VX_KEY_RIGHT);
    VX_CHECK(vx_widget_get_value(slider) == 4.0);
    key(f.win, VX_KEY_LEFT);
    key(f.win, VX_KEY_LEFT);
    VX_CHECK(vx_widget_get_value(slider) == 2.0);
    key(f.win, VX_KEY_END);
    VX_CHECK(vx_widget_get_value(slider) == 10.0);
    key(f.win, VX_KEY_HOME);
    VX_CHECK(vx_widget_get_value(slider) == 0.0);
    vx_widget_set_value(slider, 99.0);
    VX_CHECK(vx_widget_get_value(slider) == 10.0); // clamped
    double numeric = -1.0;
    VX_CHECK_EQ(vx_a11y_node_get_numeric_value(vx_widget_a11y_node(slider), &numeric), VX_OK);
    VX_CHECK(numeric == 10.0);

    // Dropdown: arrows while closed; Space opens, arrows + Enter choose.
    vx_widget_focus(drop);
    VX_CHECK(vx_widget_get_value(drop) == -1.0);
    key(f.win, VX_KEY_DOWN);
    VX_CHECK(vx_widget_get_value(drop) == 0.0);
    key(f.win, VX_KEY_SPACE);
    VX_CHECK(vx_widget_is_open(drop));
    VX_CHECK((a11y_state(drop) & VX_A11Y_STATE_EXPANDED) != 0U);
    key(f.win, VX_KEY_DOWN);
    key(f.win, VX_KEY_DOWN);
    key(f.win, VX_KEY_ENTER);
    VX_CHECK(!vx_widget_is_open(drop));
    VX_CHECK(vx_widget_get_value(drop) == 2.0);
    VX_CHECK(vx_ui_window_get_focus(f.win) == drop);
    key(f.win, VX_KEY_DOWN, VX_MOD_ALT);
    VX_CHECK(vx_widget_is_open(drop));
    key(f.win, VX_KEY_ESCAPE);
    VX_CHECK(!vx_widget_is_open(drop));
    VX_CHECK(vx_widget_get_value(drop) == 2.0);
    VX_CHECK(vx_ui_window_get_focus(f.win) == drop);

    // ListView: selection, paging, activation.
    vx_widget_focus(list);
    key(f.win, VX_KEY_DOWN);
    VX_CHECK(vx_widget_get_value(list) == 0.0);
    key(f.win, VX_KEY_END);
    VX_CHECK(vx_widget_get_value(list) == 49.0);
    key(f.win, VX_KEY_PAGE_UP);
    VX_CHECK(vx_widget_get_value(list) < 49.0);
    key(f.win, VX_KEY_HOME);
    VX_CHECK(vx_widget_get_value(list) == 0.0);
    key(f.win, VX_KEY_ENTER);
    VX_CHECK_EQ(cl.activate, 1);

    // ScrollView: keys scroll; value = offset.
    vx_widget_focus(scroll);
    VX_CHECK(vx_widget_get_value(scroll) == 0.0);
    key(f.win, VX_KEY_PAGE_DOWN);
    VX_CHECK(vx_widget_get_value(scroll) > 0.0);
    key(f.win, VX_KEY_HOME);
    VX_CHECK(vx_widget_get_value(scroll) == 0.0);
    key(f.win, VX_KEY_END);
    const double bottom = vx_widget_get_value(scroll);
    VX_CHECK(bottom > 0.0);
    // Focusing the last label scrolls it into view: a no-op at the bottom.
    vx_widget *last = vx_widget_child_at(scroll, 9);
    VX_CHECK_EQ(vx_widget_scroll_into_view(vx_widget_child_at(scroll, 0)), VX_OK);
    vx_ui_window_update(f.win);
    VX_CHECK(vx_widget_get_value(scroll) == 0.0);
    VX_CHECK_EQ(vx_widget_scroll_into_view(last), VX_OK);
    vx_ui_window_update(f.win);
    VX_CHECK(vx_widget_get_value(scroll) > 0.0);

    // TextInput: typing, selection, clipboard, undo/redo, submit.
    vx_widget_focus(input);
    type_text(f.win, "hello");
    type_text(f.win, " ");
    type_text(f.win, "world");
    VX_CHECK(text_of(input) == "hello world");
    VX_CHECK(ci.change >= 3);
    key(f.win, VX_KEY_BACKSPACE, VX_MOD_CTRL); // delete word
    VX_CHECK(text_of(input) == "hello ");
    key(f.win, VX_KEY_Z, VX_MOD_CTRL);
    VX_CHECK(text_of(input) == "hello world");
    key(f.win, VX_KEY_Y, VX_MOD_CTRL);
    VX_CHECK(text_of(input) == "hello ");
    key(f.win, VX_KEY_Z, VX_MOD_CTRL);
    key(f.win, VX_KEY_HOME);
    key(f.win, VX_KEY_RIGHT, VX_MOD_SHIFT | VX_MOD_CTRL); // select "hello"
    key(f.win, VX_KEY_C, VX_MOD_CTRL);
    char clip[64] = {0};
    vx_clipboard_get_text(vx_ui_window_native(f.win), clip, sizeof(clip));
    VX_CHECK(std::strncmp(clip, "hello", 5) == 0);
    key(f.win, VX_KEY_END);
    key(f.win, VX_KEY_V, VX_MOD_CTRL);
    VX_CHECK(text_of(input).rfind("hello world", 0) == 0);
    VX_CHECK(text_of(input).size() > std::strlen("hello world"));
    key(f.win, VX_KEY_Z, VX_MOD_CTRL); // the paste alone is undone
    VX_CHECK(text_of(input) == "hello world");
    key(f.win, VX_KEY_Y, VX_MOD_CTRL);
    VX_CHECK(text_of(input).size() > std::strlen("hello world"));
    key(f.win, VX_KEY_A, VX_MOD_CTRL);
    key(f.win, VX_KEY_X, VX_MOD_CTRL);
    VX_CHECK(text_of(input).empty());
    key(f.win, VX_KEY_Z, VX_MOD_CTRL);
    VX_CHECK(!text_of(input).empty());
    key(f.win, VX_KEY_A, VX_MOD_CTRL);
    type_text(f.win, "é");
    VX_CHECK(text_of(input) == "é");
    key(f.win, VX_KEY_BACKSPACE);
    VX_CHECK(text_of(input).empty()); // a whole code point
    type_text(f.win, "done");
    key(f.win, VX_KEY_ENTER);
    VX_CHECK_EQ(ci.submit, 1);
    char value[64] = {0};
    vx_a11y_node_get_value(vx_widget_a11y_node(input), value, sizeof(value));
    VX_CHECK(std::strcmp(value, "done") == 0);

    // Context menu: Shift+F10 on the input, arrows, Enter.
    key(f.win, VX_KEY_F10, VX_MOD_SHIFT);
    VX_CHECK(vx_widget_is_open(menu));
    VX_CHECK((a11y_state(menu) & VX_A11Y_STATE_HIDDEN) == 0U);
    key(f.win, VX_KEY_DOWN);
    key(f.win, VX_KEY_ENTER);
    VX_CHECK(!vx_widget_is_open(menu));
    VX_CHECK_EQ(cm.activate, 1);
    VX_CHECK(cm.last_value == 1.0); // "Copy"
    VX_CHECK_EQ(cm.close, 1);
    VX_CHECK(vx_ui_window_get_focus(f.win) == input); // focus restored
    key(f.win, VX_KEY_F10, VX_MOD_SHIFT);
    key(f.win, VX_KEY_ESCAPE);
    VX_CHECK(!vx_widget_is_open(menu));
    VX_CHECK_EQ(cm.activate, 1);

    // Modal: focus moves in, Tab stays in, Escape closes and restores focus.
    vx_widget_focus(button);
    VX_CHECK_EQ(vx_widget_open(modal, nullptr), VX_OK);
    vx_ui_window_update(f.win);
    VX_CHECK(vx_widget_is_open(modal));
    VX_CHECK((a11y_state(modal) & VX_A11Y_STATE_MODAL) != 0U);
    VX_CHECK(vx_ui_window_get_focus(f.win) == ok);
    key(f.win, VX_KEY_TAB);
    VX_CHECK(vx_ui_window_get_focus(f.win) == cancel);
    key(f.win, VX_KEY_TAB);
    VX_CHECK(vx_ui_window_get_focus(f.win) == ok); // trapped
    key(f.win, VX_KEY_TAB, VX_MOD_SHIFT);
    VX_CHECK(vx_ui_window_get_focus(f.win) == cancel);
    // The window behind ignores the pointer.
    click(f.win, center(check));
    VX_CHECK(vx_widget_get_value(check) == 0.0);
    key(f.win, VX_KEY_ESCAPE);
    VX_CHECK(!vx_widget_is_open(modal));
    VX_CHECK_EQ(cmod.close, 1);
    VX_CHECK(vx_ui_window_get_focus(f.win) == button);
    VX_CHECK((a11y_state(modal) & VX_A11Y_STATE_HIDDEN) != 0U);

    // Pointer: click a button, a checkbox, pick a dropdown item.
    click(f.win, center(button));
    VX_CHECK_EQ(cb.activate, 3);
    click(f.win, center(check));
    VX_CHECK(vx_widget_get_value(check) == 1.0);
    click(f.win, center(drop));
    VX_CHECK(vx_widget_is_open(drop));
    click(f.win, vx_point{2.0f, 880.0f}); // outside: dismiss
    VX_CHECK(!vx_widget_is_open(drop));
    VX_CHECK(vx_widget_get_value(drop) == 2.0);
    click(f.win, center(input), VX_MOUSE_RIGHT);
    VX_CHECK(vx_widget_is_open(menu));
    key(f.win, VX_KEY_ESCAPE);

    vx_ui_frame_stats stats{};
    stats.struct_size = sizeof(stats);
    VX_CHECK_EQ(vx_ui_window_get_frame_stats(f.win, &stats), VX_OK);
    if (stats.frames <= 10U) {
        std::fprintf(stderr, "frames %llu\n", static_cast<unsigned long long>(stats.frames));
        VX_CHECK(false);
    }
}

// Only the visible rows of a huge list exist for assistive technology.
void test_list_virtualization() {
    Fixture f;
    vx_widget *list = create(f.root, VX_WIDGET_LIST_VIEW, "Big");
    vx_widget_set_size(list, 400.0f, 300.0f);
    vx_ui_window_update(f.win);
    vx_a11y_tree *tree = vx_ui_window_a11y_tree(f.win);
    const size_t before = vx_a11y_tree_node_count(tree);
    VX_CHECK_EQ(vx_list_view_set_source(list, 1000000, row_text, nullptr), VX_OK);
    vx_ui_window_update(f.win);
    const size_t rows = vx_a11y_tree_node_count(tree) - before;
    VX_CHECK(rows > 5U && rows < 40U);
    VX_CHECK_EQ(vx_list_view_scroll_to(list, 999999), VX_OK);
    VX_CHECK_EQ(vx_list_view_scroll_to(list, 1000000), VX_ERROR_INVALID_ARGUMENT);
    vx_ui_window_update(f.win);
    VX_CHECK(vx_a11y_tree_node_count(tree) - before <= rows + 1U);
    vx_widget_focus(list);
    key(f.win, VX_KEY_END);
    VX_CHECK(vx_widget_get_value(list) == 999999.0);
    // The focused node is the selected row, not the list.
    VX_CHECK(vx_a11y_tree_get_focus(tree) != vx_a11y_node_get_id(vx_widget_a11y_node(list)));
    VX_CHECK_EQ(vx_list_view_set_source(list, 0, nullptr, nullptr), VX_OK);
    vx_ui_window_update(f.win);
    VX_CHECK_EQ(vx_a11y_tree_node_count(tree), before);
}

// ---- signals ----------------------------------------------------------------------

void count_signal(vx_signal *, void *userdata) { ++*static_cast<int *>(userdata); }

void sum_compute(vx_signal *target, void *userdata) {
    auto **deps = static_cast<vx_signal **>(userdata);
    vx_signal_set_number(target, vx_signal_get_number(deps[0]) + vx_signal_get_number(deps[1]));
}

void label_compute(vx_signal *target, void *userdata) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "Volume %.0f", vx_signal_get_number(static_cast<vx_signal *>(userdata)));
    vx_signal_set_text(target, buf);
}

void test_signals() {
    Fixture f;
    vx_signal *a = nullptr;
    vx_signal *b = nullptr;
    VX_CHECK_EQ(vx_signal_create_number(f.app, 1.0, &a), VX_OK);
    VX_CHECK_EQ(vx_signal_create_number(f.app, 2.0, &b), VX_OK);
    vx_signal *deps[2] = {a, b};
    vx_signal *sum = nullptr;
    VX_CHECK_EQ(vx_signal_create_computed(f.app, VX_SIGNAL_NUMBER, deps, 2, sum_compute, deps, &sum), VX_OK);
    VX_CHECK(vx_signal_get_number(sum) == 3.0);
    int notified = 0;
    uint32_t sub = 0;
    VX_CHECK_EQ(vx_signal_subscribe(sum, count_signal, &notified, &sub), VX_OK);
    vx_signal_set_number(a, 10.0);
    VX_CHECK(vx_signal_get_number(sum) == 12.0);
    VX_CHECK_EQ(notified, 1);
    vx_signal_set_number(a, 10.0); // equal: nobody notified
    VX_CHECK_EQ(notified, 1);

    // Batches coalesce notifications.
    vx_app_batch_begin(f.app);
    vx_signal_set_number(a, 20.0);
    vx_signal_set_number(b, 30.0);
    VX_CHECK_EQ(notified, 1);
    vx_app_batch_end(f.app);
    VX_CHECK(vx_signal_get_number(sum) == 50.0);
    VX_CHECK(notified >= 2 && notified <= 3);
    VX_CHECK_EQ(vx_signal_set_text(a, "x"), VX_ERROR_INVALID_ARGUMENT);

    // Two-way binding: slider <-> signal -> computed text -> label.
    vx_widget *slider = create(f.root, VX_WIDGET_SLIDER, "Volume");
    vx_widget *label = create(f.root, VX_WIDGET_LABEL);
    vx_widget_set_range(slider, 0.0, 100.0, 1.0);
    vx_signal *volume = nullptr;
    VX_CHECK_EQ(vx_signal_create_number(f.app, 40.0, &volume), VX_OK);
    vx_signal *text = nullptr;
    VX_CHECK_EQ(vx_signal_create_computed(f.app, VX_SIGNAL_TEXT, &volume, 1, label_compute, volume, &text), VX_OK);
    VX_CHECK_EQ(vx_widget_bind(slider, VX_WIDGET_PROP_VALUE, volume), VX_OK);
    VX_CHECK_EQ(vx_widget_bind(label, VX_WIDGET_PROP_TEXT, text), VX_OK);
    VX_CHECK(vx_widget_get_value(slider) == 40.0);
    VX_CHECK(text_of(label) == "Volume 40");
    vx_signal_set_number(volume, 55.0);
    VX_CHECK(vx_widget_get_value(slider) == 55.0);
    VX_CHECK(text_of(label) == "Volume 55");
    vx_widget_focus(slider);
    key(f.win, VX_KEY_RIGHT);
    VX_CHECK(vx_signal_get_number(volume) == 56.0); // widget -> signal
    VX_CHECK(text_of(label) == "Volume 56");

    // ENABLED / VISIBLE bindings.
    vx_signal *on = nullptr;
    vx_signal_create_number(f.app, 0.0, &on);
    VX_CHECK_EQ(vx_widget_bind(slider, VX_WIDGET_PROP_ENABLED, on), VX_OK);
    VX_CHECK(!vx_widget_is_enabled(slider));
    vx_signal_set_number(on, 1.0);
    VX_CHECK(vx_widget_is_enabled(slider));
    VX_CHECK_EQ(vx_widget_bind(label, VX_WIDGET_PROP_VISIBLE, on), VX_OK);
    vx_signal_set_number(on, 0.0);
    VX_CHECK(!vx_widget_is_visible(label));

    // Destroying a bound widget or a dependency is safe.
    vx_widget_destroy(label);
    vx_signal_set_number(volume, 1.0);
    vx_signal_destroy(volume); // its computed text signal stops updating
    vx_signal_destroy(text);
    VX_CHECK_EQ(vx_signal_unsubscribe(sum, sub), VX_OK);
    const double frozen = vx_signal_get_number(sum);
    vx_signal_destroy(a);
    vx_signal_set_number(b, 1.0); // sum read `a`: it keeps its last value
    VX_CHECK(vx_signal_get_number(sum) == frozen);
    vx_ui_window_update(f.win);
    // The rest are destroyed with the app.
}

// ---- chrome presets ---------------------------------------------------------------

void test_chrome_switching() {
    Fixture f(VX_CHROME_MACOS);
    vx_widget *label = create(f.root, VX_WIDGET_LABEL, "Body");
    vx_ui_window_update(f.win);
    VX_CHECK_EQ(vx_ui_window_get_chrome(f.win), static_cast<uint32_t>(VX_CHROME_MACOS));
    VX_CHECK(std::strcmp(vx_ui_window_theme(f.win), "macos-light") == 0);
    const size_t nodes = vx_a11y_tree_node_count(vx_ui_window_a11y_tree(f.win));
    vx_rect first{};
    vx_widget_get_frame(label, &first);

    const uint32_t presets[] = {VX_CHROME_WIN11, VX_CHROME_LINUX, VX_CHROME_MACOS, VX_CHROME_WIN11};
    const char *themes[] = {"win11-light", "linux-light", "macos-light", "win11-light"};
    for (size_t i = 0; i < 4; ++i) {
        vx_ui_window_reset_frame_stats(f.win);
        VX_CHECK_EQ(vx_ui_window_set_chrome(f.win, presets[i]), VX_OK);
        VX_CHECK_EQ(vx_ui_window_update(f.win), VX_OK);
        VX_CHECK_EQ(vx_ui_window_get_chrome(f.win), presets[i]);
        VX_CHECK(std::strcmp(vx_ui_window_theme(f.win), themes[i]) == 0);
        vx_rect fr{};
        vx_widget_get_frame(label, &fr);
        VX_CHECK(fr.y > 30.0f); // content stays below the new title bar
        // Same font and size with every preset: the text is not reflowed.
        VX_CHECK(fr.width == first.width && fr.height == first.height);
        // Caption buttons stay published, no node leaks.
        VX_CHECK_EQ(vx_a11y_tree_node_count(vx_ui_window_a11y_tree(f.win)), nodes);
        vx_ui_frame_stats st{};
        st.struct_size = sizeof(st);
        vx_ui_window_get_frame_stats(f.win, &st);
        VX_CHECK(st.worst_frame_ms < 100.0); // repainted at once, not rebuilt
    }
    // Dark scheme follows through the automatic theme.
    VX_CHECK_EQ(vx_app_set_color_scheme(f.app, VX_COLOR_SCHEME_DARK), VX_OK);
    VX_CHECK(std::strcmp(vx_ui_window_theme(f.win), "win11-dark") == 0);
    VX_CHECK_EQ(vx_app_set_theme(f.app, "macos-light"), VX_OK);
    VX_CHECK(std::strcmp(vx_ui_window_theme(f.win), "macos-light") == 0);
    VX_CHECK_EQ(vx_app_set_theme(f.app, nullptr), VX_OK);
    VX_CHECK(std::strcmp(vx_ui_window_theme(f.win), "win11-dark") == 0);
    VX_CHECK_EQ(vx_ui_window_set_chrome(f.win, 42), VX_ERROR_INVALID_ARGUMENT);
    vx_ui_window_update(f.win);
}

// ---- shortcuts, tasks, timers, run loop ----------------------------------------------

bool on_shortcut(vx_ui_window *, uint32_t, void *userdata) {
    ++*static_cast<int *>(userdata);
    return true;
}

void quit_task(vx_app *app, void *userdata) {
    ++*static_cast<int *>(userdata);
    vx_app_quit(app, 5);
}

void tick(vx_app *, void *userdata) { ++*static_cast<int *>(userdata); }

void test_shortcuts_and_run() {
    Fixture f;
    int window_hits = 0;
    int app_hits = 0;
    uint32_t id = 0;
    VX_CHECK_EQ(vx_ui_window_add_shortcut(f.win, VX_KEY_S, VX_MOD_CTRL, on_shortcut, &window_hits, &id), VX_OK);
    VX_CHECK_EQ(vx_app_add_shortcut(f.app, VX_KEY_Q, VX_MOD_CTRL, on_shortcut, &app_hits, nullptr), VX_OK);
    key(f.win, VX_KEY_S, VX_MOD_CTRL);
    key(f.win, VX_KEY_Q, VX_MOD_CTRL);
    key(f.win, VX_KEY_S); // no modifiers: not the shortcut
    VX_CHECK_EQ(window_hits, 1);
    VX_CHECK_EQ(app_hits, 1);
    // A focused text input keeps its own Ctrl+A etc. but not Ctrl+S.
    vx_widget *input = create(f.root, VX_WIDGET_TEXT_INPUT);
    vx_widget_focus(input);
    key(f.win, VX_KEY_S, VX_MOD_CTRL);
    VX_CHECK_EQ(window_hits, 2);
    VX_CHECK_EQ(vx_ui_window_remove_shortcut(f.win, id), VX_OK);
    key(f.win, VX_KEY_S, VX_MOD_CTRL);
    VX_CHECK_EQ(window_hits, 2);

    int ticks = 0;
    int ran = 0;
    uint32_t timer = 0;
    VX_CHECK_EQ(vx_app_add_timer(f.app, 1, 1, tick, &ticks, &timer), VX_OK);
    VX_CHECK_EQ(vx_app_add_timer(f.app, 30, 0, quit_task, &ran, nullptr), VX_OK);
    VX_CHECK_EQ(vx_app_run(f.app), 5);
    VX_CHECK_EQ(ran, 1);
    VX_CHECK(ticks >= 2);
    VX_CHECK_EQ(vx_app_remove_timer(f.app, timer), VX_OK);
    VX_CHECK_EQ(vx_app_remove_timer(f.app, timer), VX_ERROR_NOT_FOUND);

    ran = 0;
    VX_CHECK_EQ(vx_app_post(f.app, quit_task, &ran), VX_OK);
    VX_CHECK_EQ(vx_app_run(f.app), 5);
    VX_CHECK_EQ(ran, 1);

    // Closing the last window ends the run loop.
    vx_event close = make(VX_EVENT_CLOSE_REQUESTED);
    vx_ui_window_dispatch_event(f.win, &close);
    VX_CHECK_EQ(vx_app_run(f.app), 0);
}

// ---- custom (plugin) widgets ---------------------------------------------------------

struct Gauge {
    int paints = 0;
    int events = 0;
    vx_rect bounds{};
    bool a11y = false;
};

void *gauge_create(void *, vx_widget *) { return new Gauge(); }
void gauge_destroy(void *instance) { delete static_cast<Gauge *>(instance); }
vx_result gauge_measure(void *, vx_size, vx_size *out) {
    *out = vx_size{120.0f, 24.0f};
    return VX_OK;
}
vx_result gauge_arrange(void *instance, const vx_rect *bounds) {
    static_cast<Gauge *>(instance)->bounds = *bounds;
    return VX_OK;
}
vx_result gauge_paint(void *instance, vx_canvas *canvas, const vx_rect *) {
    auto *g = static_cast<Gauge *>(instance);
    ++g->paints;
    vx_canvas_fill_rect(canvas, &g->bounds, vx_color{0.0f, 0.5f, 1.0f, 1.0f});
    return VX_OK;
}
bool gauge_event(void *instance, const vx_event *event) {
    if (event->type == VX_EVENT_KEY || event->type == VX_EVENT_MOUSE_BUTTON) {
        ++static_cast<Gauge *>(instance)->events;
        return true;
    }
    return false;
}
vx_result gauge_a11y(void *instance, vx_a11y_node *node) {
    static_cast<Gauge *>(instance)->a11y = true;
    vx_a11y_node_set_numeric_value(node, 0.5, 0.0, 1.0, 0.0);
    return VX_OK;
}

void test_custom_widget() {
    vx_widget_class_vtable vt{};
    vt.struct_size = sizeof(vt);
    vt.abi_version = VX_API_VERSION;
    vt.class_name = "test.Gauge";
    vt.create = gauge_create;
    vt.destroy = gauge_destroy;
    vt.measure = gauge_measure;
    vt.arrange = gauge_arrange;
    vt.paint = gauge_paint;
    vt.handle_event = gauge_event;
    vt.build_a11y = gauge_a11y;
    vx_widget_class_id cls = 0;
    VX_CHECK_EQ(vx_register_widget_class(&vt, &cls), VX_OK);
    {
        Fixture f;
        vx_widget *w = nullptr;
        VX_CHECK_EQ(vx_widget_create_custom(f.root, cls, &w), VX_OK);
        vx_widget *missing = nullptr;
        VX_CHECK_EQ(vx_widget_create_custom(f.root, cls + 100, &missing), VX_ERROR_NOT_FOUND);
        VX_CHECK(w != nullptr);
        auto *g = static_cast<Gauge *>(vx_widget_custom_instance(w));
        VX_CHECK(g != nullptr);
        vx_ui_window_update(f.win);
        VX_CHECK(g->paints >= 1);
        VX_CHECK(g->bounds.width == 120.0f && g->bounds.height == 24.0f);
        VX_CHECK(g->a11y);
        double v = 0.0;
        VX_CHECK_EQ(vx_a11y_node_get_numeric_value(vx_widget_a11y_node(w), &v), VX_OK);
        VX_CHECK(v == 0.5);
        click(f.win, center(w));
        VX_CHECK(g->events >= 1);
        VX_CHECK_EQ(vx_widget_get_kind(w), static_cast<uint32_t>(VX_WIDGET_CUSTOM));
    }
    VX_CHECK_EQ(vx_unregister_widget_class(cls), VX_OK);
}

void test_window_lifecycle() {
    Fixture f(VX_CHROME_LINUX);
    vx_ui_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.width = 300;
    wd.height = 200;
    wd.flags = VX_WINDOW_HIDDEN;
    wd.chrome = VX_CHROME_NATIVE;
    vx_ui_window *second = nullptr;
    VX_CHECK_EQ(vx_ui_window_create(f.app, &wd, &second), VX_OK);
    VX_CHECK_EQ(vx_ui_window_get_chrome(second), static_cast<uint32_t>(VX_CHROME_NATIVE));
    VX_CHECK_EQ(vx_ui_window_show(second), VX_OK);
    VX_CHECK(vx_ui_window_app(second) == f.app);
    VX_CHECK_EQ(vx_ui_window_set_title(second, "Second"), VX_OK);
    create(vx_ui_window_root(second), VX_WIDGET_BUTTON, "Go");
    vx_ui_window_update(second);
    // Resize and DPI changes relayout and repaint.
    vx_event r = make(VX_EVENT_RESIZE);
    r.data.resize.width = 500;
    r.data.resize.height = 400;
    r.data.resize.pixel_width = 500;
    r.data.resize.pixel_height = 400;
    vx_ui_window_dispatch_event(f.win, &r);
    VX_CHECK_EQ(vx_ui_window_update(f.win), VX_OK);
    vx_ui_window_destroy(second);
    VX_CHECK(vx_ui_window_canvas(f.win) != nullptr);
    VX_CHECK(vx_ui_window_native(f.win) != nullptr);
}

} // namespace

int main() {
    test_tree_basics();
    test_widgets_keyboard();
    test_list_virtualization();
    test_signals();
    test_chrome_switching();
    test_shortcuts_and_run();
    test_custom_widget();
    test_window_lifecycle();
    VX_TEST_MAIN_END();
}
