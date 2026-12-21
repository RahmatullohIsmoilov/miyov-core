// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Links ONLY vexel-window (+ vexel-base). Verifies the caller-owned event
// loop, damage coalescing, close semantics, cross-thread wakeups, the
// default custom-chrome hit test (8 resize edges, drag regions, caption
// buttons), window state and logical vs physical DPI mapping.
//
// Runs on the headless backend. CTest runs it twice: at 100% and with
// VEXEL_SCALE=1.5 to check hitboxes and damage at 150%.

#include "vx_test.hpp"

#include <vexel/window.h>

#include <chrono>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

namespace {

struct Recorder {
    std::vector<vx_event> events;
};

bool record(const vx_event *ev, void *userdata) {
    static_cast<Recorder *>(userdata)->events.push_back(*ev);
    return true;
}

float test_scale() {
#if defined(_MSC_VER)
    char *v = nullptr;
    size_t length = 0;
    float scale = 1.0f;
    if (_dupenv_s(&v, &length, "VEXEL_SCALE") == 0 && v != nullptr) {
        scale = std::strtof(v, nullptr);
    }
    std::free(v);
    return scale;
#else
    const char *v = std::getenv("VEXEL_SCALE");
    return v != nullptr ? std::strtof(v, nullptr) : 1.0f;
#endif
}

int32_t phys(float logical) { return static_cast<int32_t>(std::lround(logical * test_scale())); }

vx_window_desc make_desc(int32_t w, int32_t h) {
    vx_window_desc d{};
    d.struct_size = sizeof(d);
    d.title = "test";
    d.width = w;
    d.height = h;
    d.flags = VX_WINDOW_BORDERLESS | VX_WINDOW_RESIZABLE;
    d.chrome = VX_CHROME_WIN11;
    return d;
}

void test_invalid_args() {
    vx_window *w = nullptr;
    VX_CHECK_EQ(vx_window_create(nullptr, &w), VX_ERROR_INVALID_ARGUMENT);
    vx_window_desc d = make_desc(0, 10);
    VX_CHECK_EQ(vx_window_create(&d, &w), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK(w == nullptr);
    d = make_desc(10, 10);
    d.struct_size = 4; // too small: older/foreign ABI
    VX_CHECK_EQ(vx_window_create(&d, &w), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_window_invalidate_rect(nullptr, nullptr), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK(!vx_poll_events()); // no windows -> loop ends
    VX_CHECK(!vx_wait_events(VX_WAIT_FOREVER)); // must not block with no windows
}

void test_event_flow() {
    vx_window *w = nullptr;
    const vx_window_desc d = make_desc(320, 200);
    VX_CHECK_EQ(vx_window_create(&d, &w), VX_OK);
    VX_CHECK(w != nullptr);
    Recorder rec;
    VX_CHECK_EQ(vx_window_set_event_callback(w, record, &rec), VX_OK);
    VX_CHECK_EQ(vx_window_open_count(), 1U);

    // First poll: initial resize + full paint.
    VX_CHECK(vx_poll_events());
    VX_CHECK_EQ(rec.events.size(), 2U);
    if (rec.events.size() == 2U) {
        VX_CHECK_EQ(rec.events[0].type, static_cast<uint32_t>(VX_EVENT_RESIZE));
        VX_CHECK_EQ(rec.events[0].data.resize.width, 320);
        VX_CHECK_EQ(rec.events[1].type, static_cast<uint32_t>(VX_EVENT_PAINT));
        VX_CHECK_EQ(rec.events[1].data.paint.damage.width, phys(320));
        VX_CHECK_EQ(rec.events[1].data.paint.damage.height, phys(200));
    }

    // Idle: nothing invalidated -> no events, and a timed wait returns.
    rec.events.clear();
    VX_CHECK(vx_wait_events(5));
    VX_CHECK(rec.events.empty());

    // Two invalidations coalesce into one paint with the union damage.
    const vx_rect a{10.0f, 10.0f, 20.0f, 20.0f};
    const vx_rect b{50.0f, 40.0f, 10.0f, 10.0f};
    VX_CHECK_EQ(vx_window_invalidate_rect(w, &a), VX_OK);
    VX_CHECK_EQ(vx_window_invalidate_rect(w, &b), VX_OK);
    VX_CHECK(vx_poll_events());
    VX_CHECK_EQ(rec.events.size(), 1U);
    if (rec.events.size() == 1U) {
        const vx_irect &dmg = rec.events[0].data.paint.damage;
        VX_CHECK_EQ(dmg.x, phys(10));
        VX_CHECK_EQ(dmg.y, phys(10));
        VX_CHECK_EQ(dmg.width, phys(50));
        VX_CHECK_EQ(dmg.height, phys(40));
    }

    // Out-of-bounds damage is clipped to the window.
    rec.events.clear();
    const vx_rect big{-100.0f, -100.0f, 10000.0f, 10000.0f};
    VX_CHECK_EQ(vx_window_invalidate_rect(w, &big), VX_OK);
    VX_CHECK(vx_poll_events());
    if (rec.events.size() == 1U) {
        VX_CHECK_EQ(rec.events[0].data.paint.damage.width, phys(320));
    }

    // A background thread wakes a blocked wait via invalidation.
    rec.events.clear();
    std::thread waker([w] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        vx_window_invalidate_rect(w, nullptr);
    });
    VX_CHECK(vx_wait_events(VX_WAIT_FOREVER));
    waker.join();
    VX_CHECK_EQ(rec.events.size(), 1U);

    // Explicit wakeup without events.
    rec.events.clear();
    std::thread pinger([] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        vx_wake_event_loop();
    });
    VX_CHECK(vx_wait_events(VX_WAIT_FOREVER));
    pinger.join();
    VX_CHECK(rec.events.empty());

    // Close: event delivered, loop ends, further invalidation rejected.
    rec.events.clear();
    VX_CHECK_EQ(vx_window_request_close(w), VX_OK);
    VX_CHECK(!vx_poll_events());
    VX_CHECK_EQ(rec.events.size(), 1U);
    if (!rec.events.empty()) {
        VX_CHECK_EQ(rec.events[0].type, static_cast<uint32_t>(VX_EVENT_CLOSE_REQUESTED));
    }
    VX_CHECK(vx_window_is_closed(w));
    VX_CHECK_EQ(vx_window_invalidate_rect(w, nullptr), VX_ERROR_INVALID_STATE);
    VX_CHECK_EQ(vx_window_open_count(), 0U);

    vx_surface_desc s{};
    VX_CHECK_EQ(vx_window_get_surface(w, &s), VX_OK);
    VX_CHECK_EQ(s.kind, static_cast<uint32_t>(VX_SURFACE_HEADLESS));
    VX_CHECK_EQ(s.pixel_width, phys(320));
    vx_window_destroy(w);
}


void test_hit_test_and_state() {
    vx_window *w = nullptr;
    const vx_window_desc d = make_desc(400, 300);
    VX_CHECK_EQ(vx_window_create(&d, &w), VX_OK);
    VX_CHECK(std::strcmp(vx_window_backend_name(), "headless") == 0);
    Recorder rec;
    VX_CHECK_EQ(vx_window_set_event_callback(w, record, &rec), VX_OK);
    VX_CHECK(vx_poll_events());

    // Logical size is what the caller asked for; physical follows the scale.
    const float scale = test_scale();
    VX_CHECK(std::fabs(vx_window_get_dpi_scale(w) - scale) < 1e-4f);
    int32_t lw = 0;
    int32_t lh = 0;
    int32_t pw = 0;
    int32_t ph = 0;
    VX_CHECK_EQ(vx_window_get_size(w, &lw, &lh), VX_OK);
    VX_CHECK_EQ(vx_window_get_pixel_size(w, &pw, &ph), VX_OK);
    VX_CHECK_EQ(lw, 400);
    VX_CHECK_EQ(lh, 300);
    VX_CHECK_EQ(pw, phys(400));
    VX_CHECK_EQ(ph, phys(300));
    // Headless windows are nowhere on screen: unknown, not (0, 0).
    vx_irect client{1, 2, 3, 4};
    vx_irect frame{1, 2, 3, 4};
    VX_CHECK_EQ(vx_window_get_screen_bounds(w, &client, &frame), VX_ERROR_UNSUPPORTED);
    VX_CHECK(client.x == 0 && client.y == 0 && client.width == 0 && client.height == 0);
    VX_CHECK(frame.x == 0 && frame.y == 0 && frame.width == 0 && frame.height == 0);
    VX_CHECK_EQ(vx_window_get_screen_bounds(nullptr, &client, &frame), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK(std::none_of(rec.events.begin(), rec.events.end(),
                          [](const vx_event &e) { return e.type == VX_EVENT_MOVE; }));
    vx_surface_desc s{};
    VX_CHECK_EQ(vx_window_get_surface(w, &s), VX_OK);
    VX_CHECK_EQ(s.pixel_width, pw);
    VX_CHECK(std::fabs(s.dpi_scale - scale) < 1e-4f);
    if (!rec.events.empty()) {
        VX_CHECK_EQ(rec.events[0].data.resize.width, 400);
        VX_CHECK_EQ(rec.events[0].data.resize.pixel_width, pw);
    }

    // Logical invalidation becomes physical damage (rounded outwards).
    rec.events.clear();
    const vx_rect r{10.0f, 20.0f, 30.0f, 40.0f};
    VX_CHECK_EQ(vx_window_invalidate_rect(w, &r), VX_OK);
    VX_CHECK(vx_poll_events());
    VX_CHECK_EQ(rec.events.size(), 1U);
    if (rec.events.size() == 1U) {
        const vx_irect &dmg = rec.events[0].data.paint.damage;
        VX_CHECK(dmg.x <= phys(10.0f) && dmg.y <= phys(20.0f));
        VX_CHECK(dmg.x + dmg.width >= phys(40.0f) && dmg.y + dmg.height >= phys(60.0f));
        VX_CHECK(dmg.width <= phys(30.0f) + 2 && dmg.height <= phys(40.0f) + 2);
    }

    // Default hit test, logical coordinates: 8 resize edges with the border,
    // corners reaching 2x the border along each edge.
    VX_CHECK_EQ(vx_window_set_resize_border(w, 8.0f), VX_OK);
    VX_CHECK_EQ(vx_window_set_resize_border(w, -1.0f), VX_ERROR_INVALID_ARGUMENT);
    auto hit = [w](float x, float y) { return vx_window_default_hit_test(w, vx_point{x, y}); };
    VX_CHECK_EQ(hit(1, 1), static_cast<uint32_t>(VX_HIT_TOP_LEFT));
    VX_CHECK_EQ(hit(12, 1), static_cast<uint32_t>(VX_HIT_TOP_LEFT)); // corner zone
    VX_CHECK_EQ(hit(200, 1), static_cast<uint32_t>(VX_HIT_TOP));
    VX_CHECK_EQ(hit(398, 1), static_cast<uint32_t>(VX_HIT_TOP_RIGHT));
    VX_CHECK_EQ(hit(1, 150), static_cast<uint32_t>(VX_HIT_LEFT));
    VX_CHECK_EQ(hit(399, 150), static_cast<uint32_t>(VX_HIT_RIGHT));
    VX_CHECK_EQ(hit(1, 299), static_cast<uint32_t>(VX_HIT_BOTTOM_LEFT));
    VX_CHECK_EQ(hit(200, 299), static_cast<uint32_t>(VX_HIT_BOTTOM));
    VX_CHECK_EQ(hit(399, 299), static_cast<uint32_t>(VX_HIT_BOTTOM_RIGHT));
    VX_CHECK_EQ(hit(8, 150), static_cast<uint32_t>(VX_HIT_CLIENT)); // just inside the band
    VX_CHECK_EQ(hit(200, 20), static_cast<uint32_t>(VX_HIT_CLIENT));

    // Drag regions: caption inside them, edges still win at the border.
    const vx_rect title{0.0f, 0.0f, 400.0f, 40.0f};
    VX_CHECK_EQ(vx_window_set_drag_regions(w, &title, 1), VX_OK);
    VX_CHECK_EQ(hit(200, 20), static_cast<uint32_t>(VX_HIT_CAPTION));
    VX_CHECK_EQ(hit(200, 2), static_cast<uint32_t>(VX_HIT_TOP));
    VX_CHECK_EQ(hit(200, 60), static_cast<uint32_t>(VX_HIT_CLIENT));
    VX_CHECK_EQ(vx_window_set_drag_regions(w, nullptr, 1), VX_ERROR_INVALID_ARGUMENT);
    std::vector<vx_rect> many(65, title);
    VX_CHECK_EQ(vx_window_set_drag_regions(w, many.data(), 65), VX_ERROR_LIMIT_REACHED);
    VX_CHECK_EQ(hit(200, 20), static_cast<uint32_t>(VX_HIT_CAPTION)); // unchanged on error

    // Maximized windows have no resize edges.
    rec.events.clear();
    VX_CHECK_EQ(vx_window_maximize(w), VX_OK);
    VX_CHECK(vx_poll_events());
    VX_CHECK(vx_window_is_maximized(w));
    bool saw_state = false;
    for (const vx_event &ev : rec.events) {
        if (ev.type == VX_EVENT_WINDOW_STATE) {
            saw_state = ev.data.state.maximized && !ev.data.state.minimized;
        }
    }
    VX_CHECK(saw_state);
    VX_CHECK_EQ(hit(200, 2), static_cast<uint32_t>(VX_HIT_CAPTION));
    VX_CHECK_EQ(hit(1, 150), static_cast<uint32_t>(VX_HIT_CLIENT));
    VX_CHECK_EQ(vx_window_restore(w), VX_OK);
    VX_CHECK(vx_poll_events());
    VX_CHECK(!vx_window_is_maximized(w));
    VX_CHECK_EQ(hit(200, 2), static_cast<uint32_t>(VX_HIT_TOP));
    VX_CHECK_EQ(vx_window_set_drag_regions(w, nullptr, 0), VX_OK); // clear
    VX_CHECK_EQ(hit(200, 20), static_cast<uint32_t>(VX_HIT_CLIENT));
    VX_CHECK(vx_window_is_focused(w)); // headless windows start focused
    VX_CHECK_EQ(vx_window_show(w), VX_OK);
    // Headless windows cannot be activated: there is no window system to ask.
    VX_CHECK_EQ(vx_window_activate(w), VX_ERROR_UNSUPPORTED);
    VX_CHECK_EQ(vx_window_activate(nullptr), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_window_set_title(w, "renamed"), VX_OK);
    VX_CHECK_EQ(vx_window_set_chrome(w, VX_CHROME_MACOS), VX_OK);
    VX_CHECK_EQ(vx_window_set_chrome(w, 99U), VX_ERROR_INVALID_ARGUMENT);

    vx_window_destroy(w);
    VX_CHECK_EQ(vx_window_open_count(), 0U);
}

// A custom hit test replaces the default; out-of-range answers are ignored.
uint32_t traffic_lights(vx_window *window, vx_point p, void *) {
    if (p.y < 30.0f && p.x < 20.0f) {
        return VX_HIT_CLOSE;
    }
    if (p.y < 30.0f && p.x < 40.0f) {
        return 999U;
    }
    return vx_window_default_hit_test(window, p);
}

void test_non_resizable() {
    vx_window_desc d = make_desc(200, 100);
    d.flags = VX_WINDOW_BORDERLESS; // not resizable
    vx_window *w = nullptr;
    VX_CHECK_EQ(vx_window_create(&d, &w), VX_OK);
    VX_CHECK_EQ(vx_window_default_hit_test(w, vx_point{0, 0}), static_cast<uint32_t>(VX_HIT_CLIENT));
    VX_CHECK_EQ(vx_window_set_hit_test_callback(w, traffic_lights, nullptr), VX_OK);
    VX_CHECK_EQ(vx_window_default_hit_test(nullptr, vx_point{0, 0}),
                static_cast<uint32_t>(VX_HIT_CLIENT));
    vx_window_destroy(w);
}

// Destroying a window from inside its own callback must be safe.
bool destroy_on_paint(const vx_event *ev, void *) {
    if (ev->type == VX_EVENT_PAINT) {
        vx_window_destroy(ev->window);
    }
    return true;
}

void test_destroy_in_callback() {
    vx_window *w = nullptr;
    const vx_window_desc d = make_desc(64, 64);
    VX_CHECK_EQ(vx_window_create(&d, &w), VX_OK);
    vx_window_set_event_callback(w, destroy_on_paint, nullptr);
    VX_CHECK(!vx_poll_events());
    VX_CHECK_EQ(vx_window_open_count(), 0U);
}

} // namespace

int main() {
    VX_CHECK(vx_api_version_compatible(VX_API_VERSION));
    test_invalid_args();
    test_event_flow();
    test_hit_test_and_state();
    test_non_resizable();
    test_destroy_in_callback();
    VX_TEST_MAIN_END();
}
