// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2), Phase 6: property animations, easing curves and
// enter / exit transitions.
//
// One frame clock per app, at the refresh rate of the fastest monitor that
// shows one of its windows (120 Hz: every 8.33 ms). It runs only while there
// is an animation, and sleeps through delays. Each tick
// advances every animation, writes the animated property (which damages
// only the widget's rectangles, so a fading toast repaints the toast and
// nothing else), and removes the animations that ended. When the list is
// empty the clock stops: an idle app has no timer at all, so it makes
// no wakeups (Section 5.1: 0% CPU, at most 1 wakeup per second).
//
// With animations off (MV_ANIMATIONS_OFF, or the desktop's "reduce motion"
// under MV_ANIMATIONS_SYSTEM) every animation jumps to its end value at
// once and transitions show and hide immediately.

#include <ui_internal.hpp>
#include <miyov_abi.hpp>
#include <miyov/testing.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <new>

namespace miyov::ui {

namespace {

constexpr auto kCheckRateEvery = std::chrono::seconds(1);

Clock::time_point clock_now(const App &app) { return Clock::now() + app.animations.skew; }

double bezier_axis(double a1, double a2, double t) {
    // B(t) for control values 0, a1, a2, 1.
    const double u = 1.0 - t;
    return 3.0 * u * u * t * a1 + 3.0 * u * t * t * a2 + t * t * t;
}

double bezier_axis_slope(double a1, double a2, double t) {
    const double u = 1.0 - t;
    return 3.0 * u * u * a1 + 6.0 * u * t * (a2 - a1) + 3.0 * t * t * (1.0 - a2);
}

double cubic_bezier(double x1, double y1, double x2, double y2, double x) {
    if (x <= 0.0) {
        return 0.0;
    }
    if (x >= 1.0) {
        return 1.0;
    }
    // Solve x(t) = x: Newton from a good guess, bisection as a fallback.
    double t = x;
    for (int i = 0; i < 8; ++i) {
        const double err = bezier_axis(x1, x2, t) - x;
        if (std::fabs(err) < 1e-7) {
            return bezier_axis(y1, y2, t);
        }
        const double d = bezier_axis_slope(x1, x2, t);
        if (std::fabs(d) < 1e-6) {
            break;
        }
        t -= err / d;
        if (t < 0.0 || t > 1.0) {
            break;
        }
    }
    double lo = 0.0;
    double hi = 1.0;
    t = x;
    for (int i = 0; i < 40; ++i) {
        const double v = bezier_axis(x1, x2, t);
        if (std::fabs(v - x) < 1e-7) {
            break;
        }
        if (v < x) {
            lo = t;
        } else {
            hi = t;
        }
        t = (lo + hi) * 0.5;
    }
    return bezier_axis(y1, y2, t);
}

double read_property(const mv_animation_desc &d) {
    mv_widget *w = d.widget;
    switch (d.property) {
    case MV_ANIMATE_OPACITY:
        return w != nullptr ? static_cast<double>(w->opacity) : 1.0;
    case MV_ANIMATE_TRANSLATE_X:
        return w != nullptr ? static_cast<double>(w->translation.x) : 0.0;
    case MV_ANIMATE_TRANSLATE_Y:
        return w != nullptr ? static_cast<double>(w->translation.y) : 0.0;
    case MV_ANIMATE_VALUE:
        return w != nullptr ? w->get_value() : 0.0;
    case MV_ANIMATE_WIDTH:
        return w != nullptr ? static_cast<double>(w->frame.width) : 0.0;
    case MV_ANIMATE_HEIGHT:
        return w != nullptr ? static_cast<double>(w->frame.height) : 0.0;
    case MV_ANIMATE_SIGNAL:
        return d.signal != nullptr ? mv_signal_get_number(d.signal) : 0.0;
    default:
        return 0.0;
    }
}

void write_property(const mv_animation_desc &d, double v) {
    mv_widget *w = d.widget;
    switch (d.property) {
    case MV_ANIMATE_OPACITY:
        mv_widget_set_opacity(w, static_cast<float>(std::clamp(v, 0.0, 1.0)));
        break;
    case MV_ANIMATE_TRANSLATE_X:
        mv_widget_set_translation(w, static_cast<float>(v), w->translation.y);
        break;
    case MV_ANIMATE_TRANSLATE_Y:
        mv_widget_set_translation(w, w->translation.x, static_cast<float>(v));
        break;
    case MV_ANIMATE_VALUE:
        w->set_value(v, false);
        break;
    case MV_ANIMATE_WIDTH:
    case MV_ANIMATE_HEIGHT: {
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_layout_node_get_style(w->node, &st);
        mv_dimension &dim = d.property == MV_ANIMATE_WIDTH ? st.width : st.height;
        dim = mv_dimension{static_cast<float>(std::max(0.0, v)), MV_UNIT_POINTS};
        mv_layout_node_set_style(w->node, &st);
        w->relayout();
        break;
    }
    case MV_ANIMATE_SIGNAL:
        mv_signal_set_number(d.signal, v);
        break;
    default:
        break;
    }
}

bool same_target(const mv_animation_desc &a, const mv_animation_desc &b) {
    if (a.property == MV_ANIMATE_CALLBACK || a.property != b.property) {
        return false;
    }
    return a.property == MV_ANIMATE_SIGNAL ? a.signal == b.signal : a.widget == b.widget;
}

void read_refresh_rate(App &app, Clock::time_point now) {
    AnimationClock &c = app.animations;
    double hz = 0.0;
    for (const auto &w : app.windows) {
        hz = std::max(hz, mv_window_get_refresh_rate(w->window));
    }
    c.interval = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / (hz > 0.0 ? hz : 60.0)));
    c.check_rate = now + kCheckRateEvery;
}

void ensure_clock(App &app) {
    AnimationClock &c = app.animations;
    if (c.list.empty()) {
        return;
    }
    const auto now = Clock::now();
    if (!c.running) {
        c.running = true;
        read_refresh_rate(app, now);
        c.next_frame = now + c.interval;
    } else {
        // It may be sleeping through another animation's delay.
        c.next_frame = std::min(c.next_frame, now + c.interval);
    }
}

void stop_clock_if_idle(App &app) {
    if (app.animations.list.empty()) {
        app.animations.running = false;
    }
}

// What happens after an animation ended (outside the list).
void finish(App &app, const Animation &a) {
    mv_widget *w = a.desc.widget;
    if (a.transition_exit && w != nullptr && w->exiting) {
        w->exiting = false;
        if (w->destroy_after_exit) {
            w->destroy_after_exit = false;
            w->opacity = 1.0f;
            mv_widget_destroy(w);
            w = nullptr;
        } else {
            set_visible_now(w, false);
            // Ready for the next enter transition.
            w->opacity = 1.0f;
            w->translation = mv_point{0.0f, 0.0f};
        }
    }
    if (a.desc.on_finish != nullptr) {
        a.desc.on_finish(static_cast<mv_app *>(&app), a.id, a.value, a.desc.userdata);
    }
}

// Advance one animation to `now`; true when it ended.
bool step(Animation &a, Clock::time_point now) {
    if (now < a.start) {
        return false;
    }
    if (!a.resolved) {
        a.from = std::isnan(a.desc.from) ? read_property(a.desc) : a.desc.from;
        a.resolved = true;
    }
    const double dur = static_cast<double>(a.desc.duration_ms);
    double t = 1.0;
    bool ended = false;
    if (dur > 0.0) {
        double elapsed = std::chrono::duration<double, std::milli>(now - a.start).count();
        // Runs completed since the start.
        const double runs = std::floor(elapsed / dur);
        const bool forever = a.desc.repeat == MV_ANIMATION_REPEAT_FOREVER;
        const double total = forever ? std::numeric_limits<double>::infinity() : static_cast<double>(a.desc.repeat) + 1.0;
        if (runs >= total) {
            ended = true;
            a.run = forever ? a.run : a.desc.repeat;
            t = 1.0;
        } else {
            a.run = static_cast<uint32_t>(std::min(runs, 4.0e9));
            elapsed -= runs * dur;
            t = elapsed / dur;
        }
    } else {
        ended = true;
        a.run = a.desc.repeat == MV_ANIMATION_REPEAT_FOREVER ? 0 : a.desc.repeat;
    }
    const bool back = a.desc.alternate && (a.run % 2U) == 1U;
    double e = mv_easing_apply(a.desc.easing, a.desc.bezier, t);
    if (back) {
        e = 1.0 - e;
    }
    a.value = a.from + (a.desc.to - a.from) * e;
    return ended;
}

} // namespace

bool animations_enabled(const App &app) {
    switch (app.animations.mode) {
    case MV_ANIMATIONS_ON:
        return true;
    case MV_ANIMATIONS_OFF:
        return false;
    default:
        break;
    }
    const_cast<App &>(app).ensure_appearance();
    return (app.follow_system & MV_FOLLOW_REDUCED_MOTION) == 0U || !app.desktop.reduced_motion;
}

void animation_frame_due(App &app) {
    AnimationClock &c = app.animations;
    const auto now = Clock::now();
    if (!c.running || now < c.next_frame) {
        return;
    }
    if (now >= c.check_rate) {
        read_refresh_rate(app, now);
    }
    // Stay on the rhythm: a frame that took too long skips some, it does not
    // shift the ones after it.
    c.next_frame += c.interval * ((now - c.next_frame) / c.interval + 1);
    animation_tick(app);
    if (!c.running) {
        return;
    }
    // Everything still waits for its delay: sleep until the first one starts.
    Clock::time_point first = Clock::time_point::max();
    for (const Animation &a : c.list) {
        first = std::min(first, a.start);
    }
    c.next_frame = std::max(c.next_frame, first - c.skew);
}

void animation_tick(App &app) {
    AnimationClock &c = app.animations;
    if (c.ticking) {
        return;
    }
    c.ticking = true;
    ++c.frames;
    const Clock::time_point now = clock_now(app);
    std::vector<uint32_t> ids;
    try {
        ids.reserve(c.list.size());
        for (const Animation &a : c.list) {
            ids.push_back(a.id);
        }
    } catch (const std::bad_alloc &) {
        c.ticking = false;
        return;
    }
    for (const uint32_t id : ids) {
        auto it = std::find_if(c.list.begin(), c.list.end(), [id](const Animation &a) { return a.id == id; });
        if (it == c.list.end() || it->done) {
            continue; // cancelled by a callback of this tick
        }
        if (now < it->start) {
            continue; // still in its delay
        }
        it->done = step(*it, now);
        // Callbacks may start or cancel animations: copy what they need.
        const mv_animation_desc d = it->desc;
        const double v = it->value;
        if (d.property != MV_ANIMATE_CALLBACK) {
            write_property(d, v);
        }
        if (d.on_update != nullptr) {
            d.on_update(static_cast<mv_app *>(&app), id, v, d.userdata);
        }
    }
    std::vector<Animation> ended;
    for (auto it = c.list.begin(); it != c.list.end();) {
        if (it->done) {
            try {
                ended.push_back(*it);
            } catch (const std::bad_alloc &) {
            }
            it = c.list.erase(it);
        } else {
            ++it;
        }
    }
    c.ticking = false;
    stop_clock_if_idle(app);
    for (const Animation &a : ended) {
        finish(app, a);
    }
    stop_clock_if_idle(app);
}

void animations_widget_gone(App &app, mv_widget *w) {
    AnimationClock &c = app.animations;
    // No callbacks: their userdata may be the widget itself.
    c.list.erase(std::remove_if(c.list.begin(), c.list.end(), [w](const Animation &a) { return a.desc.widget == w; }),
                 c.list.end());
    if (!c.ticking) {
        stop_clock_if_idle(app);
    }
}

// A SIGNAL animation's signal was destroyed: drop it (no callbacks).
void animations_signal_gone(App &app, mv_signal *sig) {
    AnimationClock &c = app.animations;
    c.list.erase(std::remove_if(c.list.begin(), c.list.end(),
                                [sig](const Animation &a) {
                                    return a.desc.property == MV_ANIMATE_SIGNAL && a.desc.signal == sig;
                                }),
                 c.list.end());
    if (!c.ticking) {
        stop_clock_if_idle(app);
    }
}

void App::widget_gone_phase6(mv_widget *w) {
    animations_widget_gone(*this, w);
    model_widget_gone(*this, w);
}

// Enter / exit transition for mv_widget_set_visible. Returns true when an
// exit transition started (the widget stays shown until it ends).
bool transition_visibility(mv_widget *w, bool visible) {
    App &app = w->window->app;
    if (w->transition == MV_TRANSITION_NONE || !animations_enabled(app) || !w->placed) {
        return false;
    }
    float dx = 0.0f;
    float dy = 0.0f;
    switch (w->transition) {
    case MV_TRANSITION_SLIDE_UP:
        dy = 12.0f;
        break;
    case MV_TRANSITION_SLIDE_DOWN:
        dy = -12.0f;
        break;
    case MV_TRANSITION_SLIDE_LEFT:
        dx = 16.0f;
        break;
    case MV_TRANSITION_SLIDE_RIGHT:
        dx = -16.0f;
        break;
    default:
        break;
    }
    const uint32_t ms = w->transition_ms;
    const uint32_t easing = w->transition_easing;
    mv_animation_desc d{};
    d.struct_size = sizeof(d);
    d.widget = w;
    d.duration_ms = ms;
    d.easing = easing;
    d.from = std::numeric_limits<double>::quiet_NaN();
    if (visible) {
        // Enter: from transparent (and offset) to where it belongs.
        w->exiting = false;
        mv_widget_set_opacity(w, 0.0f);
        mv_widget_set_translation(w, dx, dy);
        d.property = MV_ANIMATE_OPACITY;
        d.to = 1.0;
        mv_animation_start(static_cast<mv_app *>(&app), &d, nullptr);
        if (dx != 0.0f || dy != 0.0f) {
            d.property = dx != 0.0f ? MV_ANIMATE_TRANSLATE_X : MV_ANIMATE_TRANSLATE_Y;
            d.to = 0.0;
            mv_animation_start(static_cast<mv_app *>(&app), &d, nullptr);
        }
        return false;
    }
    // Exit: fade (and slide) away, then hide.
    w->exiting = true;
    if (dx != 0.0f || dy != 0.0f) {
        d.property = dx != 0.0f ? MV_ANIMATE_TRANSLATE_X : MV_ANIMATE_TRANSLATE_Y;
        d.to = static_cast<double>(dx != 0.0f ? dx : dy);
        mv_animation_start(static_cast<mv_app *>(&app), &d, nullptr);
    }
    d.property = MV_ANIMATE_OPACITY;
    d.to = 0.0;
    uint32_t id = 0;
    if (mv_animation_start(static_cast<mv_app *>(&app), &d, &id) != MV_OK || id == 0) {
        w->exiting = false;
        return false;
    }
    for (Animation &a : app.animations.list) {
        if (a.id == id) {
            a.transition_exit = true;
        }
    }
    return true;
}

} // namespace miyov::ui

using miyov::ui::App;

extern "C" {

double mv_easing_apply(uint32_t easing, const float *bezier, double t) {
    if (!(t > 0.0)) {
        return 0.0;
    }
    if (t >= 1.0) {
        return 1.0;
    }
    switch (easing) {
    case MV_EASE_LINEAR:
        return t;
    case MV_EASE_IN:
        return miyov::ui::cubic_bezier(0.42, 0.0, 1.0, 1.0, t);
    case MV_EASE_OUT:
        return miyov::ui::cubic_bezier(0.0, 0.0, 0.58, 1.0, t);
    case MV_EASE_IN_OUT:
        return miyov::ui::cubic_bezier(0.42, 0.0, 0.58, 1.0, t);
    case MV_EASE_STANDARD:
        return miyov::ui::cubic_bezier(0.2, 0.0, 0.0, 1.0, t);
    case MV_EASE_OUT_BACK: {
        constexpr double c1 = 1.70158;
        constexpr double c3 = c1 + 1.0;
        const double u = t - 1.0;
        return 1.0 + c3 * u * u * u + c1 * u * u;
    }
    case MV_EASE_SPRING: {
        // Critically damped spring, normalized to reach 1 at t = 1.
        constexpr double w = 10.0;
        const double end = 1.0 - (1.0 + w) * std::exp(-w);
        return (1.0 - (1.0 + w * t) * std::exp(-w * t)) / end;
    }
    case MV_EASE_CUBIC_BEZIER:
        if (bezier == nullptr) {
            return t;
        }
        return miyov::ui::cubic_bezier(std::clamp(static_cast<double>(bezier[0]), 0.0, 1.0), bezier[1],
                                       std::clamp(static_cast<double>(bezier[2]), 0.0, 1.0), bezier[3], t);
    default:
        return t;
    }
}

mv_result mv_animation_start(mv_app *app, const mv_animation_desc *desc, uint32_t *out_animation_id) {
    if (out_animation_id != nullptr) {
        *out_animation_id = 0;
    }
    mv_animation_desc given;
    if (!miyov::abi::read(desc, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    desc = &given;
    if (app == nullptr ||
        desc->property > MV_ANIMATE_SIGNAL || desc->easing > MV_EASE_CUBIC_BEZIER || !std::isfinite(desc->to) ||
        std::isinf(desc->from)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    const bool widget_prop = desc->property >= MV_ANIMATE_OPACITY && desc->property <= MV_ANIMATE_HEIGHT;
    if ((widget_prop && (desc->widget == nullptr || &desc->widget->window->app != app)) ||
        (desc->property == MV_ANIMATE_SIGNAL &&
         (desc->signal == nullptr || desc->signal->app != app || desc->signal->kind != MV_SIGNAL_NUMBER)) ||
        (desc->property == MV_ANIMATE_VALUE && !desc->widget->has_value()) ||
        (desc->property == MV_ANIMATE_CALLBACK && desc->on_update == nullptr && desc->on_finish == nullptr)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    miyov::ui::AnimationClock &c = app->animations;
    miyov::ui::Animation a;
    a.desc = *desc;
    a.desc.struct_size = sizeof(mv_animation_desc);
    a.id = c.next_id++;
    if (c.next_id == 0) {
        c.next_id = 1;
    }
    a.start = miyov::ui::clock_now(*app) + std::chrono::milliseconds(desc->delay_ms);
    if (!miyov::ui::animations_enabled(*app)) {
        if (desc->repeat == MV_ANIMATION_REPEAT_FOREVER) {
            return MV_OK; // never ends: with motion off it does not start
        }
        // Jump to the end now.
        a.from = std::isnan(desc->from) ? miyov::ui::read_property(a.desc) : desc->from;
        a.resolved = true;
        const bool back = desc->alternate && (desc->repeat % 2U) == 1U;
        a.value = back ? a.from : desc->to;
        // Replace a running animation of the same property.
        auto &list = c.list;
        std::vector<miyov::ui::Animation> replaced;
        for (auto it = list.begin(); it != list.end();) {
            if (miyov::ui::same_target(it->desc, a.desc)) {
                replaced.push_back(*it);
                it = list.erase(it);
            } else {
                ++it;
            }
        }
        if (desc->property != MV_ANIMATE_CALLBACK) {
            miyov::ui::write_property(a.desc, a.value);
        }
        if (desc->on_update != nullptr) {
            desc->on_update(app, a.id, a.value, desc->userdata);
        }
        for (const auto &r : replaced) {
            if (r.desc.on_finish != nullptr) {
                r.desc.on_finish(app, r.id, r.value, r.desc.userdata);
            }
        }
        if (out_animation_id != nullptr) {
            *out_animation_id = a.id;
        }
        miyov::ui::finish(*app, a);
        miyov::ui::stop_clock_if_idle(*app);
        return MV_OK;
    }
    std::vector<miyov::ui::Animation> replaced;
    try {
        for (auto it = c.list.begin(); it != c.list.end();) {
            if (miyov::ui::same_target(it->desc, a.desc)) {
                // The new one starts from where the old one is.
                if (std::isnan(a.desc.from) && it->resolved) {
                    a.from = it->value;
                    a.resolved = desc->delay_ms == 0;
                }
                replaced.push_back(*it);
                it = c.list.erase(it);
            } else {
                ++it;
            }
        }
        c.list.push_back(a);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    if (out_animation_id != nullptr) {
        *out_animation_id = a.id;
    }
    miyov::ui::ensure_clock(*app);
    for (const auto &r : replaced) {
        if (r.desc.on_finish != nullptr) {
            r.desc.on_finish(app, r.id, r.value, r.desc.userdata);
        }
    }
    return MV_OK;
}

mv_result mv_animation_cancel(mv_app *app, uint32_t animation_id, bool finish_it) {
    if (app == nullptr || animation_id == 0) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    miyov::ui::AnimationClock &c = app->animations;
    auto it = std::find_if(c.list.begin(), c.list.end(),
                           [animation_id](const miyov::ui::Animation &a) { return a.id == animation_id; });
    if (it == c.list.end()) {
        return MV_ERROR_NOT_FOUND;
    }
    miyov::ui::Animation a = *it;
    c.list.erase(it);
    if (finish_it) {
        if (!a.resolved) {
            a.from = std::isnan(a.desc.from) ? miyov::ui::read_property(a.desc) : a.desc.from;
            a.resolved = true;
        }
        const bool back = a.desc.alternate && a.desc.repeat != MV_ANIMATION_REPEAT_FOREVER && (a.desc.repeat % 2U) == 1U;
        a.value = back ? a.from : a.desc.to;
        if (a.desc.property != MV_ANIMATE_CALLBACK) {
            miyov::ui::write_property(a.desc, a.value);
        }
        if (a.desc.on_update != nullptr) {
            a.desc.on_update(app, a.id, a.value, a.desc.userdata);
        }
    } else {
        // A cancelled exit transition leaves the widget shown.
        if (a.transition_exit && a.desc.widget != nullptr) {
            a.desc.widget->exiting = false;
            a.desc.widget->destroy_after_exit = false;
            a.transition_exit = false;
        }
    }
    if (!c.ticking) {
        miyov::ui::stop_clock_if_idle(*app);
    }
    miyov::ui::finish(*app, a);
    return MV_OK;
}

bool mv_animation_is_running(const mv_app *app, uint32_t animation_id) {
    if (app == nullptr) {
        return false;
    }
    const auto &l = app->animations.list;
    return std::any_of(l.begin(), l.end(), [animation_id](const miyov::ui::Animation &a) {
        return a.id == animation_id && !a.done;
    });
}

mv_result mv_widget_animate(mv_widget *widget, uint32_t property, double to, uint32_t duration_ms, uint32_t easing,
                            uint32_t *out_animation_id) {
    if (widget == nullptr || property < MV_ANIMATE_OPACITY || property > MV_ANIMATE_HEIGHT) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    mv_animation_desc d{};
    d.struct_size = sizeof(d);
    d.property = property;
    d.widget = widget;
    d.from = std::numeric_limits<double>::quiet_NaN();
    d.to = to;
    d.duration_ms = duration_ms;
    d.easing = easing;
    return mv_animation_start(static_cast<mv_app *>(&widget->window->app), &d, out_animation_id);
}

mv_result mv_widget_set_transition(mv_widget *widget, uint32_t transition, uint32_t duration_ms, uint32_t easing) {
    if (widget == nullptr || transition > MV_TRANSITION_SLIDE_RIGHT || easing > MV_EASE_CUBIC_BEZIER ||
        duration_ms > 10000U) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    widget->transition = transition;
    widget->transition_ms = duration_ms;
    widget->transition_easing = easing;
    return MV_OK;
}

mv_result mv_widget_destroy_animated(mv_widget *widget) {
    if (widget == nullptr || widget->parent == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (widget->exiting) {
        widget->destroy_after_exit = true;
        return MV_OK;
    }
    if (widget->shown && miyov::ui::transition_visibility(widget, false)) {
        widget->destroy_after_exit = true;
        return MV_OK;
    }
    mv_widget_destroy(widget);
    return MV_OK;
}

mv_result mv_app_set_animations(mv_app *app, uint32_t mode) {
    if (app == nullptr || mode > MV_ANIMATIONS_OFF) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    app->animations.mode = mode;
    if (!miyov::ui::animations_enabled(*app)) {
        std::vector<uint32_t> ids;
        for (const auto &a : app->animations.list) {
            ids.push_back(a.id);
        }
        for (const uint32_t id : ids) {
            mv_animation_cancel(app, id, true);
        }
    }
    for (auto &w : app->windows) {
        w->damage(mv_rect{0.0f, 0.0f, w->width, w->height}); // spinners redraw still
    }
    return MV_OK;
}

bool mv_app_animations_enabled(const mv_app *app) { return app != nullptr && miyov::ui::animations_enabled(*app); }

mv_result mv_app_advance_animations(mv_app *app, uint32_t ms) {
    if (app == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    app->animations.skew += std::chrono::milliseconds(ms);
    miyov::ui::animation_tick(*app);
    return MV_OK;
}

mv_result mv_app_get_stats(const mv_app *app, mv_app_stats *out_stats) {
    if (app == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    mv_app_stats st{};
    st.windows = static_cast<uint32_t>(app->windows.size());
    st.timers = static_cast<uint32_t>(app->timers.size()) + (app->animations.running ? 1 : 0);
    st.animations = static_cast<uint32_t>(app->animations.list.size());
    st.signals = static_cast<uint32_t>(app->signals.size());
    st.models = static_cast<uint32_t>(app->models.size());
    st.animation_frames = app->animations.frames;
    return miyov::abi::write(out_stats, st) ? MV_OK : MV_ERROR_INVALID_ARGUMENT;
}

mv_result mv_widget_set_opacity(mv_widget *widget, float opacity) {
    if (widget == nullptr || !std::isfinite(opacity)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    opacity = std::clamp(opacity, 0.0f, 1.0f);
    if (opacity == widget->opacity) {
        return MV_OK;
    }
    widget->opacity = opacity;
    widget->invalidate();
    if (mv_signal *s = widget->bindings[MV_WIDGET_PROP_OPACITY]) {
        mv_signal_set_number(s, static_cast<double>(opacity));
    }
    return MV_OK;
}

float mv_widget_get_opacity(const mv_widget *widget) { return widget != nullptr ? widget->opacity : 0.0f; }

mv_result mv_widget_set_translation(mv_widget *widget, float dx, float dy) {
    if (widget == nullptr || !std::isfinite(dx) || !std::isfinite(dy)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (dx == widget->translation.x && dy == widget->translation.y) {
        return MV_OK;
    }
    widget->invalidate(); // where it was drawn
    widget->translation = mv_point{dx, dy};
    widget->invalidate(); // where it will be
    return MV_OK;
}

mv_result mv_widget_get_translation(const mv_widget *widget, float *out_dx, float *out_dy) {
    if (widget == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (out_dx != nullptr) {
        *out_dx = widget->translation.x;
    }
    if (out_dy != nullptr) {
        *out_dy = widget->translation.y;
    }
    return MV_OK;
}

} // extern "C"
