// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2): containers, Label, Button, Checkbox, Toggle,
// RadioGroup, Slider, and custom widgets from registered widget classes.

#include <ui_internal.hpp>

#include <algorithm>
#include <limits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>

namespace miyov::ui {

namespace {


mv_size ceil_size(mv_size s) { return mv_size{std::ceil(s.width), std::ceil(s.height)}; }

// Wrap width for a measure request: INFINITY means no wrapping, 0 means
// as narrow as possible.
float wrap_width(float available) {
    if (!std::isfinite(available)) {
        return -1.0f;
    }
    return std::max(1.0f, available);
}

mv_color ink(const mv_widget &w) {
    return w.is_enabled_in_tree() ? w.theme().text : w.theme().text_disabled;
}

// ---- containers -----------------------------------------------------------

class Container final : public mv_widget {
  public:
    Container(uint32_t k, UiWindow *w) : mv_widget(k, w) {}
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_GROUP; }
};

// ---- Label ------------------------------------------------------------------

class Label final : public mv_widget {
  public:
    explicit Label(UiWindow *w) : mv_widget(MV_WIDGET_LABEL, w) {}
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_LABEL; }
    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y != nullptr) {
            // Screen readers read static text from its value (AccessKit).
            mv_a11y_node_set_value(a11y, text.c_str());
        }
    }
    bool measures() const override { return true; }
    mv_size measure(mv_size available) override {
        // Flex layout asks for the unwrapped (max-content) and the wrapped
        // size in turn: remember both so long text is shaped once per width,
        // not once per question.
        const float width = wrap_width(available.width);
        mv_font *f = font();
        if (f != sizes_font_ || text != sizes_text_) {
            sizes_font_ = f;
            sizes_text_ = text;
            sizes_count_ = 0;
        }
        for (size_t i = 0; i < sizes_count_; ++i) {
            if (sizes_[i].width == width) {
                return sizes_[i].size;
            }
        }
        block_.update(text_context(), f, text, width);
        block_width_ = width;
        const mv_size s = ceil_size(block_.size());
        sizes_[sizes_count_ < 2 ? sizes_count_++ : 1] = SizeAt{width, s};
        return s;
    }
    void paint(Painter &p) override {
        // Layout measured the text at the width it was given; reshape only
        // if that result does not fit, if it was wrapped for less room than
        // the label got in the end, or if the font or text changed.
        if (block_.layout() == nullptr || block_.size().width > frame.width + 0.5f ||
            (block_width_ >= 0.0f && block_width_ < frame.width - 0.5f) ||
            block_.font() != font() || block_.text() != text) {
            block_width_ = wrap_width(frame.width + 0.5f);
            block_.update(text_context(), font(), text, block_width_);
        }
        p.text(block_, mv_point{frame.x, frame.y}, ink(*this), &visible);
    }

  private:
    struct SizeAt {
        float width = 0.0f;
        mv_size size{0.0f, 0.0f};
    };
    SizeAt sizes_[2];
    size_t sizes_count_ = 0;
    const mv_font *sizes_font_ = nullptr;
    std::string sizes_text_;
    TextBlock block_;
    float block_width_ = -1.0f; // the wrap width of block_, below 0: none
};

// ---- Button -----------------------------------------------------------------

class Button final : public mv_widget {
  public:
    explicit Button(UiWindow *w) : mv_widget(MV_WIDGET_BUTTON, w) {}
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_BUTTON; }
    bool focusable() const override { return true; }
    bool measures() const override { return true; }
    mv_size measure(mv_size available) override {
        (void)available;
        block_.update(text_context(), font(), text, -1.0f);
        const mv_size s = block_.size();
        return ceil_size(mv_size{std::max(s.width + 28.0f, 64.0f), std::max(s.height + 10.0f, control_height())});
    }
    void paint(Painter &p) override {
        const Theme &t = theme();
        const float r = t.control_radius;
        const bool on = is_enabled_in_tree();
        if (has_focus() && window->focus_visible) {
            p.focus_ring(frame, r);
        }
        mv_color fill = t.control_bg;
        if (on && pressed && hovered) {
            fill = t.control_pressed;
        } else if (on && hovered) {
            fill = t.control_hover;
        }
        // Toolbar buttons are flat until the pointer is on them.
        const bool flat = parent != nullptr && parent->kind == MV_WIDGET_TOOLBAR && !(on && hovered);
        if (flat) {
            fill = p.bg;
        } else {
            p.bordered(frame, r, fill, t.control_border);
        }
        block_.update(text_context(), font(), text, -1.0f);
        const mv_size s = block_.size();
        p.text(block_, mv_point{frame.x + (frame.width - s.width) * 0.5f, frame.y + (frame.height - s.height) * 0.5f},
               ink(*this), &visible);
    }
    bool on_key(const mv_event_key &k) override {
        if ((k.keycode == MV_KEY_SPACE || k.keycode == MV_KEY_ENTER || k.keycode == MV_KEY_KP_ENTER) &&
            (k.modifiers & kModMask) == 0U && !k.repeat) {
            activate();
            return true;
        }
        return false;
    }
    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != MV_MOUSE_LEFT) {
            return false;
        }
        pressed = true;
        invalidate();
        return true;
    }
    void on_mouse_drag(const MouseEvent &e) override {
        const bool inside = contains(visible, e.pos);
        if (inside != hovered) {
            hovered = inside;
            invalidate();
        }
    }
    void on_mouse_up(const MouseEvent &e) override {
        pressed = false;
        invalidate();
        if (contains(visible, e.pos)) {
            activate();
        }
    }
    void activate() override { emit(MV_WIDGET_EVENT_ACTIVATE); }
    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y != nullptr) {
            mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_CLICK);
        }
    }

  private:
    TextBlock block_;
};

// ---- Checkbox and Toggle --------------------------------------------------------

class CheckLike : public mv_widget {
  public:
    CheckLike(uint32_t k, UiWindow *w, float indicator_w, float indicator_h)
        : mv_widget(k, w), iw_(indicator_w), ih_(indicator_h) {}
    bool focusable() const override { return true; }
    bool measures() const override { return true; }
    mv_size measure(mv_size available) override {
        // Unbounded width (a row measuring its items' natural size): no wrapping.
        // (-1 here used to reach wrap_width() as a 1 px width: one letter per line.)
        const float text_room =
            std::isfinite(available.width) ? available.width - iw_ - 8.0f : std::numeric_limits<float>::infinity();
        block_.update(text_context(), font(), text, text.empty() ? -1.0f : wrap_width(text_room));
        const mv_size s = block_.size();
        const float w = iw_ + (text.empty() ? 0.0f : 8.0f + s.width);
        return ceil_size(mv_size{w, std::max(std::max(ih_, s.height), control_height() - 8.0f)});
    }
    bool has_value() const override { return true; }
    double get_value() const override { return checked_ ? 1.0 : 0.0; }
    void set_value(double v, bool from_user) override {
        const bool c = v != 0.0;
        if (c == checked_) {
            return;
        }
        checked_ = c;
        invalidate();
        update_a11y();
        notify_value_binding();
        emit(MV_WIDGET_EVENT_CHANGE);
        (void)from_user;
    }
    void activate() override { set_value(checked_ ? 0.0 : 1.0, true); }
    bool on_key(const mv_event_key &k) override {
        if (k.keycode == MV_KEY_SPACE && (k.modifiers & kModMask) == 0U && !k.repeat) {
            activate();
            return true;
        }
        return false;
    }
    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != MV_MOUSE_LEFT) {
            return false;
        }
        pressed = true;
        invalidate();
        return true;
    }
    void on_mouse_up(const MouseEvent &e) override {
        pressed = false;
        invalidate();
        if (contains(visible, e.pos)) {
            activate();
        }
    }
    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y != nullptr) {
            mv_a11y_node_set_state(a11y, mv_a11y_node_get_state(a11y) | (checked_ ? static_cast<uint32_t>(MV_A11Y_STATE_CHECKED) : 0U));
            mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_CLICK);
        }
    }

  protected:
    mv_rect indicator() const {
        return mv_rect{frame.x, frame.y + std::round((frame.height - ih_) * 0.5f), iw_, ih_};
    }
    void paint_label(Painter &p) {
        if (text.empty()) {
            return;
        }
        const float text_room = frame.width - iw_ - 8.0f;
        block_.update(text_context(), font(), text, wrap_width(text_room + 0.5f));
        const mv_size s = block_.size();
        p.text(block_, mv_point{frame.x + iw_ + 8.0f, frame.y + (frame.height - s.height) * 0.5f}, ink(*this),
               &visible);
    }
    bool checked_ = false;
    float iw_;
    float ih_;
    TextBlock block_;
};

class Checkbox final : public CheckLike {
  public:
    explicit Checkbox(UiWindow *w) : CheckLike(MV_WIDGET_CHECKBOX, w, 18.0f, 18.0f) {}
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_CHECKBOX; }
    void paint(Painter &p) override {
        const Theme &t = theme();
        const mv_rect box = indicator();
        const float r = std::min(4.0f, t.control_radius);
        if (has_focus() && window->focus_visible) {
            p.focus_ring(box, r);
        }
        const bool on = is_enabled_in_tree();
        if (checked_) {
            const mv_color fill = on ? (hovered ? mix(t.accent, t.text, 0.1f) : t.accent) : t.text_disabled;
            p.round(box, r, fill);
            p.icon(Icon::Check, mv_point{box.x + box.width * 0.5f, box.y + box.height * 0.5f}, t.accent_text);
        } else {
            p.bordered(box, r, hovered && on ? t.control_hover : t.control_bg,
                       on ? t.text_secondary : t.text_disabled);
        }
        paint_label(p);
    }
};

class Toggle final : public CheckLike {
  public:
    explicit Toggle(UiWindow *w) : CheckLike(MV_WIDGET_TOGGLE, w, 40.0f, 20.0f) {}
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_SWITCH; }
    bool on_key(const mv_event_key &k) override {
        if (k.keycode == MV_KEY_ENTER && (k.modifiers & kModMask) == 0U && !k.repeat) {
            activate();
            return true;
        }
        return CheckLike::on_key(k);
    }
    void paint(Painter &p) override {
        const Theme &t = theme();
        const mv_rect track = indicator();
        if (has_focus() && window->focus_visible) {
            p.focus_ring(track, track.height * 0.5f);
        }
        const bool on = is_enabled_in_tree();
        if (checked_) {
            p.round(track, track.height * 0.5f, on ? t.accent : t.text_disabled);
        } else {
            p.bordered(track, track.height * 0.5f, hovered && on ? t.control_hover : t.control_bg,
                       on ? t.text_secondary : t.text_disabled);
        }
        const float d = checked_ ? 14.0f : 12.0f;
        const float cx = checked_ ? track.x + track.width - 10.0f : track.x + 10.0f;
        const mv_rect knob{cx - d * 0.5f, track.y + (track.height - d) * 0.5f, d, d};
        p.round(knob, d * 0.5f, checked_ ? t.accent_text : (on ? t.text_secondary : t.text_disabled));
        paint_label(p);
    }
};

// ---- RadioGroup ----------------------------------------------------------------

class RadioGroup final : public mv_widget {
  public:
    explicit RadioGroup(UiWindow *w) : mv_widget(MV_WIDGET_RADIO_GROUP, w) {}
    ~RadioGroup() override { drop_item_nodes(); }
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_RADIO_GROUP; }
    bool focusable() const override { return !items.empty(); }
    bool measures() const override { return true; }
    mv_size measure(mv_size available) override {
        (void)available;
        ensure_blocks();
        float w = 0.0f;
        float h = 0.0f;
        if (!text.empty()) {
            caption_.update(text_context(), font(1.0f, MV_FONT_WEIGHT_SEMIBOLD), text, -1.0f);
            w = caption_.size().width;
            h = caption_.size().height + 6.0f;
        }
        for (size_t i = 0; i < items.size(); ++i) {
            const mv_size s = blocks_[i].size();
            w = std::max(w, 26.0f + s.width);
            h += row_height(i) + (i + 1 < items.size() ? 6.0f : 0.0f);
        }
        return ceil_size(mv_size{w, h});
    }
    bool has_value() const override { return true; }
    double get_value() const override { return static_cast<double>(selected_); }
    void set_value(double v, bool from_user) override {
        long n = std::lround(v);
        if (n < -1 || n >= static_cast<long>(items.size())) {
            n = -1;
        }
        if (n == selected_) {
            return;
        }
        selected_ = n;
        invalidate();
        update_a11y();
        if (has_focus()) {
            window->sync_a11y_focus();
        }
        notify_value_binding();
        emit(MV_WIDGET_EVENT_CHANGE);
        (void)from_user;
    }
    void items_changed() override {
        if (selected_ >= static_cast<long>(items.size())) {
            selected_ = -1;
        }
        blocks_.clear();
        drop_item_nodes();
        build_item_nodes();
        relayout();
        update_a11y();
    }
    void on_theme_changed() override {
        blocks_.clear();
        caption_.reset();
    }
    bool on_key(const mv_event_key &k) override {
        if ((k.modifiers & kModMask) != 0U || items.empty()) {
            return false;
        }
        const long n = static_cast<long>(items.size());
        const long cur = selected_ < 0 ? 0 : selected_;
        switch (k.keycode) {
        case MV_KEY_UP:
        case MV_KEY_LEFT:
            set_value(static_cast<double>(selected_ < 0 ? 0 : (cur + n - 1) % n), true);
            return true;
        case MV_KEY_DOWN:
        case MV_KEY_RIGHT:
            set_value(static_cast<double>(selected_ < 0 ? 0 : (cur + 1) % n), true);
            return true;
        case MV_KEY_HOME:
            set_value(0.0, true);
            return true;
        case MV_KEY_END:
            set_value(static_cast<double>(n - 1), true);
            return true;
        case MV_KEY_SPACE:
            set_value(static_cast<double>(cur), true);
            return true;
        default:
            return false;
        }
    }
    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != MV_MOUSE_LEFT) {
            return false;
        }
        const long i = item_at(e.pos);
        if (i >= 0) {
            set_value(static_cast<double>(i), true);
        }
        return false;
    }
    void on_mouse_move(mv_point p) override {
        const long i = item_at(p);
        if (i != hot_) {
            hot_ = i;
            invalidate();
        }
    }
    void on_hover(bool inside) override {
        if (!inside) {
            hot_ = -1;
        }
        mv_widget::on_hover(inside);
    }
    void paint(Painter &p) override {
        ensure_blocks();
        const Theme &t = theme();
        const bool on = is_enabled_in_tree();
        if (has_focus() && window->focus_visible) {
            p.focus_ring(frame, t.control_radius);
        }
        float y = frame.y;
        if (!text.empty()) {
            caption_.update(text_context(), font(1.0f, MV_FONT_WEIGHT_SEMIBOLD), text, -1.0f);
            p.text(caption_, mv_point{frame.x, y}, ink(*this), &visible);
            y += caption_.size().height + 6.0f;
        }
        for (size_t i = 0; i < items.size(); ++i) {
            const float rh = row_height(i);
            const mv_rect dot{frame.x, y + std::round((rh - 18.0f) * 0.5f), 18.0f, 18.0f};
            const bool sel = static_cast<long>(i) == selected_;
            const bool hot = static_cast<long>(i) == hot_ && on;
            if (sel) {
                p.round(dot, 9.0f, on ? t.accent : t.text_disabled);
                p.round(inset(dot, 5.0f, 5.0f), 4.0f, t.accent_text);
            } else {
                p.bordered(dot, 9.0f, hot ? t.control_hover : t.control_bg, on ? t.text_secondary : t.text_disabled);
            }
            const mv_size s = blocks_[i].size();
            p.text(blocks_[i], mv_point{frame.x + 26.0f, y + (rh - s.height) * 0.5f}, ink(*this), &visible);
            y += rh + 6.0f;
        }
    }
    void placed_self(mv_point &offset) override {
        (void)offset;
        update_item_bounds();
    }
    void update_a11y() override {
        mv_widget::update_a11y();
        for (size_t i = 0; i < item_nodes_.size(); ++i) {
            mv_a11y_node *n = item_nodes_[i];
            mv_a11y_node_set_label(n, items[i].c_str());
            uint32_t st = MV_A11Y_STATE_FOCUSABLE;
            if (static_cast<long>(i) == selected_) {
                st |= MV_A11Y_STATE_CHECKED;
            }
            if (!is_enabled_in_tree()) {
                st |= MV_A11Y_STATE_DISABLED;
            }
            if (!is_shown_in_tree()) {
                st |= MV_A11Y_STATE_HIDDEN;
            }
            mv_a11y_node_set_state(n, st);
            mv_a11y_node_set_position_in_set(n, static_cast<uint32_t>(i + 1), static_cast<uint32_t>(items.size()));
        }
        update_item_bounds();
    }
    mv_a11y_node *a11y_focus_node() override {
        if (item_nodes_.empty()) {
            return a11y;
        }
        return item_nodes_[static_cast<size_t>(selected_ < 0 ? 0 : selected_)];
    }
    bool owns_a11y_node(mv_a11y_node_id id) const override {
        if (mv_widget::owns_a11y_node(id)) {
            return true;
        }
        return std::any_of(item_nodes_.begin(), item_nodes_.end(),
                           [id](mv_a11y_node *n) { return mv_a11y_node_get_id(n) == id; });
    }
    bool on_a11y_action(const A11yAction &a) override {
        for (size_t i = 0; i < item_nodes_.size(); ++i) {
            if (mv_a11y_node_get_id(item_nodes_[i]) != a.target) {
                continue;
            }
            if (a.action == MV_A11Y_ACTION_CLICK && is_enabled_in_tree()) {
                set_value(static_cast<double>(i), true);
                return true;
            }
            if (a.action == MV_A11Y_ACTION_FOCUS && can_focus()) {
                window->set_focus(this, true);
                window->sync_a11y_focus();
                return true;
            }
            return false;
        }
        return mv_widget::on_a11y_action(a);
    }

  private:
    float row_height(size_t i) const { return std::max(20.0f, blocks_[i].size().height); }
    void ensure_blocks() {
        if (blocks_.size() != items.size()) {
            blocks_.clear();
            blocks_.resize(items.size());
        }
        for (size_t i = 0; i < items.size(); ++i) {
            blocks_[i].update(text_context(), font(), items[i], -1.0f);
        }
    }
    long item_at(mv_point p) {
        ensure_blocks();
        float y = frame.y + (text.empty() ? 0.0f : caption_.size().height + 6.0f);
        for (size_t i = 0; i < items.size(); ++i) {
            const float rh = row_height(i);
            if (p.y >= y && p.y < y + rh + 6.0f) {
                return static_cast<long>(i);
            }
            y += rh + 6.0f;
        }
        return -1;
    }
    void build_item_nodes() {
        if (a11y == nullptr) {
            return;
        }
        for (size_t i = 0; i < items.size(); ++i) {
            mv_a11y_node *n = nullptr;
            if (mv_a11y_node_add_child(a11y, MV_A11Y_ROLE_RADIO_BUTTON, &n) == MV_OK) {
                mv_a11y_node_add_action(n, MV_A11Y_ACTION_CLICK);
                item_nodes_.push_back(n);
                window->register_node(this, n);
            }
        }
    }
    void drop_item_nodes() {
        for (mv_a11y_node *n : item_nodes_) {
            window->unregister_node(n);
            mv_a11y_node_remove(n);
        }
        item_nodes_.clear();
    }
    void update_item_bounds() {
        if (item_nodes_.empty() || !placed) {
            return;
        }
        ensure_blocks();
        float y = frame.y + (text.empty() ? 0.0f : caption_.size().height + 6.0f);
        for (size_t i = 0; i < item_nodes_.size() && i < items.size(); ++i) {
            const float rh = row_height(i);
            const mv_rect r{frame.x, y, frame.width, rh};
            mv_a11y_node_set_bounds(item_nodes_[i], &r);
            y += rh + 6.0f;
        }
    }

    long selected_ = -1;
    long hot_ = -1;
    std::vector<TextBlock> blocks_;
    TextBlock caption_;
    std::vector<mv_a11y_node *> item_nodes_;
};

// ---- Slider -------------------------------------------------------------------

class Slider final : public mv_widget {
  public:
    explicit Slider(UiWindow *w) : mv_widget(MV_WIDGET_SLIDER, w) {}
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_SLIDER; }
    bool focusable() const override { return true; }
    bool measures() const override { return true; }
    mv_size measure(mv_size available) override {
        (void)available;
        return mv_size{200.0f, std::max(24.0f, control_height() - 8.0f)};
    }
    bool has_value() const override { return true; }
    double get_value() const override { return value_; }
    void set_range(double min, double max, double step) override {
        min_ = min;
        max_ = max;
        step_ = step;
        set_value(value_, false); // re-clamps; notifies only if the value moved
        invalidate();
        update_a11y();
    }
    void set_value(double v, bool from_user) override {
        double c = std::clamp(v, min_, max_);
        if (step_ > 0.0) {
            c = std::clamp(min_ + std::round((c - min_) / step_) * step_, min_, max_);
        }
        if (c == value_) {
            return;
        }
        value_ = c;
        invalidate();
        update_a11y();
        notify_value_binding();
        emit(MV_WIDGET_EVENT_CHANGE);
        (void)from_user;
    }
    bool on_key(const mv_event_key &k) override {
        if ((k.modifiers & (MV_MOD_CTRL | MV_MOD_ALT | MV_MOD_SUPER)) != 0U) {
            return false;
        }
        const double s = key_step();
        switch (k.keycode) {
        case MV_KEY_LEFT:
        case MV_KEY_DOWN:
            set_value(value_ - s, true);
            return true;
        case MV_KEY_RIGHT:
        case MV_KEY_UP:
            set_value(value_ + s, true);
            return true;
        case MV_KEY_PAGE_DOWN:
            set_value(value_ - page_step(), true);
            return true;
        case MV_KEY_PAGE_UP:
            set_value(value_ + page_step(), true);
            return true;
        case MV_KEY_HOME:
            set_value(min_, true);
            return true;
        case MV_KEY_END:
            set_value(max_, true);
            return true;
        default:
            return false;
        }
    }
    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != MV_MOUSE_LEFT) {
            return false;
        }
        pressed = true;
        drag_to(e.pos.x);
        return true;
    }
    void on_mouse_drag(const MouseEvent &e) override { drag_to(e.pos.x); }
    void on_mouse_up(const MouseEvent &e) override {
        (void)e;
        pressed = false;
        invalidate();
    }
    void paint(Painter &p) override {
        const Theme &t = theme();
        const bool on = is_enabled_in_tree();
        const mv_rect track = track_rect();
        const float frac = max_ > min_ ? static_cast<float>((value_ - min_) / (max_ - min_)) : 0.0f;
        const float x = track.x + frac * track.width;
        if (has_focus() && window->focus_visible) {
            p.focus_ring(inset(frame, 0.0f, 2.0f), t.control_radius);
        }
        p.round(track, 2.0f, t.control_border);
        p.round(mv_rect{track.x, track.y, x - track.x, track.height}, 2.0f, on ? t.accent : t.text_disabled);
        const float d = 18.0f;
        const mv_rect thumb{x - d * 0.5f, frame.y + (frame.height - d) * 0.5f, d, d};
        // A border, not a blurred shadow: sliders are numerous in forms and
        // the thumb repaints on every step.
        p.bordered(thumb, d * 0.5f, t.control_bg, mix(t.control_border, t.text, 0.15f));
        p.round(inset(thumb, 5.0f, 5.0f), 4.0f, on ? (pressed || hovered ? mix(t.accent, t.text, 0.15f) : t.accent)
                                                   : t.text_disabled);
    }
    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y == nullptr) {
            return;
        }
        mv_a11y_node_set_numeric_value(a11y, value_, min_, max_, step_);
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%g", value_);
        mv_a11y_node_set_value(a11y, buf);
        mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_INCREMENT);
        mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_DECREMENT);
        mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_SET_VALUE);
    }
    bool on_a11y_action(const A11yAction &a) override {
        if (!is_enabled_in_tree()) {
            return false;
        }
        switch (a.action) {
        case MV_A11Y_ACTION_INCREMENT:
            set_value(value_ + key_step(), true);
            return true;
        case MV_A11Y_ACTION_DECREMENT:
            set_value(value_ - key_step(), true);
            return true;
        case MV_A11Y_ACTION_SET_VALUE: {
            char *end = nullptr;
            const double v = std::strtod(a.value.c_str(), &end);
            if (end != a.value.c_str() && std::isfinite(v)) {
                set_value(v, true);
                return true;
            }
            return false;
        }
        default:
            return mv_widget::on_a11y_action(a);
        }
    }

  private:
    double key_step() const { return step_ > 0.0 ? step_ : (max_ - min_) / 100.0; }
    double page_step() const { return std::max(key_step(), (max_ - min_) / 10.0); }
    mv_rect track_rect() const {
        return mv_rect{frame.x + 9.0f, frame.y + frame.height * 0.5f - 2.0f, std::max(0.0f, frame.width - 18.0f), 4.0f};
    }
    void drag_to(float x) {
        const mv_rect track = track_rect();
        const double frac = track.width > 0.0f ? std::clamp((x - track.x) / track.width, 0.0f, 1.0f) : 0.0;
        set_value(min_ + frac * (max_ - min_), true);
        invalidate();
    }
    double value_ = 0.0;
    double min_ = 0.0;
    double max_ = 100.0;
    double step_ = 1.0;
};

// ---- custom widgets (registered classes) ------------------------------------------

class CustomWidget final : public mv_widget {
  public:
    CustomWidget(const mv_widget_class_vtable &vt, UiWindow *w) : mv_widget(MV_WIDGET_CUSTOM, w), vt_(vt) {}
    ~CustomWidget() override {
        if (instance_ != nullptr && vt_.destroy != nullptr) {
            vt_.destroy(instance_);
        }
    }
    bool create() {
        instance_ = vt_.create(vt_.class_userdata, this);
        return instance_ != nullptr;
    }
    void *instance() const { return instance_; }
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_GROUP; }
    bool focusable() const override {
        return a11y != nullptr && (mv_a11y_node_get_state(a11y) & MV_A11Y_STATE_FOCUSABLE) != 0U;
    }
    bool measures() const override { return vt_.measure != nullptr; }
    mv_size measure(mv_size available) override {
        mv_size out{0.0f, 0.0f};
        if (vt_.measure != nullptr) {
            vt_.measure(instance_, available, &out);
        }
        return out;
    }
    void placed_self(mv_point &offset) override {
        (void)offset;
        if (vt_.arrange != nullptr && !same_rect(arranged_, frame)) {
            arranged_ = frame;
            vt_.arrange(instance_, &frame);
        }
    }
    void paint(Painter &p) override {
        if (vt_.paint != nullptr) {
            p.push_clip(visible);
            vt_.paint(instance_, p.canvas, &p.damage);
            p.pop_clip();
        }
    }
    void update_a11y() override {
        if (a11y == nullptr) {
            return;
        }
        if (!built_ && vt_.build_a11y != nullptr) {
            built_ = true;
            vt_.build_a11y(instance_, a11y);
        }
        if (placed) {
            mv_a11y_node_set_bounds(a11y, &frame);
        }
        window->a11y_dirty = true;
    }
    bool on_key(const mv_event_key &k) override {
        mv_event ev = make(MV_EVENT_KEY);
        ev.data.key = k;
        return forward(ev);
    }
    bool on_text(const char *utf8) override {
        mv_event ev = make(MV_EVENT_TEXT_INPUT);
        std::snprintf(ev.data.text.utf8, sizeof(ev.data.text.utf8), "%s", utf8);
        return forward(ev);
    }
    bool on_mouse_down(const MouseEvent &e) override { return forward(mouse(e, true)); }
    void on_mouse_up(const MouseEvent &e) override { forward(mouse(e, false)); }
    void on_mouse_drag(const MouseEvent &e) override {
        mv_event ev = make(MV_EVENT_MOUSE_MOVE);
        ev.data.mouse.position = e.pos;
        forward(ev);
    }
    void on_mouse_move(mv_point p) override {
        mv_event ev = make(MV_EVENT_MOUSE_MOVE);
        ev.data.mouse.position = p;
        forward(ev);
    }
    bool on_wheel(const mv_event_wheel &w, mv_point p) override {
        mv_event ev = make(MV_EVENT_MOUSE_WHEEL);
        ev.data.wheel = w;
        ev.data.wheel.position = p;
        return forward(ev);
    }
    void activate() override {
        // A screen reader "click": a synthetic left click in the middle.
        MouseEvent e;
        e.pos = mv_point{frame.x + frame.width * 0.5f, frame.y + frame.height * 0.5f};
        forward(mouse(e, true));
        forward(mouse(e, false));
    }

  private:
    mv_event make(uint32_t type) const {
        mv_event ev{};
        ev.struct_size = sizeof(ev);
        ev.type = type;
        ev.window = window->window;
        return ev;
    }
    mv_event mouse(const MouseEvent &e, bool down) const {
        mv_event ev = make(MV_EVENT_MOUSE_BUTTON);
        ev.data.mouse.position = e.pos;
        ev.data.mouse.button = e.button;
        ev.data.mouse.pressed = down;
        ev.data.mouse.clicks = e.clicks;
        ev.data.mouse.modifiers = e.modifiers;
        return ev;
    }
    bool forward(const mv_event &ev) { return vt_.handle_event != nullptr && vt_.handle_event(instance_, &ev); }

    mv_widget_class_vtable vt_;
    void *instance_ = nullptr;
    bool built_ = false;
    mv_rect arranged_{-1.0f, -1.0f, -1.0f, -1.0f};
};

} // namespace

std::unique_ptr<mv_widget> make_widget(uint32_t kind, UiWindow *window) {
    switch (kind) {
    case MV_WIDGET_COLUMN:
    case MV_WIDGET_ROW:
        return std::make_unique<Container>(kind, window);
    case MV_WIDGET_LABEL:
        return std::make_unique<Label>(window);
    case MV_WIDGET_BUTTON:
        return std::make_unique<Button>(window);
    case MV_WIDGET_CHECKBOX:
        return std::make_unique<Checkbox>(window);
    case MV_WIDGET_TOGGLE:
        return std::make_unique<Toggle>(window);
    case MV_WIDGET_RADIO_GROUP:
        return std::make_unique<RadioGroup>(window);
    case MV_WIDGET_SLIDER:
        return std::make_unique<Slider>(window);
    case MV_WIDGET_TEXT_INPUT:
        return make_text_input(window);
    case MV_WIDGET_SCROLL_VIEW:
        return make_scroll_view(window);
    case MV_WIDGET_LIST_VIEW:
        return make_list_view(window);
    case MV_WIDGET_DROPDOWN:
        return make_dropdown(window);
    case MV_WIDGET_MODAL:
        return make_modal(window);
    case MV_WIDGET_CONTEXT_MENU:
        return make_context_menu(window);
    case MV_WIDGET_TAB_VIEW:
        return make_tab_view(window);
    case MV_WIDGET_PROGRESS_BAR:
        return make_progress_bar(window);
    case MV_WIDGET_TOOLTIP:
        return make_tooltip(window);
    case MV_WIDGET_TREE_VIEW:
        return make_tree_view(window);
    case MV_WIDGET_MENU_BAR:
        return make_menu_bar(window);
    case MV_WIDGET_MENU:
        return make_menu(window);
    case MV_WIDGET_SPIN_BOX:
        return make_spin_box(window);
    case MV_WIDGET_TEXT_AREA:
        return make_text_area(window);
    case MV_WIDGET_SPLITTER:
        return make_splitter(window);
    case MV_WIDGET_IMAGE:
        return make_image(window);
    case MV_WIDGET_TABLE:
        return make_table(window);
    case MV_WIDGET_DATE_PICKER:
        return make_date_picker(window);
    case MV_WIDGET_COLOR_PICKER:
        return make_color_picker(window);
    default:
        return make_pack2_widget(kind, window);
    }
}

std::unique_ptr<mv_widget> make_custom_widget(const mv_widget_class_vtable &vtable, UiWindow *window) {
    auto w = std::make_unique<CustomWidget>(vtable, window);
    if (!w->create()) {
        return nullptr;
    }
    return w;
}

void *custom_instance(const mv_widget *w) {
    if (w == nullptr || w->kind != MV_WIDGET_CUSTOM) {
        return nullptr;
    }
    return static_cast<const CustomWidget *>(w)->instance();
}

} // namespace miyov::ui
