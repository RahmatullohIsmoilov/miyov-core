/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The VexelUI Authors
 *
 * vexel/ui.h -- Layer 2 framework (vexel-ui): application lifecycle,
 * framework windows with chrome presets, the retained widget tree, reactive
 * signals, the keyboard focus ring and the shortcut router.
 *
 * vexel-ui is built only on the public Layer 1 headers (window, render,
 * text, layout, a11y): it has no access to their internals, exactly like
 * vexel-pro and third-party plugins.
 *
 *     vx_app *app; vx_app_create(&desc, &app);
 *     vx_ui_window *win; vx_ui_window_create(app, &wdesc, &win);
 *     vx_widget *ok; vx_widget_create(vx_ui_window_root(win), VX_WIDGET_BUTTON, &ok);
 *     vx_widget_set_text(ok, "OK");
 *     vx_widget_connect(ok, VX_WIDGET_ON_ACTIVATE, on_ok, NULL, NULL);
 *     vx_ui_window_show(win);
 *     return vx_app_run(app);  // blocks in the OS between frames (0% idle CPU)
 *
 * Frames are scheduled automatically: a change to a widget (text, value,
 * hover, focus, layout) invalidates only the rectangles that changed
 * (vx_window_invalidate_rect), and vx_app_run() sleeps in vx_wait_events()
 * until there is input or damage. One second after the last frame it trims
 * renderer and glyph caches, so an idle app returns to the idle budget
 * (< 20 MB private working set, 0% CPU, at most 1 wakeup per second).
 *
 * Every widget publishes its accessibility node (vexel-a11y / AccessKit:
 * UI Automation on Windows, AT-SPI on Linux) and is reachable with the
 * keyboard: Tab and Shift+Tab move through the focus ring; Space and Enter
 * activate; arrows, Home/End and Page Up/Down change values and selections;
 * Escape closes menus and dialogs; Shift+F10 opens a widget's context menu.
 *
 * Threading: everything here runs on the UI thread (the thread that calls
 * vx_app_run), except functions marked "Thread-safe".
 */
#ifndef VEXEL_UI_H
#define VEXEL_UI_H

#include "vexel/base.h"
#include "vexel/window.h"
#include "vexel/render.h"
#include "vexel/text.h"
#include "vexel/layout.h"
#include "vexel/a11y.h"

#if defined(VX_STATIC)
#  define VX_UI_API
#elif defined(VX_BUILDING_UI)
#  define VX_UI_API VX_DLL_EXPORT
#else
#  define VX_UI_API VX_DLL_IMPORT
#endif

typedef struct vx_app vx_app;             /* Framework application. */
typedef struct vx_widget vx_widget;       /* Retained widget instance. */
typedef struct vx_ui_window vx_ui_window; /* Framework window (chrome + widget tree). */
typedef struct vx_signal vx_signal;       /* Reactive value. */

/* Non-zero handle for a registered widget class (vx_register_widget_class
 * in vexel.h). */
typedef uint32_t vx_widget_class_id;

/* ========================================================================= */
/* Application                                                               */
/* ========================================================================= */

typedef struct vx_app_desc {
    uint32_t struct_size; /* sizeof(vx_app_desc) */
    const char *name;     /* UTF-8 application name */
    uint32_t chrome;      /* default enum vx_chrome_preset for new windows */
    const char *theme;    /* registered theme name; NULL or "" = automatic:
                             the built-in theme that matches each window's
                             chrome preset and the color scheme */
} vx_app_desc;

enum vx_color_scheme {
    VX_COLOR_SCHEME_LIGHT = 0,
    VX_COLOR_SCHEME_DARK = 1
};

/* Built-in themes, registered through vx_register_theme like any plugin
 * theme: "macos-light", "macos-dark", "win11-light", "win11-dark",
 * "linux-light", "linux-dark". Tokens every theme should define (colors
 * unless noted): window.background, surface, surface.border, text,
 * text.secondary, text.disabled, accent, accent.text, control.background,
 * control.hover, control.pressed, control.border, control.radius (number),
 * focus.ring, selection, selection.text, titlebar.background,
 * titlebar.text, titlebar.inactive, titlebar.height (number), caption.hover,
 * caption.close.hover, overlay, shadow, font.size (number). Missing tokens
 * fall back to the matching built-in theme. */

/* Run on the UI thread from vx_app_post or a timer. */
typedef void (*vx_app_task_fn)(vx_app *app, void *userdata);
/* A keyboard shortcut fired. Return true when handled. */
typedef bool (*vx_shortcut_fn)(vx_ui_window *window, uint32_t shortcut_id, void *userdata);

VX_EXTERN_C_BEGIN

VX_UI_API vx_result vx_app_create(const vx_app_desc *desc, vx_app **out_app);
/* Destroys every window the app still has. */
VX_UI_API void vx_app_destroy(vx_app *app);

/*
 * Run the framework loop until vx_app_quit() is called or every window is
 * closed. Lays out, paints only damaged rectangles, publishes
 * accessibility updates, then blocks in vx_wait_events() until input,
 * damage, a posted task or a timer (0% idle CPU). Returns the exit code
 * passed to vx_app_quit(), or 0.
 */
VX_UI_API int32_t vx_app_run(vx_app *app);

/* Request the loop to exit. Thread-safe. */
VX_UI_API void vx_app_quit(vx_app *app, int32_t exit_code);

/* Themes switch at runtime: every window repaints with the new tokens. */
VX_UI_API vx_result vx_app_set_theme(vx_app *app, const char *theme_name);
VX_UI_API const char *vx_app_get_theme(const vx_app *app);
VX_UI_API vx_result vx_app_set_color_scheme(vx_app *app, uint32_t scheme);
VX_UI_API uint32_t vx_app_get_color_scheme(const vx_app *app);

/* The text context the framework shapes with: register application fonts
 * here (vx_font_register_file / _memory). */
VX_UI_API vx_text_context *vx_app_text_context(vx_app *app);
/* UTF-8 font fallback chain for widget text, e.g. "Inter, sans-serif".
 * NULL or "" selects the platform's UI font (Segoe UI on Windows, Cantarell /
 * Ubuntu / Noto Sans on Linux), the same for every chrome preset, so
 * switching presets never reflows text. */
VX_UI_API vx_result vx_app_set_font_family(vx_app *app, const char *family_chain);

/* Run `task` once on the UI thread, soon. Thread-safe: the way for worker
 * threads to update signals and widgets. */
VX_UI_API vx_result vx_app_post(vx_app *app, vx_app_task_fn task, void *userdata);

/* Run `task` on the UI thread after `delay_ms`, and then every
 * `interval_ms` if that is non-zero. The loop sleeps until the next timer
 * is due; no timer means no wakeups. Returns its id in *out_timer_id. */
VX_UI_API vx_result vx_app_add_timer(vx_app *app, uint32_t delay_ms, uint32_t interval_ms,
                                     vx_app_task_fn task, void *userdata,
                                     uint32_t *out_timer_id);
VX_UI_API vx_result vx_app_remove_timer(vx_app *app, uint32_t timer_id);

/* Application-wide shortcut, checked in every window after the focused
 * widget and the window's own shortcuts. `key` is an enum vx_key,
 * `modifiers` the exact enum vx_modifier_flags. */
VX_UI_API vx_result vx_app_add_shortcut(vx_app *app, uint32_t key, uint32_t modifiers,
                                        vx_shortcut_fn callback, void *userdata,
                                        uint32_t *out_shortcut_id);
VX_UI_API vx_result vx_app_remove_shortcut(vx_app *app, uint32_t shortcut_id);

/* Coalesce signal notifications: between begin and end, signals record
 * changes and subscribers, computed signals and bound widgets update once
 * at the outermost end. */
VX_UI_API void vx_app_batch_begin(vx_app *app);
VX_UI_API void vx_app_batch_end(vx_app *app);

VX_EXTERN_C_END

/* ========================================================================= */
/* Windows                                                                   */
/* ========================================================================= */

/* vx_ui_window_desc.chrome value: use the app's default preset. */
#define VX_CHROME_APP_DEFAULT 0xFFFFFFFFU

typedef struct vx_ui_window_desc {
    uint32_t struct_size; /* sizeof(vx_ui_window_desc) */
    const char *title;    /* UTF-8, may be NULL */
    int32_t width;        /* logical pixels, > 0 */
    int32_t height;       /* logical pixels, > 0 */
    /* Extra enum vx_window_flags: VX_WINDOW_RESIZABLE, VX_WINDOW_HIDDEN,
     * VX_WINDOW_TRANSPARENT. The MACOS, WIN11 and LINUX presets always get
     * a borderless window with rounded corners and a shadow. */
    uint32_t flags;
    uint32_t chrome; /* enum vx_chrome_preset or VX_CHROME_APP_DEFAULT */
} vx_ui_window_desc;

/* Timing of the frames a window painted (steady clock, nanoseconds). */
typedef struct vx_ui_frame_stats {
    uint32_t struct_size;       /* sizeof(vx_ui_frame_stats) */
    uint32_t last_widgets_painted;
    uint64_t frames;            /* frames presented */
    double last_frame_ms;       /* layout + paint + present of the last frame */
    double worst_frame_ms;      /* since creation or the last reset */
    double last_layout_ms;
    uint64_t last_present_ns;   /* when the last frame was presented */
    uint64_t last_input_ns;     /* when the last input event was handled */
    vx_irect last_damage;       /* physical pixels */
} vx_ui_frame_stats;

VX_EXTERN_C_BEGIN

/* Creates the OS window, its canvas, its accessibility tree and a root
 * column widget. The OS window is created hidden so the accessibility tree
 * can attach first (UI Automation needs that), then shown, unless
 * desc->flags has VX_WINDOW_HIDDEN (then call vx_ui_window_show). */
VX_UI_API vx_result vx_ui_window_create(vx_app *app, const vx_ui_window_desc *desc,
                                        vx_ui_window **out_window);
/* Also called for every window by vx_app_destroy. */
VX_UI_API void vx_ui_window_destroy(vx_ui_window *window);
VX_UI_API vx_result vx_ui_window_show(vx_ui_window *window);
VX_UI_API vx_app *vx_ui_window_app(const vx_ui_window *window);

/* The content root: a column (flex) widget filling the window below the
 * title bar. Owned by the window. */
VX_UI_API vx_widget *vx_ui_window_root(vx_ui_window *window);

/* Switch the chrome preset at runtime (title bar, caption buttons, drag
 * regions and, with an automatic theme, the theme tokens). Takes effect on
 * the next frame; MACOS, WIN11 and LINUX switch instantly among
 * themselves. */
VX_UI_API vx_result vx_ui_window_set_chrome(vx_ui_window *window, uint32_t chrome);
VX_UI_API uint32_t vx_ui_window_get_chrome(const vx_ui_window *window);
VX_UI_API vx_result vx_ui_window_set_title(vx_ui_window *window, const char *title_utf8);
/* Name of the theme in effect for this window (automatic or the app's). */
VX_UI_API const char *vx_ui_window_theme(const vx_ui_window *window);

/* Focused widget (NULL when none). */
VX_UI_API vx_widget *vx_ui_window_get_focus(const vx_ui_window *window);
/* Move focus to the next (or previous) widget of the focus ring, as Tab and
 * Shift+Tab do. Inside an open dialog or menu the ring is its widgets. */
VX_UI_API vx_result vx_ui_window_focus_next(vx_ui_window *window, bool backward);

/* Window shortcut, checked after the focused widget. */
VX_UI_API vx_result vx_ui_window_add_shortcut(vx_ui_window *window, uint32_t key,
                                              uint32_t modifiers, vx_shortcut_fn callback,
                                              void *userdata, uint32_t *out_shortcut_id);
VX_UI_API vx_result vx_ui_window_remove_shortcut(vx_ui_window *window, uint32_t shortcut_id);

/* Handle `event` as if the OS had sent it to this window (its `window`
 * field is ignored): tests, automation, and embedding the framework in a
 * caller-owned loop. Returns true if a widget or shortcut consumed it. */
VX_UI_API bool vx_ui_window_dispatch_event(vx_ui_window *window, const vx_event *event);

/* Lay out and paint pending damage now instead of waiting for the loop
 * (benchmarks, tests, screenshots). VX_OK when nothing was pending. */
VX_UI_API vx_result vx_ui_window_update(vx_ui_window *window);

VX_UI_API vx_result vx_ui_window_get_frame_stats(const vx_ui_window *window,
                                                 vx_ui_frame_stats *out_stats);
VX_UI_API void vx_ui_window_reset_frame_stats(vx_ui_window *window);

/* Layer 1 objects behind the window, for library-mode drawing, pixel
 * readback in tests and assistive-technology checks. Owned by the window. */
VX_UI_API vx_window *vx_ui_window_native(const vx_ui_window *window);
VX_UI_API vx_canvas *vx_ui_window_canvas(const vx_ui_window *window);
VX_UI_API vx_a11y_tree *vx_ui_window_a11y_tree(const vx_ui_window *window);

VX_EXTERN_C_END

/* ========================================================================= */
/* Widgets                                                                   */
/* ========================================================================= */

enum vx_widget_kind {
    VX_WIDGET_CUSTOM = 0,       /* a registered widget class (plugin) */
    VX_WIDGET_COLUMN = 1,       /* container, children top to bottom */
    VX_WIDGET_ROW = 2,          /* container, children left to right */
    VX_WIDGET_BUTTON = 3,       /* text; ON_ACTIVATE */
    VX_WIDGET_LABEL = 4,        /* wrapped text */
    VX_WIDGET_TEXT_INPUT = 5,   /* single line: caret, selection, clipboard,
                                   undo/redo, IME; text; ON_CHANGE, ON_SUBMIT */
    VX_WIDGET_SCROLL_VIEW = 6,  /* column whose content scrolls; value = offset */
    VX_WIDGET_LIST_VIEW = 7,    /* virtualized rows (vx_list_view_set_source);
                                   value = selected row or -1; ON_ACTIVATE */
    VX_WIDGET_CHECKBOX = 8,     /* text; value 0/1; ON_CHANGE */
    VX_WIDGET_TOGGLE = 9,       /* switch; text; value 0/1; ON_CHANGE */
    VX_WIDGET_SLIDER = 10,      /* value in range; ON_CHANGE */
    VX_WIDGET_DROPDOWN = 11,    /* items; value = selected item or -1; ON_CHANGE */
    VX_WIDGET_MODAL = 12,       /* dialog: text = title, children = content;
                                   vx_widget_open / vx_widget_close; ON_CLOSE */
    VX_WIDGET_CONTEXT_MENU = 13,/* items; ON_ACTIVATE with value = chosen item;
                                   ON_CLOSE */
    VX_WIDGET_RADIO_GROUP = 14  /* items as radio buttons; value = selected; ON_CHANGE */
};

/* Notifications (vx_widget_connect). */
enum vx_widget_signal {
    VX_WIDGET_ON_ACTIVATE = 0, /* button pressed, row or menu item chosen */
    VX_WIDGET_ON_CHANGE = 1,   /* value or text changed by the user or code */
    VX_WIDGET_ON_SUBMIT = 2,   /* Enter in a text input */
    VX_WIDGET_ON_CLOSE = 3,    /* dialog or menu closed */
    VX_WIDGET_ON_FOCUS = 4     /* gained or lost keyboard focus */
};

/* Properties that can be bound to signals (vx_widget_bind). */
enum vx_widget_property {
    VX_WIDGET_PROP_TEXT = 0,    /* text signal; two-way for TEXT_INPUT */
    VX_WIDGET_PROP_VALUE = 1,   /* number signal; two-way for interactive widgets */
    VX_WIDGET_PROP_ENABLED = 2, /* number signal: non-zero = enabled */
    VX_WIDGET_PROP_VISIBLE = 3  /* number signal: non-zero = visible */
};

typedef void (*vx_widget_fn)(vx_widget *widget, uint32_t signal, void *userdata);

/* Row text for a virtualized list: write row `index` as UTF-8 into
 * `buffer` (NUL-terminated) and return its length, snprintf style. Called
 * only for rows on screen (and for the a11y nodes of those rows). */
typedef size_t (*vx_list_text_fn)(size_t index, char *buffer, size_t buffer_size,
                                  void *userdata);

VX_EXTERN_C_BEGIN

/* Create a widget as the last child of `parent`. MODAL and CONTEXT_MENU
 * are overlays: they are owned by `parent` but take no space in its
 * layout. */
VX_UI_API vx_result vx_widget_create(vx_widget *parent, uint32_t kind, vx_widget **out_widget);
/* Create an instance of a registered widget class; its vtable's create,
 * measure, arrange, paint, handle_event and build_a11y are called. */
VX_UI_API vx_result vx_widget_create_custom(vx_widget *parent, vx_widget_class_id class_id,
                                            vx_widget **out_widget);
/* Destroys the widget and its children (the window root cannot be
 * destroyed). */
VX_UI_API void vx_widget_destroy(vx_widget *widget);

VX_UI_API uint32_t vx_widget_get_kind(const vx_widget *widget);
VX_UI_API vx_ui_window *vx_widget_window(const vx_widget *widget);
VX_UI_API vx_widget *vx_widget_parent(const vx_widget *widget);
VX_UI_API size_t vx_widget_child_count(const vx_widget *widget);
VX_UI_API vx_widget *vx_widget_child_at(const vx_widget *widget, size_t index);
/* A custom widget's instance (what its class's create returned). */
VX_UI_API void *vx_widget_custom_instance(const vx_widget *widget);

/* Text of a button, label, checkbox, toggle, text input or dialog title. */
VX_UI_API vx_result vx_widget_set_text(vx_widget *widget, const char *text_utf8);
VX_UI_API size_t vx_widget_get_text(const vx_widget *widget, char *buffer, size_t buffer_size);
/* Hint shown in an empty text input (also its accessible description). */
VX_UI_API vx_result vx_widget_set_placeholder(vx_widget *widget, const char *text_utf8);

/* Numeric state: checkbox/toggle 0 or 1, slider value, selected index of a
 * list, dropdown or radio group (-1 = none), scroll offset of a scroll
 * view. Clamped to the widget's range. ON_CHANGE fires when it changes. */
VX_UI_API vx_result vx_widget_set_value(vx_widget *widget, double value);
VX_UI_API double vx_widget_get_value(const vx_widget *widget);
/* Slider range; step 0 = continuous (keys move by 1/100 of the range). */
VX_UI_API vx_result vx_widget_set_range(vx_widget *widget, double min, double max, double step);

/* Items of a dropdown, radio group or context menu. */
VX_UI_API vx_result vx_widget_add_item(vx_widget *widget, const char *text_utf8);
VX_UI_API vx_result vx_widget_clear_items(vx_widget *widget);
VX_UI_API size_t vx_widget_item_count(const vx_widget *widget);

VX_UI_API vx_result vx_widget_set_enabled(vx_widget *widget, bool enabled);
VX_UI_API bool vx_widget_is_enabled(const vx_widget *widget);
VX_UI_API vx_result vx_widget_set_visible(vx_widget *widget, bool visible);
VX_UI_API bool vx_widget_is_visible(const vx_widget *widget);

/* Layout (vexel-layout flexbox/grid style of the widget's node). */
VX_UI_API vx_result vx_widget_set_style(vx_widget *widget, const vx_layout_style *style);
VX_UI_API vx_result vx_widget_get_style(const vx_widget *widget, vx_layout_style *out_style);
/* Convenience: fixed width and/or height in logical pixels (<= 0 = auto). */
VX_UI_API vx_result vx_widget_set_size(vx_widget *widget, float width, float height);
/* Final bounds in logical window coordinates, after the last layout. */
VX_UI_API vx_result vx_widget_get_frame(const vx_widget *widget, vx_rect *out_frame);

/* Accessible name when the visible text is not enough (sliders, inputs,
 * icon buttons). NULL restores the visible text. */
VX_UI_API vx_result vx_widget_set_accessible_label(vx_widget *widget, const char *label_utf8);
VX_UI_API vx_a11y_node *vx_widget_a11y_node(const vx_widget *widget);

/* Repaint the widget (custom widgets call this when their look changes),
 * or measure and lay it out again (when its size may have changed). */
VX_UI_API vx_result vx_widget_invalidate(vx_widget *widget);
VX_UI_API vx_result vx_widget_invalidate_layout(vx_widget *widget);

VX_UI_API vx_result vx_widget_focus(vx_widget *widget);
VX_UI_API bool vx_widget_has_focus(const vx_widget *widget);

/* Open or close a MODAL, CONTEXT_MENU or DROPDOWN. `at` positions a
 * context menu (logical window coordinates; NULL = at the focused widget). */
VX_UI_API vx_result vx_widget_open(vx_widget *widget, const vx_point *at);
VX_UI_API vx_result vx_widget_close(vx_widget *widget);
VX_UI_API bool vx_widget_is_open(const vx_widget *widget);

/* Right click or Shift+F10 on `widget` opens `menu` (a
 * CONTEXT_MENU widget; NULL removes it). */
VX_UI_API vx_result vx_widget_set_context_menu(vx_widget *widget, vx_widget *menu);

VX_UI_API vx_result vx_widget_connect(vx_widget *widget, uint32_t signal, vx_widget_fn callback,
                                      void *userdata, uint32_t *out_connection_id);
VX_UI_API vx_result vx_widget_disconnect(vx_widget *widget, uint32_t connection_id);

/* Bind a widget property to a signal (NULL unbinds). The widget follows
 * the signal; interactive widgets also write user changes back. */
VX_UI_API vx_result vx_widget_bind(vx_widget *widget, uint32_t property, vx_signal *signal);

/* ListView: `row_count` rows whose text comes from `text_fn`. Only the rows
 * on screen are shaped, painted and published to assistive technology
 * (each with its position, "5 of 10000"). */
VX_UI_API vx_result vx_list_view_set_source(vx_widget *list, size_t row_count,
                                            vx_list_text_fn text_fn, void *userdata);
VX_UI_API vx_result vx_list_view_scroll_to(vx_widget *list, size_t row);

/* Scroll a widget's ScrollView / ListView ancestors so it is visible. */
VX_UI_API vx_result vx_widget_scroll_into_view(vx_widget *widget);

VX_EXTERN_C_END

/* ========================================================================= */
/* Reactive signals                                                          */
/* ========================================================================= */

enum vx_signal_kind {
    VX_SIGNAL_NUMBER = 0,
    VX_SIGNAL_TEXT = 1
};

typedef void (*vx_signal_fn)(vx_signal *signal, void *userdata);
/* Recompute a computed signal from its dependencies: read them and call
 * vx_signal_set_number / _text on `target`. */
typedef void (*vx_signal_compute_fn)(vx_signal *target, void *userdata);

VX_EXTERN_C_BEGIN

VX_UI_API vx_result vx_signal_create_number(vx_app *app, double initial, vx_signal **out_signal);
VX_UI_API vx_result vx_signal_create_text(vx_app *app, const char *initial_utf8,
                                          vx_signal **out_signal);
/* A signal recomputed whenever one of `deps` changes (and once now). */
VX_UI_API vx_result vx_signal_create_computed(vx_app *app, uint32_t kind, vx_signal *const *deps,
                                              size_t dep_count, vx_signal_compute_fn compute,
                                              void *userdata, vx_signal **out_signal);
/* Unbinds widgets and drops subscribers. Computed signals that depend on it
 * stop updating. vx_app_destroy destroys the signals still alive. */
VX_UI_API void vx_signal_destroy(vx_signal *signal);

VX_UI_API uint32_t vx_signal_get_kind(const vx_signal *signal);
/* Setting an equal value notifies nobody. Wrong kind: VX_ERROR_INVALID_ARGUMENT. */
VX_UI_API vx_result vx_signal_set_number(vx_signal *signal, double value);
VX_UI_API double vx_signal_get_number(const vx_signal *signal);
VX_UI_API vx_result vx_signal_set_text(vx_signal *signal, const char *text_utf8);
VX_UI_API size_t vx_signal_get_text(const vx_signal *signal, char *buffer, size_t buffer_size);

VX_UI_API vx_result vx_signal_subscribe(vx_signal *signal, vx_signal_fn callback, void *userdata,
                                        uint32_t *out_subscription_id);
VX_UI_API vx_result vx_signal_unsubscribe(vx_signal *signal, uint32_t subscription_id);

VX_EXTERN_C_END

#endif /* VEXEL_UI_H */
