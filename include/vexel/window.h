/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The VexelUI Authors
 *
 * vexel/window.h -- Layer 1 windowing and event loop (vexel-window).
 *
 * Library mode: the caller owns the loop.
 *
 *     while (vx_wait_events(VX_WAIT_FOREVER)) { ... }
 *
 * PHASE 0 PLACEHOLDER: Phase 0 ships a headless backend only (no OS window). Win32 (DWM chrome, WM_NCHITTEST,
 * WM_DPICHANGED) and Wayland/X11 backends arrive in Phase 1 behind this same
 * interface.
 */
#ifndef VEXEL_WINDOW_H
#define VEXEL_WINDOW_H

#include "vexel/base.h"

#if defined(VX_STATIC)
#  define VX_WINDOW_API
#elif defined(VX_BUILDING_WINDOW)
#  define VX_WINDOW_API VX_DLL_EXPORT
#else
#  define VX_WINDOW_API VX_DLL_IMPORT
#endif

/* Opaque window handle. */
typedef struct vx_window vx_window;

/* Pass to vx_wait_events() to block until an event arrives. */
#define VX_WAIT_FOREVER UINT32_MAX

/* Bit flags for vx_window_desc.flags. */
enum vx_window_flags {
    VX_WINDOW_BORDERLESS = 1U << 0,  /* No OS title bar; custom chrome. */
    VX_WINDOW_RESIZABLE = 1U << 1,
    VX_WINDOW_HIDDEN = 1U << 2,      /* Create without showing. */
    VX_WINDOW_TRANSPARENT = 1U << 3, /* Per-pixel alpha / backdrop blur. */
    VX_WINDOW_ROUNDED = 1U << 4,     /* Rounded corners where supported. */
    VX_WINDOW_SHADOW = 1U << 5       /* Compositor drop shadow. */
};

/* Window chrome presets (title bar, caption buttons, theme tokens). */
enum vx_chrome_preset {
    VX_CHROME_NATIVE = 0, /* OS decorations. */
    VX_CHROME_NONE = 1,   /* Borderless, caller draws everything. */
    VX_CHROME_MACOS = 2,  /* Traffic lights, top-left. */
    VX_CHROME_WIN11 = 3,  /* Caption buttons, top-right, Mica-style. */
    VX_CHROME_LINUX = 4   /* GNOME/KDE-style header bar. */
};

typedef struct vx_window_desc {
    uint32_t struct_size; /* sizeof(vx_window_desc) */
    const char *title;    /* UTF-8, may be NULL */
    int32_t width;        /* logical pixels, > 0 */
    int32_t height;       /* logical pixels, > 0 */
    uint32_t flags;       /* enum vx_window_flags */
    uint32_t chrome;      /* enum vx_chrome_preset */
} vx_window_desc;

/* Results of hit testing used to implement custom chrome (WM_NCHITTEST). */
enum vx_hit_region {
    VX_HIT_CLIENT = 0,
    VX_HIT_CAPTION = 1, /* Drag region; double-click maximizes. */
    VX_HIT_LEFT = 2,
    VX_HIT_RIGHT = 3,
    VX_HIT_TOP = 4,
    VX_HIT_BOTTOM = 5,
    VX_HIT_TOP_LEFT = 6,
    VX_HIT_TOP_RIGHT = 7,
    VX_HIT_BOTTOM_LEFT = 8,
    VX_HIT_BOTTOM_RIGHT = 9,
    VX_HIT_MINIMIZE = 10,
    VX_HIT_MAXIMIZE = 11, /* Enables Windows 11 snap layouts flyout. */
    VX_HIT_CLOSE = 12
};

enum vx_event_type {
    VX_EVENT_NONE = 0,
    VX_EVENT_CLOSE_REQUESTED = 1,
    VX_EVENT_RESIZE = 2,
    VX_EVENT_PAINT = 3,
    VX_EVENT_DPI_CHANGED = 4,
    VX_EVENT_FOCUS = 5,
    VX_EVENT_MOUSE_MOVE = 6,
    VX_EVENT_MOUSE_BUTTON = 7,
    VX_EVENT_MOUSE_WHEEL = 8,
    VX_EVENT_KEY = 9,
    VX_EVENT_TEXT_INPUT = 10
};

enum vx_modifier_flags {
    VX_MOD_SHIFT = 1U << 0,
    VX_MOD_CTRL = 1U << 1,
    VX_MOD_ALT = 1U << 2,
    VX_MOD_SUPER = 1U << 3
};

typedef struct vx_event_resize {
    int32_t width;  /* logical */
    int32_t height; /* logical */
} vx_event_resize;

typedef struct vx_event_paint {
    vx_irect damage; /* physical pixels; union of invalidated rects */
} vx_event_paint;

typedef struct vx_event_dpi {
    float scale; /* new physical / logical ratio */
} vx_event_dpi;

typedef struct vx_event_focus {
    bool focused;
} vx_event_focus;

typedef struct vx_event_mouse {
    vx_point position; /* logical, client-relative */
    uint32_t button;   /* 0 = left, 1 = right, 2 = middle */
    bool pressed;
    uint32_t modifiers; /* enum vx_modifier_flags */
} vx_event_mouse;

typedef struct vx_event_wheel {
    float delta_x;
    float delta_y;
    uint32_t modifiers;
} vx_event_wheel;

typedef struct vx_event_key {
    uint32_t keycode;  /* platform-independent key code (Phase 1) */
    uint32_t scancode; /* raw platform scancode */
    bool pressed;
    bool repeat;
    uint32_t modifiers;
} vx_event_key;

typedef struct vx_event_text {
    char utf8[16]; /* NUL-terminated committed text fragment */
} vx_event_text;

typedef struct vx_event {
    uint32_t struct_size; /* sizeof(vx_event) */
    uint32_t type;        /* enum vx_event_type */
    vx_window *window;
    union {
        vx_event_resize resize;
        vx_event_paint paint;
        vx_event_dpi dpi;
        vx_event_focus focus;
        vx_event_mouse mouse;
        vx_event_wheel wheel;
        vx_event_key key;
        vx_event_text text;
    } data;
} vx_event;

/* Event handler. Return value is reserved; return true if handled. */
typedef bool (*vx_event_fn)(const vx_event *event, void *userdata);

/* Custom chrome hit test, called with a logical client-space point. */
typedef uint32_t (*vx_hit_test_fn)(vx_window *window, vx_point point,
                                   void *userdata);

VX_EXTERN_C_BEGIN

/* Window lifecycle ------------------------------------------------------- */

VX_WINDOW_API vx_result vx_window_create(const vx_window_desc *desc,
                                         vx_window **out_window);
VX_WINDOW_API void vx_window_destroy(vx_window *window);

VX_WINDOW_API vx_result vx_window_set_event_callback(vx_window *window,
                                                     vx_event_fn callback,
                                                     void *userdata);
/* PHASE 0 PLACEHOLDER: stored but never called until the Phase 1 backends. */
VX_WINDOW_API vx_result vx_window_set_hit_test_callback(vx_window *window,
                                                        vx_hit_test_fn callback,
                                                        void *userdata);

VX_WINDOW_API vx_result vx_window_set_title(vx_window *window,
                                            const char *title_utf8);
VX_WINDOW_API vx_result vx_window_set_chrome(vx_window *window,
                                             uint32_t chrome);
VX_WINDOW_API vx_result vx_window_get_size(const vx_window *window,
                                           int32_t *out_width,
                                           int32_t *out_height);
VX_WINDOW_API float vx_window_get_dpi_scale(const vx_window *window);
VX_WINDOW_API vx_result vx_window_get_surface(const vx_window *window,
                                              vx_surface_desc *out_surface);

/*
 * Mark a logical-pixel rectangle as needing repaint (NULL = whole window).
 * Damage is coalesced and delivered as one VX_EVENT_PAINT. Nothing is
 * repainted unless something is invalidated, which keeps idle CPU at 0%.
 * Thread-safe.
 */
VX_WINDOW_API vx_result vx_window_invalidate_rect(vx_window *window,
                                                  const vx_rect *rect);

/* Ask the window to close: queues VX_EVENT_CLOSE_REQUESTED. Thread-safe. */
VX_WINDOW_API vx_result vx_window_request_close(vx_window *window);
VX_WINDOW_API bool vx_window_is_closed(const vx_window *window);

/* Event loop (caller-owned) ---------------------------------------------- */

/*
 * Dispatch all pending events without blocking. Returns false once no open
 * windows remain, so `while (vx_poll_events())` is a complete loop.
 */
VX_WINDOW_API bool vx_poll_events(void);

/*
 * Block until at least one event is pending or `timeout_ms` passes, then
 * dispatch like vx_poll_events(). Use VX_WAIT_FOREVER for 0% idle CPU.
 */
VX_WINDOW_API bool vx_wait_events(uint32_t timeout_ms);

/* Wake a thread blocked in vx_wait_events(). Thread-safe. */
VX_WINDOW_API void vx_wake_event_loop(void);

/* Number of windows that are created and not yet closed. */
VX_WINDOW_API uint32_t vx_window_open_count(void);

VX_EXTERN_C_END

#endif /* VEXEL_WINDOW_H */
