// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-window: window objects and the caller-owned event loop.
//
// PHASE 0 PLACEHOLDER: the headless backend below is a stand-in until the Phase 1
// Win32 (DWM, WM_NCHITTEST, WM_DPICHANGED) and Wayland/X11 backends.
//
// Phase 0 backend is headless: windows have no OS surface, but the full event
// model (resize, coalesced paint damage, close requests, blocking waits and
// cross-thread wakeups) behaves exactly as the Phase 1 Win32 and
// Wayland/X11 backends will.

#include "window_impl.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <new>

namespace vexel::window {

EventLoop &EventLoop::instance() {
    static EventLoop loop;
    return loop;
}

namespace {

bool is_registered(const EventLoop &loop, const vx_window *window) {
    return std::find(loop.windows.begin(), loop.windows.end(), window) != loop.windows.end();
}

vx_irect to_physical(const vx_window &w, const vx_rect *rect) {
    const float s = w.dpi_scale;
    const int32_t pw = static_cast<int32_t>(std::lround(static_cast<float>(w.width) * s));
    const int32_t ph = static_cast<int32_t>(std::lround(static_cast<float>(w.height) * s));
    if (rect == nullptr) {
        return vx_irect{0, 0, pw, ph};
    }
    auto x0 = static_cast<int32_t>(std::floor(rect->x * s));
    auto y0 = static_cast<int32_t>(std::floor(rect->y * s));
    auto x1 = static_cast<int32_t>(std::ceil((rect->x + rect->width) * s));
    auto y1 = static_cast<int32_t>(std::ceil((rect->y + rect->height) * s));
    x0 = std::clamp(x0, 0, pw);
    y0 = std::clamp(y0, 0, ph);
    x1 = std::clamp(x1, 0, pw);
    y1 = std::clamp(y1, 0, ph);
    return vx_irect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

vx_irect union_rect(const vx_irect &a, const vx_irect &b) {
    const int32_t x0 = std::min(a.x, b.x);
    const int32_t y0 = std::min(a.y, b.y);
    const int32_t x1 = std::max(a.x + a.width, b.x + b.width);
    const int32_t y1 = std::max(a.y + a.height, b.y + b.height);
    return vx_irect{x0, y0, x1 - x0, y1 - y0};
}

bool has_pending_locked(const EventLoop &loop) {
    return std::any_of(loop.windows.begin(), loop.windows.end(), [](const vx_window *w) {
        return !w->closed && (w->pending_resize || w->has_damage || w->close_requested);
    });
}

uint32_t open_count_locked(const EventLoop &loop) {
    return static_cast<uint32_t>(std::count_if(loop.windows.begin(), loop.windows.end(),
                                               [](const vx_window *w) { return !w->closed; }));
}

vx_event make_event(vx_window *w, uint32_t type) {
    vx_event ev{};
    ev.struct_size = sizeof(vx_event);
    ev.type = type;
    ev.window = w;
    return ev;
}

// Collect pending events under the lock, then dispatch without holding it so
// callbacks may invalidate, request close or destroy windows.
bool dispatch_pending() {
    EventLoop &loop = EventLoop::instance();
    std::vector<vx_event> events;
    {
        std::lock_guard<std::mutex> lock(loop.mutex);
        for (vx_window *w : loop.windows) {
            if (w->closed) {
                continue;
            }
            if (w->pending_resize) {
                vx_event ev = make_event(w, VX_EVENT_RESIZE);
                ev.data.resize.width = w->width;
                ev.data.resize.height = w->height;
                events.push_back(ev);
                w->pending_resize = false;
            }
            if (w->has_damage) {
                vx_event ev = make_event(w, VX_EVENT_PAINT);
                ev.data.paint.damage = w->damage;
                events.push_back(ev);
                w->has_damage = false;
                w->damage = vx_irect{0, 0, 0, 0};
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
            if (!is_registered(loop, ev.window)) {
                continue; // destroyed by an earlier callback
            }
            callback = ev.window->event_callback;
            userdata = ev.window->event_userdata;
        }
        if (callback != nullptr) {
            callback(&ev, userdata);
        }
    }

    std::lock_guard<std::mutex> lock(loop.mutex);
    return open_count_locked(loop) > 0;
}

} // namespace
} // namespace vexel::window

using vexel::window::EventLoop;

extern "C" {

vx_result vx_window_create(const vx_window_desc *desc, vx_window **out_window) {
    if (out_window == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    *out_window = nullptr;
    if (desc == nullptr || desc->struct_size < sizeof(vx_window_desc) || desc->width <= 0 ||
        desc->height <= 0 || desc->chrome > VX_CHROME_LINUX) {
        return VX_ERROR_INVALID_ARGUMENT;
    }

    std::unique_ptr<vx_window> window(new (std::nothrow) vx_window());
    if (!window) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    try {
        window->title = desc->title != nullptr ? desc->title : "";
        window->width = desc->width;
        window->height = desc->height;
        window->flags = desc->flags;
        window->chrome = desc->chrome;
        window->has_damage = true;
        window->damage = vexel::window::to_physical(*window, nullptr);

        EventLoop &loop = EventLoop::instance();
        std::lock_guard<std::mutex> lock(loop.mutex);
        loop.windows.push_back(window.get());
        loop.wake_requested = true;
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    EventLoop::instance().wakeup.notify_all();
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
    loop.wakeup.notify_all();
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

vx_result vx_window_set_title(vx_window *window, const char *title_utf8) {
    if (window == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    try {
        window->title = title_utf8 != nullptr ? title_utf8 : "";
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
    return vx_window_invalidate_rect(window, nullptr);
}

vx_result vx_window_get_size(const vx_window *window, int32_t *out_width, int32_t *out_height) {
    if (window == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (out_width != nullptr) {
        *out_width = window->width;
    }
    if (out_height != nullptr) {
        *out_height = window->height;
    }
    return VX_OK;
}

float vx_window_get_dpi_scale(const vx_window *window) {
    return window != nullptr ? window->dpi_scale : 1.0f;
}

vx_result vx_window_get_surface(const vx_window *window, vx_surface_desc *out_surface) {
    if (window == nullptr || out_surface == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    const vx_irect full = vexel::window::to_physical(*window, nullptr);
    *out_surface = vx_surface_desc{};
    out_surface->struct_size = sizeof(vx_surface_desc);
    out_surface->kind = VX_SURFACE_HEADLESS;
    out_surface->native_display = nullptr;
    out_surface->native_window = nullptr;
    out_surface->pixel_width = full.width;
    out_surface->pixel_height = full.height;
    out_surface->dpi_scale = window->dpi_scale;
    return VX_OK;
}

vx_result vx_window_invalidate_rect(vx_window *window, const vx_rect *rect) {
    if (window == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (rect != nullptr && (rect->width < 0.0f || rect->height < 0.0f)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    EventLoop &loop = EventLoop::instance();
    {
        std::lock_guard<std::mutex> lock(loop.mutex);
        if (window->closed) {
            return VX_ERROR_INVALID_STATE;
        }
        const vx_irect r = vexel::window::to_physical(*window, rect);
        if (r.width == 0 || r.height == 0) {
            return VX_OK; // nothing visible to repaint
        }
        window->damage = window->has_damage ? vexel::window::union_rect(window->damage, r) : r;
        window->has_damage = true;
    }
    loop.wakeup.notify_all();
    return VX_OK;
}

vx_result vx_window_request_close(vx_window *window) {
    if (window == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    EventLoop &loop = EventLoop::instance();
    {
        std::lock_guard<std::mutex> lock(loop.mutex);
        if (window->closed) {
            return VX_OK;
        }
        window->close_requested = true;
    }
    loop.wakeup.notify_all();
    return VX_OK;
}

bool vx_window_is_closed(const vx_window *window) {
    if (window == nullptr) {
        return true;
    }
    std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
    return window->closed;
}

bool vx_poll_events(void) { return vexel::window::dispatch_pending(); }

bool vx_wait_events(uint32_t timeout_ms) {
    EventLoop &loop = EventLoop::instance();
    {
        std::unique_lock<std::mutex> lock(loop.mutex);
        if (vexel::window::open_count_locked(loop) == 0) {
            return false;
        }
        auto ready = [&loop] {
            return loop.wake_requested || vexel::window::has_pending_locked(loop);
        };
        if (timeout_ms == VX_WAIT_FOREVER) {
            loop.wakeup.wait(lock, ready);
        } else if (timeout_ms > 0) {
            loop.wakeup.wait_for(lock, std::chrono::milliseconds(timeout_ms), ready);
        }
        loop.wake_requested = false;
    }
    return vexel::window::dispatch_pending();
}

void vx_wake_event_loop(void) {
    EventLoop &loop = EventLoop::instance();
    {
        std::lock_guard<std::mutex> lock(loop.mutex);
        loop.wake_requested = true;
    }
    loop.wakeup.notify_all();
}

uint32_t vx_window_open_count(void) {
    EventLoop &loop = EventLoop::instance();
    std::lock_guard<std::mutex> lock(loop.mutex);
    return vexel::window::open_count_locked(loop);
}

} // extern "C"
