// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-window headless backend: windows without an OS surface. Used when no
// display is available (CI, servers) and by the unit tests
// (MIYOV_WINDOW_BACKEND=headless). The event model (resize, coalesced
// damage, close, blocking waits, cross-thread wakeups) is identical to the
// native backends. MIYOV_SCALE=<float> gives headless windows a DPI scale
// so logical vs physical mapping is testable without a display.

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "wait_win32.hpp"
#endif

#include "window_impl.hpp"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>

namespace miyov::window {
namespace {

class HeadlessWindow final : public NativeWindow {
  public:
    void maximize() override { post_window_state(window_, true, false); }
    void minimize() override { post_window_state(window_, false, true); }
    void restore() override { post_window_state(window_, false, false); }
    explicit HeadlessWindow(mv_window *w) : window_(w) {}

  private:
    mv_window *window_;
};

class HeadlessPlatform final : public Platform {
  public:
    const char *name() const override { return "headless"; }

    mv_result create_window(mv_window &window, const mv_window_desc &) override {
        window.native = std::make_unique<HeadlessWindow>(&window);
        const std::string forced = get_env("MIYOV_SCALE");
        if (!forced.empty()) {
            const float scale = std::strtof(forced.c_str(), nullptr);
            if (std::isfinite(scale) && scale >= 0.5f && scale <= 8.0f) {
                window.dpi_scale = scale;
                window.pixel_width = to_physical(window.width, scale);
                window.pixel_height = to_physical(window.height, scale);
            }
        }
        window.focused = (window.flags & MV_WINDOW_HIDDEN) == 0U;
        return MV_OK;
    }

    void pump() override {}

#if defined(_WIN32)
    // The wait of real windows: a condition variable ends up to 16 ms late.
    bool create() { return waiter_.create(); }

    void wait(uint64_t timeout_ns) override {
        using Clock = std::chrono::steady_clock;
        const bool forever = timeout_ns > kLongestWaitNs;
        const auto end = Clock::now() + std::chrono::nanoseconds(forever ? 0 : timeout_ns);
        for (;;) {
            waiter_.wait(timeout_ns, false);
            {
                std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
                if (has_pending_locked()) {
                    return;
                }
            }
            // A wake() from before the last pump() does not end the wait.
            if (!forever) {
                const auto left = std::chrono::duration_cast<std::chrono::nanoseconds>(end - Clock::now()).count();
                if (left <= 0) {
                    return;
                }
                timeout_ns = static_cast<uint64_t>(left);
            }
        }
    }

    void wake() override { waiter_.wake(); }

  private:
    Win32Waiter waiter_;
#else
    bool create() { return true; }

    void wait(uint64_t timeout_ns) override {
        EventLoop &loop = EventLoop::instance();
        std::unique_lock<std::mutex> lock(loop.mutex);
        auto ready = [] { return has_pending_locked(); };
        if (timeout_ns > kLongestWaitNs) {
            loop.wakeup.wait(lock, ready);
        } else {
            loop.wakeup.wait_for(lock, std::chrono::nanoseconds(timeout_ns), ready);
        }
    }

    // mv_wake_event_loop / invalidation already notify loop.wakeup.
    void wake() override {}
#endif
};

} // namespace

std::unique_ptr<Platform> create_headless_platform() {
    auto platform = std::make_unique<HeadlessPlatform>();
    if (!platform->create()) {
        return nullptr;
    }
    return platform;
}

} // namespace miyov::window
