// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Private to vexel-window. Never include from other modules or src/framework.

#pragma once

#include "vexel/window.h"

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

struct vx_window {
    std::string title;
    int32_t width = 0;  // logical
    int32_t height = 0; // logical
    uint32_t flags = 0;
    uint32_t chrome = VX_CHROME_NATIVE;
    float dpi_scale = 1.0f;

    vx_event_fn event_callback = nullptr;
    void *event_userdata = nullptr;
    vx_hit_test_fn hit_test_callback = nullptr;
    void *hit_test_userdata = nullptr;

    // Guarded by EventLoop::mutex.
    bool pending_resize = true;
    bool has_damage = false;
    vx_irect damage{0, 0, 0, 0};
    bool close_requested = false;
    bool closed = false;
};

namespace vexel::window {

// Process-wide loop state. Holds non-owning pointers to live windows; each
// window is owned by the caller between vx_window_create/vx_window_destroy.
struct EventLoop {
    std::mutex mutex;
    std::condition_variable wakeup;
    std::vector<vx_window *> windows;
    bool wake_requested = false;

    static EventLoop &instance();
};

} // namespace vexel::window
