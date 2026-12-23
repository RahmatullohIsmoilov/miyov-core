// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2): ScrollView and ListView.
//
// ScrollView keeps its children in a layout root of its own, solved with an
// unbounded height inside the viewport width; scrolling moves the children
// and repaints only the viewport.
//
// ListView is virtualized: rows are not widgets. Only the rows inside the
// viewport are asked for their text, shaped, painted and published to
// assistive technology (with their position in the whole list), so a list
// of 10,000 or 1,000,000 rows costs the same as one screenful.

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <new>

namespace miyov::ui {

namespace {

// ---- ScrollView ----------------------------------------------------------------

class ScrollView final : public mv_widget {
  public:
    explicit ScrollView(UiWindow *w) : mv_widget(MV_WIDGET_SCROLL_VIEW, w) {
        mv_layout_node *n = nullptr;
        if (mv_layout_node_create(&n) == MV_OK) {
            content_.reset(n);
            mv_layout_style st{};
            mv_layout_style_init(&st, sizeof(st));
            st.direction = MV_FLEX_COLUMN;
            st.row_gap = 8.0f;
            st.align_items = MV_ALIGN_START;
            st.padding = mv_edges{8.0f, 8.0f, 8.0f + kScrollBarHit, 8.0f};
            mv_layout_node_set_style(n, &st);
        }
    }
    ~ScrollView() override {
        // Children's layout nodes live under content_: destroy them first.
        while (!children.empty()) {
            children.pop_back();
        }
    }
    mv_layout_node *content_node() override { return content_.get(); }
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_SCROLL_VIEW; }
    bool focusable() const override { return s_.can_scroll(); }
    bool clips_children() const override { return true; }
    bool is_scroller() const override { return true; }
    bool has_value() const override { return true; }
    double get_value() const override { return static_cast<double>(s_.offset); }
    void set_value(double v, bool from_user) override {
        (void)from_user;
        scroll_to(static_cast<float>(v));
    }

    void placed_self(mv_point &offset) override {
        if (!content_) {
            return;
        }
        mv_layout_compute(content_.get(), mv_size{frame.width, INFINITY});
        mv_rect cf{};
        mv_layout_node_get_frame(content_.get(), &cf);
        const float old_content = s_.content;
        s_.content = cf.height;
        s_.viewport = frame.height;
        if (s_.clamp() || old_content != s_.content) {
            invalidate();
            update_a11y(); // focusable once it can scroll
        }
        offset = mv_point{0.0f, -s_.offset};
    }

    mv_widget *hit_test(mv_point p) override {
        if (!shown || !contains(visible, p)) {
            return nullptr;
        }
        if (s_.over_bar(frame, p)) {
            return this;
        }
        return mv_widget::hit_test(p);
    }

    bool on_wheel(const mv_event_wheel &w, mv_point p) override {
        (void)p;
        if (!s_.can_scroll() || w.delta_y == 0.0f) {
            return false;
        }
        const float before = s_.offset;
        scroll_to(s_.offset - w.delta_y * kWheelStep);
        return s_.offset != before || true;
    }

    bool on_key(const mv_event_key &k) override {
        if ((k.modifiers & (MV_MOD_CTRL | MV_MOD_ALT | MV_MOD_SUPER | MV_MOD_SHIFT)) != 0U) {
            return false;
        }
        switch (k.keycode) {
        case MV_KEY_UP:
            scroll_to(s_.offset - 40.0f);
            return true;
        case MV_KEY_DOWN:
            scroll_to(s_.offset + 40.0f);
            return true;
        case MV_KEY_PAGE_UP:
            scroll_to(s_.offset - std::max(40.0f, frame.height - 40.0f));
            return true;
        case MV_KEY_PAGE_DOWN:
        case MV_KEY_SPACE:
            scroll_to(s_.offset + std::max(40.0f, frame.height - 40.0f));
            return true;
        case MV_KEY_HOME:
            scroll_to(0.0f);
            return true;
        case MV_KEY_END:
            scroll_to(s_.max_offset());
            return true;
        default:
            return false;
        }
    }

    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != MV_MOUSE_LEFT || !s_.over_bar(frame, e.pos)) {
            return false;
        }
        const mv_rect t = s_.thumb(frame);
        if (!contains(inset(t, -4.0f, 0.0f), e.pos)) {
            // Click in the track: jump a page toward the pointer.
            scroll_to(s_.offset + (e.pos.y < t.y ? -1.0f : 1.0f) * std::max(40.0f, frame.height - 40.0f));
            return false;
        }
        s_.dragging = true;
        s_.drag_start_y = e.pos.y;
        s_.drag_start_offset = s_.offset;
        invalidate();
        return true;
    }
    void on_mouse_drag(const MouseEvent &e) override {
        if (s_.dragging) {
            const float before = s_.offset;
            s_.drag(frame, e.pos.y);
            if (before != s_.offset) {
                scrolled();
            }
        }
    }
    void on_mouse_up(const MouseEvent &e) override {
        (void)e;
        s_.dragging = false;
        invalidate();
    }
    void on_mouse_move(mv_point p) override {
        const bool hot = s_.over_bar(frame, p);
        if (hot != bar_hot_) {
            bar_hot_ = hot;
            invalidate(mv_rect{frame.x + frame.width - kScrollBarHit, frame.y, kScrollBarHit, frame.height});
        }
    }
    void on_hover(bool inside) override {
        if (!inside && bar_hot_) {
            bar_hot_ = false;
        }
        mv_widget::on_hover(inside);
    }

    void paint(Painter &p) override {
        if (has_focus() && window->focus_visible) {
            p.focus_ring(frame, theme().control_radius);
        }
    }
    void paint_overlay(Painter &p) override { s_.paint(p, frame, bar_hot_); }

    void scroll_to_show(const mv_rect &r) override {
        const float top = frame.y;
        const float bottom = frame.y + frame.height;
        if (r.y < top) {
            scroll_to(s_.offset - (top - r.y) - 8.0f);
        } else if (r.y + r.height > bottom) {
            scroll_to(s_.offset + (r.y + r.height - bottom) + 8.0f);
        }
    }

    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y != nullptr && s_.can_scroll()) {
            mv_a11y_node_set_numeric_value(a11y, s_.offset, 0.0, s_.max_offset(), 0.0);
        }
    }

  private:
    void scroll_to(float y) {
        const float before = s_.offset;
        s_.offset = y;
        s_.clamp();
        if (s_.offset != before) {
            scrolled();
        }
    }
    void scrolled() {
        invalidate();
        window->request_layout();
        update_a11y();
        emit(MV_WIDGET_EVENT_CHANGE);
    }

    LayoutPtr content_;
    Scroller s_;
    bool bar_hot_ = false;
};

// ---- ListView ------------------------------------------------------------------

class ListView final : public mv_widget {
  public:
    explicit ListView(UiWindow *w) : mv_widget(MV_WIDGET_LIST_VIEW, w) {}
    ~ListView() override { drop_pool(); }

    uint32_t a11y_role() const override { return MV_A11Y_ROLE_LIST; }
    bool focusable() const override { return true; }
    bool is_scroller() const override { return true; }
    bool has_value() const override { return true; }
    double get_value() const override { return static_cast<double>(selected_); }
    void set_value(double v, bool from_user) override {
        long n = std::lround(v);
        if (n < -1 || n >= static_cast<long>(count_)) {
            n = -1;
        }
        select(n, from_user);
    }

    void apply_default_style() {
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_layout_node_get_style(node, &st);
        st.height = mv_dimension{280.0f, MV_UNIT_POINTS};
        st.width = mv_dimension{320.0f, MV_UNIT_POINTS};
        mv_layout_node_set_style(node, &st);
    }

    mv_result set_source(size_t count, mv_list_text_fn fn, void *userdata) {
        count_ = count;
        fn_ = fn;
        userdata_ = userdata;
        cache_.clear();
        if (selected_ >= static_cast<long>(count_)) {
            selected_ = -1;
        }
        s_.content = static_cast<float>(count_) * row_height();
        s_.clamp();
        invalidate();
        sync_rows();
        return MV_OK;
    }

    mv_result scroll_to_row(size_t row) {
        if (row >= count_) {
            return MV_ERROR_INVALID_ARGUMENT;
        }
        ensure_visible(static_cast<long>(row));
        return MV_OK;
    }

    void placed_self(mv_point &offset) override {
        (void)offset;
        s_.viewport = frame.height - 2.0f;
        s_.content = static_cast<float>(count_) * row_height();
        if (s_.clamp()) {
            invalidate();
        }
        sync_rows();
    }

    bool on_wheel(const mv_event_wheel &w, mv_point p) override {
        (void)p;
        if (!s_.can_scroll() || w.delta_y == 0.0f) {
            return false;
        }
        scroll_to(s_.offset - w.delta_y * kWheelStep);
        return true;
    }

    bool on_key(const mv_event_key &k) override {
        if ((k.modifiers & (MV_MOD_CTRL | MV_MOD_ALT | MV_MOD_SUPER)) != 0U || count_ == 0) {
            return false;
        }
        const long page = std::max(1L, static_cast<long>(std::floor(s_.viewport / row_height())) - 1);
        const long last = static_cast<long>(count_) - 1;
        const long cur = selected_;
        switch (k.keycode) {
        case MV_KEY_UP:
            select(cur < 0 ? 0 : std::max(0L, cur - 1), true);
            return true;
        case MV_KEY_DOWN:
            select(cur < 0 ? 0 : std::min(last, cur + 1), true);
            return true;
        case MV_KEY_PAGE_UP:
            select(std::max(0L, (cur < 0 ? 0 : cur) - page), true);
            return true;
        case MV_KEY_PAGE_DOWN:
            select(std::min(last, (cur < 0 ? 0 : cur) + page), true);
            return true;
        case MV_KEY_HOME:
            select(0, true);
            return true;
        case MV_KEY_END:
            select(last, true);
            return true;
        case MV_KEY_ENTER:
        case MV_KEY_KP_ENTER:
        case MV_KEY_SPACE:
            if (selected_ >= 0) {
                emit(MV_WIDGET_EVENT_ACTIVATE);
            } else {
                select(0, true);
            }
            return true;
        default:
            return false;
        }
    }

    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != MV_MOUSE_LEFT) {
            return false;
        }
        if (s_.over_bar(frame, e.pos)) {
            const mv_rect t = s_.thumb(frame);
            if (!contains(inset(t, -4.0f, 0.0f), e.pos)) {
                scroll_to(s_.offset + (e.pos.y < t.y ? -1.0f : 1.0f) * std::max(40.0f, s_.viewport - 40.0f));
                return false;
            }
            s_.dragging = true;
            s_.drag_start_y = e.pos.y;
            s_.drag_start_offset = s_.offset;
            invalidate();
            return true;
        }
        const long row = row_at(e.pos);
        if (row >= 0) {
            select(row, true);
            if (e.clicks >= 2) {
                emit(MV_WIDGET_EVENT_ACTIVATE);
            }
        }
        return false;
    }
    void on_mouse_drag(const MouseEvent &e) override {
        if (s_.dragging) {
            const float before = s_.offset;
            s_.drag(frame, e.pos.y);
            if (before != s_.offset) {
                scrolled();
            }
        }
    }
    void on_mouse_up(const MouseEvent &e) override {
        (void)e;
        s_.dragging = false;
        invalidate();
    }
    void on_mouse_move(mv_point p) override {
        const long row = s_.over_bar(frame, p) ? -1 : row_at(p);
        const bool bar = s_.over_bar(frame, p);
        if (row != hot_ || bar != bar_hot_) {
            invalidate_row(hot_);
            hot_ = row;
            bar_hot_ = bar;
            invalidate_row(hot_);
            if (bar_hot_ || bar) {
                invalidate(mv_rect{frame.x + frame.width - kScrollBarHit, frame.y, kScrollBarHit, frame.height});
            }
        }
    }
    void on_hover(bool inside) override {
        if (!inside) {
            invalidate_row(hot_);
            hot_ = -1;
            bar_hot_ = false;
        }
        hovered = inside;
    }

    void paint(Painter &p) override {
        const Theme &t = theme();
        const float r = t.control_radius;
        if (has_focus() && window->focus_visible) {
            p.focus_ring(frame, r);
        }
        p.bordered(frame, r, t.surface, t.control_border);
        const mv_rect inner = inset(frame, 1.0f, 1.0f);
        const mv_rect clip = intersect(inner, visible);
        if (empty(clip)) {
            return;
        }
        p.push_clip(clip);
        const mv_color saved = p.bg;
        const float rh = row_height();
        mv_font *f = font();
        // Only the rows that intersect both the viewport and the damage.
        const mv_rect area = intersect(clip, p.damage);
        const long first = std::max(0L, static_cast<long>(std::floor((area.y - inner.y + s_.offset) / rh)));
        const long last = std::min(static_cast<long>(count_),
                                   static_cast<long>(std::ceil((area.y + area.height - inner.y + s_.offset) / rh)));
        char small[256];
        std::string big;
        for (long i = first; i < last; ++i) {
            const mv_rect row{inner.x, inner.y + static_cast<float>(i) * rh - s_.offset, inner.width, rh};
            const bool sel = i == selected_;
            mv_color fg = is_enabled_in_tree() ? t.text : t.text_disabled;
            if (sel) {
                const mv_color fill = has_focus() ? t.selection : mix(t.selection, t.control_pressed, 0.6f);
                p.round(inset(row, 3.0f, 1.0f), r, fill);
                fg = has_focus() ? t.selection_text : t.text;
                p.bg = fill;
            } else if (i == hot_) {
                p.round(inset(row, 3.0f, 1.0f), r, t.control_hover);
                p.bg = t.control_hover;
            } else {
                p.bg = t.surface;
            }
            TextBlock &block = cache_[static_cast<size_t>(i)];
            const char *txt = row_text(static_cast<size_t>(i), small, sizeof(small), big);
            block.update(text_context(), f, txt, -1.0f);
            const mv_size s = block.size();
            const mv_rect text_clip = intersect(inset(row, 10.0f, 0.0f), clip);
            p.text(block, mv_point{row.x + 12.0f, row.y + std::round((rh - s.height) * 0.5f)}, fg, &text_clip);
        }
        p.bg = saved;
        p.pop_clip();
        // Keep shaped text only for what is on screen.
        const long vis_first = static_cast<long>(std::floor(s_.offset / rh));
        const long vis_last = vis_first + static_cast<long>(std::ceil(s_.viewport / rh)) + 1;
        for (auto it = cache_.begin(); it != cache_.end();) {
            const auto row = static_cast<long>(it->first);
            if (row < vis_first - 2 || row > vis_last + 2) {
                it = cache_.erase(it);
            } else {
                ++it;
            }
        }
    }
    void paint_overlay(Painter &p) override { s_.paint(p, inset(frame, 1.0f, 1.0f), bar_hot_); }

    // ---- accessibility -------------------------------------------------------

    void update_a11y() override {
        mv_widget::update_a11y();
        sync_rows();
    }
    mv_a11y_node *a11y_focus_node() override {
        const long first = first_visible();
        if (selected_ >= first && selected_ - first < static_cast<long>(pool_.size())) {
            return pool_[static_cast<size_t>(selected_ - first)];
        }
        return a11y;
    }
    bool owns_a11y_node(mv_a11y_node_id id) const override {
        if (mv_widget::owns_a11y_node(id)) {
            return true;
        }
        return std::any_of(pool_.begin(), pool_.end(), [id](mv_a11y_node *n) { return mv_a11y_node_get_id(n) == id; });
    }
    bool on_a11y_action(const A11yAction &a) override {
        const long first = first_visible();
        for (size_t j = 0; j < pool_.size(); ++j) {
            if (mv_a11y_node_get_id(pool_[j]) != a.target) {
                continue;
            }
            const long row = first + static_cast<long>(j);
            switch (a.action) {
            case MV_A11Y_ACTION_CLICK:
                select(row, true);
                return true;
            case MV_A11Y_ACTION_FOCUS:
                if (can_focus()) {
                    window->set_focus(this, true);
                    select(row, true);
                    return true;
                }
                return false;
            case MV_A11Y_ACTION_SCROLL_INTO_VIEW:
                ensure_visible(row);
                return true;
            default:
                return false;
            }
        }
        return mv_widget::on_a11y_action(a);
    }

  private:
    float row_height() const {
        mv_font *f = font();
        mv_font_metrics m{};
        if (f != nullptr) {
            mv_font_get_metrics(f, &m);
        }
        return std::round(std::max(m.line_height, theme().font_size * 1.2f) + 12.0f);
    }
    long first_visible() const { return static_cast<long>(std::floor(s_.offset / row_height())); }
    long row_at(mv_point p) const {
        const mv_rect inner = inset(frame, 1.0f, 1.0f);
        if (!contains(inner, p)) {
            return -1;
        }
        const long row = static_cast<long>(std::floor((p.y - inner.y + s_.offset) / row_height()));
        return row >= 0 && row < static_cast<long>(count_) ? row : -1;
    }
    void invalidate_row(long row) {
        if (row < 0) {
            return;
        }
        const mv_rect inner = inset(frame, 1.0f, 1.0f);
        const float rh = row_height();
        invalidate(mv_rect{inner.x, inner.y + static_cast<float>(row) * rh - s_.offset, inner.width, rh});
    }
    const char *row_text(size_t row, char *small, size_t small_size, std::string &big) const {
        if (fn_ == nullptr) {
            small[0] = '\0';
            return small;
        }
        small[0] = '\0';
        const size_t n = fn_(row, small, small_size, userdata_);
        if (n < small_size) {
            return small;
        }
        big.assign(n + 1, '\0');
        fn_(row, big.data(), big.size(), userdata_);
        big.resize(n);
        return big.c_str();
    }
    void select(long row, bool from_user) {
        if (row == selected_) {
            if (row >= 0) {
                ensure_visible(row);
            }
            return;
        }
        invalidate_row(selected_);
        selected_ = row;
        invalidate_row(selected_);
        if (row >= 0) {
            ensure_visible(row);
        }
        sync_rows();
        if (has_focus()) {
            window->sync_a11y_focus();
        }
        notify_value_binding();
        emit(MV_WIDGET_EVENT_CHANGE);
        (void)from_user;
    }
    void ensure_visible(long row) {
        const float rh = row_height();
        const float top = static_cast<float>(row) * rh;
        if (top < s_.offset) {
            scroll_to(top);
        } else if (top + rh > s_.offset + s_.viewport) {
            scroll_to(top + rh - s_.viewport);
        }
    }
    void scroll_to(float y) {
        const float before = s_.offset;
        s_.offset = y;
        s_.clamp();
        if (s_.offset != before) {
            scrolled();
        }
    }
    void scrolled() {
        invalidate();
        sync_rows();
        if (has_focus()) {
            window->sync_a11y_focus();
        }
    }

    // One a11y node per visible row, relabeled as the list scrolls.
    void sync_rows() {
        if (a11y == nullptr || !placed) {
            return;
        }
        const float rh = row_height();
        const long first = first_visible();
        const long visible_rows =
            count_ == 0 ? 0
                        : std::min(static_cast<long>(count_) - first,
                                   static_cast<long>(std::ceil((s_.offset + s_.viewport) / rh)) - first);
        const size_t want = static_cast<size_t>(std::max(0L, visible_rows));
        while (pool_.size() > want) {
            window->unregister_node(pool_.back());
            mv_a11y_node_remove(pool_.back());
            pool_.pop_back();
        }
        while (pool_.size() < want) {
            mv_a11y_node *n = nullptr;
            if (mv_a11y_node_add_child(a11y, MV_A11Y_ROLE_LIST_ITEM, &n) != MV_OK) {
                break;
            }
            mv_a11y_node_add_action(n, MV_A11Y_ACTION_CLICK);
            mv_a11y_node_add_action(n, MV_A11Y_ACTION_SCROLL_INTO_VIEW);
            pool_.push_back(n);
            window->register_node(this, n);
        }
        const mv_rect inner = inset(frame, 1.0f, 1.0f);
        char small[256];
        std::string big;
        for (size_t j = 0; j < pool_.size(); ++j) {
            const auto row = static_cast<size_t>(first) + j;
            mv_a11y_node *n = pool_[j];
            mv_a11y_node_set_label(n, row_text(row, small, sizeof(small), big));
            const mv_rect b = intersect(
                mv_rect{inner.x, inner.y + static_cast<float>(row) * rh - s_.offset, inner.width, rh}, inner);
            mv_a11y_node_set_bounds(n, &b);
            uint32_t st = MV_A11Y_STATE_FOCUSABLE;
            if (static_cast<long>(row) == selected_) {
                st |= MV_A11Y_STATE_SELECTED;
            }
            if (!is_shown_in_tree()) {
                st |= MV_A11Y_STATE_HIDDEN;
            }
            mv_a11y_node_set_state(n, st);
            mv_a11y_node_set_position_in_set(n, static_cast<uint32_t>(std::min<size_t>(row + 1, UINT32_MAX)),
                                             static_cast<uint32_t>(std::min<size_t>(count_, UINT32_MAX)));
        }
        window->a11y_dirty = true;
    }
    void drop_pool() {
        for (mv_a11y_node *n : pool_) {
            window->unregister_node(n);
            mv_a11y_node_remove(n);
        }
        pool_.clear();
    }

    size_t count_ = 0;
    mv_list_text_fn fn_ = nullptr;
    void *userdata_ = nullptr;
    long selected_ = -1;
    long hot_ = -1;
    bool bar_hot_ = false;
    Scroller s_;
    std::map<size_t, TextBlock> cache_;
    std::vector<mv_a11y_node *> pool_;
};

} // namespace

std::unique_ptr<mv_widget> make_scroll_view(UiWindow *window) { return std::make_unique<ScrollView>(window); }
std::unique_ptr<mv_widget> make_list_view(UiWindow *window) { return std::make_unique<ListView>(window); }

mv_result list_view_set_source(mv_widget *list, size_t count, mv_list_text_fn fn, void *userdata) {
    return static_cast<ListView *>(list)->set_source(count, fn, userdata);
}

mv_result list_view_scroll_to(mv_widget *list, size_t row) { return static_cast<ListView *>(list)->scroll_to_row(row); }


mv_rect Scroller::thumb(const mv_rect &frame) const {
    if (!can_scroll() || frame.height <= 0.0f) {
        return mv_rect{0.0f, 0.0f, 0.0f, 0.0f};
    }
    const float track = frame.height - 4.0f;
    const float h = std::max(24.0f, track * viewport / content);
    const float y = frame.y + 2.0f + (track - h) * (offset / std::max(1.0f, max_offset()));
    return mv_rect{frame.x + frame.width - kScrollBarWidth - 3.0f, y, kScrollBarWidth, h};
}

void Scroller::paint(Painter &p, const mv_rect &frame, bool hot) const {
    if (!can_scroll()) {
        return;
    }
    const mv_rect t = thumb(frame);
    p.round(t, kScrollBarWidth * 0.5f, with_alpha(p.theme.text_secondary, hot || dragging ? 0.75f : 0.45f));
}

void Scroller::drag(const mv_rect &frame, float y) {
    const float track = frame.height - 4.0f;
    const float h = std::max(24.0f, track * viewport / std::max(1.0f, content));
    const float room = std::max(1.0f, track - h);
    offset = drag_start_offset + (y - drag_start_y) * max_offset() / room;
    clamp();
}

bool Scroller::press(const mv_rect &frame, mv_point p, float page) {
    const mv_rect t = thumb(frame);
    if (!contains(inset(t, -4.0f, 0.0f), p)) {
        offset += (p.y < t.y ? -1.0f : 1.0f) * page;
        clamp();
        return false;
    }
    dragging = true;
    drag_start_y = p.y;
    drag_start_offset = offset;
    return true;
}

} // namespace miyov::ui
