// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2), Phase 6: the widget inspector.
//
// A window of its own (built from ordinary widgets) showing a target
// window's widget tree and the selected widget's properties, with the
// selection's bounds outlined in the target. It has no timer: the target
// tells it when it painted (inspector_target_changed), and the inspector
// then refreshes once, after the frame, through one posted task. The tree is
// rebuilt only when the target's widgets were added or removed; the
// properties are re-read every time.

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

namespace miyov::ui {

const char *widget_kind_name(uint32_t kind) {
    static const char *const kNames[] = {
        "Custom",      "Column",     "Row",       "Button",    "Label",      "TextInput",  "ScrollView",
        "ListView",    "Checkbox",   "Toggle",    "Slider",    "Dropdown",   "Modal",      "ContextMenu",
        "RadioGroup",  "TabView",    "ProgressBar", "Tooltip", "TreeView",   "MenuBar",    "Menu",
        "SpinBox",     "TextArea",   "Splitter",  "Image",     "Table",      "DatePicker", "ColorPicker",
        "Toolbar",     "StatusBar",  "GroupBox",  "Card",      "Expander",   "Accordion",  "Hyperlink",
        "Spinner",     "Toast",      "Separator", "ComboBox",  "Calendar"};
    return kind < sizeof(kNames) / sizeof(kNames[0]) ? kNames[kind] : "Widget";
}

namespace {

const char *role_name(uint32_t role) {
    static const char *const kRoles[] = {
        "unknown",   "window",      "group",      "button",      "label",       "text input",  "checkbox",
        "switch",    "slider",      "list",       "list item",   "menu",        "menu item",   "dialog",
        "scroll view", "combo box", "multiline text input", "document", "radio button", "radio group",
        "tab list",  "tab",         "tab panel",  "progress bar", "tooltip",    "tree",        "tree item",
        "menu bar",  "spin button", "splitter",   "image",       "table",       "row",         "cell",
        "column header", "grid",    "grid cell",  "menu item checkbox", "toolbar", "status",   "link",
        "alert",     "separator",   "heading",    "list box",    "list box option"};
    return role < sizeof(kRoles) / sizeof(kRoles[0]) ? kRoles[role] : "?";
}

std::string short_text(const std::string &s, size_t max = 32) {
    std::string out;
    for (const char c : s) {
        out += c == '\n' ? ' ' : c;
    }
    if (out.size() > max) {
        size_t cut = max;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0U) == 0x80U) {
            --cut; // keep whole UTF-8 sequences
        }
        out = out.substr(0, cut) + "\xE2\x80\xA6";
    }
    return out;
}

std::string fmt(const char *f, double a, double b, double c, double d) {
    char buf[128];
    std::snprintf(buf, sizeof(buf), f, a, b, c, d);
    return buf;
}

std::string color_hex(mv_color c) {
    char buf[16];
    auto b = [](float v) { return static_cast<unsigned>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", b(c.r), b(c.g), b(c.b));
    return buf;
}

bool window_alive(const App &app, const UiWindow *w) {
    return w != nullptr && std::any_of(app.windows.begin(), app.windows.end(),
                                       [w](const std::unique_ptr<mv_ui_window> &p) { return p.get() == w; });
}

size_t count_widgets(const mv_widget *w) {
    size_t n = 1;
    for (const auto &c : w->children) {
        n += count_widgets(c.get());
    }
    return n;
}

} // namespace

struct Inspector {
    App *app = nullptr;
    UiWindow *target = nullptr;
    UiWindow *window = nullptr;
    mv_widget *tree = nullptr;
    mv_widget *props = nullptr;
    mv_widget *pick = nullptr;
    mv_widget *header = nullptr;
    mv_widget *selected = nullptr;
    std::unordered_map<uint32_t, mv_widget *> node_widget;
    std::unordered_map<const mv_widget *, uint32_t> widget_node;
    size_t widget_count = 0;
    bool picking = false;
    bool refresh_posted = false;
    bool rebuilding = false;
    bool closing = false;
    std::shared_ptr<int> life = std::make_shared<int>(0);

    void add_nodes(mv_widget *w, uint32_t parent) {
        if (w == nullptr) {
            return;
        }
        std::string label = widget_kind_name(w->kind);
        if (!w->text.empty()) {
            label += " \xE2\x80\x9C" + short_text(w->text) + "\xE2\x80\x9D";
        }
        if (!w->shown) {
            label += " (hidden)";
        }
        uint32_t id = 0;
        if (mv_tree_view_add_node(tree, parent, label.c_str(), &id) != MV_OK) {
            return;
        }
        node_widget[id] = w;
        widget_node[w] = id;
        for (auto &c : w->children) {
            add_nodes(c.get(), id);
        }
    }

    void rebuild_tree() {
        rebuilding = true;
        std::unordered_set<const mv_widget *> open;
        for (const auto &[node, w] : node_widget) {
            if (mv_tree_view_is_expanded(tree, node)) {
                open.insert(w);
            }
        }
        const bool first = node_widget.empty();
        mv_tree_view_clear(tree);
        node_widget.clear();
        widget_node.clear();
        if (target->root) {
            add_nodes(target->root.get(), 0);
        }
        for (const auto &[node, w] : node_widget) {
            if (open.count(w) != 0U || (first && w == target->root.get())) {
                mv_tree_view_set_expanded(tree, node, true);
            }
        }
        widget_count = target->root ? count_widgets(target->root.get()) : 0;
        if (selected != nullptr && widget_node.count(selected) != 0U) {
            mv_widget_set_value(tree, static_cast<double>(widget_node[selected]));
        }
        rebuilding = false;
    }

    void refresh_props() {
        std::string s;
        if (selected == nullptr) {
            s = "Select a widget in the tree, or Pick one in the window.";
        } else {
            mv_widget *w = selected;
            s += std::string(widget_kind_name(w->kind)) + "\n";
            if (!w->text.empty()) {
                s += "Text: " + short_text(w->text, 80) + "\n";
            }
            s += fmt("Bounds: x %.1f  y %.1f  w %.1f  h %.1f\n", w->frame.x, w->frame.y, w->frame.width,
                     w->frame.height);
            if (w->has_value()) {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "Value: %g\n", w->get_value());
                s += buf;
            }
            s += std::string("State: ") + (w->shown ? "visible" : "hidden") + ", " +
                 (w->enabled ? "enabled" : "disabled") + (w->window->focus == w ? ", focused" : "") + "\n";
            if (w->opacity < 1.0f || w->translation.x != 0.0f || w->translation.y != 0.0f) {
                char buf[96];
                std::snprintf(buf, sizeof(buf), "Opacity %.2f  translation %.1f, %.1f\n",
                              static_cast<double>(w->opacity), static_cast<double>(w->translation.x),
                              static_cast<double>(w->translation.y));
                s += buf;
            }
            if (w->a11y != nullptr) {
                char label[256];
                mv_a11y_node_get_label(w->a11y, label, sizeof(label));
                s += std::string("Accessibility: ") + role_name(mv_a11y_node_get_role(w->a11y));
                if (label[0] != '\0') {
                    s += " \xE2\x80\x9C" + short_text(label, 60) + "\xE2\x80\x9D";
                }
                s += "\n";
            } else {
                s += "Accessibility: none\n";
            }
            if (!w->style_name.empty()) {
                s += "Style: " + w->style_name + "\n";
            }
            const Theme &t = w->theme();
            s += "Theme: accent " + color_hex(t.accent) + ", surface " + color_hex(t.surface) + ", text " +
                 color_hex(t.text) + fmt(", font %.0f px", t.font_size, 0, 0, 0);
        }
        mv_widget_set_text(props, s.c_str());
    }

    void select(mv_widget *w, bool from_tree) {
        if (selected == w) {
            return;
        }
        if (selected != nullptr && window_alive(*app, target)) {
            target->damage(inset(selected->visible, -3.0f, -3.0f));
        }
        selected = w;
        if (selected != nullptr) {
            target->damage(inset(selected->visible, -3.0f, -3.0f));
        }
        if (!from_tree && w != nullptr && widget_node.count(w) != 0U) {
            rebuilding = true;
            mv_tree_view_scroll_to(tree, widget_node[w]);
            mv_widget_set_value(tree, static_cast<double>(widget_node[w]));
            rebuilding = false;
        }
        refresh_props();
        target->flush();
    }

    void refresh() {
        refresh_posted = false;
        if (closing || !window_alive(*app, target) || !window_alive(*app, window)) {
            return;
        }
        const size_t n = target->root ? count_widgets(target->root.get()) : 0;
        if (n != widget_count) {
            rebuild_tree();
        }
        refresh_props();
        window->flush();
    }
};

void InspectorDeleter::operator()(Inspector *p) const {
    if (p == nullptr) {
        return;
    }
    p->closing = true;
    App &app = *p->app;
    if (window_alive(app, p->window)) {
        UiWindow *w = p->window;
        w->on_close = nullptr;
        w->destroy_resources();
        try {
            app.closing_popouts.push_back(w);
        } catch (const std::bad_alloc &) {
        }
    }
    if (window_alive(app, p->target) && p->selected != nullptr) {
        p->target->damage(inset(p->selected->visible, -3.0f, -3.0f));
    }
    delete p;
}

void inspector_window_gone(App &app, UiWindow *w) {
    if (!app.inspector) {
        return;
    }
    if (app.inspector->window == w) {
        app.inspector->window = nullptr;
        app.inspector->closing = true;
        app.inspector.reset();
    } else if (app.inspector->target == w) {
        app.inspector.reset();
    }
}

void inspector_target_changed(UiWindow *w) {
    App &app = w->app;
    Inspector *in = app.inspector.get();
    if (in == nullptr || in->target != w || in->refresh_posted || in->closing) {
        return;
    }
    in->refresh_posted = true;
    // After this frame: the inspector's own window must not change while
    // the target paints.
    auto *token = new (std::nothrow) std::weak_ptr<int>(in->life);
    if (token == nullptr) {
        in->refresh_posted = false;
        return;
    }
    if (mv_app_post(static_cast<mv_app *>(&app),
                    [](mv_app *a, void *u) {
                        std::unique_ptr<std::weak_ptr<int>> t(static_cast<std::weak_ptr<int> *>(u));
                        if (!t->expired() && a->inspector) {
                            a->inspector->refresh();
                        }
                    },
                    token) != MV_OK) {
        delete token;
        in->refresh_posted = false;
    }
}

void inspector_widget_gone(App &app, mv_widget *w) {
    Inspector *in = app.inspector.get();
    if (in == nullptr) {
        return;
    }
    if (in->selected == w) {
        in->selected = nullptr;
    }
    const auto it = in->widget_node.find(w);
    if (it != in->widget_node.end()) {
        in->node_widget.erase(it->second);
        in->widget_node.erase(it);
    }
    if (w == in->tree) {
        in->tree = nullptr;
    }
}

void inspector_paint_target(UiWindow *w, Painter &p) {
    Inspector *in = w->app.inspector.get();
    if (in == nullptr || in->target != w || in->selected == nullptr || !in->selected->placed) {
        return;
    }
    const mv_rect r = in->selected->visible;
    const Theme &t = w->theme;
    p.outline(inset(r, -1.0f, -1.0f), t.accent, 2.0f);
    p.fill(inset(r, 0.0f, 0.0f), with_alpha(t.accent, 0.12f));
    inspector_target_changed(w);
}

bool inspector_pick(UiWindow *w, mv_point pos) {
    Inspector *in = w->app.inspector.get();
    if (in == nullptr || in->target != w || !in->picking) {
        return false;
    }
    in->picking = false;
    mv_widget_set_text(in->pick, "Pick");
    mv_widget *hit = w->hit(pos);
    in->select(hit, false);
    return true;
}

} // namespace miyov::ui

using miyov::ui::App;
using miyov::ui::Inspector;
using miyov::ui::UiWindow;

namespace {

mv_widget *add(mv_widget *parent, uint32_t kind, const char *text = nullptr) {
    mv_widget *w = nullptr;
    if (mv_widget_create(parent, kind, &w) != MV_OK) {
        return nullptr;
    }
    if (text != nullptr) {
        mv_widget_set_text(w, text);
    }
    return w;
}

void grow(mv_widget *w) {
    mv_layout_style st{};
    st.struct_size = sizeof(st);
    mv_widget_get_layout_style(w, &st);
    st.flex_grow = 1.0f;
    st.flex_shrink = 1.0f;
    st.flex_basis = mv_dimension{0.0f, MV_UNIT_POINTS};
    st.align_self = MV_ALIGN_STRETCH;
    mv_widget_set_layout_style(w, &st);
}

} // namespace

extern "C" {

mv_result mv_ui_inspector_open(mv_ui_window *target, mv_ui_window **out_inspector) {
    if (out_inspector != nullptr) {
        *out_inspector = nullptr;
    }
    if (target == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    App &app = target->app;
    if (app.inspector && app.inspector->window == target) {
        return MV_ERROR_INVALID_ARGUMENT; // it does not inspect itself
    }
    if (app.inspector && app.inspector->target == target) {
        if (out_inspector != nullptr) {
            *out_inspector = static_cast<mv_ui_window *>(app.inspector->window);
        }
        return MV_OK;
    }
    app.inspector.reset();
    std::unique_ptr<Inspector, miyov::ui::InspectorDeleter> in(new (std::nothrow) Inspector());
    if (!in) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    in->app = &app;
    in->target = target;
    mv_ui_window_desc d{};
    d.struct_size = sizeof(d);
    d.title = "Inspector";
    d.width = 720;
    d.height = 560;
    d.flags = MV_WINDOW_RESIZABLE;
    d.chrome = target->chrome;
    mv_ui_window *win = nullptr;
    const mv_result r = mv_ui_window_create(static_cast<mv_app *>(&app), &d, &win);
    if (r != MV_OK) {
        in->closing = true;
        return r;
    }
    in->window = win;
    mv_widget *root = mv_ui_window_root(win);
    {
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_widget_get_layout_style(root, &st);
        st.align_items = MV_ALIGN_STRETCH;
        mv_widget_set_layout_style(root, &st);
    }
    mv_widget *bar = add(root, MV_WIDGET_TOOLBAR);
    in->pick = add(bar, MV_WIDGET_BUTTON, "Pick");
    mv_widget_set_tooltip(in->pick, "Then click a widget in the inspected window");
    in->header = add(bar, MV_WIDGET_LABEL, "Widget tree and properties");
    mv_widget *split = add(root, MV_WIDGET_SPLITTER);
    grow(split);
    in->tree = add(split, MV_WIDGET_TREE_VIEW);
    mv_widget_set_accessible_label(in->tree, "Widget tree");
    mv_widget *scroll = add(split, MV_WIDGET_SCROLL_VIEW);
    in->props = add(scroll, MV_WIDGET_LABEL);
    mv_widget_set_accessible_label(in->props, "Properties");
    if (bar == nullptr || in->pick == nullptr || in->tree == nullptr || in->props == nullptr) {
        mv_ui_window_destroy(win);
        in->window = nullptr;
        in->closing = true;
        return MV_ERROR_OUT_OF_MEMORY;
    }
    Inspector *raw = in.get();
    mv_widget_connect(
        in->pick, MV_WIDGET_EVENT_ACTIVATE,
        [](mv_widget *, uint32_t, void *u) {
            auto *i = static_cast<Inspector *>(u);
            i->picking = !i->picking;
            mv_widget_set_text(i->pick, i->picking ? "Click a widget\xE2\x80\xA6" : "Pick");
        },
        raw, nullptr);
    mv_widget_connect(
        in->tree, MV_WIDGET_EVENT_CHANGE,
        [](mv_widget *t, uint32_t, void *u) {
            auto *i = static_cast<Inspector *>(u);
            if (i->rebuilding) {
                return;
            }
            const auto node = static_cast<uint32_t>(mv_widget_get_value(t));
            const auto it = i->node_widget.find(node);
            i->select(it == i->node_widget.end() ? nullptr : it->second, true);
        },
        raw, nullptr);
    mv_ui_window_add_shortcut(
        win, MV_KEY_ESCAPE, 0,
        [](mv_ui_window *w, uint32_t, void *) {
            mv_ui_inspector_close(mv_ui_window_app(w));
            return true;
        },
        nullptr, nullptr);
    UiWindow *iw = win;
    iw->on_close = [&app] { app.inspector.reset(); };
    app.inspector = std::move(in);
    raw->rebuild_tree();
    raw->refresh_props();
    mv_ui_window_show(win);
    if (out_inspector != nullptr) {
        *out_inspector = win;
    }
    return MV_OK;
}

mv_result mv_ui_inspector_close(mv_app *app) {
    if (app == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (!app->inspector) {
        return MV_ERROR_NOT_FOUND;
    }
    app->inspector.reset();
    return MV_OK;
}

mv_result mv_ui_inspector_select(mv_app *app, mv_widget *widget) {
    if (app == nullptr || !app->inspector) {
        return MV_ERROR_INVALID_STATE;
    }
    if (widget != nullptr && widget->window != app->inspector->target) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    app->inspector->select(widget, false);
    return MV_OK;
}

mv_widget *mv_ui_inspector_selected(const mv_app *app) {
    return app != nullptr && app->inspector ? app->inspector->selected : nullptr;
}

mv_result mv_app_set_inspector_shortcut(mv_app *app, bool enabled) {
    if (app == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    app->inspector_shortcut = enabled;
    return MV_OK;
}

} // extern "C"

namespace miyov::ui {

namespace {

// MIYOV_INSPECTOR=1 turns the shortcut on in any app.
bool inspector_env_on() {
#if defined(_MSC_VER)
    char *value = nullptr;
    size_t length = 0;
    bool on = false;
    if (_dupenv_s(&value, &length, "MIYOV_INSPECTOR") == 0 && value != nullptr) {
        on = std::strcmp(value, "1") == 0;
    }
    std::free(value);
    return on;
#else
    const char *value = std::getenv("MIYOV_INSPECTOR");
    return value != nullptr && std::strcmp(value, "1") == 0;
#endif
}

} // namespace

// Ctrl+Shift+I from any window (mv_app_set_inspector_shortcut, MIYOV_INSPECTOR=1).
bool inspector_key(UiWindow *w, const mv_event_key &k) {
    if (!k.pressed || k.repeat || k.keycode != MV_KEY_I ||
        (k.modifiers & (MV_MOD_CTRL | MV_MOD_SHIFT | MV_MOD_ALT)) != (MV_MOD_CTRL | MV_MOD_SHIFT)) {
        return false;
    }
    App &app = w->app;
    if (!app.inspector_shortcut && !inspector_env_on()) {
        return false;
    }
    if (app.inspector && (app.inspector->window == w || app.inspector->target == w)) {
        app.inspector.reset(); // toggles off, from the inspector or from the window it inspects
        return true;
    }
    return mv_ui_inspector_open(static_cast<mv_ui_window *>(w), nullptr) == MV_OK;
}

} // namespace miyov::ui
