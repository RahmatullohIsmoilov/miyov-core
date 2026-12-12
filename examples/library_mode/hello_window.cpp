// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Phase 0 stub of the Library-mode example (Layer 1 only): the caller owns
// the event loop.
//
// Phase 0 runs on the headless backend, so the window has no OS surface. The
// program paints a few frames into the CPU canvas using dirty-rect
// invalidation, then closes itself. Phase 1 replaces this with the borderless
// macOS-style window (traffic lights, translucent sidebar, draggable title
// bar) on the real Win32 / Wayland / X11 backends.
//
// Usage: hello_window [--frames N]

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
    case VX_EVENT_PAINT: {
        const vx_irect &d = ev->data.paint.damage;
        std::printf("frame %d  damage %dx%d @ (%d,%d)\n", app.frames, d.width, d.height, d.x, d.y);
        const vx_rect box{16.0f + static_cast<float>(app.frames) * 8.0f, 16.0f, 64.0f, 64.0f};
        if (vx_canvas_begin_frame(app.canvas, &d) != VX_OK ||
            vx_canvas_clear(app.canvas, vx_color{0.97f, 0.97f, 0.98f, 1.0f}) != VX_OK ||
            vx_canvas_fill_rect(app.canvas, &box, vx_color{0.0f, 0.48f, 1.0f, 1.0f}) != VX_OK ||
            vx_canvas_end_frame(app.canvas) != VX_OK) {
            app.failed = true;
        }

        if (++app.frames >= app.max_frames) {
            vx_window_request_close(app.window);
        } else {
            // Only the strip the box moves through is dirty.
            const vx_rect strip{16.0f, 16.0f, 256.0f, 64.0f};
            vx_window_invalidate_rect(app.window, &strip);
        }
        break;
    }
    default:
        break;
    }
    return true;
}

} // namespace

int main(int argc, char **argv) {
    App app;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            app.max_frames = std::atoi(argv[++i]);
            if (app.max_frames < 1) {
                app.max_frames = 1;
            }
        } else {
            std::fprintf(stderr, "usage: %s [--frames N]\n", argv[0]);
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
    desc.width = 640;
    desc.height = 400;
    desc.flags = VX_WINDOW_BORDERLESS | VX_WINDOW_RESIZABLE;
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
    std::printf("VexelUI %s, library mode (Phase 0 headless backend)\n", vx_api_version_string());

    // Caller-owned loop. Blocks while idle: nothing runs until something is
    // invalidated or input arrives.
    while (vx_wait_events(VX_WAIT_FOREVER)) {
    }

    std::printf("closed after %d frames\n", app.frames);
    vx_canvas_destroy(app.canvas);
    vx_window_destroy(app.window);
    return app.failed ? 1 : 0;
}
