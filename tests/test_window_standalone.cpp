// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Links ONLY miyov-window (+ miyov-base). Verifies the caller-owned event
// loop, damage coalescing, close semantics, cross-thread wakeups, the
// default custom-chrome hit test (8 resize edges, drag regions, caption
// buttons), window state and logical vs physical DPI mapping.
//
// Runs on the headless backend. CTest runs it twice: at 100% and with
// MIYOV_SCALE=1.5 to check hitboxes and damage at 150%.

#include "mv_test.hpp"

#include <miyov/window.h>

#include <chrono>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

namespace {

struct Recorder {
    std::vector<mv_event> events;
};

bool record(const mv_event *ev, void *userdata) {
    static_cast<Recorder *>(userdata)->events.push_back(*ev);
    return true;
}

float test_scale() {
#if defined(_MSC_VER)
    char *v = nullptr;
    size_t length = 0;
    float scale = 1.0f;
    if (_dupenv_s(&v, &length, "MIYOV_SCALE") == 0 && v != nullptr) {
        scale = std::strtof(v, nullptr);
    }
    std::free(v);
    return scale;
#else
    const char *v = std::getenv("MIYOV_SCALE");
    return v != nullptr ? std::strtof(v, nullptr) : 1.0f;
#endif
}

int32_t phys(float logical) { return static_cast<int32_t>(std::lround(logical * test_scale())); }

mv_window_desc make_desc(int32_t w, int32_t h) {
    mv_window_desc d{};
    d.struct_size = sizeof(d);
    d.title = "test";
    d.width = w;
    d.height = h;
    d.flags = MV_WINDOW_BORDERLESS | MV_WINDOW_RESIZABLE;
    d.chrome = MV_CHROME_WIN11;
    return d;
}

void test_invalid_args() {
    mv_window *w = nullptr;
    MV_CHECK_EQ(mv_window_create(nullptr, &w), MV_ERROR_INVALID_ARGUMENT);
    mv_window_desc d = make_desc(0, 10);
    MV_CHECK_EQ(mv_window_create(&d, &w), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK(w == nullptr);
    d = make_desc(10, 10);
    d.struct_size = 4; // too small: older/foreign ABI
    MV_CHECK_EQ(mv_window_create(&d, &w), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_window_invalidate_rect(nullptr, nullptr), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK(!mv_poll_events()); // no windows -> loop ends
    MV_CHECK(!mv_wait_events(MV_WAIT_FOREVER)); // must not block with no windows
}

void test_event_flow() {
    mv_window *w = nullptr;
    const mv_window_desc d = make_desc(320, 200);
    MV_CHECK_EQ(mv_window_create(&d, &w), MV_OK);
    MV_CHECK(w != nullptr);
    Recorder rec;
    MV_CHECK_EQ(mv_window_set_event_callback(w, record, &rec), MV_OK);
    MV_CHECK_EQ(mv_window_open_count(), 1U);

    // First poll: initial resize + full paint.
    MV_CHECK(mv_poll_events());
    MV_CHECK_EQ(rec.events.size(), 2U);
    if (rec.events.size() == 2U) {
        MV_CHECK_EQ(rec.events[0].type, static_cast<uint32_t>(MV_EVENT_RESIZE));
        MV_CHECK_EQ(rec.events[0].data.resize.width, 320);
        MV_CHECK_EQ(rec.events[1].type, static_cast<uint32_t>(MV_EVENT_PAINT));
        MV_CHECK_EQ(rec.events[1].data.paint.damage.width, phys(320));
        MV_CHECK_EQ(rec.events[1].data.paint.damage.height, phys(200));
    }

    // Idle: nothing invalidated -> no events, and a timed wait returns.
    rec.events.clear();
    MV_CHECK(mv_wait_events(5));
    MV_CHECK(rec.events.empty());

    // Two invalidations coalesce into one paint with the union damage.
    const mv_rect a{10.0f, 10.0f, 20.0f, 20.0f};
    const mv_rect b{50.0f, 40.0f, 10.0f, 10.0f};
    MV_CHECK_EQ(mv_window_invalidate_rect(w, &a), MV_OK);
    MV_CHECK_EQ(mv_window_invalidate_rect(w, &b), MV_OK);
    MV_CHECK(mv_poll_events());
    MV_CHECK_EQ(rec.events.size(), 1U);
    if (rec.events.size() == 1U) {
        const mv_irect &dmg = rec.events[0].data.paint.damage;
        MV_CHECK_EQ(dmg.x, phys(10));
        MV_CHECK_EQ(dmg.y, phys(10));
        MV_CHECK_EQ(dmg.width, phys(50));
        MV_CHECK_EQ(dmg.height, phys(40));
    }

    // Out-of-bounds damage is clipped to the window.
    rec.events.clear();
    const mv_rect big{-100.0f, -100.0f, 10000.0f, 10000.0f};
    MV_CHECK_EQ(mv_window_invalidate_rect(w, &big), MV_OK);
    MV_CHECK(mv_poll_events());
    if (rec.events.size() == 1U) {
        MV_CHECK_EQ(rec.events[0].data.paint.damage.width, phys(320));
    }

    // A background thread wakes a blocked wait via invalidation.
    rec.events.clear();
    std::thread waker([w] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        mv_window_invalidate_rect(w, nullptr);
    });
    MV_CHECK(mv_wait_events(MV_WAIT_FOREVER));
    waker.join();
    MV_CHECK_EQ(rec.events.size(), 1U);

    // Explicit wakeup without events.
    rec.events.clear();
    std::thread pinger([] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        mv_wake_event_loop();
    });
    MV_CHECK(mv_wait_events(MV_WAIT_FOREVER));
    pinger.join();
    MV_CHECK(rec.events.empty());

    // Close: event delivered, loop ends, further invalidation rejected.
    rec.events.clear();
    MV_CHECK_EQ(mv_window_request_close(w), MV_OK);
    MV_CHECK(!mv_poll_events());
    MV_CHECK_EQ(rec.events.size(), 1U);
    if (!rec.events.empty()) {
        MV_CHECK_EQ(rec.events[0].type, static_cast<uint32_t>(MV_EVENT_CLOSE_REQUESTED));
    }
    MV_CHECK(mv_window_is_closed(w));
    MV_CHECK_EQ(mv_window_invalidate_rect(w, nullptr), MV_ERROR_INVALID_STATE);
    MV_CHECK_EQ(mv_window_open_count(), 0U);

    mv_surface_desc s{};
    s.struct_size = sizeof(s);
    MV_CHECK_EQ(mv_window_get_surface(w, &s), MV_OK);
    MV_CHECK_EQ(s.kind, static_cast<uint32_t>(MV_SURFACE_HEADLESS));
    MV_CHECK_EQ(s.pixel_width, phys(320));
    mv_window_destroy(w);
}


void test_hit_test_and_state() {
    mv_window *w = nullptr;
    const mv_window_desc d = make_desc(400, 300);
    MV_CHECK_EQ(mv_window_create(&d, &w), MV_OK);
    MV_CHECK(std::strcmp(mv_window_backend_name(), "headless") == 0);
    Recorder rec;
    MV_CHECK_EQ(mv_window_set_event_callback(w, record, &rec), MV_OK);
    MV_CHECK(mv_poll_events());

    // Logical size is what the caller asked for; physical follows the scale.
    const float scale = test_scale();
    MV_CHECK(std::fabs(mv_window_get_dpi_scale(w) - scale) < 1e-4f);
    int32_t lw = 0;
    int32_t lh = 0;
    int32_t pw = 0;
    int32_t ph = 0;
    MV_CHECK_EQ(mv_window_get_size(w, &lw, &lh), MV_OK);
    MV_CHECK_EQ(mv_window_get_pixel_size(w, &pw, &ph), MV_OK);
    MV_CHECK_EQ(lw, 400);
    MV_CHECK_EQ(lh, 300);
    MV_CHECK_EQ(pw, phys(400));
    MV_CHECK_EQ(ph, phys(300));
    // Headless windows are nowhere on screen: unknown, not (0, 0).
    mv_irect client{1, 2, 3, 4};
    mv_irect frame{1, 2, 3, 4};
    MV_CHECK_EQ(mv_window_get_screen_bounds(w, &client, &frame), MV_ERROR_UNSUPPORTED);
    MV_CHECK(client.x == 0 && client.y == 0 && client.width == 0 && client.height == 0);
    MV_CHECK(frame.x == 0 && frame.y == 0 && frame.width == 0 && frame.height == 0);
    MV_CHECK_EQ(mv_window_get_screen_bounds(nullptr, &client, &frame), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK(std::none_of(rec.events.begin(), rec.events.end(),
                          [](const mv_event &e) { return e.type == MV_EVENT_MOVE; }));
    mv_surface_desc s{};
    s.struct_size = sizeof(s);
    MV_CHECK_EQ(mv_window_get_surface(w, &s), MV_OK);
    MV_CHECK_EQ(s.pixel_width, pw);
    MV_CHECK(std::fabs(s.dpi_scale - scale) < 1e-4f);
    if (!rec.events.empty()) {
        MV_CHECK_EQ(rec.events[0].data.resize.width, 400);
        MV_CHECK_EQ(rec.events[0].data.resize.pixel_width, pw);
    }

    // Logical invalidation becomes physical damage (rounded outwards).
    rec.events.clear();
    const mv_rect r{10.0f, 20.0f, 30.0f, 40.0f};
    MV_CHECK_EQ(mv_window_invalidate_rect(w, &r), MV_OK);
    MV_CHECK(mv_poll_events());
    MV_CHECK_EQ(rec.events.size(), 1U);
    if (rec.events.size() == 1U) {
        const mv_irect &dmg = rec.events[0].data.paint.damage;
        MV_CHECK(dmg.x <= phys(10.0f) && dmg.y <= phys(20.0f));
        MV_CHECK(dmg.x + dmg.width >= phys(40.0f) && dmg.y + dmg.height >= phys(60.0f));
        MV_CHECK(dmg.width <= phys(30.0f) + 2 && dmg.height <= phys(40.0f) + 2);
    }

    // Default hit test, logical coordinates: 8 resize edges with the border,
    // corners reaching 2x the border along each edge.
    MV_CHECK_EQ(mv_window_set_resize_border(w, 8.0f), MV_OK);
    MV_CHECK_EQ(mv_window_set_resize_border(w, -1.0f), MV_ERROR_INVALID_ARGUMENT);
    auto hit = [w](float x, float y) { return mv_window_default_hit_test(w, mv_point{x, y}); };
    MV_CHECK_EQ(hit(1, 1), static_cast<uint32_t>(MV_HIT_TOP_LEFT));
    MV_CHECK_EQ(hit(12, 1), static_cast<uint32_t>(MV_HIT_TOP_LEFT)); // corner zone
    MV_CHECK_EQ(hit(200, 1), static_cast<uint32_t>(MV_HIT_TOP));
    MV_CHECK_EQ(hit(398, 1), static_cast<uint32_t>(MV_HIT_TOP_RIGHT));
    MV_CHECK_EQ(hit(1, 150), static_cast<uint32_t>(MV_HIT_LEFT));
    MV_CHECK_EQ(hit(399, 150), static_cast<uint32_t>(MV_HIT_RIGHT));
    MV_CHECK_EQ(hit(1, 299), static_cast<uint32_t>(MV_HIT_BOTTOM_LEFT));
    MV_CHECK_EQ(hit(200, 299), static_cast<uint32_t>(MV_HIT_BOTTOM));
    MV_CHECK_EQ(hit(399, 299), static_cast<uint32_t>(MV_HIT_BOTTOM_RIGHT));
    MV_CHECK_EQ(hit(8, 150), static_cast<uint32_t>(MV_HIT_CLIENT)); // just inside the band
    MV_CHECK_EQ(hit(200, 20), static_cast<uint32_t>(MV_HIT_CLIENT));

    // Drag regions: caption inside them, edges still win at the border.
    const mv_rect title{0.0f, 0.0f, 400.0f, 40.0f};
    MV_CHECK_EQ(mv_window_set_drag_regions(w, &title, 1), MV_OK);
    MV_CHECK_EQ(hit(200, 20), static_cast<uint32_t>(MV_HIT_CAPTION));
    MV_CHECK_EQ(hit(200, 2), static_cast<uint32_t>(MV_HIT_TOP));
    MV_CHECK_EQ(hit(200, 60), static_cast<uint32_t>(MV_HIT_CLIENT));
    MV_CHECK_EQ(mv_window_set_drag_regions(w, nullptr, 1), MV_ERROR_INVALID_ARGUMENT);
    std::vector<mv_rect> many(65, title);
    MV_CHECK_EQ(mv_window_set_drag_regions(w, many.data(), 65), MV_ERROR_LIMIT_REACHED);
    MV_CHECK_EQ(hit(200, 20), static_cast<uint32_t>(MV_HIT_CAPTION)); // unchanged on error

    // Maximized windows have no resize edges.
    rec.events.clear();
    MV_CHECK_EQ(mv_window_maximize(w), MV_OK);
    MV_CHECK(mv_poll_events());
    MV_CHECK(mv_window_is_maximized(w));
    bool saw_state = false;
    for (const mv_event &ev : rec.events) {
        if (ev.type == MV_EVENT_WINDOW_STATE) {
            saw_state = ev.data.state.maximized && !ev.data.state.minimized;
        }
    }
    MV_CHECK(saw_state);
    MV_CHECK_EQ(hit(200, 2), static_cast<uint32_t>(MV_HIT_CAPTION));
    MV_CHECK_EQ(hit(1, 150), static_cast<uint32_t>(MV_HIT_CLIENT));
    MV_CHECK_EQ(mv_window_restore(w), MV_OK);
    MV_CHECK(mv_poll_events());
    MV_CHECK(!mv_window_is_maximized(w));
    MV_CHECK_EQ(hit(200, 2), static_cast<uint32_t>(MV_HIT_TOP));
    MV_CHECK_EQ(mv_window_set_drag_regions(w, nullptr, 0), MV_OK); // clear
    MV_CHECK_EQ(hit(200, 20), static_cast<uint32_t>(MV_HIT_CLIENT));
    MV_CHECK(mv_window_is_focused(w)); // headless windows start focused
    MV_CHECK_EQ(mv_window_show(w), MV_OK);
    // Headless windows cannot be activated: there is no window system to ask.
    MV_CHECK_EQ(mv_window_activate(w), MV_ERROR_UNSUPPORTED);
    MV_CHECK_EQ(mv_window_activate(nullptr), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_window_set_title(w, "renamed"), MV_OK);
    MV_CHECK_EQ(mv_window_set_chrome(w, MV_CHROME_MACOS), MV_OK);
    MV_CHECK_EQ(mv_window_set_chrome(w, 99U), MV_ERROR_INVALID_ARGUMENT);

    mv_window_destroy(w);
    MV_CHECK_EQ(mv_window_open_count(), 0U);
}

// A custom hit test replaces the default; out-of-range answers are ignored.
uint32_t traffic_lights(mv_window *window, mv_point p, void *) {
    if (p.y < 30.0f && p.x < 20.0f) {
        return MV_HIT_CLOSE;
    }
    if (p.y < 30.0f && p.x < 40.0f) {
        return 999U;
    }
    return mv_window_default_hit_test(window, p);
}

void test_non_resizable() {
    mv_window_desc d = make_desc(200, 100);
    d.flags = MV_WINDOW_BORDERLESS; // not resizable
    mv_window *w = nullptr;
    MV_CHECK_EQ(mv_window_create(&d, &w), MV_OK);
    MV_CHECK_EQ(mv_window_default_hit_test(w, mv_point{0, 0}), static_cast<uint32_t>(MV_HIT_CLIENT));
    MV_CHECK_EQ(mv_window_set_hit_test_callback(w, traffic_lights, nullptr), MV_OK);
    MV_CHECK_EQ(mv_window_default_hit_test(nullptr, mv_point{0, 0}),
                static_cast<uint32_t>(MV_HIT_CLIENT));
    mv_window_destroy(w);
}

// Destroying a window from inside its own callback must be safe.
bool destroy_on_paint(const mv_event *ev, void *) {
    if (ev->type == MV_EVENT_PAINT) {
        mv_window_destroy(ev->window);
    }
    return true;
}

void test_destroy_in_callback() {
    mv_window *w = nullptr;
    const mv_window_desc d = make_desc(64, 64);
    MV_CHECK_EQ(mv_window_create(&d, &w), MV_OK);
    mv_window_set_event_callback(w, destroy_on_paint, nullptr);
    MV_CHECK(!mv_poll_events());
    MV_CHECK_EQ(mv_window_open_count(), 0U);
}

} // namespace

int main() {
    MV_CHECK(mv_api_version_compatible(MV_API_VERSION));
    test_invalid_args();
    test_event_flow();
    test_hit_test_and_state();
    test_non_resizable();
    test_destroy_in_callback();
    MV_TEST_MAIN_END();
}
