// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Library mode (Layer 1 only): the caller owns the event loop.
//
// Phase 0 runs on the headless backend, so the window has no OS surface. The
// program renders a few frames of a macOS-style borderless window into the
// software canvas, then closes itself. Pass --dump out.ppm to save the last
// frame as an image. Phase 1 swaps in the Win32/Wayland/X11 backends with no
// changes to this file beyond removing the auto-close.
//
// Usage: hello_window [--frames N] [--dump file.ppm]

#include <vexel/vexel.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

struct App {
    vx_window *window = nullptr;
    vx_canvas *canvas = nullptr;
    int frames = 0;
    int max_frames = 3;
    bool failed = false;
};

constexpr vx_color rgb(float r, float g, float b, float a = 1.0f) { return vx_color{r, g, b, a}; }

void draw(App &app, const vx_irect &damage) {
    int32_t w = 0;
    int32_t h = 0;
    vx_window_get_size(app.window, &w, &h);
    const auto fw = static_cast<float>(w);
    const auto fh = static_cast<float>(h);
    vx_canvas *c = app.canvas;

    if (vx_canvas_begin_frame(c, &damage) != VX_OK) {
        app.failed = true;
        return;
    }
    vx_canvas_clear(c, rgb(0.0f, 0.0f, 0.0f, 0.0f));

    // Window body with rounded corners.
    const vx_rect body{0.0f, 0.0f, fw, fh};
    const vx_corner_radii body_radii{10.0f, 10.0f, 10.0f, 10.0f};
    vx_canvas_fill_rounded_rect(c, &body, &body_radii, rgb(0.97f, 0.97f, 0.98f));

    // Translucent sidebar.
    const vx_rect sidebar{0.0f, 0.0f, 180.0f, fh};
    const vx_corner_radii sidebar_radii{10.0f, 0.0f, 0.0f, 10.0f};
    vx_canvas_fill_rounded_rect(c, &sidebar, &sidebar_radii, rgb(0.86f, 0.87f, 0.90f, 0.85f));

    // Title bar (drag region in Phase 1).
    const vx_rect title{180.0f, 0.0f, fw - 180.0f, 44.0f};
    const vx_corner_radii title_radii{0.0f, 10.0f, 0.0f, 0.0f};
    vx_canvas_fill_rounded_rect(c, &title, &title_radii, rgb(0.93f, 0.93f, 0.95f));

    // Traffic lights, top-left.
    const vx_color lights[3] = {rgb(1.0f, 0.37f, 0.34f), rgb(1.0f, 0.74f, 0.18f),
                                rgb(0.16f, 0.79f, 0.25f)};
    for (int i = 0; i < 3; ++i) {
        const vx_rect dot{14.0f + static_cast<float>(i) * 20.0f, 16.0f, 12.0f, 12.0f};
        const vx_corner_radii round{6.0f, 6.0f, 6.0f, 6.0f};
        vx_canvas_fill_rounded_rect(c, &dot, &round, lights[i]);
    }

    // A content card that "animates" a little each frame.
    const vx_rect card{200.0f + static_cast<float>(app.frames) * 8.0f, 64.0f, 160.0f, 96.0f};
    const vx_corner_radii card_radii{8.0f, 8.0f, 8.0f, 8.0f};
    vx_canvas_fill_rounded_rect(c, &card, &card_radii, rgb(0.0f, 0.48f, 1.0f));

    if (vx_canvas_end_frame(c) != VX_OK) {
        app.failed = true;
    }
}

bool on_event(const vx_event *ev, void *userdata) {
    App &app = *static_cast<App *>(userdata);
    switch (ev->type) {
    case VX_EVENT_RESIZE: {
        vx_surface_desc surface{};
        vx_window_get_surface(app.window, &surface);
        if (vx_canvas_resize(app.canvas, &surface) != VX_OK) {
            app.failed = true;
        }
        break;
    }
    case VX_EVENT_PAINT:
        draw(app, ev->data.paint.damage);
        std::printf("frame %d  damage %dx%d @ (%d,%d)\n", app.frames, ev->data.paint.damage.width,
                    ev->data.paint.damage.height, ev->data.paint.damage.x,
                    ev->data.paint.damage.y);
        ++app.frames;
        if (app.frames >= app.max_frames) {
            vx_window_request_close(app.window);
        } else {
            // Only the card's strip is dirty: dirty-rect invalidation, not a
            // full redraw.
            const vx_rect strip{200.0f, 64.0f, 400.0f, 96.0f};
            vx_window_invalidate_rect(app.window, &strip);
        }
        break;
    case VX_EVENT_CLOSE_REQUESTED:
        std::printf("close requested after %d frames\n", app.frames);
        break;
    default:
        break;
    }
    return true;
}

bool dump_ppm(const vx_canvas *canvas, const char *path) {
    const uint8_t *rgba = nullptr;
    int32_t w = 0;
    int32_t h = 0;
    if (vx_canvas_read_pixels(canvas, &rgba, &w, &h) != VX_OK) {
        return false;
    }
    std::FILE *f = std::fopen(path, "wb");
    if (f == nullptr) {
        return false;
    }
    std::fprintf(f, "P6\n%d %d\n255\n", w, h);
    const size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);
    bool ok = true;
    for (size_t i = 0; i < count && ok; ++i) {
        // Composite over white so transparent corners are visible.
        const uint8_t *p = rgba + i * 4U;
        unsigned char out[3];
        for (int ch = 0; ch < 3; ++ch) {
            const unsigned a = p[3];
            out[ch] = static_cast<unsigned char>((p[ch] * a + 255U * (255U - a)) / 255U);
        }
        ok = std::fwrite(out, 1, 3, f) == 3;
    }
    return std::fclose(f) == 0 && ok;
}

} // namespace

int main(int argc, char **argv) {
    App app;
    const char *dump_path = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            app.max_frames = std::atoi(argv[++i]);
            if (app.max_frames < 1) {
                app.max_frames = 1;
            }
        } else if (std::strcmp(argv[i], "--dump") == 0 && i + 1 < argc) {
            dump_path = argv[++i];
        } else {
            std::fprintf(stderr, "usage: %s [--frames N] [--dump file.ppm]\n", argv[0]);
            return 2;
        }
    }

    if (!vx_api_version_compatible(VX_API_VERSION)) {
        std::fprintf(stderr, "VexelUI runtime %s is incompatible with these headers\n",
                     vx_api_version_string());
        return 1;
    }

    vx_window_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.title = "Hello, VexelUI";
    desc.width = 720;
    desc.height = 440;
    desc.flags = VX_WINDOW_BORDERLESS | VX_WINDOW_RESIZABLE | VX_WINDOW_ROUNDED | VX_WINDOW_SHADOW;
    desc.chrome = VX_CHROME_MACOS;

    vx_result r = vx_window_create(&desc, &app.window);
    if (r != VX_OK) {
        std::fprintf(stderr, "vx_window_create: %s\n", vx_result_string(r));
        return 1;
    }

    vx_canvas_desc cdesc{};
    cdesc.struct_size = sizeof(cdesc);
    cdesc.backend = VX_RENDER_BACKEND_AUTO;
    vx_window_get_surface(app.window, &cdesc.surface);
    r = vx_canvas_create(&cdesc, &app.canvas);
    if (r != VX_OK) {
        std::fprintf(stderr, "vx_canvas_create: %s\n", vx_result_string(r));
        vx_window_destroy(app.window);
        return 1;
    }

    vx_window_set_event_callback(app.window, on_event, &app);
    std::printf("VexelUI %s, library mode (headless backend)\n", vx_api_version_string());

    // Caller-owned loop. Blocks while idle: 0% CPU until something is
    // invalidated or input arrives.
    while (vx_wait_events(VX_WAIT_FOREVER)) {
    }

    int exit_code = app.failed ? 1 : 0;
    if (dump_path != nullptr) {
        if (dump_ppm(app.canvas, dump_path)) {
            std::printf("wrote %s\n", dump_path);
        } else {
            std::fprintf(stderr, "failed to write %s\n", dump_path);
            exit_code = 1;
        }
    }
    vx_canvas_destroy(app.canvas);
    vx_window_destroy(app.window);
    return exit_code;
}
