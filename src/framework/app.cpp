// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-ui (Layer 2): application lifecycle.
//
// Layering rule: files under src/framework/ include ONLY public headers from
// include/vexel/. This is enforced by the `layering` test.

#include <vexel/vexel.h>

#include <atomic>
#include <memory>
#include <new>
#include <string>

struct vx_app {
    std::string name;
    uint32_t chrome = VX_CHROME_NATIVE;
    std::string theme;
    std::atomic<bool> quit_requested{false};
    std::atomic<int32_t> exit_code{0};
};

extern "C" {

vx_result vx_app_create(const vx_app_desc *desc, vx_app **out_app) {
    if (out_app == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    *out_app = nullptr;
    if (desc == nullptr || desc->struct_size < sizeof(vx_app_desc) ||
        desc->chrome > VX_CHROME_LINUX) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    std::unique_ptr<vx_app> app(new (std::nothrow) vx_app());
    if (!app) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    try {
        app->name = desc->name != nullptr ? desc->name : "";
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    app->chrome = desc->chrome;
    if (desc->theme != nullptr) {
        if (const vx_result r = vx_app_set_theme(app.get(), desc->theme); VX_FAILED(r)) {
            return r;
        }
    }
    *out_app = app.release(); // ownership passes to the caller
    return VX_OK;
}

void vx_app_destroy(vx_app *app) { std::unique_ptr<vx_app> owner(app); }

int32_t vx_app_run(vx_app *app) {
    if (app == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    // Block between frames: wakes only on input, invalidation or quit.
    while (!app->quit_requested.load(std::memory_order_acquire)) {
        if (!vx_wait_events(VX_WAIT_FOREVER)) {
            break; // all windows closed
        }
    }
    app->quit_requested.store(false, std::memory_order_release);
    return app->exit_code.load(std::memory_order_acquire);
}

void vx_app_quit(vx_app *app, int32_t exit_code) {
    if (app == nullptr) {
        return;
    }
    app->exit_code.store(exit_code, std::memory_order_release);
    app->quit_requested.store(true, std::memory_order_release);
    vx_wake_event_loop();
}

vx_result vx_app_set_theme(vx_app *app, const char *theme_name) {
    if (app == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (theme_name == nullptr || theme_name[0] == '\0') {
        app->theme.clear();
        return VX_OK;
    }
    vx_theme_id id = 0;
    if (const vx_result r = vx_find_theme(theme_name, &id); VX_FAILED(r)) {
        return r;
    }
    try {
        app->theme = theme_name;
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    return VX_OK;
}

const char *vx_app_get_theme(const vx_app *app) {
    return app != nullptr ? app->theme.c_str() : "";
}

} // extern "C"
