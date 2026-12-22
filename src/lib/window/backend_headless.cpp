// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-window headless backend: windows without an OS surface. Used when no
// display is available (CI, servers) and by the unit tests
// (MIYOV_WINDOW_BACKEND=headless). The event model (resize, coalesced
// damage, close, blocking waits, cross-thread wakeups) is identical to the
// native backends. MIYOV_SCALE=<float> gives headless windows a DPI scale
// so logical vs physical mapping is testable without a display.

#include "window_impl.hpp"

#include <chrono>
#include <cmath>
#include <cstdlib>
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

    void wait(uint32_t timeout_ms) override {
        EventLoop &loop = EventLoop::instance();
        std::unique_lock<std::mutex> lock(loop.mutex);
        auto ready = [] { return has_pending_locked(); };
        if (timeout_ms == MV_WAIT_FOREVER) {
            loop.wakeup.wait(lock, ready);
        } else {
            loop.wakeup.wait_for(lock, std::chrono::milliseconds(timeout_ms), ready);
        }
    }

    // mv_wake_event_loop / invalidation already notify loop.wakeup.
    void wake() override {}
};

} // namespace

std::unique_ptr<Platform> create_headless_platform() { return std::make_unique<HeadlessPlatform>(); }

} // namespace miyov::window
