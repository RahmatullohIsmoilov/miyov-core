// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// The frame clock: animations run at the screen's refresh rate (120 Hz here,
// by MIYOV_REFRESH_RATE), sleep through delays and stop when they end, and
// mv_wait_events_ns() is precise enough for that. Uses only public headers.

#include "ui_test_helpers.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

using namespace mv_ui_test;

namespace {

using SteadyClock = std::chrono::steady_clock;

constexpr int kAttempts = 5; // busy test machines stall now and then

double ms_since(SteadyClock::time_point t) {
    return std::chrono::duration<double, std::milli>(SteadyClock::now() - t).count();
}

void test_waits() {
    // 2 ms: with Windows' ordinary timers this would take up to 16 ms.
    double median = 0.0;
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
        std::vector<double> took;
        for (int i = 0; i < 31; ++i) {
            const auto t0 = SteadyClock::now();
            MV_CHECK(mv_wait_events_ns(2000000U));
            took.push_back(ms_since(t0));
        }
        std::sort(took.begin(), took.end());
        median = took[took.size() / 2];
        if (median < 4.0) {
            break;
        }
    }
    std::printf("a wait of 2 ms takes %.2f ms\n", median);
    MV_CHECK(median > 1.9 && median < 4.0);
}

struct Run {
    uint64_t frames = 0;
    double took_ms = 0.0;
};

// Steps the app until its animations ended.
Run run_animations(mv_app *app) {
    const uint64_t before = stats_of(app).animation_frames;
    const auto t0 = SteadyClock::now();
    int32_t code = 0;
    while (stats_of(app).animations > 0U && ms_since(t0) < 10000.0) {
        MV_CHECK(mv_app_step(app, 1000, &code));
    }
    return {stats_of(app).animation_frames - before, ms_since(t0)};
}

void test_rate(Fixture &f, mv_widget *w) {
    MV_CHECK(std::fabs(mv_window_get_refresh_rate(mv_ui_window_native(f.win)) - 120.0) < 1e-6);
    // 500 ms at 120 Hz: 60 frames and the one that ends it (62 Hz: 32).
    Run r;
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
        MV_CHECK_EQ(mv_widget_animate(w, MV_ANIMATE_OPACITY, attempt % 2 == 0 ? 0.0 : 1.0, 500, MV_EASE_LINEAR, nullptr),
                    MV_OK);
        r = run_animations(f.app);
        MV_CHECK(r.frames <= 62U + static_cast<uint64_t>(std::max(0.0, r.took_ms - 500.0) / 8.0));
        if (r.frames >= 50U) {
            break;
        }
    }
    std::printf("500 ms at 120 Hz: %llu frames in %.1f ms\n", static_cast<unsigned long long>(r.frames), r.took_ms);
    MV_CHECK(r.frames >= 50U);
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);
}

void test_delay(Fixture &f, mv_widget *w) {
    // Nothing to draw during the delay, so nothing wakes up.
    mv_animation_desc d{};
    d.struct_size = sizeof(d);
    d.property = MV_ANIMATE_OPACITY;
    d.widget = w;
    d.from = 0.0;
    d.to = 1.0;
    d.duration_ms = 20;
    d.delay_ms = 400;
    d.easing = MV_EASE_LINEAR;
    MV_CHECK_EQ(mv_animation_start(f.app, &d, nullptr), MV_OK);
    const Run r = run_animations(f.app);
    std::printf("400 ms delay and 20 ms: %llu frames in %.1f ms\n", static_cast<unsigned long long>(r.frames),
                r.took_ms);
    MV_CHECK(r.took_ms >= 419.0);
    MV_CHECK(r.frames <= 6U);

    // An animation without a delay does not wait for the sleeping one.
    d.delay_ms = 2000;
    uint32_t sleeping = 0;
    MV_CHECK_EQ(mv_animation_start(f.app, &d, &sleeping), MV_OK);
    int32_t code = 0;
    const auto t0 = SteadyClock::now();
    while (ms_since(t0) < 50.0) {
        MV_CHECK(mv_app_step(f.app, 10, &code));
    }
    uint32_t moving = 0;
    const auto t1 = SteadyClock::now();
    MV_CHECK_EQ(mv_widget_animate(f.root, MV_ANIMATE_OPACITY, 0.5, 50, MV_EASE_LINEAR, &moving), MV_OK);
    while (mv_animation_is_running(f.app, moving) && ms_since(t1) < 10000.0) {
        MV_CHECK(mv_app_step(f.app, 1000, &code));
    }
    MV_CHECK(ms_since(t1) < 1500.0);
    MV_CHECK(mv_animation_is_running(f.app, sleeping));
    MV_CHECK_EQ(mv_animation_cancel(f.app, sleeping, false), MV_OK);
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);
}

} // namespace

int main() {
    set_env("MIYOV_REFRESH_RATE", "120");
    {
        Fixture f(400, 300, "miyov_test_frame_clock");
        mv_widget *w = create(f.root, MV_WIDGET_BUTTON, "Fade me");
        MV_CHECK_EQ(mv_app_set_animations(f.app, MV_ANIMATIONS_ON), MV_OK);
        f.update();
        run_for(f.app, 50);
        test_waits();
        test_rate(f, w);
        test_delay(f, w);
    }
    MV_TEST_MAIN_END();
}
