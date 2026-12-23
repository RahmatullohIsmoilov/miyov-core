// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2): application lifecycle and the framework loop.
//
// Layering rule: files under src/framework/ include ONLY public headers from
// include/miyov/. This is enforced by the `layering` test.
//
// mv_app_run() is a mv_wait_events() loop: between frames it blocks in the
// OS until input, damage, a posted task, a due timer or an idle trim. With
// nothing changing it makes no wakeups at all once the trims are done.

#include <ui_internal.hpp>
#include <miyov_abi.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <new>
#include <string>
#include <vector>

namespace miyov::ui {

namespace {

// Fixed storage: start-up marks allocate nothing and are not thread-safe
// (they all run on the UI thread before the first frame).
struct StartupTrace {
    struct Mark {
        const char *what;
        double ms;
    };
    static constexpr int kMax = 48;
    Mark marks[kMax] = {};
    int count = 0;
    int enabled = -1; // -1: not read yet
    bool reported = false;
    // Paint time of the first frame by widget kind (own paint, not children).
    struct KindTime {
        uint32_t kind;
        double ms;
        int count;
    };
    std::vector<KindTime> kinds;
    std::string summary; // the mark's text lives here
};

StartupTrace &startup_trace() {
    static StartupTrace t;
    return t;
}

bool startup_trace_on() {
    StartupTrace &t = startup_trace();
    if (t.enabled < 0) {
        char *env = nullptr;
#if defined(_MSC_VER)
        size_t len = 0;
        if (_dupenv_s(&env, &len, "MIYOV_STARTUP_TRACE") != 0) {
            env = nullptr;
        }
#else
        env = std::getenv("MIYOV_STARTUP_TRACE");
#endif
        t.enabled = env != nullptr && env[0] != '\0' && std::strcmp(env, "0") != 0 ? 1 : 0;
#if defined(_MSC_VER)
        std::free(env);
#endif
    }
    return t.enabled == 1;
}

void startup_report() {
    StartupTrace &t = startup_trace();
    if (t.reported || !startup_trace_on()) {
        return;
    }
    t.reported = true;
    std::fprintf(stderr, "startup trace (ms since the process was created):\n");
    double prev = 0.0;
    for (int i = 0; i < t.count; ++i) {
        const StartupTrace::Mark &m = t.marks[i];
        std::fprintf(stderr, "  %8.1f  +%6.1f  %s\n", m.ms, m.ms - prev, m.what);
        prev = m.ms;
    }
    std::fflush(stderr);
}

// MIYOV_STARTUP_REPORT=<file>: bench_framework --startup sets it, and the
// first presented frame writes the steady clock's time there (QPC on
// Windows, CLOCK_MONOTONIC elsewhere: the same clock in every process), so
// the benchmark stops at that frame rather than at the process exit.
void startup_report_stamp() {
    std::string path;
#if defined(_MSC_VER)
    char *env = nullptr;
    size_t len = 0;
    if (_dupenv_s(&env, &len, "MIYOV_STARTUP_REPORT") == 0 && env != nullptr) {
        path = env;
    }
    std::free(env);
#else
    if (const char *env = std::getenv("MIYOV_STARTUP_REPORT")) {
        path = env;
    }
#endif
    if (path.empty()) {
        return;
    }
    const auto ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch());
    std::ofstream out(path, std::ios::trunc);
    out << static_cast<long long>(ns.count()) << "\n";
}

} // namespace

bool startup_tracing() {
    return !startup_trace().reported && startup_trace_on();
}

void startup_paint_time(uint32_t kind, double ms) {
    StartupTrace &t = startup_trace();
    try {
        for (StartupTrace::KindTime &k : t.kinds) {
            if (k.kind == kind) {
                k.ms += ms;
                ++k.count;
                return;
            }
        }
        t.kinds.push_back(StartupTrace::KindTime{kind, ms, 1});
    } catch (const std::bad_alloc &) {
    }
}

void startup_paint_summary() {
    StartupTrace &t = startup_trace();
    if (t.kinds.empty() || !startup_tracing()) {
        return;
    }
    std::vector<StartupTrace::KindTime> k = t.kinds;
    std::sort(k.begin(), k.end(),
              [](const StartupTrace::KindTime &a, const StartupTrace::KindTime &b) { return a.ms > b.ms; });
    try {
        t.summary = "    slowest to draw:";
        for (size_t i = 0; i < k.size() && i < 5; ++i) {
            char part[96];
            std::snprintf(part, sizeof(part), "%s %s %.1f ms (%d)", i == 0 ? "" : ",", widget_kind_name(k[i].kind),
                          k[i].ms, k[i].count);
            t.summary += part;
        }
    } catch (const std::bad_alloc &) {
        return;
    }
    startup_mark(t.summary.c_str());
    t.kinds.clear();
}

void startup_mark(const char *what) {
    StartupTrace &t = startup_trace();
    if (t.reported || !startup_trace_on() || t.count >= StartupTrace::kMax) {
        return;
    }
    t.marks[t.count++] = StartupTrace::Mark{what, mv_process_uptime_ms()};
}

mv_font *App::font(const std::string &family, float size, uint32_t weight) {
    FontKey key{family, size, weight};
    auto it = fonts.find(key);
    if (it != fonts.end()) {
        return it->second;
    }
    mv_font_desc d{};
    d.struct_size = sizeof(d);
    d.family = family.c_str();
    d.size = size;
    d.weight = weight;
    mv_font *f = nullptr;
    if (mv_font_create(text, &d, &f) != MV_OK) {
        // The chain had nothing usable: the generic family always resolves
        // when any font is installed.
        d.family = "sans-serif";
        if (mv_font_create(text, &d, &f) != MV_OK) {
            return nullptr;
        }
    }
    // Chains that resolve to the same face share one font, so switching
    // chrome presets reuses every shaped text layout when the installed
    // fonts make the presets look alike (e.g. Segoe UI on Windows).
    char face[128] = {0};
    mv_font_get_face_family(f, 0, face, sizeof(face));
    FontKey face_key{face, size, weight};
    try {
        if (face[0] != '\0') {
            if (auto same = faces.find(face_key); same != faces.end()) {
                mv_font_destroy(f);
                fonts.emplace(std::move(key), same->second);
                return same->second;
            }
        }
        owned_fonts.push_back(f);
        if (face[0] != '\0') {
            faces.emplace(std::move(face_key), f);
        }
        fonts.emplace(std::move(key), f);
    } catch (const std::bad_alloc &) {
        if (owned_fonts.empty() || owned_fonts.back() != f) {
            mv_font_destroy(f);
        }
        return nullptr;
    }
    return f;
}

void App::frame_presented() {
    if (!first_frame_presented) {
        first_frame_presented = true;
        startup_report_stamp();
        startup_mark("first frame presented");
        startup_report();
    }
    const auto now = Clock::now();
    trim_pending = true;
    trim_at = now + std::chrono::seconds(1);
    if (gpu_release_after >= 0.0) {
        long_trim_pending = true;
        long_trim_at = now + std::chrono::duration_cast<Clock::duration>(
                                 std::chrono::duration<double>(gpu_release_after + 0.5));
    }
}

void App::trim_soon() {
    const auto at = Clock::now() + std::chrono::seconds(1);
    if (!trim_pending || at < trim_at) {
        trim_pending = true;
        trim_at = at;
    }
}

void App::run_tasks() {
    std::vector<Task> now;
    {
        std::lock_guard<std::mutex> lock(task_mutex);
        now.swap(tasks);
    }
    for (const Task &t : now) {
        t.fn(static_cast<mv_app *>(this), t.userdata);
    }
}

void App::run_timers() {
    const auto now = Clock::now();
    // Collect first: a timer may add or remove timers.
    std::vector<Timer> due;
    for (Timer &t : timers) {
        if (t.due <= now) {
            due.push_back(t);
            if (t.interval_ms > 0) {
                t.due = now + std::chrono::milliseconds(t.interval_ms);
            }
        }
    }
    timers.erase(std::remove_if(timers.begin(), timers.end(),
                                [now](const Timer &t) { return t.interval_ms == 0 && t.due <= now; }),
                 timers.end());
    for (const Timer &t : due) {
        t.fn(static_cast<mv_app *>(this), t.userdata);
    }
}

void App::run_trims() {
    const auto now = Clock::now();
    const bool short_due = trim_pending && now >= trim_at;
    const bool long_due = long_trim_pending && now >= long_trim_at;
    if (!short_due && !long_due) {
        return;
    }
    if (short_due) {
        trim_pending = false;
    }
    if (long_due) {
        long_trim_pending = false;
    }
    for (auto &w : windows) {
        if (w->canvas != nullptr) {
            mv_canvas_trim(w->canvas);
        }
    }
    mv_text_context_trim(text);
}

void App::flush_windows() {
    // A screen reader's action runs app callbacks, which may open windows
    // (a pop-out, a dialog) or destroy them: walk a snapshot, and skip a
    // window that is gone by its turn.
    std::vector<UiWindow *> list;
    try {
        list.reserve(windows.size());
    } catch (const std::bad_alloc &) {
        return;
    }
    for (auto &w : windows) {
        list.push_back(w.get());
    }
    for (UiWindow *w : list) {
        if (std::find_if(windows.begin(), windows.end(), [w](const std::unique_ptr<mv_ui_window> &p) {
                return p.get() == w;
            }) == windows.end()) {
            continue;
        }
        if (!w->closed) {
            w->process_a11y_actions();
            w->flush();
        } else {
            // Outside event dispatch: the OS window can go now, so the loop
            // ends once every window is closed.
            w->release_native();
        }
    }
}

uint64_t App::next_wait_ns() const {
    const auto now = Clock::now();
    Clock::time_point next = Clock::time_point::max();
    for (const Timer &t : timers) {
        next = std::min(next, t.due);
    }
    if (animations.running) {
        next = std::min(next, animations.next_frame);
    }
    if (trim_pending) {
        next = std::min(next, trim_at);
    }
    if (long_trim_pending) {
        next = std::min(next, long_trim_at);
    }
    if (next == Clock::time_point::max()) {
        return MV_WAIT_FOREVER_NS;
    }
    if (next <= now) {
        return 0;
    }
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(next - now).count()) + 1U;
}

void App::themes_changed() {
    for (auto &w : windows) {
        w->refresh_theme();
        w->flush();
    }
}

App::~App() {
    // Phase 6 state first: models unbind their views, the inspector closes
    // its window, the frame clock stops.
    model_destroy_all(*this);
    inspector.reset();
    if (appearance_watch != 0) {
        mv_desktop_unwatch_appearance(appearance_watch);
        appearance_watch = 0;
    }
    drag = WidgetDrag{};
    popouts.clear();
    // Built-in dialogs still open are dismissed (file dialogs report
    // MV_ERROR_CANCELLED, message boxes what Escape answers): every dialog
    // callback runs exactly once. (Index loop: a callback may open windows.)
    for (size_t i = 0; i < windows.size(); ++i) {
        if (windows[i]->on_close) {
            const std::function<void()> fn = std::move(windows[i]->on_close);
            windows[i]->on_close = nullptr;
            fn();
        }
    }
    closing_popouts.clear();
    for (auto &w : windows) {
        w->closed = true;
    }
    // Widgets unbind from signals as they go. One window at a time, after it
    // left the list: a window's destructor walks the others (owners, pop-outs).
    while (!windows.empty()) {
        std::unique_ptr<mv_ui_window> w = std::move(windows.back());
        windows.pop_back();
        w.reset();
    }
    animations.list.clear();
    animations.running = false;
    destroy_all_signals(*this);
    styles_destroy_all(*this);
    i18n.reset();
    fonts.clear();
    faces.clear();
    for (mv_font *f : owned_fonts) {
        mv_font_destroy(f);
    }
    owned_fonts.clear();
    if (loop_retained) {
        mv_loop_release();
        loop_retained = false;
    }
    if (text != nullptr) {
        mv_text_context_destroy(text);
        text = nullptr;
    }
}

} // namespace miyov::ui

using miyov::ui::App;

extern "C" {

mv_result mv_app_create(const mv_app_desc *desc, mv_app **out_app) {
    if (out_app == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    *out_app = nullptr;
    mv_app_desc given;
    if (!miyov::abi::read(desc, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    desc = &given;
    if (desc->chrome > MV_CHROME_LINUX) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    miyov::ui::startup_mark("mv_app_create");
    // The GPU device (30-40 ms on Windows) is made on a thread while the
    // first window is created and shown; that window's canvas adopts it.
    mv_render_prewarm(MV_RENDER_BACKEND_AUTO);
    miyov::ui::register_builtin_themes();
    std::unique_ptr<mv_app> app(new (std::nothrow) mv_app());
    if (!app) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    try {
        app->name = desc->name != nullptr ? desc->name : "";
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    app->chrome = desc->chrome;
    if (desc->theme != nullptr && desc->theme[0] != '\0') {
        if (const mv_result r = mv_app_set_theme(app.get(), desc->theme); MV_FAILED(r)) {
            return r;
        }
    }
    if (const mv_result r = mv_text_context_create(&app->text); MV_FAILED(r)) {
        return r;
    }
    miyov::ui::startup_mark("  text context created");
    char *env = nullptr;
#if defined(_MSC_VER)
    size_t len = 0;
    if (_dupenv_s(&env, &len, "MIYOV_GPU_IDLE_RELEASE_SECONDS") != 0) {
        env = nullptr;
    }
#else
    env = std::getenv("MIYOV_GPU_IDLE_RELEASE_SECONDS");
#endif
    if (env != nullptr) {
        if (std::strcmp(env, "off") == 0) {
            app->gpu_release_after = -1.0;
        } else {
            const double v = std::strtod(env, nullptr);
            if (v >= 0.0 && std::isfinite(v)) {
                app->gpu_release_after = v;
            }
        }
#if defined(_MSC_VER)
        std::free(env);
#endif
    }
    miyov::ui::startup_mark("mv_app_create done");
    *out_app = app.release(); // ownership passes to the caller
    return MV_OK;
}

void mv_app_destroy(mv_app *app) { std::unique_ptr<mv_app> owner(app); }

bool mv_app_step(mv_app *app, uint32_t timeout_ms, int32_t *out_exit_code) {
    if (out_exit_code != nullptr) {
        *out_exit_code = 0;
    }
    if (app == nullptr) {
        return false;
    }
    if (!app->quit_requested.load(std::memory_order_acquire)) {
        app->run_tasks();
        app->run_timers();
        miyov::ui::animation_frame_due(*app);
        app->run_trims();
        app->flush_windows();
        app->destroy_closed_popouts();
        // Blocks until input, damage, a wake (task, quit, a11y request) or
        // the next timer/trim; dispatches events into the windows. False:
        // all windows are closed.
        if (!app->quit_requested.load(std::memory_order_acquire) &&
            mv_wait_events_ns(std::min(app->next_wait_ns(), timeout_ms == MV_WAIT_FOREVER
                                                                ? MV_WAIT_FOREVER_NS
                                                                : static_cast<uint64_t>(timeout_ms) * 1000000U))) {
            return true;
        }
    }
    app->quit_requested.store(false, std::memory_order_release);
    const int32_t code = app->exit_code.exchange(0, std::memory_order_acq_rel);
    if (out_exit_code != nullptr) {
        *out_exit_code = code;
    }
    return false;
}

int32_t mv_app_run(mv_app *app) {
    if (app == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    miyov::ui::startup_mark("mv_app_run");
    int32_t code = 0;
    while (mv_app_step(app, MV_WAIT_FOREVER, &code)) {
    }
    return code;
}

void mv_app_quit(mv_app *app, int32_t exit_code) {
    if (app == nullptr) {
        return;
    }
    app->exit_code.store(exit_code, std::memory_order_release);
    app->quit_requested.store(true, std::memory_order_release);
    mv_wake_event_loop();
}

mv_result mv_app_set_theme(mv_app *app, const char *theme_name) {
    if (app == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    miyov::ui::register_builtin_themes();
    if (theme_name == nullptr || theme_name[0] == '\0') {
        app->theme.clear();
    } else {
        mv_theme_id id = 0;
        if (const mv_result r = mv_find_theme(theme_name, &id); MV_FAILED(r)) {
            return r;
        }
        try {
            app->theme = theme_name;
        } catch (const std::bad_alloc &) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
    }
    app->themes_changed();
    return MV_OK;
}

const char *mv_app_get_theme(const mv_app *app) { return app != nullptr ? app->theme.c_str() : ""; }

mv_result mv_app_set_color_scheme(mv_app *app, uint32_t scheme) {
    if (app == nullptr || scheme > MV_COLOR_SCHEME_DARK) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    app->follow_system &= ~static_cast<uint32_t>(MV_FOLLOW_COLOR_SCHEME);
    if (app->scheme != scheme) {
        app->scheme = scheme;
        app->themes_changed();
    }
    return MV_OK;
}

uint32_t mv_app_get_color_scheme(const mv_app *app) {
    return app != nullptr ? app->scheme : static_cast<uint32_t>(MV_COLOR_SCHEME_LIGHT);
}

mv_text_context *mv_app_text_context(mv_app *app) { return app != nullptr ? app->text : nullptr; }

mv_result mv_app_set_font_family(mv_app *app, const char *family_chain) {
    if (app == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    try {
        app->font_family = miyov::ui::utf8_copy(family_chain);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    app->themes_changed();
    return MV_OK;
}

mv_result mv_app_post(mv_app *app, mv_app_task_fn task, void *userdata) {
    if (app == nullptr || task == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    try {
        std::lock_guard<std::mutex> lock(app->task_mutex);
        app->tasks.push_back(miyov::ui::Task{task, userdata});
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    mv_wake_event_loop();
    return MV_OK;
}

mv_result mv_app_add_timer(mv_app *app, uint32_t delay_ms, uint32_t interval_ms, mv_app_task_fn task,
                           void *userdata, uint32_t *out_timer_id) {
    if (app == nullptr || task == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    try {
        miyov::ui::Timer t;
        t.id = app->next_timer_id++;
        t.due = miyov::ui::Clock::now() + std::chrono::milliseconds(delay_ms);
        t.interval_ms = interval_ms;
        t.fn = task;
        t.userdata = userdata;
        app->timers.push_back(t);
        if (out_timer_id != nullptr) {
            *out_timer_id = t.id;
        }
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_result mv_app_remove_timer(mv_app *app, uint32_t timer_id) {
    if (app == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    auto it = std::find_if(app->timers.begin(), app->timers.end(),
                           [timer_id](const miyov::ui::Timer &t) { return t.id == timer_id; });
    if (it == app->timers.end()) {
        return MV_ERROR_NOT_FOUND;
    }
    app->timers.erase(it);
    return MV_OK;
}

mv_result mv_app_add_shortcut(mv_app *app, uint32_t key, uint32_t modifiers, mv_shortcut_fn callback, void *userdata,
                              uint32_t *out_shortcut_id) {
    if (app == nullptr || callback == nullptr || key == MV_KEY_UNKNOWN) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    try {
        const uint32_t id = app->next_shortcut_id++;
        app->shortcuts.push_back(miyov::ui::Shortcut{id, key, modifiers, callback, userdata});
        if (out_shortcut_id != nullptr) {
            *out_shortcut_id = id;
        }
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_result mv_app_remove_shortcut(mv_app *app, uint32_t shortcut_id) {
    if (app == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    auto it = std::find_if(app->shortcuts.begin(), app->shortcuts.end(),
                           [shortcut_id](const miyov::ui::Shortcut &s) { return s.id == shortcut_id; });
    if (it == app->shortcuts.end()) {
        return MV_ERROR_NOT_FOUND;
    }
    app->shortcuts.erase(it);
    return MV_OK;
}

} // extern "C"
