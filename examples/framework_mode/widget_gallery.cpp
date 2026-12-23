// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Framework mode (Layer 2): all 12 core widgets in one window, built with
// the declarative widget tree and driven by mv_app_run().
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

#include <miyov/miyov.h>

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
    uint32_t chrome = MV_CHROME_APP_DEFAULT;
};

struct Gallery {
    Options opt;
    mv_app *app = nullptr;
    mv_ui_window *win = nullptr;
    mv_widget *status = nullptr;
    mv_widget *chrome_radio = nullptr;
    mv_widget *list = nullptr;
    mv_widget *dialog = nullptr;
    mv_widget *name = nullptr;
    mv_signal *dark = nullptr;
    int exit_code = 0;

    // Measurement state.
    double cpu0 = 0.0;
    mv_probe::WakeupSnapshot wake0;
    Clock::time_point t0{};
    int phase = 0;
    int attempts = 0;
    bool only_woken = false; // over budget by wakeups and nothing else
};

Gallery *g_gallery = nullptr;

void set_status(const char *what, const char *detail = nullptr) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s%s%s", what, detail != nullptr ? ": " : "", detail != nullptr ? detail : "");
    mv_widget_set_text(g_gallery->status, buf);
}

const uint32_t kPresets[3] = {MV_CHROME_MACOS, MV_CHROME_WIN11, MV_CHROME_LINUX};

uint32_t preset_index(uint32_t chrome) {
    for (uint32_t i = 0; i < 3; ++i) {
        if (kPresets[i] == chrome) {
            return i;
        }
    }
    return 1;
}

// ---- callbacks -------------------------------------------------------------------

void on_chrome_changed(mv_widget *w, uint32_t, void *) {
    const long i = std::lround(mv_widget_get_value(w));
    if (i < 0 || i > 2) {
        return;
    }
    if (mv_ui_window_set_chrome(g_gallery->win, kPresets[i]) == MV_OK) {
        set_status("Window style", mv_ui_window_theme(g_gallery->win));
    }
}

bool cycle_chrome(mv_ui_window *win, uint32_t, void *) {
    const uint32_t next = (preset_index(mv_ui_window_get_chrome(win)) + 1U) % 3U;
    mv_widget_set_value(g_gallery->chrome_radio, static_cast<double>(next)); // ON_CHANGE switches
    return true;
}

bool toggle_dark(mv_ui_window *, uint32_t, void *) {
    mv_signal_set_number(g_gallery->dark, mv_signal_get_number(g_gallery->dark) != 0.0 ? 0.0 : 1.0);
    return true;
}

bool quit(mv_ui_window *, uint32_t, void *) {
    mv_app_quit(g_gallery->app, 0);
    return true;
}

void on_dark(mv_signal *s, void *) {
    mv_app_set_color_scheme(g_gallery->app,
                            mv_signal_get_number(s) != 0.0 ? MV_COLOR_SCHEME_DARK : MV_COLOR_SCHEME_LIGHT);
}

void on_button(mv_widget *w, uint32_t, void *) {
    char text[64];
    mv_widget_get_text(w, text, sizeof(text));
    set_status("Pressed", text);
}

void on_open_dialog(mv_widget *, uint32_t, void *) { mv_widget_open(g_gallery->dialog, nullptr); }

void on_dialog_button(mv_widget *w, uint32_t, void *) {
    char text[64];
    mv_widget_get_text(w, text, sizeof(text));
    mv_widget_close(g_gallery->dialog);
    set_status("Dialog", text);
}

void on_submit(mv_widget *w, uint32_t, void *) {
    char text[128];
    mv_widget_get_text(w, text, sizeof(text));
    set_status("Hello", text[0] != '\0' ? text : "(empty)");
}

void on_value(mv_widget *w, uint32_t, void *userdata) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%s = %.0f", static_cast<const char *>(userdata), mv_widget_get_value(w));
    set_status(buf);
}

void on_row(mv_widget *w, uint32_t, void *) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "Opened row %.0f", mv_widget_get_value(w) + 1.0);
    set_status(buf);
}

void on_menu(mv_widget *w, uint32_t, void *) {
    static const char *names[] = {"Cut", "Copy", "Paste", "Select all"};
    const long i = std::lround(mv_widget_get_value(w));
    set_status("Menu", i >= 0 && i < 4 ? names[i] : "?");
}

size_t row_text(size_t index, char *buffer, size_t size, void *) {
    static const char *kinds[] = {"Document", "Spreadsheet", "Image", "Archive", "Presentation"};
    const int n = std::snprintf(buffer, size, "%s %zu  \xC2\xB7  %zu KB", kinds[index % 5], index + 1,
                                (index * 37U) % 900U + 12U);
    return n < 0 ? 0U : static_cast<size_t>(n);
}

// ---- building the UI -----------------------------------------------------------------

mv_widget *add(mv_widget *parent, uint32_t kind, const char *text = nullptr) {
    mv_widget *w = nullptr;
    if (mv_widget_create(parent, kind, &w) != MV_OK) {
        std::fprintf(stderr, "widget_gallery: cannot create widget %u\n", kind);
        std::exit(1);
    }
    if (text != nullptr) {
        mv_widget_set_text(w, text);
    }
    return w;
}

void grow(mv_widget *w, float basis_width) {
    mv_layout_style st{};
    st.struct_size = sizeof(st);
    mv_widget_get_layout_style(w, &st);
    st.flex_grow = 1.0f;
    st.flex_shrink = 1.0f;
    st.flex_basis = mv_dimension{basis_width, MV_UNIT_POINTS};
    st.align_items = MV_ALIGN_STRETCH;
    mv_widget_set_layout_style(w, &st);
}

void build(Gallery &g) {
    mv_widget *root = mv_ui_window_root(g.win);
    add(root, MV_WIDGET_LABEL, "MiyovUI widget gallery");
    mv_widget *columns = add(root, MV_WIDGET_ROW);
    {
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_widget_get_layout_style(columns, &st);
        st.align_items = MV_ALIGN_START;
        st.column_gap = 24.0f;
        st.width = mv_dimension{100.0f, MV_UNIT_PERCENT};
        st.flex_grow = 1.0f;
        mv_widget_set_layout_style(columns, &st);
    }

    // Left column: controls.
    mv_widget *left = add(columns, MV_WIDGET_COLUMN);
    grow(left, 300.0f);
    mv_widget *buttons = add(left, MV_WIDGET_ROW);
    mv_widget *save = add(buttons, MV_WIDGET_BUTTON, "Save");
    mv_widget_connect(save, MV_WIDGET_EVENT_ACTIVATE, on_button, nullptr, nullptr);
    mv_widget *open = add(buttons, MV_WIDGET_BUTTON, "Open dialog\xE2\x80\xA6");
    mv_widget_connect(open, MV_WIDGET_EVENT_ACTIVATE, on_open_dialog, nullptr, nullptr);

    g.name = add(left, MV_WIDGET_TEXT_INPUT);
    mv_widget_set_placeholder(g.name, "Your name (Enter to greet)");
    mv_widget_set_accessible_label(g.name, "Name");
    mv_widget_set_size(g.name, 280.0f, 0.0f);
    mv_widget_connect(g.name, MV_WIDGET_EVENT_SUBMIT, on_submit, nullptr, nullptr);

    mv_widget *check = add(left, MV_WIDGET_CHECKBOX, "Remember me");
    mv_widget_connect(check, MV_WIDGET_EVENT_CHANGE, on_value, const_cast<char *>("Remember me"), nullptr);

    mv_widget *dark = add(left, MV_WIDGET_TOGGLE, "Dark mode");
    mv_signal_create_number(g.app, 0.0, &g.dark);
    mv_widget_bind(dark, MV_WIDGET_PROP_VALUE, g.dark); // two-way: Ctrl+D moves the switch
    mv_signal_subscribe(g.dark, on_dark, nullptr, nullptr);

    g.chrome_radio = add(left, MV_WIDGET_RADIO_GROUP, "Window style");
    mv_widget_add_item(g.chrome_radio, "macOS");
    mv_widget_add_item(g.chrome_radio, "Windows 11");
    mv_widget_add_item(g.chrome_radio, "Linux");
    mv_widget_set_value(g.chrome_radio, static_cast<double>(preset_index(mv_ui_window_get_chrome(g.win))));
    mv_widget_connect(g.chrome_radio, MV_WIDGET_EVENT_CHANGE, on_chrome_changed, nullptr, nullptr);

    mv_widget *volume_label = add(left, MV_WIDGET_LABEL);
    mv_widget *volume = add(left, MV_WIDGET_SLIDER, "Volume");
    mv_widget_set_range(volume, 0.0, 100.0, 1.0);
    mv_widget_set_size(volume, 240.0f, 0.0f);
    mv_signal *level = nullptr;
    mv_signal_create_number(g.app, 60.0, &level);
    mv_widget_bind(volume, MV_WIDGET_PROP_VALUE, level);
    mv_signal *level_text = nullptr;
    mv_signal_create_computed(
        g.app, MV_SIGNAL_TEXT, &level, 1,
        [](mv_signal *target, void *userdata) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "Volume: %.0f%%", mv_signal_get_number(static_cast<mv_signal *>(userdata)));
            mv_signal_set_text(target, buf);
        },
        level, &level_text);
    mv_widget_bind(volume_label, MV_WIDGET_PROP_TEXT, level_text);

    mv_widget *color = add(left, MV_WIDGET_DROPDOWN, "Accent color");
    mv_widget_set_placeholder(color, "Pick a color");
    for (const char *c : {"Blue", "Green", "Orange", "Purple", "Graphite"}) {
        mv_widget_add_item(color, c);
    }
    mv_widget_connect(color, MV_WIDGET_EVENT_CHANGE, on_value, const_cast<char *>("Accent color"), nullptr);

    mv_widget *log = add(left, MV_WIDGET_SCROLL_VIEW, "Release notes");
    mv_widget_set_size(log, 300.0f, 120.0f);
    for (const char *line : {"Phase 3 brings the declarative widget tree.",
                             "Signals bind values to widgets both ways.",
                             "Chrome presets switch at runtime.",
                             "Lists only draw the rows you can see.",
                             "Tab reaches every control; Shift+F10 opens menus.",
                             "Screen readers see each widget and its state.",
                             "Idle windows use no CPU at all."}) {
        add(log, MV_WIDGET_LABEL, line);
    }

    // Right column: the virtualized list.
    mv_widget *right = add(columns, MV_WIDGET_COLUMN);
    grow(right, 320.0f);
    char heading[64];
    std::snprintf(heading, sizeof(heading), "Files (%zu)", g.opt.rows);
    add(right, MV_WIDGET_LABEL, heading);
    g.list = add(right, MV_WIDGET_LIST_VIEW, "Files");
    mv_widget_set_size(g.list, 0.0f, 360.0f);
    {
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_widget_get_layout_style(g.list, &st);
        st.align_self = MV_ALIGN_STRETCH;
        st.width = mv_dimension{0.0f, MV_UNIT_AUTO};
        mv_widget_set_layout_style(g.list, &st);
    }
    mv_list_view_set_source(g.list, g.opt.rows, row_text, nullptr);
    mv_widget_connect(g.list, MV_WIDGET_EVENT_ACTIVATE, on_row, nullptr, nullptr);

    g.status = add(root, MV_WIDGET_LABEL, "Ready. Tab moves between controls.");

    // Context menu on the name field and the list.
    mv_widget *menu = add(root, MV_WIDGET_CONTEXT_MENU, "Edit");
    for (const char *m : {"Cut", "Copy", "Paste", "Select all"}) {
        mv_widget_add_item(menu, m);
    }
    mv_widget_connect(menu, MV_WIDGET_EVENT_ACTIVATE, on_menu, nullptr, nullptr);
    mv_widget_set_context_menu(g.name, menu);
    mv_widget_set_context_menu(g.list, menu);

    // The dialog.
    g.dialog = add(root, MV_WIDGET_MODAL, "Discard changes?");
    add(g.dialog, MV_WIDGET_LABEL, "Your edits since the last save will be lost.");
    mv_widget *actions = add(g.dialog, MV_WIDGET_ROW);
    {
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_widget_get_layout_style(actions, &st);
        st.justify_content = MV_ALIGN_END;
        mv_widget_set_layout_style(actions, &st);
    }
    mv_widget *keep = add(actions, MV_WIDGET_BUTTON, "Keep editing");
    mv_widget *discard = add(actions, MV_WIDGET_BUTTON, "Discard");
    mv_widget_connect(keep, MV_WIDGET_EVENT_ACTIVATE, on_dialog_button, nullptr, nullptr);
    mv_widget_connect(discard, MV_WIDGET_EVENT_ACTIVATE, on_dialog_button, nullptr, nullptr);

    mv_ui_window_add_shortcut(g.win, MV_KEY_M, MV_MOD_CTRL | MV_MOD_SHIFT, cycle_chrome, nullptr, nullptr);
    mv_ui_window_add_shortcut(g.win, MV_KEY_D, MV_MOD_CTRL, toggle_dark, nullptr, nullptr);
    mv_ui_window_add_shortcut(g.win, MV_KEY_Q, MV_MOD_CTRL, quit, nullptr, nullptr);
}

// ---- automation and budgets ----------------------------------------------------------

uint64_t frames_presented(Gallery &g) {
    mv_ui_frame_stats st{};
    st.struct_size = sizeof(st);
    mv_ui_window_get_frame_stats(g.win, &st);
    return st.frames;
}

void key(Gallery &g, uint32_t keycode, uint32_t mods = 0) {
    mv_event e{};
    e.struct_size = sizeof(e);
    e.type = MV_EVENT_KEY;
    e.data.key.keycode = keycode;
    e.data.key.modifiers = mods;
    e.data.key.pressed = true;
    mv_ui_window_dispatch_event(g.win, &e);
    mv_ui_window_update(g.win);
}

// The framework releases an idle window's GPU device after
// MIYOV_GPU_IDLE_RELEASE_SECONDS (default 10, "off" = never). That release
// wakes threads and ends driver threads, so measure after it, like
// hello_window does.
double settle_seconds() {
    double release = 10.0;
    std::string env;
#if defined(_MSC_VER)
    char *value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, "MIYOV_GPU_IDLE_RELEASE_SECONDS") == 0 && value != nullptr) {
        env = value;
    }
    std::free(value);
#else
    if (const char *value = std::getenv("MIYOV_GPU_IDLE_RELEASE_SECONDS")) {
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
double wakeups_between(const mv_probe::WakeupSnapshot &a, const mv_probe::WakeupSnapshot &b) {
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
    g.cpu0 = mv_probe::process_cpu_seconds();
    g.wake0 = mv_probe::wakeup_snapshot(false);
    g.t0 = Clock::now();
}

// Returns false if over budget.
bool end_measure(Gallery &g, double memory_budget_mb, bool check_idle, const char *what) {
    const double secs = std::chrono::duration<double>(Clock::now() - g.t0).count();
    const double cpu = (mv_probe::process_cpu_seconds() - g.cpu0) / secs;
    const mv_probe::WakeupSnapshot wake1 = mv_probe::wakeup_snapshot(true);
    // The two timer wakeups that start and stop this measurement are ours.
    const double wakes = wakeups_between(g.wake0, wake1) - 1.0;
    double shared = 0.0;
    const double mem = mv_probe::resident_mb(&shared);
    const double per_s = std::max(0.0, wakes) / secs;
    std::printf("%s: %.1f s, CPU %.2f%%, wakeups %.2f/s, private memory %.1f MB (budget %.0f MB), "
                "shared %.1f MB\n",
                what, secs, cpu * 100.0, per_s, mem, memory_budget_mb, shared);
    bool ok = mem >= 0.0 && mem < memory_budget_mb;
    if (check_idle) {
        ok = ok && cpu <= kIdleCpuBudget && per_s <= kWakeupsPerSecond;
    }
    if (!ok) {
        std::printf("  memory read from the disk %llu times\n",
                    static_cast<unsigned long long>(wake1.page_reads - g.wake0.page_reads));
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
    g.only_woken = !ok && check_idle && mem >= 0.0 && mem < memory_budget_mb && cpu <= kIdleCpuBudget;
    std::printf("%s\n", ok ? "PASS" : "FAIL: over budget");
    return ok;
}

void scroll_through_list(Gallery &g) {
    mv_widget_focus(g.list);
    key(g, MV_KEY_HOME);
    for (int i = 0; i < 200; ++i) {
        key(g, MV_KEY_PAGE_DOWN);
    }
    unsigned seed = 12345U;
    for (int i = 0; i < 200; ++i) {
        seed = seed * 1103515245U + 12345U;
        mv_list_view_scroll_to(g.list, (seed >> 8U) % g.opt.rows);
        mv_ui_window_update(g.win);
    }
    key(g, MV_KEY_END);
    for (int i = 0; i < 50; ++i) {
        key(g, MV_KEY_PAGE_UP);
    }
}

// MIYOV_STARTUP_TRACE=1: the framework lists its start-up steps on stderr
// at the first frame; --startup adds the moment the process exits.
bool startup_trace_on() {
    std::string env;
#if defined(_MSC_VER)
    char *value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, "MIYOV_STARTUP_TRACE") == 0 && value != nullptr) {
        env = value;
    }
    std::free(value);
#else
    if (const char *value = std::getenv("MIYOV_STARTUP_TRACE")) {
        env = value;
    }
#endif
    return !env.empty() && env != "0";
}

void poll(mv_app *app, void *) {
    Gallery &g = *g_gallery;
    const uint64_t frames = frames_presented(g);
    if (frames == 0) {
        return;
    }
    if (g.opt.startup) {
        if (startup_trace_on()) {
            std::fprintf(stderr, "  %8.1f           exit (--startup)\n", mv_process_uptime_ms());
            std::fflush(stderr);
        }
        std::fflush(stdout);
        std::_Exit(0); // the benchmark times process start to here
    }
    if (g.opt.frames >= 0) {
        if (frames >= static_cast<uint64_t>(g.opt.frames)) {
            mv_app_quit(app, 0);
        } else {
            key(g, MV_KEY_TAB); // nothing animates: move focus to present the next frame
        }
    }
}

void measure_step(mv_app *app, void *) {
    Gallery &g = *g_gallery;
    const bool list = g.opt.measure_list > 0.0;
    if (g.phase == 0) {
        if (list) {
            scroll_through_list(g);
        }
        // Settle (trims run 1 s after the last frame, the GPU release
        // after MIYOV_GPU_IDLE_RELEASE_SECONDS), then measure.
        g.phase = 1;
        mv_app_add_timer(app, static_cast<uint32_t>(settle_seconds() * 1000.0), 0, measure_step, nullptr,
                         nullptr);
        return;
    }
    if (g.phase == 1) {
        g.phase = 2;
        begin_measure(g);
        const double secs = list ? g.opt.measure_list : g.opt.measure_idle;
        mv_app_add_timer(app, static_cast<uint32_t>(secs * 1000.0), 0, measure_step, nullptr, nullptr);
        return;
    }
    const bool ok = list ? end_measure(g, kListMemoryBudgetMb, false, "list10k")
                         : end_measure(g, kIdleMemoryBudgetMb, true, "idle");
    if (g.only_woken && ++g.attempts < mv_probe::kIdleMeasurements) {
        std::printf("%s: too many wakeups and nothing else; measuring again\n", list ? "list10k" : "idle");
        std::fflush(stdout);
        g.phase = 1;
        mv_app_add_timer(app, static_cast<uint32_t>(settle_seconds() * 1000.0), 0, measure_step, nullptr, nullptr);
        return;
    }
    mv_app_quit(app, ok ? 0 : 3);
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
            o.chrome = c == "macos"   ? MV_CHROME_MACOS
                       : c == "win11" ? MV_CHROME_WIN11
                       : c == "linux" ? MV_CHROME_LINUX
                                      : MV_CHROME_NATIVE;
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

    mv_app_desc ad{};
    ad.struct_size = sizeof(ad);
    ad.name = "MiyovUI Widget Gallery";
#if defined(_WIN32)
    ad.chrome = MV_CHROME_WIN11;
#elif defined(__APPLE__)
    ad.chrome = MV_CHROME_MACOS;
#else
    ad.chrome = MV_CHROME_LINUX;
#endif
    if (mv_app_create(&ad, &g.app) != MV_OK) {
        std::fprintf(stderr, "widget_gallery: mv_app_create failed\n");
        return 1;
    }
    mv_ui_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.title = "MiyovUI Widget Gallery";
    wd.width = 900;
    wd.height = 720;
    wd.flags = MV_WINDOW_RESIZABLE;
    wd.chrome = g.opt.chrome;
    if (mv_ui_window_create(g.app, &wd, &g.win) != MV_OK) {
        std::fprintf(stderr, "widget_gallery: cannot create the window\n");
        mv_app_destroy(g.app);
        return 1;
    }
    build(g);

    if (g.opt.startup || g.opt.frames >= 0) {
        mv_app_add_timer(g.app, 1, 1, poll, nullptr, nullptr);
    }
    if (g.opt.measure_idle > 0.0 || g.opt.measure_list > 0.0) {
        mv_app_add_timer(g.app, 300, 0, measure_step, nullptr, nullptr);
    }
    const int32_t code = mv_app_run(g.app);
    mv_app_destroy(g.app);
    return code;
}
