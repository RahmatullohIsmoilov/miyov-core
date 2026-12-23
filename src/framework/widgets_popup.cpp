// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2): Dropdown, Modal and ContextMenu.
//
// All three draw above the widget tree through the window's overlay list:
//   Dropdown     an in-flow widget whose popup list is pushed as an overlay
//                while open (it paints and hit-tests the popup itself)
//   Modal        a dialog with its own layout root, centered over a dimmed
//                window; focus and Tab stay inside it until it closes
//   ContextMenu  a menu opened at a point (right click, Shift+F10 or
//                mv_widget_open); items are chosen with the pointer or keys
//
// While a popup is open, its options are published to assistive technology
// as LIST_ITEM / MENU_ITEM nodes and the highlighted one is reported as the
// focused node, so screen readers follow the keyboard.

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <new>

namespace miyov::ui {

namespace {

constexpr size_t kMaxPopupRows = 8;

mv_size ceil_size(mv_size s) { return mv_size{std::ceil(s.width), std::ceil(s.height)}; }

float row_height_for(const mv_widget &w) {
    mv_font_metrics m{};
    if (mv_font *f = w.font()) {
        mv_font_get_metrics(f, &m);
    }
    return std::round(std::max(m.line_height, w.theme().font_size * 1.2f) + 10.0f);
}

// Option nodes published while a popup is open.
class OptionNodes {
  public:
    void build(mv_widget &owner, mv_a11y_node *parent, uint32_t role, const std::vector<std::string> &items) {
        clear(owner);
        if (parent == nullptr) {
            return;
        }
        for (const std::string &item : items) {
            mv_a11y_node *n = nullptr;
            if (mv_a11y_node_add_child(parent, role, &n) != MV_OK) {
                break;
            }
            try {
                nodes_.push_back(n);
            } catch (const std::bad_alloc &) {
                mv_a11y_node_remove(n);
                break;
            }
            mv_a11y_node_set_label(n, item.c_str());
            mv_a11y_node_add_action(n, MV_A11Y_ACTION_CLICK);
            owner.window->register_node(&owner, n);
        }
        owner.window->a11y_dirty = true;
    }
    void update(const std::vector<mv_rect> &bounds, long highlight, long selected) {
        const auto total = static_cast<uint32_t>(nodes_.size());
        for (size_t i = 0; i < nodes_.size(); ++i) {
            uint32_t st = MV_A11Y_STATE_FOCUSABLE;
            if (static_cast<long>(i) == highlight || static_cast<long>(i) == selected) {
                st |= MV_A11Y_STATE_SELECTED;
            }
            if (i < bounds.size() && empty(bounds[i])) {
                st |= MV_A11Y_STATE_HIDDEN; // scrolled out of the popup
            }
            mv_a11y_node_set_state(nodes_[i], st);
            mv_a11y_node_set_position_in_set(nodes_[i], static_cast<uint32_t>(i + 1), total);
            if (i < bounds.size() && !empty(bounds[i])) {
                mv_a11y_node_set_bounds(nodes_[i], &bounds[i]);
            }
        }
    }
    void clear(mv_widget &owner) {
        for (mv_a11y_node *n : nodes_) {
            owner.window->unregister_node(n);
            mv_a11y_node_remove(n);
        }
        if (!nodes_.empty()) {
            owner.window->a11y_dirty = true;
        }
        nodes_.clear();
    }
    mv_a11y_node *at(long i) const {
        return i >= 0 && static_cast<size_t>(i) < nodes_.size() ? nodes_[static_cast<size_t>(i)] : nullptr;
    }
    long index_of(mv_a11y_node_id id) const {
        for (size_t i = 0; i < nodes_.size(); ++i) {
            if (mv_a11y_node_get_id(nodes_[i]) == id) {
                return static_cast<long>(i);
            }
        }
        return -1;
    }

  private:
    std::vector<mv_a11y_node *> nodes_;
};

// ---- Dropdown --------------------------------------------------------------------

class Dropdown final : public mv_widget {
  public:
    explicit Dropdown(UiWindow *w) : mv_widget(MV_WIDGET_DROPDOWN, w) {}
    ~Dropdown() override {
        if (open_) {
            window->close_overlay(this);
        }
        options_.clear(*this);
    }

    uint32_t a11y_role() const override { return MV_A11Y_ROLE_COMBO_BOX; }
    bool focusable() const override { return true; }
    bool popup_in_self() const override { return true; }
    bool measures() const override { return true; }
    mv_size measure(mv_size available) override {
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
        return ceil_size(mv_size{std::max(w + 48.0f, 120.0f), std::max(h + 10.0f, control_height())});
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
        emit(MV_WIDGET_EVENT_CHANGE);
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

    bool open(const mv_point *at) override {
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
        options_.build(*this, a11y, MV_A11Y_ROLE_LIST_ITEM, items);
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

    mv_widget *hit_test(mv_point p) override {
        if (open_ && contains(popup_rect(), p)) {
            return this;
        }
        if (!shown || !contains(visible, p)) {
            return nullptr;
        }
        return this;
    }

    bool on_key(const mv_event_key &k) override {
        const uint32_t mods = k.modifiers & kModMask;
        const long n = static_cast<long>(items.size());
        if (n == 0) {
            return false;
        }
        if (!open_) {
            if (mods == 0U && (k.keycode == MV_KEY_SPACE || k.keycode == MV_KEY_ENTER ||
                               k.keycode == MV_KEY_KP_ENTER || k.keycode == MV_KEY_F4)) {
                open(nullptr);
                return true;
            }
            if (mods == MV_MOD_ALT && k.keycode == MV_KEY_DOWN) {
                open(nullptr);
                return true;
            }
            if (mods != 0U) {
                return false;
            }
            // Closed: arrows change the selection directly.
            switch (k.keycode) {
            case MV_KEY_UP:
                set_value(static_cast<double>(selected_ <= 0 ? 0 : selected_ - 1), true);
                return true;
            case MV_KEY_DOWN:
                set_value(static_cast<double>(std::min(n - 1, selected_ + 1)), true);
                return true;
            case MV_KEY_HOME:
                set_value(0.0, true);
                return true;
            case MV_KEY_END:
                set_value(static_cast<double>(n - 1), true);
                return true;
            default:
                return false;
            }
        }
        if (mods == MV_MOD_ALT && k.keycode == MV_KEY_UP) {
            choose(highlight_);
            return true;
        }
        if ((mods & ~MV_MOD_SHIFT) != 0U) {
            return false;
        }
        const long page = static_cast<long>(kMaxPopupRows) - 1;
        switch (k.keycode) {
        case MV_KEY_UP:
            move_highlight(std::max(0L, highlight_ - 1));
            return true;
        case MV_KEY_DOWN:
            move_highlight(std::min(n - 1, highlight_ + 1));
            return true;
        case MV_KEY_PAGE_UP:
            move_highlight(std::max(0L, highlight_ - page));
            return true;
        case MV_KEY_PAGE_DOWN:
            move_highlight(std::min(n - 1, highlight_ + page));
            return true;
        case MV_KEY_HOME:
            move_highlight(0);
            return true;
        case MV_KEY_END:
            move_highlight(n - 1);
            return true;
        case MV_KEY_ENTER:
        case MV_KEY_KP_ENTER:
        case MV_KEY_SPACE:
            choose(highlight_);
            return true;
        case MV_KEY_ESCAPE:
        case MV_KEY_F4:
            close();
            return true;
        default:
            return false; // Tab closes the popup and moves focus
        }
    }

    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != MV_MOUSE_LEFT) {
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
    void on_mouse_move(mv_point p) override {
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
    bool on_wheel(const mv_event_wheel &w, mv_point p) override {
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
        mv_color fill = t.control_bg;
        if (on && (hovered || open_)) {
            fill = t.control_hover;
        }
        p.bordered(frame, r, fill, open_ ? t.accent : t.control_border);
        const bool has_sel = selected_ >= 0 && static_cast<size_t>(selected_) < items.size();
        const std::string &shown_text = has_sel ? items[static_cast<size_t>(selected_)] : placeholder;
        block_.update(text_context(), font(), shown_text, -1.0f);
        const mv_size s = block_.size();
        const mv_rect clip = intersect(inset(frame, 8.0f, 0.0f), visible);
        const mv_color saved = p.bg;
        p.bg = fill;
        p.text(block_, mv_point{frame.x + 10.0f, frame.y + std::round((frame.height - s.height) * 0.5f)},
               !on ? t.text_disabled : (has_sel ? t.text : t.text_secondary), &clip);
        p.icon(Icon::ChevronDown, mv_point{frame.x + frame.width - 16.0f, frame.y + frame.height * 0.5f},
               on ? t.text_secondary : t.text_disabled);
        p.bg = saved;
    }

    // The popup, drawn by the window's overlay pass while open.
    void paint_overlay(Painter &p) override {
        if (!open_) {
            return;
        }
        const Theme &t = theme();
        const mv_rect pr = popup_rect();
        if (empty(intersect(inset(pr, -16.0f, -16.0f), p.damage))) {
            return;
        }
        const float r = t.control_radius;
        p.shadow(pr, r, 6.0f, mv_point{0.0f, 3.0f}, t.shadow);
        p.bordered(pr, r, t.surface, t.surface_border);
        p.push_clip(inset(pr, 1.0f, 1.0f));
        const mv_color saved = p.bg;
        const float rh = row_height_for(*this);
        const size_t first = static_cast<size_t>(popup_scroll_);
        const size_t last = std::min(items.size(), first + kMaxPopupRows);
        if (rows_.size() != items.size()) {
            rows_.clear();
            rows_.resize(items.size());
        }
        for (size_t i = first; i < last; ++i) {
            const mv_rect row{pr.x + 4.0f, pr.y + 4.0f + static_cast<float>(i - first) * rh, pr.width - 8.0f, rh};
            const bool hl = static_cast<long>(i) == highlight_;
            mv_color fg = t.text;
            p.bg = t.surface;
            if (hl) {
                p.round(row, r, t.selection);
                p.bg = t.selection;
                fg = t.selection_text;
            }
            rows_[i].update(text_context(), font(), items[i], -1.0f);
            const mv_size s = rows_[i].size();
            const mv_rect clip = inset(row, 6.0f, 0.0f);
            p.text(rows_[i], mv_point{row.x + 24.0f, row.y + std::round((rh - s.height) * 0.5f)}, fg, &clip);
            if (static_cast<long>(i) == selected_) {
                p.icon(Icon::Check, mv_point{row.x + 12.0f, row.y + rh * 0.5f}, hl ? t.selection_text : t.accent);
            }
        }
        if (items.size() > kMaxPopupRows) {
            const float track = pr.height - 8.0f;
            const float h = std::max(16.0f, track * static_cast<float>(kMaxPopupRows) / static_cast<float>(items.size()));
            const float y = pr.y + 4.0f + (track - h) * static_cast<float>(popup_scroll_) /
                                              static_cast<float>(items.size() - kMaxPopupRows);
            p.round(mv_rect{pr.x + pr.width - 6.0f, y, 3.0f, h}, 1.5f, with_alpha(t.text_secondary, 0.5f));
        }
        p.bg = saved;
        p.pop_clip();
    }

    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y == nullptr) {
            return;
        }
        const bool has_sel = selected_ >= 0 && static_cast<size_t>(selected_) < items.size();
        mv_a11y_node_set_value(a11y, has_sel ? items[static_cast<size_t>(selected_)].c_str() : "");
        uint32_t st = mv_a11y_node_get_state(a11y);
        if (open_) {
            st |= MV_A11Y_STATE_EXPANDED;
        }
        mv_a11y_node_set_state(a11y, st);
        mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_CLICK);
        sync_options();
    }
    mv_a11y_node *a11y_focus_node() override {
        if (open_) {
            if (mv_a11y_node *n = options_.at(highlight_)) {
                return n;
            }
        }
        return a11y;
    }
    bool owns_a11y_node(mv_a11y_node_id id) const override {
        return mv_widget::owns_a11y_node(id) || options_.index_of(id) >= 0;
    }
    bool on_a11y_action(const A11yAction &a) override {
        const long i = options_.index_of(a.target);
        if (i >= 0) {
            if (a.action == MV_A11Y_ACTION_CLICK) {
                choose(i);
                return true;
            }
            if (a.action == MV_A11Y_ACTION_FOCUS || a.action == MV_A11Y_ACTION_SCROLL_INTO_VIEW) {
                move_highlight(i);
                return true;
            }
            return false;
        }
        if (a.action == MV_A11Y_ACTION_SET_VALUE) {
            for (size_t j = 0; j < items.size(); ++j) {
                if (items[j] == a.value) {
                    set_value(static_cast<double>(j), true);
                    return true;
                }
            }
            return false;
        }
        return mv_widget::on_a11y_action(a);
    }

  private:
    mv_rect popup_rect() const {
        const float rh = row_height_for(*this);
        const size_t rows = std::min(items.size(), kMaxPopupRows);
        const float h = static_cast<float>(rows) * rh + 8.0f;
        const float below = frame.y + frame.height + 4.0f;
        float y = below;
        if (below + h > window->height - 4.0f && frame.y - 4.0f - h >= window->titlebar_height()) {
            y = frame.y - 4.0f - h; // no room below: open upward
        }
        return mv_rect{frame.x, y, frame.width, h};
    }
    long row_at(mv_point p) const {
        const mv_rect pr = popup_rect();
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
        const mv_rect pr = popup_rect();
        const float rh = row_height_for(*this);
        std::vector<mv_rect> bounds;
        try {
            bounds.resize(items.size(), mv_rect{0.0f, 0.0f, 0.0f, 0.0f});
        } catch (const std::bad_alloc &) {
            return;
        }
        for (size_t i = 0; i < items.size(); ++i) {
            const long rel = static_cast<long>(i) - popup_scroll_;
            if (rel >= 0 && rel < static_cast<long>(kMaxPopupRows)) {
                bounds[i] = mv_rect{pr.x + 4.0f, pr.y + 4.0f + static_cast<float>(rel) * rh, pr.width - 8.0f, rh};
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

class Modal final : public mv_widget {
  public:
    explicit Modal(UiWindow *w) : mv_widget(MV_WIDGET_MODAL, w) {
        overlay = true;
        mv_layout_node *n = nullptr;
        if (mv_layout_node_create(&n) == MV_OK) {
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

    mv_layout_node *content_node() override { return content_.get(); }
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_DIALOG; }
    void on_theme_changed() override {
        title_.reset();
        set_content_style();
    }
    void text_changed(bool from_user) override {
        title_.reset();
        set_content_style();
        mv_widget::text_changed(from_user);
    }

    bool open(const mv_point *at) override {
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
        std::vector<mv_widget *> ring;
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
        window->damage(mv_rect{0.0f, 0.0f, window->width, window->height});
        refresh_tree_a11y(this);
        emit(MV_WIDGET_EVENT_CLOSE);
        return true;
    }
    bool is_open() const override { return open_; }

    void placed_self(mv_point &child_offset) override {
        (void)child_offset;
        if (!content_) {
            return;
        }
        const mv_rect area = window->content_rect();
        mv_layout_style own{};
        own.struct_size = sizeof(own);
        mv_layout_node_get_style(node, &own);
        float max_w = std::max(120.0f, area.width - 48.0f);
        float want_w = std::min(max_w, 440.0f);
        if (own.width.unit == MV_UNIT_POINTS && own.width.value > 0.0f) {
            want_w = std::min(max_w, own.width.value);
        }
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_layout_node_get_style(content_.get(), &st);
        st.width = mv_dimension{want_w, MV_UNIT_POINTS};
        st.height = own.height.unit == MV_UNIT_POINTS && own.height.value > 0.0f
                        ? mv_dimension{std::min(own.height.value, area.height - 48.0f), MV_UNIT_POINTS}
                        : mv_dimension{0.0f, MV_UNIT_AUTO};
        mv_layout_node_set_style(content_.get(), &st);
        mv_layout_compute(content_.get(), mv_size{want_w, INFINITY});
        mv_rect cf{};
        mv_layout_node_get_frame(content_.get(), &cf);
        const float h = std::min(cf.height, std::max(80.0f, area.height - 48.0f));
        const mv_rect f{std::round(area.x + (area.width - want_w) * 0.5f),
                        std::round(area.y + std::max(24.0f, (area.height - h) * 0.4f)), want_w, h};
        if (!placed || !same_rect(f, frame)) {
            if (opening_) {
                window->request_dim(); // nothing was dimmed before: dim in place
            } else {
                window->damage(mv_rect{0.0f, 0.0f, window->width, window->height});
            }
            frame = f;
            visible = f;
            placed = true;
            if (a11y != nullptr) {
                mv_a11y_node_set_bounds(a11y, &frame);
                window->a11y_dirty = true;
            }
        }
    }

    mv_widget *hit_test(mv_point p) override {
        if (!open_ || !contains(frame, p)) {
            return nullptr;
        }
        for (auto it = children.rbegin(); it != children.rend(); ++it) {
            if (mv_widget *h = (*it)->hit_test(p)) {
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
        const mv_rect all{0.0f, 0.0f, window->width, window->height};
        const mv_rect around[4] = {
            mv_rect{0.0f, 0.0f, all.width, frame.y},
            mv_rect{0.0f, frame.y + frame.height, all.width, all.height - frame.y - frame.height},
            mv_rect{0.0f, frame.y, frame.x, frame.height},
            mv_rect{frame.x + frame.width, frame.y, all.width - frame.x - frame.width, frame.height},
        };
        for (const mv_rect &r : around) {
            const mv_rect d = intersect(r, p.damage);
            if (!empty(d)) {
                p.fill(d, t.overlay);
            }
        }
        const float r = std::max(t.control_radius * 2.0f, 8.0f);
        p.shadow(frame, r, 8.0f, mv_point{0.0f, 6.0f}, t.shadow);
        p.bordered(frame, r, t.surface, t.surface_border);
        if (!text.empty()) {
            title_.update(text_context(), font(1.15f, MV_FONT_WEIGHT_SEMIBOLD), text, frame.width - 48.0f);
            const mv_color saved = p.bg;
            p.bg = t.surface;
            const mv_rect clip = inset(frame, 1.0f, 1.0f);
            p.text(title_, mv_point{frame.x + 24.0f, frame.y + 20.0f}, t.text, &clip);
            p.bg = saved;
        }
    }

    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y != nullptr && open_) {
            mv_a11y_node_set_state(a11y, mv_a11y_node_get_state(a11y) | MV_A11Y_STATE_MODAL);
        }
    }

  private:
    void set_content_style() {
        if (!content_) {
            return;
        }
        float title_h = 0.0f;
        if (!text.empty() && window != nullptr) {
            title_.update(text_context(), font(1.15f, MV_FONT_WEIGHT_SEMIBOLD), text, 392.0f);
            title_h = std::ceil(title_.size().height) + 12.0f;
        }
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_layout_node_get_style(content_.get(), &st);
        st.direction = MV_FLEX_COLUMN;
        st.row_gap = 12.0f;
        st.align_items = MV_ALIGN_STRETCH;
        st.padding = mv_edges{24.0f, 20.0f + title_h, 24.0f, 20.0f};
        mv_layout_node_set_style(content_.get(), &st);
        if (window != nullptr) {
            window->request_layout();
        }
    }
    // Descendants' HIDDEN state follows the dialog's visibility.
    static void refresh_tree_a11y(mv_widget *w) {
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

class ContextMenu final : public mv_widget {
  public:
    explicit ContextMenu(UiWindow *w) : mv_widget(MV_WIDGET_CONTEXT_MENU, w) { overlay = true; }
    ~ContextMenu() override {
        if (open_) {
            window->close_overlay(this);
        }
        options_.clear(*this);
    }

    uint32_t a11y_role() const override { return MV_A11Y_ROLE_MENU; }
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

    bool open(const mv_point *at) override {
        if (items.empty()) {
            return false;
        }
        if (open_) {
            close();
        }
        if (at != nullptr) {
            anchor_ = *at;
        } else if (window->focus != nullptr) {
            anchor_ = mv_point{window->focus->frame.x + 4.0f, window->focus->frame.y + window->focus->frame.height};
        } else {
            anchor_ = mv_point{window->width * 0.5f, window->height * 0.5f};
        }
        open_ = true;
        highlight_ = 0;
        chosen_ = -1;
        window->open_overlay(this);
        window->damage(inset(frame, -24.0f, -24.0f));
        options_.build(*this, a11y, MV_A11Y_ROLE_MENU_ITEM, items);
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
        emit(MV_WIDGET_EVENT_CLOSE);
        return true;
    }
    bool is_open() const override { return open_; }

    void placed_self(mv_point &child_offset) override {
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
        const mv_rect f{std::round(x), std::round(y), w, std::min(h, window->height - y)};
        if (!placed || !same_rect(f, frame)) {
            if (placed) {
                window->damage(inset(frame, -24.0f, -24.0f));
            }
            frame = f;
            visible = f;
            placed = true;
            window->damage(inset(frame, -24.0f, -24.0f));
            if (a11y != nullptr) {
                mv_a11y_node_set_bounds(a11y, &frame);
            }
            sync_options();
        }
    }

    mv_widget *hit_test(mv_point p) override { return open_ && contains(frame, p) ? this : nullptr; }

    bool on_key(const mv_event_key &k) override {
        if (!open_) {
            return false;
        }
        const uint32_t mods = k.modifiers & kModMask;
        if ((mods & ~MV_MOD_SHIFT) != 0U) {
            return false;
        }
        const long n = static_cast<long>(items.size());
        switch (k.keycode) {
        case MV_KEY_UP:
            move_highlight(highlight_ <= 0 ? n - 1 : highlight_ - 1);
            return true;
        case MV_KEY_DOWN:
            move_highlight(highlight_ + 1 >= n ? 0 : highlight_ + 1);
            return true;
        case MV_KEY_HOME:
        case MV_KEY_PAGE_UP:
            move_highlight(0);
            return true;
        case MV_KEY_END:
        case MV_KEY_PAGE_DOWN:
            move_highlight(n - 1);
            return true;
        case MV_KEY_ENTER:
        case MV_KEY_KP_ENTER:
        case MV_KEY_SPACE:
            choose(highlight_);
            return true;
        case MV_KEY_ESCAPE:
        case MV_KEY_F10:
            close();
            return true;
        case MV_KEY_TAB:
            return false; // closes the menu and moves focus
        default:
            return true; // menus swallow other keys while open
        }
    }

    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != MV_MOUSE_LEFT && e.button != MV_MOUSE_RIGHT) {
            return false;
        }
        const long row = row_at(e.pos);
        if (row >= 0) {
            choose(row);
        }
        return false;
    }
    void on_mouse_move(mv_point p) override {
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
        p.shadow(frame, r, 8.0f, mv_point{0.0f, 4.0f}, t.shadow);
        p.bordered(frame, r, t.surface, t.surface_border);
        p.push_clip(inset(frame, 1.0f, 1.0f));
        const mv_color saved = p.bg;
        const float rh = row_height_for(*this);
        for (size_t i = 0; i < items.size() && i < rows_.size(); ++i) {
            const mv_rect row{frame.x + 4.0f, frame.y + 4.0f + static_cast<float>(i) * rh, frame.width - 8.0f, rh};
            mv_color fg = t.text;
            p.bg = t.surface;
            if (static_cast<long>(i) == highlight_) {
                p.round(row, r, t.selection);
                p.bg = t.selection;
                fg = t.selection_text;
            }
            const mv_size s = rows_[i].size();
            const mv_rect clip = inset(row, 6.0f, 0.0f);
            p.text(rows_[i], mv_point{row.x + 12.0f, row.y + std::round((rh - s.height) * 0.5f)}, fg, &clip);
        }
        p.bg = saved;
        p.pop_clip();
    }

    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y != nullptr && open_) {
            mv_a11y_node_set_state(a11y, mv_a11y_node_get_state(a11y) | MV_A11Y_STATE_EXPANDED);
        }
    }
    mv_a11y_node *a11y_focus_node() override {
        if (mv_a11y_node *n = open_ ? options_.at(highlight_) : nullptr) {
            return n;
        }
        return a11y;
    }
    bool owns_a11y_node(mv_a11y_node_id id) const override {
        return mv_widget::owns_a11y_node(id) || options_.index_of(id) >= 0;
    }
    bool on_a11y_action(const A11yAction &a) override {
        const long i = options_.index_of(a.target);
        if (i >= 0) {
            if (a.action == MV_A11Y_ACTION_CLICK) {
                choose(i);
                return true;
            }
            if (a.action == MV_A11Y_ACTION_FOCUS) {
                move_highlight(i);
                return true;
            }
            return false;
        }
        return mv_widget::on_a11y_action(a);
    }

  private:
    long row_at(mv_point p) const {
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
        emit(MV_WIDGET_EVENT_ACTIVATE);
    }
    void sync_options() {
        if (!open_) {
            return;
        }
        const float rh = row_height_for(*this);
        std::vector<mv_rect> bounds;
        try {
            bounds.reserve(items.size());
        } catch (const std::bad_alloc &) {
            return;
        }
        for (size_t i = 0; i < items.size(); ++i) {
            bounds.push_back(mv_rect{frame.x + 4.0f, frame.y + 4.0f + static_cast<float>(i) * rh, frame.width - 8.0f, rh});
        }
        options_.update(bounds, highlight_, -1);
        window->a11y_dirty = true;
    }

    mv_point anchor_{0.0f, 0.0f};
    long highlight_ = 0;
    long chosen_ = -1;
    bool open_ = false;
    std::vector<TextBlock> rows_;
    OptionNodes options_;
};

} // namespace

std::unique_ptr<mv_widget> make_dropdown(UiWindow *window) { return std::make_unique<Dropdown>(window); }
std::unique_ptr<mv_widget> make_modal(UiWindow *window) { return std::make_unique<Modal>(window); }
std::unique_ptr<mv_widget> make_context_menu(UiWindow *window) { return std::make_unique<ContextMenu>(window); }

} // namespace miyov::ui
