// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2), Phase 6: Toast.
//
// A toast is an overlay child of any widget, shown at the bottom center of
// its window above everything but dialogs. It never takes the keyboard by
// itself: screen readers hear it through a live region (STATUS, or ALERT
// when urgent), F6 moves the focus to its action button, Escape closes it
// and the focus goes back. Its timer is one app timer (no repeating
// timers) that pauses while the pointer is on the toast or it has focus
// (WCAG 2.2.1). It slides up and fades in, and fades out, with the
// animation clock.

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <new>

namespace miyov::ui {

namespace {

constexpr float kMaxTextWidth = 360.0f;
constexpr float kMargin = 16.0f;
constexpr float kGap = 8.0f;

void toast_due(mv_app *app, void *userdata);
void toast_faded(mv_app *app, uint32_t id, double value, void *userdata);

class Toast final : public mv_widget {
  public:
    explicit Toast(UiWindow *w) : mv_widget(MV_WIDGET_TOAST, w) { overlay = true; }
    ~Toast() override {
        cancel_timer();
        if (fade_ != 0) {
            const uint32_t id = fade_;
            fade_ = 0;
            mv_animation_cancel(static_cast<mv_app *>(&app()), id, false);
        }
        unhook();
    }
    uint32_t a11y_role() const override { return urgent_ ? MV_A11Y_ROLE_ALERT : MV_A11Y_ROLE_STATUS; }
    bool focusable() const override { return open_ && !action_.empty(); }
    bool is_open() const override { return open_; }
    void on_theme_changed() override {
        block_.reset();
        action_block_.reset();
    }

    mv_result show(const char *t, uint32_t duration_ms, bool urgent) {
        try {
            text = t != nullptr ? t : "";
        } catch (const std::bad_alloc &) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        if (urgent != urgent_ && a11y != nullptr) {
            // The role changes: a new node, so the live region is announced.
            urgent_ = urgent;
            window->unregister_node(a11y);
            mv_a11y_node *p = mv_a11y_node_parent(a11y);
            mv_a11y_node_remove(a11y);
            a11y = nullptr;
            if (p != nullptr && mv_a11y_node_add_child(p, a11y_role(), &a11y) == MV_OK) {
                window->register_node(this, a11y);
            }
        }
        urgent_ = urgent;
        duration_ = duration_ms;
        if (fade_ != 0) {
            const uint32_t id = fade_;
            fade_ = 0;
            mv_animation_cancel(static_cast<mv_app *>(&app()), id, false);
        }
        const bool was_open = open_;
        open_ = true;
        if (std::find(window->toasts.begin(), window->toasts.end(), this) == window->toasts.end()) {
            try {
                window->toasts.push_back(this);
                window->key_hooks.push_back(this);
            } catch (const std::bad_alloc &) {
                open_ = false;
                return MV_ERROR_OUT_OF_MEMORY;
            }
        }
        window->layout_toasts();
        if (!was_open) {
            opacity = 0.0f;
            translation = mv_point{0.0f, 12.0f};
            mv_widget_animate(this, MV_ANIMATE_OPACITY, 1.0, 180, MV_EASE_STANDARD, nullptr);
            mv_widget_animate(this, MV_ANIMATE_TRANSLATE_Y, 0.0, 220, MV_EASE_STANDARD, nullptr);
        }
        invalidate_all();
        restart_timer(duration_);
        update_a11y();
        return MV_OK;
    }
    bool close() override {
        if (!open_ || closing_) {
            return false;
        }
        closing_ = true;
        cancel_timer();
        if (has_focus()) {
            window->set_focus(focus_before_, window->focus_visible);
        }
        mv_animation_desc d{};
        d.struct_size = sizeof(d);
        d.property = MV_ANIMATE_OPACITY;
        d.widget = this;
        d.from = static_cast<double>(opacity);
        d.to = 0.0;
        d.duration_ms = 150;
        d.easing = MV_EASE_IN;
        d.on_finish = toast_faded;
        d.userdata = this;
        if (mv_animation_start(static_cast<mv_app *>(&app()), &d, &fade_) != MV_OK) {
            finish_close();
        }
        return true;
    }
    void finish_close() {
        fade_ = 0;
        closing_ = false;
        if (!open_) {
            return;
        }
        invalidate_all();
        open_ = false;
        unhook();
        window->layout_toasts();
        update_a11y();
        emit(MV_WIDGET_EVENT_CLOSE);
    }
    mv_result set_action(const char *label) {
        try {
            action_ = label != nullptr ? label : "";
        } catch (const std::bad_alloc &) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        action_block_.reset();
        if (open_) {
            window->layout_toasts();
            invalidate_all();
        }
        update_a11y();
        return MV_OK;
    }

    // Placed by the window, newest at the bottom.
    float measure_height() {
        block_.update(text_context(), font(), text, kMaxTextWidth);
        return std::ceil(std::max(block_.size().height, control_height() - 8.0f)) + 20.0f;
    }
    void place_at(float bottom) {
        block_.update(text_context(), font(), text, kMaxTextWidth);
        float w = std::ceil(block_.size().width) + 32.0f;
        if (!action_.empty()) {
            action_block_.update(text_context(), font(1.0f, MV_FONT_WEIGHT_SEMIBOLD), action_, -1.0f);
            w += std::ceil(action_block_.size().width) + 36.0f;
        }
        w = std::min(w, std::max(120.0f, window->width - 2.0f * kMargin));
        const float h = measure_height();
        const mv_rect f{std::round((window->width - w) * 0.5f), std::round(bottom - h), w, h};
        if (!same_rect(f, frame)) {
            invalidate_all();
            frame = f;
            visible = f;
            placed = true;
            invalidate_all();
        }
        if (a11y != nullptr) {
            mv_a11y_node_set_bounds(a11y, &frame);
            window->a11y_dirty = true;
        }
    }

    mv_widget *hit_test(mv_point p) override { return open_ && contains(frame, p) ? this : nullptr; }
    void on_hover(bool inside) override {
        mv_widget::on_hover(inside);
        if (inside) {
            pause_timer();
        } else if (!has_focus()) {
            restart_timer(remaining_);
        }
    }
    void on_focus(bool focused) override {
        mv_widget::on_focus(focused);
        if (focused) {
            pause_timer();
        } else if (!hovered && open_) {
            restart_timer(remaining_);
        }
        invalidate_all();
    }
    void on_mouse_move(mv_point p) override {
        const bool hot = contains(action_rect(), p);
        if (hot != action_hot_) {
            action_hot_ = hot;
            invalidate_all();
        }
    }
    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != MV_MOUSE_LEFT) {
            return false;
        }
        if (!action_.empty() && contains(action_rect(), e.pos)) {
            activate();
        } else if (contains(close_rect(), e.pos)) {
            close();
        }
        return false;
    }
    void activate() override {
        if (!open_ || action_.empty()) {
            return;
        }
        emit(MV_WIDGET_EVENT_ACTIVATE);
        close();
    }
    bool on_key(const mv_event_key &k) override {
        const uint32_t mods = k.modifiers & kModMask;
        if (mods != 0U || k.repeat) {
            return false;
        }
        switch (k.keycode) {
        case MV_KEY_ENTER:
        case MV_KEY_KP_ENTER:
        case MV_KEY_SPACE:
            activate();
            return true;
        case MV_KEY_ESCAPE:
            close();
            return true;
        default:
            return false;
        }
    }
    // F6 from anywhere in the window: to the newest toast with an action.
    bool on_window_key(const mv_event_key &k) override {
        if (k.keycode != MV_KEY_F6 || (k.modifiers & kModMask) != 0U || !open_ || action_.empty() || has_focus()) {
            return false;
        }
        for (auto it = window->toasts.rbegin(); it != window->toasts.rend(); ++it) {
            if ((*it)->focusable()) {
                if (*it != this) {
                    return false; // a newer toast takes it
                }
                break;
            }
        }
        focus_before_ = window->focus;
        window->set_focus(this, true);
        return true;
    }
    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y == nullptr) {
            return;
        }
        mv_a11y_node_set_live(a11y, urgent_ ? MV_A11Y_LIVE_ASSERTIVE : MV_A11Y_LIVE_POLITE);
        mv_a11y_node_set_value(a11y, open_ ? text.c_str() : "");
        mv_a11y_node_set_description(a11y, action_.empty() ? "" : action_.c_str());
        if (!action_.empty()) {
            mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_CLICK);
        }
    }
    bool on_a11y_action(const A11yAction &a) override {
        if (a.action == MV_A11Y_ACTION_CLICK) {
            activate();
            return true;
        }
        return mv_widget::on_a11y_action(a);
    }

    void paint(Painter &p) override { (void)p; }
    void paint_overlay(Painter &p) override {
        if (!open_ || opacity <= 0.0f) {
            return;
        }
        const mv_rect area = inset(frame, -14.0f, -14.0f);
        const mv_rect moved{area.x + translation.x, area.y + translation.y, area.width, area.height};
        if (empty(intersect(unite(area, moved), p.damage))) {
            return;
        }
        const Theme &t = theme();
        const float saved_opacity = p.opacity;
        const mv_point saved_offset = p.offset;
        const mv_color saved_bg = p.bg;
        p.opacity = opacity;
        p.offset = translation;
        const float r = std::max(6.0f, t.control_radius + 2.0f);
        // Inverted colors, as toasts are on every desktop: dark on light
        // themes, light on dark ones.
        const mv_color bg = mix(t.text, t.window_bg, 0.08f);
        const mv_color fg = t.window_bg;
        p.shadow(frame, r, 10.0f, mv_point{0.0f, 3.0f}, t.shadow);
        p.round(frame, r, bg);
        p.bg = bg;
        if (has_focus() && window->focus_visible) {
            p.outline(inset(frame, 2.0f, 2.0f), t.accent, 2.0f);
        }
        const mv_size s = block_.size();
        p.text(block_, mv_point{frame.x + 16.0f, frame.y + std::round((frame.height - s.height) * 0.5f)}, fg, &frame);
        if (!action_.empty()) {
            const mv_rect ar = action_rect();
            if (action_hot_ || has_focus()) {
                p.round(ar, t.control_radius, with_alpha(fg, 0.15f));
            }
            const mv_size as = action_block_.size();
            p.text(action_block_, mv_point{ar.x + std::round((ar.width - as.width) * 0.5f), ar.y + std::round((ar.height - as.height) * 0.5f)},
                   mix(t.accent, fg, 0.35f));
        }
        p.opacity = saved_opacity;
        p.offset = saved_offset;
        p.bg = saved_bg;
    }

    void timer_due() {
        timer_ = 0;
        if (!hovered && !has_focus()) {
            close();
            window->flush();
        }
    }
    uint32_t fade_ = 0;

  private:
    mv_rect action_rect() const {
        const float w = std::ceil(action_block_.size().width) + 20.0f;
        return mv_rect{frame.x + frame.width - w - 8.0f, frame.y + 6.0f, w, frame.height - 12.0f};
    }
    mv_rect close_rect() const { return frame; }
    void invalidate_all() {
        if (window != nullptr && placed) {
            const mv_rect area = inset(frame, -14.0f, -14.0f);
            window->damage(unite(area, mv_rect{area.x + translation.x, area.y + translation.y, area.width, area.height}));
        }
    }
    void unhook() {
        if (window == nullptr) {
            return;
        }
        window->toasts.erase(std::remove(window->toasts.begin(), window->toasts.end(), this), window->toasts.end());
        window->key_hooks.erase(std::remove(window->key_hooks.begin(), window->key_hooks.end(), this),
                                window->key_hooks.end());
    }
    void restart_timer(uint32_t ms) {
        cancel_timer();
        if (duration_ == 0 || !open_) {
            return;
        }
        remaining_ = std::max<uint32_t>(ms, 1000U);
        started_ = Clock::now();
        mv_app_add_timer(static_cast<mv_app *>(&app()), remaining_, 0, toast_due, this, &timer_);
    }
    void pause_timer() {
        if (timer_ == 0) {
            return;
        }
        const auto spent = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started_).count();
        remaining_ = spent >= static_cast<long long>(remaining_) ? 0U : remaining_ - static_cast<uint32_t>(spent);
        cancel_timer();
    }
    void cancel_timer() {
        if (timer_ != 0) {
            mv_app_remove_timer(static_cast<mv_app *>(&app()), timer_);
            timer_ = 0;
        }
    }

    bool open_ = false;
    bool closing_ = false;
    bool urgent_ = false;
    bool action_hot_ = false;
    uint32_t duration_ = 0;
    uint32_t remaining_ = 0;
    uint32_t timer_ = 0;
    Clock::time_point started_{};
    mv_widget *focus_before_ = nullptr; // non-owning; cleared if it goes
    std::string action_;
    TextBlock block_;
    TextBlock action_block_;

  public:
    void widget_forgotten_global(mv_widget *w) {
        if (focus_before_ == w) {
            focus_before_ = nullptr;
        }
    }
};

void toast_due(mv_app *app, void *userdata) {
    (void)app;
    static_cast<Toast *>(userdata)->timer_due();
}

void toast_faded(mv_app *app, uint32_t id, double value, void *userdata) {
    (void)app;
    (void)value;
    auto *t = static_cast<Toast *>(userdata);
    if (t->fade_ == id) {
        t->finish_close();
    }
}

} // namespace

std::unique_ptr<mv_widget> make_toast(UiWindow *window) { return std::make_unique<Toast>(window); }

mv_result toast_show(mv_widget *toast, const char *text, uint32_t duration_ms, bool urgent) {
    return static_cast<Toast *>(toast)->show(text, duration_ms, urgent);
}

mv_result toast_set_action(mv_widget *toast, const char *label) {
    return static_cast<Toast *>(toast)->set_action(label);
}

void toast_forget(UiWindow *w, mv_widget *gone) {
    for (mv_widget *t : w->toasts) {
        static_cast<Toast *>(t)->widget_forgotten_global(gone);
    }
}

void UiWindow::layout_toasts() {
    float bottom = height - kMargin;
    for (auto it = toasts.rbegin(); it != toasts.rend(); ++it) {
        auto *t = static_cast<Toast *>(*it);
        t->place_at(bottom);
        bottom = t->frame.y - kGap;
    }
}

} // namespace miyov::ui

extern "C" {

mv_result mv_toast_show(mv_widget *toast, const char *text_utf8, uint32_t duration_ms, bool urgent) {
    if (toast == nullptr || toast->kind != MV_WIDGET_TOAST) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::ui::toast_show(toast, text_utf8, duration_ms, urgent);
}

mv_result mv_toast_set_action(mv_widget *toast, const char *label_utf8) {
    if (toast == nullptr || toast->kind != MV_WIDGET_TOAST) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::ui::toast_set_action(toast, label_utf8);
}

} // extern "C"
