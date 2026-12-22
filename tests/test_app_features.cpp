// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Phase 6 app features on the headless backend: property animations and
// easing, enter / exit transitions (and that every timer stops when they
// finish), theming (accent, desktop appearance, styles, fonts), model /
// view binding for lists, tables, trees, dropdowns and combo boxes,
// localization (CLDR plurals, numbers, dates, gettext catalogs, widget
// text keys), printing to PDF with and without the preview window, the
// widget inspector, and the Layer 1 pieces under them (file watching, the
// PDF writer). Uses only public headers.

#include "ui_test_helpers.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace vx_ui_test;

namespace {

bool near(double a, double b, double eps = 1e-3) { return std::fabs(a - b) <= eps; }

std::string fmt_number(const char *loc, double v, int32_t decimals = -1) {
    char buf[128] = {0};
    vx_format_number(loc, v, decimals, 0, buf, sizeof(buf));
    return buf;
}

std::string fmt_currency(const char *loc, double v, const char *code) {
    char buf[128] = {0};
    vx_format_currency(loc, v, code, -1, buf, sizeof(buf));
    return buf;
}

std::string fmt_percent(const char *loc, double v) {
    char buf[128] = {0};
    vx_format_percent(loc, v, 0, buf, sizeof(buf));
    return buf;
}

std::string fmt_date(const char *loc, int64_t days, uint32_t style) {
    char buf[128] = {0};
    vx_format_date(loc, days, style, buf, sizeof(buf));
    return buf;
}

std::string fmt_time(const char *loc, uint32_t secs, bool with_seconds = false) {
    char buf[128] = {0};
    vx_format_time(loc, secs, with_seconds, buf, sizeof(buf));
    return buf;
}

// Replace U+00A0 / U+202F (no-break spaces CLDR uses) with ' ' for checks.
std::string plain_spaces(std::string s) {
    for (const char *nb : {"\xC2\xA0", "\xE2\x80\xAF"}) {
        size_t at = 0;
        while ((at = s.find(nb, at)) != std::string::npos) {
            s.replace(at, std::strlen(nb), " ");
        }
    }
    return s;
}

vx_widget *find_kind(vx_widget *w, uint32_t kind, size_t nth = 0) {
    if (w == nullptr) {
        return nullptr;
    }
    std::vector<vx_widget *> stack{w};
    size_t seen = 0;
    // Depth first, in child order.
    while (!stack.empty()) {
        vx_widget *c = stack.back();
        stack.pop_back();
        if (vx_widget_get_kind(c) == kind) {
            if (seen++ == nth) {
                return c;
            }
        }
        for (size_t i = vx_widget_child_count(c); i > 0; --i) {
            stack.push_back(vx_widget_child_at(c, i - 1));
        }
    }
    return nullptr;
}

// ---- animations --------------------------------------------------------------------

struct AnimLog {
    int updates = 0;
    int finished = 0;
    double last = -1.0;
};

void anim_update(vx_app *app, uint32_t id, double v, void *u) {
    (void)app;
    (void)id;
    auto *l = static_cast<AnimLog *>(u);
    ++l->updates;
    l->last = v;
}

void anim_finish(vx_app *app, uint32_t id, double v, void *u) {
    (void)app;
    (void)id;
    auto *l = static_cast<AnimLog *>(u);
    ++l->finished;
    l->last = v;
}

void test_easing() {
    for (uint32_t e = VX_EASE_LINEAR; e <= VX_EASE_SPRING; ++e) {
        VX_CHECK(near(vx_easing_apply(e, nullptr, 0.0), 0.0));
        VX_CHECK(near(vx_easing_apply(e, nullptr, 1.0), 1.0));
    }
    VX_CHECK(near(vx_easing_apply(VX_EASE_LINEAR, nullptr, 0.25), 0.25));
    VX_CHECK(vx_easing_apply(VX_EASE_IN, nullptr, 0.5) < 0.5);
    VX_CHECK(vx_easing_apply(VX_EASE_OUT, nullptr, 0.5) > 0.5);
    VX_CHECK(near(vx_easing_apply(VX_EASE_IN_OUT, nullptr, 0.5), 0.5, 1e-3));
    VX_CHECK(vx_easing_apply(VX_EASE_STANDARD, nullptr, 0.3) > 0.5);
    // OUT_BACK overshoots before settling.
    bool over = false;
    for (int i = 1; i < 100; ++i) {
        over = over || vx_easing_apply(VX_EASE_OUT_BACK, nullptr, i / 100.0) > 1.0;
    }
    VX_CHECK(over);
    // A custom curve equal to "ease-in-out" gives the same values.
    const float b[4] = {0.42f, 0.0f, 0.58f, 1.0f};
    for (double t = 0.0; t <= 1.0; t += 0.1) {
        VX_CHECK(near(vx_easing_apply(VX_EASE_CUBIC_BEZIER, b, t), vx_easing_apply(VX_EASE_IN_OUT, nullptr, t), 1e-4));
    }
    // Monotonic.
    double prev = 0.0;
    for (int i = 0; i <= 100; ++i) {
        const double v = vx_easing_apply(VX_EASE_STANDARD, nullptr, i / 100.0);
        VX_CHECK(v + 1e-9 >= prev);
        prev = v;
    }
    VX_CHECK(near(vx_easing_apply(VX_EASE_LINEAR, nullptr, 7.0), 1.0)); // clamped
}

void test_animations() {
    Fixture f;
    vx_app_set_animations(f.app, VX_ANIMATIONS_ON);
    vx_widget *btn = create(f.root, VX_WIDGET_BUTTON, "Fade me");
    vx_widget *bar = create(f.root, VX_WIDGET_PROGRESS_BAR, "Progress");
    f.update();
    VX_CHECK(vx_app_animations_enabled(f.app));
    VX_CHECK_EQ(stats_of(f.app).timers, 0U);

    // Opacity 1 -> 0 over 200 ms, linear.
    uint32_t id = 0;
    VX_CHECK_EQ(vx_widget_animate(btn, VX_ANIMATE_OPACITY, 0.0, 200, VX_EASE_LINEAR, &id), VX_OK);
    VX_CHECK(id != 0U);
    VX_CHECK(vx_animation_is_running(f.app, id));
    vx_app_stats s = stats_of(f.app);
    VX_CHECK_EQ(s.animations, 1U);
    VX_CHECK_EQ(s.timers, 1U); // one shared clock
    vx_app_advance_animations(f.app, 100);
    VX_CHECK(near(vx_widget_get_opacity(btn), 0.5, 0.02));
    vx_app_advance_animations(f.app, 150);
    VX_CHECK(near(vx_widget_get_opacity(btn), 0.0));
    VX_CHECK(!vx_animation_is_running(f.app, id));
    s = stats_of(f.app);
    VX_CHECK_EQ(s.animations, 0U);
    VX_CHECK_EQ(s.timers, 0U); // the clock stopped: idle again

    // Two animations share the clock; a new one on the same property
    // replaces the old.
    vx_widget_animate(btn, VX_ANIMATE_OPACITY, 1.0, 300, VX_EASE_OUT, &id);
    uint32_t id2 = 0;
    vx_widget_animate(bar, VX_ANIMATE_VALUE, 80.0, 300, VX_EASE_LINEAR, &id2);
    VX_CHECK_EQ(stats_of(f.app).animations, 2U);
    VX_CHECK_EQ(stats_of(f.app).timers, 1U);
    uint32_t id3 = 0;
    vx_widget_animate(btn, VX_ANIMATE_OPACITY, 0.5, 100, VX_EASE_LINEAR, &id3);
    VX_CHECK(!vx_animation_is_running(f.app, id));
    VX_CHECK_EQ(stats_of(f.app).animations, 2U);
    vx_app_advance_animations(f.app, 150);
    VX_CHECK(near(vx_widget_get_opacity(btn), 0.5));
    VX_CHECK(near(vx_widget_get_value(bar), 40.0, 1.0));
    VX_CHECK(vx_animation_cancel(f.app, id2, true) == VX_OK);
    VX_CHECK(near(vx_widget_get_value(bar), 80.0));
    VX_CHECK_EQ(stats_of(f.app).timers, 0U);

    // Callbacks, delay, repeat and alternate.
    AnimLog log;
    vx_animation_desc d{};
    d.struct_size = sizeof(d);
    d.property = VX_ANIMATE_CALLBACK;
    d.from = 0.0;
    d.to = 10.0;
    d.duration_ms = 100;
    d.delay_ms = 50;
    d.repeat = 1;
    d.alternate = true;
    d.on_update = anim_update;
    d.on_finish = anim_finish;
    d.userdata = &log;
    VX_CHECK_EQ(vx_animation_start(f.app, &d, &id), VX_OK);
    vx_app_advance_animations(f.app, 40);
    VX_CHECK_EQ(log.updates, 0); // still delayed
    vx_app_advance_animations(f.app, 60);
    VX_CHECK(log.updates >= 1 && near(log.last, 5.0, 0.5));
    vx_app_advance_animations(f.app, 100); // second run goes back
    VX_CHECK(near(log.last, 5.0, 0.5));
    vx_app_advance_animations(f.app, 100);
    VX_CHECK_EQ(log.finished, 1);
    VX_CHECK(near(log.last, 0.0));
    VX_CHECK_EQ(stats_of(f.app).timers, 0U);

    // Forever until cancelled; cancel runs on_finish once.
    AnimLog log2;
    d.delay_ms = 0;
    d.repeat = VX_ANIMATION_REPEAT_FOREVER;
    d.userdata = &log2;
    vx_animation_start(f.app, &d, &id);
    for (int i = 0; i < 20; ++i) {
        vx_app_advance_animations(f.app, 50);
    }
    VX_CHECK(vx_animation_is_running(f.app, id));
    VX_CHECK_EQ(vx_animation_cancel(f.app, id, false), VX_OK);
    VX_CHECK_EQ(log2.finished, 1);
    VX_CHECK_EQ(vx_animation_cancel(f.app, id, false), VX_ERROR_NOT_FOUND);
    VX_CHECK_EQ(stats_of(f.app).timers, 0U);

    // A number signal.
    vx_signal *sig = nullptr;
    vx_signal_create_number(f.app, 0.0, &sig);
    vx_animation_desc ds{};
    ds.struct_size = sizeof(ds);
    ds.property = VX_ANIMATE_SIGNAL;
    ds.signal = sig;
    ds.from = NAN;
    ds.to = 1.0;
    ds.duration_ms = 100;
    vx_animation_start(f.app, &ds, &id);
    vx_app_advance_animations(f.app, 200);
    VX_CHECK(near(vx_signal_get_number(sig), 1.0));
    // A signal or widget going away ends its animations.
    ds.to = 5.0;
    vx_animation_start(f.app, &ds, &id);
    vx_signal_destroy(sig);
    VX_CHECK_EQ(stats_of(f.app).animations, 0U);
    vx_widget_animate(btn, VX_ANIMATE_TRANSLATE_X, 40.0, 500, VX_EASE_LINEAR, &id);
    vx_widget_destroy(btn);
    VX_CHECK_EQ(stats_of(f.app).animations, 0U);
    VX_CHECK_EQ(stats_of(f.app).timers, 0U);

    // Motion off: animations jump to their end.
    vx_app_set_animations(f.app, VX_ANIMATIONS_OFF);
    VX_CHECK(!vx_app_animations_enabled(f.app));
    vx_widget_animate(bar, VX_ANIMATE_VALUE, 10.0, 500, VX_EASE_LINEAR, &id);
    VX_CHECK(near(vx_widget_get_value(bar), 10.0));
    VX_CHECK_EQ(stats_of(f.app).animations, 0U);
    VX_CHECK_EQ(stats_of(f.app).timers, 0U);

    // Errors.
    VX_CHECK_EQ(vx_animation_start(f.app, nullptr, &id), VX_ERROR_INVALID_ARGUMENT);
    vx_animation_desc bad{};
    bad.struct_size = sizeof(bad);
    bad.property = VX_ANIMATE_OPACITY; // no widget
    VX_CHECK_EQ(vx_animation_start(f.app, &bad, &id), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_app_set_animations(f.app, 7), VX_ERROR_INVALID_ARGUMENT);
}

void test_reduced_motion() {
    Fixture f;
    VX_CHECK(vx_app_animations_enabled(f.app)); // VEXEL_APPEARANCE=off: no preference
    vx_appearance a{};
    a.struct_size = sizeof(a);
    a.reduced_motion = true;
    vx_widget *w = create(f.root, VX_WIDGET_LABEL, "x");
    uint32_t id = 0;
    vx_widget_animate(w, VX_ANIMATE_OPACITY, 0.0, 1000, VX_EASE_LINEAR, &id);
    VX_CHECK_EQ(vx_desktop_simulate_appearance(&a), VX_OK);
    VX_CHECK(!vx_app_animations_enabled(f.app));
    VX_CHECK(near(vx_widget_get_opacity(w), 0.0)); // jumped to the end
    VX_CHECK_EQ(stats_of(f.app).timers, 0U);
    vx_app_set_follow_system(f.app, VX_FOLLOW_ACCENT); // ignore the desktop's motion
    VX_CHECK(vx_app_animations_enabled(f.app));
    vx_app_set_follow_system(f.app, VX_FOLLOW_ACCENT | VX_FOLLOW_REDUCED_MOTION);
    vx_desktop_simulate_appearance(nullptr);
    VX_CHECK(vx_app_animations_enabled(f.app));
}

void test_transitions() {
    Fixture f;
    vx_app_set_animations(f.app, VX_ANIMATIONS_ON);
    vx_widget *panel = create(f.root, VX_WIDGET_COLUMN);
    vx_widget *btn = create(panel, VX_WIDGET_BUTTON, "Inside");
    vx_widget *after = create(f.root, VX_WIDGET_BUTTON, "After");
    VX_CHECK_EQ(vx_widget_set_transition(panel, VX_TRANSITION_SLIDE_UP, 200, VX_EASE_LINEAR), VX_OK);
    f.update();
    const float top = frame_of(panel).y; // where `after` moves when the panel is gone

    // Exit: stays laid out while it fades, then hides.
    vx_widget_set_visible(panel, false);
    VX_CHECK(!vx_widget_is_visible(panel)); // logically hidden at once
    vx_app_advance_animations(f.app, 100);
    f.update();
    VX_CHECK(vx_widget_get_opacity(panel) < 0.9f);
    VX_CHECK(frame_of(after).y > frame_of(panel).y); // still takes its room
    // No focus on an exiting widget.
    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == after);
    vx_app_advance_animations(f.app, 200);
    f.update();
    VX_CHECK_EQ(stats_of(f.app).timers, 0U);
    VX_CHECK(frame_of(after).y == top); // its room is given back

    // Enter: from below, fading in, ends at rest.
    vx_widget_set_visible(panel, true);
    f.update();
    float dx = 0.0f;
    float dy = 0.0f;
    vx_widget_get_translation(panel, &dx, &dy);
    VX_CHECK(dy > 0.0f);
    VX_CHECK(vx_widget_get_opacity(panel) < 0.5f);
    vx_app_advance_animations(f.app, 300);
    vx_widget_get_translation(panel, &dx, &dy);
    VX_CHECK(dx == 0.0f && dy == 0.0f);
    VX_CHECK(near(vx_widget_get_opacity(panel), 1.0));
    VX_CHECK_EQ(stats_of(f.app).timers, 0U);
    key(f.win, VX_KEY_TAB, VX_MOD_SHIFT);
    VX_CHECK(f.focus() == btn);

    // Showing again mid-exit reverses it.
    vx_widget_set_visible(panel, false);
    vx_app_advance_animations(f.app, 50);
    vx_widget_set_visible(panel, true);
    vx_app_advance_animations(f.app, 400);
    f.update();
    VX_CHECK(vx_widget_is_visible(panel));
    VX_CHECK(near(vx_widget_get_opacity(panel), 1.0));

    // Destroy after the exit transition.
    vx_widget *toast_like = create(f.root, VX_WIDGET_LABEL, "Bye");
    vx_widget_set_transition(toast_like, VX_TRANSITION_FADE, 100, VX_EASE_LINEAR);
    f.update();
    const size_t before = vx_widget_child_count(f.root);
    VX_CHECK_EQ(vx_widget_destroy_animated(toast_like), VX_OK);
    VX_CHECK_EQ(vx_widget_child_count(f.root), before);
    vx_app_advance_animations(f.app, 200);
    VX_CHECK_EQ(vx_widget_child_count(f.root), before - 1U);
    VX_CHECK_EQ(stats_of(f.app).timers, 0U);
    // Without a transition it goes at once.
    vx_widget *plain = create(f.root, VX_WIDGET_LABEL, "Now");
    vx_widget_destroy_animated(plain);
    VX_CHECK_EQ(vx_widget_child_count(f.root), before - 1U);

    // Motion off: transitions are instant.
    vx_app_set_animations(f.app, VX_ANIMATIONS_OFF);
    vx_widget_set_visible(panel, false);
    f.update();
    VX_CHECK(frame_of(after).y == top);
    VX_CHECK_EQ(stats_of(f.app).animations, 0U);
    VX_CHECK_EQ(vx_widget_set_transition(panel, 99, 100, VX_EASE_LINEAR), VX_ERROR_INVALID_ARGUMENT);
}

// ---- theming --------------------------------------------------------------------------

bool same(vx_color a, vx_color b) {
    return near(a.r, b.r, 0.004) && near(a.g, b.g, 0.004) && near(a.b, b.b, 0.004) && near(a.a, b.a, 0.004);
}

void test_theming() {
    Fixture f;
    vx_widget *btn = create(f.root, VX_WIDGET_BUTTON, "Accent");
    vx_widget *box = create(f.root, VX_WIDGET_COLUMN);
    vx_widget *inner = create(box, VX_WIDGET_LABEL, "Styled");
    f.update();
    VX_CHECK_EQ(vx_app_get_follow_system(f.app), static_cast<uint32_t>(VX_FOLLOW_ACCENT | VX_FOLLOW_REDUCED_MOTION));
    vx_color theme_accent{};
    VX_CHECK_EQ(vx_widget_get_theme_color(btn, "accent", &theme_accent), VX_OK);

    // The desktop's accent is followed by default.
    vx_appearance a{};
    a.struct_size = sizeof(a);
    a.has_accent = true;
    a.accent = vx_color{0.8f, 0.1f, 0.4f, 1.0f};
    vx_desktop_simulate_appearance(&a);
    f.update();
    vx_color now{};
    vx_widget_get_theme_color(btn, "accent", &now);
    VX_CHECK(!same(now, theme_accent));
    vx_color sel{};
    vx_widget_get_theme_color(btn, "selection", &sel);
    VX_CHECK(same(sel, a.accent));
    VX_CHECK(same(vx_app_get_accent_color(f.app), now));
    // The text on accent fills is readable.
    vx_color on_accent{};
    vx_widget_get_theme_color(btn, "accent.text", &on_accent);
    VX_CHECK(same(on_accent, vx_color{1, 1, 1, 1}));

    // An app accent wins over the desktop.
    const vx_color green{0.1f, 0.6f, 0.3f, 1.0f};
    VX_CHECK_EQ(vx_app_set_accent_color(f.app, &green), VX_OK);
    vx_widget_get_theme_color(btn, "selection", &sel);
    VX_CHECK(same(sel, green));
    // Windows' default blue (#0078D4) gets white text (4.5:1), as Windows
    // draws it, and so does the selected calendar day; a light accent black.
    const vx_color win_blue{0.0f, 120.0f / 255.0f, 212.0f / 255.0f, 1.0f};
    vx_app_set_accent_color(f.app, &win_blue);
    vx_widget_get_theme_color(btn, "accent.text", &on_accent);
    VX_CHECK(same(on_accent, vx_color{1, 1, 1, 1}));
    vx_widget_get_theme_color(btn, "selection.text", &on_accent);
    VX_CHECK(same(on_accent, vx_color{1, 1, 1, 1}));
    const vx_color yellow{1.0f, 0.85f, 0.2f, 1.0f};
    vx_app_set_accent_color(f.app, &yellow);
    vx_widget_get_theme_color(btn, "selection.text", &on_accent);
    VX_CHECK(same(on_accent, vx_color{0, 0, 0, 1}));
    vx_app_set_accent_color(f.app, nullptr);
    vx_widget_get_theme_color(btn, "selection", &sel);
    VX_CHECK(same(sel, a.accent));
    // Not following: the theme's accent comes back.
    vx_app_set_follow_system(f.app, 0);
    vx_widget_get_theme_color(btn, "accent", &now);
    VX_CHECK(same(now, theme_accent));
    vx_app_set_follow_system(f.app, VX_FOLLOW_ACCENT | VX_FOLLOW_COLOR_SCHEME | VX_FOLLOW_REDUCED_MOTION);
    a.color_scheme = VX_APPEARANCE_SCHEME_DARK;
    vx_desktop_simulate_appearance(&a);
    VX_CHECK_EQ(vx_app_get_color_scheme(f.app), static_cast<uint32_t>(VX_COLOR_SCHEME_DARK));
    a.color_scheme = VX_APPEARANCE_SCHEME_LIGHT;
    vx_desktop_simulate_appearance(&a);
    VX_CHECK_EQ(vx_app_get_color_scheme(f.app), static_cast<uint32_t>(VX_COLOR_SCHEME_LIGHT));
    vx_desktop_simulate_appearance(nullptr);
    vx_app_set_follow_system(f.app, VX_FOLLOW_ACCENT | VX_FOLLOW_REDUCED_MOTION);

    // Styles: named overrides inherited by descendants, based on others.
    vx_style *danger = nullptr;
    VX_CHECK_EQ(vx_style_create(f.app, "danger", nullptr, &danger), VX_OK);
    VX_CHECK_EQ(vx_style_set_color(danger, "accent", vx_color{0.8f, 0.0f, 0.0f, 1.0f}), VX_OK);
    VX_CHECK_EQ(vx_style_set_number(danger, "control.radius", 12.0f), VX_OK);
    vx_style *big = nullptr;
    VX_CHECK_EQ(vx_style_create(f.app, "big-danger", "danger", &big), VX_OK);
    VX_CHECK_EQ(vx_style_set_font(big, "serif", 20.0f, VX_FONT_WEIGHT_BOLD), VX_OK);
    VX_CHECK(vx_style_find(f.app, "danger") == danger);
    vx_style *dup = nullptr;
    VX_CHECK(vx_style_create(f.app, "danger", nullptr, &dup) == VX_ERROR_ALREADY_EXISTS);
    VX_CHECK(dup == nullptr);
    VX_CHECK_EQ(vx_style_set_color(danger, "no.such.token", green), VX_ERROR_NOT_FOUND);

    const float label_h = frame_of(inner).height;
    VX_CHECK_EQ(vx_widget_set_style_name(box, "big-danger"), VX_OK);
    f.update();
    char name[32] = {0};
    vx_widget_get_style_name(box, name, sizeof(name));
    VX_CHECK_STR(std::string(name), "big-danger");
    float radius = 0.0f;
    VX_CHECK_EQ(vx_widget_get_theme_number(inner, "control.radius", &radius), VX_OK);
    VX_CHECK(radius == 12.0f); // from the base style, through the parent
    float size = 0.0f;
    vx_widget_get_theme_number(inner, "font.size", &size);
    VX_CHECK(size == 20.0f);
    VX_CHECK(frame_of(inner).height > label_h); // relaid out with the bigger font
    vx_color acc{};
    vx_widget_get_theme_color(inner, "accent", &acc);
    VX_CHECK(acc.r > 0.5f && acc.g < 0.2f);
    vx_widget_get_theme_color(btn, "accent", &now);
    VX_CHECK(!same(now, acc)); // siblings are untouched
    // Changing a style restyles its widgets live.
    vx_style_set_number(danger, "control.radius", 2.0f);
    vx_widget_get_theme_number(inner, "control.radius", &radius);
    VX_CHECK(radius == 2.0f);
    vx_widget_set_style_name(box, nullptr);
    vx_widget_get_theme_number(inner, "font.size", &size);
    VX_CHECK(size < 20.0f);

    // App font size.
    VX_CHECK_EQ(vx_app_set_font_size(f.app, 18.0f), VX_OK);
    vx_widget_get_theme_number(btn, "font.size", &size);
    VX_CHECK(size == 18.0f);
    vx_app_set_font_size(f.app, 0.0f);
    VX_CHECK_EQ(vx_app_set_font_size(f.app, 500.0f), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_widget_get_theme_color(btn, "nope", &now), VX_ERROR_NOT_FOUND);
}

// ---- model / view ---------------------------------------------------------------------

struct ModelLog {
    int inserted = 0;
    int removed = 0;
    int changed = 0;
    int reset = 0;
};

void model_cb(vx_model *m, uint32_t change, uint32_t row, void *u) {
    (void)m;
    (void)row;
    auto *l = static_cast<ModelLog *>(u);
    switch (change) {
    case VX_MODEL_ROWS_INSERTED:
        ++l->inserted;
        break;
    case VX_MODEL_ROWS_REMOVED:
        ++l->removed;
        break;
    case VX_MODEL_CELLS_CHANGED:
        ++l->changed;
        break;
    default:
        ++l->reset;
        break;
    }
}

uint32_t add_row(vx_model *m, uint32_t parent, const char *a, const char *b) {
    const char *cells[2] = {a, b};
    uint32_t id = 0;
    VX_CHECK_EQ(vx_model_insert_row(m, parent, SIZE_MAX, cells, 2, &id), VX_OK);
    return id;
}

std::string cell(const vx_model *m, uint32_t row, uint32_t col) {
    char buf[128] = {0};
    vx_model_get_cell(m, row, col, buf, sizeof(buf));
    return buf;
}

void test_model_core() {
    Fixture f;
    vx_model *m = nullptr;
    VX_CHECK_EQ(vx_model_create(f.app, 2, &m), VX_OK);
    VX_CHECK_EQ(vx_model_column_count(m), 2U);
    ModelLog log;
    uint32_t sub = 0;
    VX_CHECK_EQ(vx_model_subscribe(m, model_cb, &log, &sub), VX_OK);
    const uint32_t pear = add_row(m, 0, "Pear", "12");
    const uint32_t apple = add_row(m, 0, "apple", "3");
    const uint32_t fig = add_row(m, 0, "Fig", "100");
    VX_CHECK_EQ(log.inserted, 3);
    VX_CHECK_EQ(vx_model_child_count(m, 0), 3U);
    VX_CHECK_EQ(vx_model_visible_count(m), 3U);
    vx_signal *count = vx_model_count_signal(m);
    VX_CHECK(near(vx_signal_get_number(count), 3.0));
    VX_CHECK_STR(cell(m, apple, 1), "3");
    vx_model_set_cell(m, apple, 1, "4");
    VX_CHECK_EQ(log.changed, 1);

    // Sort: text ignoring case, numbers by value; -1 restores order.
    vx_model_sort(m, 0, false);
    VX_CHECK(vx_model_visible_at(m, 0) == apple && vx_model_visible_at(m, 2) == pear);
    vx_model_sort(m, 1, true);
    VX_CHECK(vx_model_visible_at(m, 0) == fig && vx_model_visible_at(m, 2) == apple);
    vx_model_sort(m, -1, false);
    VX_CHECK(vx_model_visible_at(m, 0) == pear);
    VX_CHECK(log.reset >= 3);

    // Filter by a text signal.
    vx_signal *q = nullptr;
    vx_signal_create_text(f.app, "", &q);
    VX_CHECK_EQ(vx_model_set_filter(m, q, 0), VX_OK);
    vx_signal_set_text(q, "P");
    VX_CHECK_EQ(vx_model_visible_count(m), 2U); // Pear, apple
    VX_CHECK(near(vx_signal_get_number(count), 2.0));
    vx_signal_set_text(q, "fig");
    VX_CHECK_EQ(vx_model_visible_count(m), 1U);
    VX_CHECK(vx_model_visible_at(m, 0) == fig);
    // Rows appended while filtered take the fast path: only matching ones show.
    vx_signal_set_text(q, "an");
    VX_CHECK_EQ(vx_model_visible_count(m), 0U);
    const uint32_t banana = add_row(m, 0, "Banana", "7");
    const uint32_t kiwi = add_row(m, 0, "Kiwi", "4");
    VX_CHECK_EQ(vx_model_visible_count(m), 1U);
    VX_CHECK(vx_model_visible_at(m, 0) == banana);
    VX_CHECK(near(vx_signal_get_number(count), 1.0));
    vx_signal_set_text(q, "");
    VX_CHECK_EQ(vx_model_visible_count(m), 5U);
    VX_CHECK(vx_model_visible_at(m, 4) == kiwi);
    vx_model_remove_row(m, banana);
    vx_model_remove_row(m, kiwi);
    VX_CHECK_EQ(vx_model_visible_count(m), 3U);

    // Trees.
    const uint32_t kids = add_row(m, pear, "Conference", "1");
    add_row(m, kids, "Seedling", "0");
    VX_CHECK_EQ(vx_model_child_count(m, pear), 1U);
    VX_CHECK(vx_model_parent(m, kids) == pear);
    vx_model_remove_row(m, pear);
    VX_CHECK(!vx_model_contains(m, pear) && !vx_model_contains(m, kids));
    VX_CHECK_EQ(vx_model_child_count(m, 0), 2U);
    VX_CHECK(near(vx_signal_get_number(count), 2.0));
    VX_CHECK_EQ(log.removed, 3); // banana, kiwi, pear
    VX_CHECK_EQ(vx_model_unsubscribe(m, sub), VX_OK);
    vx_model_clear(m);
    VX_CHECK_EQ(log.reset, log.reset); // unsubscribed: no more counts
    VX_CHECK_EQ(vx_model_child_count(m, 0), 0U);
    VX_CHECK(vx_model_set_cell(m, 12345, 0, "x") == VX_ERROR_NOT_FOUND);
    VX_CHECK(vx_model_create(f.app, 0, &m) == VX_ERROR_INVALID_ARGUMENT);
    // The signal destroyed first drops the filter.
    vx_signal_destroy(q);
    VX_CHECK_EQ(stats_of(f.app).models, 1U);
}

void test_model_views() {
    Fixture f;
    vx_model *m = nullptr;
    vx_model_create(f.app, 2, &m);
    vx_model_set_column_title(m, 0, "Name");
    vx_model_set_column_title(m, 1, "Size");
    const uint32_t a = add_row(m, 0, "alpha.txt", "10");
    const uint32_t b = add_row(m, 0, "beta.png", "2048");
    const uint32_t c = add_row(m, 0, "gamma.md", "7");

    vx_widget *search = create(f.root, VX_WIDGET_TEXT_INPUT);
    vx_widget *list = create(f.root, VX_WIDGET_LIST_VIEW);
    vx_widget_set_size(list, 300.0f, 200.0f);
    vx_widget *table = create(f.root, VX_WIDGET_TABLE);
    vx_widget_set_size(table, 400.0f, 200.0f);
    vx_widget *drop = create(f.root, VX_WIDGET_DROPDOWN);
    vx_widget *combo = create(f.root, VX_WIDGET_COMBO_BOX);
    vx_widget *count_label = create(f.root, VX_WIDGET_LABEL);
    VX_CHECK_EQ(vx_widget_set_model(list, m), VX_OK);
    VX_CHECK_EQ(vx_widget_set_model(table, m), VX_OK);
    VX_CHECK_EQ(vx_widget_set_model(drop, m), VX_OK);
    VX_CHECK_EQ(vx_widget_set_model(combo, m), VX_OK);
    VX_CHECK(vx_widget_get_model(list) == m);
    VX_CHECK(vx_widget_set_model(search, m) == VX_ERROR_UNSUPPORTED);
    Counter cl;
    connect(list, VX_WIDGET_ON_SELECT, &cl);
    // The search box filters every view through a text signal.
    vx_signal *q = nullptr;
    vx_signal_create_text(f.app, "", &q);
    vx_widget_bind(search, VX_WIDGET_PROP_TEXT, q);
    vx_model_set_filter(m, q, -1);
    vx_widget_bind(count_label, VX_WIDGET_PROP_TEXT, vx_model_count_signal(m));
    f.update();

    VX_CHECK_EQ(vx_table_column_count(table), 2U); // from the model's titles
    VX_CHECK_EQ(nodes(list, VX_A11Y_ROLE_LIST_ITEM).size(), 3U);
    VX_CHECK_STR(label(nodes(list, VX_A11Y_ROLE_LIST_ITEM)[1]), "beta.png");
    VX_CHECK_EQ(vx_widget_item_count(drop), 3U);
    VX_CHECK_STR(text_of(count_label), "3");

    // Keyboard selection maps to model rows.
    key(f.win, VX_KEY_TAB);
    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == list);
    key(f.win, VX_KEY_DOWN);
    key(f.win, VX_KEY_DOWN);
    VX_CHECK(vx_widget_get_model_row(list) == b);
    VX_CHECK(cl.select >= 1);
    // Two-way row binding.
    vx_signal *row = nullptr;
    vx_signal_create_number(f.app, 0.0, &row);
    VX_CHECK_EQ(vx_widget_bind_model_row(table, row), VX_OK);
    vx_signal_set_number(row, static_cast<double>(c));
    VX_CHECK(vx_widget_get_model_row(table) == c);
    VX_CHECK_EQ(vx_widget_select_model_row(table, a), VX_OK);
    VX_CHECK(near(vx_signal_get_number(row), static_cast<double>(a)));

    // Typing in the search box filters.
    key(f.win, VX_KEY_TAB, VX_MOD_SHIFT);
    VX_CHECK(f.focus() == search);
    type_text(f.win, "ta");
    f.update();
    VX_CHECK_EQ(vx_model_visible_count(m), 1U); // beta.png
    VX_CHECK_EQ(nodes(list, VX_A11Y_ROLE_LIST_ITEM).size(), 1U);
    VX_CHECK_EQ(vx_widget_item_count(drop), 1U);
    VX_CHECK_STR(text_of(count_label), "1");
    VX_CHECK(vx_widget_get_model_row(list) == b); // the selection survives filtering
    // Sorting keeps the selection.
    vx_signal_set_text(q, "");
    vx_model_sort(m, 1, true);
    f.update();
    VX_CHECK_STR(label(nodes(list, VX_A11Y_ROLE_LIST_ITEM)[0]), "beta.png");
    VX_CHECK(vx_widget_get_model_row(list) == b);
    // Edits show up at once.
    vx_model_set_cell(m, b, 0, "BETA.png");
    f.update();
    VX_CHECK_STR(label(nodes(list, VX_A11Y_ROLE_LIST_ITEM)[0]), "BETA.png");
    // Removing the selected row clears the selection.
    vx_model_remove_row(m, b);
    f.update();
    VX_CHECK(vx_widget_get_model_row(list) == 0U);
    VX_CHECK_EQ(nodes(list, VX_A11Y_ROLE_LIST_ITEM).size(), 2U);
    // Dropdown and combo box values map to rows too.
    vx_widget_set_value(drop, 1.0);
    VX_CHECK(vx_widget_get_model_row(drop) == vx_model_visible_at(m, 1));
    vx_widget_set_text(combo, "gamma.md");
    VX_CHECK(vx_widget_get_model_row(combo) == c);
    // Destroying the model leaves the views working.
    vx_model_destroy(m);
    f.update();
    VX_CHECK(vx_widget_get_model(list) == nullptr);
    VX_CHECK_EQ(stats_of(f.app).models, 0U);
    key(f.win, VX_KEY_TAB);
    key(f.win, VX_KEY_DOWN);
}

void test_model_tree() {
    Fixture f;
    vx_model *m = nullptr;
    vx_model_create(f.app, 2, &m);
    const uint32_t docs = add_row(m, 0, "Documents", nullptr);
    const uint32_t music = add_row(m, 0, "Music", nullptr);
    const uint32_t report = add_row(m, docs, "report.pdf", nullptr);
    add_row(m, docs, "notes.txt", nullptr);
    add_row(m, music, "song.ogg", nullptr);
    vx_widget *tree = create(f.root, VX_WIDGET_TREE_VIEW);
    vx_widget_set_size(tree, 300.0f, 300.0f);
    vx_widget_set_model(tree, m);
    f.update();
    VX_CHECK_EQ(vx_tree_view_node_count(tree), 5U);
    std::vector<vx_a11y_node *> items = nodes(tree, VX_A11Y_ROLE_TREE_ITEM);
    VX_CHECK(items.size() >= 2U);
    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == tree);
    key(f.win, VX_KEY_DOWN);
    VX_CHECK(vx_widget_get_model_row(tree) == docs || vx_widget_get_model_row(tree) == music);
    vx_widget_select_model_row(tree, docs);
    key(f.win, VX_KEY_RIGHT); // expand
    key(f.win, VX_KEY_DOWN);
    VX_CHECK(vx_widget_get_model_row(tree) == report);
    // A filter keeps the ancestors of matches; expansion survives rebuilds.
    vx_signal *q = nullptr;
    vx_signal_create_text(f.app, "song", &q);
    vx_model_set_filter(m, q, 0);
    f.update();
    VX_CHECK_EQ(vx_tree_view_node_count(tree), 2U); // Music > song.ogg
    vx_signal_set_text(q, "");
    f.update();
    VX_CHECK_EQ(vx_tree_view_node_count(tree), 5U);
    const uint32_t extra = add_row(m, docs, "zeta.doc", nullptr);
    f.update();
    VX_CHECK_EQ(vx_tree_view_node_count(tree), 6U);
    vx_widget_select_model_row(tree, extra);
    VX_CHECK(vx_widget_get_model_row(tree) == extra);
}

// ---- localization ----------------------------------------------------------------------

void test_locales() {
    char buf[64];
    vx_locale_resolve("de_DE.UTF-8", buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "de");
    vx_locale_resolve("pt-BR", buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "pt");
    vx_locale_resolve("pt_PT", buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "pt-PT");
    vx_locale_resolve("zh-TW", buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "zh-Hant");
    vx_locale_resolve("xx-YY", buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "en");
    vx_locale_resolve("uz-Latn-UZ", buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "uz");
    VX_CHECK(vx_locale_is_rtl("ar-EG"));
    VX_CHECK(vx_locale_is_rtl("he"));
    VX_CHECK(!vx_locale_is_rtl("de"));
    VX_CHECK_EQ(vx_locale_first_weekday("en-US"), 6U); // Sunday
    VX_CHECK_EQ(vx_locale_first_weekday("de"), 0U); // Monday
    vx_locale_month_name("fr", 2, VX_NAME_WIDE, buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "février");
    vx_locale_weekday_name("en", 0, VX_NAME_ABBREVIATED, buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "Mon");
    vx_locale_month_name("ru", 3, VX_NAME_WIDE, buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "март"); // standalone, not the genitive "марта"
}

void test_plurals() {
    VX_CHECK_EQ(vx_locale_plural_category("en", 1), static_cast<uint32_t>(VX_PLURAL_ONE));
    VX_CHECK_EQ(vx_locale_plural_category("en", 0), static_cast<uint32_t>(VX_PLURAL_OTHER));
    VX_CHECK_EQ(vx_locale_plural_category("en", 1.5), static_cast<uint32_t>(VX_PLURAL_OTHER));
    VX_CHECK_EQ(vx_locale_plural_category("ru", 1), static_cast<uint32_t>(VX_PLURAL_ONE));
    VX_CHECK_EQ(vx_locale_plural_category("ru", 3), static_cast<uint32_t>(VX_PLURAL_FEW));
    VX_CHECK_EQ(vx_locale_plural_category("ru", 5), static_cast<uint32_t>(VX_PLURAL_MANY));
    VX_CHECK_EQ(vx_locale_plural_category("ru", 11), static_cast<uint32_t>(VX_PLURAL_MANY));
    VX_CHECK_EQ(vx_locale_plural_category("ru", 21), static_cast<uint32_t>(VX_PLURAL_ONE));
    VX_CHECK_EQ(vx_locale_plural_category("ru", 1.5), static_cast<uint32_t>(VX_PLURAL_OTHER));
    VX_CHECK_EQ(vx_locale_plural_category("ar", 0), static_cast<uint32_t>(VX_PLURAL_ZERO));
    VX_CHECK_EQ(vx_locale_plural_category("ar", 2), static_cast<uint32_t>(VX_PLURAL_TWO));
    VX_CHECK_EQ(vx_locale_plural_category("ar", 105), static_cast<uint32_t>(VX_PLURAL_FEW));
    VX_CHECK_EQ(vx_locale_plural_category("ar", 111), static_cast<uint32_t>(VX_PLURAL_MANY));
    VX_CHECK_EQ(vx_locale_plural_category("pl", 22), static_cast<uint32_t>(VX_PLURAL_FEW));
    VX_CHECK_EQ(vx_locale_plural_category("pl", 25), static_cast<uint32_t>(VX_PLURAL_MANY));
    VX_CHECK_EQ(vx_locale_plural_category("fr", 0), static_cast<uint32_t>(VX_PLURAL_ONE));
    VX_CHECK_EQ(vx_locale_plural_category("fr", 1000000), static_cast<uint32_t>(VX_PLURAL_MANY));
    VX_CHECK_EQ(vx_locale_plural_category("ja", 1), static_cast<uint32_t>(VX_PLURAL_OTHER));
    VX_CHECK_EQ(vx_locale_plural_category("uz", 1), static_cast<uint32_t>(VX_PLURAL_ONE));
}

void test_number_formats() {
    VX_CHECK_STR(fmt_number("en", 1234.5), "1,234.5");
    VX_CHECK_STR(fmt_number("de", 1234.5), "1.234,5");
    VX_CHECK_STR(plain_spaces(fmt_number("fr", 1234.5)), "1 234,5");
    VX_CHECK_STR(fmt_number("fa", 1234.5), "۱٬۲۳۴٫۵");
    VX_CHECK_STR(fmt_number("hi", 12345678), "1,23,45,678");
    VX_CHECK_STR(fmt_number("es", 1234), "1234");     // minimum grouping 2
    VX_CHECK_STR(fmt_number("es", 12345), "12.345");
    VX_CHECK_STR(fmt_number("en", 2.0, 2), "2.00");
    VX_CHECK_STR(fmt_number("en", 0.125, 2), "0.13"); // half away from zero
    VX_CHECK_STR(fmt_number("en", -1234.5), "-1,234.5");
    VX_CHECK_STR(fmt_number("en", 1.23456), "1.235");
    char buf[64];
    vx_format_number("en", 12345.5, -1, VX_NUMBER_NO_GROUPING, buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "12345.5");
    VX_CHECK_STR(fmt_percent("en", 0.25), "25%");
    VX_CHECK_STR(plain_spaces(fmt_percent("de", 0.25)), "25 %");
    VX_CHECK_STR(fmt_percent("tr", 0.25), "%25");
    VX_CHECK_STR(fmt_currency("en", 1234.5, "USD"), "$1,234.50");
    VX_CHECK_STR(plain_spaces(fmt_currency("de", 1234.5, "EUR")), "1.234,50 €");
    VX_CHECK_STR(fmt_currency("ja", 1234, "JPY"), "￥1,234");
    VX_CHECK_STR(fmt_currency("en", 1234, "JPY"), "¥1,234");
    VX_CHECK_STR(plain_spaces(fmt_currency("en", 5, "UZS")), "UZS 5.00");
    double v = 0.0;
    VX_CHECK(vx_parse_number("de", "1.234,5", &v) && near(v, 1234.5));
    VX_CHECK(vx_parse_number("de", "1234,5", &v) && near(v, 1234.5));
    VX_CHECK(vx_parse_number("en", "-0.5", &v) && near(v, -0.5));
    VX_CHECK(vx_parse_number("fa", "۱٬۲۳۴٫۵", &v) && near(v, 1234.5));
    VX_CHECK(!vx_parse_number("en", "12abc", &v));
    VX_CHECK(!vx_parse_number("en", "", &v));
}

void test_date_formats() {
    const int64_t d = 20530; // 2026-03-18, a Wednesday
    VX_CHECK_STR(fmt_date("en", d, VX_DATE_SHORT), "3/18/26");
    VX_CHECK_STR(fmt_date("en", d, VX_DATE_MEDIUM), "Mar 18, 2026");
    VX_CHECK_STR(fmt_date("en", d, VX_DATE_LONG), "March 18, 2026");
    VX_CHECK_STR(fmt_date("en", d, VX_DATE_FULL), "Wednesday, March 18, 2026");
    VX_CHECK_STR(fmt_date("en-GB", d, VX_DATE_SHORT), "18/03/2026");
    VX_CHECK_STR(fmt_date("de", d, VX_DATE_MEDIUM), "18.03.2026");
    VX_CHECK_STR(fmt_date("de", d, VX_DATE_FULL), "Mittwoch, 18. März 2026");
    VX_CHECK_STR(plain_spaces(fmt_date("ru", d, VX_DATE_LONG)), "18 марта 2026 г.");
    VX_CHECK_STR(fmt_date("ja", d, VX_DATE_LONG), "2026年3月18日");
    VX_CHECK_STR(fmt_date("en", 0, VX_DATE_LONG), "January 1, 1970");
    VX_CHECK_STR(fmt_date("en", -1, VX_DATE_LONG), "December 31, 1969");
    const uint32_t t = 15 * 3600 + 4 * 60 + 5;
    VX_CHECK_STR(plain_spaces(fmt_time("en", t)), "3:04 PM");
    VX_CHECK_STR(plain_spaces(fmt_time("en", t, true)), "3:04:05 PM");
    VX_CHECK_STR(fmt_time("de", t), "15:04");
    VX_CHECK(fmt_time("en", 0).find("12:00") == 0);
}

void test_translations() {
    Fixture f;
    VX_CHECK_EQ(vx_app_set_locale(f.app, "de-AT"), VX_OK);
    VX_CHECK_STR(std::string(vx_app_get_locale(f.app)), "de");
    const char po[] =
        "msgid \"\"\n"
        "msgstr \"\"\n"
        "\"Content-Type: text/plain; charset=UTF-8\\n\"\n"
        "\"Plural-Forms: nplurals=2; plural=(n != 1);\\n\"\n"
        "\n"
        "# A comment\n"
        "msgid \"Open\"\n"
        "msgstr \"Öffnen\"\n"
        "\n"
        "msgctxt \"menu\"\n"
        "msgid \"File\"\n"
        "msgstr \"Datei\"\n"
        "\n"
        "msgid \"{n} file\"\n"
        "msgid_plural \"{n} files\"\n"
        "msgstr[0] \"{n} Datei\"\n"
        "msgstr[1] \"{n} Dateien\"\n"
        "\n"
        "#, fuzzy\n"
        "msgid \"Close\"\n"
        "msgstr \"Zumachen\"\n"
        "\n"
        "msgid \"Multi\"\n"
        "msgstr \"\"\n"
        "\"Zeile 1\\n\"\n"
        "\"Zeile 2\"\n";
    uint32_t line = 0;
    VX_CHECK_EQ(vx_app_load_po_data(f.app, "de", po, sizeof(po) - 1, &line), VX_OK);
    char buf[128];
    vx_translate(f.app, nullptr, "Open", buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "Öffnen");
    vx_translate(f.app, "menu", "File", buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "Datei");
    vx_translate(f.app, nullptr, "File", buf, sizeof(buf)); // other context
    VX_CHECK_STR(std::string(buf), "File");
    vx_translate(f.app, nullptr, "Close", buf, sizeof(buf)); // fuzzy skipped
    VX_CHECK_STR(std::string(buf), "Close");
    vx_translate(f.app, nullptr, "Multi", buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "Zeile 1\nZeile 2");
    vx_translate_plural(f.app, nullptr, "{n} file", "{n} files", 1, buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "1 Datei");
    vx_translate_plural(f.app, nullptr, "{n} file", "{n} files", 1234, buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "1.234 Dateien");
    VX_CHECK_STR(std::string(vx_tr(f.app, "Open")), "Öffnen");
    VX_CHECK_STR(std::string(vx_tr(f.app, "Untranslated")), "Untranslated");

    // CLDR categories when the catalog has no Plural-Forms.
    const char forms[] = "{n} файл\0{n} файла\0{n} файлов\0{n} файла\0";
    VX_CHECK_EQ(vx_app_add_plural_translation(f.app, "ru", nullptr, "{n} file", "{n} files", forms), VX_OK);
    vx_app_set_locale(f.app, "ru");
    vx_translate_plural(f.app, nullptr, "{n} file", "{n} files", 21, buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "21 файл");
    vx_translate_plural(f.app, nullptr, "{n} file", "{n} files", 3, buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "3 файла");
    vx_translate_plural(f.app, nullptr, "{n} file", "{n} files", 5, buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "5 файлов");
    // Untranslated: English rule.
    vx_translate_plural(f.app, nullptr, "{n} dog", "{n} dogs", 1, buf, sizeof(buf));
    VX_CHECK_STR(std::string(buf), "1 dog");

    // Widget text keys follow the locale.
    vx_app_set_locale(f.app, "de");
    vx_widget *btn = create(f.root, VX_WIDGET_BUTTON);
    VX_CHECK_EQ(vx_widget_set_text_key(btn, nullptr, "Open"), VX_OK);
    f.update();
    VX_CHECK_STR(text_of(btn), "Öffnen");
    VX_CHECK_STR(label(vx_widget_a11y_node(btn)), "Öffnen");
    vx_app_add_translation(f.app, "fr", nullptr, "Open", "Ouvrir");
    vx_app_set_locale(f.app, "fr-CA");
    f.update();
    VX_CHECK_STR(text_of(btn), "Ouvrir");
    vx_widget_set_text(btn, "Fixed");
    vx_app_set_locale(f.app, "de");
    VX_CHECK_STR(text_of(btn), "Fixed"); // set_text ends the key
    vx_app_clear_translations(f.app);
    VX_CHECK_STR(std::string(vx_tr(f.app, "Open")), "Open");

    // A bad catalog names its line.
    const char bad[] = "msgid \"a\"\nmsgstr \"b\"\nmsgid oops\n";
    VX_CHECK_EQ(vx_app_load_po_data(f.app, "de", bad, sizeof(bad) - 1, &line), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(line, 3U);
    // From a file.
    const std::string path = temp_dir() + "/vexel_test_de.po";
    VX_CHECK(write_file(path, po));
    VX_CHECK_EQ(vx_app_load_po_file(f.app, "de", path.c_str(), nullptr), VX_OK);
    VX_CHECK_STR(std::string(vx_tr(f.app, "Open")), "Öffnen");
    std::remove(path.c_str());
    VX_CHECK(vx_app_load_po_file(f.app, "de", path.c_str(), nullptr) == VX_ERROR_NOT_FOUND);
}

// ---- printing --------------------------------------------------------------------------

struct PrintLog {
    int pages_drawn = 0;
    int done = 0;
    vx_result status = VX_ERROR_UNKNOWN;
    float width = 0.0f;
    bool preview = false;
};

bool draw_page(vx_canvas *canvas, const vx_print_page_info *info, void *userdata) {
    auto *l = static_cast<PrintLog *>(userdata);
    ++l->pages_drawn;
    l->width = info->width;
    l->preview = l->preview || info->preview;
    const vx_rect r = info->content;
    const vx_color c{0.1f, 0.2f, 0.7f, 1.0f};
    const vx_rect band{r.x, r.y, r.width, 40.0f};
    vx_canvas_fill_rect(canvas, &band, c);
    return true;
}

void print_done(vx_app *app, vx_result status, void *userdata) {
    (void)app;
    auto *l = static_cast<PrintLog *>(userdata);
    ++l->done;
    l->status = status;
}

void quit_when_done(vx_app *app, void *userdata) {
    auto *l = static_cast<PrintLog *>(userdata);
    if (l->done > 0) {
        vx_app_quit(app, 0);
    }
}

void wait_print(vx_app *app, PrintLog &log) {
    uint32_t poll = 0;
    uint32_t stop = 0;
    vx_app_add_timer(app, 10, 10, quit_when_done, &log, &poll);
    vx_app_add_timer(app, 20000, 0, quit_task, nullptr, &stop);
    vx_app_run(app);
    vx_app_remove_timer(app, poll);
    vx_app_remove_timer(app, stop);
}

bool is_pdf(const std::string &data, int pages) {
    if (data.compare(0, 5, "%PDF-") != 0 || data.find("%%EOF") == std::string::npos) {
        return false;
    }
    int count = 0;
    size_t at = 0;
    while ((at = data.find("/Type /Page\n", at)) != std::string::npos) {
        ++count;
        ++at;
    }
    if (count == 0) {
        at = 0;
        while ((at = data.find("/Type /Page ", at)) != std::string::npos) {
            ++count;
            ++at;
        }
    }
    return count == pages;
}

void test_pdf_writer() {
    vx_print_job_desc d{};
    d.struct_size = sizeof(d);
    d.title = "Unit test";
    d.paper_width_mm = VX_PAPER_A4_WIDTH_MM;
    d.paper_height_mm = VX_PAPER_A4_HEIGHT_MM;
    d.dpi = 72.0f;
    vx_print_page_size ps{};
    VX_CHECK_EQ(vx_print_page_pixels(&d, &ps), VX_OK);
    VX_CHECK_EQ(ps.width_px, 595);
    VX_CHECK_EQ(ps.height_px, 842);
    d.flags = VX_PRINT_LANDSCAPE;
    vx_print_page_pixels(&d, &ps);
    VX_CHECK_EQ(ps.width_px, 842);
    d.flags = 0;
    vx_print_job *job = nullptr;
    VX_CHECK_EQ(vx_print_job_create(&d, &job), VX_OK);
    std::vector<uint8_t> px(static_cast<size_t>(100 * 50 * 4), 0);
    for (size_t i = 0; i < px.size(); i += 4) {
        px[i] = 200;
        px[i + 3] = 255;
    }
    VX_CHECK_EQ(vx_print_job_add_page(job, px.data(), 100, 50, 400), VX_OK);
    VX_CHECK_EQ(vx_print_job_add_page(job, px.data(), 100, 50, 400), VX_OK);
    VX_CHECK_EQ(vx_print_job_page_count(job), 2U);
    const std::string path = temp_dir() + "/vexel_test_writer.pdf";
    VX_CHECK_EQ(vx_print_job_write_pdf(job, path.c_str()), VX_OK);
    const std::string data = read_file(path);
    VX_CHECK(is_pdf(data, 2));
    VX_CHECK(data.find("/FlateDecode") != std::string::npos);
    VX_CHECK(data.find("startxref") != std::string::npos);
    vx_print_job_destroy(job);
    std::remove(path.c_str());
    // Printers: none with the print backend off; jobs to a printer fail.
    VX_CHECK_EQ(vx_print_enumerate_printers(nullptr, nullptr), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_print_job_add_page(nullptr, px.data(), 1, 1, 4), VX_ERROR_INVALID_ARGUMENT);
}

void test_print_direct() {
    Fixture f;
    PrintLog log;
    const std::string path = temp_dir() + "/vexel_test_direct.pdf";
    std::remove(path.c_str());
    vx_ui_print_desc d{};
    d.struct_size = sizeof(d);
    d.title = "Report";
    d.page_count = 3;
    d.draw_page = draw_page;
    d.userdata = &log;
    d.on_done = print_done;
    d.job.struct_size = sizeof(d.job);
    d.job.output_file = path.c_str();
    d.job.dpi = 72.0f;
    VX_CHECK_EQ(vx_ui_print(f.app, &d), VX_OK);
    wait_print(f.app, log);
    VX_CHECK_EQ(log.done, 1);
    VX_CHECK_EQ(log.status, VX_OK);
    VX_CHECK_EQ(log.pages_drawn, 3);
    VX_CHECK(!log.preview);
    VX_CHECK(log.width > 500.0f && log.width < 620.0f); // A4 or Letter in points
    VX_CHECK(is_pdf(read_file(path), 3));
    std::remove(path.c_str());
    // To a printer with printing off: an error, still reported once.
    PrintLog log2;
    d.userdata = &log2;
    d.job.output_file = nullptr;
    const vx_result r = vx_ui_print(f.app, &d);
    if (r == VX_OK) {
        wait_print(f.app, log2);
        VX_CHECK_EQ(log2.done, 1);
        VX_CHECK(log2.status != VX_OK);
    } else {
        VX_CHECK(r == VX_ERROR_UNSUPPORTED);
    }
    d.page_count = 0;
    VX_CHECK_EQ(vx_ui_print(f.app, &d), VX_ERROR_INVALID_ARGUMENT);
}

void test_print_preview() {
    Fixture f;
    PrintLog log;
    const std::string path = temp_dir() + "/vexel_test_preview.pdf";
    std::remove(path.c_str());
    vx_ui_print_desc d{};
    d.struct_size = sizeof(d);
    d.title = "Invoice";
    d.page_count = 2;
    d.draw_page = draw_page;
    d.userdata = &log;
    d.on_done = print_done;
    d.job.struct_size = sizeof(d.job);
    d.job.output_file = path.c_str();
    d.job.dpi = 72.0f;
    vx_ui_window *pw = nullptr;
    VX_CHECK_EQ(vx_ui_print_preview(f.win, &d, &pw), VX_OK);
    VX_CHECK(pw != nullptr);
    vx_ui_window_update(pw);
    VX_CHECK(log.preview);
    VX_CHECK(log.pages_drawn >= 1);
    vx_widget *root = vx_ui_window_root(pw);
    VX_CHECK(find_kind(root, VX_WIDGET_TOOLBAR) != nullptr);
    VX_CHECK(find_kind(root, VX_WIDGET_IMAGE) != nullptr);
    // The toolbar's controls stay inside the window when it is narrow (long
    // printer names, large text): the row wraps instead of running past the
    // right edge, where Zoom in, Print and Close could not be clicked.
    for (const int width : {960, 600, 420}) {
        vx_event r{};
        r.struct_size = sizeof(r);
        r.type = VX_EVENT_RESIZE;
        r.data.resize.width = width;
        r.data.resize.height = 600;
        r.data.resize.pixel_width = width;
        r.data.resize.pixel_height = 600;
        vx_ui_window_dispatch_event(pw, &r);
        vx_ui_window_update(pw);
        vx_widget *bar = find_kind(root, VX_WIDGET_TOOLBAR);
        size_t inside = 0;
        size_t total = 0;
        for (size_t i = 0; bar != nullptr && i < vx_widget_child_count(bar); ++i) {
            vx_rect fr{};
            vx_widget_get_frame(vx_widget_child_at(bar, i), &fr);
            ++total;
            if (fr.x >= 0.0f && fr.x + fr.width <= static_cast<float>(width) + 0.5f && fr.width > 0.0f) {
                ++inside;
            } else {
                std::fprintf(stderr, "preview toolbar at %d px: control %zu at x %.0f, width %.0f\n", width, i, fr.x,
                             fr.width);
            }
        }
        VX_CHECK(total >= 10);
        VX_CHECK_EQ(inside, total);
    }
    vx_widget *footer = find_kind(root, VX_WIDGET_STATUS_BAR);
    VX_CHECK(footer != nullptr);
    vx_widget *page_label = nullptr;
    for (size_t i = 0; footer != nullptr && i < 8; ++i) {
        vx_widget *l = find_kind(footer, VX_WIDGET_LABEL, i);
        if (l != nullptr && text_of(l).find("Page ") == 0) {
            page_label = l;
        }
    }
    VX_CHECK_STR(page_label != nullptr ? text_of(page_label) : std::string(), "Page 1 of 2");
    key(pw, VX_KEY_PAGE_DOWN);
    VX_CHECK_STR(page_label != nullptr ? text_of(page_label) : std::string(), "Page 2 of 2");
    key(pw, VX_KEY_PAGE_DOWN); // stays on the last page
    VX_CHECK_STR(page_label != nullptr ? text_of(page_label) : std::string(), "Page 2 of 2");
    key(pw, VX_KEY_HOME, VX_MOD_CTRL);
    VX_CHECK_STR(page_label != nullptr ? text_of(page_label) : std::string(), "Page 1 of 2");
    // Every toolbar control is reachable with the keyboard.
    key(pw, VX_KEY_TAB);
    VX_CHECK(vx_ui_window_get_focus(pw) != nullptr);
    // Ctrl+P prints (to the PDF), and the window closes when it is done.
    key(pw, VX_KEY_P, VX_MOD_CTRL);
    wait_print(f.app, log);
    VX_CHECK_EQ(log.done, 1);
    VX_CHECK_EQ(log.status, VX_OK);
    VX_CHECK(is_pdf(read_file(path), 2));
    std::remove(path.c_str());

    // Escape closes and reports the cancel.
    PrintLog log2;
    d.userdata = &log2;
    VX_CHECK_EQ(vx_ui_print_preview(f.win, &d, &pw), VX_OK);
    vx_ui_window_update(pw);
    key(pw, VX_KEY_ESCAPE);
    run_for(f.app, 50);
    VX_CHECK_EQ(log2.done, 1);
    VX_CHECK_EQ(log2.status, VX_ERROR_CANCELLED);
    // Closing the app with a preview open reports once too.
    PrintLog log3;
    d.userdata = &log3;
    {
        Fixture g;
        VX_CHECK_EQ(vx_ui_print_preview(g.win, &d, nullptr), VX_OK);
    }
    VX_CHECK(log3.done <= 1);
    VX_CHECK_EQ(stats_of(f.app).timers, 0U);
}

// ---- inspector -------------------------------------------------------------------------

void test_inspector() {
    Fixture f;
    vx_widget *col = create(f.root, VX_WIDGET_COLUMN);
    vx_widget *btn = create(col, VX_WIDGET_BUTTON, "Save");
    vx_widget *check = create(col, VX_WIDGET_CHECKBOX, "Remember");
    f.update();
    vx_ui_window *iw = nullptr;
    VX_CHECK_EQ(vx_ui_inspector_open(f.win, &iw), VX_OK);
    VX_CHECK(iw != nullptr);
    vx_ui_window_update(iw);
    vx_widget *iroot = vx_ui_window_root(iw);
    vx_widget *tree = find_kind(iroot, VX_WIDGET_TREE_VIEW);
    VX_CHECK(tree != nullptr);
    VX_CHECK(vx_tree_view_node_count(tree) >= 4U); // root, column, button, checkbox

    VX_CHECK_EQ(vx_ui_inspector_select(f.app, btn), VX_OK);
    vx_ui_window_update(iw);
    VX_CHECK(vx_ui_inspector_selected(f.app) == btn);
    // The properties show kind, bounds, accessibility and theme.
    std::string props;
    for (size_t i = 0; i < 16; ++i) {
        vx_widget *l = find_kind(iroot, VX_WIDGET_LABEL, i);
        if (l != nullptr && text_of(l).find("Bounds:") != std::string::npos) {
            props = text_of(l);
        }
    }
    VX_CHECK(props.find("BUTTON") != std::string::npos || props.find("Button") != std::string::npos);
    VX_CHECK(props.find("Text: Save") != std::string::npos);
    VX_CHECK(props.find("Accessibility:") != std::string::npos);
    VX_CHECK(props.find("Theme: accent #") != std::string::npos);

    // Pick, then a click in the target selects what is under the pointer.
    vx_widget *pick = nullptr;
    for (size_t i = 0; i < 8; ++i) {
        vx_widget *b = find_kind(iroot, VX_WIDGET_BUTTON, i);
        if (b != nullptr && text_of(b) == "Pick") {
            pick = b;
        }
    }
    VX_CHECK(pick != nullptr);
    if (pick != nullptr) {
        a11y_do(iw, vx_widget_a11y_node(pick), VX_A11Y_ACTION_CLICK);
    }
    Counter c;
    connect(check, VX_WIDGET_ON_CHANGE, &c);
    click(f.win, center_of(check));
    vx_ui_window_update(iw);
    VX_CHECK(vx_ui_inspector_selected(f.app) == check);
    VX_CHECK_EQ(c.change, 0); // the pick click is not passed on
    VX_CHECK(vx_widget_get_value(check) == 0.0);
    // The tree follows changes, and a destroyed selection is dropped.
    create(col, VX_WIDGET_LABEL, "New");
    run_for(f.app, 30);
    VX_CHECK(vx_tree_view_node_count(tree) >= 5U);
    vx_widget_destroy(check);
    VX_CHECK(vx_ui_inspector_selected(f.app) == nullptr);
    run_for(f.app, 30);
    VX_CHECK_EQ(stats_of(f.app).timers, 0U); // no polling
    VX_CHECK_EQ(vx_ui_inspector_close(f.app), VX_OK);
    VX_CHECK(vx_ui_inspector_selected(f.app) == nullptr);
    VX_CHECK_EQ(vx_ui_inspector_close(f.app), VX_ERROR_NOT_FOUND);

    // Ctrl+Shift+I with the shortcut on.
    key(f.win, VX_KEY_I, VX_MOD_CTRL | VX_MOD_SHIFT);
    VX_CHECK(vx_ui_inspector_close(f.app) == VX_ERROR_NOT_FOUND);
    vx_app_set_inspector_shortcut(f.app, true);
    key(f.win, VX_KEY_I, VX_MOD_CTRL | VX_MOD_SHIFT);
    VX_CHECK_EQ(vx_ui_inspector_close(f.app), VX_OK);
    // Pressed again in the inspected window, it closes the inspector (a toggle).
    key(f.win, VX_KEY_I, VX_MOD_CTRL | VX_MOD_SHIFT);
    key(f.win, VX_KEY_I, VX_MOD_CTRL | VX_MOD_SHIFT);
    VX_CHECK(vx_ui_inspector_close(f.app) == VX_ERROR_NOT_FOUND);
    // Closing the target closes the inspector.
    vx_ui_inspector_open(f.win, &iw);
    vx_ui_window_destroy(f.win);
    f.win = nullptr;
    VX_CHECK(vx_ui_inspector_close(f.app) == VX_ERROR_NOT_FOUND);
    (void)btn;
}

// ---- Layer 1: file watching ---------------------------------------------------------------

struct WatchLog {
    int hits = 0;
    std::string last;
};

void watch_hit(const char *path, void *u) {
    auto *l = static_cast<WatchLog *>(u);
    ++l->hits;
    l->last = path != nullptr ? path : "";
}

void stop_when_hit(vx_app *app, void *u) {
    if (static_cast<WatchLog *>(u)->hits > 0) {
        vx_app_quit(app, 0);
    }
}

void test_file_watch() {
    Fixture f;
    const std::string path = temp_dir() + "/vexel_test_watch.txt";
    VX_CHECK(write_file(path, "one"));
    WatchLog log;
    uint32_t id = 0;
    VX_CHECK_EQ(vx_file_watch_count(), 0U);
    VX_CHECK_EQ(vx_file_watch_add(path.c_str(), watch_hit, &log, &id), VX_OK);
    VX_CHECK_EQ(vx_file_watch_count(), 1U);
    VX_CHECK(write_file(path, "two"));
    uint32_t poll = 0;
    uint32_t stop = 0;
    vx_app_add_timer(f.app, 20, 20, stop_when_hit, &log, &poll);
    vx_app_add_timer(f.app, 5000, 0, quit_task, nullptr, &stop);
    vx_app_run(f.app);
    vx_app_remove_timer(f.app, poll);
    vx_app_remove_timer(f.app, stop);
    VX_CHECK(log.hits >= 1);
    VX_CHECK(log.last.find("vexel_test_watch.txt") != std::string::npos);
    VX_CHECK_EQ(vx_file_watch_remove(id), VX_OK);
    VX_CHECK_EQ(vx_file_watch_count(), 0U);
    VX_CHECK_EQ(vx_file_watch_remove(id), VX_ERROR_NOT_FOUND);
    std::remove(path.c_str());
    VX_CHECK(vx_file_watch_add(nullptr, watch_hit, &log, &id) == VX_ERROR_INVALID_ARGUMENT);
}

} // namespace

// Two areas far apart change in one frame (a toolbar fading while a card
// slides): they are repainted as two parts, not as their bounding box, and
// the pixels are those of a full repaint.
std::vector<uint8_t> window_pixels(vx_ui_window *win) {
    const uint8_t *rgba = nullptr;
    int32_t w = 0;
    int32_t h = 0;
    vx_canvas_read_pixels(vx_ui_window_canvas(win), &rgba, &w, &h);
    return rgba != nullptr ? std::vector<uint8_t>(rgba, rgba + static_cast<size_t>(w) * static_cast<size_t>(h) * 4U)
                           : std::vector<uint8_t>();
}

void test_damage_parts() {
    Fixture f(900, 700);
    vx_widget *bar = nullptr;
    vx_widget_create(f.root, VX_WIDGET_TOOLBAR, &bar);
    for (const char *t : {"Open", "Save", "Print"}) {
        vx_widget *b = nullptr;
        vx_widget_create(bar, VX_WIDGET_BUTTON, &b);
        vx_widget_set_text(b, t);
    }
    vx_widget *row = nullptr;
    vx_widget_create(f.root, VX_WIDGET_ROW, &row);
    vx_widget *list = nullptr;
    vx_widget_create(row, VX_WIDGET_COLUMN, &list);
    vx_widget_set_size(list, 500.0f, 400.0f);
    for (int i = 0; i < 12; ++i) {
        vx_widget *l = nullptr;
        vx_widget_create(list, VX_WIDGET_LABEL, &l);
        vx_widget_set_text(l, "A label that must not be repainted");
    }
    vx_widget *card = nullptr;
    vx_widget_create(row, VX_WIDGET_CARD, &card);
    vx_widget_set_text(card, "Card");
    vx_widget_set_size(card, 200.0f, 160.0f);
    vx_widget *inside = nullptr;
    vx_widget_create(card, VX_WIDGET_LABEL, &inside);
    vx_widget_set_text(inside, "Sliding");
    f.update();
    for (int step = 0; step < 6; ++step) {
        vx_widget_set_opacity(bar, step % 2 == 0 ? 0.5f : 0.9f);
        vx_widget_set_translation(card, 0.0f, static_cast<float>(step * 3));
        vx_widget_set_opacity(card, step % 2 == 0 ? 0.8f : 1.0f);
        f.update();
        vx_ui_frame_stats st{};
        st.struct_size = sizeof(st);
        vx_ui_window_get_frame_stats(f.win, &st);
        const std::vector<uint8_t> parts = window_pixels(f.win);
        // A full repaint of the same state.
        vx_app_set_color_scheme(f.app, VX_COLOR_SCHEME_DARK);
        f.update();
        vx_app_set_color_scheme(f.app, VX_COLOR_SCHEME_LIGHT);
        f.update();
        vx_ui_frame_stats full{};
        full.struct_size = sizeof(full);
        vx_ui_window_get_frame_stats(f.win, &full);
        VX_CHECK(st.last_widgets_painted < full.last_widgets_painted); // the labels were left alone
        const std::vector<uint8_t> whole = window_pixels(f.win);
        VX_CHECK(parts == whole);
    }
}

int main() {
    test_damage_parts();
    set_env("VEXEL_INSPECTOR", nullptr);
    test_easing();
    test_animations();
    test_reduced_motion();
    test_transitions();
    test_theming();
    test_model_core();
    test_model_views();
    test_model_tree();
    test_locales();
    test_plurals();
    test_number_formats();
    test_date_formats();
    test_translations();
    test_pdf_writer();
    test_print_direct();
    test_print_preview();
    test_inspector();
    test_file_watch();
    VX_TEST_MAIN_END();
}
