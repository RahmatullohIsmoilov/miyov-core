// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Framework mode (Layer 2), minimal: one window with the platform's chrome
// preset, a label and a button, run by vx_app_run(). Its stripped size is
// the Framework-mode counterpart of hello_window's size gate.
//
// Usage: hello_app [--frames N]   (N > 0: quit after N presented frames)

#include <vexel/vexel.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

struct State {
    vx_app *app = nullptr;
    vx_ui_window *win = nullptr;
    vx_widget *label = nullptr;
    int clicks = 0;
    long frames = 0;
};

void on_click(vx_widget *, uint32_t, void *userdata) {
    auto *s = static_cast<State *>(userdata);
    char buf[64];
    ++s->clicks;
    std::snprintf(buf, sizeof(buf), "Clicked %d time%s", s->clicks, s->clicks == 1 ? "" : "s");
    vx_widget_set_text(s->label, buf);
}

// --frames: repaint once per tick until N frames were presented.
void tick(vx_app *app, void *userdata) {
    auto *s = static_cast<State *>(userdata);
    vx_ui_frame_stats st{};
    st.struct_size = sizeof(st);
    vx_ui_window_get_frame_stats(s->win, &st);
    if (st.frames >= static_cast<uint64_t>(s->frames)) {
        vx_app_quit(app, 0);
        return;
    }
    vx_widget_invalidate(vx_ui_window_root(s->win));
}

} // namespace

int main(int argc, char **argv) {
    State s;
    if (argc == 3 && std::strcmp(argv[1], "--frames") == 0) {
        s.frames = std::strtol(argv[2], nullptr, 10);
    }
    vx_app_desc ad{};
    ad.struct_size = sizeof(ad);
    ad.name = "Hello VexelUI";
#if defined(_WIN32)
    ad.chrome = VX_CHROME_WIN11;
#else
    ad.chrome = VX_CHROME_LINUX;
#endif
    if (vx_app_create(&ad, &s.app) != VX_OK) {
        return 1;
    }
    vx_ui_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.title = "Hello VexelUI";
    wd.width = 480;
    wd.height = 320;
    wd.flags = VX_WINDOW_RESIZABLE;
    wd.chrome = VX_CHROME_APP_DEFAULT;
    if (vx_ui_window_create(s.app, &wd, &s.win) != VX_OK) {
        vx_app_destroy(s.app);
        return 1;
    }
    vx_widget *root = vx_ui_window_root(s.win);
    vx_widget_create(root, VX_WIDGET_LABEL, &s.label);
    vx_widget_set_text(s.label, "Hello from Framework mode.");
    vx_widget *button = nullptr;
    vx_widget_create(root, VX_WIDGET_BUTTON, &button);
    vx_widget_set_text(button, "Click me");
    vx_widget_connect(button, VX_WIDGET_ON_ACTIVATE, on_click, &s, nullptr);
    if (s.frames > 0) {
        vx_app_add_timer(s.app, 10, 10, tick, &s, nullptr);
    }
    const int32_t code = vx_app_run(s.app);
    vx_app_destroy(s.app);
    return code;
}
