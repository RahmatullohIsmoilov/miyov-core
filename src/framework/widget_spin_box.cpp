// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-ui (Layer 2), Phase 4 widget pack: SpinBox (NumberInput).
//
// A number in a range, typed or stepped:
//   typing      digits, "-" and "." (or ","); the first key after focus
//               replaces the number; Backspace/Delete, Left/Right move the
//               caret; Enter or leaving the field commits, Escape reverts
//   stepping    Up/Down one step, Page Up/Down ten, Home/End the minimum and
//               maximum, the wheel while focused, the arrow buttons
//   clipboard   Ctrl+C copies the number, Ctrl+V pastes one
//   a11y        SPIN_BUTTON with its numeric value, range and step, the
//               formatted value, and Increment/Decrement/SetValue actions
//
// `text` is the accessible name (the label beside it), as for a slider.

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>

namespace vexel::ui {

namespace {

constexpr float kButtonWidth = 22.0f;
constexpr float kPadX = 8.0f;

class SpinBox final : public vx_widget {
  public:
    explicit SpinBox(UiWindow *w) : vx_widget(VX_WIDGET_SPIN_BOX, w) {}
    ~SpinBox() override {
        if (has_focus() && window->window != nullptr) {
            vx_window_set_text_input_enabled(window->window, false);
        }
    }

    uint32_t a11y_role() const override { return VX_A11Y_ROLE_SPIN_BUTTON; }
    bool focusable() const override { return true; }
    bool measures() const override { return true; }
    vx_size measure(vx_size available) override {
        (void)available;
        // Wide enough for the longest of the range's ends.
        TextBlock b;
        float w = 0.0f;
        for (double v : {min_, max_}) {
            b.update(text_context(), font(), format(v), -1.0f);
            w = std::max(w, b.size().width);
        }
        return vx_size{std::ceil(std::max(96.0f, w + 2.0f * kPadX + kButtonWidth + 8.0f)), control_height()};
    }
    void on_theme_changed() override { block_.reset(); }
    void text_changed(bool from_user) override {
        (void)from_user;
        update_a11y(); // the accessible name only
    }

    bool has_value() const override { return true; }
    double get_value() const override { return value_; }
    void set_range(double min, double max, double step) override {
        min_ = std::min(min, max);
        max_ = std::max(min, max);
        step_ = step > 0.0 && std::isfinite(step) ? step : 0.0;
        decimals_ = decimals_for(step_);
        const double before = value_;
        value_ = snap(value_);
        if (!editing_) {
            draft_ = format(value_);
            caret_ = draft_.size();
        }
        relayout();
        update_a11y();
        if (value_ != before) {
            notify_value_binding();
            emit(VX_WIDGET_ON_CHANGE);
        }
    }
    void set_value(double v, bool from_user) override {
        (void)from_user;
        if (!std::isfinite(v)) {
            return;
        }
        const double c = snap(v);
        editing_ = false;
        draft_ = format(c);
        caret_ = draft_.size();
        invalidate();
        if (c == value_) {
            update_a11y();
            return;
        }
        value_ = c;
        update_a11y();
        notify_value_binding();
        emit(VX_WIDGET_ON_CHANGE);
    }

    // ---- input --------------------------------------------------------------------

    bool on_key(const vx_event_key &k) override {
        const uint32_t mods = k.modifiers & kModMask;
        if (mods == VX_MOD_CTRL) {
            if (k.keycode == VX_KEY_C || k.keycode == VX_KEY_INSERT) {
                if (window->window != nullptr) {
                    vx_clipboard_set_text(window->window, draft_.data(), draft_.size());
                }
                return true;
            }
            if (k.keycode == VX_KEY_V) {
                paste();
                return true;
            }
            if (k.keycode == VX_KEY_A) {
                replace_ = true;
                caret_ = draft_.size();
                invalidate();
                return true;
            }
            return false;
        }
        if (mods == VX_MOD_SHIFT && k.keycode == VX_KEY_INSERT) {
            paste();
            return true;
        }
        if (mods != 0U) {
            return false;
        }
        const double step = step_ > 0.0 ? step_ : (max_ - min_) / 100.0;
        switch (k.keycode) {
        case VX_KEY_UP:
            step_by(step);
            return true;
        case VX_KEY_DOWN:
            step_by(-step);
            return true;
        case VX_KEY_PAGE_UP:
            step_by(step * 10.0);
            return true;
        case VX_KEY_PAGE_DOWN:
            step_by(-step * 10.0);
            return true;
        case VX_KEY_HOME:
            set_value(min_, true);
            return true;
        case VX_KEY_END:
            set_value(max_, true);
            return true;
        case VX_KEY_LEFT:
            if (caret_ > 0) {
                --caret_;
            }
            replace_ = false;
            invalidate();
            return true;
        case VX_KEY_RIGHT:
            if (caret_ < draft_.size()) {
                ++caret_;
            }
            replace_ = false;
            invalidate();
            return true;
        case VX_KEY_BACKSPACE:
            if (replace_) {
                edit_replace("");
            } else if (caret_ > 0) {
                draft_.erase(caret_ - 1, 1);
                --caret_;
                edited();
            }
            return true;
        case VX_KEY_DELETE:
            if (replace_) {
                edit_replace("");
            } else if (caret_ < draft_.size()) {
                draft_.erase(caret_, 1);
                edited();
            }
            return true;
        case VX_KEY_ENTER:
        case VX_KEY_KP_ENTER:
            commit();
            emit(VX_WIDGET_ON_SUBMIT);
            return true;
        case VX_KEY_ESCAPE:
            if (editing_) {
                revert();
                return true;
            }
            return false;
        default:
            return false;
        }
    }

    bool on_text(const char *utf8) override {
        if (utf8 == nullptr) {
            return false;
        }
        std::string in;
        for (const char *c = utf8; *c != '\0'; ++c) {
            if ((*c >= '0' && *c <= '9') || *c == '-' || *c == '+') {
                in += *c;
            } else if ((*c == '.' || *c == ',') && decimals_ > 0) {
                in += '.';
            }
        }
        if (in.empty()) {
            return utf8[0] != '\0'; // other characters are not numbers: ignored
        }
        if (replace_) {
            edit_replace(in);
        } else {
            draft_.insert(caret_, in);
            caret_ += in.size();
            edited();
        }
        return true;
    }

    bool on_wheel(const vx_event_wheel &w, vx_point p) override {
        (void)p;
        if (!has_focus() || w.delta_y == 0.0f) {
            return false; // the wheel scrolls the page unless the field is focused
        }
        const double step = step_ > 0.0 ? step_ : (max_ - min_) / 100.0;
        step_by(w.delta_y > 0.0f ? step : -step);
        return true;
    }

    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != VX_MOUSE_LEFT) {
            return false;
        }
        const double step = step_ > 0.0 ? step_ : (max_ - min_) / 100.0;
        if (contains(up_rect(), e.pos)) {
            pressed_button_ = 1;
            step_by(step);
            return true;
        }
        if (contains(down_rect(), e.pos)) {
            pressed_button_ = -1;
            step_by(-step);
            return true;
        }
        replace_ = e.clicks >= 2;
        caret_ = draft_.size();
        invalidate();
        return false;
    }
    void on_mouse_up(const MouseEvent &e) override {
        (void)e;
        pressed_button_ = 0;
        invalidate();
    }
    void on_mouse_move(vx_point p) override {
        const int hot = contains(up_rect(), p) ? 1 : contains(down_rect(), p) ? -1 : 0;
        if (hot != hot_button_) {
            hot_button_ = hot;
            invalidate();
        }
    }
    void on_hover(bool inside) override {
        if (!inside) {
            hot_button_ = 0;
        }
        vx_widget::on_hover(inside);
    }

    void on_focus(bool focused) override {
        if (window->window != nullptr) {
            vx_window_set_text_input_enabled(window->window, focused);
        }
        if (focused) {
            replace_ = true; // typing replaces the number
            caret_ = draft_.size();
            if (window->window != nullptr) {
                const vx_rect c = caret_rect();
                vx_window_set_text_input_rect(window->window, &c);
            }
        } else {
            commit();
            replace_ = false;
        }
        vx_widget::on_focus(focused);
    }

    // ---- painting ------------------------------------------------------------------

    void paint(Painter &p) override {
        const Theme &t = theme();
        const float r = t.control_radius;
        const bool focused = has_focus();
        const bool on = is_enabled_in_tree();
        if (focused && window->focus_visible) {
            p.focus_ring(frame, r);
        }
        const vx_color field = on ? t.surface : t.control_bg;
        p.bordered(frame, r, field, focused ? t.accent : t.control_border, focused ? 1.5f : 1.0f);
        const vx_color saved = p.bg;
        // Arrow buttons.
        for (int dir : {1, -1}) {
            const vx_rect b = dir > 0 ? up_rect() : down_rect();
            vx_color fill = field;
            if (on && pressed_button_ == dir) {
                fill = t.control_pressed;
            } else if (on && hot_button_ == dir) {
                fill = t.control_hover;
            }
            if (fill.r != field.r || fill.g != field.g || fill.b != field.b) {
                p.round(inset(b, 1.0f, 1.0f), r, fill);
            }
            p.bg = fill;
            p.icon(dir > 0 ? Icon::ChevronUp : Icon::ChevronDown, vx_point{b.x + b.width * 0.5f, b.y + b.height * 0.5f},
                   on ? t.text_secondary : t.text_disabled);
        }
        p.fill(vx_rect{frame.x + frame.width - kButtonWidth - 1.0f, frame.y + 4.0f, 1.0f, frame.height - 8.0f},
               t.control_border);
        p.bg = field;
        block_.update(text_context(), font(), draft_, -1.0f);
        const vx_size s = block_.size();
        const vx_rect in = text_rect();
        const float ty = frame.y + std::round((frame.height - s.height) * 0.5f);
        const vx_rect clip = intersect(in, visible);
        if (focused && replace_ && !draft_.empty()) {
            p.fill(vx_rect{in.x, ty, std::min(s.width, in.width), s.height}, t.selection);
            p.bg = t.selection;
        }
        p.text(block_, vx_point{in.x, ty}, !on ? t.text_disabled : (focused && replace_ ? t.selection_text : t.text),
               &clip);
        if (focused && window->active && on && !replace_) {
            const vx_rect c = caret_rect();
            p.fill(vx_rect{std::round(c.x * p.scale) / p.scale, c.y, std::max(1.0f, 1.0f / p.scale) * 1.5f, c.height},
                   t.text);
        }
        p.bg = saved;
    }

    // ---- accessibility -----------------------------------------------------------------

    void update_a11y() override {
        vx_widget::update_a11y();
        if (a11y == nullptr) {
            return;
        }
        vx_a11y_node_set_numeric_value(a11y, value_, min_, max_, step_);
        vx_a11y_node_set_value(a11y, format(value_).c_str());
        vx_a11y_node_add_action(a11y, VX_A11Y_ACTION_INCREMENT);
        vx_a11y_node_add_action(a11y, VX_A11Y_ACTION_DECREMENT);
        vx_a11y_node_add_action(a11y, VX_A11Y_ACTION_SET_VALUE);
        vx_a11y_node_add_action(a11y, VX_A11Y_ACTION_FOCUS);
    }
    bool on_a11y_action(const A11yAction &a) override {
        if (!is_enabled_in_tree()) {
            return false;
        }
        const double step = step_ > 0.0 ? step_ : (max_ - min_) / 100.0;
        switch (a.action) {
        case VX_A11Y_ACTION_INCREMENT:
            step_by(step);
            return true;
        case VX_A11Y_ACTION_DECREMENT:
            step_by(-step);
            return true;
        case VX_A11Y_ACTION_SET_VALUE: {
            double v = 0.0;
            if (parse(a.value, v)) {
                set_value(v, true);
                return true;
            }
            return false;
        }
        default:
            return vx_widget::on_a11y_action(a);
        }
    }

  private:
    static int decimals_for(double step) {
        if (step <= 0.0) {
            return 0;
        }
        for (int d = 0; d <= 6; ++d) {
            const double scaled = step * std::pow(10.0, d);
            if (std::fabs(scaled - std::round(scaled)) < 1e-9 * std::max(1.0, scaled)) {
                return d;
            }
        }
        return 6;
    }
    std::string format(double v) const {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.*f", decimals_, v);
        std::string s = buf;
        if (s == "-0" || (s.size() > 1 && s[0] == '-' && std::strtod(s.c_str(), nullptr) == 0.0)) {
            s.erase(0, 1); // no "-0"
        }
        return s;
    }
    static bool parse(const std::string &s, double &out) {
        std::string t;
        for (char c : s) {
            if (c == ',') {
                c = '.';
            }
            if (c != ' ') {
                t += c;
            }
        }
        if (t.empty()) {
            return false;
        }
        char *end = nullptr;
        const double v = std::strtod(t.c_str(), &end);
        if (end == t.c_str() || *end != '\0' || !std::isfinite(v)) {
            return false;
        }
        out = v;
        return true;
    }
    double snap(double v) const {
        double c = std::clamp(v, min_, max_);
        if (step_ > 0.0) {
            c = min_ + std::round((c - min_) / step_) * step_;
            c = std::clamp(c, min_, max_);
        }
        // Drop float noise beyond the shown decimals (0.1 + 0.2).
        const double k = std::pow(10.0, decimals_);
        return std::round(c * k) / k;
    }
    void step_by(double d) {
        if (editing_) {
            commit();
        }
        set_value(value_ + d, true);
        replace_ = has_focus();
    }
    void edit_replace(const std::string &s) {
        draft_ = s;
        caret_ = draft_.size();
        replace_ = false;
        edited();
    }
    void edited() {
        editing_ = true;
        replace_ = false;
        invalidate();
        if (has_focus() && window->window != nullptr) {
            const vx_rect c = caret_rect();
            vx_window_set_text_input_rect(window->window, &c);
        }
    }
    void commit() {
        if (!editing_) {
            return;
        }
        double v = 0.0;
        if (parse(draft_, v)) {
            set_value(v, true);
        } else {
            revert();
        }
    }
    void revert() {
        editing_ = false;
        draft_ = format(value_);
        caret_ = draft_.size();
        replace_ = has_focus();
        invalidate();
    }
    void paste() {
        if (window->window == nullptr) {
            return;
        }
        char buf[128];
        const size_t n = vx_clipboard_get_text(window->window, buf, sizeof(buf));
        double v = 0.0;
        if (n < sizeof(buf) && parse(std::string(buf, n), v)) {
            set_value(v, true);
        }
    }

    vx_rect up_rect() const {
        return vx_rect{frame.x + frame.width - kButtonWidth, frame.y, kButtonWidth, std::floor(frame.height * 0.5f)};
    }
    vx_rect down_rect() const {
        const float h = std::floor(frame.height * 0.5f);
        return vx_rect{frame.x + frame.width - kButtonWidth, frame.y + h, kButtonWidth, frame.height - h};
    }
    vx_rect text_rect() const {
        return vx_rect{frame.x + kPadX, frame.y, std::max(0.0f, frame.width - 2.0f * kPadX - kButtonWidth), frame.height};
    }
    vx_rect caret_rect() {
        block_.update(text_context(), font(), draft_, -1.0f);
        vx_rect r{0.0f, 0.0f, 0.0f, block_.size().height};
        if (block_.layout() != nullptr) {
            vx_text_layout_caret_rect(block_.layout(), std::min(caret_, draft_.size()), &r);
        }
        const vx_rect in = text_rect();
        const float ty = frame.y + std::round((frame.height - block_.size().height) * 0.5f);
        return vx_rect{in.x + r.x, ty + r.y, 1.0f, std::max(r.height, 1.0f)};
    }

    double value_ = 0.0;
    double min_ = 0.0;
    double max_ = 100.0;
    double step_ = 1.0;
    int decimals_ = 0;
    std::string draft_ = "0";
    size_t caret_ = 1;
    bool editing_ = false;
    bool replace_ = false;
    int hot_button_ = 0;
    int pressed_button_ = 0;
    TextBlock block_;
};

} // namespace

std::unique_ptr<vx_widget> make_spin_box(UiWindow *window) { return std::make_unique<SpinBox>(window); }

} // namespace vexel::ui
