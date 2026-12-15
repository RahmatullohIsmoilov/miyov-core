// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Framework mode (Layer 2): all 12 core widgets in one window, built with
// the declarative widget tree and driven by vx_app_run().
//
//   * chrome presets switch instantly at runtime: pick macOS / Windows 11 /
//     Linux in the "Window style" radio group, or press Ctrl+Shift+M,
//   * dark mode: the "Dark mode" switch or Ctrl+D (a signal bound both ways),
//   * every widget works with the keyboard alone (Tab / Shift+Tab, arrows,
//     Space, Enter, Escape, Shift+F10 for context menus) and is published to
//     screen readers (Narrator / NVDA, Orca),
//   * Ctrl+Q quits.
//
// Usage: widget_gallery [--frames N] [--startup] [--rows N]
//                       [--measure-idle S] [--measure-list S] [--chrome NAME]
//   --frames N         quit after N presented frames (CI smoke test)
//   --startup          exit as soon as the first frame is presented (the
//                      startup benchmark times process start to this exit)
//   --rows N           rows in the list (default 10000)
//   --measure-idle S   after the first frame and a settle (2 s, or until the
//                      idle GPU release has run, 11.5 s by default), idle S
//                      seconds, then print CPU, wakeups of all threads and
//                      private memory; exit 3 if over budget (< 20 MB
//                      private working set, ~0% CPU, <= 1 wakeup per second)
//   --measure-list S   scroll the whole list (keyboard paging, then jumps to
//                      random rows), settle S seconds, then check private
//                      memory < 30 MB with the 10,000-row list open and
//                      scrolled; exit 3 if over
//   --chrome NAME      macos | win11 | linux | native (default: per OS)

#include <vexel/vexel.h>

#include "../common/process_probe.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

using Clock = std::chrono::steady_clock;

constexpr double kIdleMemoryBudgetMb = 20.0;
constexpr double kListMemoryBudgetMb = 30.0;
constexpr double kIdleCpuBudget = 0.005; // fraction of one core
constexpr double kWakeupsPerSecond = 1.0;

struct Options {
    long frames = -1;
    bool startup = false;
    size_t rows = 10000;
    double measure_idle = 0.0;
    double measure_list = 0.0;
    uint32_t chrome = VX_CHROME_APP_DEFAULT;
};

struct Gallery {
    Options opt;
    vx_app *app = nullptr;
    vx_ui_window *win = nullptr;
    vx_widget *status = nullptr;
    vx_widget *chrome_radio = nullptr;
    vx_widget *list = nullptr;
    vx_widget *dialog = nullptr;
    vx_widget *name = nullptr;
    vx_signal *dark = nullptr;
    int exit_code = 0;

    // Measurement state.
    double cpu0 = 0.0;
    vx_probe::WakeupSnapshot wake0;
    Clock::time_point t0{};
    int phase = 0;
};

Gallery *g_gallery = nullptr;

void set_status(const char *what, const char *detail = nullptr) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s%s%s", what, detail != nullptr ? ": " : "", detail != nullptr ? detail : "");
    vx_widget_set_text(g_gallery->status, buf);
}

const uint32_t kPresets[3] = {VX_CHROME_MACOS, VX_CHROME_WIN11, VX_CHROME_LINUX};

uint32_t preset_index(uint32_t chrome) {
    for (uint32_t i = 0; i < 3; ++i) {
        if (kPresets[i] == chrome) {
            return i;
        }
    }
    return 1;
}

// ---- callbacks -------------------------------------------------------------------

void on_chrome_changed(vx_widget *w, uint32_t, void *) {
    const long i = std::lround(vx_widget_get_value(w));
    if (i < 0 || i > 2) {
        return;
    }
    if (vx_ui_window_set_chrome(g_gallery->win, kPresets[i]) == VX_OK) {
        set_status("Window style", vx_ui_window_theme(g_gallery->win));
    }
}

bool cycle_chrome(vx_ui_window *win, uint32_t, void *) {
    const uint32_t next = (preset_index(vx_ui_window_get_chrome(win)) + 1U) % 3U;
    vx_widget_set_value(g_gallery->chrome_radio, static_cast<double>(next)); // ON_CHANGE switches
    return true;
}

bool toggle_dark(vx_ui_window *, uint32_t, void *) {
    vx_signal_set_number(g_gallery->dark, vx_signal_get_number(g_gallery->dark) != 0.0 ? 0.0 : 1.0);
    return true;
}

bool quit(vx_ui_window *, uint32_t, void *) {
    vx_app_quit(g_gallery->app, 0);
    return true;
}

void on_dark(vx_signal *s, void *) {
    vx_app_set_color_scheme(g_gallery->app,
                            vx_signal_get_number(s) != 0.0 ? VX_COLOR_SCHEME_DARK : VX_COLOR_SCHEME_LIGHT);
}

void on_button(vx_widget *w, uint32_t, void *) {
    char text[64];
    vx_widget_get_text(w, text, sizeof(text));
    set_status("Pressed", text);
}

void on_open_dialog(vx_widget *, uint32_t, void *) { vx_widget_open(g_gallery->dialog, nullptr); }

void on_dialog_button(vx_widget *w, uint32_t, void *) {
    char text[64];
    vx_widget_get_text(w, text, sizeof(text));
    vx_widget_close(g_gallery->dialog);
    set_status("Dialog", text);
}

void on_submit(vx_widget *w, uint32_t, void *) {
    char text[128];
    vx_widget_get_text(w, text, sizeof(text));
    set_status("Hello", text[0] != '\0' ? text : "(empty)");
}

void on_value(vx_widget *w, uint32_t, void *userdata) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%s = %.0f", static_cast<const char *>(userdata), vx_widget_get_value(w));
    set_status(buf);
}

void on_row(vx_widget *w, uint32_t, void *) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "Opened row %.0f", vx_widget_get_value(w) + 1.0);
    set_status(buf);
}

void on_menu(vx_widget *w, uint32_t, void *) {
    static const char *names[] = {"Cut", "Copy", "Paste", "Select all"};
    const long i = std::lround(vx_widget_get_value(w));
    set_status("Menu", i >= 0 && i < 4 ? names[i] : "?");
}

size_t row_text(size_t index, char *buffer, size_t size, void *) {
    static const char *kinds[] = {"Document", "Spreadsheet", "Image", "Archive", "Presentation"};
    const int n = std::snprintf(buffer, size, "%s %zu  \xC2\xB7  %zu KB", kinds[index % 5], index + 1,
                                (index * 37U) % 900U + 12U);
    return n < 0 ? 0U : static_cast<size_t>(n);
}

// ---- building the UI -----------------------------------------------------------------

vx_widget *add(vx_widget *parent, uint32_t kind, const char *text = nullptr) {
    vx_widget *w = nullptr;
    if (vx_widget_create(parent, kind, &w) != VX_OK) {
        std::fprintf(stderr, "widget_gallery: cannot create widget %u\n", kind);
        std::exit(1);
    }
    if (text != nullptr) {
        vx_widget_set_text(w, text);
    }
    return w;
}

void grow(vx_widget *w, float basis_width) {
    vx_layout_style st{};
    vx_widget_get_style(w, &st);
    st.flex_grow = 1.0f;
    st.flex_shrink = 1.0f;
    st.flex_basis = vx_dimension{basis_width, VX_UNIT_POINTS};
    st.align_items = VX_ALIGN_STRETCH;
    vx_widget_set_style(w, &st);
}

void build(Gallery &g) {
    vx_widget *root = vx_ui_window_root(g.win);
    add(root, VX_WIDGET_LABEL, "VexelUI widget gallery");
    vx_widget *columns = add(root, VX_WIDGET_ROW);
    {
        vx_layout_style st{};
        vx_widget_get_style(columns, &st);
        st.align_items = VX_ALIGN_START;
        st.column_gap = 24.0f;
        st.width = vx_dimension{100.0f, VX_UNIT_PERCENT};
        st.flex_grow = 1.0f;
        vx_widget_set_style(columns, &st);
    }

    // Left column: controls.
    vx_widget *left = add(columns, VX_WIDGET_COLUMN);
    grow(left, 300.0f);
    vx_widget *buttons = add(left, VX_WIDGET_ROW);
    vx_widget *save = add(buttons, VX_WIDGET_BUTTON, "Save");
    vx_widget_connect(save, VX_WIDGET_ON_ACTIVATE, on_button, nullptr, nullptr);
    vx_widget *open = add(buttons, VX_WIDGET_BUTTON, "Open dialog\xE2\x80\xA6");
    vx_widget_connect(open, VX_WIDGET_ON_ACTIVATE, on_open_dialog, nullptr, nullptr);

    g.name = add(left, VX_WIDGET_TEXT_INPUT);
    vx_widget_set_placeholder(g.name, "Your name (Enter to greet)");
    vx_widget_set_accessible_label(g.name, "Name");
    vx_widget_set_size(g.name, 280.0f, 0.0f);
    vx_widget_connect(g.name, VX_WIDGET_ON_SUBMIT, on_submit, nullptr, nullptr);

    vx_widget *check = add(left, VX_WIDGET_CHECKBOX, "Remember me");
    vx_widget_connect(check, VX_WIDGET_ON_CHANGE, on_value, const_cast<char *>("Remember me"), nullptr);

    vx_widget *dark = add(left, VX_WIDGET_TOGGLE, "Dark mode");
    vx_signal_create_number(g.app, 0.0, &g.dark);
    vx_widget_bind(dark, VX_WIDGET_PROP_VALUE, g.dark); // two-way: Ctrl+D moves the switch
    vx_signal_subscribe(g.dark, on_dark, nullptr, nullptr);

    g.chrome_radio = add(left, VX_WIDGET_RADIO_GROUP, "Window style");
    vx_widget_add_item(g.chrome_radio, "macOS");
    vx_widget_add_item(g.chrome_radio, "Windows 11");
    vx_widget_add_item(g.chrome_radio, "Linux");
    vx_widget_set_value(g.chrome_radio, static_cast<double>(preset_index(vx_ui_window_get_chrome(g.win))));
    vx_widget_connect(g.chrome_radio, VX_WIDGET_ON_CHANGE, on_chrome_changed, nullptr, nullptr);

    vx_widget *volume_label = add(left, VX_WIDGET_LABEL);
    vx_widget *volume = add(left, VX_WIDGET_SLIDER, "Volume");
    vx_widget_set_range(volume, 0.0, 100.0, 1.0);
    vx_widget_set_size(volume, 240.0f, 0.0f);
    vx_signal *level = nullptr;
    vx_signal_create_number(g.app, 60.0, &level);
    vx_widget_bind(volume, VX_WIDGET_PROP_VALUE, level);
    vx_signal *level_text = nullptr;
    vx_signal_create_computed(
        g.app, VX_SIGNAL_TEXT, &level, 1,
        [](vx_signal *target, void *userdata) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "Volume: %.0f%%", vx_signal_get_number(static_cast<vx_signal *>(userdata)));
            vx_signal_set_text(target, buf);
        },
        level, &level_text);
    vx_widget_bind(volume_label, VX_WIDGET_PROP_TEXT, level_text);

    vx_widget *color = add(left, VX_WIDGET_DROPDOWN, "Accent color");
    vx_widget_set_placeholder(color, "Pick a color");
    for (const char *c : {"Blue", "Green", "Orange", "Purple", "Graphite"}) {
        vx_widget_add_item(color, c);
    }
    vx_widget_connect(color, VX_WIDGET_ON_CHANGE, on_value, const_cast<char *>("Accent color"), nullptr);

    vx_widget *log = add(left, VX_WIDGET_SCROLL_VIEW, "Release notes");
    vx_widget_set_size(log, 300.0f, 120.0f);
    for (const char *line : {"Phase 3 brings the declarative widget tree.",
                             "Signals bind values to widgets both ways.",
                             "Chrome presets switch at runtime.",
                             "Lists only draw the rows you can see.",
                             "Tab reaches every control; Shift+F10 opens menus.",
                             "Screen readers see each widget and its state.",
                             "Idle windows use no CPU at all."}) {
        add(log, VX_WIDGET_LABEL, line);
    }

    // Right column: the virtualized list.
    vx_widget *right = add(columns, VX_WIDGET_COLUMN);
    grow(right, 320.0f);
    char heading[64];
    std::snprintf(heading, sizeof(heading), "Files (%zu)", g.opt.rows);
    add(right, VX_WIDGET_LABEL, heading);
    g.list = add(right, VX_WIDGET_LIST_VIEW, "Files");
    vx_widget_set_size(g.list, 0.0f, 360.0f);
    {
        vx_layout_style st{};
        vx_widget_get_style(g.list, &st);
        st.align_self = VX_ALIGN_STRETCH;
        st.width = vx_dimension{0.0f, VX_UNIT_AUTO};
        vx_widget_set_style(g.list, &st);
    }
    vx_list_view_set_source(g.list, g.opt.rows, row_text, nullptr);
    vx_widget_connect(g.list, VX_WIDGET_ON_ACTIVATE, on_row, nullptr, nullptr);

    g.status = add(root, VX_WIDGET_LABEL, "Ready. Tab moves between controls.");

    // Context menu on the name field and the list.
    vx_widget *menu = add(root, VX_WIDGET_CONTEXT_MENU, "Edit");
    for (const char *m : {"Cut", "Copy", "Paste", "Select all"}) {
        vx_widget_add_item(menu, m);
    }
    vx_widget_connect(menu, VX_WIDGET_ON_ACTIVATE, on_menu, nullptr, nullptr);
    vx_widget_set_context_menu(g.name, menu);
    vx_widget_set_context_menu(g.list, menu);

    // The dialog.
    g.dialog = add(root, VX_WIDGET_MODAL, "Discard changes?");
    add(g.dialog, VX_WIDGET_LABEL, "Your edits since the last save will be lost.");
    vx_widget *actions = add(g.dialog, VX_WIDGET_ROW);
    {
        vx_layout_style st{};
        vx_widget_get_style(actions, &st);
        st.justify_content = VX_ALIGN_END;
        vx_widget_set_style(actions, &st);
    }
    vx_widget *keep = add(actions, VX_WIDGET_BUTTON, "Keep editing");
    vx_widget *discard = add(actions, VX_WIDGET_BUTTON, "Discard");
    vx_widget_connect(keep, VX_WIDGET_ON_ACTIVATE, on_dialog_button, nullptr, nullptr);
    vx_widget_connect(discard, VX_WIDGET_ON_ACTIVATE, on_dialog_button, nullptr, nullptr);

    vx_ui_window_add_shortcut(g.win, VX_KEY_M, VX_MOD_CTRL | VX_MOD_SHIFT, cycle_chrome, nullptr, nullptr);
    vx_ui_window_add_shortcut(g.win, VX_KEY_D, VX_MOD_CTRL, toggle_dark, nullptr, nullptr);
    vx_ui_window_add_shortcut(g.win, VX_KEY_Q, VX_MOD_CTRL, quit, nullptr, nullptr);
}

// ---- automation and budgets ----------------------------------------------------------

uint64_t frames_presented(Gallery &g) {
    vx_ui_frame_stats st{};
    st.struct_size = sizeof(st);
    vx_ui_window_get_frame_stats(g.win, &st);
    return st.frames;
}

void key(Gallery &g, uint32_t keycode, uint32_t mods = 0) {
    vx_event e{};
    e.struct_size = sizeof(e);
    e.type = VX_EVENT_KEY;
    e.data.key.keycode = keycode;
    e.data.key.modifiers = mods;
    e.data.key.pressed = true;
    vx_ui_window_dispatch_event(g.win, &e);
    vx_ui_window_update(g.win);
}

// The framework releases an idle window's GPU device after
// VEXEL_GPU_IDLE_RELEASE_SECONDS (default 10, "off" = never). That release
// wakes threads and ends driver threads, so measure after it, like
// hello_window does.
double settle_seconds() {
    double release = 10.0;
    std::string env;
#if defined(_MSC_VER)
    char *value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, "VEXEL_GPU_IDLE_RELEASE_SECONDS") == 0 && value != nullptr) {
        env = value;
    }
    std::free(value);
#else
    if (const char *value = std::getenv("VEXEL_GPU_IDLE_RELEASE_SECONDS")) {
        env = value;
    }
#endif
    if (env == "off") {
        release = -1.0;
    } else if (!env.empty()) {
        release = std::strtod(env.c_str(), nullptr);
    }
    return std::max(2.0, release + 1.5);
}

// Wakeups between two snapshots. Linux: the process total, exited threads
// included. Windows: only live threads are listed, so a thread that ended
// would make the total go down; add up each thread's own increase instead
// (threads that started count from 0).
double wakeups_between(const vx_probe::WakeupSnapshot &a, const vx_probe::WakeupSnapshot &b) {
    if (!a.ok || !b.ok) {
        return 0.0;
    }
#if defined(_WIN32)
    uint64_t sum = 0;
    for (const auto &t : b.threads) {
        uint64_t before = 0;
        for (const auto &o : a.threads) {
            if (o.id == t.id) {
                before = o.switches;
            }
        }
        sum += t.switches >= before ? t.switches - before : 0U;
    }
    return static_cast<double>(sum);
#else
    return b.total >= a.total ? static_cast<double>(b.total - a.total) : 0.0;
#endif
}

void begin_measure(Gallery &g) {
    g.cpu0 = vx_probe::process_cpu_seconds();
    g.wake0 = vx_probe::wakeup_snapshot(false);
    g.t0 = Clock::now();
}

// Returns false if over budget.
bool end_measure(Gallery &g, double memory_budget_mb, bool check_idle, const char *what) {
    const double secs = std::chrono::duration<double>(Clock::now() - g.t0).count();
    const double cpu = (vx_probe::process_cpu_seconds() - g.cpu0) / secs;
    const vx_probe::WakeupSnapshot wake1 = vx_probe::wakeup_snapshot(true);
    // The two timer wakeups that start and stop this measurement are ours.
    const double wakes = wakeups_between(g.wake0, wake1) - 1.0;
    double shared = 0.0;
    const double mem = vx_probe::resident_mb(&shared);
    const double per_s = std::max(0.0, wakes) / secs;
    std::printf("%s: %.1f s, CPU %.2f%%, wakeups %.2f/s, private memory %.1f MB (budget %.0f MB), "
                "shared %.1f MB\n",
                what, secs, cpu * 100.0, per_s, mem, memory_budget_mb, shared);
    bool ok = mem >= 0.0 && mem < memory_budget_mb;
    if (check_idle) {
        ok = ok && cpu <= kIdleCpuBudget && per_s <= kWakeupsPerSecond;
    }
    if (!ok) {
        for (const auto &t : wake1.threads) {
            uint64_t before = 0;
            for (const auto &b : g.wake0.threads) {
                if (b.id == t.id) {
                    before = b.switches;
                }
            }
            std::printf("  thread %lu %-20s wakeups %llu\n", t.id, t.name.c_str(),
                        static_cast<unsigned long long>(t.switches >= before ? t.switches - before : 0U));
        }
    }
    std::printf("%s\n", ok ? "PASS" : "FAIL: over budget");
    return ok;
}

void scroll_through_list(Gallery &g) {
    vx_widget_focus(g.list);
    key(g, VX_KEY_HOME);
    for (int i = 0; i < 200; ++i) {
        key(g, VX_KEY_PAGE_DOWN);
    }
    unsigned seed = 12345U;
    for (int i = 0; i < 200; ++i) {
        seed = seed * 1103515245U + 12345U;
        vx_list_view_scroll_to(g.list, (seed >> 8U) % g.opt.rows);
        vx_ui_window_update(g.win);
    }
    key(g, VX_KEY_END);
    for (int i = 0; i < 50; ++i) {
        key(g, VX_KEY_PAGE_UP);
    }
}

// VEXEL_STARTUP_TRACE=1: the framework lists its start-up steps on stderr
// at the first frame; --startup adds the moment the process exits.
bool startup_trace_on() {
    std::string env;
#if defined(_MSC_VER)
    char *value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, "VEXEL_STARTUP_TRACE") == 0 && value != nullptr) {
        env = value;
    }
    std::free(value);
#else
    if (const char *value = std::getenv("VEXEL_STARTUP_TRACE")) {
        env = value;
    }
#endif
    return !env.empty() && env != "0";
}

void poll(vx_app *app, void *) {
    Gallery &g = *g_gallery;
    const uint64_t frames = frames_presented(g);
    if (frames == 0) {
        return;
    }
    if (g.opt.startup) {
        if (startup_trace_on()) {
            std::fprintf(stderr, "  %8.1f           exit (--startup)\n", vx_process_uptime_ms());
            std::fflush(stderr);
        }
        std::fflush(stdout);
        std::_Exit(0); // the benchmark times process start to here
    }
    if (g.opt.frames >= 0) {
        if (frames >= static_cast<uint64_t>(g.opt.frames)) {
            vx_app_quit(app, 0);
        } else {
            key(g, VX_KEY_TAB); // nothing animates: move focus to present the next frame
        }
    }
}

void measure_step(vx_app *app, void *) {
    Gallery &g = *g_gallery;
    const bool list = g.opt.measure_list > 0.0;
    if (g.phase == 0) {
        if (list) {
            scroll_through_list(g);
        }
        // Settle (trims run 1 s after the last frame, the GPU release
        // after VEXEL_GPU_IDLE_RELEASE_SECONDS), then measure.
        g.phase = 1;
        vx_app_add_timer(app, static_cast<uint32_t>(settle_seconds() * 1000.0), 0, measure_step, nullptr,
                         nullptr);
        return;
    }
    if (g.phase == 1) {
        g.phase = 2;
        begin_measure(g);
        const double secs = list ? g.opt.measure_list : g.opt.measure_idle;
        vx_app_add_timer(app, static_cast<uint32_t>(secs * 1000.0), 0, measure_step, nullptr, nullptr);
        return;
    }
    const bool ok = list ? end_measure(g, kListMemoryBudgetMb, false, "list10k")
                         : end_measure(g, kIdleMemoryBudgetMb, true, "idle");
    vx_app_quit(app, ok ? 0 : 3);
}

bool parse(int argc, char **argv, Options &o) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool has_next = i + 1 < argc;
        if (a == "--frames" && has_next) {
            o.frames = std::strtol(argv[++i], nullptr, 10);
        } else if (a == "--startup") {
            o.startup = true;
        } else if (a == "--rows" && has_next) {
            o.rows = static_cast<size_t>(std::strtoull(argv[++i], nullptr, 10));
        } else if (a == "--measure-idle" && has_next) {
            o.measure_idle = std::strtod(argv[++i], nullptr);
        } else if (a == "--measure-list" && has_next) {
            o.measure_list = std::strtod(argv[++i], nullptr);
        } else if (a == "--chrome" && has_next) {
            const std::string c = argv[++i];
            o.chrome = c == "macos"   ? VX_CHROME_MACOS
                       : c == "win11" ? VX_CHROME_WIN11
                       : c == "linux" ? VX_CHROME_LINUX
                                      : VX_CHROME_NATIVE;
        } else {
            std::fprintf(stderr, "usage: widget_gallery [--frames N] [--startup] [--rows N] "
                                 "[--measure-idle S] [--measure-list S] [--chrome macos|win11|linux|native]\n");
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char **argv) {
    Gallery g;
    if (!parse(argc, argv, g.opt)) {
        return 2;
    }
    g_gallery = &g;

    vx_app_desc ad{};
    ad.struct_size = sizeof(ad);
    ad.name = "VexelUI Widget Gallery";
#if defined(_WIN32)
    ad.chrome = VX_CHROME_WIN11;
#elif defined(__APPLE__)
    ad.chrome = VX_CHROME_MACOS;
#else
    ad.chrome = VX_CHROME_LINUX;
#endif
    if (vx_app_create(&ad, &g.app) != VX_OK) {
        std::fprintf(stderr, "widget_gallery: vx_app_create failed\n");
        return 1;
    }
    vx_ui_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.title = "VexelUI Widget Gallery";
    wd.width = 900;
    wd.height = 720;
    wd.flags = VX_WINDOW_RESIZABLE;
    wd.chrome = g.opt.chrome;
    if (vx_ui_window_create(g.app, &wd, &g.win) != VX_OK) {
        std::fprintf(stderr, "widget_gallery: cannot create the window\n");
        vx_app_destroy(g.app);
        return 1;
    }
    build(g);

    if (g.opt.startup || g.opt.frames >= 0) {
        vx_app_add_timer(g.app, 1, 1, poll, nullptr, nullptr);
    }
    if (g.opt.measure_idle > 0.0 || g.opt.measure_list > 0.0) {
        vx_app_add_timer(g.app, 300, 0, measure_step, nullptr, nullptr);
    }
    const int32_t code = vx_app_run(g.app);
    vx_app_destroy(g.app);
    return code;
}
