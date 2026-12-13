// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-window Wayland backend.
//
// xdg-shell toplevels with client-side decorations: requested through
// xdg-decoration where the compositor offers it (KWin, sway, Hyprland,
// labwc, ...), assumed where it does not (GNOME, weston). A compositor that
// answers with server-side mode anyway is reported by
// vx_window_has_system_frame(). No desktop-specific code.
// Custom chrome works by hit testing pointer presses: caption presses start
// xdg_toplevel.move, edge presses start xdg_toplevel.resize, so the
// compositor performs moves, edge tiling and resizes itself. Right-click on
// a caption opens the compositor's window menu.
//
// Scale: wp_fractional_scale_v1 + wp_viewporter when available (125%, 150%
// ...), otherwise wl_surface.preferred_buffer_scale (wl_compositor v6), and
// on older compositors the largest integer wl_output scale of the outputs
// the surface is on (buffer scale). Surface coordinates are logical pixels,
// so hit testing never depends on the scale.
//
// Paint pacing: a wl_surface.frame callback is requested before each paint;
// further paints wait until the compositor shows the frame (or 250 ms), so
// hidden windows do no work and animations follow the display refresh.
//
// Idle: wait() uses wl_display_prepare_read + poll() on the display fd and
// an eventfd for wakeups.

#include "window_impl.hpp"

#if defined(VEXEL_HAVE_WAYLAND)

#include <wayland-client.h>

#include "cursor-shape-v1-client-protocol.h"
#include "fractional-scale-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace vexel::window {
namespace {

constexpr uint32_t kBtnLeft = 0x110;
constexpr uint32_t kBtnRight = 0x111;
constexpr uint32_t kBtnMiddle = 0x112;
constexpr int kDoubleClickMs = 400;
constexpr int32_t kMinLogicalWidth = 160;
constexpr int32_t kMinLogicalHeight = 100;
constexpr auto kFrameTimeout = std::chrono::milliseconds(250);

using Clock = std::chrono::steady_clock;

class WaylandPlatform;

struct Output {
    wl_output *output = nullptr;
    uint32_t name = 0;
    int32_t scale = 1;
};

uint32_t xdg_edge(uint32_t region) {
    switch (region) {
    case VX_HIT_TOP: return XDG_TOPLEVEL_RESIZE_EDGE_TOP;
    case VX_HIT_BOTTOM: return XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM;
    case VX_HIT_LEFT: return XDG_TOPLEVEL_RESIZE_EDGE_LEFT;
    case VX_HIT_RIGHT: return XDG_TOPLEVEL_RESIZE_EDGE_RIGHT;
    case VX_HIT_TOP_LEFT: return XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT;
    case VX_HIT_TOP_RIGHT: return XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT;
    case VX_HIT_BOTTOM_LEFT: return XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT;
    case VX_HIT_BOTTOM_RIGHT: return XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT;
    default: return XDG_TOPLEVEL_RESIZE_EDGE_NONE;
    }
}

uint32_t cursor_shape(uint32_t region) {
    switch (region) {
    case VX_HIT_TOP: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_N_RESIZE;
    case VX_HIT_BOTTOM: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_S_RESIZE;
    case VX_HIT_LEFT: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_W_RESIZE;
    case VX_HIT_RIGHT: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_E_RESIZE;
    case VX_HIT_TOP_LEFT: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NW_RESIZE;
    case VX_HIT_TOP_RIGHT: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NE_RESIZE;
    case VX_HIT_BOTTOM_LEFT: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SW_RESIZE;
    case VX_HIT_BOTTOM_RIGHT: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SE_RESIZE;
    default: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
    }
}

bool is_edge(uint32_t region) { return region >= VX_HIT_LEFT && region <= VX_HIT_BOTTOM_RIGHT; }

class WaylandWindow final : public NativeWindow {
  public:
    WaylandWindow(vx_window *w, WaylandPlatform &p) : window_(w), platform_(p) {}
    ~WaylandWindow() override;

    vx_result create(const vx_window_desc &desc);

    void set_title(const std::string &title) override { xdg_toplevel_set_title(toplevel_, title.c_str()); }
    void apply_chrome() override;
    void show() override {}
    void minimize() override { xdg_toplevel_set_minimized(toplevel_); }
    void maximize() override { xdg_toplevel_set_maximized(toplevel_); }
    void restore() override { xdg_toplevel_unset_maximized(toplevel_); }
    void describe_surface(vx_surface_desc &surface) const override;
    void before_paint() override;
    bool paint_throttled() const override {
        return frame_callback_ != nullptr && Clock::now() - frame_requested_ < kFrameTimeout;
    }
    bool frame_pending() const { return frame_callback_ != nullptr; }
    Clock::time_point frame_requested() const { return frame_requested_; }

    wl_surface *surface() const { return surface_; }
    vx_window *window() const { return window_; }

    // Listener entry points.
    void on_toplevel_configure(int32_t width, int32_t height, wl_array *states);
    void on_surface_configure(uint32_t serial);
    void on_close() { post_close_request(window_); }
    void on_frame_done() {
        if (frame_callback_ != nullptr) {
            wl_callback_destroy(frame_callback_);
            frame_callback_ = nullptr;
        }
    }
    void on_enter_output(wl_output *output);
    void on_leave_output(wl_output *output);
    void on_preferred_scale(uint32_t scale120);
    void on_preferred_buffer_scale(int32_t factor) {
        preferred_buffer_scale_ = std::max(1, factor);
        update_integer_scale();
    }
    void on_decoration_mode(uint32_t mode) {
        system_frame_ = mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE &&
                        (window_->flags & VX_WINDOW_BORDERLESS) != 0U;
    }
    bool has_system_frame() const override { return system_frame_; }
    void outputs_changed() { update_integer_scale(); }

    // Pointer handling (called by the platform).
    void pointer_motion(double x, double y, bool buttons_down);
    void pointer_button(uint32_t serial, uint32_t button, bool pressed);
    void pointer_leave();
    float logical_x = 0.0f;
    float logical_y = 0.0f;

  private:
    void apply_scale(float scale);
    void update_integer_scale();
    void start_move_or_resize(uint32_t region, uint32_t serial);

    vx_window *window_;
    WaylandPlatform &platform_;
    wl_surface *surface_ = nullptr;
    xdg_surface *xdg_surface_ = nullptr;
    xdg_toplevel *toplevel_ = nullptr;
    zxdg_toplevel_decoration_v1 *decoration_ = nullptr;
    wp_fractional_scale_v1 *fractional_ = nullptr;
    wp_viewport *viewport_ = nullptr;
    wl_callback *frame_callback_ = nullptr;
    Clock::time_point frame_requested_{};

    bool configured_ = false;
    int32_t pending_width_ = 0;
    int32_t pending_height_ = 0;
    bool pending_maximized_ = false;
    bool pending_activated_ = false;
    int32_t logical_width_ = 0;
    int32_t logical_height_ = 0;

    std::vector<wl_output *> entered_;
    uint32_t preferred_scale120_ = 0;
    int32_t preferred_buffer_scale_ = 0; // 0: compositor sent none
    bool system_frame_ = false;
    int32_t buffer_scale_ = 1;
    int32_t applied_buffer_scale_ = 1;
    int32_t viewport_w_ = 0;
    int32_t viewport_h_ = 0;
    int32_t opaque_w_ = 0;
    int32_t opaque_h_ = 0;

    uint32_t pressed_button_region_ = VX_HIT_CLIENT;
    Clock::time_point last_press_{};
    uint32_t last_press_button_ = 99;
    float last_press_x_ = 0.0f;
    float last_press_y_ = 0.0f;
};

class WaylandPlatform final : public Platform {
  public:
    ~WaylandPlatform() override;

    bool init();
    const char *name() const override { return "wayland"; }
    vx_result create_window(vx_window &window, const vx_window_desc &desc) override;
    void pump() override;
    void wait(uint32_t timeout_ms) override;
    void wake() override {
        const uint64_t one = 1;
        ssize_t n = write(wake_fd_, &one, sizeof(one));
        (void)n;
    }

    void forget(WaylandWindow *w) {
        windows_.erase(std::remove(windows_.begin(), windows_.end(), w), windows_.end());
        if (pointer_focus_ == w) {
            pointer_focus_ = nullptr;
        }
        if (keyboard_focus_ == w) {
            keyboard_focus_ = nullptr;
        }
    }
    WaylandWindow *find(wl_surface *surface) const {
        for (WaylandWindow *w : windows_) {
            if (w->surface() == surface) {
                return w;
            }
        }
        return nullptr;
    }
    void outputs_changed() {
        for (WaylandWindow *w : windows_) {
            w->outputs_changed();
        }
    }
    Output *find_output(wl_output *o) const {
        for (const auto &out : outputs_) {
            if (out->output == o) {
                return out.get();
            }
        }
        return nullptr;
    }
    void set_cursor(uint32_t shape) {
        if (cursor_device_ != nullptr && shape != cursor_shape_) {
            cursor_shape_ = shape;
            wp_cursor_shape_device_v1_set_shape(cursor_device_, pointer_enter_serial_, shape);
        }
    }

    // Registry / seat / input listener entry points.
    void on_global(wl_registry *registry, uint32_t name, const char *interface, uint32_t version);
    void on_global_remove(uint32_t name);
    void on_seat_capabilities(uint32_t caps);
    void on_pointer_enter(uint32_t serial, wl_surface *surface, wl_fixed_t x, wl_fixed_t y);
    void on_pointer_leave(wl_surface *surface);
    void on_pointer_motion(wl_fixed_t x, wl_fixed_t y);
    void on_pointer_button(uint32_t serial, uint32_t button, uint32_t state);
    void on_pointer_axis(uint32_t axis, wl_fixed_t value);
    void on_keyboard_enter(wl_surface *surface);
    void on_keyboard_leave(wl_surface *surface);
    void on_key(uint32_t key, uint32_t state);
    void on_modifiers(uint32_t depressed, uint32_t latched);

    wl_display *display = nullptr;
    wl_compositor *compositor = nullptr;
    xdg_wm_base *wm_base = nullptr;
    wl_seat *seat = nullptr;
    zxdg_decoration_manager_v1 *decoration_manager = nullptr;
    wp_fractional_scale_manager_v1 *fractional_manager = nullptr;
    wp_viewporter *viewporter = nullptr;
    wp_cursor_shape_manager_v1 *cursor_manager = nullptr;
    uint32_t modifiers = 0;

  private:
    void read_socket(int timeout_ms);

    wl_registry *registry_ = nullptr;
    wl_pointer *pointer_ = nullptr;
    wl_keyboard *keyboard_ = nullptr;
    wp_cursor_shape_device_v1 *cursor_device_ = nullptr;
    uint32_t pointer_enter_serial_ = 0;
    uint32_t cursor_shape_ = 0;
    uint32_t buttons_down_ = 0;
    int wake_fd_ = -1;
    std::vector<std::unique_ptr<Output>> outputs_;
    std::vector<WaylandWindow *> windows_;
    WaylandWindow *pointer_focus_ = nullptr;
    WaylandWindow *keyboard_focus_ = nullptr;
};

// ---- listeners --------------------------------------------------------------

void noop() {}

const xdg_wm_base_listener kWmBaseListener = {
    .ping = [](void *, xdg_wm_base *base, uint32_t serial) { xdg_wm_base_pong(base, serial); },
};

const xdg_surface_listener kXdgSurfaceListener = {
    .configure = [](void *data, xdg_surface *, uint32_t serial) {
        static_cast<WaylandWindow *>(data)->on_surface_configure(serial);
    },
};

const xdg_toplevel_listener kToplevelListener = {
    .configure = [](void *data, xdg_toplevel *, int32_t w, int32_t h, wl_array *states) {
        static_cast<WaylandWindow *>(data)->on_toplevel_configure(w, h, states);
    },
    .close = [](void *data, xdg_toplevel *) { static_cast<WaylandWindow *>(data)->on_close(); },
    .configure_bounds = [](void *, xdg_toplevel *, int32_t, int32_t) { noop(); },
    .wm_capabilities = [](void *, xdg_toplevel *, wl_array *) { noop(); },
};

const wl_callback_listener kFrameListener = {
    .done = [](void *data, wl_callback *, uint32_t) {
        static_cast<WaylandWindow *>(data)->on_frame_done();
    },
};

const wl_surface_listener kSurfaceListener = {
    .enter = [](void *data, wl_surface *, wl_output *o) {
        static_cast<WaylandWindow *>(data)->on_enter_output(o);
    },
    .leave = [](void *data, wl_surface *, wl_output *o) {
        static_cast<WaylandWindow *>(data)->on_leave_output(o);
    },
#ifdef WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION
    .preferred_buffer_scale = [](void *data, wl_surface *, int32_t factor) {
        static_cast<WaylandWindow *>(data)->on_preferred_buffer_scale(factor);
    },
    .preferred_buffer_transform = [](void *, wl_surface *, uint32_t) { noop(); },
#endif
};

const zxdg_toplevel_decoration_v1_listener kDecorationListener = {
    .configure = [](void *data, zxdg_toplevel_decoration_v1 *, uint32_t mode) {
        static_cast<WaylandWindow *>(data)->on_decoration_mode(mode);
    },
};

const wp_fractional_scale_v1_listener kFractionalListener = {
    .preferred_scale = [](void *data, wp_fractional_scale_v1 *, uint32_t scale) {
        static_cast<WaylandWindow *>(data)->on_preferred_scale(scale);
    },
};

const wl_output_listener kOutputListener = {
    .geometry = [](void *, wl_output *, int32_t, int32_t, int32_t, int32_t, int32_t, const char *,
                   const char *, int32_t) { noop(); },
    .mode = [](void *, wl_output *, uint32_t, int32_t, int32_t, int32_t) { noop(); },
    .done = [](void *data, wl_output *) { static_cast<WaylandPlatform *>(data)->outputs_changed(); },
    .scale = [](void *data, wl_output *o, int32_t factor) {
        if (Output *out = static_cast<WaylandPlatform *>(data)->find_output(o)) {
            out->scale = std::max(1, factor);
        }
    },
#ifdef WL_OUTPUT_NAME_SINCE_VERSION
    .name = [](void *, wl_output *, const char *) { noop(); },
    .description = [](void *, wl_output *, const char *) { noop(); },
#endif
};

const wl_pointer_listener kPointerListener = {
    .enter = [](void *data, wl_pointer *, uint32_t serial, wl_surface *s, wl_fixed_t x,
                wl_fixed_t y) { static_cast<WaylandPlatform *>(data)->on_pointer_enter(serial, s, x, y); },
    .leave = [](void *data, wl_pointer *, uint32_t, wl_surface *s) {
        static_cast<WaylandPlatform *>(data)->on_pointer_leave(s);
    },
    .motion = [](void *data, wl_pointer *, uint32_t, wl_fixed_t x, wl_fixed_t y) {
        static_cast<WaylandPlatform *>(data)->on_pointer_motion(x, y);
    },
    .button = [](void *data, wl_pointer *, uint32_t serial, uint32_t, uint32_t button,
                 uint32_t state) {
        static_cast<WaylandPlatform *>(data)->on_pointer_button(serial, button, state);
    },
    .axis = [](void *data, wl_pointer *, uint32_t, uint32_t axis, wl_fixed_t value) {
        static_cast<WaylandPlatform *>(data)->on_pointer_axis(axis, value);
    },
    .frame = [](void *, wl_pointer *) { noop(); },
    .axis_source = [](void *, wl_pointer *, uint32_t) { noop(); },
    .axis_stop = [](void *, wl_pointer *, uint32_t, uint32_t) { noop(); },
    .axis_discrete = [](void *, wl_pointer *, uint32_t, int32_t) { noop(); },
#ifdef WL_POINTER_AXIS_VALUE120_SINCE_VERSION
    .axis_value120 = [](void *, wl_pointer *, uint32_t, int32_t) { noop(); },
#endif
#ifdef WL_POINTER_AXIS_RELATIVE_DIRECTION_SINCE_VERSION
    .axis_relative_direction = [](void *, wl_pointer *, uint32_t, uint32_t) { noop(); },
#endif
};

const wl_keyboard_listener kKeyboardListener = {
    .keymap = [](void *, wl_keyboard *, uint32_t, int32_t fd, uint32_t) {
        close(fd); // physical keycodes only until the Phase 2 IME bridge
    },
    .enter = [](void *data, wl_keyboard *, uint32_t, wl_surface *s, wl_array *) {
        static_cast<WaylandPlatform *>(data)->on_keyboard_enter(s);
    },
    .leave = [](void *data, wl_keyboard *, uint32_t, wl_surface *s) {
        static_cast<WaylandPlatform *>(data)->on_keyboard_leave(s);
    },
    .key = [](void *data, wl_keyboard *, uint32_t, uint32_t, uint32_t key, uint32_t state) {
        static_cast<WaylandPlatform *>(data)->on_key(key, state);
    },
    .modifiers = [](void *data, wl_keyboard *, uint32_t, uint32_t depressed, uint32_t latched,
                    uint32_t, uint32_t) {
        static_cast<WaylandPlatform *>(data)->on_modifiers(depressed, latched);
    },
    .repeat_info = [](void *, wl_keyboard *, int32_t, int32_t) { noop(); },
};

const wl_seat_listener kSeatListener = {
    .capabilities = [](void *data, wl_seat *, uint32_t caps) {
        static_cast<WaylandPlatform *>(data)->on_seat_capabilities(caps);
    },
    .name = [](void *, wl_seat *, const char *) { noop(); },
};

const wl_registry_listener kRegistryListener = {
    .global = [](void *data, wl_registry *r, uint32_t name, const char *iface, uint32_t version) {
        static_cast<WaylandPlatform *>(data)->on_global(r, name, iface, version);
    },
    .global_remove = [](void *data, wl_registry *, uint32_t name) {
        static_cast<WaylandPlatform *>(data)->on_global_remove(name);
    },
};

// ---- WaylandWindow ----------------------------------------------------------

WaylandWindow::~WaylandWindow() {
    platform_.forget(this);
    if (frame_callback_ != nullptr) {
        wl_callback_destroy(frame_callback_);
    }
    if (viewport_ != nullptr) {
        wp_viewport_destroy(viewport_);
    }
    if (fractional_ != nullptr) {
        wp_fractional_scale_v1_destroy(fractional_);
    }
    if (decoration_ != nullptr) {
        zxdg_toplevel_decoration_v1_destroy(decoration_);
    }
    if (toplevel_ != nullptr) {
        xdg_toplevel_destroy(toplevel_);
    }
    if (xdg_surface_ != nullptr) {
        xdg_surface_destroy(xdg_surface_);
    }
    if (surface_ != nullptr) {
        wl_surface_destroy(surface_);
    }
    wl_display_flush(platform_.display);
}

vx_result WaylandWindow::create(const vx_window_desc &desc) {
    logical_width_ = desc.width;
    logical_height_ = desc.height;
    window_->dpi_scale = 1.0f;
    window_->pixel_width = desc.width;
    window_->pixel_height = desc.height;

    surface_ = wl_compositor_create_surface(platform_.compositor);
    if (surface_ == nullptr) {
        return VX_ERROR_PLATFORM;
    }
    wl_surface_add_listener(surface_, &kSurfaceListener, this);
    xdg_surface_ = xdg_wm_base_get_xdg_surface(platform_.wm_base, surface_);
    xdg_surface_add_listener(xdg_surface_, &kXdgSurfaceListener, this);
    toplevel_ = xdg_surface_get_toplevel(xdg_surface_);
    xdg_toplevel_add_listener(toplevel_, &kToplevelListener, this);
    xdg_toplevel_set_title(toplevel_, window_->title.c_str());
    xdg_toplevel_set_app_id(toplevel_, "dev.vexelui.app");
    if ((window_->flags & VX_WINDOW_RESIZABLE) != 0U) {
        xdg_toplevel_set_min_size(toplevel_, kMinLogicalWidth, kMinLogicalHeight);
    } else {
        xdg_toplevel_set_min_size(toplevel_, desc.width, desc.height);
        xdg_toplevel_set_max_size(toplevel_, desc.width, desc.height);
    }
    if (platform_.decoration_manager != nullptr) {
        decoration_ =
            zxdg_decoration_manager_v1_get_toplevel_decoration(platform_.decoration_manager, toplevel_);
        zxdg_toplevel_decoration_v1_add_listener(decoration_, &kDecorationListener, this);
    }
    apply_chrome();
    if (platform_.fractional_manager != nullptr && platform_.viewporter != nullptr) {
        fractional_ = wp_fractional_scale_manager_v1_get_fractional_scale(platform_.fractional_manager,
                                                                          surface_);
        wp_fractional_scale_v1_add_listener(fractional_, &kFractionalListener, this);
        viewport_ = wp_viewporter_get_viewport(platform_.viewporter, surface_);
    }
    wl_surface_commit(surface_);
    // The first buffer may only be attached after the initial configure.
    for (int i = 0; i < 16 && !configured_; ++i) {
        if (wl_display_roundtrip(platform_.display) < 0) {
            return VX_ERROR_PLATFORM;
        }
    }
    return configured_ ? VX_OK : VX_ERROR_PLATFORM;
}

void WaylandWindow::apply_chrome() {
    if (decoration_ != nullptr) {
        const bool borderless = (window_->flags & VX_WINDOW_BORDERLESS) != 0U;
        zxdg_toplevel_decoration_v1_set_mode(decoration_,
                                             borderless ? ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE
                                                        : ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }
}

void WaylandWindow::describe_surface(vx_surface_desc &surface) const {
    surface.kind = VX_SURFACE_WAYLAND;
    surface.native_display = platform_.display;
    surface.native_window = surface_;
}

void WaylandWindow::on_toplevel_configure(int32_t width, int32_t height, wl_array *states) {
    pending_width_ = width;
    pending_height_ = height;
    pending_maximized_ = false;
    pending_activated_ = false;
    const auto *begin = static_cast<const uint32_t *>(states->data);
    const size_t count = states->size / sizeof(uint32_t);
    for (size_t i = 0; i < count; ++i) {
        if (begin[i] == XDG_TOPLEVEL_STATE_MAXIMIZED) {
            pending_maximized_ = true;
        } else if (begin[i] == XDG_TOPLEVEL_STATE_ACTIVATED) {
            pending_activated_ = true;
        }
    }
}

void WaylandWindow::on_surface_configure(uint32_t serial) {
    xdg_surface_ack_configure(xdg_surface_, serial);
    configured_ = true;
    if (pending_width_ > 0 && pending_height_ > 0) {
        logical_width_ = pending_width_;
        logical_height_ = pending_height_;
    }
    post_window_state(window_, pending_maximized_, false);
    post_focus(window_, pending_activated_);
    const float scale = window_->dpi_scale;
    post_resize(window_, to_physical(logical_width_, scale), to_physical(logical_height_, scale));
}

void WaylandWindow::apply_scale(float scale) {
    if (std::fabs(scale - window_->dpi_scale) < 1e-4f) {
        return;
    }
    post_scale(window_, scale, to_physical(logical_width_, scale), to_physical(logical_height_, scale));
}

void WaylandWindow::on_preferred_scale(uint32_t scale120) {
    preferred_scale120_ = scale120;
    apply_scale(static_cast<float>(scale120) / 120.0f);
}

void WaylandWindow::update_integer_scale() {
    if (fractional_ != nullptr) {
        return; // fractional scale is authoritative
    }
    int32_t scale = 1;
    if (preferred_buffer_scale_ > 0) {
        scale = preferred_buffer_scale_; // the compositor's choice (v6)
    } else {
        for (wl_output *o : entered_) {
            if (const Output *out = platform_.find_output(o)) {
                scale = std::max(scale, out->scale);
            }
        }
    }
    buffer_scale_ = scale;
    apply_scale(static_cast<float>(scale));
}

void WaylandWindow::on_enter_output(wl_output *output) {
    entered_.push_back(output);
    update_integer_scale();
}

void WaylandWindow::on_leave_output(wl_output *output) {
    entered_.erase(std::remove(entered_.begin(), entered_.end(), output), entered_.end());
    update_integer_scale();
}

void WaylandWindow::before_paint() {
    // Double-buffered surface state; applied by the canvas' commit together
    // with the buffer rendered for this paint.
    if (viewport_ != nullptr) {
        if (viewport_w_ != logical_width_ || viewport_h_ != logical_height_) {
            viewport_w_ = logical_width_;
            viewport_h_ = logical_height_;
            wp_viewport_set_destination(viewport_, logical_width_, logical_height_);
        }
    } else if (applied_buffer_scale_ != buffer_scale_) {
        applied_buffer_scale_ = buffer_scale_;
        wl_surface_set_buffer_scale(surface_, buffer_scale_);
    }
    const bool opaque = (window_->flags & (VX_WINDOW_TRANSPARENT | VX_WINDOW_ROUNDED)) == 0U;
    if (opaque && (opaque_w_ != logical_width_ || opaque_h_ != logical_height_)) {
        opaque_w_ = logical_width_;
        opaque_h_ = logical_height_;
        wl_region *region = wl_compositor_create_region(platform_.compositor);
        wl_region_add(region, 0, 0, logical_width_, logical_height_);
        wl_surface_set_opaque_region(surface_, region);
        wl_region_destroy(region);
    }
    if (frame_callback_ == nullptr) {
        frame_callback_ = wl_surface_frame(surface_);
        wl_callback_add_listener(frame_callback_, &kFrameListener, this);
    }
    frame_requested_ = Clock::now();
}

void WaylandWindow::start_move_or_resize(uint32_t region, uint32_t serial) {
    if (platform_.seat == nullptr) {
        return;
    }
    if (region == VX_HIT_CAPTION) {
        xdg_toplevel_move(toplevel_, platform_.seat, serial);
    } else {
        xdg_toplevel_resize(toplevel_, platform_.seat, serial, xdg_edge(region));
    }
}

void WaylandWindow::pointer_motion(double x, double y, bool buttons_down) {
    logical_x = static_cast<float>(x);
    logical_y = static_cast<float>(y);
    const vx_point p{logical_x, logical_y};
    if (!buttons_down) {
        platform_.set_cursor(cursor_shape(hit_test(window_, p)));
    }
    vx_event ev = make_event(window_, VX_EVENT_MOUSE_MOVE);
    ev.data.mouse.position = p;
    ev.data.mouse.modifiers = platform_.modifiers;
    post_event(window_, ev);
}

void WaylandWindow::pointer_leave() { post_event(window_, make_event(window_, VX_EVENT_MOUSE_LEAVE)); }

void WaylandWindow::pointer_button(uint32_t serial, uint32_t code, bool pressed) {
    uint32_t button = VX_MOUSE_LEFT;
    if (code == kBtnRight) {
        button = VX_MOUSE_RIGHT;
    } else if (code == kBtnMiddle) {
        button = VX_MOUSE_MIDDLE;
    } else if (code != kBtnLeft) {
        return; // side buttons are not part of the Phase 1 event model
    }
    const vx_point p{logical_x, logical_y};
    const uint32_t region = hit_test(window_, p);
    uint32_t clicks = 0;
    if (pressed) {
        const auto t = Clock::now();
        const bool dbl = button == last_press_button_ &&
                         t - last_press_ < std::chrono::milliseconds(kDoubleClickMs) &&
                         std::fabs(p.x - last_press_x_) <= 4.0f && std::fabs(p.y - last_press_y_) <= 4.0f;
        clicks = dbl ? 2U : 1U;
        last_press_ = dbl ? Clock::time_point{} : t;
        last_press_button_ = button;
        last_press_x_ = p.x;
        last_press_y_ = p.y;
        if (region == VX_HIT_CAPTION) {
            if (button == VX_MOUSE_LEFT) {
                if (dbl && (window_->flags & VX_WINDOW_RESIZABLE) != 0U) {
                    window_->maximized ? restore() : maximize();
                } else {
                    start_move_or_resize(region, serial);
                }
            } else if (button == VX_MOUSE_RIGHT && platform_.seat != nullptr) {
                xdg_toplevel_show_window_menu(toplevel_, platform_.seat, serial,
                                              static_cast<int32_t>(p.x), static_cast<int32_t>(p.y));
            }
            return; // non-client press
        }
        if (is_edge(region) && button == VX_MOUSE_LEFT) {
            start_move_or_resize(region, serial);
            return;
        }
        if (region >= VX_HIT_MINIMIZE && button == VX_MOUSE_LEFT) {
            pressed_button_region_ = region;
        }
    } else if (button == VX_MOUSE_LEFT) {
        const uint32_t pressed_region = pressed_button_region_;
        pressed_button_region_ = VX_HIT_CLIENT;
        if (pressed_region >= VX_HIT_MINIMIZE && pressed_region == region) {
            if (region == VX_HIT_MINIMIZE) {
                minimize();
            } else if (region == VX_HIT_MAXIMIZE) {
                window_->maximized ? restore() : maximize();
            } else {
                post_close_request(window_);
            }
        }
    }
    vx_event ev = make_event(window_, VX_EVENT_MOUSE_BUTTON);
    ev.data.mouse.position = p;
    ev.data.mouse.button = button;
    ev.data.mouse.pressed = pressed;
    ev.data.mouse.clicks = clicks;
    ev.data.mouse.modifiers = platform_.modifiers;
    post_event(window_, ev);
}

// ---- WaylandPlatform --------------------------------------------------------

WaylandPlatform::~WaylandPlatform() {
    if (cursor_device_ != nullptr) {
        wp_cursor_shape_device_v1_destroy(cursor_device_);
    }
    if (pointer_ != nullptr) {
        wl_pointer_destroy(pointer_);
    }
    if (keyboard_ != nullptr) {
        wl_keyboard_destroy(keyboard_);
    }
    for (const auto &out : outputs_) {
        wl_output_destroy(out->output);
    }
    if (cursor_manager != nullptr) {
        wp_cursor_shape_manager_v1_destroy(cursor_manager);
    }
    if (viewporter != nullptr) {
        wp_viewporter_destroy(viewporter);
    }
    if (fractional_manager != nullptr) {
        wp_fractional_scale_manager_v1_destroy(fractional_manager);
    }
    if (decoration_manager != nullptr) {
        zxdg_decoration_manager_v1_destroy(decoration_manager);
    }
    if (seat != nullptr) {
        wl_seat_destroy(seat);
    }
    if (wm_base != nullptr) {
        xdg_wm_base_destroy(wm_base);
    }
    if (compositor != nullptr) {
        wl_compositor_destroy(compositor);
    }
    if (registry_ != nullptr) {
        wl_registry_destroy(registry_);
    }
    if (display != nullptr) {
        wl_display_disconnect(display);
    }
    if (wake_fd_ >= 0) {
        close(wake_fd_);
    }
}

bool WaylandPlatform::init() {
    display = wl_display_connect(nullptr);
    if (display == nullptr) {
        return false;
    }
    wake_fd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (wake_fd_ < 0) {
        return false;
    }
    registry_ = wl_display_get_registry(display);
    wl_registry_add_listener(registry_, &kRegistryListener, this);
    if (wl_display_roundtrip(display) < 0 || wl_display_roundtrip(display) < 0) {
        return false;
    }
    // xdg-shell is the minimum; everything else degrades gracefully.
    return compositor != nullptr && wm_base != nullptr;
}

void WaylandPlatform::on_global(wl_registry *registry, uint32_t name, const char *interface,
                                uint32_t version) {
    auto bind = [&](const wl_interface *iface, uint32_t max_version) {
        return wl_registry_bind(registry, name, iface, std::min(version, max_version));
    };
    if (std::strcmp(interface, wl_compositor_interface.name) == 0) {
#ifdef WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION
        compositor = static_cast<wl_compositor *>(bind(&wl_compositor_interface, 6));
#else
        compositor = static_cast<wl_compositor *>(bind(&wl_compositor_interface, 4));
#endif
    } else if (std::strcmp(interface, xdg_wm_base_interface.name) == 0) {
        wm_base = static_cast<xdg_wm_base *>(bind(&xdg_wm_base_interface, 2));
        xdg_wm_base_add_listener(wm_base, &kWmBaseListener, this);
    } else if (std::strcmp(interface, wl_seat_interface.name) == 0 && seat == nullptr) {
        seat = static_cast<wl_seat *>(bind(&wl_seat_interface, 5));
        wl_seat_add_listener(seat, &kSeatListener, this);
    } else if (std::strcmp(interface, wl_output_interface.name) == 0) {
        auto out = std::make_unique<Output>();
        out->name = name;
        out->output = static_cast<wl_output *>(bind(&wl_output_interface, 2));
        wl_output_add_listener(out->output, &kOutputListener, this);
        outputs_.push_back(std::move(out));
    } else if (std::strcmp(interface, zxdg_decoration_manager_v1_interface.name) == 0) {
        decoration_manager = static_cast<zxdg_decoration_manager_v1 *>(
            bind(&zxdg_decoration_manager_v1_interface, 1));
    } else if (std::strcmp(interface, wp_fractional_scale_manager_v1_interface.name) == 0) {
        fractional_manager = static_cast<wp_fractional_scale_manager_v1 *>(
            bind(&wp_fractional_scale_manager_v1_interface, 1));
    } else if (std::strcmp(interface, wp_viewporter_interface.name) == 0) {
        viewporter = static_cast<wp_viewporter *>(bind(&wp_viewporter_interface, 1));
    } else if (std::strcmp(interface, wp_cursor_shape_manager_v1_interface.name) == 0) {
        cursor_manager = static_cast<wp_cursor_shape_manager_v1 *>(
            bind(&wp_cursor_shape_manager_v1_interface, 1));
    }
}

void WaylandPlatform::on_global_remove(uint32_t name) {
    auto it = std::find_if(outputs_.begin(), outputs_.end(),
                           [name](const std::unique_ptr<Output> &o) { return o->name == name; });
    if (it == outputs_.end()) {
        return;
    }
    wl_output *gone = (*it)->output;
    for (WaylandWindow *w : windows_) {
        w->on_leave_output(gone);
    }
    wl_output_destroy(gone);
    outputs_.erase(it);
}

void WaylandPlatform::on_seat_capabilities(uint32_t caps) {
    const bool has_pointer = (caps & WL_SEAT_CAPABILITY_POINTER) != 0U;
    const bool has_keyboard = (caps & WL_SEAT_CAPABILITY_KEYBOARD) != 0U;
    if (has_pointer && pointer_ == nullptr) {
        pointer_ = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(pointer_, &kPointerListener, this);
        if (cursor_manager != nullptr) {
            cursor_device_ = wp_cursor_shape_manager_v1_get_pointer(cursor_manager, pointer_);
        }
    } else if (!has_pointer && pointer_ != nullptr) {
        if (cursor_device_ != nullptr) {
            wp_cursor_shape_device_v1_destroy(cursor_device_);
            cursor_device_ = nullptr;
        }
        wl_pointer_destroy(pointer_);
        pointer_ = nullptr;
    }
    if (has_keyboard && keyboard_ == nullptr) {
        keyboard_ = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(keyboard_, &kKeyboardListener, this);
    } else if (!has_keyboard && keyboard_ != nullptr) {
        wl_keyboard_destroy(keyboard_);
        keyboard_ = nullptr;
    }
}

void WaylandPlatform::on_pointer_enter(uint32_t serial, wl_surface *surface, wl_fixed_t x,
                                       wl_fixed_t y) {
    pointer_enter_serial_ = serial;
    cursor_shape_ = 0; // force the shape to be set for this enter serial
    pointer_focus_ = find(surface);
    if (pointer_focus_ != nullptr) {
        pointer_focus_->pointer_motion(wl_fixed_to_double(x), wl_fixed_to_double(y), false);
    }
}

void WaylandPlatform::on_pointer_leave(wl_surface *surface) {
    if (WaylandWindow *w = find(surface)) {
        w->pointer_leave();
    }
    pointer_focus_ = nullptr;
    buttons_down_ = 0;
}

void WaylandPlatform::on_pointer_motion(wl_fixed_t x, wl_fixed_t y) {
    if (pointer_focus_ != nullptr) {
        pointer_focus_->pointer_motion(wl_fixed_to_double(x), wl_fixed_to_double(y), buttons_down_ != 0);
    }
}

void WaylandPlatform::on_pointer_button(uint32_t serial, uint32_t button, uint32_t state) {
    const bool pressed = state == WL_POINTER_BUTTON_STATE_PRESSED;
    if (pressed) {
        ++buttons_down_;
    } else if (buttons_down_ > 0) {
        --buttons_down_;
    }
    if (pointer_focus_ != nullptr) {
        pointer_focus_->pointer_button(serial, button, pressed);
    }
}

void WaylandPlatform::on_pointer_axis(uint32_t axis, wl_fixed_t value) {
    if (pointer_focus_ == nullptr) {
        return;
    }
    // ~10 surface units per wheel notch on common compositors.
    const float notches = static_cast<float>(wl_fixed_to_double(value)) / 10.0f;
    vx_event ev = make_event(pointer_focus_->window(), VX_EVENT_MOUSE_WHEEL);
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
        ev.data.wheel.delta_y = -notches;
    } else {
        ev.data.wheel.delta_x = notches;
    }
    ev.data.wheel.modifiers = modifiers;
    post_event(pointer_focus_->window(), ev);
}

void WaylandPlatform::on_keyboard_enter(wl_surface *surface) { keyboard_focus_ = find(surface); }

void WaylandPlatform::on_keyboard_leave(wl_surface *) { keyboard_focus_ = nullptr; }

void WaylandPlatform::on_key(uint32_t key, uint32_t state) {
    if (keyboard_focus_ == nullptr) {
        return;
    }
    vx_event ev = make_event(keyboard_focus_->window(), VX_EVENT_KEY);
    ev.data.key.keycode = key_from_evdev(key);
    ev.data.key.scancode = key;
    ev.data.key.pressed = state == WL_KEYBOARD_KEY_STATE_PRESSED;
    ev.data.key.modifiers = modifiers;
    post_event(keyboard_focus_->window(), ev);
}

void WaylandPlatform::on_modifiers(uint32_t depressed, uint32_t latched) {
    // Standard xkb modifier indices (Shift, Lock, Control, Mod1, ..., Mod4).
    const uint32_t mask = depressed | latched;
    modifiers = 0;
    if ((mask & (1U << 0U)) != 0U) {
        modifiers |= VX_MOD_SHIFT;
    }
    if ((mask & (1U << 2U)) != 0U) {
        modifiers |= VX_MOD_CTRL;
    }
    if ((mask & (1U << 3U)) != 0U) {
        modifiers |= VX_MOD_ALT;
    }
    if ((mask & (1U << 6U)) != 0U) {
        modifiers |= VX_MOD_SUPER;
    }
}

vx_result WaylandPlatform::create_window(vx_window &window, const vx_window_desc &desc) {
    auto native = std::make_unique<WaylandWindow>(&window, *this);
    WaylandWindow *raw = native.get();
    try {
        windows_.push_back(raw);
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    window.native = std::move(native);
    const vx_result r = raw->create(desc);
    if (r != VX_OK) {
        window.native.reset(); // also forgets it
    }
    return r;
}

void WaylandPlatform::read_socket(int timeout_ms) {
    while (wl_display_prepare_read(display) != 0) {
        wl_display_dispatch_pending(display);
    }
    wl_display_flush(display);
    bool pending = false;
    {
        std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
        pending = has_pending_locked();
    }
    pollfd fds[2] = {{wl_display_get_fd(display), POLLIN, 0}, {wake_fd_, POLLIN, 0}};
    int r = 0;
    do {
        r = poll(fds, 2, pending ? 0 : timeout_ms);
    } while (r < 0 && errno == EINTR);
    if (r > 0 && (fds[0].revents & POLLIN) != 0) {
        wl_display_read_events(display);
    } else {
        wl_display_cancel_read(display);
    }
    if ((fds[1].revents & POLLIN) != 0) {
        uint64_t value = 0;
        ssize_t n = read(wake_fd_, &value, sizeof(value));
        (void)n;
    }
}

void WaylandPlatform::pump() {
    read_socket(0);
    wl_display_dispatch_pending(display);
    wl_display_flush(display);
}

void WaylandPlatform::wait(uint32_t timeout_ms) {
    int timeout = timeout_ms == VX_WAIT_FOREVER
                      ? -1
                      : static_cast<int>(std::min<uint32_t>(timeout_ms, 0x7FFFFFFFU));
    // Damage held back by a frame callback must not wait forever if the
    // compositor never sends it (e.g. the app skipped a commit).
    {
        std::lock_guard<std::mutex> lock(EventLoop::instance().mutex);
        for (WaylandWindow *w : windows_) {
            if (w->window()->has_damage && w->frame_pending()) {
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      w->frame_requested() + kFrameTimeout - Clock::now())
                                      .count();
                const int ms = static_cast<int>(std::max<int64_t>(0, left)) + 1;
                timeout = timeout < 0 ? ms : std::min(timeout, ms);
            }
        }
    }
    read_socket(timeout);
}

} // namespace

std::unique_ptr<Platform> create_wayland_platform() {
    auto platform = std::make_unique<WaylandPlatform>();
    if (!platform->init()) {
        return nullptr;
    }
    return platform;
}

} // namespace vexel::window

#else // !VEXEL_HAVE_WAYLAND

namespace vexel::window {
std::unique_ptr<Platform> create_wayland_platform() { return nullptr; }
} // namespace vexel::window

#endif
