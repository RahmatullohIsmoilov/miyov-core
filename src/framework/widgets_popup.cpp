// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-ui (Layer 2): Dropdown, Modal and ContextMenu.
//
// All three draw above the widget tree through the window's overlay list:
//   Dropdown     an in-flow widget whose popup list is pushed as an overlay
//                while open (it paints and hit-tests the popup itself)
//   Modal        a dialog with its own layout root, centered over a dimmed
//                window; focus and Tab stay inside it until it closes
//   ContextMenu  a menu opened at a point (right click, Shift+F10 or
//                vx_widget_open); items are chosen with the pointer or keys
//
// While a popup is open, its options are published to assistive technology
// as LIST_ITEM / MENU_ITEM nodes and the highlighted one is reported as the
// focused node, so screen readers follow the keyboard.

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <new>

namespace vexel::ui {

namespace {

constexpr size_t kMaxPopupRows = 8;

vx_size ceil_size(vx_size s) { return vx_size{std::ceil(s.width), std::ceil(s.height)}; }

float row_height_for(const vx_widget &w) {
    vx_font_metrics m{};
    if (vx_font *f = w.font()) {
        vx_font_get_metrics(f, &m);
    }
    return std::round(std::max(m.line_height, w.theme().font_size * 1.2f) + 10.0f);
}

// Option nodes published while a popup is open.
class OptionNodes {
  public:
    void build(vx_widget &owner, vx_a11y_node *parent, uint32_t role, const std::vector<std::string> &items) {
        clear(owner);
        if (parent == nullptr) {
            return;
        }
        for (const std::string &item : items) {
            vx_a11y_node *n = nullptr;
            if (vx_a11y_node_add_child(parent, role, &n) != VX_OK) {
                break;
            }
            try {
                nodes_.push_back(n);
            } catch (const std::bad_alloc &) {
                vx_a11y_node_remove(n);
                break;
            }
            vx_a11y_node_set_label(n, item.c_str());
            vx_a11y_node_add_action(n, VX_A11Y_ACTION_CLICK);
            owner.window->register_node(&owner, n);
        }
        owner.window->a11y_dirty = true;
    }
    void update(const std::vector<vx_rect> &bounds, long highlight, long selected) {
        const auto total = static_cast<uint32_t>(nodes_.size());
        for (size_t i = 0; i < nodes_.size(); ++i) {
            uint32_t st = VX_A11Y_STATE_FOCUSABLE;
            if (static_cast<long>(i) == highlight || static_cast<long>(i) == selected) {
                st |= VX_A11Y_STATE_SELECTED;
            }
            if (i < bounds.size() && empty(bounds[i])) {
                st |= VX_A11Y_STATE_HIDDEN; // scrolled out of the popup
            }
            vx_a11y_node_set_state(nodes_[i], st);
            vx_a11y_node_set_position_in_set(nodes_[i], static_cast<uint32_t>(i + 1), total);
            if (i < bounds.size() && !empty(bounds[i])) {
                vx_a11y_node_set_bounds(nodes_[i], &bounds[i]);
            }
        }
    }
    void clear(vx_widget &owner) {
        for (vx_a11y_node *n : nodes_) {
            owner.window->unregister_node(n);
            vx_a11y_node_remove(n);
        }
        if (!nodes_.empty()) {
            owner.window->a11y_dirty = true;
        }
        nodes_.clear();
    }
    vx_a11y_node *at(long i) const {
        return i >= 0 && static_cast<size_t>(i) < nodes_.size() ? nodes_[static_cast<size_t>(i)] : nullptr;
    }
    long index_of(vx_a11y_node_id id) const {
        for (size_t i = 0; i < nodes_.size(); ++i) {
            if (vx_a11y_node_get_id(nodes_[i]) == id) {
                return static_cast<long>(i);
            }
        }
        return -1;
    }

  private:
    std::vector<vx_a11y_node *> nodes_;
};

// ---- Dropdown --------------------------------------------------------------------

class Dropdown final : public vx_widget {
  public:
    explicit Dropdown(UiWindow *w) : vx_widget(VX_WIDGET_DROPDOWN, w) {}
    ~Dropdown() override {
        if (open_) {
            window->close_overlay(this);
        }
        options_.clear(*this);
    }

    uint32_t a11y_role() const override { return VX_A11Y_ROLE_COMBO_BOX; }
    bool focusable() const override { return true; }
    bool popup_in_self() const override { return true; }
    bool measures() const override { return true; }
    vx_size measure(vx_size available) override {
        (void)available;
        float w = 0.0f;
        float h = 0.0f;
        TextBlock b;
        for (const std::string &item : items) {
            b.update(text_context(), font(), item, -1.0f);
            w = std::max(w, b.size().width);
            h = std::max(h, b.size().height);
        }
        if (!placeholder.empty()) {
            b.update(text_context(), font(), placeholder, -1.0f);
            w = std::max(w, b.size().width);
        }
        return ceil_size(vx_size{std::max(w + 48.0f, 120.0f), std::max(h + 10.0f, control_height())});
    }

    bool has_value() const override { return true; }
    double get_value() const override { return static_cast<double>(selected_); }
    void set_value(double v, bool from_user) override {
        long n = std::lround(v);
        if (!std::isfinite(v) || n < -1 || n >= static_cast<long>(items.size())) {
            n = -1;
        }
        if (n == selected_) {
            return;
        }
        selected_ = n;
        invalidate();
        update_a11y();
        notify_value_binding();
        emit(VX_WIDGET_ON_CHANGE);
        (void)from_user;
    }
    void items_changed() override {
        if (selected_ >= static_cast<long>(items.size())) {
            selected_ = -1;
        }
        rows_.clear();
        if (open_) {
            close();
        }
        relayout();
        update_a11y();
    }

    bool open(const vx_point *at) override {
        (void)at;
        if (open_ || items.empty() || !is_enabled_in_tree() || !is_shown_in_tree()) {
            return open_;
        }
        open_ = true;
        highlight_ = selected_ >= 0 ? selected_ : 0;
        popup_scroll_ = 0;
        window->open_overlay(this);
        keep_visible();
        window->damage(inset(popup_rect(), -16.0f, -16.0f));
        options_.build(*this, a11y, VX_A11Y_ROLE_LIST_ITEM, items);
        update_a11y();
        window->sync_a11y_focus();
        return true;
    }
    bool close() override {
        if (!open_) {
            return false;
        }
        window->damage(inset(popup_rect(), -16.0f, -16.0f));
        open_ = false;
        hot_ = -1;
        window->close_overlay(this);
        options_.clear(*this);
        update_a11y();
        window->sync_a11y_focus();
        invalidate();
        return true;
    }
    bool is_open() const override { return open_; }
    void activate() override {
        if (open_) {
            close();
        } else {
            open(nullptr);
        }
    }

    vx_widget *hit_test(vx_point p) override {
        if (open_ && contains(popup_rect(), p)) {
            return this;
        }
        if (!shown || !contains(visible, p)) {
            return nullptr;
        }
        return this;
    }

    bool on_key(const vx_event_key &k) override {
        const uint32_t mods = k.modifiers & kModMask;
        const long n = static_cast<long>(items.size());
        if (n == 0) {
            return false;
        }
        if (!open_) {
            if (mods == 0U && (k.keycode == VX_KEY_SPACE || k.keycode == VX_KEY_ENTER ||
                               k.keycode == VX_KEY_KP_ENTER || k.keycode == VX_KEY_F4)) {
                open(nullptr);
                return true;
            }
            if (mods == VX_MOD_ALT && k.keycode == VX_KEY_DOWN) {
                open(nullptr);
                return true;
            }
            if (mods != 0U) {
                return false;
            }
            // Closed: arrows change the selection directly.
            switch (k.keycode) {
            case VX_KEY_UP:
                set_value(static_cast<double>(selected_ <= 0 ? 0 : selected_ - 1), true);
                return true;
            case VX_KEY_DOWN:
                set_value(static_cast<double>(std::min(n - 1, selected_ + 1)), true);
                return true;
            case VX_KEY_HOME:
                set_value(0.0, true);
                return true;
            case VX_KEY_END:
                set_value(static_cast<double>(n - 1), true);
                return true;
            default:
                return false;
            }
        }
        if (mods == VX_MOD_ALT && k.keycode == VX_KEY_UP) {
            choose(highlight_);
            return true;
        }
        if ((mods & ~VX_MOD_SHIFT) != 0U) {
            return false;
        }
        const long page = static_cast<long>(kMaxPopupRows) - 1;
        switch (k.keycode) {
        case VX_KEY_UP:
            move_highlight(std::max(0L, highlight_ - 1));
            return true;
        case VX_KEY_DOWN:
            move_highlight(std::min(n - 1, highlight_ + 1));
            return true;
        case VX_KEY_PAGE_UP:
            move_highlight(std::max(0L, highlight_ - page));
            return true;
        case VX_KEY_PAGE_DOWN:
            move_highlight(std::min(n - 1, highlight_ + page));
            return true;
        case VX_KEY_HOME:
            move_highlight(0);
            return true;
        case VX_KEY_END:
            move_highlight(n - 1);
            return true;
        case VX_KEY_ENTER:
        case VX_KEY_KP_ENTER:
        case VX_KEY_SPACE:
            choose(highlight_);
            return true;
        case VX_KEY_ESCAPE:
        case VX_KEY_F4:
            close();
            return true;
        default:
            return false; // Tab closes the popup and moves focus
        }
    }

    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != VX_MOUSE_LEFT) {
            return false;
        }
        if (open_ && contains(popup_rect(), e.pos)) {
            const long row = row_at(e.pos);
            if (row >= 0) {
                choose(row);
            }
            return false;
        }
        activate();
        return false;
    }
    void on_mouse_move(vx_point p) override {
        const long row = open_ ? row_at(p) : -1;
        if (row != hot_) {
            hot_ = row;
            if (row >= 0) {
                highlight_ = row;
                sync_options();
            }
            window->damage(popup_rect());
        }
    }
    bool on_wheel(const vx_event_wheel &w, vx_point p) override {
        (void)p;
        if (!open_ || items.size() <= kMaxPopupRows || w.delta_y == 0.0f) {
            return open_;
        }
        const long max_scroll = static_cast<long>(items.size() - kMaxPopupRows);
        popup_scroll_ = std::clamp(popup_scroll_ - static_cast<long>(std::lround(w.delta_y * 3.0f)), 0L, max_scroll);
        sync_options();
        window->damage(popup_rect());
        return true;
    }

    void paint(Painter &p) override {
        const Theme &t = theme();
        const float r = t.control_radius;
        const bool on = is_enabled_in_tree();
        if (has_focus() && window->focus_visible) {
            p.focus_ring(frame, r);
        }
        vx_color fill = t.control_bg;
        if (on && (hovered || open_)) {
            fill = t.control_hover;
        }
        p.bordered(frame, r, fill, open_ ? t.accent : t.control_border);
        const bool has_sel = selected_ >= 0 && static_cast<size_t>(selected_) < items.size();
        const std::string &shown_text = has_sel ? items[static_cast<size_t>(selected_)] : placeholder;
        block_.update(text_context(), font(), shown_text, -1.0f);
        const vx_size s = block_.size();
        const vx_rect clip = intersect(inset(frame, 8.0f, 0.0f), visible);
        const vx_color saved = p.bg;
        p.bg = fill;
        p.text(block_, vx_point{frame.x + 10.0f, frame.y + std::round((frame.height - s.height) * 0.5f)},
               !on ? t.text_disabled : (has_sel ? t.text : t.text_secondary), &clip);
        p.icon(Icon::ChevronDown, vx_point{frame.x + frame.width - 16.0f, frame.y + frame.height * 0.5f},
               on ? t.text_secondary : t.text_disabled);
        p.bg = saved;
    }

    // The popup, drawn by the window's overlay pass while open.
    void paint_overlay(Painter &p) override {
        if (!open_) {
            return;
        }
        const Theme &t = theme();
        const vx_rect pr = popup_rect();
        if (empty(intersect(inset(pr, -16.0f, -16.0f), p.damage))) {
            return;
        }
        const float r = t.control_radius;
        p.shadow(pr, r, 6.0f, vx_point{0.0f, 3.0f}, t.shadow);
        p.bordered(pr, r, t.surface, t.surface_border);
        p.push_clip(inset(pr, 1.0f, 1.0f));
        const vx_color saved = p.bg;
        const float rh = row_height_for(*this);
        const size_t first = static_cast<size_t>(popup_scroll_);
        const size_t last = std::min(items.size(), first + kMaxPopupRows);
        if (rows_.size() != items.size()) {
            rows_.clear();
            rows_.resize(items.size());
        }
        for (size_t i = first; i < last; ++i) {
            const vx_rect row{pr.x + 4.0f, pr.y + 4.0f + static_cast<float>(i - first) * rh, pr.width - 8.0f, rh};
            const bool hl = static_cast<long>(i) == highlight_;
            vx_color fg = t.text;
            p.bg = t.surface;
            if (hl) {
                p.round(row, r, t.selection);
                p.bg = t.selection;
                fg = t.selection_text;
            }
            rows_[i].update(text_context(), font(), items[i], -1.0f);
            const vx_size s = rows_[i].size();
            const vx_rect clip = inset(row, 6.0f, 0.0f);
            p.text(rows_[i], vx_point{row.x + 24.0f, row.y + std::round((rh - s.height) * 0.5f)}, fg, &clip);
            if (static_cast<long>(i) == selected_) {
                p.icon(Icon::Check, vx_point{row.x + 12.0f, row.y + rh * 0.5f}, hl ? t.selection_text : t.accent);
            }
        }
        if (items.size() > kMaxPopupRows) {
            const float track = pr.height - 8.0f;
            const float h = std::max(16.0f, track * static_cast<float>(kMaxPopupRows) / static_cast<float>(items.size()));
            const float y = pr.y + 4.0f + (track - h) * static_cast<float>(popup_scroll_) /
                                              static_cast<float>(items.size() - kMaxPopupRows);
            p.round(vx_rect{pr.x + pr.width - 6.0f, y, 3.0f, h}, 1.5f, with_alpha(t.text_secondary, 0.5f));
        }
        p.bg = saved;
        p.pop_clip();
    }

    void update_a11y() override {
        vx_widget::update_a11y();
        if (a11y == nullptr) {
            return;
        }
        const bool has_sel = selected_ >= 0 && static_cast<size_t>(selected_) < items.size();
        vx_a11y_node_set_value(a11y, has_sel ? items[static_cast<size_t>(selected_)].c_str() : "");
        uint32_t st = vx_a11y_node_get_state(a11y);
        if (open_) {
            st |= VX_A11Y_STATE_EXPANDED;
        }
        vx_a11y_node_set_state(a11y, st);
        vx_a11y_node_add_action(a11y, VX_A11Y_ACTION_CLICK);
        sync_options();
    }
    vx_a11y_node *a11y_focus_node() override {
        if (open_) {
            if (vx_a11y_node *n = options_.at(highlight_)) {
                return n;
            }
        }
        return a11y;
    }
    bool owns_a11y_node(vx_a11y_node_id id) const override {
        return vx_widget::owns_a11y_node(id) || options_.index_of(id) >= 0;
    }
    bool on_a11y_action(const A11yAction &a) override {
        const long i = options_.index_of(a.target);
        if (i >= 0) {
            if (a.action == VX_A11Y_ACTION_CLICK) {
                choose(i);
                return true;
            }
            if (a.action == VX_A11Y_ACTION_FOCUS || a.action == VX_A11Y_ACTION_SCROLL_INTO_VIEW) {
                move_highlight(i);
                return true;
            }
            return false;
        }
        if (a.action == VX_A11Y_ACTION_SET_VALUE) {
            for (size_t j = 0; j < items.size(); ++j) {
                if (items[j] == a.value) {
                    set_value(static_cast<double>(j), true);
                    return true;
                }
            }
            return false;
        }
        return vx_widget::on_a11y_action(a);
    }

  private:
    vx_rect popup_rect() const {
        const float rh = row_height_for(*this);
        const size_t rows = std::min(items.size(), kMaxPopupRows);
        const float h = static_cast<float>(rows) * rh + 8.0f;
        const float below = frame.y + frame.height + 4.0f;
        float y = below;
        if (below + h > window->height - 4.0f && frame.y - 4.0f - h >= window->titlebar_height()) {
            y = frame.y - 4.0f - h; // no room below: open upward
        }
        return vx_rect{frame.x, y, frame.width, h};
    }
    long row_at(vx_point p) const {
        const vx_rect pr = popup_rect();
        if (!contains(inset(pr, 4.0f, 4.0f), p)) {
            return -1;
        }
        const long row = popup_scroll_ + static_cast<long>(std::floor((p.y - pr.y - 4.0f) / row_height_for(*this)));
        return row >= 0 && row < static_cast<long>(items.size()) ? row : -1;
    }
    void keep_visible() {
        const long rows = static_cast<long>(kMaxPopupRows);
        if (highlight_ < popup_scroll_) {
            popup_scroll_ = highlight_;
        } else if (highlight_ >= popup_scroll_ + rows) {
            popup_scroll_ = highlight_ - rows + 1;
        }
        popup_scroll_ = std::clamp(popup_scroll_, 0L, std::max(0L, static_cast<long>(items.size()) - rows));
    }
    void move_highlight(long i) {
        if (i == highlight_) {
            return;
        }
        highlight_ = i;
        keep_visible();
        sync_options();
        window->damage(popup_rect());
        window->sync_a11y_focus();
    }
    void choose(long i) {
        close();
        if (i >= 0) {
            set_value(static_cast<double>(i), true);
        }
    }
    void sync_options() {
        if (!open_) {
            return;
        }
        const vx_rect pr = popup_rect();
        const float rh = row_height_for(*this);
        std::vector<vx_rect> bounds;
        try {
            bounds.resize(items.size(), vx_rect{0.0f, 0.0f, 0.0f, 0.0f});
        } catch (const std::bad_alloc &) {
            return;
        }
        for (size_t i = 0; i < items.size(); ++i) {
            const long rel = static_cast<long>(i) - popup_scroll_;
            if (rel >= 0 && rel < static_cast<long>(kMaxPopupRows)) {
                bounds[i] = vx_rect{pr.x + 4.0f, pr.y + 4.0f + static_cast<float>(rel) * rh, pr.width - 8.0f, rh};
            }
        }
        options_.update(bounds, highlight_, -1);
        window->a11y_dirty = true;
    }

    long selected_ = -1;
    long highlight_ = 0;
    long hot_ = -1;
    long popup_scroll_ = 0;
    bool open_ = false;
    TextBlock block_;
    std::vector<TextBlock> rows_;
    OptionNodes options_;
};

// ---- Modal -----------------------------------------------------------------------

class Modal final : public vx_widget {
  public:
    explicit Modal(UiWindow *w) : vx_widget(VX_WIDGET_MODAL, w) {
        overlay = true;
        vx_layout_node *n = nullptr;
        if (vx_layout_node_create(&n) == VX_OK) {
            content_.reset(n);
            set_content_style();
        }
    }
    ~Modal() override {
        if (open_) {
            window->close_overlay(this);
        }
        // Children's layout nodes live under content_: destroy them first.
        while (!children.empty()) {
            children.pop_back();
        }
    }

    vx_layout_node *content_node() override { return content_.get(); }
    uint32_t a11y_role() const override { return VX_A11Y_ROLE_DIALOG; }
    void on_theme_changed() override {
        title_.reset();
        set_content_style();
    }
    void text_changed(bool from_user) override {
        title_.reset();
        set_content_style();
        vx_widget::text_changed(from_user);
    }

    bool open(const vx_point *at) override {
        (void)at;
        if (open_) {
            return true;
        }
        open_ = true;
        opening_ = true;
        window->open_overlay(this);
        opening_ = false;
        // What is on screen is dimmed as it is; only what changes under
        // the dialog (the focus leaving it) is repainted.
        window->request_dim();
        // Focus moves into the dialog.
        std::vector<vx_widget *> ring;
        for (auto &c : children) {
            window->collect_focusable(c.get(), ring);
        }
        window->set_focus(ring.empty() ? nullptr : ring.front(), window->focus_visible);
        refresh_tree_a11y(this);
        window->sync_a11y_focus();
        return true;
    }
    bool close() override {
        if (!open_) {
            return false;
        }
        open_ = false;
        window->close_overlay(this); // restores the focus it had before
        window->damage(vx_rect{0.0f, 0.0f, window->width, window->height});
        refresh_tree_a11y(this);
        emit(VX_WIDGET_ON_CLOSE);
        return true;
    }
    bool is_open() const override { return open_; }

    void placed_self(vx_point &child_offset) override {
        (void)child_offset;
        if (!content_) {
            return;
        }
        const vx_rect area = window->content_rect();
        vx_layout_style own{};
        vx_layout_node_get_style(node, &own);
        float max_w = std::max(120.0f, area.width - 48.0f);
        float want_w = std::min(max_w, 440.0f);
        if (own.width.unit == VX_UNIT_POINTS && own.width.value > 0.0f) {
            want_w = std::min(max_w, own.width.value);
        }
        vx_layout_style st{};
        vx_layout_node_get_style(content_.get(), &st);
        st.width = vx_dimension{want_w, VX_UNIT_POINTS};
        st.height = own.height.unit == VX_UNIT_POINTS && own.height.value > 0.0f
                        ? vx_dimension{std::min(own.height.value, area.height - 48.0f), VX_UNIT_POINTS}
                        : vx_dimension{0.0f, VX_UNIT_AUTO};
        vx_layout_node_set_style(content_.get(), &st);
        vx_layout_compute(content_.get(), vx_size{want_w, INFINITY});
        vx_rect cf{};
        vx_layout_node_get_frame(content_.get(), &cf);
        const float h = std::min(cf.height, std::max(80.0f, area.height - 48.0f));
        const vx_rect f{std::round(area.x + (area.width - want_w) * 0.5f),
                        std::round(area.y + std::max(24.0f, (area.height - h) * 0.4f)), want_w, h};
        if (!placed || !same_rect(f, frame)) {
            if (opening_) {
                window->request_dim(); // nothing was dimmed before: dim in place
            } else {
                window->damage(vx_rect{0.0f, 0.0f, window->width, window->height});
            }
            frame = f;
            visible = f;
            placed = true;
            if (a11y != nullptr) {
                vx_a11y_node_set_bounds(a11y, &frame);
                window->a11y_dirty = true;
            }
        }
    }

    vx_widget *hit_test(vx_point p) override {
        if (!open_ || !contains(frame, p)) {
            return nullptr;
        }
        for (auto it = children.rbegin(); it != children.rend(); ++it) {
            if (vx_widget *h = (*it)->hit_test(p)) {
                return h;
            }
        }
        return this;
    }

    void paint(Painter &p) override { (void)p; } // drawn by paint_overlay
    void paint_overlay(Painter &p) override {
        if (!open_) {
            return;
        }
        const Theme &t = theme();
        // Dim the window around the dialog (the panel covers the rest), only
        // where this frame repaints.
        const vx_rect all{0.0f, 0.0f, window->width, window->height};
        const vx_rect around[4] = {
            vx_rect{0.0f, 0.0f, all.width, frame.y},
            vx_rect{0.0f, frame.y + frame.height, all.width, all.height - frame.y - frame.height},
            vx_rect{0.0f, frame.y, frame.x, frame.height},
            vx_rect{frame.x + frame.width, frame.y, all.width - frame.x - frame.width, frame.height},
        };
        for (const vx_rect &r : around) {
            const vx_rect d = intersect(r, p.damage);
            if (!empty(d)) {
                p.fill(d, t.overlay);
            }
        }
        const float r = std::max(t.control_radius * 2.0f, 8.0f);
        p.shadow(frame, r, 8.0f, vx_point{0.0f, 6.0f}, t.shadow);
        p.bordered(frame, r, t.surface, t.surface_border);
        if (!text.empty()) {
            title_.update(text_context(), font(1.15f, VX_FONT_WEIGHT_SEMIBOLD), text, frame.width - 48.0f);
            const vx_color saved = p.bg;
            p.bg = t.surface;
            const vx_rect clip = inset(frame, 1.0f, 1.0f);
            p.text(title_, vx_point{frame.x + 24.0f, frame.y + 20.0f}, t.text, &clip);
            p.bg = saved;
        }
    }

    void update_a11y() override {
        vx_widget::update_a11y();
        if (a11y != nullptr && open_) {
            vx_a11y_node_set_state(a11y, vx_a11y_node_get_state(a11y) | VX_A11Y_STATE_MODAL);
        }
    }

  private:
    void set_content_style() {
        if (!content_) {
            return;
        }
        float title_h = 0.0f;
        if (!text.empty() && window != nullptr) {
            title_.update(text_context(), font(1.15f, VX_FONT_WEIGHT_SEMIBOLD), text, 392.0f);
            title_h = std::ceil(title_.size().height) + 12.0f;
        }
        vx_layout_style st{};
        vx_layout_node_get_style(content_.get(), &st);
        st.direction = VX_FLEX_COLUMN;
        st.row_gap = 12.0f;
        st.align_items = VX_ALIGN_STRETCH;
        st.padding = vx_edges{24.0f, 20.0f + title_h, 24.0f, 20.0f};
        vx_layout_node_set_style(content_.get(), &st);
        if (window != nullptr) {
            window->request_layout();
        }
    }
    // Descendants' HIDDEN state follows the dialog's visibility.
    static void refresh_tree_a11y(vx_widget *w) {
        w->update_a11y();
        for (auto &c : w->children) {
            refresh_tree_a11y(c.get());
        }
    }

    LayoutPtr content_;
    bool opening_ = false; // inside open(): its first placement dims in place
    TextBlock title_;
    bool open_ = false;
};

// ---- ContextMenu -------------------------------------------------------------------

class ContextMenu final : public vx_widget {
  public:
    explicit ContextMenu(UiWindow *w) : vx_widget(VX_WIDGET_CONTEXT_MENU, w) { overlay = true; }
    ~ContextMenu() override {
        if (open_) {
            window->close_overlay(this);
        }
        options_.clear(*this);
    }

    uint32_t a11y_role() const override { return VX_A11Y_ROLE_MENU; }
    bool is_menu() const override { return true; }
    bool has_value() const override { return true; }
    double get_value() const override { return static_cast<double>(chosen_); }
    void set_value(double v, bool from_user) override {
        (void)from_user;
        const long n = std::isfinite(v) ? std::lround(v) : -1;
        chosen_ = n >= 0 && n < static_cast<long>(items.size()) ? n : -1;
    }
    void on_theme_changed() override { rows_.clear(); }
    void items_changed() override {
        rows_.clear();
        if (open_) {
            close();
        }
        update_a11y();
    }

    bool open(const vx_point *at) override {
        if (items.empty()) {
            return false;
        }
        if (open_) {
            close();
        }
        if (at != nullptr) {
            anchor_ = *at;
        } else if (window->focus != nullptr) {
            anchor_ = vx_point{window->focus->frame.x + 4.0f, window->focus->frame.y + window->focus->frame.height};
        } else {
            anchor_ = vx_point{window->width * 0.5f, window->height * 0.5f};
        }
        open_ = true;
        highlight_ = 0;
        chosen_ = -1;
        window->open_overlay(this);
        window->damage(inset(frame, -24.0f, -24.0f));
        options_.build(*this, a11y, VX_A11Y_ROLE_MENU_ITEM, items);
        sync_options();
        update_a11y();
        window->sync_a11y_focus();
        return true;
    }
    bool close() override {
        if (!open_) {
            return false;
        }
        window->damage(inset(frame, -24.0f, -24.0f));
        open_ = false;
        window->close_overlay(this);
        options_.clear(*this);
        update_a11y();
        emit(VX_WIDGET_ON_CLOSE);
        return true;
    }
    bool is_open() const override { return open_; }

    void placed_self(vx_point &child_offset) override {
        (void)child_offset;
        const float rh = row_height_for(*this);
        float w = 160.0f;
        if (rows_.size() != items.size()) {
            rows_.clear();
            rows_.resize(items.size());
        }
        for (size_t i = 0; i < items.size(); ++i) {
            rows_[i].update(text_context(), font(), items[i], -1.0f);
            w = std::max(w, std::ceil(rows_[i].size().width) + 48.0f);
        }
        const float h = static_cast<float>(items.size()) * rh + 8.0f;
        w = std::min(w, std::max(80.0f, window->width - 8.0f));
        float x = anchor_.x;
        float y = anchor_.y;
        if (x + w > window->width - 4.0f) {
            x = std::max(4.0f, x - w); // flip to the left of the pointer
        }
        if (y + h > window->height - 4.0f) {
            y = std::max(window->titlebar_height(), y - h); // flip above
        }
        const vx_rect f{std::round(x), std::round(y), w, std::min(h, window->height - y)};
        if (!placed || !same_rect(f, frame)) {
            if (placed) {
                window->damage(inset(frame, -24.0f, -24.0f));
            }
            frame = f;
            visible = f;
            placed = true;
            window->damage(inset(frame, -24.0f, -24.0f));
            if (a11y != nullptr) {
                vx_a11y_node_set_bounds(a11y, &frame);
            }
            sync_options();
        }
    }

    vx_widget *hit_test(vx_point p) override { return open_ && contains(frame, p) ? this : nullptr; }

    bool on_key(const vx_event_key &k) override {
        if (!open_) {
            return false;
        }
        const uint32_t mods = k.modifiers & kModMask;
        if ((mods & ~VX_MOD_SHIFT) != 0U) {
            return false;
        }
        const long n = static_cast<long>(items.size());
        switch (k.keycode) {
        case VX_KEY_UP:
            move_highlight(highlight_ <= 0 ? n - 1 : highlight_ - 1);
            return true;
        case VX_KEY_DOWN:
            move_highlight(highlight_ + 1 >= n ? 0 : highlight_ + 1);
            return true;
        case VX_KEY_HOME:
        case VX_KEY_PAGE_UP:
            move_highlight(0);
            return true;
        case VX_KEY_END:
        case VX_KEY_PAGE_DOWN:
            move_highlight(n - 1);
            return true;
        case VX_KEY_ENTER:
        case VX_KEY_KP_ENTER:
        case VX_KEY_SPACE:
            choose(highlight_);
            return true;
        case VX_KEY_ESCAPE:
        case VX_KEY_F10:
            close();
            return true;
        case VX_KEY_TAB:
            return false; // closes the menu and moves focus
        default:
            return true; // menus swallow other keys while open
        }
    }

    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != VX_MOUSE_LEFT && e.button != VX_MOUSE_RIGHT) {
            return false;
        }
        const long row = row_at(e.pos);
        if (row >= 0) {
            choose(row);
        }
        return false;
    }
    void on_mouse_move(vx_point p) override {
        const long row = row_at(p);
        if (row >= 0 && row != highlight_) {
            move_highlight(row);
        }
    }

    void paint(Painter &p) override { (void)p; }
    void paint_overlay(Painter &p) override {
        if (!open_ || empty(intersect(inset(frame, -24.0f, -24.0f), p.damage))) {
            return;
        }
        const Theme &t = theme();
        const float r = t.control_radius;
        p.shadow(frame, r, 8.0f, vx_point{0.0f, 4.0f}, t.shadow);
        p.bordered(frame, r, t.surface, t.surface_border);
        p.push_clip(inset(frame, 1.0f, 1.0f));
        const vx_color saved = p.bg;
        const float rh = row_height_for(*this);
        for (size_t i = 0; i < items.size() && i < rows_.size(); ++i) {
            const vx_rect row{frame.x + 4.0f, frame.y + 4.0f + static_cast<float>(i) * rh, frame.width - 8.0f, rh};
            vx_color fg = t.text;
            p.bg = t.surface;
            if (static_cast<long>(i) == highlight_) {
                p.round(row, r, t.selection);
                p.bg = t.selection;
                fg = t.selection_text;
            }
            const vx_size s = rows_[i].size();
            const vx_rect clip = inset(row, 6.0f, 0.0f);
            p.text(rows_[i], vx_point{row.x + 12.0f, row.y + std::round((rh - s.height) * 0.5f)}, fg, &clip);
        }
        p.bg = saved;
        p.pop_clip();
    }

    void update_a11y() override {
        vx_widget::update_a11y();
        if (a11y != nullptr && open_) {
            vx_a11y_node_set_state(a11y, vx_a11y_node_get_state(a11y) | VX_A11Y_STATE_EXPANDED);
        }
    }
    vx_a11y_node *a11y_focus_node() override {
        if (vx_a11y_node *n = open_ ? options_.at(highlight_) : nullptr) {
            return n;
        }
        return a11y;
    }
    bool owns_a11y_node(vx_a11y_node_id id) const override {
        return vx_widget::owns_a11y_node(id) || options_.index_of(id) >= 0;
    }
    bool on_a11y_action(const A11yAction &a) override {
        const long i = options_.index_of(a.target);
        if (i >= 0) {
            if (a.action == VX_A11Y_ACTION_CLICK) {
                choose(i);
                return true;
            }
            if (a.action == VX_A11Y_ACTION_FOCUS) {
                move_highlight(i);
                return true;
            }
            return false;
        }
        return vx_widget::on_a11y_action(a);
    }

  private:
    long row_at(vx_point p) const {
        if (!open_ || !contains(inset(frame, 4.0f, 4.0f), p)) {
            return -1;
        }
        const long row = static_cast<long>(std::floor((p.y - frame.y - 4.0f) / row_height_for(*this)));
        return row >= 0 && row < static_cast<long>(items.size()) ? row : -1;
    }
    void move_highlight(long i) {
        highlight_ = i;
        sync_options();
        window->damage(frame);
        window->sync_a11y_focus();
    }
    void choose(long i) {
        chosen_ = i;
        close();
        emit(VX_WIDGET_ON_ACTIVATE);
    }
    void sync_options() {
        if (!open_) {
            return;
        }
        const float rh = row_height_for(*this);
        std::vector<vx_rect> bounds;
        try {
            bounds.reserve(items.size());
        } catch (const std::bad_alloc &) {
            return;
        }
        for (size_t i = 0; i < items.size(); ++i) {
            bounds.push_back(vx_rect{frame.x + 4.0f, frame.y + 4.0f + static_cast<float>(i) * rh, frame.width - 8.0f, rh});
        }
        options_.update(bounds, highlight_, -1);
        window->a11y_dirty = true;
    }

    vx_point anchor_{0.0f, 0.0f};
    long highlight_ = 0;
    long chosen_ = -1;
    bool open_ = false;
    std::vector<TextBlock> rows_;
    OptionNodes options_;
};

} // namespace

std::unique_ptr<vx_widget> make_dropdown(UiWindow *window) { return std::make_unique<Dropdown>(window); }
std::unique_ptr<vx_widget> make_modal(UiWindow *window) { return std::make_unique<Modal>(window); }
std::unique_ptr<vx_widget> make_context_menu(UiWindow *window) { return std::make_unique<ContextMenu>(window); }

} // namespace vexel::ui
