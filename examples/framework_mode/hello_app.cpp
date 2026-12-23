// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Framework mode (Layer 2), minimal: one window with the platform's chrome
// preset, a label and a button, run by mv_app_run(). Its stripped size is
// the Framework-mode counterpart of hello_window's size gate.
//
// Usage: hello_app [--frames N]   (N > 0: quit after N presented frames)

#include <miyov/miyov.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

struct State {
    mv_app *app = nullptr;
    mv_ui_window *win = nullptr;
    mv_widget *label = nullptr;
    int clicks = 0;
    long frames = 0;
};

void on_click(mv_widget *, uint32_t, void *userdata) {
    auto *s = static_cast<State *>(userdata);
    char buf[64];
    ++s->clicks;
    std::snprintf(buf, sizeof(buf), "Clicked %d time%s", s->clicks, s->clicks == 1 ? "" : "s");
    mv_widget_set_text(s->label, buf);
}

// --frames: repaint once per tick until N frames were presented.
void tick(mv_app *app, void *userdata) {
    auto *s = static_cast<State *>(userdata);
    mv_ui_frame_stats st{};
    st.struct_size = sizeof(st);
    mv_ui_window_get_frame_stats(s->win, &st);
    if (st.frames >= static_cast<uint64_t>(s->frames)) {
        mv_app_quit(app, 0);
        return;
    }
    mv_widget_invalidate(mv_ui_window_root(s->win));
}

} // namespace

int main(int argc, char **argv) {
    State s;
    if (argc == 3 && std::strcmp(argv[1], "--frames") == 0) {
        s.frames = std::strtol(argv[2], nullptr, 10);
    }
    mv_app_desc ad{};
    ad.struct_size = sizeof(ad);
    ad.name = "Hello MiyovUI";
#if defined(_WIN32)
    ad.chrome = MV_CHROME_WIN11;
#else
    ad.chrome = MV_CHROME_LINUX;
#endif
    if (mv_app_create(&ad, &s.app) != MV_OK) {
        return 1;
    }
    mv_ui_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.title = "Hello MiyovUI";
    wd.width = 480;
    wd.height = 320;
    wd.flags = MV_WINDOW_RESIZABLE;
    wd.chrome = MV_CHROME_APP_DEFAULT;
    if (mv_ui_window_create(s.app, &wd, &s.win) != MV_OK) {
        mv_app_destroy(s.app);
        return 1;
    }
    mv_widget *root = mv_ui_window_root(s.win);
    mv_widget_create(root, MV_WIDGET_LABEL, &s.label);
    mv_widget_set_text(s.label, "Hello from Framework mode.");
    mv_widget *button = nullptr;
    mv_widget_create(root, MV_WIDGET_BUTTON, &button);
    mv_widget_set_text(button, "Click me");
    mv_widget_connect(button, MV_WIDGET_EVENT_ACTIVATE, on_click, &s, nullptr);
    if (s.frames > 0) {
        mv_app_add_timer(s.app, 10, 10, tick, &s, nullptr);
    }
    const int32_t code = mv_app_run(s.app);
    mv_app_destroy(s.app);
    return code;
}
