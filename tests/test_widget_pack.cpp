// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Phase 4 widget pack on the headless backend: every pack widget driven
// only by keyboard events (plus a few clicks), with its accessibility
// nodes checked the way a screen reader would see them: roles, labels,
// values, states, levels, positions, table indexes and the focused node.
// Uses only public headers.

#include "vx_test.hpp"

#include <vexel/vexel.h>

#include <algorithm>
#include <cstdint>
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

void key_event(vx_ui_window *w, uint32_t keycode, bool pressed, uint32_t mods) {
    vx_event e = make(VX_EVENT_KEY);
    e.data.key.keycode = keycode;
    e.data.key.pressed = pressed;
    e.data.key.modifiers = mods;
    vx_ui_window_dispatch_event(w, &e);
}

void key(vx_ui_window *w, uint32_t keycode, uint32_t mods = 0) {
    key_event(w, keycode, true, mods);
    key_event(w, keycode, false, mods);
    vx_ui_window_update(w);
}

// Alt+key as a keyboard sends it: Alt down, the key, Alt up.
void alt_key(vx_ui_window *w, uint32_t keycode) {
    key_event(w, VX_KEY_LEFT_ALT, true, VX_MOD_ALT);
    key_event(w, keycode, true, VX_MOD_ALT);
    key_event(w, keycode, false, VX_MOD_ALT);
    key_event(w, VX_KEY_LEFT_ALT, false, 0);
    vx_ui_window_update(w);
}

void alt_tap(vx_ui_window *w) {
    key_event(w, VX_KEY_LEFT_ALT, true, VX_MOD_ALT);
    key_event(w, VX_KEY_LEFT_ALT, false, 0);
    vx_ui_window_update(w);
}

void type_text(vx_ui_window *w, const char *s) {
    vx_event e = make(VX_EVENT_TEXT_INPUT);
    std::snprintf(e.data.text.utf8, sizeof(e.data.text.utf8), "%s", s);
    vx_ui_window_dispatch_event(w, &e);
    vx_ui_window_update(w);
}

void click(vx_ui_window *w, vx_point p, uint32_t clicks = 1) {
    vx_event m = make(VX_EVENT_MOUSE_MOVE);
    m.data.mouse.position = p;
    vx_ui_window_dispatch_event(w, &m);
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

vx_rect frame_of(vx_widget *w) {
    vx_rect f{};
    vx_widget_get_frame(w, &f);
    return f;
}

// ---- accessibility helpers ------------------------------------------------------

std::string label(const vx_a11y_node *n) {
    char buf[256] = {0};
    if (n != nullptr) {
        vx_a11y_node_get_label(n, buf, sizeof(buf));
    }
    return buf;
}

std::string value(const vx_a11y_node *n) {
    char buf[256] = {0};
    if (n != nullptr) {
        vx_a11y_node_get_value(n, buf, sizeof(buf));
    }
    return buf;
}

uint32_t role(const vx_a11y_node *n) { return n != nullptr ? vx_a11y_node_get_role(n) : 0xFFFFFFFFU; }
uint32_t state(const vx_a11y_node *n) { return n != nullptr ? vx_a11y_node_get_state(n) : 0U; }

vx_a11y_node *focused(vx_ui_window *w) {
    vx_a11y_tree *t = vx_ui_window_a11y_tree(w);
    return vx_a11y_tree_find(t, vx_a11y_tree_get_focus(t));
}

// Depth-first: every node with `r` under `n`.
void collect(vx_a11y_node *n, uint32_t r, std::vector<vx_a11y_node *> &out) {
    for (size_t i = 0; i < vx_a11y_node_child_count(n); ++i) {
        vx_a11y_node *c = vx_a11y_node_child_at(n, i);
        if (vx_a11y_node_get_role(c) == r) {
            out.push_back(c);
        }
        collect(c, r, out);
    }
}

std::vector<vx_a11y_node *> nodes(vx_widget *w, uint32_t r) {
    std::vector<vx_a11y_node *> out;
    collect(vx_widget_a11y_node(w), r, out);
    return out;
}

// A menu's items, plain and checkable, in order.
std::vector<vx_a11y_node *> menu_items(vx_widget *menu) {
    std::vector<vx_a11y_node *> out;
    vx_a11y_node *m = vx_widget_a11y_node(menu);
    for (size_t i = 0; i < vx_a11y_node_child_count(m); ++i) {
        vx_a11y_node *c = vx_a11y_node_child_at(m, i);
        if (vx_a11y_node_get_role(c) == VX_A11Y_ROLE_MENU_ITEM ||
            vx_a11y_node_get_role(c) == VX_A11Y_ROLE_MENU_ITEM_CHECKBOX) {
            out.push_back(c);
        }
    }
    return out;
}

// What a test asks an assistive technology to do.
void a11y_do(vx_ui_window *w, vx_a11y_node *target, uint32_t action, const char *val = nullptr) {
    vx_a11y_action_request r{};
    r.struct_size = sizeof(r);
    r.action = action;
    r.target = vx_a11y_node_get_id(target);
    r.value_utf8 = val;
    VX_CHECK_EQ(vx_a11y_tree_dispatch_action(vx_ui_window_a11y_tree(w), &r), VX_OK);
    vx_ui_window_update(w);
}

struct Counter {
    int activate = 0;
    int change = 0;
    int close = 0;
    double last_value = -100.0;
};

void on_any(vx_widget *w, uint32_t signal, void *userdata) {
    auto *c = static_cast<Counter *>(userdata);
    if (signal == VX_WIDGET_ON_ACTIVATE) {
        ++c->activate;
        c->last_value = vx_widget_get_value(w);
    } else if (signal == VX_WIDGET_ON_CHANGE) {
        ++c->change;
    } else if (signal == VX_WIDGET_ON_CLOSE) {
        ++c->close;
    }
}

void connect_all(vx_widget *w, Counter *c) {
    for (uint32_t s = VX_WIDGET_ON_ACTIVATE; s <= VX_WIDGET_ON_CLOSE; ++s) {
        VX_CHECK_EQ(vx_widget_connect(w, s, on_any, c, nullptr), VX_OK);
    }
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

    explicit Fixture(int32_t width = 900, int32_t height = 900) {
        vx_app_desc ad{};
        ad.struct_size = sizeof(ad);
        ad.name = "test_widget_pack";
        ad.chrome = VX_CHROME_WIN11;
        VX_CHECK_EQ(vx_app_create(&ad, &app), VX_OK);
        vx_ui_window_desc wd{};
        wd.struct_size = sizeof(wd);
        wd.title = "Widget pack test";
        wd.width = width;
        wd.height = height;
        wd.chrome = VX_CHROME_APP_DEFAULT;
        VX_CHECK_EQ(vx_ui_window_create(app, &wd, &win), VX_OK);
        root = vx_ui_window_root(win);
    }
    ~Fixture() { vx_app_destroy(app); }
    Fixture(const Fixture &) = delete;
    Fixture &operator=(const Fixture &) = delete;
};

// ---- tests ----------------------------------------------------------------------

void test_a11y_navigation_api() {
    vx_a11y_tree *t = nullptr;
    VX_CHECK_EQ(vx_a11y_tree_create(&t), VX_OK);
    vx_a11y_node *root = vx_a11y_tree_root(t);
    vx_a11y_node *a = nullptr;
    vx_a11y_node *b = nullptr;
    VX_CHECK_EQ(vx_a11y_node_add_child(root, VX_A11Y_ROLE_TREE, &a), VX_OK);
    VX_CHECK_EQ(vx_a11y_node_add_child(a, VX_A11Y_ROLE_TREE_ITEM, &b), VX_OK);
    VX_CHECK(vx_a11y_tree_find(t, vx_a11y_node_get_id(b)) == b);
    VX_CHECK(vx_a11y_tree_find(t, 0xFFFFFFF0ULL) == nullptr);
    VX_CHECK(vx_a11y_node_parent(b) == a);
    VX_CHECK(vx_a11y_node_parent(root) == nullptr);
    VX_CHECK_EQ(vx_a11y_node_child_count(a), 1U);
    VX_CHECK(vx_a11y_node_child_at(a, 0) == b);
    VX_CHECK(vx_a11y_node_child_at(a, 1) == nullptr);
    VX_CHECK(vx_a11y_tree_find(nullptr, 1) == nullptr);
    VX_CHECK_EQ(vx_a11y_node_child_count(nullptr), 0U);
    vx_a11y_tree_destroy(t);
}

void test_progress_bar() {
    Fixture f;
    vx_widget *bar = create(f.root, VX_WIDGET_PROGRESS_BAR, "Download");
    vx_ui_window_update(f.win);
    vx_a11y_node *n = vx_widget_a11y_node(bar);
    VX_CHECK_EQ(role(n), static_cast<uint32_t>(VX_A11Y_ROLE_PROGRESS_BAR));
    VX_CHECK(label(n) == "Download");
    VX_CHECK((state(n) & VX_A11Y_STATE_FOCUSABLE) == 0U); // not in the Tab ring
    VX_CHECK_EQ(vx_widget_set_value(bar, 45.0), VX_OK);
    VX_CHECK(value(n) == "45%");
    double v = 0.0;
    VX_CHECK_EQ(vx_a11y_node_get_numeric_value(n, &v), VX_OK);
    VX_CHECK(v == 45.0);
    VX_CHECK_EQ(vx_widget_set_range(bar, 0.0, 10.0, 0.0), VX_OK);
    VX_CHECK(vx_widget_get_value(bar) == 10.0); // clamped
    VX_CHECK(value(n) == "100%");
    VX_CHECK(frame_of(bar).width > 100.0f);
    vx_ui_window_focus_next(f.win, false);
    VX_CHECK(vx_ui_window_get_focus(f.win) == nullptr);
}

void test_tooltip() {
    Fixture f;
    vx_widget *button = create(f.root, VX_WIDGET_BUTTON, "Save");
    VX_CHECK_EQ(vx_widget_set_tooltip(button, "Save the document (Ctrl+S)"), VX_OK);
    vx_ui_window_update(f.win);
    VX_CHECK_EQ(vx_widget_child_count(button), 1U);
    vx_widget *tip = vx_widget_child_at(button, 0);
    VX_CHECK_EQ(vx_widget_get_kind(tip), static_cast<uint32_t>(VX_WIDGET_TOOLTIP));
    // Accessible description of the button, before it is ever shown.
    char desc[128] = {0};
    vx_a11y_node_get_description(vx_widget_a11y_node(button), desc, sizeof(desc));
    VX_CHECK(std::string(desc) == "Save the document (Ctrl+S)");
    VX_CHECK(!vx_widget_is_open(tip));
    VX_CHECK((state(vx_widget_a11y_node(tip)) & VX_A11Y_STATE_HIDDEN) != 0U);
    // Keyboard focus shows it at once; Escape hides it; focus stays.
    key(f.win, VX_KEY_TAB);
    VX_CHECK(vx_ui_window_get_focus(f.win) == button);
    VX_CHECK(vx_widget_is_open(tip));
    VX_CHECK((state(vx_widget_a11y_node(tip)) & VX_A11Y_STATE_HIDDEN) == 0U);
    VX_CHECK(label(vx_widget_a11y_node(tip)) == "Save the document (Ctrl+S)");
    const vx_rect bf = frame_of(button);
    const vx_rect tf = frame_of(tip);
    VX_CHECK(tf.y >= bf.y + bf.height); // below the button
    key(f.win, VX_KEY_ESCAPE);
    VX_CHECK(!vx_widget_is_open(tip));
    VX_CHECK(vx_ui_window_get_focus(f.win) == button);
    // Tooltips take no space and no Tab stop.
    key(f.win, VX_KEY_TAB);
    VX_CHECK(vx_ui_window_get_focus(f.win) == button);
    // Removing it clears the description.
    VX_CHECK_EQ(vx_widget_set_tooltip(button, nullptr), VX_OK);
    VX_CHECK_EQ(vx_widget_child_count(button), 0U);
    vx_a11y_node_get_description(vx_widget_a11y_node(button), desc, sizeof(desc));
    VX_CHECK(std::string(desc).empty());
}

void test_tab_view() {
    Fixture f;
    Counter c;
    vx_widget *tabs = create(f.root, VX_WIDGET_TAB_VIEW, "Settings");
    connect_all(tabs, &c);
    vx_widget *general = nullptr;
    vx_widget *network = nullptr;
    vx_widget *about = nullptr;
    VX_CHECK_EQ(vx_tab_view_add_page(tabs, "General", &general), VX_OK);
    VX_CHECK_EQ(vx_tab_view_add_page(tabs, "Network", &network), VX_OK);
    VX_CHECK_EQ(vx_tab_view_add_page(tabs, "About", &about), VX_OK);
    vx_widget *name = create(general, VX_WIDGET_TEXT_INPUT);
    vx_widget *proxy = create(network, VX_WIDGET_CHECKBOX, "Use proxy");
    create(about, VX_WIDGET_LABEL, "VexelUI");
    vx_ui_window_update(f.win);
    VX_CHECK(vx_widget_get_value(tabs) == 0.0);
    VX_CHECK(vx_widget_is_visible(general) && !vx_widget_is_visible(network));

    const std::vector<vx_a11y_node *> lists = nodes(tabs, VX_A11Y_ROLE_TAB_LIST);
    const std::vector<vx_a11y_node *> tab_nodes = nodes(tabs, VX_A11Y_ROLE_TAB);
    const std::vector<vx_a11y_node *> panels = nodes(tabs, VX_A11Y_ROLE_TAB_PANEL);
    VX_CHECK_EQ(lists.size(), 1U);
    VX_CHECK_EQ(tab_nodes.size(), 3U);
    VX_CHECK_EQ(panels.size(), 3U);
    VX_CHECK(label(tab_nodes[1]) == "Network");
    VX_CHECK((state(tab_nodes[0]) & VX_A11Y_STATE_SELECTED) != 0U);
    VX_CHECK((state(panels[1]) & VX_A11Y_STATE_HIDDEN) != 0U);

    // Tab reaches the strip, then the current page's widgets only.
    key(f.win, VX_KEY_TAB);
    VX_CHECK(vx_ui_window_get_focus(f.win) == tabs);
    VX_CHECK(focused(f.win) == tab_nodes[0]);
    key(f.win, VX_KEY_TAB);
    VX_CHECK(vx_ui_window_get_focus(f.win) == name);
    key(f.win, VX_KEY_TAB);
    VX_CHECK(vx_ui_window_get_focus(f.win) == tabs); // wrapped: proxy is hidden

    // Arrows on the strip.
    key(f.win, VX_KEY_RIGHT);
    VX_CHECK(vx_widget_get_value(tabs) == 1.0);
    VX_CHECK(vx_widget_is_visible(network) && !vx_widget_is_visible(general));
    VX_CHECK(focused(f.win) == tab_nodes[1]);
    VX_CHECK((state(tab_nodes[1]) & VX_A11Y_STATE_SELECTED) != 0U);
    key(f.win, VX_KEY_END);
    VX_CHECK(vx_widget_get_value(tabs) == 2.0);
    key(f.win, VX_KEY_RIGHT); // wraps
    VX_CHECK(vx_widget_get_value(tabs) == 0.0);
    key(f.win, VX_KEY_LEFT);
    VX_CHECK(vx_widget_get_value(tabs) == 2.0);
    key(f.win, VX_KEY_HOME);
    VX_CHECK(vx_widget_get_value(tabs) == 0.0);

    // Ctrl+Tab from inside a page; focus inside a hidden page moves to the strip.
    vx_widget_focus(name);
    key(f.win, VX_KEY_TAB, VX_MOD_CTRL);
    VX_CHECK(vx_widget_get_value(tabs) == 1.0);
    VX_CHECK(vx_ui_window_get_focus(f.win) == tabs);
    vx_widget_focus(proxy);
    key(f.win, VX_KEY_PAGE_DOWN, VX_MOD_CTRL);
    VX_CHECK(vx_widget_get_value(tabs) == 2.0);
    key(f.win, VX_KEY_TAB, VX_MOD_CTRL | VX_MOD_SHIFT);
    VX_CHECK(vx_widget_get_value(tabs) == 1.0);
    key(f.win, VX_KEY_PAGE_UP, VX_MOD_CTRL);
    VX_CHECK(vx_widget_get_value(tabs) == 0.0);
    VX_CHECK(c.change >= 8);

    // Screen reader click on a tab; renaming a page renames its tab.
    a11y_do(f.win, tab_nodes[2], VX_A11Y_ACTION_CLICK);
    VX_CHECK(vx_widget_get_value(tabs) == 2.0);
    vx_widget_set_text(about, "Info");
    vx_ui_window_update(f.win);
    VX_CHECK(label(nodes(tabs, VX_A11Y_ROLE_TAB)[2]) == "Info");
    // Clicking a tab.
    const vx_rect tf = frame_of(tabs);
    click(f.win, vx_point{tf.x + 20.0f, tf.y + 10.0f});
    VX_CHECK(vx_widget_get_value(tabs) == 0.0);
}

void test_tree_view() {
    Fixture f;
    Counter c;
    vx_widget *tree = create(f.root, VX_WIDGET_TREE_VIEW, "Files");
    connect_all(tree, &c);
    uint32_t docs = 0;
    uint32_t pics = 0;
    uint32_t readme = 0;
    uint32_t a = 0;
    uint32_t b = 0;
    VX_CHECK_EQ(vx_tree_view_add_node(tree, 0, "Documents", &docs), VX_OK);
    VX_CHECK_EQ(vx_tree_view_add_node(tree, 0, "Pictures", &pics), VX_OK);
    VX_CHECK_EQ(vx_tree_view_add_node(tree, 0, "readme.txt", &readme), VX_OK);
    VX_CHECK_EQ(vx_tree_view_add_node(tree, docs, "a.txt", &a), VX_OK);
    VX_CHECK_EQ(vx_tree_view_add_node(tree, docs, "b.txt", &b), VX_OK);
    VX_CHECK_EQ(vx_tree_view_add_node(tree, 999, "x", nullptr), VX_ERROR_NOT_FOUND);
    VX_CHECK(docs != 0 && a != docs);
    VX_CHECK_EQ(vx_tree_view_node_count(tree), 5U);
    vx_ui_window_update(f.win);
    VX_CHECK_EQ(role(vx_widget_a11y_node(tree)), static_cast<uint32_t>(VX_A11Y_ROLE_TREE));
    std::vector<vx_a11y_node *> items = nodes(tree, VX_A11Y_ROLE_TREE_ITEM);
    VX_CHECK_EQ(items.size(), 3U); // collapsed: top level only
    VX_CHECK(label(items[0]) == "Documents");
    VX_CHECK((state(items[0]) & VX_A11Y_STATE_EXPANDABLE) != 0U);
    VX_CHECK((state(items[0]) & VX_A11Y_STATE_EXPANDED) == 0U);
    VX_CHECK((state(items[2]) & VX_A11Y_STATE_EXPANDABLE) == 0U);
    VX_CHECK_EQ(vx_a11y_node_get_level(items[0]), 1U);

    key(f.win, VX_KEY_TAB);
    VX_CHECK(vx_ui_window_get_focus(f.win) == tree);
    key(f.win, VX_KEY_DOWN);
    VX_CHECK(vx_widget_get_value(tree) == static_cast<double>(docs));
    VX_CHECK(label(focused(f.win)) == "Documents");
    key(f.win, VX_KEY_RIGHT); // expands
    VX_CHECK(vx_tree_view_is_expanded(tree, docs));
    items = nodes(tree, VX_A11Y_ROLE_TREE_ITEM);
    VX_CHECK_EQ(items.size(), 5U);
    VX_CHECK((state(items[0]) & VX_A11Y_STATE_EXPANDED) != 0U);
    key(f.win, VX_KEY_RIGHT); // first child
    VX_CHECK(vx_widget_get_value(tree) == static_cast<double>(a));
    vx_a11y_node *fa = focused(f.win);
    VX_CHECK(label(fa) == "a.txt");
    VX_CHECK_EQ(vx_a11y_node_get_level(fa), 2U);
    key(f.win, VX_KEY_DOWN);
    VX_CHECK(vx_widget_get_value(tree) == static_cast<double>(b));
    key(f.win, VX_KEY_LEFT); // to the parent
    VX_CHECK(vx_widget_get_value(tree) == static_cast<double>(docs));
    key(f.win, VX_KEY_LEFT); // collapses
    VX_CHECK(!vx_tree_view_is_expanded(tree, docs));
    VX_CHECK_EQ(nodes(tree, VX_A11Y_ROLE_TREE_ITEM).size(), 3U);
    key(f.win, VX_KEY_END);
    VX_CHECK(vx_widget_get_value(tree) == static_cast<double>(readme));
    key(f.win, VX_KEY_ENTER);
    VX_CHECK_EQ(c.activate, 1);
    key(f.win, VX_KEY_HOME);
    VX_CHECK(vx_widget_get_value(tree) == static_cast<double>(docs));
    type_text(f.win, "*"); // expands all siblings (only Documents has children)
    VX_CHECK(vx_tree_view_is_expanded(tree, docs));

    // Collapsing hides the selection: it moves to the collapsed node.
    vx_widget_set_value(tree, static_cast<double>(b));
    VX_CHECK_EQ(vx_tree_view_set_expanded(tree, docs, false), VX_OK);
    VX_CHECK(vx_widget_get_value(tree) == static_cast<double>(docs));

    // A screen reader expands and collapses.
    items = nodes(tree, VX_A11Y_ROLE_TREE_ITEM);
    a11y_do(f.win, items[0], VX_A11Y_ACTION_EXPAND);
    VX_CHECK(vx_tree_view_is_expanded(tree, docs));
    items = nodes(tree, VX_A11Y_ROLE_TREE_ITEM);
    a11y_do(f.win, items[0], VX_A11Y_ACTION_COLLAPSE);
    VX_CHECK(!vx_tree_view_is_expanded(tree, docs));

    // Text, removal and scroll_to (expands ancestors).
    char buf[32];
    VX_CHECK_EQ(vx_tree_view_get_node_text(tree, b, buf, sizeof(buf)), 5U);
    VX_CHECK(std::string(buf) == "b.txt");
    VX_CHECK_EQ(vx_tree_view_set_node_text(tree, b, "c.txt"), VX_OK);
    VX_CHECK_EQ(vx_tree_view_scroll_to(tree, b), VX_OK);
    VX_CHECK(vx_tree_view_is_expanded(tree, docs));
    VX_CHECK_EQ(vx_tree_view_remove_node(tree, docs), VX_OK);
    VX_CHECK_EQ(vx_tree_view_node_count(tree), 2U);
    VX_CHECK_EQ(vx_tree_view_remove_node(tree, a), VX_ERROR_NOT_FOUND);
    VX_CHECK_EQ(vx_tree_view_clear(tree), VX_OK);
    VX_CHECK_EQ(vx_tree_view_node_count(tree), 0U);
    vx_ui_window_update(f.win);
    VX_CHECK(nodes(tree, VX_A11Y_ROLE_TREE_ITEM).empty());
}

void test_tree_view_virtualized() {
    Fixture f;
    vx_widget *tree = create(f.root, VX_WIDGET_TREE_VIEW, "Big");
    uint32_t first = 0;
    for (int i = 0; i < 200; ++i) {
        uint32_t id = 0;
        char t[32];
        std::snprintf(t, sizeof(t), "Folder %d", i + 1);
        VX_CHECK_EQ(vx_tree_view_add_node(tree, 0, t, &id), VX_OK);
        if (i == 0) {
            first = id;
        }
        for (int j = 0; j < 100; ++j) {
            std::snprintf(t, sizeof(t), "File %d", j + 1);
            vx_tree_view_add_node(tree, id, t, nullptr);
        }
        vx_tree_view_set_expanded(tree, id, true);
    }
    vx_ui_window_update(f.win);
    VX_CHECK_EQ(vx_tree_view_node_count(tree), 20200U);
    const size_t shown_items = nodes(tree, VX_A11Y_ROLE_TREE_ITEM).size();
    VX_CHECK(shown_items > 3U && shown_items < 40U); // one screenful, not 20,200
    vx_widget_focus(tree);
    key(f.win, VX_KEY_END);
    vx_a11y_node *last = focused(f.win);
    VX_CHECK(label(last) == "File 100");
    VX_CHECK_EQ(vx_a11y_node_get_level(last), 2U);
    key(f.win, VX_KEY_HOME);
    VX_CHECK(vx_widget_get_value(tree) == static_cast<double>(first));
    VX_CHECK(nodes(tree, VX_A11Y_ROLE_TREE_ITEM).size() <= shown_items + 1U);
}

void test_menu_bar() {
    Fixture f;
    Counter file_c;
    Counter view_c;
    vx_widget *bar = create(f.root, VX_WIDGET_MENU_BAR);
    vx_widget *input = create(f.root, VX_WIDGET_TEXT_INPUT);
    vx_widget *file = nullptr;
    vx_widget *view = nullptr;
    VX_CHECK_EQ(vx_menu_bar_add_menu(bar, "&File", &file), VX_OK);
    VX_CHECK_EQ(vx_menu_bar_add_menu(bar, "&View", &view), VX_OK);
    connect_all(file, &file_c);
    connect_all(view, &view_c);
    uint32_t i_new = 0;
    uint32_t i_save = 0;
    uint32_t i_sep = 0;
    uint32_t i_quit = 0;
    uint32_t i_wrap = 0;
    uint32_t i_off = 0;
    VX_CHECK_EQ(vx_menu_add_item(file, "&New", VX_KEY_N, VX_MOD_CTRL, 0, &i_new), VX_OK);
    VX_CHECK_EQ(vx_menu_add_item(file, "&Save", VX_KEY_S, VX_MOD_CTRL, 0, &i_save), VX_OK);
    VX_CHECK_EQ(vx_menu_add_separator(file, &i_sep), VX_OK);
    VX_CHECK_EQ(vx_menu_add_item(file, "E&xit", VX_KEY_Q, VX_MOD_CTRL, 0, &i_quit), VX_OK);
    VX_CHECK_EQ(vx_menu_add_item(view, "&Word wrap", 0, 0, VX_MENU_ITEM_CHECKABLE, &i_wrap), VX_OK);
    VX_CHECK_EQ(vx_menu_add_item(view, "&Offline", VX_KEY_O, VX_MOD_CTRL | VX_MOD_SHIFT, VX_MENU_ITEM_DISABLED, &i_off),
                VX_OK);
    VX_CHECK_EQ(vx_menu_add_item(view, "x", 0, 0, 99, nullptr), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK(i_sep == 2 && i_quit == 3);
    vx_ui_window_update(f.win);

    // The bar: MENU_BAR with one expandable MENU_ITEM per menu.
    VX_CHECK_EQ(role(vx_widget_a11y_node(bar)), static_cast<uint32_t>(VX_A11Y_ROLE_MENU_BAR));
    std::vector<vx_a11y_node *> titles;
    vx_a11y_node *bn = vx_widget_a11y_node(bar);
    for (size_t i = 0; i < vx_a11y_node_child_count(bn); ++i) {
        if (role(vx_a11y_node_child_at(bn, i)) == VX_A11Y_ROLE_MENU_ITEM) {
            titles.push_back(vx_a11y_node_child_at(bn, i));
        }
    }
    VX_CHECK_EQ(titles.size(), 2U);
    VX_CHECK(label(titles[0]) == "File");
    char ak[8] = {0};
    vx_a11y_node_get_access_key(titles[0], ak, sizeof(ak));
    VX_CHECK(std::string(ak) == "Alt+F");
    VX_CHECK((state(titles[0]) & VX_A11Y_STATE_EXPANDABLE) != 0U);

    // Not in the Tab ring.
    key(f.win, VX_KEY_TAB);
    VX_CHECK(vx_ui_window_get_focus(f.win) == input);

    // Alt+F opens File; the first item is the focused node, with its shortcut.
    alt_key(f.win, VX_KEY_F);
    VX_CHECK(vx_widget_is_open(file));
    VX_CHECK((state(titles[0]) & VX_A11Y_STATE_EXPANDED) != 0U);
    vx_a11y_node *fn = focused(f.win);
    VX_CHECK(label(fn) == "New");
    VX_CHECK_EQ(role(fn), static_cast<uint32_t>(VX_A11Y_ROLE_MENU_ITEM));
    char sc[32] = {0};
    vx_a11y_node_get_keyboard_shortcut(fn, sc, sizeof(sc));
    VX_CHECK(std::string(sc) == "Ctrl+N");
    vx_a11y_node_get_access_key(fn, ak, sizeof(ak));
    VX_CHECK(std::string(ak) == "N");
    VX_CHECK_EQ(nodes(file, VX_A11Y_ROLE_MENU_ITEM).size(), 3U); // the separator is not an item
    // Down skips the separator; Up wraps.
    key(f.win, VX_KEY_DOWN);
    VX_CHECK(label(focused(f.win)) == "Save");
    key(f.win, VX_KEY_DOWN);
    VX_CHECK(label(focused(f.win)) == "Exit");
    key(f.win, VX_KEY_DOWN);
    VX_CHECK(label(focused(f.win)) == "New");
    // Right moves to View; its disabled item is skipped.
    key(f.win, VX_KEY_RIGHT);
    VX_CHECK(!vx_widget_is_open(file) && vx_widget_is_open(view));
    VX_CHECK(label(focused(f.win)) == "Word wrap");
    key(f.win, VX_KEY_DOWN);
    VX_CHECK(label(focused(f.win)) == "Word wrap");
    std::vector<vx_a11y_node *> vitems = menu_items(view);
    // Word wrap is checkable: screen readers read "check box menu item, not checked".
    VX_CHECK_EQ(vx_a11y_node_get_role(vitems[0]), static_cast<uint32_t>(VX_A11Y_ROLE_MENU_ITEM_CHECKBOX));
    VX_CHECK_EQ(vx_a11y_node_get_role(vitems[1]), static_cast<uint32_t>(VX_A11Y_ROLE_MENU_ITEM));
    VX_CHECK((state(vitems[1]) & VX_A11Y_STATE_DISABLED) != 0U);
    // Enter toggles the check and closes; focus returns.
    key(f.win, VX_KEY_ENTER);
    VX_CHECK(!vx_widget_is_open(view));
    VX_CHECK_EQ(view_c.activate, 1);
    VX_CHECK(view_c.last_value == static_cast<double>(i_wrap));
    VX_CHECK(vx_menu_is_item_checked(view, i_wrap));
    VX_CHECK(vx_ui_window_get_focus(f.win) == input);
    // Mnemonic inside an open menu.
    alt_key(f.win, VX_KEY_F);
    key(f.win, VX_KEY_S);
    VX_CHECK(!vx_widget_is_open(file));
    VX_CHECK(file_c.last_value == static_cast<double>(i_save));
    // Escape closes, F10 opens the first menu, Alt tap closes it again.
    key(f.win, VX_KEY_F10);
    VX_CHECK(vx_widget_is_open(file));
    key(f.win, VX_KEY_ESCAPE);
    VX_CHECK(!vx_widget_is_open(file));
    VX_CHECK(vx_ui_window_get_focus(f.win) == input);
    alt_tap(f.win);
    VX_CHECK(vx_widget_is_open(file));
    alt_tap(f.win);
    VX_CHECK(!vx_widget_is_open(file));
    // Item shortcuts work with the menus closed (after the focused widget).
    const int before = file_c.activate;
    key(f.win, VX_KEY_N, VX_MOD_CTRL);
    VX_CHECK_EQ(file_c.activate, before + 1);
    VX_CHECK(file_c.last_value == static_cast<double>(i_new));
    // A disabled item's shortcut does nothing.
    const int vbefore = view_c.activate;
    key(f.win, VX_KEY_O, VX_MOD_CTRL | VX_MOD_SHIFT);
    VX_CHECK_EQ(view_c.activate, vbefore);
    VX_CHECK_EQ(vx_menu_set_item_enabled(view, i_off, true), VX_OK);
    key(f.win, VX_KEY_O, VX_MOD_CTRL | VX_MOD_SHIFT);
    VX_CHECK_EQ(view_c.activate, vbefore + 1);
    VX_CHECK_EQ(vx_menu_set_item_checked(view, i_wrap, false), VX_OK);
    VX_CHECK(!vx_menu_is_item_checked(view, i_wrap));
    VX_CHECK_EQ(vx_menu_set_item_checked(view, 99, true), VX_ERROR_INVALID_ARGUMENT);

    // Screen reader: expand a title, click an item.
    a11y_do(f.win, titles[1], VX_A11Y_ACTION_EXPAND);
    VX_CHECK(vx_widget_is_open(view));
    vitems = menu_items(view);
    VX_CHECK((state(vitems[0]) & VX_A11Y_STATE_CHECKED) == 0U);
    a11y_do(f.win, vitems[0], VX_A11Y_ACTION_CLICK);
    VX_CHECK(vx_menu_is_item_checked(view, i_wrap));
    VX_CHECK(!vx_widget_is_open(view));

    // Mouse: click a title, slide to the next, click an item.
    const vx_rect bf = frame_of(bar);
    click(f.win, vx_point{bf.x + 12.0f, bf.y + bf.height * 0.5f});
    VX_CHECK(vx_widget_is_open(file));
    vx_event m = make(VX_EVENT_MOUSE_MOVE);
    m.data.mouse.position = vx_point{bf.x + 70.0f, bf.y + bf.height * 0.5f};
    vx_ui_window_dispatch_event(f.win, &m);
    vx_ui_window_update(f.win);
    VX_CHECK(vx_widget_is_open(view) && !vx_widget_is_open(file));
    click(f.win, vx_point{bf.x + 70.0f, bf.y + bf.height * 0.5f}); // the open title closes it
    VX_CHECK(!vx_widget_is_open(view));

    // A MENU as a context menu.
    vx_widget *ctx = create(f.root, VX_WIDGET_MENU);
    vx_menu_add_item(ctx, "&Copy", 0, 0, 0, nullptr);
    VX_CHECK_EQ(vx_widget_set_context_menu(input, ctx), VX_OK);
    vx_widget_focus(input);
    key(f.win, VX_KEY_F10, VX_MOD_SHIFT);
    VX_CHECK(vx_widget_is_open(ctx));
    VX_CHECK(label(focused(f.win)) == "Copy");
    key(f.win, VX_KEY_ESCAPE);
    VX_CHECK(!vx_widget_is_open(ctx));
}

// Pixels of `r` (logical) as the software canvas last presented them.
std::vector<uint8_t> grab(vx_ui_window *w, vx_rect r, float logical_width) {
    const uint8_t *px = nullptr;
    int32_t cw = 0;
    int32_t ch = 0;
    VX_CHECK_EQ(vx_canvas_read_pixels(vx_ui_window_canvas(w), &px, &cw, &ch), VX_OK);
    std::vector<uint8_t> out;
    if (px == nullptr) {
        return out;
    }
    const float s = static_cast<float>(cw) / logical_width;
    const int32_t x0 = static_cast<int32_t>(r.x * s);
    const int32_t y0 = static_cast<int32_t>(r.y * s);
    const int32_t x1 = std::min(cw, static_cast<int32_t>((r.x + r.width) * s));
    const int32_t y1 = std::min(ch, static_cast<int32_t>((r.y + r.height) * s));
    for (int32_t y = y0; y < y1; ++y) {
        const uint8_t *row = px + (static_cast<size_t>(y) * static_cast<size_t>(cw) + static_cast<size_t>(x0)) * 4U;
        out.insert(out.end(), row, row + static_cast<size_t>(x1 - x0) * 4U);
    }
    return out;
}

// Access-key underlines are drawn the native way: hidden until Alt is held
// or a menu is used from the keyboard. The access keys work either way.
void test_menu_access_key_underlines() {
    Fixture f;
    vx_widget *bar = create(f.root, VX_WIDGET_MENU_BAR);
    create(f.root, VX_WIDGET_TEXT_INPUT);
    vx_widget *file = nullptr;
    VX_CHECK_EQ(vx_menu_bar_add_menu(bar, "&File", &file), VX_OK);
    VX_CHECK_EQ(vx_menu_add_item(file, "&New", VX_KEY_N, VX_MOD_CTRL, 0, nullptr), VX_OK);
    VX_CHECK_EQ(vx_menu_add_item(file, "&Save", VX_KEY_S, VX_MOD_CTRL, 0, nullptr), VX_OK);
    vx_ui_window_update(f.win);
    VX_CHECK(!vx_window_access_keys_always_underlined(vx_ui_window_native(f.win))); // headless
    const vx_rect bf = frame_of(bar);
    const std::vector<uint8_t> plain = grab(f.win, bf, 900.0f);
    VX_CHECK(!plain.empty());

    // Holding Alt shows them; letting go (without a tap) hides them again.
    key_event(f.win, VX_KEY_LEFT_ALT, true, VX_MOD_ALT);
    vx_ui_window_update(f.win);
    VX_CHECK(grab(f.win, bf, 900.0f) != plain);
    key_event(f.win, VX_KEY_LEFT_SHIFT, true, VX_MOD_ALT | VX_MOD_SHIFT); // Alt+Shift: not a tap
    key_event(f.win, VX_KEY_LEFT_SHIFT, false, VX_MOD_ALT);
    key_event(f.win, VX_KEY_LEFT_ALT, false, 0);
    vx_ui_window_update(f.win);
    VX_CHECK(!vx_widget_is_open(file));
    VX_CHECK(grab(f.win, bf, 900.0f) == plain);

    // Opened by mouse: no underlines until a key is used in the menu.
    click(f.win, vx_point{bf.x + 12.0f, bf.y + bf.height * 0.5f});
    VX_CHECK(vx_widget_is_open(file));
    const vx_rect mf = frame_of(file);
    vx_event m = make(VX_EVENT_MOUSE_MOVE);
    m.data.mouse.position = vx_point{mf.x + 40.0f, mf.y + 12.0f}; // hover New
    vx_ui_window_dispatch_event(f.win, &m);
    vx_ui_window_update(f.win);
    const std::vector<uint8_t> by_mouse = grab(f.win, mf, 900.0f);
    VX_CHECK(label(focused(f.win)) == "New");
    key(f.win, VX_KEY_HOME); // still New, now from the keyboard
    VX_CHECK(label(focused(f.win)) == "New");
    VX_CHECK(grab(f.win, mf, 900.0f) != by_mouse);
    // Escape closes the menu and the underlines go with it.
    key(f.win, VX_KEY_ESCAPE);
    VX_CHECK(!vx_widget_is_open(file));
    m.data.mouse.position = vx_point{bf.x + bf.width + 300.0f, bf.y + 300.0f};
    vx_ui_window_dispatch_event(f.win, &m);
    vx_ui_window_update(f.win);
    VX_CHECK(grab(f.win, bf, 900.0f) == plain);

    // Opened from the keyboard (Alt+F, F10): underlines stay while it is open.
    alt_key(f.win, VX_KEY_F);
    VX_CHECK(vx_widget_is_open(file));
    const std::vector<uint8_t> by_keys = grab(f.win, mf, 900.0f);
    VX_CHECK(by_keys != by_mouse);
    key(f.win, VX_KEY_N); // the access key still chooses New
    VX_CHECK(!vx_widget_is_open(file));
    vx_ui_window_update(f.win);
    VX_CHECK(grab(f.win, bf, 900.0f) == plain);
    key(f.win, VX_KEY_F10);
    VX_CHECK(vx_widget_is_open(file));
    VX_CHECK(grab(f.win, mf, 900.0f) == by_keys);
    // A click outside closes it; the bar is plain again.
    click(f.win, vx_point{bf.x + bf.width + 300.0f, bf.y + 300.0f});
    VX_CHECK(!vx_widget_is_open(file));
    VX_CHECK(grab(f.win, bf, 900.0f) == plain);

    // Losing focus while Alt is down (Alt+Tab) drops the underlines.
    key_event(f.win, VX_KEY_LEFT_ALT, true, VX_MOD_ALT);
    vx_ui_window_update(f.win);
    VX_CHECK(grab(f.win, bf, 900.0f) != plain);
    vx_event fo = make(VX_EVENT_FOCUS);
    fo.data.focus.focused = false;
    vx_ui_window_dispatch_event(f.win, &fo);
    fo.data.focus.focused = true;
    vx_ui_window_dispatch_event(f.win, &fo);
    vx_ui_window_update(f.win);
    VX_CHECK(grab(f.win, bf, 900.0f) == plain);
}

// A modal that opens dims what is already on screen and repaints only
// what changed under it: the frame must match a full repaint pixel for pixel.
void test_modal_dims_in_place() {
    Fixture f(700, 900);
    vx_widget *input = create(f.root, VX_WIDGET_TEXT_INPUT, "Name");
    create(f.root, VX_WIDGET_BUTTON, "Save");
    for (int i = 0; i < 30; ++i) {
        create(f.root, VX_WIDGET_LABEL, "Changes are kept until you close the window.");
    }
    vx_widget *modal = create(f.root, VX_WIDGET_MODAL, "Discard changes?");
    create(modal, VX_WIDGET_LABEL, "Your edits will be lost.");
    vx_widget *ok = create(modal, VX_WIDGET_BUTTON, "Discard");
    vx_widget_focus(input);
    key(f.win, VX_KEY_TAB); // keyboard focus: the ring is drawn
    key(f.win, VX_KEY_TAB, VX_MOD_SHIFT);
    VX_CHECK(vx_ui_window_get_focus(f.win) == input);
    const vx_rect all{0.0f, 0.0f, 700.0f, 900.0f};
    for (int round = 0; round < 3; ++round) {
        VX_CHECK_EQ(vx_widget_open(modal, nullptr), VX_OK);
        vx_ui_window_update(f.win);
        VX_CHECK(vx_ui_window_get_focus(f.win) == ok); // focus moved: the ring under it is gone
        vx_ui_frame_stats st{};
        st.struct_size = sizeof(st);
        VX_CHECK_EQ(vx_ui_window_get_frame_stats(f.win, &st), VX_OK);
        const std::vector<uint8_t> in_place = grab(f.win, all, 700.0f);
        // Repaint everything and compare.
        vx_widget_invalidate(f.root);
        vx_ui_window_update(f.win);
        vx_ui_frame_stats full{};
        full.struct_size = sizeof(full);
        VX_CHECK_EQ(vx_ui_window_get_frame_stats(f.win, &full), VX_OK);
        VX_CHECK(st.last_widgets_painted < full.last_widgets_painted); // fewer widgets drawn
        const std::vector<uint8_t> repainted = grab(f.win, all, 700.0f);
        VX_CHECK(!in_place.empty() && in_place == repainted);
        key(f.win, VX_KEY_ESCAPE);
        VX_CHECK(!vx_widget_is_open(modal));
        VX_CHECK(vx_ui_window_get_focus(f.win) == input);
    }
}

void test_spin_box() {
    Fixture f;
    Counter c;
    vx_widget *spin = create(f.root, VX_WIDGET_NUMBER_INPUT, "Quantity");
    vx_widget *next = create(f.root, VX_WIDGET_BUTTON, "Next");
    connect_all(spin, &c);
    VX_CHECK_EQ(vx_widget_set_range(spin, 0.0, 20.0, 0.5), VX_OK);
    vx_ui_window_update(f.win);
    vx_a11y_node *n = vx_widget_a11y_node(spin);
    VX_CHECK_EQ(role(n), static_cast<uint32_t>(VX_A11Y_ROLE_SPIN_BUTTON));
    VX_CHECK(label(n) == "Quantity");
    VX_CHECK(value(n) == "0.0");
    key(f.win, VX_KEY_TAB);
    VX_CHECK(vx_ui_window_get_focus(f.win) == spin);
    key(f.win, VX_KEY_UP);
    VX_CHECK(vx_widget_get_value(spin) == 0.5);
    VX_CHECK(value(n) == "0.5");
    key(f.win, VX_KEY_PAGE_UP);
    VX_CHECK(vx_widget_get_value(spin) == 5.5);
    key(f.win, VX_KEY_END);
    VX_CHECK(vx_widget_get_value(spin) == 20.0);
    key(f.win, VX_KEY_UP); // clamped
    VX_CHECK(vx_widget_get_value(spin) == 20.0);
    key(f.win, VX_KEY_HOME);
    VX_CHECK(vx_widget_get_value(spin) == 0.0);
    // Typing replaces the number; Enter commits; values snap to the step.
    type_text(f.win, "7");
    type_text(f.win, ",");
    type_text(f.win, "3");
    VX_CHECK(vx_widget_get_value(spin) == 0.0); // not yet
    key(f.win, VX_KEY_ENTER);
    VX_CHECK(vx_widget_get_value(spin) == 7.5);
    type_text(f.win, "abc"); // not a number: ignored
    type_text(f.win, "99");
    key(f.win, VX_KEY_ESCAPE); // reverts
    VX_CHECK(vx_widget_get_value(spin) == 7.5);
    type_text(f.win, "3");
    key(f.win, VX_KEY_BACKSPACE);
    type_text(f.win, "4");
    key(f.win, VX_KEY_TAB); // leaving commits
    VX_CHECK(vx_ui_window_get_focus(f.win) == next);
    VX_CHECK(vx_widget_get_value(spin) == 4.0);
    vx_widget_focus(spin);
    // Assistive technology.
    a11y_do(f.win, n, VX_A11Y_ACTION_INCREMENT);
    VX_CHECK(vx_widget_get_value(spin) == 4.5);
    a11y_do(f.win, n, VX_A11Y_ACTION_SET_VALUE, "12");
    VX_CHECK(vx_widget_get_value(spin) == 12.0);
    double v = 0.0;
    vx_a11y_node_get_numeric_value(n, &v);
    VX_CHECK(v == 12.0);
    VX_CHECK(c.change >= 8);
    // The arrow buttons.
    const vx_rect sf = frame_of(spin);
    click(f.win, vx_point{sf.x + sf.width - 6.0f, sf.y + 4.0f});
    VX_CHECK(vx_widget_get_value(spin) == 12.5);
    click(f.win, vx_point{sf.x + sf.width - 6.0f, sf.y + sf.height - 4.0f});
    VX_CHECK(vx_widget_get_value(spin) == 12.0);
}

void test_text_area() {
    Fixture f;
    Counter c;
    vx_widget *area = create(f.root, VX_WIDGET_TEXT_AREA);
    vx_widget_set_accessible_label(area, "Notes");
    connect_all(area, &c);
    vx_ui_window_update(f.win);
    vx_a11y_node *n = vx_widget_a11y_node(area);
    VX_CHECK_EQ(role(n), static_cast<uint32_t>(VX_A11Y_ROLE_MULTILINE_TEXT_INPUT));
    key(f.win, VX_KEY_TAB);
    VX_CHECK(vx_ui_window_get_focus(f.win) == area);
    type_text(f.win, "Hello");
    key(f.win, VX_KEY_ENTER);
    type_text(f.win, "world");
    char buf[128];
    vx_widget_get_text(area, buf, sizeof(buf));
    VX_CHECK(std::string(buf) == "Hello\nworld");
    VX_CHECK(value(n) == "Hello\nworld");
    VX_CHECK_EQ(vx_a11y_node_get_text_run_count(n), 2U); // one per line
    {
        // The first run gained the "\n" when Enter split the paragraph:
        // after it (run 0, character 6) is the start of "world".
        vx_a11y_action_request sel{};
        sel.struct_size = sizeof(sel);
        sel.action = VX_A11Y_ACTION_SET_TEXT_SELECTION;
        sel.target = vx_a11y_node_get_id(n);
        sel.anchor = vx_a11y_text_position{0, 6};
        sel.focus = vx_a11y_text_position{0, 6};
        VX_CHECK_EQ(vx_a11y_tree_dispatch_action(vx_ui_window_a11y_tree(f.win), &sel), VX_OK);
        vx_ui_window_update(f.win);
        type_text(f.win, "X");
        vx_widget_get_text(area, buf, sizeof(buf));
        VX_CHECK(std::string(buf) == "Hello\nXworld");
        key(f.win, VX_KEY_BACKSPACE);
        key(f.win, VX_KEY_END, VX_MOD_CTRL);
    }
    vx_a11y_text_position anchor{};
    vx_a11y_text_position focus{};
    VX_CHECK_EQ(vx_a11y_node_get_text_selection(n, &anchor, &focus), VX_OK);
    VX_CHECK(focus.run == 1 && focus.character == 5);
    // Up moves to the first line; Home to its start.
    key(f.win, VX_KEY_UP);
    key(f.win, VX_KEY_HOME);
    vx_a11y_node_get_text_selection(n, &anchor, &focus);
    VX_CHECK(focus.run == 0 && focus.character == 0);
    // Shift+End selects "Hello"; typing replaces it.
    key(f.win, VX_KEY_END, VX_MOD_SHIFT);
    vx_a11y_node_get_text_selection(n, &anchor, &focus);
    VX_CHECK(anchor.character == 0 && focus.character == 5 && focus.run == 0);
    type_text(f.win, "Bye");
    vx_widget_get_text(area, buf, sizeof(buf));
    VX_CHECK(std::string(buf) == "Bye\nworld");
    // Undo and redo.
    key(f.win, VX_KEY_Z, VX_MOD_CTRL);
    vx_widget_get_text(area, buf, sizeof(buf));
    VX_CHECK(std::string(buf) == "Hello\nworld");
    key(f.win, VX_KEY_Y, VX_MOD_CTRL);
    vx_widget_get_text(area, buf, sizeof(buf));
    VX_CHECK(std::string(buf) == "Bye\nworld");
    // Ctrl+End, Backspace.
    key(f.win, VX_KEY_END, VX_MOD_CTRL);
    key(f.win, VX_KEY_BACKSPACE);
    vx_widget_get_text(area, buf, sizeof(buf));
    VX_CHECK(std::string(buf) == "Bye\nworl");
    // Tab is not trapped.
    vx_widget *after = create(f.root, VX_WIDGET_BUTTON, "After");
    vx_widget_focus(area);
    key(f.win, VX_KEY_TAB);
    VX_CHECK(vx_ui_window_get_focus(f.win) == after);
    // Assistive technology sets the value and the selection.
    a11y_do(f.win, n, VX_A11Y_ACTION_SET_VALUE, "one\ntwo\nthree");
    VX_CHECK_EQ(vx_a11y_node_get_text_run_count(n), 3U);
    vx_a11y_action_request r{};
    r.struct_size = sizeof(r);
    r.action = VX_A11Y_ACTION_SET_TEXT_SELECTION;
    r.target = vx_a11y_node_get_id(n);
    r.anchor = vx_a11y_text_position{1, 0};
    r.focus = vx_a11y_text_position{1, 3};
    VX_CHECK_EQ(vx_a11y_tree_dispatch_action(vx_ui_window_a11y_tree(f.win), &r), VX_OK);
    vx_ui_window_update(f.win);
    vx_widget_focus(area);
    type_text(f.win, "2");
    vx_widget_get_text(area, buf, sizeof(buf));
    VX_CHECK(std::string(buf) == "one\n2\nthree");
    // Long text wraps and scrolls; the caret stays visible.
    std::string longtext;
    for (int i = 0; i < 60; ++i) {
        longtext += "Line of text number " + std::to_string(i) + "\n";
    }
    vx_widget_set_text(area, longtext.c_str());
    vx_ui_window_update(f.win);
    VX_CHECK(vx_a11y_node_get_text_run_count(n) >= 60U);
    VX_CHECK(c.change >= 6);

    // A long document: each paragraph is shaped on its own, lazily. The
    // caret still crosses paragraphs line by line, and every paragraph is
    // in the text runs (off-screen ones without character positions).
    std::string doc;
    // 400 paragraphs (~30 pages at this size) keep it quick under ASan;
    // bench_widget_pack times a 20 KB document.
    for (int i = 0; i < 400; ++i) {
        doc += "Paragraph " + std::to_string(i) + " has some words in it that wrap onto a second line here.\n";
    }
    doc += "last";
    vx_widget_set_size(area, 300.0f, 200.0f);
    vx_widget_set_text(area, doc.c_str());
    vx_ui_window_update(f.win);
    VX_CHECK(vx_a11y_node_get_text_run_count(n) >= 401U);
    vx_widget_focus(area);
    key(f.win, VX_KEY_HOME, VX_MOD_CTRL);
    vx_a11y_node_get_text_selection(n, &anchor, &focus);
    VX_CHECK(focus.run == 0 && focus.character == 0);
    // Down twice: the wrapped second line of paragraph 0, then paragraph 1.
    key(f.win, VX_KEY_DOWN);
    vx_a11y_node_get_text_selection(n, &anchor, &focus);
    VX_CHECK_EQ(focus.run, 1U);
    key(f.win, VX_KEY_DOWN);
    vx_a11y_node_get_text_selection(n, &anchor, &focus);
    VX_CHECK_EQ(focus.run, 2U);
    key(f.win, VX_KEY_HOME);
    type_text(f.win, "X");
    vx_widget_get_text(area, buf, sizeof(buf));
    const std::string first = doc.substr(0, doc.find('\n') + 1);
    VX_CHECK(std::string(buf).substr(0, first.size() + 12) == first + "XParagraph 1");
    // Left at a paragraph start goes to the end of the previous one, Right back.
    key(f.win, VX_KEY_BACKSPACE);
    key(f.win, VX_KEY_LEFT);
    key(f.win, VX_KEY_UP);
    key(f.win, VX_KEY_DOWN);
    key(f.win, VX_KEY_RIGHT);
    type_text(f.win, "Y");
    vx_widget_get_text(area, buf, sizeof(buf));
    VX_CHECK(std::string(buf).substr(0, first.size() + 12) == first + "YParagraph 1");
    key(f.win, VX_KEY_BACKSPACE);
    // Ctrl+End reaches the last paragraph; Up goes to the one before it.
    key(f.win, VX_KEY_END, VX_MOD_CTRL);
    vx_a11y_node_get_text_selection(n, &anchor, &focus);
    const uint32_t runs = vx_a11y_node_get_text_run_count(n);
    VX_CHECK(focus.run + 1 == runs && focus.character == 4);
    key(f.win, VX_KEY_UP);
    vx_a11y_node_get_text_selection(n, &anchor, &focus);
    VX_CHECK(focus.run + 1 < runs);
    // Page Up all the way back to the top.
    for (int i = 0; i < 400 && !(focus.run == 0 && focus.character == 0); ++i) {
        key(f.win, VX_KEY_PAGE_UP);
        vx_a11y_node_get_text_selection(n, &anchor, &focus);
    }
    VX_CHECK(focus.run == 0 && focus.character == 0);
    // Select across paragraphs and delete.
    key(f.win, VX_KEY_DOWN, VX_MOD_SHIFT);
    key(f.win, VX_KEY_DOWN, VX_MOD_SHIFT);
    key(f.win, VX_KEY_DELETE);
    vx_widget_get_text(area, buf, sizeof(buf));
    VX_CHECK(std::string(buf).rfind("Paragraph 1 ", 0) == 0);
}

size_t cell(size_t row, size_t col, char *buf, size_t size, void *) {
    static const char *const kinds[] = {"Folder", "Image", "Text"};
    int n = 0;
    if (col == 0) {
        n = std::snprintf(buf, size, "file%zu", row + 1);
    } else if (col == 1) {
        n = std::snprintf(buf, size, "%zu KB", (row + 1) * 3);
    } else {
        n = std::snprintf(buf, size, "%s", kinds[row % 3]);
    }
    return n < 0 ? 0U : static_cast<size_t>(n);
}

void test_table() {
    Fixture f;
    Counter c;
    vx_widget *table = create(f.root, VX_WIDGET_TABLE, "Files");
    connect_all(table, &c);
    VX_CHECK_EQ(vx_table_add_column(table, "Name", 0.0f), VX_OK);
    VX_CHECK_EQ(vx_table_add_column(table, "Size", 100.0f), VX_OK);
    VX_CHECK_EQ(vx_table_add_column(table, "Kind", 0.0f), VX_OK);
    VX_CHECK_EQ(vx_table_column_count(table), 3U);
    VX_CHECK_EQ(vx_table_set_source(table, 100000, cell, nullptr), VX_OK);
    vx_ui_window_update(f.win);
    vx_a11y_node *n = vx_widget_a11y_node(table);
    VX_CHECK_EQ(role(n), static_cast<uint32_t>(VX_A11Y_ROLE_TABLE));
    const std::vector<vx_a11y_node *> headers = nodes(table, VX_A11Y_ROLE_COLUMN_HEADER);
    VX_CHECK_EQ(headers.size(), 3U);
    VX_CHECK(label(headers[1]) == "Size");
    const std::vector<vx_a11y_node *> rows = nodes(table, VX_A11Y_ROLE_ROW);
    VX_CHECK(rows.size() > 3U && rows.size() < 40U); // virtualized
    const size_t cells = nodes(table, VX_A11Y_ROLE_CELL).size();
    VX_CHECK_EQ(cells, (rows.size() - 1U) * 3U); // the header row has no cells
    key(f.win, VX_KEY_TAB);
    key(f.win, VX_KEY_DOWN);
    VX_CHECK(vx_widget_get_value(table) == 0.0);
    vx_a11y_node *fc = focused(f.win);
    VX_CHECK_EQ(role(fc), static_cast<uint32_t>(VX_A11Y_ROLE_CELL));
    VX_CHECK(label(fc) == "file1");
    uint32_t ri = 0;
    uint32_t ci = 0;
    VX_CHECK_EQ(vx_a11y_node_get_table_index(fc, &ri, &ci), VX_OK);
    VX_CHECK(ri == 1U && ci == 0U); // row 0 is the header
    key(f.win, VX_KEY_RIGHT);
    VX_CHECK_EQ(vx_table_current_column(table), 1U);
    VX_CHECK(label(focused(f.win)) == "3 KB");
    key(f.win, VX_KEY_END);
    VX_CHECK(label(focused(f.win)) == "Folder");
    key(f.win, VX_KEY_HOME);
    VX_CHECK_EQ(vx_table_current_column(table), 0U);
    key(f.win, VX_KEY_END, VX_MOD_CTRL);
    VX_CHECK(vx_widget_get_value(table) == 99999.0);
    fc = focused(f.win);
    VX_CHECK(label(fc) == "file100000");
    vx_a11y_node_get_table_index(fc, &ri, &ci);
    VX_CHECK_EQ(ri, 100000U);
    key(f.win, VX_KEY_PAGE_UP);
    VX_CHECK(vx_widget_get_value(table) < 99999.0);
    key(f.win, VX_KEY_HOME, VX_MOD_CTRL);
    VX_CHECK(vx_widget_get_value(table) == 0.0);
    key(f.win, VX_KEY_ENTER);
    VX_CHECK_EQ(c.activate, 1);
    VX_CHECK(nodes(table, VX_A11Y_ROLE_ROW).size() <= rows.size() + 1U);
    VX_CHECK_EQ(vx_table_scroll_to(table, 5000), VX_OK);
    VX_CHECK_EQ(vx_table_scroll_to(table, 100000), VX_ERROR_INVALID_ARGUMENT);
    vx_widget_set_value(table, 2.0);
    VX_CHECK(vx_widget_get_value(table) == 2.0);
}

void test_splitter() {
    Fixture f;
    vx_widget *split = create(f.root, VX_WIDGET_SPLITTER, "Sidebar");
    vx_widget_set_size(split, 600.0f, 300.0f);
    vx_widget *left = create(split, VX_WIDGET_LIST_VIEW);
    vx_widget *right = create(split, VX_WIDGET_TEXT_AREA);
    vx_ui_window_update(f.win);
    const vx_rect lf = frame_of(left);
    const vx_rect rf = frame_of(right);
    VX_CHECK(lf.width > 250.0f && lf.width < 300.0f); // half, less the divider
    VX_CHECK(rf.x > lf.x + lf.width);
    std::vector<vx_a11y_node *> div = nodes(split, VX_A11Y_ROLE_SPLITTER);
    VX_CHECK_EQ(div.size(), 1U);
    {
        // A position set before the first layout is kept, not clamped to 0.
        vx_widget *early = create(f.root, VX_WIDGET_SPLITTER, "Early");
        vx_widget_set_value(early, 150.0);
        vx_widget_set_size(early, 500.0f, 100.0f);
        vx_widget *a = create(early, VX_WIDGET_BUTTON, "A");
        create(early, VX_WIDGET_BUTTON, "B");
        vx_ui_window_update(f.win);
        VX_CHECK_EQ(vx_widget_get_value(early), 150.0);
        VX_CHECK(frame_of(a).width > 149.0f && frame_of(a).width < 151.0f);
        vx_widget_destroy(early);
        vx_ui_window_update(f.win);
    }
    key(f.win, VX_KEY_TAB);
    VX_CHECK(vx_ui_window_get_focus(f.win) == split);
    VX_CHECK(focused(f.win) == div[0]);
    const double start = vx_widget_get_value(split);
    key(f.win, VX_KEY_RIGHT);
    VX_CHECK(vx_widget_get_value(split) == start + 10.0);
    key(f.win, VX_KEY_LEFT, VX_MOD_SHIFT);
    VX_CHECK(vx_widget_get_value(split) == start + 9.0);
    VX_CHECK(frame_of(left).width == static_cast<float>(start + 9.0));
    key(f.win, VX_KEY_ENTER); // collapse
    VX_CHECK(vx_widget_get_value(split) == 0.0);
    VX_CHECK(frame_of(left).width == 0.0f);
    key(f.win, VX_KEY_ENTER); // restore
    VX_CHECK(vx_widget_get_value(split) == start + 9.0);
    double v = 0.0;
    vx_a11y_node_get_numeric_value(div[0], &v);
    VX_CHECK(v == start + 9.0);
    a11y_do(f.win, div[0], VX_A11Y_ACTION_SET_VALUE, "200");
    VX_CHECK(vx_widget_get_value(split) == 200.0);
    // Vertical.
    VX_CHECK_EQ(vx_splitter_set_vertical(split, true), VX_OK);
    vx_widget_set_value(split, 100.0);
    vx_ui_window_update(f.win);
    VX_CHECK(frame_of(left).height == 100.0f);
    VX_CHECK(frame_of(right).y > frame_of(left).y + 100.0f);
    // Tab goes on into the panes.
    key(f.win, VX_KEY_TAB);
    VX_CHECK(vx_ui_window_get_focus(f.win) == left);
}

void test_image() {
    Fixture f;
    vx_widget *img = create(f.root, VX_WIDGET_IMAGE, "A red and blue checkerboard");
    std::vector<uint8_t> px(64 * 32 * 4);
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 64; ++x) {
            uint8_t *p = &px[static_cast<size_t>((y * 64 + x) * 4)];
            const bool red = ((x / 8) + (y / 8)) % 2 == 0;
            p[0] = red ? 255 : 0;
            p[1] = 0;
            p[2] = red ? 0 : 255;
            p[3] = x < 4 ? 128 : 255;
        }
    }
    VX_CHECK_EQ(vx_image_set_pixels(img, 64, 32, 64 * 4, px.data(), false), VX_OK);
    vx_ui_window_update(f.win);
    VX_CHECK_EQ(role(vx_widget_a11y_node(img)), static_cast<uint32_t>(VX_A11Y_ROLE_IMAGE));
    VX_CHECK(label(vx_widget_a11y_node(img)) == "A red and blue checkerboard");
    vx_rect fr = frame_of(img);
    VX_CHECK(fr.width == 64.0f && fr.height == 32.0f); // natural size
    VX_CHECK_EQ(vx_image_set_pixels(img, 64, 32, 10, px.data(), false), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_image_set_pixels(img, 64, 32, 256, nullptr, false), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_image_set_fit(img, 9), VX_ERROR_INVALID_ARGUMENT);
    for (uint32_t fit = VX_IMAGE_FIT_CONTAIN; fit <= VX_IMAGE_FIT_NONE; ++fit) {
        VX_CHECK_EQ(vx_image_set_fit(img, fit), VX_OK);
        vx_widget_set_size(img, 200.0f, 50.0f);
        VX_CHECK_EQ(vx_ui_window_update(f.win), VX_OK);
    }
    vx_ui_window_focus_next(f.win, false);
    VX_CHECK(vx_ui_window_get_focus(f.win) == nullptr); // images are not Tab stops
    VX_CHECK_EQ(vx_image_set_pixels(img, 0, 0, 0, nullptr, false), VX_OK); // cleared
    vx_ui_window_update(f.win);
}

void test_date_picker() {
    Fixture f;
    Counter c;
    vx_widget *date = create(f.root, VX_WIDGET_DATE_PICKER, "Due date");
    connect_all(date, &c);
    int32_t y = 0;
    uint32_t m = 0;
    uint32_t d = 0;
    VX_CHECK_EQ(vx_date_picker_get_date(date, &y, &m, &d), VX_OK);
    VX_CHECK(y >= 2024 && m >= 1 && m <= 12 && d >= 1); // today
    VX_CHECK_EQ(vx_date_picker_set_date(date, 2026, 2, 30), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_date_picker_set_date(date, 2026, 12, 15), VX_OK);
    VX_CHECK(vx_widget_get_value(date) == 20802.0); // days since 1970-01-01
    vx_ui_window_update(f.win);
    vx_a11y_node *n = vx_widget_a11y_node(date);
    VX_CHECK_EQ(role(n), static_cast<uint32_t>(VX_A11Y_ROLE_COMBO_BOX));
    VX_CHECK(value(n) == "2026-12-15");
    key(f.win, VX_KEY_TAB);
    key(f.win, VX_KEY_DOWN, VX_MOD_ALT);
    VX_CHECK(vx_widget_is_open(date));
    VX_CHECK((state(n) & VX_A11Y_STATE_EXPANDED) != 0U);
    std::vector<vx_a11y_node *> grids = nodes(date, VX_A11Y_ROLE_GRID);
    VX_CHECK_EQ(grids.size(), 1U);
    VX_CHECK(label(grids[0]) == "December 2026");
    VX_CHECK_EQ(nodes(date, VX_A11Y_ROLE_GRID_CELL).size(), 42U);
    vx_a11y_node *fc = focused(f.win);
    VX_CHECK(label(fc) == "Tuesday 15 December 2026");
    uint32_t ri = 0;
    uint32_t ci = 0;
    vx_a11y_node_get_table_index(fc, &ri, &ci);
    VX_CHECK(ci == 1U); // Tuesday: Monday first
    key(f.win, VX_KEY_RIGHT);
    VX_CHECK(label(focused(f.win)) == "Wednesday 16 December 2026");
    key(f.win, VX_KEY_DOWN);
    VX_CHECK(label(focused(f.win)) == "Wednesday 23 December 2026");
    key(f.win, VX_KEY_END);
    VX_CHECK(label(focused(f.win)) == "Sunday 27 December 2026");
    key(f.win, VX_KEY_HOME);
    VX_CHECK(label(focused(f.win)) == "Monday 21 December 2026");
    key(f.win, VX_KEY_PAGE_DOWN);
    VX_CHECK(label(focused(f.win)) == "Thursday 21 January 2027");
    VX_CHECK(label(nodes(date, VX_A11Y_ROLE_GRID)[0]) == "January 2027");
    key(f.win, VX_KEY_PAGE_UP, VX_MOD_SHIFT);
    VX_CHECK(label(focused(f.win)) == "Wednesday 21 January 2026");
    VX_CHECK(vx_widget_get_value(date) == 20802.0); // not chosen yet
    key(f.win, VX_KEY_ENTER);
    VX_CHECK(!vx_widget_is_open(date));
    VX_CHECK_EQ(vx_date_picker_get_date(date, &y, &m, &d), VX_OK);
    VX_CHECK(y == 2026 && m == 1 && d == 21);
    VX_CHECK(value(n) == "2026-01-21");
    VX_CHECK(vx_ui_window_get_focus(f.win) == date);
    // Escape discards; closed arrows change the day.
    key(f.win, VX_KEY_F4);
    key(f.win, VX_KEY_RIGHT);
    key(f.win, VX_KEY_ESCAPE);
    VX_CHECK(!vx_widget_is_open(date));
    vx_date_picker_get_date(date, &y, &m, &d);
    VX_CHECK(d == 21);
    key(f.win, VX_KEY_DOWN);
    vx_date_picker_get_date(date, &y, &m, &d);
    VX_CHECK(d == 22);
    // Leap years.
    VX_CHECK_EQ(vx_date_picker_set_date(date, 2024, 2, 29), VX_OK);
    VX_CHECK_EQ(vx_date_picker_set_date(date, 2100, 2, 29), VX_ERROR_INVALID_ARGUMENT);
    // Assistive technology types an ISO date.
    a11y_do(f.win, n, VX_A11Y_ACTION_SET_VALUE, "2030-07-04");
    vx_date_picker_get_date(date, &y, &m, &d);
    VX_CHECK(y == 2030 && m == 7 && d == 4);
    VX_CHECK(c.change >= 4);
}

void test_color_picker() {
    Fixture f;
    vx_widget *color = create(f.root, VX_WIDGET_COLOR_PICKER, "Accent color");
    vx_ui_window_update(f.win);
    vx_a11y_node *n = vx_widget_a11y_node(color);
    VX_CHECK(value(n) == "Blue #3366FF");
    VX_CHECK(vx_widget_get_value(color) == static_cast<double>(0x3366FF));
    key(f.win, VX_KEY_TAB);
    key(f.win, VX_KEY_ENTER);
    VX_CHECK(vx_widget_is_open(color));
    VX_CHECK(label(focused(f.win)) == "Blue");
    key(f.win, VX_KEY_HOME);
    VX_CHECK(label(focused(f.win)) == "Red");
    key(f.win, VX_KEY_UP);
    VX_CHECK(label(focused(f.win)) == "Black");
    key(f.win, VX_KEY_RIGHT);
    VX_CHECK(label(focused(f.win)) == "Dark gray");
    key(f.win, VX_KEY_SPACE);
    VX_CHECK(!vx_widget_is_open(color));
    VX_CHECK(value(n) == "Dark gray #444444");
    vx_color got{};
    VX_CHECK_EQ(vx_color_picker_get_color(color, &got), VX_OK);
    VX_CHECK(got.r > 0.26f && got.r < 0.27f && got.a == 1.0f);
    VX_CHECK_EQ(vx_color_picker_set_color(color, vx_color{1.0f, 0.5f, 0.0f, 0.3f}), VX_OK);
    VX_CHECK(value(n) == "#FF8000");
    a11y_do(f.win, n, VX_A11Y_ACTION_SET_VALUE, "#00FF00");
    VX_CHECK(vx_widget_get_value(color) == static_cast<double>(0x00FF00));
    a11y_do(f.win, n, VX_A11Y_ACTION_SET_VALUE, "Teal");
    VX_CHECK(value(n) == "Teal #00897B");
}

// Destroying open popups, focused widgets and whole windows mid-interaction
// leaves no dangling state (ASan checks the rest).
void test_teardown() {
    Fixture f;
    vx_widget *bar = create(f.root, VX_WIDGET_MENU_BAR);
    vx_widget *menu = nullptr;
    vx_menu_bar_add_menu(bar, "&Edit", &menu);
    vx_menu_add_item(menu, "&Undo", VX_KEY_Z, VX_MOD_CTRL, 0, nullptr);
    vx_widget *date = create(f.root, VX_WIDGET_DATE_PICKER);
    vx_widget *b = create(f.root, VX_WIDGET_BUTTON, "B");
    vx_widget_set_tooltip(b, "tip");
    vx_ui_window_update(f.win);
    alt_key(f.win, VX_KEY_E);
    VX_CHECK(vx_widget_is_open(menu));
    vx_widget_destroy(bar); // with its open menu
    vx_ui_window_update(f.win);
    key(f.win, VX_KEY_Z, VX_MOD_CTRL);
    vx_widget_focus(date);
    key(f.win, VX_KEY_F4);
    VX_CHECK(vx_widget_is_open(date));
    vx_widget_destroy(date);
    vx_ui_window_update(f.win);
    vx_widget_focus(b);
    key(f.win, VX_KEY_TAB); // shows the tooltip
    vx_widget_destroy(b);
    vx_ui_window_update(f.win);
    // A window full of pack widgets is destroyed with the app.
    vx_widget *tabs = create(f.root, VX_WIDGET_TAB_VIEW);
    vx_widget *page = nullptr;
    vx_tab_view_add_page(tabs, "One", &page);
    create(page, VX_WIDGET_TABLE);
    create(page, VX_WIDGET_TREE_VIEW);
    create(page, VX_WIDGET_SPLITTER);
    create(page, VX_WIDGET_COLOR_PICKER);
    create(page, VX_WIDGET_SPIN_BOX);
    create(page, VX_WIDGET_TEXT_AREA);
    vx_ui_window_update(f.win);
}

} // namespace

int main() {
    test_a11y_navigation_api();
    test_progress_bar();
    test_tooltip();
    test_tab_view();
    test_tree_view();
    test_tree_view_virtualized();
    test_menu_bar();
    test_menu_access_key_underlines();
    test_modal_dims_in_place();
    test_spin_box();
    test_text_area();
    test_table();
    test_splitter();
    test_image();
    test_date_picker();
    test_color_picker();
    test_teardown();
    VX_TEST_MAIN_END();
}
