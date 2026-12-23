// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Shared harness for the native chrome tests (test_chrome_win32.cpp,
// test_chrome_x11.cpp). They open a real OS window through the public API,
// paint it with the canvas in known colors, then drive it with synthetic OS
// input (SendInput / XTest) and check the result through the OS: window
// geometry, window state, hit-test answers and captured screen pixels.

#pragma once

#include <miyov/miyov.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace mv_native {

// Layout shared with hello_window, in logical pixels.
constexpr int32_t kWidth = 800;
constexpr int32_t kHeight = 500;
constexpr float kTitleBarHeight = 52.0f;
constexpr float kSidebarWidth = 220.0f;
constexpr float kLightX0 = 20.0f;
constexpr float kLightSpacing = 20.0f;
constexpr float kLightY = 26.0f;
constexpr float kLightRadius = 6.0f;
constexpr float kResizeBorder = 8.0f;
constexpr int32_t kMinWidth = 160;
constexpr int32_t kMinHeight = 100;

// Distinct colors so captured pixels are unambiguous.
constexpr mv_color kSidebar{0.80f, 0.10f, 0.60f, 1.0f}; // magenta
constexpr mv_color kContent{0.10f, 0.70f, 0.30f, 1.0f}; // green
constexpr mv_color kTitle{0.15f, 0.35f, 0.85f, 1.0f};   // blue

struct Rgb {
    int r = 0;
    int g = 0;
    int b = 0;
};

inline Rgb to_rgb(const mv_color &c) {
    return Rgb{static_cast<int>(std::lround(c.r * 255.0f)), static_cast<int>(std::lround(c.g * 255.0f)),
               static_cast<int>(std::lround(c.b * 255.0f))};
}

inline bool near_color(const Rgb &a, const mv_color &b, int tolerance = 12) {
    const Rgb e = to_rgb(b);
    return std::abs(a.r - e.r) <= tolerance && std::abs(a.g - e.g) <= tolerance &&
           std::abs(a.b - e.b) <= tolerance;
}

class Report {
  public:
    void check(bool ok, const std::string &what) {
        std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        std::fflush(stdout);
        if (!ok) {
            ++failures_;
        }
    }
    void note(const std::string &what) {
        std::printf("NOTE  %s\n", what.c_str());
        std::fflush(stdout);
    }
    int finish() const {
        std::printf("%d check(s) failed\n", failures_);
        return failures_ == 0 ? 0 : 1;
    }

  private:
    int failures_ = 0;
};

inline std::string fmt(const char *format, double a, double b = 0.0, double c = 0.0, double d = 0.0) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), format, a, b, c, d);
    return buf;
}

// App side: window + canvas, traffic-light hit test, title bar drag region.
struct App {
    mv_window *window = nullptr;
    mv_canvas *canvas = nullptr;
    bool close_requested = false;
    int paints = 0;
    int moves = 0; // MV_EVENT_MOVE received
    bool failed = false;
    // Below 1, the sidebar is see-through (transparent windows only): the
    // backdrop test looks through it at what is behind the window.
    float sidebar_alpha = 1.0f;

    static mv_rect light_rect(int i) {
        const float cx = kLightX0 + kLightSpacing * static_cast<float>(i);
        return mv_rect{cx - kLightRadius, kLightY - kLightRadius, 2.0f * kLightRadius, 2.0f * kLightRadius};
    }

    static bool contains(const mv_rect &r, mv_point p) {
        return p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height;
    }

    static uint32_t hit_test(mv_window *w, mv_point p, void *) {
        static const uint32_t kRegions[3] = {MV_HIT_CLOSE, MV_HIT_MINIMIZE, MV_HIT_MAXIMIZE};
        for (int i = 0; i < 3; ++i) {
            if (contains(light_rect(i), p)) {
                return kRegions[i];
            }
        }
        return mv_window_default_hit_test(w, p);
    }

    double last_paint_ms = 0.0; // begin_frame to end_frame, window thread

    // The last paints, for a test that must explain an unexpected frame.
    struct PaintNote {
        double at_ms; // steady clock
        mv_irect damage;
    };
    std::vector<PaintNote> paint_log;

    static double steady_ms() {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void paint(const mv_irect &damage) {
        const auto paint_start = std::chrono::steady_clock::now();
        if (mv_canvas_begin_frame(canvas, &damage) != MV_OK) {
            failed = true;
            return;
        }
        int32_t w = 0;
        int32_t h = 0;
        mv_window_get_size(window, &w, &h);
        mv_canvas_clear(canvas, kContent);
        const mv_rect sidebar{0.0f, 0.0f, kSidebarWidth, static_cast<float>(h)};
        if (sidebar_alpha < 1.0f) {
            mv_canvas_push_clip(canvas, &sidebar);
            mv_canvas_clear(canvas, mv_color{0.0f, 0.0f, 0.0f, 0.0f});
            mv_canvas_pop_clip(canvas);
        }
        mv_canvas_fill_rect(canvas, &sidebar,
                            mv_color{kSidebar.r, kSidebar.g, kSidebar.b, kSidebar.a * sidebar_alpha});
        const mv_rect title{kSidebarWidth, 0.0f, static_cast<float>(w) - kSidebarWidth, kTitleBarHeight};
        mv_canvas_fill_rect(canvas, &title, kTitle);
        const mv_corner_radii round{kLightRadius, kLightRadius, kLightRadius, kLightRadius};
        for (int i = 0; i < 3; ++i) {
            const mv_rect r = light_rect(i);
            mv_canvas_fill_rounded_rect(canvas, &r, &round, mv_color{1.0f, 0.8f, 0.2f, 1.0f});
        }
        if (mv_canvas_end_frame(canvas) != MV_OK) {
            failed = true;
        }
        last_paint_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - paint_start).count();
        ++paints;
        if (paint_log.size() >= 32) {
            paint_log.erase(paint_log.begin());
        }
        paint_log.push_back(PaintNote{steady_ms(), damage});
    }

    static bool on_event(const mv_event *ev, void *userdata) {
        App &app = *static_cast<App *>(userdata);
        switch (ev->type) {
        case MV_EVENT_RESIZE: {
            mv_surface_desc surface{};
            surface.struct_size = sizeof(surface);
            mv_window_get_surface(app.window, &surface);
            if (mv_canvas_resize(app.canvas, &surface) != MV_OK) {
                app.failed = true;
            }
            const mv_rect bar{0.0f, 0.0f, static_cast<float>(ev->data.resize.width), kTitleBarHeight};
            mv_window_set_drag_regions(app.window, &bar, 1);
            break;
        }
        case MV_EVENT_PAINT:
            app.paint(ev->data.paint.damage);
            break;
        case MV_EVENT_CLOSE_REQUESTED:
            app.close_requested = true;
            break;
        case MV_EVENT_MOVE:
            ++app.moves;
            break;
        default:
            break;
        }
        return true;
    }

    bool open(uint32_t extra_flags = 0) {
        mv_window_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.title = "MiyovUI native chrome test";
        desc.width = kWidth;
        desc.height = kHeight;
        desc.flags = MV_WINDOW_BORDERLESS | MV_WINDOW_RESIZABLE | MV_WINDOW_ROUNDED | MV_WINDOW_SHADOW |
                     extra_flags;
        desc.chrome = MV_CHROME_MACOS;
        if (mv_window_create(&desc, &window) != MV_OK) {
            return false;
        }
        mv_window_set_hit_test_callback(window, hit_test, nullptr);
        mv_window_set_resize_border(window, kResizeBorder);
        mv_window_set_event_callback(window, on_event, this);
        mv_surface_desc canvas_surface{};
        canvas_surface.struct_size = sizeof(canvas_surface);
        mv_window_get_surface(window, &canvas_surface);
        mv_canvas_desc cdesc{};
        cdesc.struct_size = sizeof(cdesc);
        cdesc.backend = MV_RENDER_BACKEND_AUTO;
        cdesc.surface = &canvas_surface;
        return mv_canvas_create(&cdesc, &canvas) == MV_OK;
    }

    void close() {
        mv_canvas_destroy(canvas);
        canvas = nullptr;
        mv_window_destroy(window);
        window = nullptr;
    }

    // Run the caller-owned loop for `ms` milliseconds.
    void pump(int ms) const {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < end) {
            mv_wait_events(5);
        }
    }

    float scale() const { return mv_window_get_dpi_scale(window); }
};

} // namespace mv_native
