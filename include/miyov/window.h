/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The MiyovUI Authors
 *
 * miyov/window.h -- Layer 1 windowing and event loop (miyov-window).
 *
 * Library mode: the caller owns the loop.
 *
 *     while (mv_poll_events()) {
 *         ... update, then block until something happens:
 *         mv_wait_events(animating ? ms_to_next_frame : MV_WAIT_FOREVER);
 *     }
 *
 * Backends (chosen when the first window is created):
 *   Windows : Win32 with DWM chrome (rounded corners, shadow, Aero Snap),
 *             custom WM_NCHITTEST and per-monitor DPI v2 (WM_DPICHANGED).
 *   Linux   : Wayland (xdg-shell, client-side decorations, fractional scale)
 *             when WAYLAND_DISPLAY is usable, otherwise X11 (borderless via
 *             _MOTIF_WM_HINTS, moves/resizes via _NET_WM_MOVERESIZE).
 *   Any     : headless (no OS window), used when no display is available.
 * The environment variable MIYOV_WINDOW_BACKEND=win32|wayland|x11|headless
 * forces a backend (tests use "headless").
 *
 * Threading: create, destroy and the event loop functions must be called from
 * one thread (the UI thread). Functions marked "Thread-safe" may be called
 * from any thread.
 */
#ifndef MIYOV_WINDOW_H
#define MIYOV_WINDOW_H

#include "miyov/base.h"

#if defined(MV_STATIC)
#  define MV_WINDOW_API
#elif defined(MV_BUILDING_WINDOW)
#  define MV_WINDOW_API MV_DLL_EXPORT
#else
#  define MV_WINDOW_API MV_DLL_IMPORT
#endif

/* Opaque window handle. */
typedef struct mv_window mv_window;

/* Pass to mv_wait_events() to block until an event arrives. */
#define MV_WAIT_FOREVER UINT32_MAX

/* Bit flags for mv_window_desc.flags. */
enum mv_window_flags {
    MV_WINDOW_BORDERLESS = 1U << 0,  /* No OS title bar; custom chrome. */
    MV_WINDOW_RESIZABLE = 1U << 1,   /* 8-way edge resize handles. */
    MV_WINDOW_HIDDEN = 1U << 2,      /* Create without showing. */
    MV_WINDOW_TRANSPARENT = 1U << 3, /* Per-pixel alpha; Windows 11 adds an
                                        acrylic backdrop behind it. */
    MV_WINDOW_ROUNDED = 1U << 4,     /* Rounded corners where supported. */
    MV_WINDOW_SHADOW = 1U << 5       /* Compositor drop shadow. */
};

/* Window chrome presets (title bar, caption buttons, theme tokens).
 * Phase 1 records the preset and applies the platform frame (borderless,
 * DWM corners/shadow, hit testing). PHASE 0 PLACEHOLDER: drawing a preset's
 * title bar and caption buttons is the Layer 2 chrome presets' job
 * (Phase 3); until then the app draws them (see hello_window). */
enum mv_chrome_preset {
    MV_CHROME_NATIVE = 0, /* OS decorations. */
    MV_CHROME_NONE = 1,   /* Borderless, caller draws everything. */
    MV_CHROME_MACOS = 2,  /* Traffic lights, top-left. */
    MV_CHROME_WIN11 = 3,  /* Caption buttons, top-right, Mica-style. */
    MV_CHROME_LINUX = 4   /* GNOME/KDE-style header bar. */
};

typedef struct mv_window_desc {
    uint32_t struct_size; /* sizeof(mv_window_desc) */
    const char *title;    /* UTF-8, may be NULL */
    int32_t width;        /* logical pixels, > 0 */
    int32_t height;       /* logical pixels, > 0 */
    uint32_t flags;       /* enum mv_window_flags */
    uint32_t chrome;      /* enum mv_chrome_preset */
    /* Phase 5. Optional owner (NULL = an ordinary top-level window). An
     * owned window (tool window, dialog, pop-out) stays above its owner,
     * has no taskbar entry of its own and is minimized and restored with it:
     * Win32 owner window (GWLP_HWNDPARENT), X11 WM_TRANSIENT_FOR, Wayland
     * xdg_toplevel.set_parent. Destroying the owner does not destroy owned
     * windows: they become top-level. Callers built against the Phase 4
     * header pass the smaller struct_size and get no owner. */
    mv_window *owner;
} mv_window_desc;

/* Results of hit testing used to implement custom chrome (WM_NCHITTEST on
 * Windows; emulated with compositor move/resize requests on Linux). */
enum mv_hit_region {
    MV_HIT_CLIENT = 0,
    MV_HIT_CAPTION = 1, /* Drag region; double-click toggles maximize. */
    MV_HIT_LEFT = 2,
    MV_HIT_RIGHT = 3,
    MV_HIT_TOP = 4,
    MV_HIT_BOTTOM = 5,
    MV_HIT_TOP_LEFT = 6,
    MV_HIT_TOP_RIGHT = 7,
    MV_HIT_BOTTOM_LEFT = 8,
    MV_HIT_BOTTOM_RIGHT = 9,
    /* Caption buttons. The backend performs the action on click (minimize,
     * maximize/restore, close request); the app only draws them. On
     * Windows 11, MV_HIT_MAXIMIZE also opens the snap layouts flyout. Mouse
     * moves over these regions are still delivered for hover effects. */
    MV_HIT_MINIMIZE = 10,
    MV_HIT_MAXIMIZE = 11,
    MV_HIT_CLOSE = 12
};

enum mv_event_type {
    MV_EVENT_NONE = 0,
    MV_EVENT_CLOSE_REQUESTED = 1,
    MV_EVENT_RESIZE = 2,
    MV_EVENT_PAINT = 3,
    MV_EVENT_DPI_CHANGED = 4,
    MV_EVENT_FOCUS = 5,
    MV_EVENT_MOUSE_MOVE = 6,
    MV_EVENT_MOUSE_BUTTON = 7,
    MV_EVENT_MOUSE_WHEEL = 8,
    MV_EVENT_KEY = 9,
    /* Committed text: typed characters, dead-key/compose results and IME
     * commits (IMM32 on Windows, XIM servers such as IBus and Fcitx on X11,
     * text-input-v3 on Wayland). Long commits arrive as several events,
     * split at UTF-8 code point boundaries. */
    MV_EVENT_TEXT_INPUT = 10,
    MV_EVENT_MOUSE_LEAVE = 11,  /* Pointer left the window. No data. */
    MV_EVENT_WINDOW_STATE = 12, /* Maximized / minimized changed. */
    /* The IME composition (preedit) string changed. Read it with
     * mv_window_get_ime_composition(); an empty string means composition
     * ended (committed text, if any, arrives as MV_EVENT_TEXT_INPUT). Only
     * sent while text input is enabled (mv_window_set_text_input_enabled). */
    MV_EVENT_IME_COMPOSITION = 13,
    /* The window's place on screen changed: it moved, was resized, or its
     * frame changed (window manager decorations). data.move holds the new
     * client-area origin; read the rest with mv_window_get_screen_bounds().
     * Coalesced (one per dispatch, carrying the latest position). Currently
     * sent on X11 only: on Windows, call mv_window_get_screen_bounds()
     * when you need the position (UI Automation does not need it), and
     * Wayland does not tell clients where they are. */
    MV_EVENT_MOVE = 14,
    /* Drag and drop (Phase 5), only for windows that are drop targets
     * (mv_window_set_drop_target). data.drag holds the pointer position,
     * the formats the dragged data offers and the actions its source
     * allows. Answer each ENTER / OVER with mv_window_set_drop_action():
     * the OS shows that answer to the user (cursor, source feedback). The
     * dragged data itself can be read (mv_drag_get_text,
     * mv_drag_get_file) once MV_EVENT_DROP arrives. */
    MV_EVENT_DRAG_ENTER = 15,
    MV_EVENT_DRAG_OVER = 16,  /* the pointer moved or the modifiers changed */
    MV_EVENT_DRAG_LEAVE = 17, /* left the window or was cancelled; no data */
    MV_EVENT_DROP = 18,       /* dropped: data.drag.action is the action */
    /* A drag this window started (mv_window_start_drag) ended.
     * data.drag.action is what the target did (MV_DRAG_ACTION_MOVE: delete
     * the source data), or MV_DRAG_ACTION_NONE when it was cancelled or
     * refused. */
    MV_EVENT_DRAG_FINISHED = 19
};

/* What dragged data contains (bit flags). */
enum mv_drag_format {
    MV_DRAG_FORMAT_TEXT = 1U << 0,  /* UTF-8 text (text/plain;charset=utf-8,
                                       UTF8_STRING, CF_UNICODETEXT) */
    MV_DRAG_FORMAT_FILES = 1U << 1  /* local file paths (text/uri-list,
                                       CF_HDROP) */
};

/* Drag-and-drop actions (bit flags where a set is meant). */
enum mv_drag_action {
    MV_DRAG_ACTION_NONE = 0,
    MV_DRAG_ACTION_COPY = 1U << 0,
    MV_DRAG_ACTION_MOVE = 1U << 1,
    MV_DRAG_ACTION_LINK = 1U << 2
};

enum mv_modifier_flags {
    MV_MOD_SHIFT = 1U << 0,
    MV_MOD_CTRL = 1U << 1,
    MV_MOD_ALT = 1U << 2,
    MV_MOD_SUPER = 1U << 3
};

enum mv_mouse_button {
    MV_MOUSE_LEFT = 0,
    MV_MOUSE_RIGHT = 1,
    MV_MOUSE_MIDDLE = 2
};

/*
 * Physical key codes (mv_event_key.keycode). Values are USB HID usage IDs
 * (keyboard page 0x07), named after the US layout key at that position, so
 * they are the same on every platform and independent of the active layout.
 * Layout-aware text arrives separately as MV_EVENT_TEXT_INPUT.
 */
enum mv_key {
    MV_KEY_UNKNOWN = 0,
    MV_KEY_A = 4, MV_KEY_B = 5, MV_KEY_C = 6, MV_KEY_D = 7, MV_KEY_E = 8,
    MV_KEY_F = 9, MV_KEY_G = 10, MV_KEY_H = 11, MV_KEY_I = 12, MV_KEY_J = 13,
    MV_KEY_K = 14, MV_KEY_L = 15, MV_KEY_M = 16, MV_KEY_N = 17, MV_KEY_O = 18,
    MV_KEY_P = 19, MV_KEY_Q = 20, MV_KEY_R = 21, MV_KEY_S = 22, MV_KEY_T = 23,
    MV_KEY_U = 24, MV_KEY_V = 25, MV_KEY_W = 26, MV_KEY_X = 27, MV_KEY_Y = 28,
    MV_KEY_Z = 29,
    MV_KEY_1 = 30, MV_KEY_2 = 31, MV_KEY_3 = 32, MV_KEY_4 = 33, MV_KEY_5 = 34,
    MV_KEY_6 = 35, MV_KEY_7 = 36, MV_KEY_8 = 37, MV_KEY_9 = 38, MV_KEY_0 = 39,
    MV_KEY_ENTER = 40,
    MV_KEY_ESCAPE = 41,
    MV_KEY_BACKSPACE = 42,
    MV_KEY_TAB = 43,
    MV_KEY_SPACE = 44,
    MV_KEY_MINUS = 45,
    MV_KEY_EQUAL = 46,
    MV_KEY_LEFT_BRACKET = 47,
    MV_KEY_RIGHT_BRACKET = 48,
    MV_KEY_BACKSLASH = 49,
    MV_KEY_SEMICOLON = 51,
    MV_KEY_APOSTROPHE = 52,
    MV_KEY_GRAVE = 53,
    MV_KEY_COMMA = 54,
    MV_KEY_PERIOD = 55,
    MV_KEY_SLASH = 56,
    MV_KEY_CAPS_LOCK = 57,
    MV_KEY_F1 = 58, MV_KEY_F2 = 59, MV_KEY_F3 = 60, MV_KEY_F4 = 61,
    MV_KEY_F5 = 62, MV_KEY_F6 = 63, MV_KEY_F7 = 64, MV_KEY_F8 = 65,
    MV_KEY_F9 = 66, MV_KEY_F10 = 67, MV_KEY_F11 = 68, MV_KEY_F12 = 69,
    MV_KEY_PRINT_SCREEN = 70,
    MV_KEY_SCROLL_LOCK = 71,
    MV_KEY_PAUSE = 72,
    MV_KEY_INSERT = 73,
    MV_KEY_HOME = 74,
    MV_KEY_PAGE_UP = 75,
    MV_KEY_DELETE = 76,
    MV_KEY_END = 77,
    MV_KEY_PAGE_DOWN = 78,
    MV_KEY_RIGHT = 79,
    MV_KEY_LEFT = 80,
    MV_KEY_DOWN = 81,
    MV_KEY_UP = 82,
    MV_KEY_NUM_LOCK = 83,
    MV_KEY_KP_DIVIDE = 84,
    MV_KEY_KP_MULTIPLY = 85,
    MV_KEY_KP_SUBTRACT = 86,
    MV_KEY_KP_ADD = 87,
    MV_KEY_KP_ENTER = 88,
    MV_KEY_KP_1 = 89, MV_KEY_KP_2 = 90, MV_KEY_KP_3 = 91, MV_KEY_KP_4 = 92,
    MV_KEY_KP_5 = 93, MV_KEY_KP_6 = 94, MV_KEY_KP_7 = 95, MV_KEY_KP_8 = 96,
    MV_KEY_KP_9 = 97, MV_KEY_KP_0 = 98,
    MV_KEY_KP_DECIMAL = 99,
    MV_KEY_LEFT_CTRL = 224,
    MV_KEY_LEFT_SHIFT = 225,
    MV_KEY_LEFT_ALT = 226,
    MV_KEY_LEFT_SUPER = 227,
    MV_KEY_RIGHT_CTRL = 228,
    MV_KEY_RIGHT_SHIFT = 229,
    MV_KEY_RIGHT_ALT = 230,
    MV_KEY_RIGHT_SUPER = 231
};

typedef struct mv_event_resize {
    int32_t width;        /* logical */
    int32_t height;       /* logical */
    int32_t pixel_width;  /* physical */
    int32_t pixel_height; /* physical */
} mv_event_resize;

typedef struct mv_event_paint {
    mv_irect damage; /* physical pixels; union of invalidated rects */
} mv_event_paint;

typedef struct mv_event_dpi {
    float scale; /* new physical / logical ratio, e.g. 1.0, 1.25, 1.5, 2.0 */
} mv_event_dpi;

typedef struct mv_event_focus {
    bool focused;
} mv_event_focus;

typedef struct mv_event_mouse {
    mv_point position; /* logical, client-relative */
    uint32_t button;   /* enum mv_mouse_button (button events only) */
    bool pressed;      /* button events only */
    uint32_t modifiers; /* enum mv_modifier_flags */
    uint32_t clicks;   /* 1 = single, 2 = double click (button presses) */
} mv_event_mouse;

typedef struct mv_event_wheel {
    float delta_x; /* notches; positive = right */
    float delta_y; /* notches; positive = away from the user (scroll up) */
    uint32_t modifiers;
} mv_event_wheel;

typedef struct mv_event_key {
    uint32_t keycode;  /* enum mv_key (physical position) */
    uint32_t scancode; /* raw platform scancode */
    bool pressed;
    bool repeat;
    uint32_t modifiers;
} mv_event_key;

typedef struct mv_event_text {
    char utf8[16]; /* NUL-terminated committed text fragment */
} mv_event_text;

typedef struct mv_event_ime {
    uint32_t length; /* bytes of the composition string when it was sent */
    int32_t cursor;  /* caret as a byte offset in it, -1 if hidden */
} mv_event_ime;

typedef struct mv_event_window_state {
    bool maximized;
    bool minimized;
} mv_event_window_state;

typedef struct mv_event_move {
    int32_t x; /* client-area origin on screen, physical pixels */
    int32_t y;
} mv_event_move;

typedef struct mv_event_drag {
    mv_point position;  /* logical, client-relative (not for LEAVE/FINISHED) */
    uint32_t formats;   /* enum mv_drag_format the data offers */
    uint32_t actions;   /* enum mv_drag_action set the source allows */
    uint32_t action;    /* DROP / FINISHED: the action performed */
    uint32_t modifiers; /* enum mv_modifier_flags, where the OS reports them */
    bool from_self;     /* the drag was started by this process */
} mv_event_drag;

typedef struct mv_event {
    uint32_t struct_size; /* sizeof(mv_event) */
    uint32_t type;        /* enum mv_event_type */
    mv_window *window;
    union {
        mv_event_resize resize;
        mv_event_paint paint;
        mv_event_dpi dpi;
        mv_event_focus focus;
        mv_event_mouse mouse;
        mv_event_wheel wheel;
        mv_event_key key;
        mv_event_text text;
        mv_event_window_state state;
        mv_event_ime ime;
        mv_event_move move;
        mv_event_drag drag;
    } data;
} mv_event;

/* Event handler. Return value is reserved; return true if handled. */
typedef bool (*mv_event_fn)(const mv_event *event, void *userdata);

/*
 * Custom chrome hit test, called with a logical client-space point. Return an
 * enum mv_hit_region. Called on the UI thread, possibly from inside the OS
 * window procedure: it must not create or destroy windows. Call
 * mv_window_default_hit_test() to fall back to resize edges + drag regions.
 */
typedef uint32_t (*mv_hit_test_fn)(mv_window *window, mv_point point,
                                   void *userdata);

MV_EXTERN_C_BEGIN

/* Window lifecycle ------------------------------------------------------- */

MV_WINDOW_API mv_result mv_window_create(const mv_window_desc *desc,
                                         mv_window **out_window);
/* Destroy a canvas bound to this window before destroying the window. */
MV_WINDOW_API void mv_window_destroy(mv_window *window);

/* Name of the active backend: "win32", "wayland", "x11" or "headless".
 * Returns "none" before the first window is created. */
MV_WINDOW_API const char *mv_window_backend_name(void);

MV_WINDOW_API mv_result mv_window_set_event_callback(mv_window *window,
                                                     mv_event_fn callback,
                                                     void *userdata);
/* Replace the hit test (NULL restores the default). */
MV_WINDOW_API mv_result mv_window_set_hit_test_callback(mv_window *window,
                                                        mv_hit_test_fn callback,
                                                        void *userdata);

/*
 * Default hit test: for a resizable, non-maximized window, points within the
 * resize border of an edge map to the 8 resize regions; points inside any
 * drag region map to MV_HIT_CAPTION; everything else is MV_HIT_CLIENT.
 */
MV_WINDOW_API uint32_t mv_window_default_hit_test(const mv_window *window,
                                                  mv_point point);

/*
 * Replace the window's drag (caption) regions, in logical pixels. `count`
 * may be 0 to clear them. Copied. At most 64 regions (else
 * MV_ERROR_LIMIT_REACHED, regions unchanged).
 */
MV_WINDOW_API mv_result mv_window_set_drag_regions(mv_window *window,
                                                   const mv_rect *regions,
                                                   uint32_t count);

/* Width of the invisible resize band along each edge, in logical pixels.
 * 0 selects the platform default (Windows: SM_CXSIZEFRAME + padding;
 * Linux: 6). */
MV_WINDOW_API mv_result mv_window_set_resize_border(mv_window *window,
                                                    float logical_px);

MV_WINDOW_API mv_result mv_window_set_title(mv_window *window,
                                            const char *title_utf8);
MV_WINDOW_API mv_result mv_window_set_chrome(mv_window *window,
                                             uint32_t chrome);

/* Logical size (DPI-independent pixels). */
MV_WINDOW_API mv_result mv_window_get_size(const mv_window *window,
                                           int32_t *out_width,
                                           int32_t *out_height);
/* Physical size (device pixels of the drawable surface). */
MV_WINDOW_API mv_result mv_window_get_pixel_size(const mv_window *window,
                                                 int32_t *out_width,
                                                 int32_t *out_height);
/* Physical / logical ratio (1.0 at 96 DPI / 100%, 1.5 at 150%). Changes
 * when the window moves to a monitor with another scale
 * (MV_EVENT_DPI_CHANGED). */
MV_WINDOW_API float mv_window_get_dpi_scale(const mv_window *window);
MV_WINDOW_API mv_result mv_window_get_surface(const mv_window *window,
                                              mv_surface_desc *out_surface);

/*
 * Where the window is on screen, in physical pixels of the desktop (the X11
 * root window; the Windows virtual screen). `out_client` (optional) gets
 * the client area: its origin and the physical size. `out_frame` (optional)
 * gets the whole window including the frame the system draws around it
 * (X11 _NET_FRAME_EXTENTS; on Windows the DWM visible frame); it equals the
 * client area for a borderless window.
 *
 * Accessibility on Linux needs it: pass both to
 * mv_a11y_tree_set_window_bounds() (frame = outer, client = inner) after
 * attaching and on every MV_EVENT_MOVE (X11), so AT-SPI reports screen positions
 * (Orca's highlight, magnifier focus tracking). Windows UI Automation does
 * not need it.
 *
 * X11: kept up to date from window-system events only (no polling):
 * ConfigureNotify, ReparentNotify and frame-extent changes; reading it
 * makes no round trip to the server. Windows: computed from the HWND on
 * each call (GetClientRect/ClientToScreen, DWM extended frame bounds);
 * no MV_EVENT_MOVE is sent there. Call on the UI thread.
 *
 * Returns MV_ERROR_UNSUPPORTED, and zero rectangles, where the position is
 * unknown by design: on Wayland (the compositor hides window positions from
 * clients) and for headless windows. AT-SPI positions on Wayland therefore
 * stay window-relative, as in GTK 4.
 */
MV_WINDOW_API mv_result mv_window_get_screen_bounds(const mv_window *window,
                                                    mv_irect *out_client,
                                                    mv_irect *out_frame);

/* Window state ------------------------------------------------------------ */

MV_WINDOW_API mv_result mv_window_show(mv_window *window);
MV_WINDOW_API mv_result mv_window_minimize(mv_window *window);
MV_WINDOW_API mv_result mv_window_maximize(mv_window *window);
/* Restore from maximized, or from minimized (back to the state it had
 * before: a window minimized while maximized comes back maximized). */
MV_WINDOW_API mv_result mv_window_restore(mv_window *window);
MV_WINDOW_API bool mv_window_is_maximized(const mv_window *window);
MV_WINDOW_API bool mv_window_is_focused(const mv_window *window);

/*
 * Bring the window to the front and give it the keyboard focus (restoring it
 * first if it is minimized). Meant for moving the user between the app's own
 * windows while the app is active, e.g. a keyboard drag moving on to a
 * target in another window, so that screen readers follow.
 *
 * The system decides: Windows grants it while the app is in the foreground,
 * X11 window managers apply their focus-stealing rules to the latest input
 * time, and Wayland compositors need xdg-activation-v1 and an app that has
 * the focus. A MV_EVENT_FOCUS follows when it happens. Returns
 * MV_ERROR_UNSUPPORTED where it cannot be asked (headless windows, Wayland
 * without xdg-activation-v1), MV_OK when it was asked.
 */
MV_WINDOW_API mv_result mv_window_activate(mv_window *window);

/*
 * True when the system blurs what is behind the window's translucent pixels:
 * a MV_WINDOW_TRANSPARENT window on Windows 11 22H2+ that got the acrylic
 * backdrop, with "Transparency effects" on in Settings. False on Windows 10,
 * with transparency effects off, and on Linux (no blur protocol in Phase 1):
 * translucent pixels then show the background unblurred, so draw a more
 * opaque fill. A change in Settings repaints the whole window, so read this
 * in the paint handler. Windows also shows a solid color instead of the
 * blur while the window is inactive; this stays true then.
 */
MV_WINDOW_API bool mv_window_has_blur_backdrop(const mv_window *window);

/*
 * One line describing the backdrop and why it was chosen, for logs: on
 * Windows the tier (system acrylic on build 22621+, accent blur on Windows 11
 * 21H2 and Windows 10 before 1803, accent acrylic on Windows 10 1803+, none)
 * with the Windows build. Writes at most `size` bytes including the
 * terminating NUL and returns the full length (snprintf rules).
 */
MV_WINDOW_API size_t mv_window_backdrop_description(const mv_window *window, char *buffer,
                                                    size_t size);

/*
 * True when the system draws a title bar and borders around a
 * MV_WINDOW_BORDERLESS window anyway: a Wayland compositor that answered the
 * client-side decoration request with server-side decorations (xdg-decoration
 * mode). Draw no caption chrome of your own then. False everywhere else,
 * including compositors without xdg-decoration (they expect client-side
 * decorations) and X11 (EWMH window managers honor _MOTIF_WM_HINTS).
 */
MV_WINDOW_API bool mv_window_has_system_frame(const mv_window *window);

/*
 * True when the user asked the system to always underline access keys
 * (mnemonics such as the F of "File"): Windows' "Underline access keys"
 * setting (SPI_GETKEYBOARDCUES). Otherwise toolkits show the underlines only
 * while Alt is held or a menu is used from the keyboard, as Windows and GTK
 * do. Read it when painting: it can change while the window is open. False
 * on X11, Wayland and the headless backend, and for a NULL window.
 */
MV_WINDOW_API bool mv_window_access_keys_always_underlined(const mv_window *window);

/*
 * Milliseconds since the OS created this process (Windows: to 0.1 ms;
 * Linux: to the scheduler clock tick, usually 10 ms), or a negative value
 * when unknown. For start-up traces: how much of an app's start-up happens
 * before main() and in each step after it.
 */
MV_WINDOW_API double mv_process_uptime_ms(void);

/*
 * Mark a logical-pixel rectangle as needing repaint (NULL = whole window).
 * Damage is coalesced and delivered as one MV_EVENT_PAINT. Nothing is
 * repainted unless something is invalidated, which keeps idle CPU at 0%.
 * Thread-safe.
 */
MV_WINDOW_API mv_result mv_window_invalidate_rect(mv_window *window,
                                                  const mv_rect *rect);

/* Ask the window to close: queues MV_EVENT_CLOSE_REQUESTED. Thread-safe. */
MV_WINDOW_API mv_result mv_window_request_close(mv_window *window);
MV_WINDOW_API bool mv_window_is_closed(const mv_window *window);

/* Event loop (caller-owned) ---------------------------------------------- */

/*
 * Dispatch all pending events without blocking. Returns false once no open
 * windows remain, so `while (mv_poll_events())` is a complete loop. On its
 * own such a loop spins; pair it with mv_wait_events() to sleep when idle.
 */
MV_WINDOW_API bool mv_poll_events(void);

/*
 * Block until at least one event is pending or `timeout_ms` passes, then
 * dispatch like mv_poll_events(). Use MV_WAIT_FOREVER for 0% idle CPU.
 */
MV_WINDOW_API bool mv_wait_events(uint32_t timeout_ms);

/* Wake a thread blocked in mv_wait_events(). Thread-safe. */
MV_WINDOW_API void mv_wake_event_loop(void);

/* Number of windows that are created and not yet closed. */
MV_WINDOW_API uint32_t mv_window_open_count(void);

/* Text input / IME --------------------------------------------------------
 *
 * Typed text (MV_EVENT_TEXT_INPUT) is always delivered. Input methods that
 * compose text (Chinese, Japanese, Korean, ...) and dead keys / compose
 * sequences are guaranteed only while text input is enabled, which an app
 * does while an editable field has focus (keys then reach the IME first, as
 * in any native text field). Call these on the thread that runs the event
 * loop. */
MV_WINDOW_API mv_result mv_window_set_text_input_enabled(mv_window *window,
                                                         bool enabled);
MV_WINDOW_API bool mv_window_is_text_input_enabled(const mv_window *window);
/* Where the caret (or the composition) is, in logical client coordinates,
 * so the IME places its candidate window next to it. */
MV_WINDOW_API mv_result mv_window_set_text_input_rect(mv_window *window,
                                                      const mv_rect *caret);
/* Current composition string (UTF-8). Copies up to buffer_size - 1 bytes
 * (cut at a code point boundary) plus a NUL, and returns the full length in
 * bytes. `out_cursor` (optional) receives the caret byte offset, -1 if
 * hidden. Empty when no composition is in progress. */
MV_WINDOW_API size_t mv_window_get_ime_composition(const mv_window *window,
                                                   char *buffer,
                                                   size_t buffer_size,
                                                   int32_t *out_cursor);

/* Clipboard (plain UTF-8 text) ----------------------------------------------
 *
 * The system clipboard: Win32 CF_UNICODETEXT; X11 the CLIPBOARD selection
 * (UTF8_STRING, served from the event loop while this process owns it);
 * Wayland wl_data_device (text/plain;charset=utf-8). Headless windows use a
 * clipboard private to the process. `window` names the window the copy or
 * paste belongs to (X11 and Wayland tie selections to a window and the
 * latest input); call on the UI thread, normally while handling a key or
 * mouse event. X11 and Wayland reads from another application wait at
 * most 500 ms for it to answer. */

/* Replace the clipboard contents (copied). `length` in bytes. */
MV_WINDOW_API mv_result mv_clipboard_set_text(mv_window *window,
                                              const char *utf8,
                                              size_t length);
/* Copy the clipboard text into `buffer` (NUL-terminated, cut at a code
 * point boundary) and return its full length in bytes, snprintf style.
 * Returns 0 when the clipboard holds no text. */
MV_WINDOW_API size_t mv_clipboard_get_text(mv_window *window, char *buffer,
                                           size_t buffer_size);

/* Owned windows (Phase 5) -------------------------------------------------- */

/* Make `window` owned by `owner` (see mv_window_desc.owner), or a
 * top-level window again with NULL. A window cannot own itself or one of
 * its owners (MV_ERROR_INVALID_ARGUMENT). UI thread. */
MV_WINDOW_API mv_result mv_window_set_owner(mv_window *window, mv_window *owner);
MV_WINDOW_API mv_window *mv_window_get_owner(const mv_window *window);

/* Run on the UI thread (Phase 5) ----------------------------------------- */

typedef void (*mv_loop_task_fn)(void *userdata);

/*
 * Run `task(userdata)` once on the thread that runs the event loop, during
 * the next mv_poll_events() / mv_wait_events(), and wake that thread.
 * Thread-safe: the way for worker threads to hand results to the UI.
 * Tasks run in the order they were posted. Tasks still queued when the
 * process exits are dropped without being run.
 */
MV_WINDOW_API mv_result mv_loop_post(mv_loop_task_fn task, void *userdata);

/*
 * Keep mv_wait_events() blocking and returning true while no window is
 * open (an app that lives in the tray, or between two windows). Counted:
 * each retain needs one release. Tray icons and pending dialogs retain the
 * loop on their own. Thread-safe.
 */
MV_WINDOW_API void mv_loop_retain(void);
MV_WINDOW_API void mv_loop_release(void);

/* Drag and drop (Phase 5) --------------------------------------------------
 *
 * Into the app: make a window a drop target for some formats; the OS then
 * sends MV_EVENT_DRAG_ENTER / OVER / LEAVE / DROP events while something
 * that offers one of them is dragged over it (files from a file manager,
 * text from an editor, or data dragged out of one of this app's own
 * windows). Win32: OLE IDropTarget (RegisterDragDrop); X11: XDND version 5;
 * Wayland: wl_data_device. Out of the app: mv_window_start_drag().
 * Everything here runs on the UI thread. */

/* `formats` (enum mv_drag_format) this window accepts; 0 stops being a
 * drop target. Win32 needs the UI thread in a single-threaded COM
 * apartment: OleInitialize is called on it the first time (it fails with
 * MV_ERROR_PLATFORM when the thread already joined the multithreaded
 * apartment). */
MV_WINDOW_API mv_result mv_window_set_drop_target(mv_window *window, uint32_t formats);

/* Answer the current drag: the action (one enum mv_drag_action, NONE =
 * refuse) a drop at the last reported position would perform. The OS
 * shows it in the cursor and to the drag source. Reset to NONE by each
 * MV_EVENT_DRAG_ENTER. An action the source does not allow counts as
 * NONE. */
MV_WINDOW_API mv_result mv_window_set_drop_action(mv_window *window, uint32_t action);
MV_WINDOW_API uint32_t mv_window_get_drop_action(const mv_window *window);

/* The data of the latest drop on `window`: valid from MV_EVENT_DROP until
 * the next drag enters the window. Text: copied into `buffer`
 * (NUL-terminated, cut at a code point) with its full length returned,
 * snprintf style; 0 when the drop had no text. Files: UTF-8 absolute
 * paths. */
MV_WINDOW_API size_t mv_drag_get_text(const mv_window *window, char *buffer, size_t buffer_size);
MV_WINDOW_API uint32_t mv_drag_get_file_count(const mv_window *window);
MV_WINDOW_API size_t mv_drag_get_file(const mv_window *window, uint32_t index, char *buffer,
                                      size_t buffer_size);

/* Data offered by a drag that starts in this process. Copied. */
typedef struct mv_drag_data {
    uint32_t struct_size;    /* sizeof(mv_drag_data) */
    const char *text;        /* UTF-8, may be NULL */
    size_t text_length;      /* bytes; SIZE_MAX = NUL-terminated */
    const char *const *files; /* UTF-8 absolute paths, may be NULL */
    uint32_t file_count;
} mv_drag_data;

/*
 * Start dragging `data` out of `window` (to another app, the desktop or
 * another window of this app), offering the `allowed_actions` set. Call it
 * while a mouse button is held, normally from a MV_EVENT_MOUSE_MOVE after
 * the pointer moved a few pixels from the press. The result arrives as
 * MV_EVENT_DRAG_FINISHED on `window`.
 *
 * Win32: DoDragDrop runs the OS's modal drag loop, so this returns once
 * the drag ended (MV_EVENT_DRAG_FINISHED is queued by then). Drag events
 * for this process's own windows are delivered during that loop (the
 * callbacks run nested inside this call). X11 and Wayland return at once
 * and the drag runs in the event loop. Headless windows drag only to
 * other windows of the process through mv_window_simulate_drop().
 * MV_ERROR_INVALID_STATE when a drag is already running.
 */
MV_WINDOW_API mv_result mv_window_start_drag(mv_window *window, const mv_drag_data *data,
                                             uint32_t allowed_actions);

/*
 * Tests and automation: deliver a drag event to `window` as if the OS had
 * sent it, on any backend. `type` is MV_EVENT_DRAG_ENTER, DRAG_OVER,
 * DRAG_LEAVE or DROP; `data` (ENTER and DROP) replaces the window's drag
 * data; `allowed_actions` is the simulated source's set. A DROP carries
 * the action last set with mv_window_set_drop_action(), or none (then
 * the app sees DRAG_LEAVE, as for a refused OS drop). With `data` NULL the
 * payload of this process's running drag (mv_window_start_drag) is used,
 * and a DROP ends that drag (MV_EVENT_DRAG_FINISHED to its source); with no
 * such drag, an OVER or LEAVE keeps the formats of the ENTER's data. The
 * event is queued like an OS event. MV_ERROR_INVALID_STATE when the window
 * is not a drop target for any format of the data, or for a DROP, OVER or
 * LEAVE without an ENTER first.
 */
MV_WINDOW_API mv_result mv_window_simulate_drop(mv_window *window, uint32_t type, mv_point position,
                                                const mv_drag_data *data, uint32_t allowed_actions);

MV_EXTERN_C_END

#endif /* MIYOV_WINDOW_H */
