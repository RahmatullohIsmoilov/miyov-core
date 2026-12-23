// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Phase 4 widget pack on the headless backend: every pack widget driven
// only by keyboard events (plus a few clicks), with its accessibility
// nodes checked the way a screen reader would see them: roles, labels,
// values, states, levels, positions, table indexes and the focused node.
// Uses only public headers.

#include "mv_test.hpp"

#include <miyov/miyov.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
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

void key_event(mv_ui_window *w, uint32_t keycode, bool pressed, uint32_t mods) {
    mv_event e = make(MV_EVENT_KEY);
    e.data.key.keycode = keycode;
    e.data.key.pressed = pressed;
    e.data.key.modifiers = mods;
    mv_ui_window_dispatch_event(w, &e);
}

void key(mv_ui_window *w, uint32_t keycode, uint32_t mods = 0) {
    key_event(w, keycode, true, mods);
    key_event(w, keycode, false, mods);
    mv_ui_window_update(w);
}

// Alt+key as a keyboard sends it: Alt down, the key, Alt up.
void alt_key(mv_ui_window *w, uint32_t keycode) {
    key_event(w, MV_KEY_LEFT_ALT, true, MV_MOD_ALT);
    key_event(w, keycode, true, MV_MOD_ALT);
    key_event(w, keycode, false, MV_MOD_ALT);
    key_event(w, MV_KEY_LEFT_ALT, false, 0);
    mv_ui_window_update(w);
}

void alt_tap(mv_ui_window *w) {
    key_event(w, MV_KEY_LEFT_ALT, true, MV_MOD_ALT);
    key_event(w, MV_KEY_LEFT_ALT, false, 0);
    mv_ui_window_update(w);
}

void type_text(mv_ui_window *w, const char *s) {
    mv_event e = make(MV_EVENT_TEXT_INPUT);
    std::snprintf(e.data.text.utf8, sizeof(e.data.text.utf8), "%s", s);
    mv_ui_window_dispatch_event(w, &e);
    mv_ui_window_update(w);
}

void click(mv_ui_window *w, mv_point p, uint32_t clicks = 1) {
    mv_event m = make(MV_EVENT_MOUSE_MOVE);
    m.data.mouse.position = p;
    mv_ui_window_dispatch_event(w, &m);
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

mv_rect frame_of(mv_widget *w) {
    mv_rect f{};
    mv_widget_get_frame(w, &f);
    return f;
}

// ---- accessibility helpers ------------------------------------------------------

std::string label(const mv_a11y_node *n) {
    char buf[256] = {0};
    if (n != nullptr) {
        mv_a11y_node_get_label(n, buf, sizeof(buf));
    }
    return buf;
}

std::string value(const mv_a11y_node *n) {
    char buf[256] = {0};
    if (n != nullptr) {
        mv_a11y_node_get_value(n, buf, sizeof(buf));
    }
    return buf;
}

uint32_t role(const mv_a11y_node *n) { return n != nullptr ? mv_a11y_node_get_role(n) : 0xFFFFFFFFU; }
uint32_t state(const mv_a11y_node *n) { return n != nullptr ? mv_a11y_node_get_state(n) : 0U; }

mv_a11y_node *focused(mv_ui_window *w) {
    mv_a11y_tree *t = mv_ui_window_a11y_tree(w);
    return mv_a11y_tree_find(t, mv_a11y_tree_get_focus(t));
}

// Depth-first: every node with `r` under `n`.
void collect(mv_a11y_node *n, uint32_t r, std::vector<mv_a11y_node *> &out) {
    for (size_t i = 0; i < mv_a11y_node_child_count(n); ++i) {
        mv_a11y_node *c = mv_a11y_node_child_at(n, i);
        if (mv_a11y_node_get_role(c) == r) {
            out.push_back(c);
        }
        collect(c, r, out);
    }
}

std::vector<mv_a11y_node *> nodes(mv_widget *w, uint32_t r) {
    std::vector<mv_a11y_node *> out;
    collect(mv_widget_a11y_node(w), r, out);
    return out;
}

// A menu's items, plain and checkable, in order.
std::vector<mv_a11y_node *> menu_items(mv_widget *menu) {
    std::vector<mv_a11y_node *> out;
    mv_a11y_node *m = mv_widget_a11y_node(menu);
    for (size_t i = 0; i < mv_a11y_node_child_count(m); ++i) {
        mv_a11y_node *c = mv_a11y_node_child_at(m, i);
        if (mv_a11y_node_get_role(c) == MV_A11Y_ROLE_MENU_ITEM ||
            mv_a11y_node_get_role(c) == MV_A11Y_ROLE_MENU_ITEM_CHECKBOX) {
            out.push_back(c);
        }
    }
    return out;
}

// What a test asks an assistive technology to do.
void a11y_do(mv_ui_window *w, mv_a11y_node *target, uint32_t action, const char *val = nullptr) {
    mv_a11y_action_request r{};
    r.struct_size = sizeof(r);
    r.action = action;
    r.target = mv_a11y_node_get_id(target);
    r.value_utf8 = val;
    MV_CHECK_EQ(mv_a11y_tree_dispatch_action(mv_ui_window_a11y_tree(w), &r), MV_OK);
    mv_ui_window_update(w);
}

struct Counter {
    int activate = 0;
    int change = 0;
    int close = 0;
    double last_value = -100.0;
};

void on_any(mv_widget *w, uint32_t signal, void *userdata) {
    auto *c = static_cast<Counter *>(userdata);
    if (signal == MV_WIDGET_EVENT_ACTIVATE) {
        ++c->activate;
        c->last_value = mv_widget_get_value(w);
    } else if (signal == MV_WIDGET_EVENT_CHANGE) {
        ++c->change;
    } else if (signal == MV_WIDGET_EVENT_CLOSE) {
        ++c->close;
    }
}

void connect_all(mv_widget *w, Counter *c) {
    for (uint32_t s = MV_WIDGET_EVENT_ACTIVATE; s <= MV_WIDGET_EVENT_CLOSE; ++s) {
        MV_CHECK_EQ(mv_widget_connect(w, s, on_any, c, nullptr), MV_OK);
    }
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

    explicit Fixture(int32_t width = 900, int32_t height = 900) {
        mv_app_desc ad{};
        ad.struct_size = sizeof(ad);
        ad.name = "test_widget_pack";
        ad.chrome = MV_CHROME_WIN11;
        MV_CHECK_EQ(mv_app_create(&ad, &app), MV_OK);
        mv_ui_window_desc wd{};
        wd.struct_size = sizeof(wd);
        wd.title = "Widget pack test";
        wd.width = width;
        wd.height = height;
        wd.chrome = MV_CHROME_APP_DEFAULT;
        MV_CHECK_EQ(mv_ui_window_create(app, &wd, &win), MV_OK);
        root = mv_ui_window_root(win);
    }
    ~Fixture() { mv_app_destroy(app); }
    Fixture(const Fixture &) = delete;
    Fixture &operator=(const Fixture &) = delete;
};

// ---- tests ----------------------------------------------------------------------

void test_a11y_navigation_api() {
    mv_a11y_tree *t = nullptr;
    MV_CHECK_EQ(mv_a11y_tree_create(&t), MV_OK);
    mv_a11y_node *root = mv_a11y_tree_root(t);
    mv_a11y_node *a = nullptr;
    mv_a11y_node *b = nullptr;
    MV_CHECK_EQ(mv_a11y_node_add_child(root, MV_A11Y_ROLE_TREE, &a), MV_OK);
    MV_CHECK_EQ(mv_a11y_node_add_child(a, MV_A11Y_ROLE_TREE_ITEM, &b), MV_OK);
    MV_CHECK(mv_a11y_tree_find(t, mv_a11y_node_get_id(b)) == b);
    MV_CHECK(mv_a11y_tree_find(t, 0xFFFFFFF0ULL) == nullptr);
    MV_CHECK(mv_a11y_node_parent(b) == a);
    MV_CHECK(mv_a11y_node_parent(root) == nullptr);
    MV_CHECK_EQ(mv_a11y_node_child_count(a), 1U);
    MV_CHECK(mv_a11y_node_child_at(a, 0) == b);
    MV_CHECK(mv_a11y_node_child_at(a, 1) == nullptr);
    MV_CHECK(mv_a11y_tree_find(nullptr, 1) == nullptr);
    MV_CHECK_EQ(mv_a11y_node_child_count(nullptr), 0U);
    mv_a11y_tree_destroy(t);
}

void test_progress_bar() {
    Fixture f;
    mv_widget *bar = create(f.root, MV_WIDGET_PROGRESS_BAR, "Download");
    mv_ui_window_update(f.win);
    mv_a11y_node *n = mv_widget_a11y_node(bar);
    MV_CHECK_EQ(role(n), static_cast<uint32_t>(MV_A11Y_ROLE_PROGRESS_BAR));
    MV_CHECK(label(n) == "Download");
    MV_CHECK((state(n) & MV_A11Y_STATE_FOCUSABLE) == 0U); // not in the Tab ring
    MV_CHECK_EQ(mv_widget_set_value(bar, 45.0), MV_OK);
    MV_CHECK(value(n) == "45%");
    double v = 0.0;
    MV_CHECK_EQ(mv_a11y_node_get_numeric_value(n, &v), MV_OK);
    MV_CHECK(v == 45.0);
    MV_CHECK_EQ(mv_widget_set_range(bar, 0.0, 10.0, 0.0), MV_OK);
    MV_CHECK(mv_widget_get_value(bar) == 10.0); // clamped
    MV_CHECK(value(n) == "100%");
    MV_CHECK(frame_of(bar).width > 100.0f);
    mv_ui_window_focus_next(f.win, false);
    MV_CHECK(mv_ui_window_get_focus(f.win) == nullptr);
}

void test_tooltip() {
    Fixture f;
    mv_widget *button = create(f.root, MV_WIDGET_BUTTON, "Save");
    MV_CHECK_EQ(mv_widget_set_tooltip(button, "Save the document (Ctrl+S)"), MV_OK);
    mv_ui_window_update(f.win);
    MV_CHECK_EQ(mv_widget_child_count(button), 1U);
    mv_widget *tip = mv_widget_child_at(button, 0);
    MV_CHECK_EQ(mv_widget_get_kind(tip), static_cast<uint32_t>(MV_WIDGET_TOOLTIP));
    // Accessible description of the button, before it is ever shown.
    char desc[128] = {0};
    mv_a11y_node_get_description(mv_widget_a11y_node(button), desc, sizeof(desc));
    MV_CHECK(std::string(desc) == "Save the document (Ctrl+S)");
    MV_CHECK(!mv_widget_is_open(tip));
    MV_CHECK((state(mv_widget_a11y_node(tip)) & MV_A11Y_STATE_HIDDEN) != 0U);
    // Keyboard focus shows it at once; Escape hides it; focus stays.
    key(f.win, MV_KEY_TAB);
    MV_CHECK(mv_ui_window_get_focus(f.win) == button);
    MV_CHECK(mv_widget_is_open(tip));
    MV_CHECK((state(mv_widget_a11y_node(tip)) & MV_A11Y_STATE_HIDDEN) == 0U);
    MV_CHECK(label(mv_widget_a11y_node(tip)) == "Save the document (Ctrl+S)");
    const mv_rect bf = frame_of(button);
    const mv_rect tf = frame_of(tip);
    MV_CHECK(tf.y >= bf.y + bf.height); // below the button
    key(f.win, MV_KEY_ESCAPE);
    MV_CHECK(!mv_widget_is_open(tip));
    MV_CHECK(mv_ui_window_get_focus(f.win) == button);
    // Tooltips take no space and no Tab stop.
    key(f.win, MV_KEY_TAB);
    MV_CHECK(mv_ui_window_get_focus(f.win) == button);
    // Removing it clears the description.
    MV_CHECK_EQ(mv_widget_set_tooltip(button, nullptr), MV_OK);
    MV_CHECK_EQ(mv_widget_child_count(button), 0U);
    mv_a11y_node_get_description(mv_widget_a11y_node(button), desc, sizeof(desc));
    MV_CHECK(std::string(desc).empty());
}

void test_tab_view() {
    Fixture f;
    Counter c;
    mv_widget *tabs = create(f.root, MV_WIDGET_TAB_VIEW, "Settings");
    connect_all(tabs, &c);
    mv_widget *general = nullptr;
    mv_widget *network = nullptr;
    mv_widget *about = nullptr;
    MV_CHECK_EQ(mv_tab_view_add_page(tabs, "General", &general), MV_OK);
    MV_CHECK_EQ(mv_tab_view_add_page(tabs, "Network", &network), MV_OK);
    MV_CHECK_EQ(mv_tab_view_add_page(tabs, "About", &about), MV_OK);
    mv_widget *name = create(general, MV_WIDGET_TEXT_INPUT);
    mv_widget *proxy = create(network, MV_WIDGET_CHECKBOX, "Use proxy");
    create(about, MV_WIDGET_LABEL, "MiyovUI");
    mv_ui_window_update(f.win);
    MV_CHECK(mv_widget_get_value(tabs) == 0.0);
    MV_CHECK(mv_widget_is_visible(general) && !mv_widget_is_visible(network));

    const std::vector<mv_a11y_node *> lists = nodes(tabs, MV_A11Y_ROLE_TAB_LIST);
    const std::vector<mv_a11y_node *> tab_nodes = nodes(tabs, MV_A11Y_ROLE_TAB);
    const std::vector<mv_a11y_node *> panels = nodes(tabs, MV_A11Y_ROLE_TAB_PANEL);
    MV_CHECK_EQ(lists.size(), 1U);
    MV_CHECK_EQ(tab_nodes.size(), 3U);
    MV_CHECK_EQ(panels.size(), 3U);
    MV_CHECK(label(tab_nodes[1]) == "Network");
    MV_CHECK((state(tab_nodes[0]) & MV_A11Y_STATE_SELECTED) != 0U);
    MV_CHECK((state(panels[1]) & MV_A11Y_STATE_HIDDEN) != 0U);

    // Tab reaches the strip, then the current page's widgets only.
    key(f.win, MV_KEY_TAB);
    MV_CHECK(mv_ui_window_get_focus(f.win) == tabs);
    MV_CHECK(focused(f.win) == tab_nodes[0]);
    key(f.win, MV_KEY_TAB);
    MV_CHECK(mv_ui_window_get_focus(f.win) == name);
    key(f.win, MV_KEY_TAB);
    MV_CHECK(mv_ui_window_get_focus(f.win) == tabs); // wrapped: proxy is hidden

    // Arrows on the strip.
    key(f.win, MV_KEY_RIGHT);
    MV_CHECK(mv_widget_get_value(tabs) == 1.0);
    MV_CHECK(mv_widget_is_visible(network) && !mv_widget_is_visible(general));
    MV_CHECK(focused(f.win) == tab_nodes[1]);
    MV_CHECK((state(tab_nodes[1]) & MV_A11Y_STATE_SELECTED) != 0U);
    key(f.win, MV_KEY_END);
    MV_CHECK(mv_widget_get_value(tabs) == 2.0);
    key(f.win, MV_KEY_RIGHT); // wraps
    MV_CHECK(mv_widget_get_value(tabs) == 0.0);
    key(f.win, MV_KEY_LEFT);
    MV_CHECK(mv_widget_get_value(tabs) == 2.0);
    key(f.win, MV_KEY_HOME);
    MV_CHECK(mv_widget_get_value(tabs) == 0.0);

    // Ctrl+Tab from inside a page; focus inside a hidden page moves to the strip.
    mv_widget_focus(name);
    key(f.win, MV_KEY_TAB, MV_MOD_CTRL);
    MV_CHECK(mv_widget_get_value(tabs) == 1.0);
    MV_CHECK(mv_ui_window_get_focus(f.win) == tabs);
    mv_widget_focus(proxy);
    key(f.win, MV_KEY_PAGE_DOWN, MV_MOD_CTRL);
    MV_CHECK(mv_widget_get_value(tabs) == 2.0);
    key(f.win, MV_KEY_TAB, MV_MOD_CTRL | MV_MOD_SHIFT);
    MV_CHECK(mv_widget_get_value(tabs) == 1.0);
    key(f.win, MV_KEY_PAGE_UP, MV_MOD_CTRL);
    MV_CHECK(mv_widget_get_value(tabs) == 0.0);
    MV_CHECK(c.change >= 8);

    // Screen reader click on a tab; renaming a page renames its tab.
    a11y_do(f.win, tab_nodes[2], MV_A11Y_ACTION_CLICK);
    MV_CHECK(mv_widget_get_value(tabs) == 2.0);
    mv_widget_set_text(about, "Info");
    mv_ui_window_update(f.win);
    MV_CHECK(label(nodes(tabs, MV_A11Y_ROLE_TAB)[2]) == "Info");
    // Clicking a tab.
    const mv_rect tf = frame_of(tabs);
    click(f.win, mv_point{tf.x + 20.0f, tf.y + 10.0f});
    MV_CHECK(mv_widget_get_value(tabs) == 0.0);
}

void test_tree_view() {
    Fixture f;
    Counter c;
    mv_widget *tree = create(f.root, MV_WIDGET_TREE_VIEW, "Files");
    connect_all(tree, &c);
    uint32_t docs = 0;
    uint32_t pics = 0;
    uint32_t readme = 0;
    uint32_t a = 0;
    uint32_t b = 0;
    MV_CHECK_EQ(mv_tree_view_add_node(tree, 0, "Documents", &docs), MV_OK);
    MV_CHECK_EQ(mv_tree_view_add_node(tree, 0, "Pictures", &pics), MV_OK);
    MV_CHECK_EQ(mv_tree_view_add_node(tree, 0, "readme.txt", &readme), MV_OK);
    MV_CHECK_EQ(mv_tree_view_add_node(tree, docs, "a.txt", &a), MV_OK);
    MV_CHECK_EQ(mv_tree_view_add_node(tree, docs, "b.txt", &b), MV_OK);
    MV_CHECK_EQ(mv_tree_view_add_node(tree, 999, "x", nullptr), MV_ERROR_NOT_FOUND);
    MV_CHECK(docs != 0 && a != docs);
    MV_CHECK_EQ(mv_tree_view_node_count(tree), 5U);
    mv_ui_window_update(f.win);
    MV_CHECK_EQ(role(mv_widget_a11y_node(tree)), static_cast<uint32_t>(MV_A11Y_ROLE_TREE));
    std::vector<mv_a11y_node *> items = nodes(tree, MV_A11Y_ROLE_TREE_ITEM);
    MV_CHECK_EQ(items.size(), 3U); // collapsed: top level only
    MV_CHECK(label(items[0]) == "Documents");
    MV_CHECK((state(items[0]) & MV_A11Y_STATE_EXPANDABLE) != 0U);
    MV_CHECK((state(items[0]) & MV_A11Y_STATE_EXPANDED) == 0U);
    MV_CHECK((state(items[2]) & MV_A11Y_STATE_EXPANDABLE) == 0U);
    MV_CHECK_EQ(mv_a11y_node_get_level(items[0]), 1U);

    key(f.win, MV_KEY_TAB);
    MV_CHECK(mv_ui_window_get_focus(f.win) == tree);
    key(f.win, MV_KEY_DOWN);
    MV_CHECK(mv_widget_get_value(tree) == static_cast<double>(docs));
    MV_CHECK(label(focused(f.win)) == "Documents");
    key(f.win, MV_KEY_RIGHT); // expands
    MV_CHECK(mv_tree_view_is_expanded(tree, docs));
    items = nodes(tree, MV_A11Y_ROLE_TREE_ITEM);
    MV_CHECK_EQ(items.size(), 5U);
    MV_CHECK((state(items[0]) & MV_A11Y_STATE_EXPANDED) != 0U);
    key(f.win, MV_KEY_RIGHT); // first child
    MV_CHECK(mv_widget_get_value(tree) == static_cast<double>(a));
    mv_a11y_node *fa = focused(f.win);
    MV_CHECK(label(fa) == "a.txt");
    MV_CHECK_EQ(mv_a11y_node_get_level(fa), 2U);
    key(f.win, MV_KEY_DOWN);
    MV_CHECK(mv_widget_get_value(tree) == static_cast<double>(b));
    key(f.win, MV_KEY_LEFT); // to the parent
    MV_CHECK(mv_widget_get_value(tree) == static_cast<double>(docs));
    key(f.win, MV_KEY_LEFT); // collapses
    MV_CHECK(!mv_tree_view_is_expanded(tree, docs));
    MV_CHECK_EQ(nodes(tree, MV_A11Y_ROLE_TREE_ITEM).size(), 3U);
    key(f.win, MV_KEY_END);
    MV_CHECK(mv_widget_get_value(tree) == static_cast<double>(readme));
    key(f.win, MV_KEY_ENTER);
    MV_CHECK_EQ(c.activate, 1);
    key(f.win, MV_KEY_HOME);
    MV_CHECK(mv_widget_get_value(tree) == static_cast<double>(docs));
    type_text(f.win, "*"); // expands all siblings (only Documents has children)
    MV_CHECK(mv_tree_view_is_expanded(tree, docs));

    // Collapsing hides the selection: it moves to the collapsed node.
    mv_widget_set_value(tree, static_cast<double>(b));
    MV_CHECK_EQ(mv_tree_view_set_expanded(tree, docs, false), MV_OK);
    MV_CHECK(mv_widget_get_value(tree) == static_cast<double>(docs));

    // A screen reader expands and collapses.
    items = nodes(tree, MV_A11Y_ROLE_TREE_ITEM);
    a11y_do(f.win, items[0], MV_A11Y_ACTION_EXPAND);
    MV_CHECK(mv_tree_view_is_expanded(tree, docs));
    items = nodes(tree, MV_A11Y_ROLE_TREE_ITEM);
    a11y_do(f.win, items[0], MV_A11Y_ACTION_COLLAPSE);
    MV_CHECK(!mv_tree_view_is_expanded(tree, docs));

    // Text, removal and scroll_to (expands ancestors).
    char buf[32];
    MV_CHECK_EQ(mv_tree_view_get_node_text(tree, b, buf, sizeof(buf)), 5U);
    MV_CHECK(std::string(buf) == "b.txt");
    MV_CHECK_EQ(mv_tree_view_set_node_text(tree, b, "c.txt"), MV_OK);
    MV_CHECK_EQ(mv_tree_view_scroll_to(tree, b), MV_OK);
    MV_CHECK(mv_tree_view_is_expanded(tree, docs));
    MV_CHECK_EQ(mv_tree_view_remove_node(tree, docs), MV_OK);
    MV_CHECK_EQ(mv_tree_view_node_count(tree), 2U);
    MV_CHECK_EQ(mv_tree_view_remove_node(tree, a), MV_ERROR_NOT_FOUND);
    MV_CHECK_EQ(mv_tree_view_clear(tree), MV_OK);
    MV_CHECK_EQ(mv_tree_view_node_count(tree), 0U);
    mv_ui_window_update(f.win);
    MV_CHECK(nodes(tree, MV_A11Y_ROLE_TREE_ITEM).empty());
}

void test_tree_view_virtualized() {
    Fixture f;
    mv_widget *tree = create(f.root, MV_WIDGET_TREE_VIEW, "Big");
    uint32_t first = 0;
    for (int i = 0; i < 200; ++i) {
        uint32_t id = 0;
        char t[32];
        std::snprintf(t, sizeof(t), "Folder %d", i + 1);
        MV_CHECK_EQ(mv_tree_view_add_node(tree, 0, t, &id), MV_OK);
        if (i == 0) {
            first = id;
        }
        for (int j = 0; j < 100; ++j) {
            std::snprintf(t, sizeof(t), "File %d", j + 1);
            mv_tree_view_add_node(tree, id, t, nullptr);
        }
        mv_tree_view_set_expanded(tree, id, true);
    }
    mv_ui_window_update(f.win);
    MV_CHECK_EQ(mv_tree_view_node_count(tree), 20200U);
    const size_t shown_items = nodes(tree, MV_A11Y_ROLE_TREE_ITEM).size();
    MV_CHECK(shown_items > 3U && shown_items < 40U); // one screenful, not 20,200
    mv_widget_focus(tree);
    key(f.win, MV_KEY_END);
    mv_a11y_node *last = focused(f.win);
    MV_CHECK(label(last) == "File 100");
    MV_CHECK_EQ(mv_a11y_node_get_level(last), 2U);
    key(f.win, MV_KEY_HOME);
    MV_CHECK(mv_widget_get_value(tree) == static_cast<double>(first));
    MV_CHECK(nodes(tree, MV_A11Y_ROLE_TREE_ITEM).size() <= shown_items + 1U);
}

void test_menu_bar() {
    Fixture f;
    Counter file_c;
    Counter view_c;
    mv_widget *bar = create(f.root, MV_WIDGET_MENU_BAR);
    mv_widget *input = create(f.root, MV_WIDGET_TEXT_INPUT);
    mv_widget *file = nullptr;
    mv_widget *view = nullptr;
    MV_CHECK_EQ(mv_menu_bar_add_menu(bar, "&File", &file), MV_OK);
    MV_CHECK_EQ(mv_menu_bar_add_menu(bar, "&View", &view), MV_OK);
    connect_all(file, &file_c);
    connect_all(view, &view_c);
    uint32_t i_new = 0;
    uint32_t i_save = 0;
    uint32_t i_sep = 0;
    uint32_t i_quit = 0;
    uint32_t i_wrap = 0;
    uint32_t i_off = 0;
    MV_CHECK_EQ(mv_menu_add_item(file, "&New", MV_KEY_N, MV_MOD_CTRL, 0, &i_new), MV_OK);
    MV_CHECK_EQ(mv_menu_add_item(file, "&Save", MV_KEY_S, MV_MOD_CTRL, 0, &i_save), MV_OK);
    MV_CHECK_EQ(mv_menu_add_separator(file, &i_sep), MV_OK);
    MV_CHECK_EQ(mv_menu_add_item(file, "E&xit", MV_KEY_Q, MV_MOD_CTRL, 0, &i_quit), MV_OK);
    MV_CHECK_EQ(mv_menu_add_item(view, "&Word wrap", 0, 0, MV_MENU_ITEM_CHECKABLE, &i_wrap), MV_OK);
    MV_CHECK_EQ(mv_menu_add_item(view, "&Offline", MV_KEY_O, MV_MOD_CTRL | MV_MOD_SHIFT, MV_MENU_ITEM_DISABLED, &i_off),
                MV_OK);
    MV_CHECK_EQ(mv_menu_add_item(view, "x", 0, 0, 99, nullptr), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK(i_sep == 2 && i_quit == 3);
    mv_ui_window_update(f.win);

    // The bar: MENU_BAR with one expandable MENU_ITEM per menu.
    MV_CHECK_EQ(role(mv_widget_a11y_node(bar)), static_cast<uint32_t>(MV_A11Y_ROLE_MENU_BAR));
    std::vector<mv_a11y_node *> titles;
    mv_a11y_node *bn = mv_widget_a11y_node(bar);
    for (size_t i = 0; i < mv_a11y_node_child_count(bn); ++i) {
        if (role(mv_a11y_node_child_at(bn, i)) == MV_A11Y_ROLE_MENU_ITEM) {
            titles.push_back(mv_a11y_node_child_at(bn, i));
        }
    }
    MV_CHECK_EQ(titles.size(), 2U);
    MV_CHECK(label(titles[0]) == "File");
    char ak[8] = {0};
    mv_a11y_node_get_access_key(titles[0], ak, sizeof(ak));
    MV_CHECK(std::string(ak) == "Alt+F");
    MV_CHECK((state(titles[0]) & MV_A11Y_STATE_EXPANDABLE) != 0U);

    // Not in the Tab ring.
    key(f.win, MV_KEY_TAB);
    MV_CHECK(mv_ui_window_get_focus(f.win) == input);

    // Alt+F opens File; the first item is the focused node, with its shortcut.
    alt_key(f.win, MV_KEY_F);
    MV_CHECK(mv_widget_is_open(file));
    MV_CHECK((state(titles[0]) & MV_A11Y_STATE_EXPANDED) != 0U);
    mv_a11y_node *fn = focused(f.win);
    MV_CHECK(label(fn) == "New");
    MV_CHECK_EQ(role(fn), static_cast<uint32_t>(MV_A11Y_ROLE_MENU_ITEM));
    char sc[32] = {0};
    mv_a11y_node_get_keyboard_shortcut(fn, sc, sizeof(sc));
    MV_CHECK(std::string(sc) == "Ctrl+N");
    mv_a11y_node_get_access_key(fn, ak, sizeof(ak));
    MV_CHECK(std::string(ak) == "N");
    MV_CHECK_EQ(nodes(file, MV_A11Y_ROLE_MENU_ITEM).size(), 3U); // the separator is not an item
    // Down skips the separator; Up wraps.
    key(f.win, MV_KEY_DOWN);
    MV_CHECK(label(focused(f.win)) == "Save");
    key(f.win, MV_KEY_DOWN);
    MV_CHECK(label(focused(f.win)) == "Exit");
    key(f.win, MV_KEY_DOWN);
    MV_CHECK(label(focused(f.win)) == "New");
    // Right moves to View; its disabled item is skipped.
    key(f.win, MV_KEY_RIGHT);
    MV_CHECK(!mv_widget_is_open(file) && mv_widget_is_open(view));
    MV_CHECK(label(focused(f.win)) == "Word wrap");
    key(f.win, MV_KEY_DOWN);
    MV_CHECK(label(focused(f.win)) == "Word wrap");
    std::vector<mv_a11y_node *> vitems = menu_items(view);
    // Word wrap is checkable: screen readers read "check box menu item, not checked".
    MV_CHECK_EQ(mv_a11y_node_get_role(vitems[0]), static_cast<uint32_t>(MV_A11Y_ROLE_MENU_ITEM_CHECKBOX));
    MV_CHECK_EQ(mv_a11y_node_get_role(vitems[1]), static_cast<uint32_t>(MV_A11Y_ROLE_MENU_ITEM));
    MV_CHECK((state(vitems[1]) & MV_A11Y_STATE_DISABLED) != 0U);
    // Enter toggles the check and closes; focus returns.
    key(f.win, MV_KEY_ENTER);
    MV_CHECK(!mv_widget_is_open(view));
    MV_CHECK_EQ(view_c.activate, 1);
    MV_CHECK(view_c.last_value == static_cast<double>(i_wrap));
    MV_CHECK(mv_menu_is_item_checked(view, i_wrap));
    MV_CHECK(mv_ui_window_get_focus(f.win) == input);
    // Mnemonic inside an open menu.
    alt_key(f.win, MV_KEY_F);
    key(f.win, MV_KEY_S);
    MV_CHECK(!mv_widget_is_open(file));
    MV_CHECK(file_c.last_value == static_cast<double>(i_save));
    // Escape closes, F10 opens the first menu, Alt tap closes it again.
    key(f.win, MV_KEY_F10);
    MV_CHECK(mv_widget_is_open(file));
    key(f.win, MV_KEY_ESCAPE);
    MV_CHECK(!mv_widget_is_open(file));
    MV_CHECK(mv_ui_window_get_focus(f.win) == input);
    alt_tap(f.win);
    MV_CHECK(mv_widget_is_open(file));
    alt_tap(f.win);
    MV_CHECK(!mv_widget_is_open(file));
    // Item shortcuts work with the menus closed (after the focused widget).
    const int before = file_c.activate;
    key(f.win, MV_KEY_N, MV_MOD_CTRL);
    MV_CHECK_EQ(file_c.activate, before + 1);
    MV_CHECK(file_c.last_value == static_cast<double>(i_new));
    // A disabled item's shortcut does nothing.
    const int vbefore = view_c.activate;
    key(f.win, MV_KEY_O, MV_MOD_CTRL | MV_MOD_SHIFT);
    MV_CHECK_EQ(view_c.activate, vbefore);
    MV_CHECK_EQ(mv_menu_set_item_enabled(view, i_off, true), MV_OK);
    key(f.win, MV_KEY_O, MV_MOD_CTRL | MV_MOD_SHIFT);
    MV_CHECK_EQ(view_c.activate, vbefore + 1);
    MV_CHECK_EQ(mv_menu_set_item_checked(view, i_wrap, false), MV_OK);
    MV_CHECK(!mv_menu_is_item_checked(view, i_wrap));
    MV_CHECK_EQ(mv_menu_set_item_checked(view, 99, true), MV_ERROR_INVALID_ARGUMENT);

    // Screen reader: expand a title, click an item.
    a11y_do(f.win, titles[1], MV_A11Y_ACTION_EXPAND);
    MV_CHECK(mv_widget_is_open(view));
    vitems = menu_items(view);
    MV_CHECK((state(vitems[0]) & MV_A11Y_STATE_CHECKED) == 0U);
    a11y_do(f.win, vitems[0], MV_A11Y_ACTION_CLICK);
    MV_CHECK(mv_menu_is_item_checked(view, i_wrap));
    MV_CHECK(!mv_widget_is_open(view));

    // Mouse: click a title, slide to the next, click an item.
    const mv_rect bf = frame_of(bar);
    click(f.win, mv_point{bf.x + 12.0f, bf.y + bf.height * 0.5f});
    MV_CHECK(mv_widget_is_open(file));
    mv_event m = make(MV_EVENT_MOUSE_MOVE);
    m.data.mouse.position = mv_point{bf.x + 70.0f, bf.y + bf.height * 0.5f};
    mv_ui_window_dispatch_event(f.win, &m);
    mv_ui_window_update(f.win);
    MV_CHECK(mv_widget_is_open(view) && !mv_widget_is_open(file));
    click(f.win, mv_point{bf.x + 70.0f, bf.y + bf.height * 0.5f}); // the open title closes it
    MV_CHECK(!mv_widget_is_open(view));

    // A MENU as a context menu.
    mv_widget *ctx = create(f.root, MV_WIDGET_MENU);
    mv_menu_add_item(ctx, "&Copy", 0, 0, 0, nullptr);
    MV_CHECK_EQ(mv_widget_set_context_menu(input, ctx), MV_OK);
    mv_widget_focus(input);
    key(f.win, MV_KEY_F10, MV_MOD_SHIFT);
    MV_CHECK(mv_widget_is_open(ctx));
    MV_CHECK(label(focused(f.win)) == "Copy");
    key(f.win, MV_KEY_ESCAPE);
    MV_CHECK(!mv_widget_is_open(ctx));
}

// Pixels of `r` (logical) as the software canvas last presented them.
std::vector<uint8_t> grab(mv_ui_window *w, mv_rect r, float logical_width) {
    const uint8_t *px = nullptr;
    int32_t cw = 0;
    int32_t ch = 0;
    MV_CHECK_EQ(mv_canvas_read_pixels(mv_ui_window_canvas(w), &px, &cw, &ch), MV_OK);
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

// A label that layout first measured in no room at all (basis 0) is drawn on
// one line when it gets the room, like the same label anywhere else.
void test_label_in_splitter() {
    Fixture f;
    mv_widget *plain = create(f.root, MV_WIDGET_LABEL, "The other side.");
    mv_widget *splitter = create(f.root, MV_WIDGET_SPLITTER);
    create(splitter, MV_WIDGET_LABEL, "One side.");
    mv_widget *pane = create(splitter, MV_WIDGET_LABEL, "The other side.");
    mv_ui_window_update(f.win);
    const mv_rect at = frame_of(plain);
    const mv_rect in_pane = frame_of(pane);
    MV_CHECK(in_pane.width > at.width);
    const std::vector<uint8_t> want = grab(f.win, at, 900.0f);
    MV_CHECK(!want.empty());
    MV_CHECK(want == grab(f.win, mv_rect{in_pane.x, in_pane.y, at.width, at.height}, 900.0f));
}

// Access-key underlines are drawn the native way: hidden until Alt is held
// or a menu is used from the keyboard. The access keys work either way.
void test_menu_access_key_underlines() {
    Fixture f;
    mv_widget *bar = create(f.root, MV_WIDGET_MENU_BAR);
    create(f.root, MV_WIDGET_TEXT_INPUT);
    mv_widget *file = nullptr;
    MV_CHECK_EQ(mv_menu_bar_add_menu(bar, "&File", &file), MV_OK);
    MV_CHECK_EQ(mv_menu_add_item(file, "&New", MV_KEY_N, MV_MOD_CTRL, 0, nullptr), MV_OK);
    MV_CHECK_EQ(mv_menu_add_item(file, "&Save", MV_KEY_S, MV_MOD_CTRL, 0, nullptr), MV_OK);
    mv_ui_window_update(f.win);
    MV_CHECK(!mv_window_access_keys_always_underlined(mv_ui_window_native(f.win))); // headless
    const mv_rect bf = frame_of(bar);
    const std::vector<uint8_t> plain = grab(f.win, bf, 900.0f);
    MV_CHECK(!plain.empty());

    // Holding Alt shows them; letting go (without a tap) hides them again.
    key_event(f.win, MV_KEY_LEFT_ALT, true, MV_MOD_ALT);
    mv_ui_window_update(f.win);
    MV_CHECK(grab(f.win, bf, 900.0f) != plain);
    key_event(f.win, MV_KEY_LEFT_SHIFT, true, MV_MOD_ALT | MV_MOD_SHIFT); // Alt+Shift: not a tap
    key_event(f.win, MV_KEY_LEFT_SHIFT, false, MV_MOD_ALT);
    key_event(f.win, MV_KEY_LEFT_ALT, false, 0);
    mv_ui_window_update(f.win);
    MV_CHECK(!mv_widget_is_open(file));
    MV_CHECK(grab(f.win, bf, 900.0f) == plain);

    // Opened by mouse: no underlines until a key is used in the menu.
    click(f.win, mv_point{bf.x + 12.0f, bf.y + bf.height * 0.5f});
    MV_CHECK(mv_widget_is_open(file));
    const mv_rect mf = frame_of(file);
    mv_event m = make(MV_EVENT_MOUSE_MOVE);
    m.data.mouse.position = mv_point{mf.x + 40.0f, mf.y + 12.0f}; // hover New
    mv_ui_window_dispatch_event(f.win, &m);
    mv_ui_window_update(f.win);
    const std::vector<uint8_t> by_mouse = grab(f.win, mf, 900.0f);
    MV_CHECK(label(focused(f.win)) == "New");
    key(f.win, MV_KEY_HOME); // still New, now from the keyboard
    MV_CHECK(label(focused(f.win)) == "New");
    MV_CHECK(grab(f.win, mf, 900.0f) != by_mouse);
    // Escape closes the menu and the underlines go with it.
    key(f.win, MV_KEY_ESCAPE);
    MV_CHECK(!mv_widget_is_open(file));
    m.data.mouse.position = mv_point{bf.x + bf.width + 300.0f, bf.y + 300.0f};
    mv_ui_window_dispatch_event(f.win, &m);
    mv_ui_window_update(f.win);
    MV_CHECK(grab(f.win, bf, 900.0f) == plain);

    // Opened from the keyboard (Alt+F, F10): underlines stay while it is open.
    alt_key(f.win, MV_KEY_F);
    MV_CHECK(mv_widget_is_open(file));
    const std::vector<uint8_t> by_keys = grab(f.win, mf, 900.0f);
    MV_CHECK(by_keys != by_mouse);
    key(f.win, MV_KEY_N); // the access key still chooses New
    MV_CHECK(!mv_widget_is_open(file));
    mv_ui_window_update(f.win);
    MV_CHECK(grab(f.win, bf, 900.0f) == plain);
    key(f.win, MV_KEY_F10);
    MV_CHECK(mv_widget_is_open(file));
    MV_CHECK(grab(f.win, mf, 900.0f) == by_keys);
    // A click outside closes it; the bar is plain again.
    click(f.win, mv_point{bf.x + bf.width + 300.0f, bf.y + 300.0f});
    MV_CHECK(!mv_widget_is_open(file));
    MV_CHECK(grab(f.win, bf, 900.0f) == plain);

    // Losing focus while Alt is down (Alt+Tab) drops the underlines.
    key_event(f.win, MV_KEY_LEFT_ALT, true, MV_MOD_ALT);
    mv_ui_window_update(f.win);
    MV_CHECK(grab(f.win, bf, 900.0f) != plain);
    mv_event fo = make(MV_EVENT_FOCUS);
    fo.data.focus.focused = false;
    mv_ui_window_dispatch_event(f.win, &fo);
    fo.data.focus.focused = true;
    mv_ui_window_dispatch_event(f.win, &fo);
    mv_ui_window_update(f.win);
    MV_CHECK(grab(f.win, bf, 900.0f) == plain);
}

// A modal that opens dims what is already on screen and repaints only
// what changed under it: the frame must match a full repaint pixel for pixel.
void test_modal_dims_in_place() {
    Fixture f(700, 900);
    mv_widget *input = create(f.root, MV_WIDGET_TEXT_INPUT, "Name");
    create(f.root, MV_WIDGET_BUTTON, "Save");
    for (int i = 0; i < 30; ++i) {
        create(f.root, MV_WIDGET_LABEL, "Changes are kept until you close the window.");
    }
    mv_widget *modal = create(f.root, MV_WIDGET_MODAL, "Discard changes?");
    create(modal, MV_WIDGET_LABEL, "Your edits will be lost.");
    mv_widget *ok = create(modal, MV_WIDGET_BUTTON, "Discard");
    mv_widget_focus(input);
    key(f.win, MV_KEY_TAB); // keyboard focus: the ring is drawn
    key(f.win, MV_KEY_TAB, MV_MOD_SHIFT);
    MV_CHECK(mv_ui_window_get_focus(f.win) == input);
    const mv_rect all{0.0f, 0.0f, 700.0f, 900.0f};
    for (int round = 0; round < 3; ++round) {
        MV_CHECK_EQ(mv_widget_open(modal, nullptr), MV_OK);
        mv_ui_window_update(f.win);
        MV_CHECK(mv_ui_window_get_focus(f.win) == ok); // focus moved: the ring under it is gone
        mv_ui_frame_stats st{};
        st.struct_size = sizeof(st);
        MV_CHECK_EQ(mv_ui_window_get_frame_stats(f.win, &st), MV_OK);
        const std::vector<uint8_t> in_place = grab(f.win, all, 700.0f);
        // Repaint everything and compare.
        mv_widget_invalidate(f.root);
        mv_ui_window_update(f.win);
        mv_ui_frame_stats full{};
        full.struct_size = sizeof(full);
        MV_CHECK_EQ(mv_ui_window_get_frame_stats(f.win, &full), MV_OK);
        MV_CHECK(st.last_widgets_painted < full.last_widgets_painted); // fewer widgets drawn
        const std::vector<uint8_t> repainted = grab(f.win, all, 700.0f);
        MV_CHECK(!in_place.empty() && in_place == repainted);
        key(f.win, MV_KEY_ESCAPE);
        MV_CHECK(!mv_widget_is_open(modal));
        MV_CHECK(mv_ui_window_get_focus(f.win) == input);
    }
}

void test_spin_box() {
    Fixture f;
    Counter c;
    mv_widget *spin = create(f.root, MV_WIDGET_NUMBER_INPUT, "Quantity");
    mv_widget *next = create(f.root, MV_WIDGET_BUTTON, "Next");
    connect_all(spin, &c);
    MV_CHECK_EQ(mv_widget_set_range(spin, 0.0, 20.0, 0.5), MV_OK);
    mv_ui_window_update(f.win);
    mv_a11y_node *n = mv_widget_a11y_node(spin);
    MV_CHECK_EQ(role(n), static_cast<uint32_t>(MV_A11Y_ROLE_SPIN_BUTTON));
    MV_CHECK(label(n) == "Quantity");
    MV_CHECK(value(n) == "0.0");
    key(f.win, MV_KEY_TAB);
    MV_CHECK(mv_ui_window_get_focus(f.win) == spin);
    key(f.win, MV_KEY_UP);
    MV_CHECK(mv_widget_get_value(spin) == 0.5);
    MV_CHECK(value(n) == "0.5");
    key(f.win, MV_KEY_PAGE_UP);
    MV_CHECK(mv_widget_get_value(spin) == 5.5);
    key(f.win, MV_KEY_END);
    MV_CHECK(mv_widget_get_value(spin) == 20.0);
    key(f.win, MV_KEY_UP); // clamped
    MV_CHECK(mv_widget_get_value(spin) == 20.0);
    key(f.win, MV_KEY_HOME);
    MV_CHECK(mv_widget_get_value(spin) == 0.0);
    // Typing replaces the number; Enter commits; values snap to the step.
    type_text(f.win, "7");
    type_text(f.win, ",");
    type_text(f.win, "3");
    MV_CHECK(mv_widget_get_value(spin) == 0.0); // not yet
    key(f.win, MV_KEY_ENTER);
    MV_CHECK(mv_widget_get_value(spin) == 7.5);
    type_text(f.win, "abc"); // not a number: ignored
    type_text(f.win, "99");
    key(f.win, MV_KEY_ESCAPE); // reverts
    MV_CHECK(mv_widget_get_value(spin) == 7.5);
    type_text(f.win, "3");
    key(f.win, MV_KEY_BACKSPACE);
    type_text(f.win, "4");
    key(f.win, MV_KEY_TAB); // leaving commits
    MV_CHECK(mv_ui_window_get_focus(f.win) == next);
    MV_CHECK(mv_widget_get_value(spin) == 4.0);
    mv_widget_focus(spin);
    // Assistive technology.
    a11y_do(f.win, n, MV_A11Y_ACTION_INCREMENT);
    MV_CHECK(mv_widget_get_value(spin) == 4.5);
    a11y_do(f.win, n, MV_A11Y_ACTION_SET_VALUE, "12");
    MV_CHECK(mv_widget_get_value(spin) == 12.0);
    double v = 0.0;
    mv_a11y_node_get_numeric_value(n, &v);
    MV_CHECK(v == 12.0);
    MV_CHECK(c.change >= 8);
    // The arrow buttons.
    const mv_rect sf = frame_of(spin);
    click(f.win, mv_point{sf.x + sf.width - 6.0f, sf.y + 4.0f});
    MV_CHECK(mv_widget_get_value(spin) == 12.5);
    click(f.win, mv_point{sf.x + sf.width - 6.0f, sf.y + sf.height - 4.0f});
    MV_CHECK(mv_widget_get_value(spin) == 12.0);
}

void test_text_area() {
    Fixture f;
    Counter c;
    mv_widget *area = create(f.root, MV_WIDGET_TEXT_AREA);
    mv_widget_set_accessible_label(area, "Notes");
    connect_all(area, &c);
    mv_ui_window_update(f.win);
    mv_a11y_node *n = mv_widget_a11y_node(area);
    MV_CHECK_EQ(role(n), static_cast<uint32_t>(MV_A11Y_ROLE_MULTILINE_TEXT_INPUT));
    key(f.win, MV_KEY_TAB);
    MV_CHECK(mv_ui_window_get_focus(f.win) == area);
    type_text(f.win, "Hello");
    key(f.win, MV_KEY_ENTER);
    type_text(f.win, "world");
    char buf[128];
    mv_widget_get_text(area, buf, sizeof(buf));
    MV_CHECK(std::string(buf) == "Hello\nworld");
    MV_CHECK(value(n) == "Hello\nworld");
    MV_CHECK_EQ(mv_a11y_node_get_text_run_count(n), 2U); // one per line
    {
        // The first run gained the "\n" when Enter split the paragraph:
        // after it (run 0, character 6) is the start of "world".
        mv_a11y_action_request sel{};
        sel.struct_size = sizeof(sel);
        sel.action = MV_A11Y_ACTION_SET_TEXT_SELECTION;
        sel.target = mv_a11y_node_get_id(n);
        sel.anchor = mv_a11y_text_position{0, 6};
        sel.focus = mv_a11y_text_position{0, 6};
        MV_CHECK_EQ(mv_a11y_tree_dispatch_action(mv_ui_window_a11y_tree(f.win), &sel), MV_OK);
        mv_ui_window_update(f.win);
        type_text(f.win, "X");
        mv_widget_get_text(area, buf, sizeof(buf));
        MV_CHECK(std::string(buf) == "Hello\nXworld");
        key(f.win, MV_KEY_BACKSPACE);
        key(f.win, MV_KEY_END, MV_MOD_CTRL);
    }
    mv_a11y_text_position anchor{};
    mv_a11y_text_position focus{};
    MV_CHECK_EQ(mv_a11y_node_get_text_selection(n, &anchor, &focus), MV_OK);
    MV_CHECK(focus.run == 1 && focus.character == 5);
    // Up moves to the first line; Home to its start.
    key(f.win, MV_KEY_UP);
    key(f.win, MV_KEY_HOME);
    mv_a11y_node_get_text_selection(n, &anchor, &focus);
    MV_CHECK(focus.run == 0 && focus.character == 0);
    // Shift+End selects "Hello"; typing replaces it.
    key(f.win, MV_KEY_END, MV_MOD_SHIFT);
    mv_a11y_node_get_text_selection(n, &anchor, &focus);
    MV_CHECK(anchor.character == 0 && focus.character == 5 && focus.run == 0);
    type_text(f.win, "Bye");
    mv_widget_get_text(area, buf, sizeof(buf));
    MV_CHECK(std::string(buf) == "Bye\nworld");
    // Undo and redo.
    key(f.win, MV_KEY_Z, MV_MOD_CTRL);
    mv_widget_get_text(area, buf, sizeof(buf));
    MV_CHECK(std::string(buf) == "Hello\nworld");
    key(f.win, MV_KEY_Y, MV_MOD_CTRL);
    mv_widget_get_text(area, buf, sizeof(buf));
    MV_CHECK(std::string(buf) == "Bye\nworld");
    // Ctrl+End, Backspace.
    key(f.win, MV_KEY_END, MV_MOD_CTRL);
    key(f.win, MV_KEY_BACKSPACE);
    mv_widget_get_text(area, buf, sizeof(buf));
    MV_CHECK(std::string(buf) == "Bye\nworl");
    // Tab is not trapped.
    mv_widget *after = create(f.root, MV_WIDGET_BUTTON, "After");
    mv_widget_focus(area);
    key(f.win, MV_KEY_TAB);
    MV_CHECK(mv_ui_window_get_focus(f.win) == after);
    // Assistive technology sets the value and the selection.
    a11y_do(f.win, n, MV_A11Y_ACTION_SET_VALUE, "one\ntwo\nthree");
    MV_CHECK_EQ(mv_a11y_node_get_text_run_count(n), 3U);
    mv_a11y_action_request r{};
    r.struct_size = sizeof(r);
    r.action = MV_A11Y_ACTION_SET_TEXT_SELECTION;
    r.target = mv_a11y_node_get_id(n);
    r.anchor = mv_a11y_text_position{1, 0};
    r.focus = mv_a11y_text_position{1, 3};
    MV_CHECK_EQ(mv_a11y_tree_dispatch_action(mv_ui_window_a11y_tree(f.win), &r), MV_OK);
    mv_ui_window_update(f.win);
    mv_widget_focus(area);
    type_text(f.win, "2");
    mv_widget_get_text(area, buf, sizeof(buf));
    MV_CHECK(std::string(buf) == "one\n2\nthree");
    // Long text wraps and scrolls; the caret stays visible.
    std::string longtext;
    for (int i = 0; i < 60; ++i) {
        longtext += "Line of text number " + std::to_string(i) + "\n";
    }
    mv_widget_set_text(area, longtext.c_str());
    mv_ui_window_update(f.win);
    MV_CHECK(mv_a11y_node_get_text_run_count(n) >= 60U);
    MV_CHECK(c.change >= 6);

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
    mv_widget_set_size(area, 300.0f, 200.0f);
    mv_widget_set_text(area, doc.c_str());
    mv_ui_window_update(f.win);
    MV_CHECK(mv_a11y_node_get_text_run_count(n) >= 401U);
    mv_widget_focus(area);
    key(f.win, MV_KEY_HOME, MV_MOD_CTRL);
    mv_a11y_node_get_text_selection(n, &anchor, &focus);
    MV_CHECK(focus.run == 0 && focus.character == 0);
    // Down twice: the wrapped second line of paragraph 0, then paragraph 1.
    key(f.win, MV_KEY_DOWN);
    mv_a11y_node_get_text_selection(n, &anchor, &focus);
    MV_CHECK_EQ(focus.run, 1U);
    key(f.win, MV_KEY_DOWN);
    mv_a11y_node_get_text_selection(n, &anchor, &focus);
    MV_CHECK_EQ(focus.run, 2U);
    key(f.win, MV_KEY_HOME);
    type_text(f.win, "X");
    mv_widget_get_text(area, buf, sizeof(buf));
    const std::string first = doc.substr(0, doc.find('\n') + 1);
    MV_CHECK(std::string(buf).substr(0, first.size() + 12) == first + "XParagraph 1");
    // Left at a paragraph start goes to the end of the previous one, Right back.
    key(f.win, MV_KEY_BACKSPACE);
    key(f.win, MV_KEY_LEFT);
    key(f.win, MV_KEY_UP);
    key(f.win, MV_KEY_DOWN);
    key(f.win, MV_KEY_RIGHT);
    type_text(f.win, "Y");
    mv_widget_get_text(area, buf, sizeof(buf));
    MV_CHECK(std::string(buf).substr(0, first.size() + 12) == first + "YParagraph 1");
    key(f.win, MV_KEY_BACKSPACE);
    // Ctrl+End reaches the last paragraph; Up goes to the one before it.
    key(f.win, MV_KEY_END, MV_MOD_CTRL);
    mv_a11y_node_get_text_selection(n, &anchor, &focus);
    const uint32_t runs = mv_a11y_node_get_text_run_count(n);
    MV_CHECK(focus.run + 1 == runs && focus.character == 4);
    key(f.win, MV_KEY_UP);
    mv_a11y_node_get_text_selection(n, &anchor, &focus);
    MV_CHECK(focus.run + 1 < runs);
    // Page Up all the way back to the top.
    for (int i = 0; i < 400 && !(focus.run == 0 && focus.character == 0); ++i) {
        key(f.win, MV_KEY_PAGE_UP);
        mv_a11y_node_get_text_selection(n, &anchor, &focus);
    }
    MV_CHECK(focus.run == 0 && focus.character == 0);
    // Select across paragraphs and delete.
    key(f.win, MV_KEY_DOWN, MV_MOD_SHIFT);
    key(f.win, MV_KEY_DOWN, MV_MOD_SHIFT);
    key(f.win, MV_KEY_DELETE);
    mv_widget_get_text(area, buf, sizeof(buf));
    MV_CHECK(std::string(buf).rfind("Paragraph 1 ", 0) == 0);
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
    mv_widget *table = create(f.root, MV_WIDGET_TABLE, "Files");
    connect_all(table, &c);
    MV_CHECK_EQ(mv_table_add_column(table, "Name", 0.0f), MV_OK);
    MV_CHECK_EQ(mv_table_add_column(table, "Size", 100.0f), MV_OK);
    MV_CHECK_EQ(mv_table_add_column(table, "Kind", 0.0f), MV_OK);
    MV_CHECK_EQ(mv_table_column_count(table), 3U);
    MV_CHECK_EQ(mv_table_set_source(table, 100000, cell, nullptr), MV_OK);
    mv_ui_window_update(f.win);
    mv_a11y_node *n = mv_widget_a11y_node(table);
    MV_CHECK_EQ(role(n), static_cast<uint32_t>(MV_A11Y_ROLE_TABLE));
    const std::vector<mv_a11y_node *> headers = nodes(table, MV_A11Y_ROLE_COLUMN_HEADER);
    MV_CHECK_EQ(headers.size(), 3U);
    MV_CHECK(label(headers[1]) == "Size");
    const std::vector<mv_a11y_node *> rows = nodes(table, MV_A11Y_ROLE_ROW);
    MV_CHECK(rows.size() > 3U && rows.size() < 40U); // virtualized
    const size_t cells = nodes(table, MV_A11Y_ROLE_CELL).size();
    MV_CHECK_EQ(cells, (rows.size() - 1U) * 3U); // the header row has no cells
    key(f.win, MV_KEY_TAB);
    key(f.win, MV_KEY_DOWN);
    MV_CHECK(mv_widget_get_value(table) == 0.0);
    mv_a11y_node *fc = focused(f.win);
    MV_CHECK_EQ(role(fc), static_cast<uint32_t>(MV_A11Y_ROLE_CELL));
    MV_CHECK(label(fc) == "file1");
    uint32_t ri = 0;
    uint32_t ci = 0;
    MV_CHECK_EQ(mv_a11y_node_get_table_index(fc, &ri, &ci), MV_OK);
    MV_CHECK(ri == 1U && ci == 0U); // row 0 is the header
    key(f.win, MV_KEY_RIGHT);
    MV_CHECK_EQ(mv_table_current_column(table), 1U);
    MV_CHECK(label(focused(f.win)) == "3 KB");
    key(f.win, MV_KEY_END);
    MV_CHECK(label(focused(f.win)) == "Folder");
    key(f.win, MV_KEY_HOME);
    MV_CHECK_EQ(mv_table_current_column(table), 0U);
    key(f.win, MV_KEY_END, MV_MOD_CTRL);
    MV_CHECK(mv_widget_get_value(table) == 99999.0);
    fc = focused(f.win);
    MV_CHECK(label(fc) == "file100000");
    mv_a11y_node_get_table_index(fc, &ri, &ci);
    MV_CHECK_EQ(ri, 100000U);
    key(f.win, MV_KEY_PAGE_UP);
    MV_CHECK(mv_widget_get_value(table) < 99999.0);
    key(f.win, MV_KEY_HOME, MV_MOD_CTRL);
    MV_CHECK(mv_widget_get_value(table) == 0.0);
    key(f.win, MV_KEY_ENTER);
    MV_CHECK_EQ(c.activate, 1);
    MV_CHECK(nodes(table, MV_A11Y_ROLE_ROW).size() <= rows.size() + 1U);
    MV_CHECK_EQ(mv_table_scroll_to(table, 5000), MV_OK);
    MV_CHECK_EQ(mv_table_scroll_to(table, 100000), MV_ERROR_INVALID_ARGUMENT);
    mv_widget_set_value(table, 2.0);
    MV_CHECK(mv_widget_get_value(table) == 2.0);
}

void test_splitter() {
    Fixture f;
    mv_widget *split = create(f.root, MV_WIDGET_SPLITTER, "Sidebar");
    mv_widget_set_size(split, 600.0f, 300.0f);
    mv_widget *left = create(split, MV_WIDGET_LIST_VIEW);
    mv_widget *right = create(split, MV_WIDGET_TEXT_AREA);
    mv_ui_window_update(f.win);
    const mv_rect lf = frame_of(left);
    const mv_rect rf = frame_of(right);
    MV_CHECK(lf.width > 250.0f && lf.width < 300.0f); // half, less the divider
    MV_CHECK(rf.x > lf.x + lf.width);
    std::vector<mv_a11y_node *> div = nodes(split, MV_A11Y_ROLE_SPLITTER);
    MV_CHECK_EQ(div.size(), 1U);
    {
        // A position set before the first layout is kept, not clamped to 0.
        mv_widget *early = create(f.root, MV_WIDGET_SPLITTER, "Early");
        mv_widget_set_value(early, 150.0);
        mv_widget_set_size(early, 500.0f, 100.0f);
        mv_widget *a = create(early, MV_WIDGET_BUTTON, "A");
        create(early, MV_WIDGET_BUTTON, "B");
        mv_ui_window_update(f.win);
        MV_CHECK_EQ(mv_widget_get_value(early), 150.0);
        MV_CHECK(frame_of(a).width > 149.0f && frame_of(a).width < 151.0f);
        mv_widget_destroy(early);
        mv_ui_window_update(f.win);
    }
    key(f.win, MV_KEY_TAB);
    MV_CHECK(mv_ui_window_get_focus(f.win) == split);
    MV_CHECK(focused(f.win) == div[0]);
    const double start = mv_widget_get_value(split);
    key(f.win, MV_KEY_RIGHT);
    MV_CHECK(mv_widget_get_value(split) == start + 10.0);
    key(f.win, MV_KEY_LEFT, MV_MOD_SHIFT);
    MV_CHECK(mv_widget_get_value(split) == start + 9.0);
    MV_CHECK(frame_of(left).width == static_cast<float>(start + 9.0));
    key(f.win, MV_KEY_ENTER); // collapse
    MV_CHECK(mv_widget_get_value(split) == 0.0);
    MV_CHECK(frame_of(left).width == 0.0f);
    key(f.win, MV_KEY_ENTER); // restore
    MV_CHECK(mv_widget_get_value(split) == start + 9.0);
    double v = 0.0;
    mv_a11y_node_get_numeric_value(div[0], &v);
    MV_CHECK(v == start + 9.0);
    a11y_do(f.win, div[0], MV_A11Y_ACTION_SET_VALUE, "200");
    MV_CHECK(mv_widget_get_value(split) == 200.0);
    // Vertical.
    MV_CHECK_EQ(mv_splitter_set_vertical(split, true), MV_OK);
    mv_widget_set_value(split, 100.0);
    mv_ui_window_update(f.win);
    MV_CHECK(frame_of(left).height == 100.0f);
    MV_CHECK(frame_of(right).y > frame_of(left).y + 100.0f);
    // Tab goes on into the panes.
    key(f.win, MV_KEY_TAB);
    MV_CHECK(mv_ui_window_get_focus(f.win) == left);
}

void test_image() {
    Fixture f;
    mv_widget *img = create(f.root, MV_WIDGET_IMAGE, "A red and blue checkerboard");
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
    MV_CHECK_EQ(mv_image_set_pixels(img, 64, 32, 64 * 4, px.data(), false), MV_OK);
    mv_ui_window_update(f.win);
    MV_CHECK_EQ(role(mv_widget_a11y_node(img)), static_cast<uint32_t>(MV_A11Y_ROLE_IMAGE));
    MV_CHECK(label(mv_widget_a11y_node(img)) == "A red and blue checkerboard");
    mv_rect fr = frame_of(img);
    MV_CHECK(fr.width == 64.0f && fr.height == 32.0f); // natural size
    MV_CHECK_EQ(mv_image_set_pixels(img, 64, 32, 10, px.data(), false), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_image_set_pixels(img, 64, 32, 256, nullptr, false), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_image_set_fit(img, 9), MV_ERROR_INVALID_ARGUMENT);
    for (uint32_t fit = MV_IMAGE_FIT_CONTAIN; fit <= MV_IMAGE_FIT_NONE; ++fit) {
        MV_CHECK_EQ(mv_image_set_fit(img, fit), MV_OK);
        mv_widget_set_size(img, 200.0f, 50.0f);
        MV_CHECK_EQ(mv_ui_window_update(f.win), MV_OK);
    }
    mv_ui_window_focus_next(f.win, false);
    MV_CHECK(mv_ui_window_get_focus(f.win) == nullptr); // images are not Tab stops
    MV_CHECK_EQ(mv_image_set_pixels(img, 0, 0, 0, nullptr, false), MV_OK); // cleared
    mv_ui_window_update(f.win);
}

void test_date_picker() {
    Fixture f;
    Counter c;
    mv_widget *date = create(f.root, MV_WIDGET_DATE_PICKER, "Due date");
    connect_all(date, &c);
    int32_t y = 0;
    uint32_t m = 0;
    uint32_t d = 0;
    MV_CHECK_EQ(mv_date_picker_get_date(date, &y, &m, &d), MV_OK);
    MV_CHECK(y >= 2024 && m >= 1 && m <= 12 && d >= 1); // today
    MV_CHECK_EQ(mv_date_picker_set_date(date, 2026, 2, 30), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_date_picker_set_date(date, 2026, 12, 15), MV_OK);
    MV_CHECK(mv_widget_get_value(date) == 20802.0); // days since 1970-01-01
    mv_ui_window_update(f.win);
    mv_a11y_node *n = mv_widget_a11y_node(date);
    MV_CHECK_EQ(role(n), static_cast<uint32_t>(MV_A11Y_ROLE_COMBO_BOX));
    MV_CHECK(value(n) == "2026-12-15");
    key(f.win, MV_KEY_TAB);
    key(f.win, MV_KEY_DOWN, MV_MOD_ALT);
    MV_CHECK(mv_widget_is_open(date));
    MV_CHECK((state(n) & MV_A11Y_STATE_EXPANDED) != 0U);
    std::vector<mv_a11y_node *> grids = nodes(date, MV_A11Y_ROLE_GRID);
    MV_CHECK_EQ(grids.size(), 1U);
    MV_CHECK(label(grids[0]) == "December 2026");
    MV_CHECK_EQ(nodes(date, MV_A11Y_ROLE_GRID_CELL).size(), 42U);
    mv_a11y_node *fc = focused(f.win);
    MV_CHECK(label(fc) == "Tuesday 15 December 2026");
    uint32_t ri = 0;
    uint32_t ci = 0;
    mv_a11y_node_get_table_index(fc, &ri, &ci);
    MV_CHECK(ci == 1U); // Tuesday: Monday first
    key(f.win, MV_KEY_RIGHT);
    MV_CHECK(label(focused(f.win)) == "Wednesday 16 December 2026");
    key(f.win, MV_KEY_DOWN);
    MV_CHECK(label(focused(f.win)) == "Wednesday 23 December 2026");
    key(f.win, MV_KEY_END);
    MV_CHECK(label(focused(f.win)) == "Sunday 27 December 2026");
    key(f.win, MV_KEY_HOME);
    MV_CHECK(label(focused(f.win)) == "Monday 21 December 2026");
    key(f.win, MV_KEY_PAGE_DOWN);
    MV_CHECK(label(focused(f.win)) == "Thursday 21 January 2027");
    MV_CHECK(label(nodes(date, MV_A11Y_ROLE_GRID)[0]) == "January 2027");
    key(f.win, MV_KEY_PAGE_UP, MV_MOD_SHIFT);
    MV_CHECK(label(focused(f.win)) == "Wednesday 21 January 2026");
    MV_CHECK(mv_widget_get_value(date) == 20802.0); // not chosen yet
    key(f.win, MV_KEY_ENTER);
    MV_CHECK(!mv_widget_is_open(date));
    MV_CHECK_EQ(mv_date_picker_get_date(date, &y, &m, &d), MV_OK);
    MV_CHECK(y == 2026 && m == 1 && d == 21);
    MV_CHECK(value(n) == "2026-01-21");
    MV_CHECK(mv_ui_window_get_focus(f.win) == date);
    // Escape discards; closed arrows change the day.
    key(f.win, MV_KEY_F4);
    key(f.win, MV_KEY_RIGHT);
    key(f.win, MV_KEY_ESCAPE);
    MV_CHECK(!mv_widget_is_open(date));
    mv_date_picker_get_date(date, &y, &m, &d);
    MV_CHECK(d == 21);
    key(f.win, MV_KEY_DOWN);
    mv_date_picker_get_date(date, &y, &m, &d);
    MV_CHECK(d == 22);
    // Leap years.
    MV_CHECK_EQ(mv_date_picker_set_date(date, 2024, 2, 29), MV_OK);
    MV_CHECK_EQ(mv_date_picker_set_date(date, 2100, 2, 29), MV_ERROR_INVALID_ARGUMENT);
    // Assistive technology types an ISO date.
    a11y_do(f.win, n, MV_A11Y_ACTION_SET_VALUE, "2030-07-04");
    mv_date_picker_get_date(date, &y, &m, &d);
    MV_CHECK(y == 2030 && m == 7 && d == 4);
    MV_CHECK(c.change >= 4);
}

void test_color_picker() {
    Fixture f;
    mv_widget *color = create(f.root, MV_WIDGET_COLOR_PICKER, "Accent color");
    mv_ui_window_update(f.win);
    mv_a11y_node *n = mv_widget_a11y_node(color);
    MV_CHECK(value(n) == "Blue #3366FF");
    MV_CHECK(mv_widget_get_value(color) == static_cast<double>(0x3366FF));
    key(f.win, MV_KEY_TAB);
    key(f.win, MV_KEY_ENTER);
    MV_CHECK(mv_widget_is_open(color));
    MV_CHECK(label(focused(f.win)) == "Blue");
    key(f.win, MV_KEY_HOME);
    MV_CHECK(label(focused(f.win)) == "Red");
    key(f.win, MV_KEY_UP);
    MV_CHECK(label(focused(f.win)) == "Black");
    key(f.win, MV_KEY_RIGHT);
    MV_CHECK(label(focused(f.win)) == "Dark gray");
    key(f.win, MV_KEY_SPACE);
    MV_CHECK(!mv_widget_is_open(color));
    MV_CHECK(value(n) == "Dark gray #444444");
    mv_color got{};
    MV_CHECK_EQ(mv_color_picker_get_color(color, &got), MV_OK);
    MV_CHECK(got.r > 0.26f && got.r < 0.27f && got.a == 1.0f);
    MV_CHECK_EQ(mv_color_picker_set_color(color, mv_color{1.0f, 0.5f, 0.0f, 0.3f}), MV_OK);
    MV_CHECK(value(n) == "#FF8000");
    a11y_do(f.win, n, MV_A11Y_ACTION_SET_VALUE, "#00FF00");
    MV_CHECK(mv_widget_get_value(color) == static_cast<double>(0x00FF00));
    a11y_do(f.win, n, MV_A11Y_ACTION_SET_VALUE, "Teal");
    MV_CHECK(value(n) == "Teal #00897B");
}

// Destroying open popups, focused widgets and whole windows mid-interaction
// leaves no dangling state (ASan checks the rest).
void test_teardown() {
    Fixture f;
    mv_widget *bar = create(f.root, MV_WIDGET_MENU_BAR);
    mv_widget *menu = nullptr;
    mv_menu_bar_add_menu(bar, "&Edit", &menu);
    mv_menu_add_item(menu, "&Undo", MV_KEY_Z, MV_MOD_CTRL, 0, nullptr);
    mv_widget *date = create(f.root, MV_WIDGET_DATE_PICKER);
    mv_widget *b = create(f.root, MV_WIDGET_BUTTON, "B");
    mv_widget_set_tooltip(b, "tip");
    mv_ui_window_update(f.win);
    alt_key(f.win, MV_KEY_E);
    MV_CHECK(mv_widget_is_open(menu));
    mv_widget_destroy(bar); // with its open menu
    mv_ui_window_update(f.win);
    key(f.win, MV_KEY_Z, MV_MOD_CTRL);
    mv_widget_focus(date);
    key(f.win, MV_KEY_F4);
    MV_CHECK(mv_widget_is_open(date));
    mv_widget_destroy(date);
    mv_ui_window_update(f.win);
    mv_widget_focus(b);
    key(f.win, MV_KEY_TAB); // shows the tooltip
    mv_widget_destroy(b);
    mv_ui_window_update(f.win);
    // A window full of pack widgets is destroyed with the app.
    mv_widget *tabs = create(f.root, MV_WIDGET_TAB_VIEW);
    mv_widget *page = nullptr;
    mv_tab_view_add_page(tabs, "One", &page);
    create(page, MV_WIDGET_TABLE);
    create(page, MV_WIDGET_TREE_VIEW);
    create(page, MV_WIDGET_SPLITTER);
    create(page, MV_WIDGET_COLOR_PICKER);
    create(page, MV_WIDGET_SPIN_BOX);
    create(page, MV_WIDGET_TEXT_AREA);
    mv_ui_window_update(f.win);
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
    test_label_in_splitter();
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
    MV_TEST_MAIN_END();
}
