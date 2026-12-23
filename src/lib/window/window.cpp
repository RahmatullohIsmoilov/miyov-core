// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-window: public C API, backend selection, the coalescing event queue
// and the caller-owned event loop. OS specifics live in backend_*.cpp.
//
// Idle CPU is 0%: mv_wait_events() blocks in the OS (GetMessage-style wait,
// poll() on the display fd, or a condition variable) until input arrives, a
// rect is invalidated or mv_wake_event_loop() is called. Damage is coalesced
// into one MV_EVENT_PAINT per window per dispatch.

#include "window_impl.hpp"
#include <miyov_abi.hpp>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <ctime>
#include <unistd.h>
#endif

namespace miyov::window {

EventLoop &EventLoop::instance() {
    static EventLoop loop;
    return loop;
}

#if !defined(_WIN32)
int poll_ns(pollfd *fds, nfds_t count, uint64_t timeout_ns) {
    const bool forever = timeout_ns > kLongestWaitNs;
    const auto end = std::chrono::steady_clock::now() + std::chrono::nanoseconds(forever ? 0 : timeout_ns);
    for (;;) {
        timespec left{};
        if (!forever) {
            const auto ns = std::max<int64_t>(
                0, std::chrono::duration_cast<std::chrono::nanoseconds>(end - std::chrono::steady_clock::now()).count());
            left.tv_sec = static_cast<time_t>(ns / 1000000000);
            left.tv_nsec = static_cast<long>(ns % 1000000000);
        }
        const int r = ppoll(fds, count, forever ? nullptr : &left, nullptr);
        if (r >= 0 || errno != EINTR) {
            return r;
        }
    }
}
#endif

std::string get_env(const char *name) {
#if defined(_MSC_VER)
    char *value = nullptr;
    size_t length = 0;
    std::string result;
    if (_dupenv_s(&value, &length, name) == 0 && value != nullptr) {
        result = value;
    }
    std::free(value);
    return result;
#else
    const char *value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

int32_t to_logical(int32_t physical, float scale) {
    return std::max<int32_t>(1, static_cast<int32_t>(std::lround(static_cast<float>(physical) / scale)));
}

int32_t to_physical(int32_t logical, float scale) {
    return std::max<int32_t>(1, static_cast<int32_t>(std::lround(static_cast<float>(logical) * scale)));
}

bool is_registered_locked(const mv_window *window) {
    const EventLoop &loop = EventLoop::instance();
    return std::find(loop.windows.begin(), loop.windows.end(), window) != loop.windows.end();
}

void wake_platform() {
    EventLoop &loop = EventLoop::instance();
    Platform *platform = nullptr;
    {
        std::lock_guard<std::mutex> lock(loop.mutex);
        loop.wake_requested = true;
        platform = loop.platform.get();
    }
    loop.wakeup.notify_all();
    if (platform != nullptr) {
        platform->wake();
    }
}

bool post_task(mv_loop_task_fn fn, void *userdata) {
    EventLoop &loop = EventLoop::instance();
    {
        std::lock_guard<std::mutex> lock(loop.mutex);
        try {
            loop.tasks.push_back(LoopTask{fn, userdata});
        } catch (const std::bad_alloc &) {
            return false;
        }
    }
    wake_platform();
    return true;
}

void add_keep_alive(int delta) {
    EventLoop &loop = EventLoop::instance();
    std::lock_guard<std::mutex> lock(loop.mutex);
    if (delta < 0 && loop.keep_alive < static_cast<uint32_t>(-delta)) {
        loop.keep_alive = 0;
    } else {
        loop.keep_alive = static_cast<uint32_t>(static_cast<int64_t>(loop.keep_alive) + delta);
    }
}

namespace {

mv_irect full_damage(const mv_window &w) { return mv_irect{0, 0, w.pixel_width, w.pixel_height}; }

mv_irect logical_to_damage(const mv_window &w, const mv_rect *rect) {
    if (rect == nullptr) {
        return full_damage(w);
    }
    const float s = w.dpi_scale;
    auto x0 = static_cast<int32_t>(std::floor(rect->x * s));
    auto y0 = static_cast<int32_t>(std::floor(rect->y * s));
    auto x1 = static_cast<int32_t>(std::ceil((rect->x + rect->width) * s));
    auto y1 = static_cast<int32_t>(std::ceil((rect->y + rect->height) * s));
    x0 = std::clamp(x0, 0, w.pixel_width);
    y0 = std::clamp(y0, 0, w.pixel_height);
    x1 = std::clamp(x1, 0, w.pixel_width);
    y1 = std::clamp(y1, 0, w.pixel_height);
    return mv_irect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

mv_irect clip_damage(const mv_window &w, const mv_irect &r) {
    const int32_t x0 = std::clamp(r.x, 0, w.pixel_width);
    const int32_t y0 = std::clamp(r.y, 0, w.pixel_height);
    const int32_t x1 = std::clamp(r.x + r.width, 0, w.pixel_width);
    const int32_t y1 = std::clamp(r.y + r.height, 0, w.pixel_height);
    return mv_irect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

mv_irect union_rect(const mv_irect &a, const mv_irect &b) {
    const int32_t x0 = std::min(a.x, b.x);
    const int32_t y0 = std::min(a.y, b.y);
    const int32_t x1 = std::max(a.x + a.width, b.x + b.width);
    const int32_t y1 = std::max(a.y + a.height, b.y + b.height);
    return mv_irect{x0, y0, x1 - x0, y1 - y0};
}

void add_damage_locked(mv_window &w, const mv_irect &r) {
    if (r.width <= 0 || r.height <= 0) {
        return;
    }
    w.damage = w.has_damage ? union_rect(w.damage, r) : r;
    w.has_damage = true;
}

bool paint_ready(const mv_window &w) {
    return w.has_damage && (w.native == nullptr || !w.native->paint_throttled());
}

uint32_t open_count_locked(const EventLoop &loop) {
    return static_cast<uint32_t>(std::count_if(loop.windows.begin(), loop.windows.end(),
                                               [](const mv_window *w) { return !w->closed; }));
}

struct DispatchScope {
    EventLoop &loop;
    explicit DispatchScope(EventLoop &l) : loop(l) { ++loop.dispatch_depth; }
    ~DispatchScope() { --loop.dispatch_depth; }
    DispatchScope(const DispatchScope &) = delete;
    DispatchScope &operator=(const DispatchScope &) = delete;
};

// Collect pending events under the lock, then dispatch without holding it so
// callbacks may invalidate, request close or destroy windows.
bool dispatch_pending(bool pump) {
    EventLoop &loop = EventLoop::instance();
    DispatchScope scope(loop);
    if (pump && loop.platform) {
        loop.platform->pump();
    }
    std::vector<mv_event> events;
    std::vector<LoopTask> tasks;
    {
        std::lock_guard<std::mutex> lock(loop.mutex);
        loop.wake_requested = false;
        tasks.assign(loop.tasks.begin(), loop.tasks.end());
        loop.tasks.clear();
        for (mv_window *w : loop.windows) {
            if (w->closed) {
                w->queue.clear();
                continue;
            }
            for (const mv_event &ev : w->queue) {
                events.push_back(ev);
            }
            w->queue.clear();
            if (w->pending_resize) {
                mv_event ev = make_event(w, MV_EVENT_RESIZE);
                ev.data.resize.width = w->width;
                ev.data.resize.height = w->height;
                ev.data.resize.pixel_width = w->pixel_width;
                ev.data.resize.pixel_height = w->pixel_height;
                events.push_back(ev);
                w->pending_resize = false;
            }
            if (w->pending_move) {
                mv_event ev = make_event(w, MV_EVENT_MOVE);
                ev.data.move.x = w->screen_client.x;
                ev.data.move.y = w->screen_client.y;
                events.push_back(ev);
                w->pending_move = false;
            }
            if (paint_ready(*w)) {
                const mv_irect d = clip_damage(*w, w->damage);
                w->has_damage = false;
                w->damage = mv_irect{0, 0, 0, 0};
                if (d.width > 0 && d.height > 0) {
                    mv_event ev = make_event(w, MV_EVENT_PAINT);
                    ev.data.paint.damage = d;
                    events.push_back(ev);
                }
            }
            if (w->close_requested) {
                events.push_back(make_event(w, MV_EVENT_CLOSE_REQUESTED));
                w->close_requested = false;
                w->closed = true;
            }
        }
    }

    // A drag between two windows of the process queues DROP on the target
    // and DRAG_FINISHED on the source together: the target hears of the drop
    // before the source hears that its drag ended, whatever the window order.
    std::stable_partition(events.begin(), events.end(),
                          [](const mv_event &ev) { return ev.type != MV_EVENT_DRAG_FINISHED; });
    for (const mv_event &ev : events) {
        mv_event_fn callback = nullptr;
        void *userdata = nullptr;
        {
            std::lock_guard<std::mutex> lock(loop.mutex);
            if (!is_registered_locked(ev.window)) {
                continue; // destroyed by an earlier callback
            }
            callback = ev.window->event_callback;
            userdata = ev.window->event_userdata;
        }
        if (ev.type == MV_EVENT_PAINT && ev.window->native) {
            ev.window->native->before_paint();
        }
        if (callback != nullptr) {
            callback(&ev, userdata);
        }
    }
    {
        // No callback runs between collecting and calling: nothing here can
        // destroy a window.
        std::vector<NativeWindow *> natives;
        {
            std::lock_guard<std::mutex> lock(loop.mutex);
            for (mv_window *w : loop.windows) {
                if (!w->closed && w->native) {
                    natives.push_back(w->native.get());
                }
            }
        }
        for (NativeWindow *n : natives) {
            n->events_dispatched();
        }
    }
    for (const LoopTask &t : tasks) {
        t.fn(t.userdata);
    }

    std::lock_guard<std::mutex> lock(loop.mutex);
    return open_count_locked(loop) > 0 || loop.keep_alive > 0;
}

bool valid_rect(const mv_rect &r) {
    return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.width) &&
           std::isfinite(r.height) && r.width >= 0.0f && r.height >= 0.0f;
}

std::unique_ptr<Platform> select_platform() {
    const std::string forced = get_env("MIYOV_WINDOW_BACKEND");
    if (forced == "headless") {
        return create_headless_platform();
    }
    if (forced == "win32") {
        return create_win32_platform();
    }
    if (forced == "wayland") {
        return create_wayland_platform();
    }
    if (forced == "x11") {
        return create_x11_platform();
    }
    if (!forced.empty()) {
        std::fprintf(stderr, "miyov: unknown MIYOV_WINDOW_BACKEND '%s', using auto\n",
                     forced.c_str());
    }
    if (auto p = create_win32_platform()) {
        return p;
    }
    const bool has_wayland = !get_env("WAYLAND_DISPLAY").empty();
    const bool has_x11 = !get_env("DISPLAY").empty();
    if (has_wayland) {
        if (auto p = create_wayland_platform()) {
            return p;
        }
    }
    if (has_x11) {
        if (auto p = create_x11_platform()) {
            return p;
        }
    }
    if (has_wayland || has_x11) {
        std::fprintf(stderr, "miyov: could not connect to the display (WAYLAND_DISPLAY='%s', "
                             "DISPLAY='%s'); using the headless backend\n",
                     get_env("WAYLAND_DISPLAY").c_str(), get_env("DISPLAY").c_str());
    }
    return create_headless_platform();
}

} // namespace

Platform *ensure_platform() {
    EventLoop &loop = EventLoop::instance();
    {
        std::lock_guard<std::mutex> lock(loop.mutex);
        if (loop.platform) {
            return loop.platform.get();
        }
    }
    auto platform = select_platform();
    if (!platform) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(loop.mutex);
    loop.platform = std::move(platform);
    return loop.platform.get();
}

mv_event make_event(mv_window *w, uint32_t type) {
    mv_event ev{};
    ev.struct_size = sizeof(mv_event);
    ev.type = type;
    ev.window = w;
    return ev;
}

void post_event(mv_window *w, const mv_event &ev) {
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    try {
        w->queue.push_back(ev);
    } catch (const std::bad_alloc &) {
        // Dropping one input event under memory pressure is the safest
        // option inside an OS callback.
    }
}

void post_resize(mv_window *w, int32_t pixel_width, int32_t pixel_height) {
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    pixel_width = std::max(1, pixel_width);
    pixel_height = std::max(1, pixel_height);
    if (pixel_width == w->pixel_width && pixel_height == w->pixel_height) {
        return;
    }
    w->pixel_width = pixel_width;
    w->pixel_height = pixel_height;
    w->width = to_logical(pixel_width, w->dpi_scale);
    w->height = to_logical(pixel_height, w->dpi_scale);
    w->pending_resize = true;
    add_damage_locked(*w, full_damage(*w));
}

void post_scale(mv_window *w, float scale, int32_t pixel_width, int32_t pixel_height) {
    if (!(scale > 0.0f) || !std::isfinite(scale)) {
        return;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    const bool scale_changed = std::fabs(scale - w->dpi_scale) > 1e-4f;
    w->dpi_scale = scale;
    w->pixel_width = std::max(1, pixel_width);
    w->pixel_height = std::max(1, pixel_height);
    w->width = to_logical(w->pixel_width, scale);
    w->height = to_logical(w->pixel_height, scale);
    if (scale_changed) {
        mv_event ev = make_event(w, MV_EVENT_DPI_CHANGED);
        ev.data.dpi.scale = scale;
        try {
            w->queue.push_back(ev);
        } catch (const std::bad_alloc &) {
        }
    }
    w->pending_resize = true;
    add_damage_locked(*w, full_damage(*w));
}

void post_screen_bounds(mv_window *w, const mv_irect &client, const mv_irect &frame) {
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    const auto same = [](const mv_irect &a, const mv_irect &b) {
        return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
    };
    if (w->has_screen_bounds && same(client, w->screen_client) && same(frame, w->screen_frame)) {
        return;
    }
    w->has_screen_bounds = true;
    w->screen_client = client;
    w->screen_frame = frame;
    w->pending_move = true;
}

void post_damage(mv_window *w, const mv_irect &physical) {
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    add_damage_locked(*w, clip_damage(*w, physical));
}

void post_close_request(mv_window *w) {
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    if (!w->closed) {
        w->close_requested = true;
    }
}

void post_window_state(mv_window *w, bool maximized, bool minimized) {
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    if (w->maximized == maximized && w->minimized == minimized) {
        return;
    }
    w->maximized = maximized;
    w->minimized = minimized;
    mv_event ev = make_event(w, MV_EVENT_WINDOW_STATE);
    ev.data.state.maximized = maximized;
    ev.data.state.minimized = minimized;
    try {
        w->queue.push_back(ev);
    } catch (const std::bad_alloc &) {
    }
}

void post_focus(mv_window *w, bool focused) {
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    if (w->focused == focused) {
        return;
    }
    w->focused = focused;
    mv_event ev = make_event(w, MV_EVENT_FOCUS);
    ev.data.focus.focused = focused;
    try {
        w->queue.push_back(ev);
    } catch (const std::bad_alloc &) {
    }
}

namespace {

size_t utf8_sequence_length(unsigned char lead) {
    if (lead < 0x80U) {
        return 1;
    }
    if ((lead & 0xE0U) == 0xC0U) {
        return 2;
    }
    if ((lead & 0xF0U) == 0xE0U) {
        return 3;
    }
    if ((lead & 0xF8U) == 0xF0U) {
        return 4;
    }
    return 0; // continuation or invalid lead byte
}

void append_utf8(std::string &out, uint32_t cp) {
    if (cp < 0x80U) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800U) {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp < 0x10000U) {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

} // namespace

std::string utf16_to_utf8(const char16_t *text, size_t length) {
    std::string out;
    out.reserve(length * 3U);
    for (size_t i = 0; i < length; ++i) {
        uint32_t cp = text[i];
        if (cp >= 0xD800U && cp <= 0xDBFFU && i + 1 < length && text[i + 1] >= 0xDC00U &&
            text[i + 1] <= 0xDFFFU) {
            cp = 0x10000U + ((cp - 0xD800U) << 10U) + (static_cast<uint32_t>(text[i + 1]) - 0xDC00U);
            ++i;
        } else if (cp >= 0xD800U && cp <= 0xDFFFU) {
            cp = 0xFFFDU;
        }
        append_utf8(out, cp);
    }
    return out;
}

void post_text(mv_window *w, const char *utf8, size_t length) {
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    mv_event ev = make_event(w, MV_EVENT_TEXT_INPUT);
    size_t used = 0;
    auto flush = [&]() {
        if (used == 0) {
            return;
        }
        ev.data.text.utf8[used] = '\0';
        try {
            w->queue.push_back(ev);
        } catch (const std::bad_alloc &) {
        }
        used = 0;
    };
    for (size_t i = 0; i < length;) {
        const auto lead = static_cast<unsigned char>(utf8[i]);
        size_t n = utf8_sequence_length(lead);
        if (n == 0 || i + n > length) {
            ++i; // skip malformed bytes
            continue;
        }
        bool valid = true;
        for (size_t k = 1; k < n; ++k) {
            valid = valid && (static_cast<unsigned char>(utf8[i + k]) & 0xC0U) == 0x80U;
        }
        if (!valid) {
            ++i;
            continue;
        }
        if (n == 1 && (lead < 0x20U || lead == 0x7FU)) {
            i += n; // control characters arrive as key events
            continue;
        }
        if (used + n > sizeof(ev.data.text.utf8) - 1U) {
            flush();
        }
        std::memcpy(ev.data.text.utf8 + used, utf8 + i, n);
        used += n;
        i += n;
    }
    flush();
}

void post_composition(mv_window *w, const std::string &utf8, int32_t cursor) {
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    if (cursor > static_cast<int32_t>(utf8.size())) {
        cursor = static_cast<int32_t>(utf8.size());
    }
    if (w->composition == utf8 && w->composition_cursor == cursor) {
        return;
    }
    try {
        w->composition = utf8;
        w->composition_cursor = cursor;
        mv_event ev = make_event(w, MV_EVENT_IME_COMPOSITION);
        ev.data.ime.length = static_cast<uint32_t>(utf8.size());
        ev.data.ime.cursor = cursor;
        w->queue.push_back(ev);
    } catch (const std::bad_alloc &) {
    }
}

float effective_resize_border(const mv_window &w) {
    if (w.resize_border > 0.0f) {
        return w.resize_border;
    }
    return w.native ? w.native->default_resize_border() : 6.0f;
}

uint32_t hit_test(mv_window *w, mv_point logical) {
    mv_hit_test_fn callback = nullptr;
    void *userdata = nullptr;
    {
        std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
        callback = w->hit_test_callback;
        userdata = w->hit_test_userdata;
    }
    const uint32_t region =
        callback != nullptr ? callback(w, logical, userdata) : mv_window_default_hit_test(w, logical);
    return region <= MV_HIT_CLOSE ? region : static_cast<uint32_t>(MV_HIT_CLIENT);
}

void dispatch_now() {
    EventLoop &loop = EventLoop::instance();
    if (loop.dispatch_depth > 0) {
        return;
    }
    dispatch_pending(false);
}

void dispatch_nested() { dispatch_pending(false); }

bool has_pending_locked() {
    const EventLoop &loop = EventLoop::instance();
    if (loop.wake_requested || !loop.tasks.empty()) {
        return true;
    }
    return std::any_of(loop.windows.begin(), loop.windows.end(), [](const mv_window *w) {
        return !w->closed &&
               (!w->queue.empty() || w->pending_resize || w->pending_move || paint_ready(*w) ||
                w->close_requested);
    });
}

} // namespace miyov::window

using miyov::window::EventLoop;
using miyov::window::Platform;

namespace miyov::window {

// Process-local clipboard: headless windows, and backends without one.
std::string &local_clipboard() {
    static std::string text;
    return text;
}

bool is_win32_backend() {
    EventLoop &loop = EventLoop::instance();
    std::lock_guard<std::mutex> lock(loop.mutex);
    return loop.platform && std::strcmp(loop.platform->name(), "win32") == 0;
}

} // namespace miyov::window


extern "C" {

mv_result mv_window_create(const mv_window_desc *desc, mv_window **out_window) {
    if (out_window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    *out_window = nullptr;
    mv_window_desc given;
    if (!miyov::abi::read(desc, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    desc = &given;
    if (desc->width <= 0 || desc->height <= 0 || desc->width > 16384 || desc->height > 16384 ||
        desc->chrome > MV_CHROME_LINUX) {
        return MV_ERROR_INVALID_ARGUMENT;
    }

    std::unique_ptr<mv_window> window(new (std::nothrow) mv_window());
    if (!window) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    EventLoop &loop = EventLoop::instance();
    try {
        window->title = desc->title != nullptr ? desc->title : "";
        window->width = desc->width;
        window->height = desc->height;
        window->pixel_width = desc->width;
        window->pixel_height = desc->height;
        window->flags = desc->flags;
        window->chrome = desc->chrome;
        if (desc->chrome != MV_CHROME_NATIVE) {
            window->flags |= MV_WINDOW_BORDERLESS;
        }

        if (miyov::window::ensure_platform() == nullptr) {
            return MV_ERROR_UNSUPPORTED; // forced backend not available
        }
        if (desc->owner != nullptr) {
            std::lock_guard<std::mutex> lock(loop.mutex);
            if (!miyov::window::is_registered_locked(desc->owner)) {
                return MV_ERROR_INVALID_ARGUMENT;
            }
            window->owner = desc->owner;
        }
        const mv_result r = loop.platform->create_window(*window, *desc);
        if (r != MV_OK) {
            return r;
        }

        std::lock_guard<std::mutex> lock(loop.mutex);
        window->pending_resize = true;
        window->has_damage = true;
        window->damage = mv_irect{0, 0, window->pixel_width, window->pixel_height};
        loop.windows.push_back(window.get());
        loop.wake_requested = true;
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    loop.wakeup.notify_all();
    *out_window = window.release(); // ownership passes to the caller
    return MV_OK;
}

void mv_window_destroy(mv_window *window) {
    if (window == nullptr) {
        return;
    }
    std::unique_ptr<mv_window> owner(window); // reclaim ownership
    EventLoop &loop = EventLoop::instance();
    std::vector<mv_window *> owned;
    {
        std::lock_guard<std::mutex> lock(loop.mutex);
        auto it = std::find(loop.windows.begin(), loop.windows.end(), window);
        if (it != loop.windows.end()) {
            loop.windows.erase(it);
        }
        for (mv_window *w : loop.windows) {
            if (w->owner == window) {
                owned.push_back(w);
            }
        }
        loop.wake_requested = true;
    }
    // Windows it owned become top-level windows.
    for (mv_window *w : owned) {
        w->owner = nullptr;
        if (w->native) {
            w->native->apply_owner();
        }
    }
    miyov::window::window_destroyed_dnd(window);
    owner->native.reset(); // OS teardown may call back into post_* helpers
    loop.wakeup.notify_all();
}

const char *mv_window_backend_name(void) {
    EventLoop &loop = EventLoop::instance();
    std::lock_guard<std::mutex> lock(loop.mutex);
    return loop.platform ? loop.platform->name() : "none";
}

mv_result mv_window_set_event_callback(mv_window *window, mv_event_fn callback, void *userdata) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    window->event_callback = callback;
    window->event_userdata = userdata;
    return MV_OK;
}

mv_result mv_window_set_hit_test_callback(mv_window *window, mv_hit_test_fn callback,
                                          void *userdata) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    window->hit_test_callback = callback;
    window->hit_test_userdata = userdata;
    return MV_OK;
}

uint32_t mv_window_default_hit_test(const mv_window *window, mv_point p) {
    if (window == nullptr) {
        return MV_HIT_CLIENT;
    }
    const auto w = static_cast<float>(window->width);
    const auto h = static_cast<float>(window->height);
    if ((window->flags & MV_WINDOW_RESIZABLE) != 0U && !window->maximized) {
        const float b = miyov::window::effective_resize_border(*window);
        const float c = 2.0f * b; // corners grab a little further along each edge
        const bool left = p.x < b;
        const bool right = p.x >= w - b;
        const bool top = p.y < b;
        const bool bottom = p.y >= h - b;
        if (top) {
            return p.x < c ? MV_HIT_TOP_LEFT : (p.x >= w - c ? MV_HIT_TOP_RIGHT : MV_HIT_TOP);
        }
        if (bottom) {
            return p.x < c ? MV_HIT_BOTTOM_LEFT
                           : (p.x >= w - c ? MV_HIT_BOTTOM_RIGHT : MV_HIT_BOTTOM);
        }
        if (left) {
            return p.y < c ? MV_HIT_TOP_LEFT : (p.y >= h - c ? MV_HIT_BOTTOM_LEFT : MV_HIT_LEFT);
        }
        if (right) {
            return p.y < c ? MV_HIT_TOP_RIGHT : (p.y >= h - c ? MV_HIT_BOTTOM_RIGHT : MV_HIT_RIGHT);
        }
    }
    for (const mv_rect &r : window->drag_regions) {
        if (p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height) {
            return MV_HIT_CAPTION;
        }
    }
    return MV_HIT_CLIENT;
}

mv_result mv_window_set_drag_regions(mv_window *window, const mv_rect *regions, uint32_t count) {
    if (window == nullptr || (count > 0 && regions == nullptr)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (count > 64) {
        return MV_ERROR_LIMIT_REACHED;
    }
    for (uint32_t i = 0; i < count; ++i) {
        if (!miyov::window::valid_rect(regions[i])) {
            return MV_ERROR_INVALID_ARGUMENT;
        }
    }
    try {
        std::vector<mv_rect> copy(regions, regions + count);
        std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
        window->drag_regions.swap(copy);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_result mv_window_set_resize_border(mv_window *window, float logical_px) {
    if (window == nullptr || !std::isfinite(logical_px) || logical_px < 0.0f ||
        logical_px > 64.0f) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    window->resize_border = logical_px;
    return MV_OK;
}

mv_result mv_window_set_title(mv_window *window, const char *title_utf8) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    try {
        window->title = title_utf8 != nullptr ? title_utf8 : "";
        if (window->native) {
            window->native->set_title(window->title);
        }
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_result mv_window_set_chrome(mv_window *window, uint32_t chrome) {
    if (window == nullptr || chrome > MV_CHROME_LINUX) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    window->chrome = chrome;
    if (window->native) {
        window->native->apply_chrome();
    }
    return mv_window_invalidate_rect(window, nullptr);
}

mv_result mv_window_get_size(const mv_window *window, int32_t *out_width, int32_t *out_height) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    if (out_width != nullptr) {
        *out_width = window->width;
    }
    if (out_height != nullptr) {
        *out_height = window->height;
    }
    return MV_OK;
}

mv_result mv_window_get_pixel_size(const mv_window *window, int32_t *out_width,
                                   int32_t *out_height) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    if (out_width != nullptr) {
        *out_width = window->pixel_width;
    }
    if (out_height != nullptr) {
        *out_height = window->pixel_height;
    }
    return MV_OK;
}

mv_result mv_window_get_screen_bounds(const mv_window *window, mv_irect *out_client, mv_irect *out_frame) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    const mv_irect none{0, 0, 0, 0};
    mv_irect client = none;
    mv_irect frame = none;
    bool known = false;
    {
        // X11: kept up to date from events.
        std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
        known = window->has_screen_bounds;
        if (known) {
            client = window->screen_client;
            frame = window->screen_frame;
        }
    }
    if (!known) {
        // Win32: asked of the window now (no lock: plain OS queries).
        known = miyov::window::query_screen_bounds_win32(*window, client, frame);
        if (!known) {
            client = frame = none;
        }
    }
    if (out_client != nullptr) {
        *out_client = client;
    }
    if (out_frame != nullptr) {
        *out_frame = frame;
    }
    return known ? MV_OK : MV_ERROR_UNSUPPORTED;
}

double mv_window_get_refresh_rate(const mv_window *window) {
    constexpr double kUnknown = 60.0;
    // Plausible rates only: some drivers and virtual machines report 0 or 1.
    const auto plausible = [](double hz) { return hz >= 20.0 && hz <= 1000.0; };
    static const double forced = std::strtod(miyov::window::get_env("MIYOV_REFRESH_RATE").c_str(), nullptr);
    if (plausible(forced)) {
        return forced;
    }
    const double hz = window != nullptr && window->native ? window->native->refresh_rate() : 0.0;
    return plausible(hz) ? hz : kUnknown;
}

float mv_window_get_dpi_scale(const mv_window *window) {
    if (window == nullptr) {
        return 1.0f;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    return window->dpi_scale;
}

mv_result mv_window_get_surface(const mv_window *window, mv_surface_desc *out_surface) {
    if (window == nullptr || !miyov::abi::size_ok(out_surface)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    mv_surface_desc s{};
    s.struct_size = sizeof(s);
    s.kind = MV_SURFACE_HEADLESS;
    if (window->native) {
        window->native->describe_surface(s);
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    s.pixel_width = window->pixel_width;
    s.pixel_height = window->pixel_height;
    s.dpi_scale = window->dpi_scale;
    if ((window->flags & MV_WINDOW_TRANSPARENT) != 0U) {
        s.flags |= MV_SURFACE_FLAG_TRANSPARENT;
    }
    miyov::abi::write(out_surface, s);
    return MV_OK;
}

mv_result mv_window_show(mv_window *window) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (window->native) {
        window->native->show();
    }
    return MV_OK;
}

mv_result mv_window_activate(mv_window *window) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (!window->native) {
        return MV_ERROR_UNSUPPORTED;
    }
    return window->native->activate();
}

mv_result mv_window_minimize(mv_window *window) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (window->native) {
        window->native->minimize();
    }
    return MV_OK;
}

mv_result mv_window_maximize(mv_window *window) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (window->native) {
        window->native->maximize();
    }
    return MV_OK;
}

mv_result mv_window_restore(mv_window *window) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (window->native) {
        window->native->restore();
    }
    return MV_OK;
}

bool mv_window_is_maximized(const mv_window *window) {
    if (window == nullptr) {
        return false;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    return window->maximized;
}

bool mv_window_has_system_frame(const mv_window *window) {
    return window != nullptr && window->native != nullptr && window->native->has_system_frame();
}

bool mv_window_access_keys_always_underlined(const mv_window *window) {
    return window != nullptr && window->native != nullptr && window->native->access_keys_always_underlined();
}

double mv_process_uptime_ms(void) {
#if defined(_WIN32)
    FILETIME created{};
    FILETIME exited{};
    FILETIME kernel{};
    FILETIME user{};
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user) == FALSE) {
        return -1.0;
    }
    FILETIME now{};
    GetSystemTimePreciseAsFileTime(&now);
    const auto ticks = [](const FILETIME &f) {
        return (static_cast<uint64_t>(f.dwHighDateTime) << 32U) | f.dwLowDateTime;
    };
    return static_cast<double>(ticks(now) - ticks(created)) / 1.0e4; // 100 ns units
#elif defined(__linux__)
    // Field 22 of /proc/self/stat: start time in clock ticks since boot.
    std::FILE *f = std::fopen("/proc/self/stat", "r");
    if (f == nullptr) {
        return -1.0;
    }
    char buf[1024] = {};
    const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
    std::fclose(f);
    buf[n] = '\0';
    const char *p = std::strrchr(buf, ')'); // the command name may hold spaces
    if (p == nullptr) {
        return -1.0;
    }
    // After ") ": state, then fields 4..21, then starttime (field 22).
    p += 2;
    for (int field = 3; field < 22 && *p != '\0'; ++p) {
        if (*p == ' ') {
            ++field;
        }
    }
    char *end = nullptr;
    const unsigned long long start = std::strtoull(p, &end, 10);
    if (end == p) {
        return -1.0;
    }
    timespec boot{};
    if (clock_gettime(CLOCK_BOOTTIME, &boot) != 0) {
        return -1.0;
    }
    const double hz = static_cast<double>(sysconf(_SC_CLK_TCK));
    return (static_cast<double>(boot.tv_sec) + static_cast<double>(boot.tv_nsec) / 1.0e9 -
            static_cast<double>(start) / hz) * 1000.0;
#else
    return -1.0;
#endif
}

bool mv_window_has_blur_backdrop(const mv_window *window) {
    return window != nullptr && window->native != nullptr && window->native->has_blur_backdrop();
}

size_t mv_window_backdrop_description(const mv_window *window, char *buffer, size_t size) {
    std::string text = "none (no window)";
    if (window != nullptr && window->native != nullptr) {
        text = (window->flags & MV_WINDOW_TRANSPARENT) != 0U ? window->native->backdrop_description()
                                                              : std::string("none (opaque window)");
    }
    if (buffer != nullptr && size > 0) {
        const size_t n = std::min(size - 1, text.size());
        std::memcpy(buffer, text.data(), n);
        buffer[n] = '\0';
    }
    return text.size();
}

bool mv_window_is_focused(const mv_window *window) {
    if (window == nullptr) {
        return false;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    return window->focused;
}

mv_result mv_window_invalidate_rect(mv_window *window, const mv_rect *rect) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (rect != nullptr && !miyov::window::valid_rect(*rect)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    {
        std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
        if (window->closed) {
            return MV_ERROR_INVALID_STATE;
        }
        const mv_irect r = miyov::window::logical_to_damage(*window, rect);
        if (r.width == 0 || r.height == 0) {
            return MV_OK; // nothing visible to repaint
        }
        miyov::window::add_damage_locked(*window, r);
    }
    miyov::window::wake_platform();
    return MV_OK;
}

mv_result mv_window_set_text_input_enabled(mv_window *window, bool enabled) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (window->text_input_enabled == enabled) {
        return MV_OK;
    }
    window->text_input_enabled = enabled;
    if (window->native) {
        window->native->set_text_input(enabled, window->text_input_rect);
    }
    if (!enabled) {
        miyov::window::post_composition(window, std::string(), -1);
    }
    return MV_OK;
}

bool mv_window_is_text_input_enabled(const mv_window *window) {
    return window != nullptr && window->text_input_enabled;
}

mv_result mv_window_set_text_input_rect(mv_window *window, const mv_rect *caret) {
    if (window == nullptr || caret == nullptr || !miyov::window::valid_rect(*caret)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    window->text_input_rect = *caret;
    if (window->native && window->text_input_enabled) {
        window->native->set_text_input(true, *caret);
    }
    return MV_OK;
}

size_t mv_window_get_ime_composition(const mv_window *window, char *buffer, size_t buffer_size,
                                     int32_t *out_cursor) {
    if (out_cursor != nullptr) {
        *out_cursor = -1;
    }
    if (window == nullptr) {
        if (buffer != nullptr && buffer_size > 0) {
            buffer[0] = '\0';
        }
        return 0;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    const std::string &text = window->composition;
    if (buffer != nullptr && buffer_size > 0) {
        size_t n = std::min(text.size(), buffer_size - 1U);
        while (n > 0 && n < text.size() && (static_cast<unsigned char>(text[n]) & 0xC0U) == 0x80U) {
            --n; // do not cut a code point
        }
        std::memcpy(buffer, text.data(), n);
        buffer[n] = '\0';
    }
    if (out_cursor != nullptr) {
        *out_cursor = window->composition_cursor;
    }
    return text.size();
}

mv_result mv_clipboard_set_text(mv_window *window, const char *utf8, size_t length) {
    if (window == nullptr || (utf8 == nullptr && length > 0)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    std::string text;
    try {
        text.assign(utf8 != nullptr ? utf8 : "", length);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    if (miyov::window::is_win32_backend()) {
        return miyov::window::set_clipboard_win32(text) ? MV_OK : MV_ERROR_PLATFORM;
    }
    EventLoop &loop = EventLoop::instance();
    Platform *platform = nullptr;
    {
        std::lock_guard<std::mutex> lock(loop.mutex);
        platform = loop.platform.get();
    }
    if (platform != nullptr && platform->set_clipboard(*window, text)) {
        return MV_OK;
    }
    try {
        miyov::window::local_clipboard() = std::move(text);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

size_t mv_clipboard_get_text(mv_window *window, char *buffer, size_t buffer_size) {
    if (buffer != nullptr && buffer_size > 0) {
        buffer[0] = '\0';
    }
    if (window == nullptr) {
        return 0;
    }
    std::string text;
    bool have = false;
    try {
        if (miyov::window::is_win32_backend()) {
            have = miyov::window::get_clipboard_win32(text);
        } else {
            EventLoop &loop = EventLoop::instance();
            Platform *platform = nullptr;
            {
                std::lock_guard<std::mutex> lock(loop.mutex);
                platform = loop.platform.get();
            }
            have = platform != nullptr && platform->get_clipboard(*window, text);
            if (!have && (platform == nullptr || std::strcmp(platform->name(), "headless") == 0)) {
                text = miyov::window::local_clipboard();
                have = true;
            }
        }
    } catch (const std::bad_alloc &) {
        return 0;
    }
    if (!have) {
        return 0;
    }
    if (buffer != nullptr && buffer_size > 0) {
        size_t n = std::min(text.size(), buffer_size - 1U);
        while (n > 0 && n < text.size() && (static_cast<unsigned char>(text[n]) & 0xC0U) == 0x80U) {
            --n;
        }
        std::memcpy(buffer, text.data(), n);
        buffer[n] = '\0';
    }
    return text.size();
}

mv_result mv_window_request_close(mv_window *window) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    {
        std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
        if (window->closed) {
            return MV_OK;
        }
        window->close_requested = true;
    }
    miyov::window::wake_platform();
    return MV_OK;
}

bool mv_window_is_closed(const mv_window *window) {
    if (window == nullptr) {
        return true;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    return window->closed;
}

bool mv_poll_events(void) { return miyov::window::dispatch_pending(true); }

bool mv_wait_events(uint32_t timeout_ms) {
    return mv_wait_events_ns(timeout_ms == MV_WAIT_FOREVER ? MV_WAIT_FOREVER_NS
                                                           : static_cast<uint64_t>(timeout_ms) * 1000000U);
}

bool mv_wait_events_ns(uint64_t timeout_ns) {
    EventLoop &loop = EventLoop::instance();
    bool pending = false;
    {
        std::lock_guard<std::mutex> lock(loop.mutex);
        if (miyov::window::open_count_locked(loop) == 0 && loop.keep_alive == 0) {
            return false;
        }
        pending = miyov::window::has_pending_locked();
    }
    if (!pending && timeout_ns > 0) {
        if (loop.platform) {
            loop.platform->wait(timeout_ns);
        } else {
            // No backend yet (a tray icon before any window on Linux): the
            // condition variable that every wake also signals.
            std::unique_lock<std::mutex> lock(loop.mutex);
            auto ready = [] { return miyov::window::has_pending_locked(); };
            // Longer than a day is forever (and would overflow the clock).
            if (timeout_ns > miyov::window::kLongestWaitNs) {
                loop.wakeup.wait(lock, ready);
            } else {
                loop.wakeup.wait_for(lock, std::chrono::nanoseconds(timeout_ns), ready);
            }
        }
    }
    return miyov::window::dispatch_pending(true);
}

void mv_wake_event_loop(void) { miyov::window::wake_platform(); }

uint32_t mv_window_open_count(void) {
    EventLoop &loop = EventLoop::instance();
    std::lock_guard<std::mutex> lock(loop.mutex);
    return miyov::window::open_count_locked(loop);
}

mv_result mv_window_set_owner(mv_window *window, mv_window *owner) {
    if (window == nullptr || owner == window) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    EventLoop &loop = EventLoop::instance();
    {
        std::lock_guard<std::mutex> lock(loop.mutex);
        if (owner != nullptr && !miyov::window::is_registered_locked(owner)) {
            return MV_ERROR_INVALID_ARGUMENT;
        }
    }
    // No cycles: `window` must not be among the owners of `owner`.
    for (const mv_window *o = owner; o != nullptr; o = o->owner) {
        if (o == window) {
            return MV_ERROR_INVALID_ARGUMENT;
        }
    }
    if (window->owner == owner) {
        return MV_OK;
    }
    window->owner = owner;
    if (window->native) {
        window->native->apply_owner();
    }
    return MV_OK;
}

mv_window *mv_window_get_owner(const mv_window *window) { return window != nullptr ? window->owner : nullptr; }

mv_result mv_loop_post(mv_loop_task_fn task, void *userdata) {
    if (task == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::window::post_task(task, userdata) ? MV_OK : MV_ERROR_OUT_OF_MEMORY;
}

void mv_loop_retain(void) { miyov::window::add_keep_alive(1); }

void mv_loop_release(void) {
    miyov::window::add_keep_alive(-1);
    miyov::window::wake_platform(); // a waiting loop may have to return false now
}

} // extern "C"
