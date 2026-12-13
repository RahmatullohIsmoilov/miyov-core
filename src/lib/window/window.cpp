// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-window: public C API, backend selection, the coalescing event queue
// and the caller-owned event loop. OS specifics live in backend_*.cpp.
//
// Idle CPU is 0%: vx_wait_events() blocks in the OS (GetMessage-style wait,
// poll() on the display fd, or a condition variable) until input arrives, a
// rect is invalidated or vx_wake_event_loop() is called. Damage is coalesced
// into one VX_EVENT_PAINT per window per dispatch.

#include "window_impl.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>

namespace vexel::window {

EventLoop &EventLoop::instance() {
    static EventLoop loop;
    return loop;
}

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

bool is_registered_locked(const vx_window *window) {
    const EventLoop &loop = EventLoop::instance();
    return std::find(loop.windows.begin(), loop.windows.end(), window) != loop.windows.end();
}

namespace {

vx_irect full_damage(const vx_window &w) { return vx_irect{0, 0, w.pixel_width, w.pixel_height}; }

vx_irect logical_to_damage(const vx_window &w, const vx_rect *rect) {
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
    return vx_irect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

vx_irect clip_damage(const vx_window &w, const vx_irect &r) {
    const int32_t x0 = std::clamp(r.x, 0, w.pixel_width);
    const int32_t y0 = std::clamp(r.y, 0, w.pixel_height);
    const int32_t x1 = std::clamp(r.x + r.width, 0, w.pixel_width);
    const int32_t y1 = std::clamp(r.y + r.height, 0, w.pixel_height);
    return vx_irect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

vx_irect union_rect(const vx_irect &a, const vx_irect &b) {
    const int32_t x0 = std::min(a.x, b.x);
    const int32_t y0 = std::min(a.y, b.y);
    const int32_t x1 = std::max(a.x + a.width, b.x + b.width);
    const int32_t y1 = std::max(a.y + a.height, b.y + b.height);
    return vx_irect{x0, y0, x1 - x0, y1 - y0};
}

void add_damage_locked(vx_window &w, const vx_irect &r) {
    if (r.width <= 0 || r.height <= 0) {
        return;
    }
    w.damage = w.has_damage ? union_rect(w.damage, r) : r;
    w.has_damage = true;
}

bool paint_ready(const vx_window &w) {
    return w.has_damage && (w.native == nullptr || !w.native->paint_throttled());
}

uint32_t open_count_locked(const EventLoop &loop) {
    return static_cast<uint32_t>(std::count_if(loop.windows.begin(), loop.windows.end(),
                                               [](const vx_window *w) { return !w->closed; }));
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
    std::vector<vx_event> events;
    {
        std::lock_guard<std::mutex> lock(loop.mutex);
        loop.wake_requested = false;
        for (vx_window *w : loop.windows) {
            if (w->closed) {
                w->queue.clear();
                continue;
            }
            for (const vx_event &ev : w->queue) {
                events.push_back(ev);
            }
            w->queue.clear();
            if (w->pending_resize) {
                vx_event ev = make_event(w, VX_EVENT_RESIZE);
                ev.data.resize.width = w->width;
                ev.data.resize.height = w->height;
                ev.data.resize.pixel_width = w->pixel_width;
                ev.data.resize.pixel_height = w->pixel_height;
                events.push_back(ev);
                w->pending_resize = false;
            }
            if (paint_ready(*w)) {
                const vx_irect d = clip_damage(*w, w->damage);
                w->has_damage = false;
                w->damage = vx_irect{0, 0, 0, 0};
                if (d.width > 0 && d.height > 0) {
                    vx_event ev = make_event(w, VX_EVENT_PAINT);
                    ev.data.paint.damage = d;
                    events.push_back(ev);
                }
            }
            if (w->close_requested) {
                events.push_back(make_event(w, VX_EVENT_CLOSE_REQUESTED));
                w->close_requested = false;
                w->closed = true;
            }
        }
    }

    for (const vx_event &ev : events) {
        vx_event_fn callback = nullptr;
        void *userdata = nullptr;
        {
            std::lock_guard<std::mutex> lock(loop.mutex);
            if (!is_registered_locked(ev.window)) {
                continue; // destroyed by an earlier callback
            }
            callback = ev.window->event_callback;
            userdata = ev.window->event_userdata;
        }
        if (ev.type == VX_EVENT_PAINT && ev.window->native) {
            ev.window->native->before_paint();
        }
        if (callback != nullptr) {
            callback(&ev, userdata);
        }
    }

    std::lock_guard<std::mutex> lock(loop.mutex);
    return open_count_locked(loop) > 0;
}

bool valid_rect(const vx_rect &r) {
    return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.width) &&
           std::isfinite(r.height) && r.width >= 0.0f && r.height >= 0.0f;
}

std::unique_ptr<Platform> select_platform() {
    const std::string forced = get_env("VEXEL_WINDOW_BACKEND");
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
        std::fprintf(stderr, "vexel: unknown VEXEL_WINDOW_BACKEND '%s', using auto\n",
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
        std::fprintf(stderr, "vexel: could not connect to the display (WAYLAND_DISPLAY='%s', "
                             "DISPLAY='%s'); using the headless backend\n",
                     get_env("WAYLAND_DISPLAY").c_str(), get_env("DISPLAY").c_str());
    }
    return create_headless_platform();
}

} // namespace

vx_event make_event(vx_window *w, uint32_t type) {
    vx_event ev{};
    ev.struct_size = sizeof(vx_event);
    ev.type = type;
    ev.window = w;
    return ev;
}

void post_event(vx_window *w, const vx_event &ev) {
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    try {
        w->queue.push_back(ev);
    } catch (const std::bad_alloc &) {
        // Dropping one input event under memory pressure is the safest
        // option inside an OS callback.
    }
}

void post_resize(vx_window *w, int32_t pixel_width, int32_t pixel_height) {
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

void post_scale(vx_window *w, float scale, int32_t pixel_width, int32_t pixel_height) {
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
        vx_event ev = make_event(w, VX_EVENT_DPI_CHANGED);
        ev.data.dpi.scale = scale;
        try {
            w->queue.push_back(ev);
        } catch (const std::bad_alloc &) {
        }
    }
    w->pending_resize = true;
    add_damage_locked(*w, full_damage(*w));
}

void post_damage(vx_window *w, const vx_irect &physical) {
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    add_damage_locked(*w, clip_damage(*w, physical));
}

void post_close_request(vx_window *w) {
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    if (!w->closed) {
        w->close_requested = true;
    }
}

void post_window_state(vx_window *w, bool maximized, bool minimized) {
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    if (w->maximized == maximized && w->minimized == minimized) {
        return;
    }
    w->maximized = maximized;
    w->minimized = minimized;
    vx_event ev = make_event(w, VX_EVENT_WINDOW_STATE);
    ev.data.state.maximized = maximized;
    ev.data.state.minimized = minimized;
    try {
        w->queue.push_back(ev);
    } catch (const std::bad_alloc &) {
    }
}

void post_focus(vx_window *w, bool focused) {
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    if (w->focused == focused) {
        return;
    }
    w->focused = focused;
    vx_event ev = make_event(w, VX_EVENT_FOCUS);
    ev.data.focus.focused = focused;
    try {
        w->queue.push_back(ev);
    } catch (const std::bad_alloc &) {
    }
}

float effective_resize_border(const vx_window &w) {
    if (w.resize_border > 0.0f) {
        return w.resize_border;
    }
    return w.native ? w.native->default_resize_border() : 6.0f;
}

uint32_t hit_test(vx_window *w, vx_point logical) {
    vx_hit_test_fn callback = nullptr;
    void *userdata = nullptr;
    {
        std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
        callback = w->hit_test_callback;
        userdata = w->hit_test_userdata;
    }
    const uint32_t region =
        callback != nullptr ? callback(w, logical, userdata) : vx_window_default_hit_test(w, logical);
    return region <= VX_HIT_CLOSE ? region : static_cast<uint32_t>(VX_HIT_CLIENT);
}

void dispatch_now() {
    EventLoop &loop = EventLoop::instance();
    if (loop.dispatch_depth > 0) {
        return;
    }
    dispatch_pending(false);
}

bool has_pending_locked() {
    const EventLoop &loop = EventLoop::instance();
    if (loop.wake_requested) {
        return true;
    }
    return std::any_of(loop.windows.begin(), loop.windows.end(), [](const vx_window *w) {
        return !w->closed &&
               (!w->queue.empty() || w->pending_resize || paint_ready(*w) || w->close_requested);
    });
}

} // namespace vexel::window

using vexel::window::EventLoop;

extern "C" {

vx_result vx_window_create(const vx_window_desc *desc, vx_window **out_window) {
    if (out_window == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    *out_window = nullptr;
    if (desc == nullptr || desc->struct_size < sizeof(vx_window_desc) || desc->width <= 0 ||
        desc->height <= 0 || desc->width > 16384 || desc->height > 16384 ||
        desc->chrome > VX_CHROME_LINUX) {
        return VX_ERROR_INVALID_ARGUMENT;
    }

    std::unique_ptr<vx_window> window(new (std::nothrow) vx_window());
    if (!window) {
        return VX_ERROR_OUT_OF_MEMORY;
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
        if (desc->chrome != VX_CHROME_NATIVE) {
            window->flags |= VX_WINDOW_BORDERLESS;
        }

        if (!loop.platform) {
            auto platform = vexel::window::select_platform();
            if (!platform) {
                return VX_ERROR_UNSUPPORTED; // forced backend not available
            }
            std::lock_guard<std::mutex> lock(loop.mutex);
            loop.platform = std::move(platform);
        }
        const vx_result r = loop.platform->create_window(*window, *desc);
        if (r != VX_OK) {
            return r;
        }

        std::lock_guard<std::mutex> lock(loop.mutex);
        window->pending_resize = true;
        window->has_damage = true;
        window->damage = vx_irect{0, 0, window->pixel_width, window->pixel_height};
        loop.windows.push_back(window.get());
        loop.wake_requested = true;
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    loop.wakeup.notify_all();
    *out_window = window.release(); // ownership passes to the caller
    return VX_OK;
}

void vx_window_destroy(vx_window *window) {
    if (window == nullptr) {
        return;
    }
    std::unique_ptr<vx_window> owner(window); // reclaim ownership
    EventLoop &loop = EventLoop::instance();
    {
        std::lock_guard<std::mutex> lock(loop.mutex);
        auto it = std::find(loop.windows.begin(), loop.windows.end(), window);
        if (it != loop.windows.end()) {
            loop.windows.erase(it);
        }
        loop.wake_requested = true;
    }
    owner->native.reset(); // OS teardown may call back into post_* helpers
    loop.wakeup.notify_all();
}

const char *vx_window_backend_name(void) {
    EventLoop &loop = EventLoop::instance();
    std::lock_guard<std::mutex> lock(loop.mutex);
    return loop.platform ? loop.platform->name() : "none";
}

vx_result vx_window_set_event_callback(vx_window *window, vx_event_fn callback, void *userdata) {
    if (window == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    window->event_callback = callback;
    window->event_userdata = userdata;
    return VX_OK;
}

vx_result vx_window_set_hit_test_callback(vx_window *window, vx_hit_test_fn callback,
                                          void *userdata) {
    if (window == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    window->hit_test_callback = callback;
    window->hit_test_userdata = userdata;
    return VX_OK;
}

uint32_t vx_window_default_hit_test(const vx_window *window, vx_point p) {
    if (window == nullptr) {
        return VX_HIT_CLIENT;
    }
    const auto w = static_cast<float>(window->width);
    const auto h = static_cast<float>(window->height);
    if ((window->flags & VX_WINDOW_RESIZABLE) != 0U && !window->maximized) {
        const float b = vexel::window::effective_resize_border(*window);
        const float c = 2.0f * b; // corners grab a little further along each edge
        const bool left = p.x < b;
        const bool right = p.x >= w - b;
        const bool top = p.y < b;
        const bool bottom = p.y >= h - b;
        if (top) {
            return p.x < c ? VX_HIT_TOP_LEFT : (p.x >= w - c ? VX_HIT_TOP_RIGHT : VX_HIT_TOP);
        }
        if (bottom) {
            return p.x < c ? VX_HIT_BOTTOM_LEFT
                           : (p.x >= w - c ? VX_HIT_BOTTOM_RIGHT : VX_HIT_BOTTOM);
        }
        if (left) {
            return p.y < c ? VX_HIT_TOP_LEFT : (p.y >= h - c ? VX_HIT_BOTTOM_LEFT : VX_HIT_LEFT);
        }
        if (right) {
            return p.y < c ? VX_HIT_TOP_RIGHT : (p.y >= h - c ? VX_HIT_BOTTOM_RIGHT : VX_HIT_RIGHT);
        }
    }
    for (const vx_rect &r : window->drag_regions) {
        if (p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height) {
            return VX_HIT_CAPTION;
        }
    }
    return VX_HIT_CLIENT;
}

vx_result vx_window_set_drag_regions(vx_window *window, const vx_rect *regions, uint32_t count) {
    if (window == nullptr || (count > 0 && regions == nullptr)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (count > 64) {
        return VX_ERROR_LIMIT_REACHED;
    }
    for (uint32_t i = 0; i < count; ++i) {
        if (!vexel::window::valid_rect(regions[i])) {
            return VX_ERROR_INVALID_ARGUMENT;
        }
    }
    try {
        std::vector<vx_rect> copy(regions, regions + count);
        std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
        window->drag_regions.swap(copy);
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    return VX_OK;
}

vx_result vx_window_set_resize_border(vx_window *window, float logical_px) {
    if (window == nullptr || !std::isfinite(logical_px) || logical_px < 0.0f ||
        logical_px > 64.0f) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    window->resize_border = logical_px;
    return VX_OK;
}

vx_result vx_window_set_title(vx_window *window, const char *title_utf8) {
    if (window == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    try {
        window->title = title_utf8 != nullptr ? title_utf8 : "";
        if (window->native) {
            window->native->set_title(window->title);
        }
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    return VX_OK;
}

vx_result vx_window_set_chrome(vx_window *window, uint32_t chrome) {
    if (window == nullptr || chrome > VX_CHROME_LINUX) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    window->chrome = chrome;
    if (window->native) {
        window->native->apply_chrome();
    }
    return vx_window_invalidate_rect(window, nullptr);
}

vx_result vx_window_get_size(const vx_window *window, int32_t *out_width, int32_t *out_height) {
    if (window == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    if (out_width != nullptr) {
        *out_width = window->width;
    }
    if (out_height != nullptr) {
        *out_height = window->height;
    }
    return VX_OK;
}

vx_result vx_window_get_pixel_size(const vx_window *window, int32_t *out_width,
                                   int32_t *out_height) {
    if (window == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    if (out_width != nullptr) {
        *out_width = window->pixel_width;
    }
    if (out_height != nullptr) {
        *out_height = window->pixel_height;
    }
    return VX_OK;
}

float vx_window_get_dpi_scale(const vx_window *window) {
    if (window == nullptr) {
        return 1.0f;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    return window->dpi_scale;
}

vx_result vx_window_get_surface(const vx_window *window, vx_surface_desc *out_surface) {
    if (window == nullptr || out_surface == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    *out_surface = vx_surface_desc{};
    out_surface->struct_size = sizeof(vx_surface_desc);
    out_surface->kind = VX_SURFACE_HEADLESS;
    if (window->native) {
        window->native->describe_surface(*out_surface);
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    out_surface->pixel_width = window->pixel_width;
    out_surface->pixel_height = window->pixel_height;
    out_surface->dpi_scale = window->dpi_scale;
    if ((window->flags & VX_WINDOW_TRANSPARENT) != 0U) {
        out_surface->flags |= VX_SURFACE_FLAG_TRANSPARENT;
    }
    return VX_OK;
}

vx_result vx_window_show(vx_window *window) {
    if (window == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (window->native) {
        window->native->show();
    }
    return VX_OK;
}

vx_result vx_window_minimize(vx_window *window) {
    if (window == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (window->native) {
        window->native->minimize();
    }
    return VX_OK;
}

vx_result vx_window_maximize(vx_window *window) {
    if (window == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (window->native) {
        window->native->maximize();
    }
    return VX_OK;
}

vx_result vx_window_restore(vx_window *window) {
    if (window == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (window->native) {
        window->native->restore();
    }
    return VX_OK;
}

bool vx_window_is_maximized(const vx_window *window) {
    if (window == nullptr) {
        return false;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    return window->maximized;
}

bool vx_window_has_system_frame(const vx_window *window) {
    return window != nullptr && window->native != nullptr && window->native->has_system_frame();
}

bool vx_window_has_blur_backdrop(const vx_window *window) {
    return window != nullptr && window->native != nullptr && window->native->has_blur_backdrop();
}

size_t vx_window_backdrop_description(const vx_window *window, char *buffer, size_t size) {
    std::string text = "none (no window)";
    if (window != nullptr && window->native != nullptr) {
        text = (window->flags & VX_WINDOW_TRANSPARENT) != 0U ? window->native->backdrop_description()
                                                              : std::string("none (opaque window)");
    }
    if (buffer != nullptr && size > 0) {
        const size_t n = std::min(size - 1, text.size());
        std::memcpy(buffer, text.data(), n);
        buffer[n] = '\0';
    }
    return text.size();
}

bool vx_window_is_focused(const vx_window *window) {
    if (window == nullptr) {
        return false;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    return window->focused;
}

vx_result vx_window_invalidate_rect(vx_window *window, const vx_rect *rect) {
    if (window == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (rect != nullptr && !vexel::window::valid_rect(*rect)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    {
        std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
        if (window->closed) {
            return VX_ERROR_INVALID_STATE;
        }
        const vx_irect r = vexel::window::logical_to_damage(*window, rect);
        if (r.width == 0 || r.height == 0) {
            return VX_OK; // nothing visible to repaint
        }
        vexel::window::add_damage_locked(*window, r);
    }
    vexel::window::wake_platform();
    return VX_OK;
}

vx_result vx_window_request_close(vx_window *window) {
    if (window == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    {
        std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
        if (window->closed) {
            return VX_OK;
        }
        window->close_requested = true;
    }
    vexel::window::wake_platform();
    return VX_OK;
}

bool vx_window_is_closed(const vx_window *window) {
    if (window == nullptr) {
        return true;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    return window->closed;
}

bool vx_poll_events(void) { return vexel::window::dispatch_pending(true); }

bool vx_wait_events(uint32_t timeout_ms) {
    EventLoop &loop = EventLoop::instance();
    bool pending = false;
    {
        std::lock_guard<std::mutex> lock(loop.mutex);
        if (vexel::window::open_count_locked(loop) == 0) {
            return false;
        }
        pending = vexel::window::has_pending_locked();
    }
    if (!pending && timeout_ms > 0 && loop.platform) {
        loop.platform->wait(timeout_ms);
    }
    return vexel::window::dispatch_pending(true);
}

void vx_wake_event_loop(void) { vexel::window::wake_platform(); }

uint32_t vx_window_open_count(void) {
    EventLoop &loop = EventLoop::instance();
    std::lock_guard<std::mutex> lock(loop.mutex);
    return vexel::window::open_count_locked(loop);
}

} // extern "C"
