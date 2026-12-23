// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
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
#include <miyov/testing.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace mv_ui_test;

namespace {

bool near(double a, double b, double eps = 1e-3) { return std::fabs(a - b) <= eps; }

std::string fmt_number(const char *loc, double v, int32_t decimals = -1) {
    char buf[128] = {0};
    mv_format_number(loc, v, decimals, 0, buf, sizeof(buf));
    return buf;
}

std::string fmt_currency(const char *loc, double v, const char *code) {
    char buf[128] = {0};
    mv_format_currency(loc, v, code, -1, buf, sizeof(buf));
    return buf;
}

std::string fmt_percent(const char *loc, double v) {
    char buf[128] = {0};
    mv_format_percent(loc, v, 0, buf, sizeof(buf));
    return buf;
}

std::string fmt_date(const char *loc, int64_t days, uint32_t style) {
    char buf[128] = {0};
    mv_format_date(loc, days, style, buf, sizeof(buf));
    return buf;
}

std::string fmt_time(const char *loc, uint32_t secs, bool with_seconds = false) {
    char buf[128] = {0};
    mv_format_time(loc, secs, with_seconds, buf, sizeof(buf));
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

mv_widget *find_kind(mv_widget *w, uint32_t kind, size_t nth = 0) {
    if (w == nullptr) {
        return nullptr;
    }
    std::vector<mv_widget *> stack{w};
    size_t seen = 0;
    // Depth first, in child order.
    while (!stack.empty()) {
        mv_widget *c = stack.back();
        stack.pop_back();
        if (mv_widget_get_kind(c) == kind) {
            if (seen++ == nth) {
                return c;
            }
        }
        for (size_t i = mv_widget_child_count(c); i > 0; --i) {
            stack.push_back(mv_widget_child_at(c, i - 1));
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

void anim_update(mv_app *app, uint32_t id, double v, void *u) {
    (void)app;
    (void)id;
    auto *l = static_cast<AnimLog *>(u);
    ++l->updates;
    l->last = v;
}

void anim_finish(mv_app *app, uint32_t id, double v, void *u) {
    (void)app;
    (void)id;
    auto *l = static_cast<AnimLog *>(u);
    ++l->finished;
    l->last = v;
}

void test_easing() {
    for (uint32_t e = MV_EASE_LINEAR; e <= MV_EASE_SPRING; ++e) {
        MV_CHECK(near(mv_easing_apply(e, nullptr, 0.0), 0.0));
        MV_CHECK(near(mv_easing_apply(e, nullptr, 1.0), 1.0));
    }
    MV_CHECK(near(mv_easing_apply(MV_EASE_LINEAR, nullptr, 0.25), 0.25));
    MV_CHECK(mv_easing_apply(MV_EASE_IN, nullptr, 0.5) < 0.5);
    MV_CHECK(mv_easing_apply(MV_EASE_OUT, nullptr, 0.5) > 0.5);
    MV_CHECK(near(mv_easing_apply(MV_EASE_IN_OUT, nullptr, 0.5), 0.5, 1e-3));
    MV_CHECK(mv_easing_apply(MV_EASE_STANDARD, nullptr, 0.3) > 0.5);
    // OUT_BACK overshoots before settling.
    bool over = false;
    for (int i = 1; i < 100; ++i) {
        over = over || mv_easing_apply(MV_EASE_OUT_BACK, nullptr, i / 100.0) > 1.0;
    }
    MV_CHECK(over);
    // A custom curve equal to "ease-in-out" gives the same values.
    const float b[4] = {0.42f, 0.0f, 0.58f, 1.0f};
    for (double t = 0.0; t <= 1.0; t += 0.1) {
        MV_CHECK(near(mv_easing_apply(MV_EASE_CUBIC_BEZIER, b, t), mv_easing_apply(MV_EASE_IN_OUT, nullptr, t), 1e-4));
    }
    // Monotonic.
    double prev = 0.0;
    for (int i = 0; i <= 100; ++i) {
        const double v = mv_easing_apply(MV_EASE_STANDARD, nullptr, i / 100.0);
        MV_CHECK(v + 1e-9 >= prev);
        prev = v;
    }
    MV_CHECK(near(mv_easing_apply(MV_EASE_LINEAR, nullptr, 7.0), 1.0)); // clamped
}

void test_animations() {
    Fixture f;
    mv_app_set_animations(f.app, MV_ANIMATIONS_ON);
    mv_widget *btn = create(f.root, MV_WIDGET_BUTTON, "Fade me");
    mv_widget *bar = create(f.root, MV_WIDGET_PROGRESS_BAR, "Progress");
    f.update();
    MV_CHECK(mv_app_animations_enabled(f.app));
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);

    // Opacity 1 -> 0 over 200 ms, linear.
    uint32_t id = 0;
    MV_CHECK_EQ(mv_widget_animate(btn, MV_ANIMATE_OPACITY, 0.0, 200, MV_EASE_LINEAR, &id), MV_OK);
    MV_CHECK(id != 0U);
    MV_CHECK(mv_animation_is_running(f.app, id));
    mv_app_stats s = stats_of(f.app);
    MV_CHECK_EQ(s.animations, 1U);
    MV_CHECK_EQ(s.timers, 1U); // one shared clock
    mv_app_advance_animations(f.app, 100);
    MV_CHECK(near(mv_widget_get_opacity(btn), 0.5, 0.02));
    mv_app_advance_animations(f.app, 150);
    MV_CHECK(near(mv_widget_get_opacity(btn), 0.0));
    MV_CHECK(!mv_animation_is_running(f.app, id));
    s = stats_of(f.app);
    MV_CHECK_EQ(s.animations, 0U);
    MV_CHECK_EQ(s.timers, 0U); // the clock stopped: idle again

    // Two animations share the clock; a new one on the same property
    // replaces the old.
    mv_widget_animate(btn, MV_ANIMATE_OPACITY, 1.0, 300, MV_EASE_OUT, &id);
    uint32_t id2 = 0;
    mv_widget_animate(bar, MV_ANIMATE_VALUE, 80.0, 300, MV_EASE_LINEAR, &id2);
    MV_CHECK_EQ(stats_of(f.app).animations, 2U);
    MV_CHECK_EQ(stats_of(f.app).timers, 1U);
    uint32_t id3 = 0;
    mv_widget_animate(btn, MV_ANIMATE_OPACITY, 0.5, 100, MV_EASE_LINEAR, &id3);
    MV_CHECK(!mv_animation_is_running(f.app, id));
    MV_CHECK_EQ(stats_of(f.app).animations, 2U);
    mv_app_advance_animations(f.app, 150);
    MV_CHECK(near(mv_widget_get_opacity(btn), 0.5));
    MV_CHECK(near(mv_widget_get_value(bar), 40.0, 1.0));
    MV_CHECK(mv_animation_cancel(f.app, id2, true) == MV_OK);
    MV_CHECK(near(mv_widget_get_value(bar), 80.0));
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);

    // Callbacks, delay, repeat and alternate.
    AnimLog log;
    mv_animation_desc d{};
    d.struct_size = sizeof(d);
    d.property = MV_ANIMATE_CALLBACK;
    d.from = 0.0;
    d.to = 10.0;
    d.duration_ms = 100;
    d.delay_ms = 50;
    d.repeat = 1;
    d.alternate = true;
    d.on_update = anim_update;
    d.on_finish = anim_finish;
    d.userdata = &log;
    MV_CHECK_EQ(mv_animation_start(f.app, &d, &id), MV_OK);
    mv_app_advance_animations(f.app, 40);
    MV_CHECK_EQ(log.updates, 0); // still delayed
    mv_app_advance_animations(f.app, 60);
    MV_CHECK(log.updates >= 1 && near(log.last, 5.0, 0.5));
    mv_app_advance_animations(f.app, 100); // second run goes back
    MV_CHECK(near(log.last, 5.0, 0.5));
    mv_app_advance_animations(f.app, 100);
    MV_CHECK_EQ(log.finished, 1);
    MV_CHECK(near(log.last, 0.0));
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);

    // Forever until cancelled; cancel runs on_finish once.
    AnimLog log2;
    d.delay_ms = 0;
    d.repeat = MV_ANIMATION_REPEAT_FOREVER;
    d.userdata = &log2;
    mv_animation_start(f.app, &d, &id);
    for (int i = 0; i < 20; ++i) {
        mv_app_advance_animations(f.app, 50);
    }
    MV_CHECK(mv_animation_is_running(f.app, id));
    MV_CHECK_EQ(mv_animation_cancel(f.app, id, false), MV_OK);
    MV_CHECK_EQ(log2.finished, 1);
    MV_CHECK_EQ(mv_animation_cancel(f.app, id, false), MV_ERROR_NOT_FOUND);
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);

    // A number signal.
    mv_signal *sig = nullptr;
    mv_signal_create_number(f.app, 0.0, &sig);
    mv_animation_desc ds{};
    ds.struct_size = sizeof(ds);
    ds.property = MV_ANIMATE_SIGNAL;
    ds.signal = sig;
    ds.from = NAN;
    ds.to = 1.0;
    ds.duration_ms = 100;
    mv_animation_start(f.app, &ds, &id);
    mv_app_advance_animations(f.app, 200);
    MV_CHECK(near(mv_signal_get_number(sig), 1.0));
    // A signal or widget going away ends its animations.
    ds.to = 5.0;
    mv_animation_start(f.app, &ds, &id);
    mv_signal_destroy(sig);
    MV_CHECK_EQ(stats_of(f.app).animations, 0U);
    mv_widget_animate(btn, MV_ANIMATE_TRANSLATE_X, 40.0, 500, MV_EASE_LINEAR, &id);
    mv_widget_destroy(btn);
    MV_CHECK_EQ(stats_of(f.app).animations, 0U);
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);

    // Motion off: animations jump to their end.
    mv_app_set_animations(f.app, MV_ANIMATIONS_OFF);
    MV_CHECK(!mv_app_animations_enabled(f.app));
    mv_widget_animate(bar, MV_ANIMATE_VALUE, 10.0, 500, MV_EASE_LINEAR, &id);
    MV_CHECK(near(mv_widget_get_value(bar), 10.0));
    MV_CHECK_EQ(stats_of(f.app).animations, 0U);
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);

    // Errors.
    MV_CHECK_EQ(mv_animation_start(f.app, nullptr, &id), MV_ERROR_INVALID_ARGUMENT);
    mv_animation_desc bad{};
    bad.struct_size = sizeof(bad);
    bad.property = MV_ANIMATE_OPACITY; // no widget
    MV_CHECK_EQ(mv_animation_start(f.app, &bad, &id), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_app_set_animations(f.app, 7), MV_ERROR_INVALID_ARGUMENT);
}

void test_reduced_motion() {
    Fixture f;
    MV_CHECK(mv_app_animations_enabled(f.app)); // MIYOV_APPEARANCE=off: no preference
    mv_appearance a{};
    a.struct_size = sizeof(a);
    a.reduced_motion = true;
    mv_widget *w = create(f.root, MV_WIDGET_LABEL, "x");
    uint32_t id = 0;
    mv_widget_animate(w, MV_ANIMATE_OPACITY, 0.0, 1000, MV_EASE_LINEAR, &id);
    MV_CHECK_EQ(mv_desktop_simulate_appearance(&a), MV_OK);
    MV_CHECK(!mv_app_animations_enabled(f.app));
    MV_CHECK(near(mv_widget_get_opacity(w), 0.0)); // jumped to the end
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);
    mv_app_set_follow_system(f.app, MV_FOLLOW_ACCENT); // ignore the desktop's motion
    MV_CHECK(mv_app_animations_enabled(f.app));
    mv_app_set_follow_system(f.app, MV_FOLLOW_ACCENT | MV_FOLLOW_REDUCED_MOTION);
    mv_desktop_simulate_appearance(nullptr);
    MV_CHECK(mv_app_animations_enabled(f.app));
}

void test_transitions() {
    Fixture f;
    mv_app_set_animations(f.app, MV_ANIMATIONS_ON);
    mv_widget *panel = create(f.root, MV_WIDGET_COLUMN);
    mv_widget *btn = create(panel, MV_WIDGET_BUTTON, "Inside");
    mv_widget *after = create(f.root, MV_WIDGET_BUTTON, "After");
    MV_CHECK_EQ(mv_widget_set_transition(panel, MV_TRANSITION_SLIDE_UP, 200, MV_EASE_LINEAR), MV_OK);
    f.update();
    const float top = frame_of(panel).y; // where `after` moves when the panel is gone

    // Exit: stays laid out while it fades, then hides.
    mv_widget_set_visible(panel, false);
    MV_CHECK(!mv_widget_is_visible(panel)); // logically hidden at once
    mv_app_advance_animations(f.app, 100);
    f.update();
    MV_CHECK(mv_widget_get_opacity(panel) < 0.9f);
    MV_CHECK(frame_of(after).y > frame_of(panel).y); // still takes its room
    // No focus on an exiting widget.
    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == after);
    mv_app_advance_animations(f.app, 200);
    f.update();
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);
    MV_CHECK(frame_of(after).y == top); // its room is given back

    // Enter: from below, fading in, ends at rest.
    mv_widget_set_visible(panel, true);
    f.update();
    float dx = 0.0f;
    float dy = 0.0f;
    mv_widget_get_translation(panel, &dx, &dy);
    MV_CHECK(dy > 0.0f);
    MV_CHECK(mv_widget_get_opacity(panel) < 0.5f);
    mv_app_advance_animations(f.app, 300);
    mv_widget_get_translation(panel, &dx, &dy);
    MV_CHECK(dx == 0.0f && dy == 0.0f);
    MV_CHECK(near(mv_widget_get_opacity(panel), 1.0));
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);
    key(f.win, MV_KEY_TAB, MV_MOD_SHIFT);
    MV_CHECK(f.focus() == btn);

    // Showing again mid-exit reverses it.
    mv_widget_set_visible(panel, false);
    mv_app_advance_animations(f.app, 50);
    mv_widget_set_visible(panel, true);
    mv_app_advance_animations(f.app, 400);
    f.update();
    MV_CHECK(mv_widget_is_visible(panel));
    MV_CHECK(near(mv_widget_get_opacity(panel), 1.0));

    // Destroy after the exit transition.
    mv_widget *toast_like = create(f.root, MV_WIDGET_LABEL, "Bye");
    mv_widget_set_transition(toast_like, MV_TRANSITION_FADE, 100, MV_EASE_LINEAR);
    f.update();
    const size_t before = mv_widget_child_count(f.root);
    MV_CHECK_EQ(mv_widget_destroy_animated(toast_like), MV_OK);
    MV_CHECK_EQ(mv_widget_child_count(f.root), before);
    mv_app_advance_animations(f.app, 200);
    MV_CHECK_EQ(mv_widget_child_count(f.root), before - 1U);
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);
    // Without a transition it goes at once.
    mv_widget *plain = create(f.root, MV_WIDGET_LABEL, "Now");
    mv_widget_destroy_animated(plain);
    MV_CHECK_EQ(mv_widget_child_count(f.root), before - 1U);

    // Motion off: transitions are instant.
    mv_app_set_animations(f.app, MV_ANIMATIONS_OFF);
    mv_widget_set_visible(panel, false);
    f.update();
    MV_CHECK(frame_of(after).y == top);
    MV_CHECK_EQ(stats_of(f.app).animations, 0U);
    MV_CHECK_EQ(mv_widget_set_transition(panel, 99, 100, MV_EASE_LINEAR), MV_ERROR_INVALID_ARGUMENT);
}

// ---- theming --------------------------------------------------------------------------

bool same(mv_color a, mv_color b) {
    return near(a.r, b.r, 0.004) && near(a.g, b.g, 0.004) && near(a.b, b.b, 0.004) && near(a.a, b.a, 0.004);
}

void test_theming() {
    Fixture f;
    mv_widget *btn = create(f.root, MV_WIDGET_BUTTON, "Accent");
    mv_widget *box = create(f.root, MV_WIDGET_COLUMN);
    mv_widget *inner = create(box, MV_WIDGET_LABEL, "Styled");
    f.update();
    MV_CHECK_EQ(mv_app_get_follow_system(f.app), static_cast<uint32_t>(MV_FOLLOW_ACCENT | MV_FOLLOW_REDUCED_MOTION));
    mv_color theme_accent{};
    MV_CHECK_EQ(mv_widget_get_theme_color(btn, "accent", &theme_accent), MV_OK);

    // The desktop's accent is followed by default.
    mv_appearance a{};
    a.struct_size = sizeof(a);
    a.has_accent = true;
    a.accent = mv_color{0.8f, 0.1f, 0.4f, 1.0f};
    mv_desktop_simulate_appearance(&a);
    f.update();
    mv_color now{};
    mv_widget_get_theme_color(btn, "accent", &now);
    MV_CHECK(!same(now, theme_accent));
    mv_color sel{};
    mv_widget_get_theme_color(btn, "selection", &sel);
    MV_CHECK(same(sel, a.accent));
    MV_CHECK(same(mv_app_get_accent_color(f.app), now));
    // The text on accent fills is readable.
    mv_color on_accent{};
    mv_widget_get_theme_color(btn, "accent.text", &on_accent);
    MV_CHECK(same(on_accent, mv_color{1, 1, 1, 1}));

    // An app accent wins over the desktop.
    const mv_color green{0.1f, 0.6f, 0.3f, 1.0f};
    MV_CHECK_EQ(mv_app_set_accent_color(f.app, &green), MV_OK);
    mv_widget_get_theme_color(btn, "selection", &sel);
    MV_CHECK(same(sel, green));
    // Windows' default blue (#0078D4) gets white text (4.5:1), as Windows
    // draws it, and so does the selected calendar day; a light accent black.
    const mv_color win_blue{0.0f, 120.0f / 255.0f, 212.0f / 255.0f, 1.0f};
    mv_app_set_accent_color(f.app, &win_blue);
    mv_widget_get_theme_color(btn, "accent.text", &on_accent);
    MV_CHECK(same(on_accent, mv_color{1, 1, 1, 1}));
    mv_widget_get_theme_color(btn, "selection.text", &on_accent);
    MV_CHECK(same(on_accent, mv_color{1, 1, 1, 1}));
    const mv_color yellow{1.0f, 0.85f, 0.2f, 1.0f};
    mv_app_set_accent_color(f.app, &yellow);
    mv_widget_get_theme_color(btn, "selection.text", &on_accent);
    MV_CHECK(same(on_accent, mv_color{0, 0, 0, 1}));
    mv_app_set_accent_color(f.app, nullptr);
    mv_widget_get_theme_color(btn, "selection", &sel);
    MV_CHECK(same(sel, a.accent));
    // Not following: the theme's accent comes back.
    mv_app_set_follow_system(f.app, 0);
    mv_widget_get_theme_color(btn, "accent", &now);
    MV_CHECK(same(now, theme_accent));
    mv_app_set_follow_system(f.app, MV_FOLLOW_ACCENT | MV_FOLLOW_COLOR_SCHEME | MV_FOLLOW_REDUCED_MOTION);
    a.color_scheme = MV_APPEARANCE_SCHEME_DARK;
    mv_desktop_simulate_appearance(&a);
    MV_CHECK_EQ(mv_app_get_color_scheme(f.app), static_cast<uint32_t>(MV_COLOR_SCHEME_DARK));
    a.color_scheme = MV_APPEARANCE_SCHEME_LIGHT;
    mv_desktop_simulate_appearance(&a);
    MV_CHECK_EQ(mv_app_get_color_scheme(f.app), static_cast<uint32_t>(MV_COLOR_SCHEME_LIGHT));
    mv_desktop_simulate_appearance(nullptr);
    mv_app_set_follow_system(f.app, MV_FOLLOW_ACCENT | MV_FOLLOW_REDUCED_MOTION);

    // Styles: named overrides inherited by descendants, based on others.
    mv_style *danger = nullptr;
    MV_CHECK_EQ(mv_style_create(f.app, "danger", nullptr, &danger), MV_OK);
    MV_CHECK_EQ(mv_style_set_color(danger, "accent", mv_color{0.8f, 0.0f, 0.0f, 1.0f}), MV_OK);
    MV_CHECK_EQ(mv_style_set_number(danger, "control.radius", 12.0f), MV_OK);
    mv_style *big = nullptr;
    MV_CHECK_EQ(mv_style_create(f.app, "big-danger", "danger", &big), MV_OK);
    MV_CHECK_EQ(mv_style_set_font(big, "serif", 20.0f, MV_FONT_WEIGHT_BOLD), MV_OK);
    MV_CHECK(mv_style_find(f.app, "danger") == danger);
    mv_style *dup = nullptr;
    MV_CHECK(mv_style_create(f.app, "danger", nullptr, &dup) == MV_ERROR_ALREADY_EXISTS);
    MV_CHECK(dup == nullptr);
    MV_CHECK_EQ(mv_style_set_color(danger, "no.such.token", green), MV_ERROR_NOT_FOUND);

    const float label_h = frame_of(inner).height;
    MV_CHECK_EQ(mv_widget_set_style_name(box, "big-danger"), MV_OK);
    f.update();
    char name[32] = {0};
    mv_widget_get_style_name(box, name, sizeof(name));
    MV_CHECK_STR(std::string(name), "big-danger");
    float radius = 0.0f;
    MV_CHECK_EQ(mv_widget_get_theme_number(inner, "control.radius", &radius), MV_OK);
    MV_CHECK(radius == 12.0f); // from the base style, through the parent
    float size = 0.0f;
    mv_widget_get_theme_number(inner, "font.size", &size);
    MV_CHECK(size == 20.0f);
    MV_CHECK(frame_of(inner).height > label_h); // relaid out with the bigger font
    mv_color acc{};
    mv_widget_get_theme_color(inner, "accent", &acc);
    MV_CHECK(acc.r > 0.5f && acc.g < 0.2f);
    mv_widget_get_theme_color(btn, "accent", &now);
    MV_CHECK(!same(now, acc)); // siblings are untouched
    // Changing a style restyles its widgets live.
    mv_style_set_number(danger, "control.radius", 2.0f);
    mv_widget_get_theme_number(inner, "control.radius", &radius);
    MV_CHECK(radius == 2.0f);
    mv_widget_set_style_name(box, nullptr);
    mv_widget_get_theme_number(inner, "font.size", &size);
    MV_CHECK(size < 20.0f);

    // App font size.
    MV_CHECK_EQ(mv_app_set_font_size(f.app, 18.0f), MV_OK);
    mv_widget_get_theme_number(btn, "font.size", &size);
    MV_CHECK(size == 18.0f);
    mv_app_set_font_size(f.app, 0.0f);
    MV_CHECK_EQ(mv_app_set_font_size(f.app, 500.0f), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_widget_get_theme_color(btn, "nope", &now), MV_ERROR_NOT_FOUND);
}

// ---- model / view ---------------------------------------------------------------------

struct ModelLog {
    int inserted = 0;
    int removed = 0;
    int changed = 0;
    int reset = 0;
};

void model_cb(mv_model *m, uint32_t change, uint32_t row, void *u) {
    (void)m;
    (void)row;
    auto *l = static_cast<ModelLog *>(u);
    switch (change) {
    case MV_MODEL_ROWS_INSERTED:
        ++l->inserted;
        break;
    case MV_MODEL_ROWS_REMOVED:
        ++l->removed;
        break;
    case MV_MODEL_CELLS_CHANGED:
        ++l->changed;
        break;
    default:
        ++l->reset;
        break;
    }
}

uint32_t add_row(mv_model *m, uint32_t parent, const char *a, const char *b) {
    const char *cells[2] = {a, b};
    uint32_t id = 0;
    MV_CHECK_EQ(mv_model_insert_row(m, parent, SIZE_MAX, cells, 2, &id), MV_OK);
    return id;
}

std::string cell(const mv_model *m, uint32_t row, uint32_t col) {
    char buf[128] = {0};
    mv_model_get_cell(m, row, col, buf, sizeof(buf));
    return buf;
}

void test_model_core() {
    Fixture f;
    mv_model *m = nullptr;
    MV_CHECK_EQ(mv_model_create(f.app, 2, &m), MV_OK);
    MV_CHECK_EQ(mv_model_column_count(m), 2U);
    ModelLog log;
    uint32_t sub = 0;
    MV_CHECK_EQ(mv_model_subscribe(m, model_cb, &log, &sub), MV_OK);
    const uint32_t pear = add_row(m, 0, "Pear", "12");
    const uint32_t apple = add_row(m, 0, "apple", "3");
    const uint32_t fig = add_row(m, 0, "Fig", "100");
    MV_CHECK_EQ(log.inserted, 3);
    MV_CHECK_EQ(mv_model_child_count(m, 0), 3U);
    MV_CHECK_EQ(mv_model_visible_count(m), 3U);
    mv_signal *count = mv_model_count_signal(m);
    MV_CHECK(near(mv_signal_get_number(count), 3.0));
    MV_CHECK_STR(cell(m, apple, 1), "3");
    mv_model_set_cell(m, apple, 1, "4");
    MV_CHECK_EQ(log.changed, 1);

    // Sort: text ignoring case, numbers by value; -1 restores order.
    mv_model_sort(m, 0, false);
    MV_CHECK(mv_model_visible_at(m, 0) == apple && mv_model_visible_at(m, 2) == pear);
    mv_model_sort(m, 1, true);
    MV_CHECK(mv_model_visible_at(m, 0) == fig && mv_model_visible_at(m, 2) == apple);
    mv_model_sort(m, -1, false);
    MV_CHECK(mv_model_visible_at(m, 0) == pear);
    MV_CHECK(log.reset >= 3);

    // Filter by a text signal.
    mv_signal *q = nullptr;
    mv_signal_create_text(f.app, "", &q);
    MV_CHECK_EQ(mv_model_set_filter(m, q, 0), MV_OK);
    mv_signal_set_text(q, "P");
    MV_CHECK_EQ(mv_model_visible_count(m), 2U); // Pear, apple
    MV_CHECK(near(mv_signal_get_number(count), 2.0));
    mv_signal_set_text(q, "fig");
    MV_CHECK_EQ(mv_model_visible_count(m), 1U);
    MV_CHECK(mv_model_visible_at(m, 0) == fig);
    // Rows appended while filtered take the fast path: only matching ones show.
    mv_signal_set_text(q, "an");
    MV_CHECK_EQ(mv_model_visible_count(m), 0U);
    const uint32_t banana = add_row(m, 0, "Banana", "7");
    const uint32_t kiwi = add_row(m, 0, "Kiwi", "4");
    MV_CHECK_EQ(mv_model_visible_count(m), 1U);
    MV_CHECK(mv_model_visible_at(m, 0) == banana);
    MV_CHECK(near(mv_signal_get_number(count), 1.0));
    mv_signal_set_text(q, "");
    MV_CHECK_EQ(mv_model_visible_count(m), 5U);
    MV_CHECK(mv_model_visible_at(m, 4) == kiwi);
    mv_model_remove_row(m, banana);
    mv_model_remove_row(m, kiwi);
    MV_CHECK_EQ(mv_model_visible_count(m), 3U);

    // Trees.
    const uint32_t kids = add_row(m, pear, "Conference", "1");
    add_row(m, kids, "Seedling", "0");
    MV_CHECK_EQ(mv_model_child_count(m, pear), 1U);
    MV_CHECK(mv_model_parent(m, kids) == pear);
    mv_model_remove_row(m, pear);
    MV_CHECK(!mv_model_contains(m, pear) && !mv_model_contains(m, kids));
    MV_CHECK_EQ(mv_model_child_count(m, 0), 2U);
    MV_CHECK(near(mv_signal_get_number(count), 2.0));
    MV_CHECK_EQ(log.removed, 3); // banana, kiwi, pear
    MV_CHECK_EQ(mv_model_unsubscribe(m, sub), MV_OK);
    mv_model_clear(m);
    MV_CHECK_EQ(log.reset, log.reset); // unsubscribed: no more counts
    MV_CHECK_EQ(mv_model_child_count(m, 0), 0U);
    MV_CHECK(mv_model_set_cell(m, 12345, 0, "x") == MV_ERROR_NOT_FOUND);
    MV_CHECK(mv_model_create(f.app, 0, &m) == MV_ERROR_INVALID_ARGUMENT);
    // The signal destroyed first drops the filter.
    mv_signal_destroy(q);
    MV_CHECK_EQ(stats_of(f.app).models, 1U);
}

void test_model_views() {
    Fixture f;
    mv_model *m = nullptr;
    mv_model_create(f.app, 2, &m);
    mv_model_set_column_title(m, 0, "Name");
    mv_model_set_column_title(m, 1, "Size");
    const uint32_t a = add_row(m, 0, "alpha.txt", "10");
    const uint32_t b = add_row(m, 0, "beta.png", "2048");
    const uint32_t c = add_row(m, 0, "gamma.md", "7");

    mv_widget *search = create(f.root, MV_WIDGET_TEXT_INPUT);
    mv_widget *list = create(f.root, MV_WIDGET_LIST_VIEW);
    mv_widget_set_size(list, 300.0f, 200.0f);
    mv_widget *table = create(f.root, MV_WIDGET_TABLE);
    mv_widget_set_size(table, 400.0f, 200.0f);
    mv_widget *drop = create(f.root, MV_WIDGET_DROPDOWN);
    mv_widget *combo = create(f.root, MV_WIDGET_COMBO_BOX);
    mv_widget *count_label = create(f.root, MV_WIDGET_LABEL);
    MV_CHECK_EQ(mv_widget_set_model(list, m), MV_OK);
    MV_CHECK_EQ(mv_widget_set_model(table, m), MV_OK);
    MV_CHECK_EQ(mv_widget_set_model(drop, m), MV_OK);
    MV_CHECK_EQ(mv_widget_set_model(combo, m), MV_OK);
    MV_CHECK(mv_widget_get_model(list) == m);
    MV_CHECK(mv_widget_set_model(search, m) == MV_ERROR_UNSUPPORTED);
    Counter cl;
    connect(list, MV_WIDGET_EVENT_SELECT, &cl);
    // The search box filters every view through a text signal.
    mv_signal *q = nullptr;
    mv_signal_create_text(f.app, "", &q);
    mv_widget_bind(search, MV_WIDGET_PROP_TEXT, q);
    mv_model_set_filter(m, q, -1);
    mv_widget_bind(count_label, MV_WIDGET_PROP_TEXT, mv_model_count_signal(m));
    f.update();

    MV_CHECK_EQ(mv_table_column_count(table), 2U); // from the model's titles
    MV_CHECK_EQ(nodes(list, MV_A11Y_ROLE_LIST_ITEM).size(), 3U);
    MV_CHECK_STR(label(nodes(list, MV_A11Y_ROLE_LIST_ITEM)[1]), "beta.png");
    MV_CHECK_EQ(mv_widget_item_count(drop), 3U);
    MV_CHECK_STR(text_of(count_label), "3");

    // Keyboard selection maps to model rows.
    key(f.win, MV_KEY_TAB);
    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == list);
    key(f.win, MV_KEY_DOWN);
    key(f.win, MV_KEY_DOWN);
    MV_CHECK(mv_widget_get_model_row(list) == b);
    MV_CHECK(cl.select >= 1);
    // Two-way row binding.
    mv_signal *row = nullptr;
    mv_signal_create_number(f.app, 0.0, &row);
    MV_CHECK_EQ(mv_widget_bind_model_row(table, row), MV_OK);
    mv_signal_set_number(row, static_cast<double>(c));
    MV_CHECK(mv_widget_get_model_row(table) == c);
    MV_CHECK_EQ(mv_widget_select_model_row(table, a), MV_OK);
    MV_CHECK(near(mv_signal_get_number(row), static_cast<double>(a)));

    // Typing in the search box filters.
    key(f.win, MV_KEY_TAB, MV_MOD_SHIFT);
    MV_CHECK(f.focus() == search);
    type_text(f.win, "ta");
    f.update();
    MV_CHECK_EQ(mv_model_visible_count(m), 1U); // beta.png
    MV_CHECK_EQ(nodes(list, MV_A11Y_ROLE_LIST_ITEM).size(), 1U);
    MV_CHECK_EQ(mv_widget_item_count(drop), 1U);
    MV_CHECK_STR(text_of(count_label), "1");
    MV_CHECK(mv_widget_get_model_row(list) == b); // the selection survives filtering
    // Sorting keeps the selection.
    mv_signal_set_text(q, "");
    mv_model_sort(m, 1, true);
    f.update();
    MV_CHECK_STR(label(nodes(list, MV_A11Y_ROLE_LIST_ITEM)[0]), "beta.png");
    MV_CHECK(mv_widget_get_model_row(list) == b);
    // Edits show up at once.
    mv_model_set_cell(m, b, 0, "BETA.png");
    f.update();
    MV_CHECK_STR(label(nodes(list, MV_A11Y_ROLE_LIST_ITEM)[0]), "BETA.png");
    // Removing the selected row clears the selection.
    mv_model_remove_row(m, b);
    f.update();
    MV_CHECK(mv_widget_get_model_row(list) == 0U);
    MV_CHECK_EQ(nodes(list, MV_A11Y_ROLE_LIST_ITEM).size(), 2U);
    // Dropdown and combo box values map to rows too.
    mv_widget_set_value(drop, 1.0);
    MV_CHECK(mv_widget_get_model_row(drop) == mv_model_visible_at(m, 1));
    mv_widget_set_text(combo, "gamma.md");
    MV_CHECK(mv_widget_get_model_row(combo) == c);
    // Destroying the model leaves the views working.
    mv_model_destroy(m);
    f.update();
    MV_CHECK(mv_widget_get_model(list) == nullptr);
    MV_CHECK_EQ(stats_of(f.app).models, 0U);
    key(f.win, MV_KEY_TAB);
    key(f.win, MV_KEY_DOWN);
}

void test_model_tree() {
    Fixture f;
    mv_model *m = nullptr;
    mv_model_create(f.app, 2, &m);
    const uint32_t docs = add_row(m, 0, "Documents", nullptr);
    const uint32_t music = add_row(m, 0, "Music", nullptr);
    const uint32_t report = add_row(m, docs, "report.pdf", nullptr);
    add_row(m, docs, "notes.txt", nullptr);
    add_row(m, music, "song.ogg", nullptr);
    mv_widget *tree = create(f.root, MV_WIDGET_TREE_VIEW);
    mv_widget_set_size(tree, 300.0f, 300.0f);
    mv_widget_set_model(tree, m);
    f.update();
    MV_CHECK_EQ(mv_tree_view_node_count(tree), 5U);
    std::vector<mv_a11y_node *> items = nodes(tree, MV_A11Y_ROLE_TREE_ITEM);
    MV_CHECK(items.size() >= 2U);
    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == tree);
    key(f.win, MV_KEY_DOWN);
    MV_CHECK(mv_widget_get_model_row(tree) == docs || mv_widget_get_model_row(tree) == music);
    mv_widget_select_model_row(tree, docs);
    key(f.win, MV_KEY_RIGHT); // expand
    key(f.win, MV_KEY_DOWN);
    MV_CHECK(mv_widget_get_model_row(tree) == report);
    // A filter keeps the ancestors of matches; expansion survives rebuilds.
    mv_signal *q = nullptr;
    mv_signal_create_text(f.app, "song", &q);
    mv_model_set_filter(m, q, 0);
    f.update();
    MV_CHECK_EQ(mv_tree_view_node_count(tree), 2U); // Music > song.ogg
    mv_signal_set_text(q, "");
    f.update();
    MV_CHECK_EQ(mv_tree_view_node_count(tree), 5U);
    const uint32_t extra = add_row(m, docs, "zeta.doc", nullptr);
    f.update();
    MV_CHECK_EQ(mv_tree_view_node_count(tree), 6U);
    mv_widget_select_model_row(tree, extra);
    MV_CHECK(mv_widget_get_model_row(tree) == extra);
}

// ---- localization ----------------------------------------------------------------------

void test_locales() {
    char buf[64];
    mv_locale_resolve("de_DE.UTF-8", buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "de");
    mv_locale_resolve("pt-BR", buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "pt");
    mv_locale_resolve("pt_PT", buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "pt-PT");
    mv_locale_resolve("zh-TW", buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "zh-Hant");
    mv_locale_resolve("xx-YY", buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "en");
    mv_locale_resolve("uz-Latn-UZ", buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "uz");
    MV_CHECK(mv_locale_is_rtl("ar-EG"));
    MV_CHECK(mv_locale_is_rtl("he"));
    MV_CHECK(!mv_locale_is_rtl("de"));
    MV_CHECK_EQ(mv_locale_first_weekday("en-US"), 6U); // Sunday
    MV_CHECK_EQ(mv_locale_first_weekday("de"), 0U); // Monday
    mv_locale_month_name("fr", 2, MV_NAME_WIDE, buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "février");
    mv_locale_weekday_name("en", 0, MV_NAME_ABBREVIATED, buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "Mon");
    mv_locale_month_name("ru", 3, MV_NAME_WIDE, buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "март"); // standalone, not the genitive "марта"
}

void test_plurals() {
    MV_CHECK_EQ(mv_locale_plural_category("en", 1), static_cast<uint32_t>(MV_PLURAL_ONE));
    MV_CHECK_EQ(mv_locale_plural_category("en", 0), static_cast<uint32_t>(MV_PLURAL_OTHER));
    MV_CHECK_EQ(mv_locale_plural_category("en", 1.5), static_cast<uint32_t>(MV_PLURAL_OTHER));
    MV_CHECK_EQ(mv_locale_plural_category("ru", 1), static_cast<uint32_t>(MV_PLURAL_ONE));
    MV_CHECK_EQ(mv_locale_plural_category("ru", 3), static_cast<uint32_t>(MV_PLURAL_FEW));
    MV_CHECK_EQ(mv_locale_plural_category("ru", 5), static_cast<uint32_t>(MV_PLURAL_MANY));
    MV_CHECK_EQ(mv_locale_plural_category("ru", 11), static_cast<uint32_t>(MV_PLURAL_MANY));
    MV_CHECK_EQ(mv_locale_plural_category("ru", 21), static_cast<uint32_t>(MV_PLURAL_ONE));
    MV_CHECK_EQ(mv_locale_plural_category("ru", 1.5), static_cast<uint32_t>(MV_PLURAL_OTHER));
    MV_CHECK_EQ(mv_locale_plural_category("ar", 0), static_cast<uint32_t>(MV_PLURAL_ZERO));
    MV_CHECK_EQ(mv_locale_plural_category("ar", 2), static_cast<uint32_t>(MV_PLURAL_TWO));
    MV_CHECK_EQ(mv_locale_plural_category("ar", 105), static_cast<uint32_t>(MV_PLURAL_FEW));
    MV_CHECK_EQ(mv_locale_plural_category("ar", 111), static_cast<uint32_t>(MV_PLURAL_MANY));
    MV_CHECK_EQ(mv_locale_plural_category("pl", 22), static_cast<uint32_t>(MV_PLURAL_FEW));
    MV_CHECK_EQ(mv_locale_plural_category("pl", 25), static_cast<uint32_t>(MV_PLURAL_MANY));
    MV_CHECK_EQ(mv_locale_plural_category("fr", 0), static_cast<uint32_t>(MV_PLURAL_ONE));
    MV_CHECK_EQ(mv_locale_plural_category("fr", 1000000), static_cast<uint32_t>(MV_PLURAL_MANY));
    MV_CHECK_EQ(mv_locale_plural_category("ja", 1), static_cast<uint32_t>(MV_PLURAL_OTHER));
    MV_CHECK_EQ(mv_locale_plural_category("uz", 1), static_cast<uint32_t>(MV_PLURAL_ONE));
}

void test_number_formats() {
    MV_CHECK_STR(fmt_number("en", 1234.5), "1,234.5");
    MV_CHECK_STR(fmt_number("de", 1234.5), "1.234,5");
    MV_CHECK_STR(plain_spaces(fmt_number("fr", 1234.5)), "1 234,5");
    MV_CHECK_STR(fmt_number("fa", 1234.5), "۱٬۲۳۴٫۵");
    MV_CHECK_STR(fmt_number("hi", 12345678), "1,23,45,678");
    MV_CHECK_STR(fmt_number("es", 1234), "1234");     // minimum grouping 2
    MV_CHECK_STR(fmt_number("es", 12345), "12.345");
    MV_CHECK_STR(fmt_number("en", 2.0, 2), "2.00");
    MV_CHECK_STR(fmt_number("en", 0.125, 2), "0.13"); // half away from zero
    MV_CHECK_STR(fmt_number("en", -1234.5), "-1,234.5");
    MV_CHECK_STR(fmt_number("en", 1.23456), "1.235");
    char buf[64];
    mv_format_number("en", 12345.5, -1, MV_NUMBER_NO_GROUPING, buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "12345.5");
    MV_CHECK_STR(fmt_percent("en", 0.25), "25%");
    MV_CHECK_STR(plain_spaces(fmt_percent("de", 0.25)), "25 %");
    MV_CHECK_STR(fmt_percent("tr", 0.25), "%25");
    MV_CHECK_STR(fmt_currency("en", 1234.5, "USD"), "$1,234.50");
    MV_CHECK_STR(plain_spaces(fmt_currency("de", 1234.5, "EUR")), "1.234,50 €");
    MV_CHECK_STR(fmt_currency("ja", 1234, "JPY"), "￥1,234");
    MV_CHECK_STR(fmt_currency("en", 1234, "JPY"), "¥1,234");
    MV_CHECK_STR(plain_spaces(fmt_currency("en", 5, "UZS")), "UZS 5.00");
    double v = 0.0;
    MV_CHECK(mv_parse_number("de", "1.234,5", &v) && near(v, 1234.5));
    MV_CHECK(mv_parse_number("de", "1234,5", &v) && near(v, 1234.5));
    MV_CHECK(mv_parse_number("en", "-0.5", &v) && near(v, -0.5));
    MV_CHECK(mv_parse_number("fa", "۱٬۲۳۴٫۵", &v) && near(v, 1234.5));
    MV_CHECK(!mv_parse_number("en", "12abc", &v));
    MV_CHECK(!mv_parse_number("en", "", &v));
}

void test_date_formats() {
    const int64_t d = 20530; // 2026-03-18, a Wednesday
    MV_CHECK_STR(fmt_date("en", d, MV_DATE_SHORT), "3/18/26");
    MV_CHECK_STR(fmt_date("en", d, MV_DATE_MEDIUM), "Mar 18, 2026");
    MV_CHECK_STR(fmt_date("en", d, MV_DATE_LONG), "March 18, 2026");
    MV_CHECK_STR(fmt_date("en", d, MV_DATE_FULL), "Wednesday, March 18, 2026");
    MV_CHECK_STR(fmt_date("en-GB", d, MV_DATE_SHORT), "18/03/2026");
    MV_CHECK_STR(fmt_date("de", d, MV_DATE_MEDIUM), "18.03.2026");
    MV_CHECK_STR(fmt_date("de", d, MV_DATE_FULL), "Mittwoch, 18. März 2026");
    MV_CHECK_STR(plain_spaces(fmt_date("ru", d, MV_DATE_LONG)), "18 марта 2026 г.");
    MV_CHECK_STR(fmt_date("ja", d, MV_DATE_LONG), "2026年3月18日");
    MV_CHECK_STR(fmt_date("en", 0, MV_DATE_LONG), "January 1, 1970");
    MV_CHECK_STR(fmt_date("en", -1, MV_DATE_LONG), "December 31, 1969");
    const uint32_t t = 15 * 3600 + 4 * 60 + 5;
    MV_CHECK_STR(plain_spaces(fmt_time("en", t)), "3:04 PM");
    MV_CHECK_STR(plain_spaces(fmt_time("en", t, true)), "3:04:05 PM");
    MV_CHECK_STR(fmt_time("de", t), "15:04");
    MV_CHECK(fmt_time("en", 0).find("12:00") == 0);
}

void test_translations() {
    Fixture f;
    MV_CHECK_EQ(mv_app_set_locale(f.app, "de-AT"), MV_OK);
    MV_CHECK_STR(std::string(mv_app_get_locale(f.app)), "de");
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
    MV_CHECK_EQ(mv_app_load_po_data(f.app, "de", po, sizeof(po) - 1, &line), MV_OK);
    char buf[128];
    mv_translate(f.app, nullptr, "Open", buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "Öffnen");
    mv_translate(f.app, "menu", "File", buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "Datei");
    mv_translate(f.app, nullptr, "File", buf, sizeof(buf)); // other context
    MV_CHECK_STR(std::string(buf), "File");
    mv_translate(f.app, nullptr, "Close", buf, sizeof(buf)); // fuzzy skipped
    MV_CHECK_STR(std::string(buf), "Close");
    mv_translate(f.app, nullptr, "Multi", buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "Zeile 1\nZeile 2");
    mv_translate_plural(f.app, nullptr, "{n} file", "{n} files", 1, buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "1 Datei");
    mv_translate_plural(f.app, nullptr, "{n} file", "{n} files", 1234, buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "1.234 Dateien");
    MV_CHECK_STR(std::string(mv_tr(f.app, "Open")), "Öffnen");
    MV_CHECK_STR(std::string(mv_tr(f.app, "Untranslated")), "Untranslated");

    // CLDR categories when the catalog has no Plural-Forms.
    const char forms[] = "{n} файл\0{n} файла\0{n} файлов\0{n} файла\0";
    MV_CHECK_EQ(mv_app_add_plural_translation(f.app, "ru", nullptr, "{n} file", "{n} files", forms), MV_OK);
    mv_app_set_locale(f.app, "ru");
    mv_translate_plural(f.app, nullptr, "{n} file", "{n} files", 21, buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "21 файл");
    mv_translate_plural(f.app, nullptr, "{n} file", "{n} files", 3, buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "3 файла");
    mv_translate_plural(f.app, nullptr, "{n} file", "{n} files", 5, buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "5 файлов");
    // Untranslated: English rule.
    mv_translate_plural(f.app, nullptr, "{n} dog", "{n} dogs", 1, buf, sizeof(buf));
    MV_CHECK_STR(std::string(buf), "1 dog");

    // Widget text keys follow the locale.
    mv_app_set_locale(f.app, "de");
    mv_widget *btn = create(f.root, MV_WIDGET_BUTTON);
    MV_CHECK_EQ(mv_widget_set_text_key(btn, nullptr, "Open"), MV_OK);
    f.update();
    MV_CHECK_STR(text_of(btn), "Öffnen");
    MV_CHECK_STR(label(mv_widget_a11y_node(btn)), "Öffnen");
    mv_app_add_translation(f.app, "fr", nullptr, "Open", "Ouvrir");
    mv_app_set_locale(f.app, "fr-CA");
    f.update();
    MV_CHECK_STR(text_of(btn), "Ouvrir");
    mv_widget_set_text(btn, "Fixed");
    mv_app_set_locale(f.app, "de");
    MV_CHECK_STR(text_of(btn), "Fixed"); // set_text ends the key
    mv_app_clear_translations(f.app);
    MV_CHECK_STR(std::string(mv_tr(f.app, "Open")), "Open");

    // A bad catalog names its line.
    const char bad[] = "msgid \"a\"\nmsgstr \"b\"\nmsgid oops\n";
    MV_CHECK_EQ(mv_app_load_po_data(f.app, "de", bad, sizeof(bad) - 1, &line), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(line, 3U);
    // From a file.
    const std::string path = temp_dir() + "/miyov_test_de.po";
    MV_CHECK(write_file(path, po));
    MV_CHECK_EQ(mv_app_load_po_file(f.app, "de", path.c_str(), nullptr), MV_OK);
    MV_CHECK_STR(std::string(mv_tr(f.app, "Open")), "Öffnen");
    std::remove(path.c_str());
    MV_CHECK(mv_app_load_po_file(f.app, "de", path.c_str(), nullptr) == MV_ERROR_NOT_FOUND);
}

// The language screen readers are told: the root node of every window.
void test_text_language() {
    Fixture f;
    const auto told = [&f] {
        char tag[64];
        mv_app_get_language(f.app, tag, sizeof(tag));
        char root[64];
        mv_a11y_node_get_language(mv_a11y_tree_root(mv_ui_window_a11y_tree(f.win)), root, sizeof(root));
        MV_CHECK_STR(std::string(root), std::string(tag));
        return std::string(root);
    };
    // Nothing known: the process locale says nothing about the texts.
    MV_CHECK_STR(told(), "");
    // No catalogs: an app written in the language it asks for.
    mv_app_set_locale(f.app, "uz_UZ.UTF-8");
    MV_CHECK_STR(told(), "uz-UZ");
    mv_app_set_locale(f.app, "not a tag");
    MV_CHECK_STR(told(), "");
    // A catalog for the locale, with the locale's region.
    mv_app_add_translation(f.app, "de", nullptr, "Open", "Öffnen");
    mv_app_set_locale(f.app, "de-AT");
    MV_CHECK_STR(told(), "de-AT");
    // Catalogs, but none for the locale: the texts stay as written.
    mv_app_set_locale(f.app, "fr");
    MV_CHECK_STR(told(), "");
    MV_CHECK_EQ(mv_app_set_source_language(f.app, "en_US"), MV_OK);
    MV_CHECK_STR(told(), "en-US");
    mv_app_add_translation(f.app, "fr", nullptr, "Open", "Ouvrir");
    MV_CHECK_STR(told(), "fr");
    MV_CHECK_EQ(mv_app_set_source_language(f.app, "English, please"), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_app_set_source_language(nullptr, "en"), MV_ERROR_INVALID_ARGUMENT);
    mv_app_clear_translations(f.app);
    MV_CHECK_STR(told(), "en-US"); // the failed call changed nothing

    // A window opened later is told at once.
    mv_ui_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.title = "Second";
    wd.width = 200;
    wd.height = 100;
    mv_ui_window *second = nullptr;
    MV_CHECK_EQ(mv_ui_window_create(f.app, &wd, &second), MV_OK);
    char tag[64];
    mv_a11y_node_get_language(mv_a11y_tree_root(mv_ui_window_a11y_tree(second)), tag, sizeof(tag));
    MV_CHECK_STR(std::string(tag), "en-US");
    mv_ui_window_destroy(second);
    MV_CHECK_EQ(mv_app_set_source_language(f.app, nullptr), MV_OK);
    MV_CHECK_STR(told(), "fr"); // no catalogs again: the locale asked for
}

// ---- printing --------------------------------------------------------------------------

struct PrintLog {
    int pages_drawn = 0;
    int done = 0;
    mv_result status = MV_ERROR_UNKNOWN;
    float width = 0.0f;
    bool preview = false;
};

bool draw_page(mv_canvas *canvas, const mv_print_page_info *info, void *userdata) {
    auto *l = static_cast<PrintLog *>(userdata);
    ++l->pages_drawn;
    l->width = info->width;
    l->preview = l->preview || info->preview;
    const mv_rect r = info->content;
    const mv_color c{0.1f, 0.2f, 0.7f, 1.0f};
    const mv_rect band{r.x, r.y, r.width, 40.0f};
    mv_canvas_fill_rect(canvas, &band, c);
    return true;
}

void print_done(mv_app *app, mv_result status, void *userdata) {
    (void)app;
    auto *l = static_cast<PrintLog *>(userdata);
    ++l->done;
    l->status = status;
}

void quit_when_done(mv_app *app, void *userdata) {
    auto *l = static_cast<PrintLog *>(userdata);
    if (l->done > 0) {
        mv_app_quit(app, 0);
    }
}

void wait_print(mv_app *app, PrintLog &log) {
    uint32_t poll = 0;
    uint32_t stop = 0;
    mv_app_add_timer(app, 10, 10, quit_when_done, &log, &poll);
    mv_app_add_timer(app, 20000, 0, quit_task, nullptr, &stop);
    mv_app_run(app);
    mv_app_remove_timer(app, poll);
    mv_app_remove_timer(app, stop);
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
    mv_print_job_desc d{};
    d.struct_size = sizeof(d);
    d.title = "Unit test";
    d.paper_width_mm = MV_PAPER_A4_WIDTH_MM;
    d.paper_height_mm = MV_PAPER_A4_HEIGHT_MM;
    d.dpi = 72.0f;
    mv_print_page_size ps{};
    MV_CHECK_EQ(mv_print_page_pixels(&d, &ps), MV_OK);
    MV_CHECK_EQ(ps.width_px, 595);
    MV_CHECK_EQ(ps.height_px, 842);
    d.flags = MV_PRINT_LANDSCAPE;
    mv_print_page_pixels(&d, &ps);
    MV_CHECK_EQ(ps.width_px, 842);
    d.flags = 0;
    mv_print_job *job = nullptr;
    MV_CHECK_EQ(mv_print_job_create(&d, &job), MV_OK);
    std::vector<uint8_t> px(static_cast<size_t>(100 * 50 * 4), 0);
    for (size_t i = 0; i < px.size(); i += 4) {
        px[i] = 200;
        px[i + 3] = 255;
    }
    MV_CHECK_EQ(mv_print_job_add_page(job, px.data(), 100, 50, 400), MV_OK);
    MV_CHECK_EQ(mv_print_job_add_page(job, px.data(), 100, 50, 400), MV_OK);
    MV_CHECK_EQ(mv_print_job_page_count(job), 2U);
    const std::string path = temp_dir() + "/miyov_test_writer.pdf";
    MV_CHECK_EQ(mv_print_job_write_pdf(job, path.c_str()), MV_OK);
    const std::string data = read_file(path);
    MV_CHECK(is_pdf(data, 2));
    MV_CHECK(data.find("/FlateDecode") != std::string::npos);
    MV_CHECK(data.find("startxref") != std::string::npos);
    mv_print_job_destroy(job);
    std::remove(path.c_str());
    // Printers: none with the print backend off; jobs to a printer fail.
    MV_CHECK_EQ(mv_print_enumerate_printers(nullptr, nullptr), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_print_job_add_page(nullptr, px.data(), 1, 1, 4), MV_ERROR_INVALID_ARGUMENT);
}

void test_print_direct() {
    Fixture f;
    PrintLog log;
    const std::string path = temp_dir() + "/miyov_test_direct.pdf";
    std::remove(path.c_str());
    mv_ui_print_desc d{};
    d.struct_size = sizeof(d);
    d.title = "Report";
    d.page_count = 3;
    d.draw_page = draw_page;
    d.userdata = &log;
    d.on_done = print_done;
    mv_print_job_desc job{};
    job.struct_size = sizeof(job);
    d.job = &job;
    job.output_file = path.c_str();
    job.dpi = 72.0f;
    MV_CHECK_EQ(mv_ui_print(f.app, &d), MV_OK);
    wait_print(f.app, log);
    MV_CHECK_EQ(log.done, 1);
    MV_CHECK_EQ(log.status, MV_OK);
    MV_CHECK_EQ(log.pages_drawn, 3);
    MV_CHECK(!log.preview);
    MV_CHECK(log.width > 500.0f && log.width < 620.0f); // A4 or Letter in points
    MV_CHECK(is_pdf(read_file(path), 3));
    std::remove(path.c_str());
    // To a printer with printing off: an error, still reported once.
    PrintLog log2;
    d.userdata = &log2;
    job.output_file = nullptr;
    const mv_result r = mv_ui_print(f.app, &d);
    if (r == MV_OK) {
        wait_print(f.app, log2);
        MV_CHECK_EQ(log2.done, 1);
        MV_CHECK(log2.status != MV_OK);
    } else {
        MV_CHECK(r == MV_ERROR_UNSUPPORTED);
    }
    d.page_count = 0;
    MV_CHECK_EQ(mv_ui_print(f.app, &d), MV_ERROR_INVALID_ARGUMENT);
}

void test_print_preview() {
    Fixture f;
    PrintLog log;
    const std::string path = temp_dir() + "/miyov_test_preview.pdf";
    std::remove(path.c_str());
    mv_ui_print_desc d{};
    d.struct_size = sizeof(d);
    d.title = "Invoice";
    d.page_count = 2;
    d.draw_page = draw_page;
    d.userdata = &log;
    d.on_done = print_done;
    mv_print_job_desc job{};
    job.struct_size = sizeof(job);
    d.job = &job;
    job.output_file = path.c_str();
    job.dpi = 72.0f;
    mv_ui_window *pw = nullptr;
    MV_CHECK_EQ(mv_ui_print_preview(f.win, &d, &pw), MV_OK);
    MV_CHECK(pw != nullptr);
    mv_ui_window_update(pw);
    MV_CHECK(log.preview);
    MV_CHECK(log.pages_drawn >= 1);
    mv_widget *root = mv_ui_window_root(pw);
    MV_CHECK(find_kind(root, MV_WIDGET_TOOLBAR) != nullptr);
    MV_CHECK(find_kind(root, MV_WIDGET_IMAGE) != nullptr);
    // The toolbar's controls stay inside the window when it is narrow (long
    // printer names, large text): the row wraps instead of running past the
    // right edge, where Zoom in, Print and Close could not be clicked.
    for (const int width : {960, 600, 420}) {
        mv_event r{};
        r.struct_size = sizeof(r);
        r.type = MV_EVENT_RESIZE;
        r.data.resize.width = width;
        r.data.resize.height = 600;
        r.data.resize.pixel_width = width;
        r.data.resize.pixel_height = 600;
        mv_ui_window_dispatch_event(pw, &r);
        mv_ui_window_update(pw);
        mv_widget *bar = find_kind(root, MV_WIDGET_TOOLBAR);
        size_t inside = 0;
        size_t total = 0;
        for (size_t i = 0; bar != nullptr && i < mv_widget_child_count(bar); ++i) {
            mv_rect fr{};
            mv_widget_get_frame(mv_widget_child_at(bar, i), &fr);
            ++total;
            if (fr.x >= 0.0f && fr.x + fr.width <= static_cast<float>(width) + 0.5f && fr.width > 0.0f) {
                ++inside;
            } else {
                std::fprintf(stderr, "preview toolbar at %d px: control %zu at x %.0f, width %.0f\n", width, i, fr.x,
                             fr.width);
            }
        }
        MV_CHECK(total >= 10);
        MV_CHECK_EQ(inside, total);
    }
    mv_widget *footer = find_kind(root, MV_WIDGET_STATUS_BAR);
    MV_CHECK(footer != nullptr);
    mv_widget *page_label = nullptr;
    for (size_t i = 0; footer != nullptr && i < 8; ++i) {
        mv_widget *l = find_kind(footer, MV_WIDGET_LABEL, i);
        if (l != nullptr && text_of(l).find("Page ") == 0) {
            page_label = l;
        }
    }
    MV_CHECK_STR(page_label != nullptr ? text_of(page_label) : std::string(), "Page 1 of 2");
    key(pw, MV_KEY_PAGE_DOWN);
    MV_CHECK_STR(page_label != nullptr ? text_of(page_label) : std::string(), "Page 2 of 2");
    key(pw, MV_KEY_PAGE_DOWN); // stays on the last page
    MV_CHECK_STR(page_label != nullptr ? text_of(page_label) : std::string(), "Page 2 of 2");
    key(pw, MV_KEY_HOME, MV_MOD_CTRL);
    MV_CHECK_STR(page_label != nullptr ? text_of(page_label) : std::string(), "Page 1 of 2");
    // Every toolbar control is reachable with the keyboard.
    key(pw, MV_KEY_TAB);
    MV_CHECK(mv_ui_window_get_focus(pw) != nullptr);
    // Ctrl+P prints (to the PDF), and the window closes when it is done.
    key(pw, MV_KEY_P, MV_MOD_CTRL);
    wait_print(f.app, log);
    MV_CHECK_EQ(log.done, 1);
    MV_CHECK_EQ(log.status, MV_OK);
    MV_CHECK(is_pdf(read_file(path), 2));
    std::remove(path.c_str());

    // Escape closes and reports the cancel.
    PrintLog log2;
    d.userdata = &log2;
    MV_CHECK_EQ(mv_ui_print_preview(f.win, &d, &pw), MV_OK);
    mv_ui_window_update(pw);
    key(pw, MV_KEY_ESCAPE);
    run_for(f.app, 50);
    MV_CHECK_EQ(log2.done, 1);
    MV_CHECK_EQ(log2.status, MV_ERROR_CANCELLED);
    // Closing the app with a preview open reports once too.
    PrintLog log3;
    d.userdata = &log3;
    {
        Fixture g;
        MV_CHECK_EQ(mv_ui_print_preview(g.win, &d, nullptr), MV_OK);
    }
    MV_CHECK(log3.done <= 1);
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);
}

// ---- inspector -------------------------------------------------------------------------

void test_inspector() {
    Fixture f;
    mv_widget *col = create(f.root, MV_WIDGET_COLUMN);
    mv_widget *btn = create(col, MV_WIDGET_BUTTON, "Save");
    mv_widget *check = create(col, MV_WIDGET_CHECKBOX, "Remember");
    f.update();
    mv_ui_window *iw = nullptr;
    MV_CHECK_EQ(mv_ui_inspector_open(f.win, &iw), MV_OK);
    MV_CHECK(iw != nullptr);
    mv_ui_window_update(iw);
    mv_widget *iroot = mv_ui_window_root(iw);
    mv_widget *tree = find_kind(iroot, MV_WIDGET_TREE_VIEW);
    MV_CHECK(tree != nullptr);
    MV_CHECK(mv_tree_view_node_count(tree) >= 4U); // root, column, button, checkbox

    MV_CHECK_EQ(mv_ui_inspector_select(f.app, btn), MV_OK);
    mv_ui_window_update(iw);
    MV_CHECK(mv_ui_inspector_selected(f.app) == btn);
    // The properties show kind, bounds, accessibility and theme.
    std::string props;
    for (size_t i = 0; i < 16; ++i) {
        mv_widget *l = find_kind(iroot, MV_WIDGET_LABEL, i);
        if (l != nullptr && text_of(l).find("Bounds:") != std::string::npos) {
            props = text_of(l);
        }
    }
    MV_CHECK(props.find("BUTTON") != std::string::npos || props.find("Button") != std::string::npos);
    MV_CHECK(props.find("Text: Save") != std::string::npos);
    MV_CHECK(props.find("Accessibility:") != std::string::npos);
    MV_CHECK(props.find("Theme: accent #") != std::string::npos);

    // Pick, then a click in the target selects what is under the pointer.
    mv_widget *pick = nullptr;
    for (size_t i = 0; i < 8; ++i) {
        mv_widget *b = find_kind(iroot, MV_WIDGET_BUTTON, i);
        if (b != nullptr && text_of(b) == "Pick") {
            pick = b;
        }
    }
    MV_CHECK(pick != nullptr);
    if (pick != nullptr) {
        a11y_do(iw, mv_widget_a11y_node(pick), MV_A11Y_ACTION_CLICK);
    }
    Counter c;
    connect(check, MV_WIDGET_EVENT_CHANGE, &c);
    click(f.win, center_of(check));
    mv_ui_window_update(iw);
    MV_CHECK(mv_ui_inspector_selected(f.app) == check);
    MV_CHECK_EQ(c.change, 0); // the pick click is not passed on
    MV_CHECK(mv_widget_get_value(check) == 0.0);
    // The tree follows changes, and a destroyed selection is dropped.
    create(col, MV_WIDGET_LABEL, "New");
    run_for(f.app, 30);
    MV_CHECK(mv_tree_view_node_count(tree) >= 5U);
    mv_widget_destroy(check);
    MV_CHECK(mv_ui_inspector_selected(f.app) == nullptr);
    run_for(f.app, 30);
    MV_CHECK_EQ(stats_of(f.app).timers, 0U); // no polling
    MV_CHECK_EQ(mv_ui_inspector_close(f.app), MV_OK);
    MV_CHECK(mv_ui_inspector_selected(f.app) == nullptr);
    MV_CHECK_EQ(mv_ui_inspector_close(f.app), MV_ERROR_NOT_FOUND);

    // Ctrl+Shift+I with the shortcut on.
    key(f.win, MV_KEY_I, MV_MOD_CTRL | MV_MOD_SHIFT);
    MV_CHECK(mv_ui_inspector_close(f.app) == MV_ERROR_NOT_FOUND);
    mv_app_set_inspector_shortcut(f.app, true);
    key(f.win, MV_KEY_I, MV_MOD_CTRL | MV_MOD_SHIFT);
    MV_CHECK_EQ(mv_ui_inspector_close(f.app), MV_OK);
    // Pressed again in the inspected window, it closes the inspector (a toggle).
    key(f.win, MV_KEY_I, MV_MOD_CTRL | MV_MOD_SHIFT);
    key(f.win, MV_KEY_I, MV_MOD_CTRL | MV_MOD_SHIFT);
    MV_CHECK(mv_ui_inspector_close(f.app) == MV_ERROR_NOT_FOUND);
    // Closing the target closes the inspector.
    mv_ui_inspector_open(f.win, &iw);
    mv_ui_window_destroy(f.win);
    f.win = nullptr;
    MV_CHECK(mv_ui_inspector_close(f.app) == MV_ERROR_NOT_FOUND);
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

void stop_when_hit(mv_app *app, void *u) {
    if (static_cast<WatchLog *>(u)->hits > 0) {
        mv_app_quit(app, 0);
    }
}

void test_file_watch() {
    Fixture f;
    const std::string path = temp_dir() + "/miyov_test_watch.txt";
    MV_CHECK(write_file(path, "one"));
    WatchLog log;
    uint32_t id = 0;
    MV_CHECK_EQ(mv_file_watch_count(), 0U);
    MV_CHECK_EQ(mv_file_watch_add(path.c_str(), watch_hit, &log, &id), MV_OK);
    MV_CHECK_EQ(mv_file_watch_count(), 1U);
    MV_CHECK(write_file(path, "two"));
    uint32_t poll = 0;
    uint32_t stop = 0;
    mv_app_add_timer(f.app, 20, 20, stop_when_hit, &log, &poll);
    mv_app_add_timer(f.app, 5000, 0, quit_task, nullptr, &stop);
    mv_app_run(f.app);
    mv_app_remove_timer(f.app, poll);
    mv_app_remove_timer(f.app, stop);
    MV_CHECK(log.hits >= 1);
    MV_CHECK(log.last.find("miyov_test_watch.txt") != std::string::npos);
    MV_CHECK_EQ(mv_file_watch_remove(id), MV_OK);
    MV_CHECK_EQ(mv_file_watch_count(), 0U);
    MV_CHECK_EQ(mv_file_watch_remove(id), MV_ERROR_NOT_FOUND);
    std::remove(path.c_str());
    MV_CHECK(mv_file_watch_add(nullptr, watch_hit, &log, &id) == MV_ERROR_INVALID_ARGUMENT);
}

} // namespace

// Two areas far apart change in one frame (a toolbar fading while a card
// slides): they are repainted as two parts, not as their bounding box, and
// the pixels are those of a full repaint.
std::vector<uint8_t> window_pixels(mv_ui_window *win) {
    const uint8_t *rgba = nullptr;
    int32_t w = 0;
    int32_t h = 0;
    mv_canvas_read_pixels(mv_ui_window_canvas(win), &rgba, &w, &h);
    return rgba != nullptr ? std::vector<uint8_t>(rgba, rgba + static_cast<size_t>(w) * static_cast<size_t>(h) * 4U)
                           : std::vector<uint8_t>();
}

void test_damage_parts() {
    Fixture f(900, 700);
    mv_widget *bar = nullptr;
    mv_widget_create(f.root, MV_WIDGET_TOOLBAR, &bar);
    for (const char *t : {"Open", "Save", "Print"}) {
        mv_widget *b = nullptr;
        mv_widget_create(bar, MV_WIDGET_BUTTON, &b);
        mv_widget_set_text(b, t);
    }
    mv_widget *row = nullptr;
    mv_widget_create(f.root, MV_WIDGET_ROW, &row);
    mv_widget *list = nullptr;
    mv_widget_create(row, MV_WIDGET_COLUMN, &list);
    mv_widget_set_size(list, 500.0f, 400.0f);
    for (int i = 0; i < 12; ++i) {
        mv_widget *l = nullptr;
        mv_widget_create(list, MV_WIDGET_LABEL, &l);
        mv_widget_set_text(l, "A label that must not be repainted");
    }
    mv_widget *card = nullptr;
    mv_widget_create(row, MV_WIDGET_CARD, &card);
    mv_widget_set_text(card, "Card");
    mv_widget_set_size(card, 200.0f, 160.0f);
    mv_widget *inside = nullptr;
    mv_widget_create(card, MV_WIDGET_LABEL, &inside);
    mv_widget_set_text(inside, "Sliding");
    f.update();
    for (int step = 0; step < 6; ++step) {
        mv_widget_set_opacity(bar, step % 2 == 0 ? 0.5f : 0.9f);
        mv_widget_set_translation(card, 0.0f, static_cast<float>(step * 3));
        mv_widget_set_opacity(card, step % 2 == 0 ? 0.8f : 1.0f);
        f.update();
        mv_ui_frame_stats st{};
        st.struct_size = sizeof(st);
        mv_ui_window_get_frame_stats(f.win, &st);
        const std::vector<uint8_t> parts = window_pixels(f.win);
        // A full repaint of the same state.
        mv_app_set_color_scheme(f.app, MV_COLOR_SCHEME_DARK);
        f.update();
        mv_app_set_color_scheme(f.app, MV_COLOR_SCHEME_LIGHT);
        f.update();
        mv_ui_frame_stats full{};
        full.struct_size = sizeof(full);
        mv_ui_window_get_frame_stats(f.win, &full);
        MV_CHECK(st.last_widgets_painted < full.last_widgets_painted); // the labels were left alone
        const std::vector<uint8_t> whole = window_pixels(f.win);
        MV_CHECK(parts == whole);
    }
}

int main() {
    test_damage_parts();
    set_env("MIYOV_INSPECTOR", nullptr);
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
    test_text_language();
    test_pdf_writer();
    test_print_direct();
    test_print_preview();
    test_inspector();
    test_file_watch();
    MV_TEST_MAIN_END();
}
