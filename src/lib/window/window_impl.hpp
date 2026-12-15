// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Private to vexel-window. Never include from other modules or src/framework.
//
// Structure:
//   window.cpp            public C API, event queue, dispatch, hit testing
//   backend_headless.cpp  no OS window (CI, servers, tests)
//   backend_win32.cpp     Win32 + DWM chrome + per-monitor DPI v2
//   backend_x11.cpp       Xlib, borderless via _MOTIF_WM_HINTS
//   backend_wayland.cpp   xdg-shell with client-side decorations
//   keymap.cpp            platform scancodes -> enum vx_key (USB HID usages)

#pragma once

#include "vexel/window.h"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace vexel::window {

// One OS window. Owned by vx_window::native; lives on the UI thread.
class NativeWindow {
  public:
    NativeWindow() = default;
    NativeWindow(const NativeWindow &) = delete;
    NativeWindow &operator=(const NativeWindow &) = delete;
    virtual ~NativeWindow() = default;

    virtual void set_title(const std::string &title) { (void)title; }
    virtual void apply_chrome() {}
    virtual void show() {}
    virtual void minimize() {}
    virtual void maximize() {}
    virtual void restore() {}
    // Fill kind, native_display and native_window.
    virtual void describe_surface(vx_surface_desc &surface) const {
        surface.kind = VX_SURFACE_HEADLESS;
    }
    // Resize band used when vx_window::resize_border is 0.
    virtual float default_resize_border() const { return 6.0f; }
    // Called on the UI thread right before a VX_EVENT_PAINT is dispatched.
    virtual void before_paint() {}
    // True while the compositor has not yet shown the last frame (Wayland
    // frame callbacks). Paint events are held back meanwhile.
    virtual bool paint_throttled() const { return false; }
    // The system draws a frame around a borderless window (vx_window_has_system_frame).
    virtual bool has_system_frame() const { return false; }
    // The system asks for access-key underlines at all times (Windows' keyboard cues).
    virtual bool access_keys_always_underlined() const { return false; }
    // The OS blurs what is behind translucent pixels (vx_window_has_blur_backdrop).
    virtual bool has_blur_backdrop() const { return false; }
    // What the backdrop is and why, for diagnostics (--verbose).
    virtual std::string backdrop_description() const { return "none (no blur on this platform in Phase 1)"; }
    // Text input / IME state changed (UI thread). `caret` is logical
    // client coordinates; width/height may be 0.
    virtual void set_text_input(bool enabled, const vx_rect &caret) {
        (void)enabled;
        (void)caret;
    }
};

// Process-wide OS connection. Selected when the first window is created.
class Platform {
  public:
    Platform() = default;
    Platform(const Platform &) = delete;
    Platform &operator=(const Platform &) = delete;
    virtual ~Platform() = default;

    virtual const char *name() const = 0;
    // Create the OS window for `window` (whose size/flags are already set)
    // and store it in window.native.
    virtual vx_result create_window(vx_window &window, const vx_window_desc &desc) = 0;
    // Read OS events without blocking and translate them (post_* helpers).
    virtual void pump() = 0;
    // Block until OS input, a wake() or the timeout. Never holds the loop
    // mutex. Must return immediately if a wake() happened since the last
    // pump().
    virtual void wait(uint32_t timeout_ms) = 0;
    // Thread-safe.
    virtual void wake() = 0;
    // System clipboard (UI thread). Return false when the backend has none,
    // and the process-local clipboard is used instead.
    virtual bool set_clipboard(vx_window &window, const std::string &utf8) {
        (void)window;
        (void)utf8;
        return false;
    }
    virtual bool get_clipboard(vx_window &window, std::string &out_utf8) {
        (void)window;
        (void)out_utf8;
        return false;
    }
};

} // namespace vexel::window

struct vx_window {
    std::string title;
    uint32_t flags = 0;
    uint32_t chrome = VX_CHROME_NATIVE;
    int32_t width = 0;  // logical
    int32_t height = 0; // logical
    int32_t pixel_width = 0;
    int32_t pixel_height = 0;
    float dpi_scale = 1.0f;
    float resize_border = 0.0f; // 0 = platform default
    std::vector<vx_rect> drag_regions;
    bool maximized = false;
    bool minimized = false;
    bool focused = false;
    bool text_input_enabled = false; // UI thread
    vx_rect text_input_rect{0.0f, 0.0f, 0.0f, 0.0f};

    vx_event_fn event_callback = nullptr;
    void *event_userdata = nullptr;
    vx_hit_test_fn hit_test_callback = nullptr;
    void *hit_test_userdata = nullptr;

    // Guarded by EventLoop::mutex.
    std::deque<vx_event> queue; // input, focus, DPI and state events
    bool pending_resize = true;
    bool has_damage = false;
    vx_irect damage{0, 0, 0, 0};
    bool close_requested = false;
    bool closed = false;
    std::string composition; // IME preedit, UTF-8
    int32_t composition_cursor = -1;
    // Screen position (vx_window_get_screen_bounds), tracked on X11.
    bool has_screen_bounds = false;
    bool pending_move = false;
    vx_irect screen_client{0, 0, 0, 0};
    vx_irect screen_frame{0, 0, 0, 0};

    std::unique_ptr<vexel::window::NativeWindow> native;
};

namespace vexel::window {

// Process-wide loop state. Holds non-owning pointers to live windows; each
// window is owned by the caller between vx_window_create/vx_window_destroy.
struct EventLoop {
    std::mutex mutex;
    std::condition_variable wakeup; // headless backend only
    std::vector<vx_window *> windows;
    bool wake_requested = false;
    int dispatch_depth = 0; // UI thread only
    std::unique_ptr<Platform> platform;

    static EventLoop &instance();
};

// ---- helpers for backends (UI thread) ------------------------------------

vx_event make_event(vx_window *window, uint32_t type);
void post_event(vx_window *window, const vx_event &event);
// New physical size (and optionally scale). Updates logical size, queues a
// coalesced VX_EVENT_RESIZE and full damage.
void post_resize(vx_window *window, int32_t pixel_width, int32_t pixel_height);
void post_scale(vx_window *window, float scale, int32_t pixel_width, int32_t pixel_height);
void post_damage(vx_window *window, const vx_irect &physical);
void post_close_request(vx_window *window);
void post_window_state(vx_window *window, bool maximized, bool minimized);
// Where the window now is on screen (physical pixels; frame = client plus
// system decorations). Queues a coalesced VX_EVENT_MOVE when it changed.
// X11 only: it tracks the position from events.
void post_screen_bounds(vx_window *window, const vx_irect &client, const vx_irect &frame);
// screen_bounds_win32.cpp: read-only query of a Win32 window's position,
// computed on each call (false on other backends and platforms).
bool query_screen_bounds_win32(const vx_window &window, vx_irect &client, vx_irect &frame);
// clipboard_win32.cpp: CF_UNICODETEXT through OpenClipboard, apart from the
// window procedure (false on other platforms or when the clipboard is busy).
bool set_clipboard_win32(const std::string &utf8);
bool get_clipboard_win32(std::string &out_utf8);
void post_focus(vx_window *window, bool focused);
// Committed text: control characters are dropped and the rest is queued as
// VX_EVENT_TEXT_INPUT events of at most 15 bytes, split at code points.
void post_text(vx_window *window, const char *utf8, size_t length);
// New composition string (empty = ended); cursor is a byte offset or -1.
// Queues VX_EVENT_IME_COMPOSITION when it changed.
void post_composition(vx_window *window, const std::string &utf8, int32_t cursor);
// UTF-16 (Win32) to UTF-8; unpaired surrogates become U+FFFD.
std::string utf16_to_utf8(const char16_t *text, size_t length);
// Hit test in logical client coordinates (callback, else default).
uint32_t hit_test(vx_window *window, vx_point logical);
float effective_resize_border(const vx_window &window);
// Dispatch this window's pending resize/paint right now (Win32 modal
// size/move loop). No-op when already dispatching.
void dispatch_now();
bool is_registered_locked(const vx_window *window);
// True when a dispatch would deliver something (or a wake is pending).
// Requires EventLoop::mutex.
bool has_pending_locked();

int32_t to_logical(int32_t physical, float scale);
int32_t to_physical(int32_t logical, float scale);

std::string get_env(const char *name);

// Backend factories. Return nullptr when the backend is not compiled in or
// cannot connect (no display), so selection can fall through.
std::unique_ptr<Platform> create_headless_platform();
std::unique_ptr<Platform> create_win32_platform();
std::unique_ptr<Platform> create_x11_platform();
std::unique_ptr<Platform> create_wayland_platform();

// keymap.cpp
uint32_t key_from_evdev(uint32_t evdev_code);
uint32_t key_from_win32(uint32_t scancode, bool extended, uint32_t virtual_key);

} // namespace vexel::window
