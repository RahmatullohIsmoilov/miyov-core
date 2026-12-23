// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2): the widget base class and the widget C API.
//
// Every widget owns a miyov-layout node; in-flow children's nodes hang
// under their parent's content node, so one mv_layout_compute() solves a
// whole window (scroll view contents and overlays are separate roots).
// Every widget also owns a miyov-a11y node under its parent's node, so the
// accessibility tree mirrors the widget tree automatically.

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <new>

using miyov::ui::App;
using miyov::ui::UiWindow;
using miyov::ui::contains;
using miyov::ui::inset;
using miyov::ui::intersect;

mv_widget::mv_widget(uint32_t k, UiWindow *w) : kind(k), window(w) {}

mv_widget::~mv_widget() {
    unbind_all();
    // Children first: each detaches and destroys its own layout node, so
    // ours has no children left when it is destroyed below.
    while (!children.empty()) {
        children.pop_back();
    }
    if (window != nullptr) {
        window->app.widget_gone(this);
        window->widget_destroyed(this);
        if (a11y != nullptr) {
            window->unregister_node(a11y);
            mv_a11y_node_remove(a11y);
            a11y = nullptr;
        }
    }
    if (node != nullptr) {
        if (mv_layout_node *p = mv_layout_node_parent(node)) {
            mv_layout_node_remove_child(p, node);
        }
        if (window == nullptr || window->root_node.get() != node) {
            mv_layout_node_destroy(node);
        }
        node = nullptr;
    }
}

namespace miyov::ui {

mv_size measure_widget(mv_layout_node *node, mv_size available, void *userdata) {
    (void)node;
    auto *w = static_cast<mv_widget *>(userdata);
    return w->measure(available);
}

} // namespace miyov::ui

bool mv_widget::can_focus() const {
    if (!focusable() || !is_enabled_in_tree() || !is_shown_in_tree()) {
        return false;
    }
    for (const mv_widget *w = this; w != nullptr; w = w->parent) {
        if (w->exiting) {
            return false; // leaving with an exit transition
        }
    }
    return true;
}

bool mv_widget::is_shown_in_tree() const {
    for (const mv_widget *w = this; w != nullptr; w = w->parent) {
        if (!w->shown) {
            return false;
        }
        if (w->overlay) {
            return w->is_open();
        }
    }
    return true;
}

bool mv_widget::is_enabled_in_tree() const {
    for (const mv_widget *w = this; w != nullptr; w = w->parent) {
        if (!w->enabled) {
            return false;
        }
    }
    return true;
}

bool mv_widget::has_focus() const { return window != nullptr && window->focus == this; }

App &mv_widget::app() const { return window->app; }
mv_text_context *mv_widget::text_context() const { return window->app.text; }

mv_font *mv_widget::font(float scale_size, uint32_t weight) const {
    const miyov::ui::Theme &t = theme();
    if (weight == MV_FONT_WEIGHT_REGULAR && t.font_weight != 0U) {
        weight = t.font_weight;
    }
    return window->app.font(t.font_family.empty() ? window->font_family() : t.font_family, t.font_size * scale_size,
                            weight);
}

float mv_widget::control_height() const { return std::round(theme().font_size * 2.3f); }

mv_point mv_widget::paint_offset() const {
    mv_point o{0.0f, 0.0f};
    for (const mv_widget *w = this; w != nullptr; w = w->parent) {
        o.x += w->translation.x;
        o.y += w->translation.y;
    }
    return o;
}

void mv_widget::invalidate() {
    if (placed && window != nullptr) {
        const float out = paint_outset();
        mv_rect r = inset(visible, -out, -out); // focus rings, shadows draw just outside
        const mv_point o = paint_offset();
        r.x += o.x;
        r.y += o.y;
        window->damage(r);
    }
}

void mv_widget::invalidate(const mv_rect &r) {
    if (window != nullptr) {
        mv_rect d = intersect(r, inset(visible, -paint_outset(), -paint_outset()));
        const mv_point o = paint_offset();
        d.x += o.x;
        d.y += o.y;
        window->damage(d);
    }
}

void mv_widget::relayout() {
    if (node != nullptr) {
        mv_layout_node_mark_dirty(node);
    }
    if (window != nullptr) {
        window->request_layout();
    }
    invalidate();
}

void mv_widget::emit(uint32_t signal) {
    if (signal == MV_WIDGET_EVENT_CHANGE && model_binding) {
        miyov::ui::model_view_changed(this); // before callbacks read the row
    }
    const std::vector<miyov::ui::Connection> copy = connections;
    for (const miyov::ui::Connection &c : copy) {
        if (c.signal == signal && c.fn != nullptr) {
            c.fn(this, signal, c.userdata);
        }
    }
}

void mv_widget::notify_value_binding() {
    if (mv_signal *s = bindings[MV_WIDGET_PROP_VALUE]) {
        mv_signal_set_number(s, get_value());
    }
}

void mv_widget::notify_text_binding() {
    if (mv_signal *s = bindings[MV_WIDGET_PROP_TEXT]) {
        if (s->kind == MV_SIGNAL_TEXT) {
            mv_signal_set_text(s, text.c_str());
        }
    }
}

void mv_widget::text_changed(bool from_user) {
    (void)from_user;
    relayout();
    update_a11y();
}

void mv_widget::on_hover(bool inside) {
    hovered = inside;
    invalidate();
}

void mv_widget::on_focus(bool focused) {
    (void)focused;
    invalidate();
    emit(MV_WIDGET_EVENT_FOCUS);
}

void mv_widget::paint(miyov::ui::Painter &p) { (void)p; }

mv_widget *mv_widget::hit_test(mv_point p) {
    if (!shown || !contains(visible, p)) {
        return nullptr;
    }
    for (auto it = children.rbegin(); it != children.rend(); ++it) {
        if ((*it)->overlay) {
            continue;
        }
        if (mv_widget *h = (*it)->hit_test(p)) {
            return h;
        }
    }
    return this;
}

void mv_widget::update_a11y() {
    if (a11y == nullptr) {
        return;
    }
    mv_a11y_node_set_label(a11y, a11y_label().c_str());
    uint32_t state = 0;
    if (focusable()) {
        state |= MV_A11Y_STATE_FOCUSABLE;
    }
    if (!is_enabled_in_tree()) {
        state |= MV_A11Y_STATE_DISABLED;
    }
    if (!is_shown_in_tree()) {
        state |= MV_A11Y_STATE_HIDDEN;
    }
    mv_a11y_node_set_state(a11y, state);
    if (placed) {
        mv_a11y_node_set_bounds(a11y, &frame);
    }
    if (window != nullptr) {
        window->a11y_dirty = true;
    }
}

bool mv_widget::on_a11y_action(const miyov::ui::A11yAction &action) {
    switch (action.action) {
    case MV_A11Y_ACTION_FOCUS:
        if (can_focus()) {
            window->set_focus(this, true);
            return true;
        }
        return false;
    case MV_A11Y_ACTION_CLICK:
        if (is_enabled_in_tree()) {
            activate();
            return true;
        }
        return false;
    case MV_A11Y_ACTION_SCROLL_INTO_VIEW:
        mv_widget_scroll_into_view(this);
        return true;
    case MV_A11Y_ACTION_SHOW_CONTEXT_MENU:
        if (context_menu != nullptr) {
            const mv_point at{frame.x + 4.0f, frame.y + frame.height};
            context_menu->open(&at);
            return true;
        }
        return false;
    default:
        return false;
    }
}

bool mv_widget::owns_a11y_node(mv_a11y_node_id id) const {
    return a11y != nullptr && mv_a11y_node_get_id(a11y) == id;
}

void mv_widget::apply_binding(uint32_t property) {
    mv_signal *s = bindings[property];
    if (s == nullptr) {
        return;
    }
    switch (property) {
    case MV_WIDGET_PROP_TEXT: {
        std::string t;
        if (s->kind == MV_SIGNAL_TEXT) {
            t = s->text;
        } else {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%g", s->number);
            t = buf;
        }
        if (t != text) {
            text = std::move(t);
            text_changed(false);
        }
        break;
    }
    case MV_WIDGET_PROP_VALUE:
        if (s->kind == MV_SIGNAL_NUMBER && has_value()) {
            set_value(s->number, false);
        }
        break;
    case MV_WIDGET_PROP_ENABLED:
        mv_widget_set_enabled(this, s->kind == MV_SIGNAL_NUMBER ? s->number != 0.0 : !s->text.empty());
        break;
    case MV_WIDGET_PROP_VISIBLE:
        mv_widget_set_visible(this, s->kind == MV_SIGNAL_NUMBER ? s->number != 0.0 : !s->text.empty());
        break;
    case MV_WIDGET_PROP_OPACITY:
        if (s->kind == MV_SIGNAL_NUMBER) {
            mv_widget_set_opacity(this, static_cast<float>(s->number));
        }
        break;
    default:
        break;
    }
}

void mv_widget::unbind_all() {
    for (uint32_t p = 0; p < 5; ++p) {
        miyov::ui::signal_unbind(this, p);
    }
}

void mv_widget::apply_style_defaults() {
    mv_layout_style st{};
    mv_layout_style_init(&st, sizeof(st));
    switch (kind) {
    case MV_WIDGET_COLUMN:
        st.direction = MV_FLEX_COLUMN;
        st.row_gap = 8.0f;
        st.align_items = MV_ALIGN_START;
        break;
    case MV_WIDGET_ROW:
        st.direction = MV_FLEX_ROW;
        st.column_gap = 8.0f;
        st.align_items = MV_ALIGN_CENTER;
        break;
    default:
        break;
    }
    default_style(st);
    mv_layout_node_set_style(node, &st);
}

// ---- C API ---------------------------------------------------------------------------

namespace miyov::ui {

mv_result attach_widget(mv_widget *parent, std::unique_ptr<mv_widget> w, mv_widget **out) {
    UiWindow &win = *parent->window;
    mv_widget *raw = w.get();
    raw->parent = parent;
    if (mv_layout_node_create(&raw->node) != MV_OK) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    raw->apply_style_defaults();
    if (parent->kind == MV_WIDGET_TOOLBAR) {
        // Toolbar items keep their natural width (a narrow window clips the
        // last ones rather than wrapping every label).
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_layout_node_get_style(raw->node, &st);
        st.flex_shrink = 0.0f;
        mv_layout_node_set_style(raw->node, &st);
    }
    if (raw->measures()) {
        mv_layout_node_set_measure(raw->node, miyov::ui::measure_widget, raw);
    }
    if (!raw->overlay) {
        if (mv_layout_node_append_child(parent->content_node(), raw->node) != MV_OK) {
            return MV_ERROR_OUT_OF_MEMORY; // ~mv_widget destroys the node
        }
    }
    // Accessibility node under the nearest ancestor that has one.
    mv_a11y_node *parent_node = nullptr;
    for (mv_widget *p = parent; p != nullptr && parent_node == nullptr; p = p->parent) {
        parent_node = p->a11y;
    }
    if (parent_node == nullptr && win.a11y_tree != nullptr) {
        parent_node = mv_a11y_tree_root(win.a11y_tree);
    }
    if (parent_node != nullptr && mv_a11y_node_add_child(parent_node, raw->a11y_role(), &raw->a11y) == MV_OK) {
        win.register_node(raw, raw->a11y);
    }
    try {
        parent->children.push_back(std::move(w));
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    raw->on_theme_changed();
    raw->update_a11y();
    raw->relayout();
    raw->attached();
    if (out != nullptr) {
        *out = raw;
    }
    return MV_OK;
}

} // namespace miyov::ui

using miyov::ui::attach_widget;

namespace {

bool is_kind(const mv_widget *w, std::initializer_list<uint32_t> kinds) {
    return w != nullptr && std::find(kinds.begin(), kinds.end(), w->kind) != kinds.end();
}

bool opens(const mv_widget *w) {
    return is_kind(w, {MV_WIDGET_MODAL, MV_WIDGET_CONTEXT_MENU, MV_WIDGET_DROPDOWN, MV_WIDGET_MENU,
                       MV_WIDGET_DATE_PICKER, MV_WIDGET_COLOR_PICKER, MV_WIDGET_TOOLTIP, MV_WIDGET_COMBO_BOX,
                       MV_WIDGET_TOAST});
}

} // namespace

extern "C" {

mv_result mv_widget_create(mv_widget *parent, uint32_t kind, mv_widget **out_widget) {
    if (out_widget != nullptr) {
        *out_widget = nullptr;
    }
    if (parent == nullptr || out_widget == nullptr || kind == MV_WIDGET_CUSTOM || kind > MV_WIDGET_CALENDAR) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    parent = parent->content_parent();
    std::unique_ptr<mv_widget> w;
    try {
        w = miyov::ui::make_widget(kind, parent->window);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    if (!w) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return attach_widget(parent, std::move(w), out_widget);
}

mv_result mv_widget_create_custom(mv_widget *parent, mv_widget_class_id class_id, mv_widget **out_widget) {
    if (out_widget != nullptr) {
        *out_widget = nullptr;
    }
    if (parent == nullptr || out_widget == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    mv_widget_class_vtable vt{};
    if (!miyov::ui::widget_class_vtable(class_id, vt)) {
        return MV_ERROR_NOT_FOUND;
    }
    parent = parent->content_parent();
    std::unique_ptr<mv_widget> w;
    try {
        w = miyov::ui::make_custom_widget(vt, parent->window);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    if (!w) {
        return MV_ERROR_UNKNOWN; // the class's create() failed
    }
    return attach_widget(parent, std::move(w), out_widget);
}

void mv_widget_destroy(mv_widget *widget) {
    if (widget == nullptr || widget->parent == nullptr) {
        return; // the root belongs to its window
    }
    mv_widget *parent = widget->parent;
    widget->invalidate();
    if (widget->is_open()) {
        widget->close();
    }
    auto it = std::find_if(parent->children.begin(), parent->children.end(),
                           [widget](const std::unique_ptr<mv_widget> &c) { return c.get() == widget; });
    if (it == parent->children.end()) {
        return;
    }
    std::unique_ptr<mv_widget> owned = std::move(*it);
    parent->children.erase(it);
    UiWindow *win = owned->window;
    owned.reset();
    win->request_layout();
}

uint32_t mv_widget_get_kind(const mv_widget *widget) { return widget != nullptr ? widget->kind : 0U; }

mv_ui_window *mv_widget_window(const mv_widget *widget) {
    return widget != nullptr ? static_cast<mv_ui_window *>(widget->window) : nullptr;
}

mv_widget *mv_widget_parent(const mv_widget *widget) { return widget != nullptr ? widget->parent : nullptr; }

size_t mv_widget_child_count(const mv_widget *widget) { return widget != nullptr ? widget->children.size() : 0U; }

mv_widget *mv_widget_child_at(const mv_widget *widget, size_t index) {
    return widget != nullptr && index < widget->children.size() ? widget->children[index].get() : nullptr;
}

void *mv_widget_custom_instance(const mv_widget *widget) { return miyov::ui::custom_instance(widget); }

mv_result mv_widget_set_text(mv_widget *widget, const char *text_utf8) {
    if (widget == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    widget->has_text_key = false; // mv_widget_set_text_key ends here
    const char *t = text_utf8 != nullptr ? text_utf8 : "";
    if (widget->text == t) {
        return MV_OK;
    }
    try {
        widget->text = t;
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    widget->text_changed(false);
    widget->notify_text_binding();
    return MV_OK;
}

size_t mv_widget_get_text(const mv_widget *widget, char *buffer, size_t buffer_size) {
    if (widget == nullptr) {
        return miyov::ui::copy_out(std::string(), buffer, buffer_size);
    }
    return miyov::ui::copy_out(widget->text, buffer, buffer_size);
}

mv_result mv_widget_set_placeholder(mv_widget *widget, const char *text_utf8) {
    if (widget == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    try {
        widget->placeholder = miyov::ui::utf8_copy(text_utf8);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    if (widget->a11y != nullptr) {
        mv_a11y_node_set_description(widget->a11y, widget->placeholder.c_str());
    }
    widget->placeholder_changed();
    return MV_OK;
}

mv_result mv_widget_set_value(mv_widget *widget, double value) {
    if (widget == nullptr || !std::isfinite(value)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (!widget->has_value()) {
        return MV_ERROR_UNSUPPORTED;
    }
    widget->set_value(value, false);
    return MV_OK;
}

double mv_widget_get_value(const mv_widget *widget) { return widget != nullptr ? widget->get_value() : 0.0; }

mv_result mv_widget_set_range(mv_widget *widget, double min, double max, double step) {
    if (widget == nullptr || !std::isfinite(min) || !std::isfinite(max) || !std::isfinite(step) || min > max ||
        step < 0.0) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (!is_kind(widget, {MV_WIDGET_SLIDER, MV_WIDGET_SPIN_BOX, MV_WIDGET_PROGRESS_BAR, MV_WIDGET_CALENDAR})) {
        return MV_ERROR_UNSUPPORTED;
    }
    widget->set_range(min, max, step);
    return MV_OK;
}

mv_result mv_widget_add_item(mv_widget *widget, const char *text_utf8) {
    if (widget == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (widget->kind != MV_WIDGET_DROPDOWN && widget->kind != MV_WIDGET_RADIO_GROUP &&
        widget->kind != MV_WIDGET_CONTEXT_MENU && widget->kind != MV_WIDGET_COMBO_BOX) {
        return MV_ERROR_UNSUPPORTED;
    }
    try {
        widget->items.push_back(miyov::ui::utf8_copy(text_utf8));
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    widget->items_changed();
    return MV_OK;
}

mv_result mv_widget_clear_items(mv_widget *widget) {
    if (widget == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    widget->items.clear();
    widget->items_changed();
    return MV_OK;
}

size_t mv_widget_item_count(const mv_widget *widget) { return widget != nullptr ? widget->items.size() : 0U; }

mv_result mv_widget_set_enabled(mv_widget *widget, bool enabled) {
    if (widget == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (widget->enabled == enabled) {
        return MV_OK;
    }
    widget->enabled = enabled;
    if (!enabled && widget->window->focus != nullptr) {
        for (mv_widget *f = widget->window->focus; f != nullptr; f = f->parent) {
            if (f == widget) {
                widget->window->set_focus(nullptr, false);
                break;
            }
        }
    }
    widget->invalidate();
    // Children's disabled state changes too.
    std::vector<mv_widget *> stack{widget};
    while (!stack.empty()) {
        mv_widget *w = stack.back();
        stack.pop_back();
        w->update_a11y();
        for (auto &c : w->children) {
            stack.push_back(c.get());
        }
    }
    return MV_OK;
}

bool mv_widget_is_enabled(const mv_widget *widget) { return widget != nullptr && widget->enabled; }

mv_result mv_widget_set_visible(mv_widget *widget, bool visible) {
    if (widget == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (widget->exiting) {
        // An exit transition is running: showing again cancels it.
        if (!visible) {
            return MV_OK;
        }
        widget->exiting = false;
        widget->destroy_after_exit = false;
        miyov::ui::animations_widget_gone(widget->window->app, widget);
        mv_widget_set_opacity(widget, 1.0f);
        mv_widget_set_translation(widget, 0.0f, 0.0f);
        return MV_OK;
    }
    if (widget->shown == visible) {
        return MV_OK;
    }
    if (miyov::ui::transition_visibility(widget, visible) && !visible) {
        // Hidden when the exit transition ends; the focus leaves now.
        for (mv_widget *f = widget->window->focus; f != nullptr; f = f->parent) {
            if (f == widget) {
                widget->window->set_focus(nullptr, false);
                break;
            }
        }
        widget->update_a11y();
        return MV_OK;
    }
    miyov::ui::set_visible_now(widget, visible);
    return MV_OK;
}

} // extern "C"

namespace miyov::ui {

void set_visible_now(mv_widget *widget, bool visible) {
    if (widget->shown == visible) {
        return;
    }
    widget->invalidate();
    widget->shown = visible;
    mv_layout_style st{};
    st.struct_size = sizeof(st);
    mv_layout_node_get_style(widget->node, &st);
    st.display = visible ? (st.display == MV_DISPLAY_NONE ? static_cast<uint32_t>(MV_DISPLAY_FLEX) : st.display)
                         : static_cast<uint32_t>(MV_DISPLAY_NONE);
    mv_layout_node_set_style(widget->node, &st);
    if (!visible && widget->window->focus != nullptr) {
        for (mv_widget *f = widget->window->focus; f != nullptr; f = f->parent) {
            if (f == widget) {
                widget->window->set_focus(nullptr, false);
                break;
            }
        }
    }
    widget->relayout();
    std::vector<mv_widget *> stack{widget};
    while (!stack.empty()) {
        mv_widget *w = stack.back();
        stack.pop_back();
        w->update_a11y();
        for (auto &c : w->children) {
            stack.push_back(c.get());
        }
    }
}

} // namespace miyov::ui

extern "C" {

bool mv_widget_is_visible(const mv_widget *widget) { return widget != nullptr && widget->shown && !widget->exiting; }

mv_result mv_widget_set_layout_style(mv_widget *widget, const mv_layout_style *style) {
    if (widget == nullptr || style == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    mv_layout_style st = *style;
    if (!widget->shown) {
        st.display = MV_DISPLAY_NONE;
    }
    const mv_result r = mv_layout_node_set_style(widget->node, &st);
    if (r == MV_OK) {
        widget->relayout();
    }
    return r;
}

mv_result mv_widget_get_layout_style(const mv_widget *widget, mv_layout_style *out_style) {
    if (widget == nullptr || out_style == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return mv_layout_node_get_style(widget->node, out_style);
}

mv_result mv_widget_set_size(mv_widget *widget, float width, float height) {
    if (widget == nullptr || !std::isfinite(width) || !std::isfinite(height)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    mv_layout_style st{};
    st.struct_size = sizeof(st);
    mv_layout_node_get_style(widget->node, &st);
    st.width = width > 0.0f ? mv_dimension{width, MV_UNIT_POINTS} : mv_dimension{0.0f, MV_UNIT_AUTO};
    st.height = height > 0.0f ? mv_dimension{height, MV_UNIT_POINTS} : mv_dimension{0.0f, MV_UNIT_AUTO};
    return mv_widget_set_layout_style(widget, &st);
}

mv_result mv_widget_get_frame(const mv_widget *widget, mv_rect *out_frame) {
    if (widget == nullptr || out_frame == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    *out_frame = widget->frame;
    return MV_OK;
}

mv_result mv_widget_set_accessible_label(mv_widget *widget, const char *label_utf8) {
    if (widget == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    try {
        widget->has_label_override = label_utf8 != nullptr;
        widget->a11y_label_override = miyov::ui::utf8_copy(label_utf8);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    widget->update_a11y();
    return MV_OK;
}

mv_a11y_node *mv_widget_a11y_node(const mv_widget *widget) { return widget != nullptr ? widget->a11y : nullptr; }

mv_result mv_widget_invalidate(mv_widget *widget) {
    if (widget == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    widget->invalidate();
    widget->window->flush();
    return MV_OK;
}

mv_result mv_widget_invalidate_layout(mv_widget *widget) {
    if (widget == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    widget->relayout();
    widget->window->flush();
    return MV_OK;
}

mv_result mv_widget_focus(mv_widget *widget) {
    if (widget == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    widget = widget->focus_proxy();
    if (!widget->can_focus()) {
        return MV_ERROR_INVALID_STATE;
    }
    widget->window->set_focus(widget, widget->window->focus_visible);
    return MV_OK;
}

bool mv_widget_has_focus(const mv_widget *widget) { return widget != nullptr && widget->has_focus(); }

mv_result mv_widget_open(mv_widget *widget, const mv_point *at) {
    if (widget == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (!opens(widget)) {
        return MV_ERROR_UNSUPPORTED;
    }
    const bool ok = widget->open(at);
    widget->window->flush();
    return ok ? MV_OK : MV_ERROR_INVALID_STATE;
}

mv_result mv_widget_close(mv_widget *widget) {
    if (widget == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (!opens(widget)) {
        return MV_ERROR_UNSUPPORTED;
    }
    widget->close();
    widget->window->flush();
    return MV_OK;
}

bool mv_widget_is_open(const mv_widget *widget) { return widget != nullptr && widget->is_open(); }

mv_result mv_widget_set_context_menu(mv_widget *widget, mv_widget *menu) {
    if (widget == nullptr || (menu != nullptr && !is_kind(menu, {MV_WIDGET_CONTEXT_MENU, MV_WIDGET_MENU}))) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    widget->context_menu = menu;
    if (widget->a11y != nullptr && menu != nullptr) {
        mv_a11y_node_add_action(widget->a11y, MV_A11Y_ACTION_SHOW_CONTEXT_MENU);
    }
    return MV_OK;
}

mv_result mv_widget_connect(mv_widget *widget, uint32_t signal, mv_widget_fn callback, void *userdata,
                            uint32_t *out_connection_id) {
    if (widget == nullptr || callback == nullptr || signal > MV_WIDGET_EVENT_SELECT) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    static uint32_t next_id = 1;
    try {
        const uint32_t id = next_id++;
        widget->connections.push_back(miyov::ui::Connection{id, signal, callback, userdata});
        if (out_connection_id != nullptr) {
            *out_connection_id = id;
        }
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_result mv_widget_disconnect(mv_widget *widget, uint32_t connection_id) {
    if (widget == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    auto it = std::find_if(widget->connections.begin(), widget->connections.end(),
                           [connection_id](const miyov::ui::Connection &c) { return c.id == connection_id; });
    if (it == widget->connections.end()) {
        return MV_ERROR_NOT_FOUND;
    }
    widget->connections.erase(it);
    return MV_OK;
}

mv_result mv_widget_bind(mv_widget *widget, uint32_t property, mv_signal *signal) {
    if (widget == nullptr || property > MV_WIDGET_PROP_OPACITY ||
        (signal != nullptr && signal->app != &widget->window->app)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (signal != nullptr && property == MV_WIDGET_PROP_VALUE &&
        (signal->kind != MV_SIGNAL_NUMBER || !widget->has_value())) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (signal != nullptr && property == MV_WIDGET_PROP_OPACITY && signal->kind != MV_SIGNAL_NUMBER) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    miyov::ui::signal_bind(widget, property, signal);
    return MV_OK;
}

mv_result mv_list_view_set_source(mv_widget *list, size_t row_count, mv_list_text_fn text_fn, void *userdata) {
    if (list == nullptr || list->kind != MV_WIDGET_LIST_VIEW || (row_count > 0 && text_fn == nullptr)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::ui::list_view_set_source(list, row_count, text_fn, userdata);
}

mv_result mv_list_view_scroll_to(mv_widget *list, size_t row) {
    if (list == nullptr || list->kind != MV_WIDGET_LIST_VIEW) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::ui::list_view_scroll_to(list, row);
}

mv_result mv_widget_scroll_into_view(mv_widget *widget) {
    if (widget == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    widget->window->layout_now();
    const mv_rect target = widget->frame;
    for (mv_widget *p = widget->parent; p != nullptr; p = p->parent) {
        if (p->is_scroller()) {
            p->scroll_to_show(target);
            widget->window->layout_now();
        }
    }
    return MV_OK;
}

// ---- Phase 4 widget pack ------------------------------------------------------------------

mv_result mv_widget_set_tooltip(mv_widget *widget, const char *text_utf8) {
    if (widget == nullptr || widget->kind == MV_WIDGET_TOOLTIP) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    mv_widget *tip = nullptr;
    for (auto &c : widget->children) {
        if (c->kind == MV_WIDGET_TOOLTIP) {
            tip = c.get();
            break;
        }
    }
    if (text_utf8 == nullptr || text_utf8[0] == '\0') {
        if (tip != nullptr) {
            mv_widget_destroy(tip);
        }
        return MV_OK;
    }
    if (tip == nullptr) {
        if (const mv_result r = mv_widget_create(widget, MV_WIDGET_TOOLTIP, &tip); r != MV_OK) {
            return r;
        }
    }
    return mv_widget_set_text(tip, text_utf8);
}

mv_result mv_tab_view_add_page(mv_widget *tabs, const char *title_utf8, mv_widget **out_page) {
    if (out_page != nullptr) {
        *out_page = nullptr;
    }
    if (!is_kind(tabs, {MV_WIDGET_TAB_VIEW})) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::ui::tab_view_add_page(tabs, title_utf8 != nullptr ? title_utf8 : "", out_page);
}

mv_result mv_tree_view_add_node(mv_widget *tree, uint32_t parent_id, const char *text_utf8, uint32_t *out_id) {
    if (out_id != nullptr) {
        *out_id = 0;
    }
    if (!is_kind(tree, {MV_WIDGET_TREE_VIEW})) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::ui::tree_view_add_node(tree, parent_id, text_utf8 != nullptr ? text_utf8 : "", out_id);
}

mv_result mv_tree_view_remove_node(mv_widget *tree, uint32_t id) {
    return is_kind(tree, {MV_WIDGET_TREE_VIEW}) ? miyov::ui::tree_view_remove_node(tree, id)
                                                : MV_ERROR_INVALID_ARGUMENT;
}

mv_result mv_tree_view_clear(mv_widget *tree) {
    return is_kind(tree, {MV_WIDGET_TREE_VIEW}) ? miyov::ui::tree_view_clear(tree) : MV_ERROR_INVALID_ARGUMENT;
}

mv_result mv_tree_view_set_node_text(mv_widget *tree, uint32_t id, const char *text_utf8) {
    return is_kind(tree, {MV_WIDGET_TREE_VIEW})
               ? miyov::ui::tree_view_set_node_text(tree, id, text_utf8 != nullptr ? text_utf8 : "")
               : MV_ERROR_INVALID_ARGUMENT;
}

size_t mv_tree_view_get_node_text(const mv_widget *tree, uint32_t id, char *buffer, size_t buffer_size) {
    if (!is_kind(tree, {MV_WIDGET_TREE_VIEW})) {
        return miyov::ui::copy_out(std::string(), buffer, buffer_size);
    }
    return miyov::ui::tree_view_get_node_text(tree, id, buffer, buffer_size);
}

mv_result mv_tree_view_set_expanded(mv_widget *tree, uint32_t id, bool expanded) {
    return is_kind(tree, {MV_WIDGET_TREE_VIEW}) ? miyov::ui::tree_view_set_expanded(tree, id, expanded)
                                                : MV_ERROR_INVALID_ARGUMENT;
}

bool mv_tree_view_is_expanded(const mv_widget *tree, uint32_t id) {
    return is_kind(tree, {MV_WIDGET_TREE_VIEW}) && miyov::ui::tree_view_is_expanded(tree, id);
}

size_t mv_tree_view_node_count(const mv_widget *tree) {
    return is_kind(tree, {MV_WIDGET_TREE_VIEW}) ? miyov::ui::tree_view_node_count(tree) : 0U;
}

mv_result mv_tree_view_scroll_to(mv_widget *tree, uint32_t id) {
    return is_kind(tree, {MV_WIDGET_TREE_VIEW}) ? miyov::ui::tree_view_scroll_to(tree, id)
                                                : MV_ERROR_INVALID_ARGUMENT;
}

mv_result mv_menu_bar_add_menu(mv_widget *bar, const char *title_utf8, mv_widget **out_menu) {
    if (out_menu != nullptr) {
        *out_menu = nullptr;
    }
    if (!is_kind(bar, {MV_WIDGET_MENU_BAR})) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::ui::menu_bar_add_menu(bar, title_utf8 != nullptr ? title_utf8 : "", out_menu);
}

mv_result mv_menu_add_item(mv_widget *menu, const char *text_utf8, uint32_t key, uint32_t modifiers, uint32_t flags,
                           uint32_t *out_index) {
    if (!is_kind(menu, {MV_WIDGET_MENU}) ||
        (flags & ~static_cast<uint32_t>(MV_MENU_ITEM_DISABLED | MV_MENU_ITEM_CHECKABLE | MV_MENU_ITEM_CHECKED)) !=
            0U) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::ui::menu_add_item(menu, text_utf8 != nullptr ? text_utf8 : "", key, modifiers, flags, false,
                                    out_index);
}

mv_result mv_menu_add_separator(mv_widget *menu, uint32_t *out_index) {
    if (!is_kind(menu, {MV_WIDGET_MENU})) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::ui::menu_add_item(menu, "", 0, 0, 0, true, out_index);
}

mv_result mv_menu_set_item_enabled(mv_widget *menu, uint32_t index, bool enabled) {
    return is_kind(menu, {MV_WIDGET_MENU}) ? miyov::ui::menu_set_item_flag(menu, index, MV_MENU_ITEM_DISABLED, !enabled)
                                           : MV_ERROR_INVALID_ARGUMENT;
}

mv_result mv_menu_set_item_checked(mv_widget *menu, uint32_t index, bool checked) {
    return is_kind(menu, {MV_WIDGET_MENU}) ? miyov::ui::menu_set_item_flag(menu, index, MV_MENU_ITEM_CHECKED, checked)
                                           : MV_ERROR_INVALID_ARGUMENT;
}

bool mv_menu_is_item_checked(const mv_widget *menu, uint32_t index) {
    return is_kind(menu, {MV_WIDGET_MENU}) && miyov::ui::menu_item_has_flag(menu, index, MV_MENU_ITEM_CHECKED);
}

mv_result mv_splitter_set_vertical(mv_widget *splitter, bool vertical) {
    return is_kind(splitter, {MV_WIDGET_SPLITTER}) ? miyov::ui::splitter_set_vertical(splitter, vertical)
                                                   : MV_ERROR_INVALID_ARGUMENT;
}

mv_result mv_image_set_pixels(mv_widget *image, int32_t width, int32_t height, int32_t stride, const void *pixels,
                              bool premultiplied) {
    if (!is_kind(image, {MV_WIDGET_IMAGE}) || width < 0 || height < 0 ||
        ((width > 0 && height > 0) && (pixels == nullptr || stride < width * 4)) || width > 16384 ||
        height > 16384) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::ui::image_set_pixels(image, width, height, stride, pixels, premultiplied);
}

mv_result mv_image_set_fit(mv_widget *image, uint32_t fit) {
    if (!is_kind(image, {MV_WIDGET_IMAGE}) || fit > MV_IMAGE_FIT_NONE) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::ui::image_set_fit(image, fit);
}

mv_result mv_table_add_column(mv_widget *table, const char *title_utf8, float width) {
    if (!is_kind(table, {MV_WIDGET_TABLE}) || !std::isfinite(width)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::ui::table_add_column(table, title_utf8 != nullptr ? title_utf8 : "", width);
}

size_t mv_table_column_count(const mv_widget *table) {
    return is_kind(table, {MV_WIDGET_TABLE}) ? miyov::ui::table_column_count(table) : 0U;
}

mv_result mv_table_set_source(mv_widget *table, size_t row_count, mv_table_text_fn text_fn, void *userdata) {
    if (!is_kind(table, {MV_WIDGET_TABLE}) || (row_count > 0 && text_fn == nullptr)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::ui::table_set_source(table, row_count, text_fn, userdata);
}

mv_result mv_table_scroll_to(mv_widget *table, size_t row) {
    return is_kind(table, {MV_WIDGET_TABLE}) ? miyov::ui::table_scroll_to(table, row) : MV_ERROR_INVALID_ARGUMENT;
}

size_t mv_table_current_column(const mv_widget *table) {
    return is_kind(table, {MV_WIDGET_TABLE}) ? miyov::ui::table_current_column(table) : 0U;
}

mv_result mv_date_picker_set_date(mv_widget *picker, int32_t year, uint32_t month, uint32_t day) {
    if (!is_kind(picker, {MV_WIDGET_DATE_PICKER, MV_WIDGET_CALENDAR}) || !miyov::ui::valid_date(year, month, day)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    picker->set_value(static_cast<double>(miyov::ui::days_from_civil(year, month, day)), false);
    return MV_OK;
}

mv_result mv_date_picker_get_date(const mv_widget *picker, int32_t *out_year, uint32_t *out_month,
                                  uint32_t *out_day) {
    if (!is_kind(picker, {MV_WIDGET_DATE_PICKER, MV_WIDGET_CALENDAR}) || out_year == nullptr || out_month == nullptr ||
        out_day == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    miyov::ui::civil_from_days(static_cast<int64_t>(std::llround(picker->get_value())), *out_year, *out_month,
                               *out_day);
    return MV_OK;
}

mv_result mv_color_picker_set_color(mv_widget *picker, mv_color color) {
    if (!is_kind(picker, {MV_WIDGET_COLOR_PICKER}) || !std::isfinite(color.r) || !std::isfinite(color.g) ||
        !std::isfinite(color.b)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::ui::color_picker_set(picker, color);
}

mv_result mv_color_picker_get_color(const mv_widget *picker, mv_color *out_color) {
    if (!is_kind(picker, {MV_WIDGET_COLOR_PICKER}) || out_color == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::ui::color_picker_get(picker, out_color);
}

} // extern "C"
