// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Framework mode (Layer 2): vx_app_run() owns the loop. Phase 0 has no widget
// tree yet, so this shows the lifecycle and the theme plugin hook only. The
// window closes itself after its first paint on the headless backend.

#include <vexel/vexel.h>

#include <cstdio>

namespace {

bool on_event(const vx_event *ev, void *) {
    if (ev->type == VX_EVENT_PAINT) {
        std::puts("first paint; closing (headless backend)");
        vx_window_request_close(ev->window);
    }
    return true;
}

} // namespace

int main() {
    const vx_theme_token tokens[] = {
        {"accent", VX_THEME_VALUE_COLOR, vx_color{0.0f, 0.48f, 1.0f, 1.0f}, 0.0f},
        {"window.radius", VX_THEME_VALUE_NUMBER, vx_color{0, 0, 0, 0}, 10.0f},
    };
    vx_theme_vtable theme{};
    theme.struct_size = sizeof(theme);
    theme.abi_version = VX_API_VERSION;
    theme.name = "example.light";
    theme.chrome = VX_CHROME_MACOS;
    theme.tokens = tokens;
    theme.token_count = 2;
    vx_theme_id theme_id = 0;
    if (vx_register_theme(&theme, &theme_id) != VX_OK) {
        return 1;
    }

    vx_app_desc app_desc{};
    app_desc.struct_size = sizeof(app_desc);
    app_desc.name = "hello_app";
    app_desc.chrome = VX_CHROME_MACOS;
    app_desc.theme = "example.light";
    vx_app *app = nullptr;
    if (vx_app_create(&app_desc, &app) != VX_OK) {
        return 1;
    }

    vx_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.title = "Hello, VexelUI framework";
    wd.width = 480;
    wd.height = 320;
    wd.flags = VX_WINDOW_BORDERLESS;
    wd.chrome = VX_CHROME_MACOS;
    vx_window *window = nullptr;
    if (vx_window_create(&wd, &window) != VX_OK) {
        vx_app_destroy(app);
        return 1;
    }
    vx_window_set_event_callback(window, on_event, nullptr);

    const int32_t code = vx_app_run(app);
    std::printf("vx_app_run returned %d with theme '%s'\n", code, vx_app_get_theme(app));

    vx_window_destroy(window);
    vx_app_destroy(app);
    vx_unregister_theme(theme_id);
    return code;
}
