/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The MiyovUI Authors
 *
 * miyov/ui.h -- Layer 2 framework (miyov-ui): application lifecycle,
 * framework windows with chrome presets, the retained widget tree, reactive
 * signals, the keyboard focus ring and the shortcut router.
 *
 * miyov-ui is built only on the public Layer 1 headers (window, render,
 * text, layout, a11y): it has no access to their internals, exactly like
 * miyov-pro and third-party plugins.
 *
 *     mv_app *app; mv_app_create(&desc, &app);
 *     mv_ui_window *win; mv_ui_window_create(app, &wdesc, &win);
 *     mv_widget *ok; mv_widget_create(mv_ui_window_root(win), MV_WIDGET_BUTTON, &ok);
 *     mv_widget_set_text(ok, "OK");
 *     mv_widget_connect(ok, MV_WIDGET_EVENT_ACTIVATE, on_ok, NULL, NULL);
 *     mv_ui_window_show(win);
 *     return mv_app_run(app);  // blocks in the OS between frames (0% idle CPU)
 *
 * Frames are scheduled automatically: a change to a widget (text, value,
 * hover, focus, layout) invalidates only the rectangles that changed
 * (mv_window_invalidate_rect), and mv_app_run() sleeps in mv_wait_events()
 * until there is input or damage. One second after the last frame it trims
 * renderer and glyph caches, so an idle app returns to the idle budget
 * (< 20 MB private working set, 0% CPU, at most 1 wakeup per second).
 *
 * Every widget publishes its accessibility node (miyov-a11y / AccessKit:
 * UI Automation on Windows, AT-SPI on Linux) and is reachable with the
 * keyboard: Tab and Shift+Tab move through the focus ring; Space and Enter
 * activate; arrows, Home/End and Page Up/Down change values and selections;
 * Escape closes menus and dialogs; Shift+F10 opens a widget's context menu.
 *
 * Threading: everything here runs on the UI thread (the thread that calls
 * mv_app_run), except functions marked "Thread-safe".
 */
#ifndef MIYOV_UI_H
#define MIYOV_UI_H

#include "miyov/base.h"
#include "miyov/window.h"
#include "miyov/desktop.h"
#include "miyov/render.h"
#include "miyov/text.h"
#include "miyov/layout.h"
#include "miyov/a11y.h"
#include "miyov/print.h"
#include "miyov/i18n.h"

#if defined(MV_STATIC)
#  define MV_UI_API
#elif defined(MV_BUILDING_UI)
#  define MV_UI_API MV_DLL_EXPORT
#else
#  define MV_UI_API MV_DLL_IMPORT
#endif

typedef struct mv_app mv_app;             /* Framework application. */
typedef struct mv_widget mv_widget;       /* Retained widget instance. */
typedef struct mv_ui_window mv_ui_window; /* Framework window (chrome + widget tree). */
typedef struct mv_signal mv_signal;       /* Reactive value. */

/* Non-zero handle for a registered widget class (mv_register_widget_class
 * in miyov.h). */
typedef uint32_t mv_widget_class_id;

/* ========================================================================= */
/* Application                                                               */
/* ========================================================================= */

typedef struct mv_app_desc {
    uint32_t struct_size; /* sizeof(mv_app_desc) */
    const char *name;     /* UTF-8 application name */
    uint32_t chrome;      /* default enum mv_chrome_preset for new windows */
    const char *theme;    /* registered theme name; NULL or "" = automatic:
                             the built-in theme that matches each window's
                             chrome preset and the color scheme */
} mv_app_desc;

enum mv_color_scheme {
    MV_COLOR_SCHEME_LIGHT = 0,
    MV_COLOR_SCHEME_DARK = 1
};

/* Built-in themes, registered through mv_register_theme like any plugin
 * theme: "macos-light", "macos-dark", "win11-light", "win11-dark",
 * "linux-light", "linux-dark". Tokens every theme should define (colors
 * unless noted): window.background, surface, surface.border, text,
 * text.secondary, text.disabled, accent, accent.text, control.background,
 * control.hover, control.pressed, control.border, control.radius (number),
 * focus.ring, selection, selection.text, titlebar.background,
 * titlebar.text, titlebar.inactive, titlebar.height (number), caption.hover,
 * caption.close.hover, overlay, shadow, font.size (number). Missing tokens
 * fall back to the matching built-in theme. */

/* Run on the UI thread from mv_app_post or a timer. */
typedef void (*mv_app_task_fn)(mv_app *app, void *userdata);
/* A keyboard shortcut fired. Return true when handled. */
typedef bool (*mv_shortcut_fn)(mv_ui_window *window, uint32_t shortcut_id, void *userdata);

MV_EXTERN_C_BEGIN

MV_UI_API mv_result mv_app_create(const mv_app_desc *desc, mv_app **out_app);
/* Destroys every window the app still has. */
MV_UI_API void mv_app_destroy(mv_app *app);

/*
 * Run the framework loop until mv_app_quit() is called or every window is
 * closed. Lays out, paints only damaged rectangles, publishes
 * accessibility updates, then blocks in mv_wait_events() until input,
 * damage, a posted task or a timer (0% idle CPU). Returns the exit code
 * passed to mv_app_quit(), or 0.
 */
MV_UI_API int32_t mv_app_run(mv_app *app);

/*
 * One turn of mv_app_run() for a loop you own: run tasks and timers that are
 * due, lay out and paint, then wait for events, but for `timeout_ms` at most
 * (0: only handle what is pending; MV_WAIT_FOREVER: as mv_app_run waits) and
 * dispatch them. Returns true to go on, false when mv_app_run() would have
 * returned; `out_exit_code` (optional) then receives the exit code. For
 * running the framework inside another event loop, such as Python's asyncio.
 */
MV_UI_API bool mv_app_step(mv_app *app, uint32_t timeout_ms, int32_t *out_exit_code);

/* Request the loop to exit. Thread-safe. */
MV_UI_API void mv_app_quit(mv_app *app, int32_t exit_code);

/* Themes switch at runtime: every window repaints with the new tokens. */
MV_UI_API mv_result mv_app_set_theme(mv_app *app, const char *theme_name);
MV_UI_API const char *mv_app_get_theme(const mv_app *app);
MV_UI_API mv_result mv_app_set_color_scheme(mv_app *app, uint32_t scheme);
MV_UI_API uint32_t mv_app_get_color_scheme(const mv_app *app);

/* The text context the framework shapes with: register application fonts
 * here (mv_font_register_file / _memory). */
MV_UI_API mv_text_context *mv_app_text_context(mv_app *app);
/* UTF-8 font fallback chain for widget text, e.g. "Inter, sans-serif".
 * NULL or "" selects the platform's UI font (Segoe UI on Windows, Cantarell /
 * Ubuntu / Noto Sans on Linux), the same for every chrome preset, so
 * switching presets never reflows text. */
MV_UI_API mv_result mv_app_set_font_family(mv_app *app, const char *family_chain);

/* Run `task` once on the UI thread, soon. Thread-safe: the way for worker
 * threads to update signals and widgets. */
MV_UI_API mv_result mv_app_post(mv_app *app, mv_app_task_fn task, void *userdata);

/* Run `task` on the UI thread after `delay_ms`, and then every
 * `interval_ms` if that is non-zero. The loop sleeps until the next timer
 * is due; no timer means no wakeups. Returns its id in *out_timer_id. */
MV_UI_API mv_result mv_app_add_timer(mv_app *app, uint32_t delay_ms, uint32_t interval_ms,
                                     mv_app_task_fn task, void *userdata,
                                     uint32_t *out_timer_id);
MV_UI_API mv_result mv_app_remove_timer(mv_app *app, uint32_t timer_id);

/* Application-wide shortcut, checked in every window after the focused
 * widget and the window's own shortcuts. `key` is an enum mv_key,
 * `modifiers` the exact enum mv_modifier_flags. */
MV_UI_API mv_result mv_app_add_shortcut(mv_app *app, uint32_t key, uint32_t modifiers,
                                        mv_shortcut_fn callback, void *userdata,
                                        uint32_t *out_shortcut_id);
MV_UI_API mv_result mv_app_remove_shortcut(mv_app *app, uint32_t shortcut_id);

/* Coalesce signal notifications: between begin and end, signals record
 * changes and subscribers, computed signals and bound widgets update once
 * at the outermost end. */
MV_UI_API void mv_app_batch_begin(mv_app *app);
MV_UI_API void mv_app_batch_end(mv_app *app);

MV_EXTERN_C_END

/* ========================================================================= */
/* Windows                                                                   */
/* ========================================================================= */

/* mv_ui_window_desc.chrome value: use the app's default preset. */
#define MV_CHROME_APP_DEFAULT 0xFFFFFFFFU

typedef struct mv_ui_window_desc {
    uint32_t struct_size; /* sizeof(mv_ui_window_desc) */
    const char *title;    /* UTF-8, may be NULL */
    int32_t width;        /* logical pixels, > 0 */
    int32_t height;       /* logical pixels, > 0 */
    /* Extra enum mv_window_flags: MV_WINDOW_RESIZABLE, MV_WINDOW_HIDDEN,
     * MV_WINDOW_TRANSPARENT. The MACOS, WIN11 and LINUX presets always get
     * a borderless window with rounded corners and a shadow. */
    uint32_t flags;
    uint32_t chrome; /* enum mv_chrome_preset or MV_CHROME_APP_DEFAULT */
} mv_ui_window_desc;

/* Timing of the frames a window painted (steady clock, nanoseconds). */
typedef struct mv_ui_frame_stats {
    uint32_t struct_size;       /* sizeof(mv_ui_frame_stats) */
    uint32_t last_widgets_painted;
    uint64_t frames;            /* frames presented */
    double last_frame_ms;       /* layout + paint + present of the last frame */
    double worst_frame_ms;      /* since creation or the last reset */
    double last_layout_ms;
    uint64_t last_present_ns;   /* when the last frame was presented */
    uint64_t last_input_ns;     /* when the last input event was handled */
    mv_irect last_damage;       /* physical pixels */
} mv_ui_frame_stats;

MV_EXTERN_C_BEGIN

/* Creates the OS window, its canvas, its accessibility tree and a root
 * column widget. The OS window is created hidden so the accessibility tree
 * can attach first (UI Automation needs that), then shown, unless
 * desc->flags has MV_WINDOW_HIDDEN (then call mv_ui_window_show). */
MV_UI_API mv_result mv_ui_window_create(mv_app *app, const mv_ui_window_desc *desc,
                                        mv_ui_window **out_window);
/* Also called for every window by mv_app_destroy. */
MV_UI_API void mv_ui_window_destroy(mv_ui_window *window);
MV_UI_API mv_result mv_ui_window_show(mv_ui_window *window);
MV_UI_API mv_app *mv_ui_window_app(const mv_ui_window *window);

/* The content root: a column (flex) widget filling the window below the
 * title bar. Owned by the window. */
MV_UI_API mv_widget *mv_ui_window_root(mv_ui_window *window);

/* Switch the chrome preset at runtime (title bar, caption buttons, drag
 * regions and, with an automatic theme, the theme tokens). Takes effect on
 * the next frame; MACOS, WIN11 and LINUX switch instantly among
 * themselves. */
MV_UI_API mv_result mv_ui_window_set_chrome(mv_ui_window *window, uint32_t chrome);
MV_UI_API uint32_t mv_ui_window_get_chrome(const mv_ui_window *window);
MV_UI_API mv_result mv_ui_window_set_title(mv_ui_window *window, const char *title_utf8);
/* Name of the theme in effect for this window (automatic or the app's). */
MV_UI_API const char *mv_ui_window_theme(const mv_ui_window *window);

/* Focused widget (NULL when none). */
MV_UI_API mv_widget *mv_ui_window_get_focus(const mv_ui_window *window);
/* Move focus to the next (or previous) widget of the focus ring, as Tab and
 * Shift+Tab do. Inside an open dialog or menu the ring is its widgets. */
MV_UI_API mv_result mv_ui_window_focus_next(mv_ui_window *window, bool backward);

/* Window shortcut, checked after the focused widget. */
MV_UI_API mv_result mv_ui_window_add_shortcut(mv_ui_window *window, uint32_t key,
                                              uint32_t modifiers, mv_shortcut_fn callback,
                                              void *userdata, uint32_t *out_shortcut_id);
MV_UI_API mv_result mv_ui_window_remove_shortcut(mv_ui_window *window, uint32_t shortcut_id);

/* Handle `event` as if the OS had sent it to this window (its `window`
 * field is ignored): tests, automation, and embedding the framework in a
 * caller-owned loop. Returns true if a widget or shortcut consumed it. */
MV_UI_API bool mv_ui_window_dispatch_event(mv_ui_window *window, const mv_event *event);

/* Lay out and paint pending damage now instead of waiting for the loop
 * (benchmarks, tests, screenshots). MV_OK when nothing was pending. */
MV_UI_API mv_result mv_ui_window_update(mv_ui_window *window);

MV_UI_API mv_result mv_ui_window_get_frame_stats(const mv_ui_window *window,
                                                 mv_ui_frame_stats *out_stats);
MV_UI_API void mv_ui_window_reset_frame_stats(mv_ui_window *window);

/* Layer 1 objects behind the window, for library-mode drawing, pixel
 * readback in tests and assistive-technology checks. Owned by the window. */
MV_UI_API mv_window *mv_ui_window_native(const mv_ui_window *window);
MV_UI_API mv_canvas *mv_ui_window_canvas(const mv_ui_window *window);
MV_UI_API mv_a11y_tree *mv_ui_window_a11y_tree(const mv_ui_window *window);

MV_EXTERN_C_END

/* ========================================================================= */
/* Widgets                                                                   */
/* ========================================================================= */

enum mv_widget_kind {
    MV_WIDGET_CUSTOM = 0,       /* a registered widget class (plugin) */
    MV_WIDGET_COLUMN = 1,       /* container, children top to bottom */
    MV_WIDGET_ROW = 2,          /* container, children left to right */
    MV_WIDGET_BUTTON = 3,       /* text; EVENT_ACTIVATE */
    MV_WIDGET_LABEL = 4,        /* wrapped text */
    MV_WIDGET_TEXT_INPUT = 5,   /* single line: caret, selection, clipboard,
                                   undo/redo, IME; text; EVENT_CHANGE, EVENT_SUBMIT */
    MV_WIDGET_SCROLL_VIEW = 6,  /* column whose content scrolls; value = offset */
    MV_WIDGET_LIST_VIEW = 7,    /* virtualized rows (mv_list_view_set_source);
                                   value = selected row or -1; EVENT_ACTIVATE */
    MV_WIDGET_CHECKBOX = 8,     /* text; value 0/1; EVENT_CHANGE */
    MV_WIDGET_TOGGLE = 9,       /* switch; text; value 0/1; EVENT_CHANGE */
    MV_WIDGET_SLIDER = 10,      /* value in range; EVENT_CHANGE */
    MV_WIDGET_DROPDOWN = 11,    /* items; value = selected item or -1; EVENT_CHANGE */
    MV_WIDGET_MODAL = 12,       /* dialog: text = title, children = content;
                                   mv_widget_open / mv_widget_close; EVENT_CLOSE */
    MV_WIDGET_CONTEXT_MENU = 13,/* items; EVENT_ACTIVATE with value = chosen item;
                                   EVENT_CLOSE */
    MV_WIDGET_RADIO_GROUP = 14, /* items as radio buttons; value = selected; EVENT_CHANGE */

    MV_WIDGET_TAB_VIEW = 15,    /* pages under a tab strip (mv_tab_view_add_page);
                                   value = current page; EVENT_CHANGE */
    MV_WIDGET_PROGRESS_BAR = 16,/* value in range (mv_widget_set_range,
                                   default 0..100); text = accessible name */
    MV_WIDGET_TOOLTIP = 17,     /* text shown while its parent is hovered or
                                   has keyboard focus; takes no space
                                   (or mv_widget_set_tooltip) */
    MV_WIDGET_TREE_VIEW = 18,   /* virtualized expandable nodes
                                   (mv_tree_view_add_node); value = selected
                                   node id or 0; EVENT_CHANGE, EVENT_ACTIVATE */
    MV_WIDGET_MENU_BAR = 19,    /* menus (mv_menu_bar_add_menu); F10, Alt or
                                   Alt+mnemonic open them */
    MV_WIDGET_MENU = 20,        /* popup menu: items with mnemonics, shortcuts,
                                   checks and separators (mv_menu_add_item);
                                   EVENT_ACTIVATE with value = item; EVENT_CLOSE */
    MV_WIDGET_SPIN_BOX = 21,    /* number input: value in range by step,
                                   typed or stepped; text = accessible name;
                                   EVENT_CHANGE */
    MV_WIDGET_TEXT_AREA = 22,   /* multi-line text: caret, selection,
                                   clipboard, undo/redo, IME; text; EVENT_CHANGE */
    MV_WIDGET_SPLITTER = 23,    /* its first two children with a divider
                                   between them; value = first pane's size */
    MV_WIDGET_IMAGE = 24,       /* pixels (mv_image_set_pixels); text =
                                   alternative text */
    MV_WIDGET_TABLE = 25,       /* virtualized rows of columns (mv_table_*);
                                   value = selected row or -1; EVENT_CHANGE,
                                   EVENT_ACTIVATE */
    MV_WIDGET_DATE_PICKER = 26, /* date field with a calendar popup; value =
                                   days since 1970-01-01; EVENT_CHANGE */
    MV_WIDGET_COLOR_PICKER = 27,/* color field with a palette popup; value =
                                   0xRRGGBB; EVENT_CHANGE */

    MV_WIDGET_TOOLBAR = 28,     /* a row of buttons and other controls: one Tab
                                   stop, arrows / Home / End move between its
                                   items; buttons in it are drawn flat */
    MV_WIDGET_STATUS_BAR = 29,  /* bottom bar: text = the message (a polite
                                   live region, read without moving focus),
                                   children = fields at its right end */
    MV_WIDGET_GROUP_BOX = 30,   /* framed group with a caption (text) */
    MV_WIDGET_CARD = 31,        /* raised surface with an optional title (text) */
    MV_WIDGET_EXPANDER = 32,    /* header (text) that shows or hides its
                                   children; value 0/1 = expanded; EVENT_CHANGE */
    MV_WIDGET_ACCORDION = 33,   /* its EXPANDER children, at most one open
                                   (mv_accordion_set_multiple); Up/Down/Home/
                                   End move between headers */
    MV_WIDGET_HYPERLINK = 34,   /* text link (mv_hyperlink_set_url); Enter or a
                                   click: EVENT_ACTIVATE, or opens the URL when
                                   nothing is connected */
    MV_WIDGET_SPINNER = 35,     /* busy indicator, spinning while shown with
                                   value != 0 (default 1); text = accessible
                                   name */
    MV_WIDGET_TOAST = 36,       /* transient message over the window bottom
                                   (mv_toast_show); a live region; EVENT_ACTIVATE
                                   (its action), EVENT_CLOSE */
    MV_WIDGET_SEPARATOR = 37,   /* a line: vertical in a row or toolbar,
                                   horizontal elsewhere */
    MV_WIDGET_COMBO_BOX = 38,   /* editable text with suggestions (items)
                                   filtered as you type; text; value = the
                                   item the text matches or -1; EVENT_CHANGE
                                   (text), EVENT_SUBMIT */
    MV_WIDGET_CALENDAR = 39     /* month grid; value = days since 1970-01-01;
                                   EVENT_CHANGE, EVENT_ACTIVATE (Enter, double click) */
};

/* Another name for MV_WIDGET_SPIN_BOX. */
#define MV_WIDGET_NUMBER_INPUT MV_WIDGET_SPIN_BOX

/* Notifications (mv_widget_connect). */
enum mv_widget_event {
    MV_WIDGET_EVENT_ACTIVATE = 0, /* button pressed, row or menu item chosen */
    MV_WIDGET_EVENT_CHANGE = 1,   /* value or text changed by the user or code */
    MV_WIDGET_EVENT_SUBMIT = 2,   /* Enter in a text input */
    MV_WIDGET_EVENT_CLOSE = 3,    /* dialog or menu closed */
    MV_WIDGET_EVENT_FOCUS = 4,    /* gained or lost keyboard focus */
    MV_WIDGET_EVENT_DOCK = 5,     /* popped out into its own window or docked
                                  back (mv_widget_popout_window tells which) */
    MV_WIDGET_EVENT_SELECT = 6    /* a model-bound view selected another row
                                  (mv_widget_get_model_row) */
};

/* Properties that can be bound to signals (mv_widget_bind). */
enum mv_widget_property {
    MV_WIDGET_PROP_TEXT = 0,    /* text signal; two-way for TEXT_INPUT */
    MV_WIDGET_PROP_VALUE = 1,   /* number signal; two-way for interactive widgets */
    MV_WIDGET_PROP_ENABLED = 2, /* number signal: non-zero = enabled */
    MV_WIDGET_PROP_VISIBLE = 3, /* number signal: non-zero = visible */
    MV_WIDGET_PROP_OPACITY = 4  /* number signal 0..1 (mv_widget_set_opacity) */
};

typedef void (*mv_widget_fn)(mv_widget *widget, uint32_t event, void *userdata);

/* Row text for a virtualized list: write row `index` as UTF-8 into
 * `buffer` (NUL-terminated) and return its length, snprintf style. Called
 * only for rows on screen (and for the a11y nodes of those rows). */
typedef size_t (*mv_list_text_fn)(size_t index, char *buffer, size_t buffer_size,
                                  void *userdata);

MV_EXTERN_C_BEGIN

/* Create a widget as the last child of `parent`. MODAL, CONTEXT_MENU,
 * MENU and TOOLTIP are overlays: they are owned by `parent` but take no
 * space in its layout. */
MV_UI_API mv_result mv_widget_create(mv_widget *parent, uint32_t kind, mv_widget **out_widget);
/* Create an instance of a registered widget class; its vtable's create,
 * measure, arrange, paint, handle_event and build_a11y are called. */
MV_UI_API mv_result mv_widget_create_custom(mv_widget *parent, mv_widget_class_id class_id,
                                            mv_widget **out_widget);
/* Destroys the widget and its children (the window root cannot be
 * destroyed). */
MV_UI_API void mv_widget_destroy(mv_widget *widget);

MV_UI_API uint32_t mv_widget_get_kind(const mv_widget *widget);
MV_UI_API mv_ui_window *mv_widget_window(const mv_widget *widget);
MV_UI_API mv_widget *mv_widget_parent(const mv_widget *widget);
MV_UI_API size_t mv_widget_child_count(const mv_widget *widget);
MV_UI_API mv_widget *mv_widget_child_at(const mv_widget *widget, size_t index);
/* A custom widget's instance (what its class's create returned). */
MV_UI_API void *mv_widget_custom_instance(const mv_widget *widget);

/* Text of a button, label, checkbox, toggle, text input or dialog title. */
MV_UI_API mv_result mv_widget_set_text(mv_widget *widget, const char *text_utf8);
MV_UI_API size_t mv_widget_get_text(const mv_widget *widget, char *buffer, size_t buffer_size);
/* Hint shown in an empty text input (also its accessible description). */
MV_UI_API mv_result mv_widget_set_placeholder(mv_widget *widget, const char *text_utf8);

/* Numeric state: checkbox/toggle 0 or 1, slider value, selected index of a
 * list, dropdown or radio group (-1 = none), scroll offset of a scroll
 * view. Clamped to the widget's range. EVENT_CHANGE fires when it changes. */
MV_UI_API mv_result mv_widget_set_value(mv_widget *widget, double value);
MV_UI_API double mv_widget_get_value(const mv_widget *widget);
/* Range of a slider, spin box or progress bar; step 0 = continuous (keys
 * move by 1/100 of the range). A spin box shows as many decimals as its
 * step has (step 0.25: "1.25"). */
MV_UI_API mv_result mv_widget_set_range(mv_widget *widget, double min, double max, double step);

/* Items of a dropdown, radio group, context menu or combo box. */
MV_UI_API mv_result mv_widget_add_item(mv_widget *widget, const char *text_utf8);
MV_UI_API mv_result mv_widget_clear_items(mv_widget *widget);
MV_UI_API size_t mv_widget_item_count(const mv_widget *widget);

MV_UI_API mv_result mv_widget_set_enabled(mv_widget *widget, bool enabled);
MV_UI_API bool mv_widget_is_enabled(const mv_widget *widget);
MV_UI_API mv_result mv_widget_set_visible(mv_widget *widget, bool visible);
MV_UI_API bool mv_widget_is_visible(const mv_widget *widget);

/* Layout (miyov-layout flexbox/grid style of the widget's node). */
MV_UI_API mv_result mv_widget_set_layout_style(mv_widget *widget, const mv_layout_style *style);
MV_UI_API mv_result mv_widget_get_layout_style(const mv_widget *widget, mv_layout_style *out_style);
/* Convenience: fixed width and/or height in logical pixels (<= 0 = auto). */
MV_UI_API mv_result mv_widget_set_size(mv_widget *widget, float width, float height);
/* Final bounds in logical window coordinates, after the last layout. */
MV_UI_API mv_result mv_widget_get_frame(const mv_widget *widget, mv_rect *out_frame);

/* Accessible name when the visible text is not enough (sliders, inputs,
 * icon buttons). NULL restores the visible text. */
MV_UI_API mv_result mv_widget_set_accessible_label(mv_widget *widget, const char *label_utf8);
MV_UI_API mv_a11y_node *mv_widget_a11y_node(const mv_widget *widget);

/* Repaint the widget (custom widgets call this when their look changes),
 * or measure and lay it out again (when its size may have changed). */
MV_UI_API mv_result mv_widget_invalidate(mv_widget *widget);
MV_UI_API mv_result mv_widget_invalidate_layout(mv_widget *widget);

MV_UI_API mv_result mv_widget_focus(mv_widget *widget);
MV_UI_API bool mv_widget_has_focus(const mv_widget *widget);

/* Open or close a MODAL, CONTEXT_MENU, MENU, DROPDOWN, DATE_PICKER,
 * COLOR_PICKER or TOOLTIP. `at` positions a context menu or menu (logical
 * window coordinates; NULL = at the focused widget). */
MV_UI_API mv_result mv_widget_open(mv_widget *widget, const mv_point *at);
MV_UI_API mv_result mv_widget_close(mv_widget *widget);
MV_UI_API bool mv_widget_is_open(const mv_widget *widget);

/* Right click or Shift+F10 on `widget` opens `menu` (a CONTEXT_MENU or
 * MENU widget; NULL removes it). */
MV_UI_API mv_result mv_widget_set_context_menu(mv_widget *widget, mv_widget *menu);

MV_UI_API mv_result mv_widget_connect(mv_widget *widget, uint32_t event, mv_widget_fn callback,
                                      void *userdata, uint32_t *out_connection_id);
MV_UI_API mv_result mv_widget_disconnect(mv_widget *widget, uint32_t connection_id);

/* Bind a widget property to a signal (NULL unbinds). The widget follows
 * the signal; interactive widgets also write user changes back. */
MV_UI_API mv_result mv_widget_bind(mv_widget *widget, uint32_t property, mv_signal *signal);

/* ListView: `row_count` rows whose text comes from `text_fn`. Only the rows
 * on screen are shaped, painted and published to assistive technology
 * (each with its position, "5 of 10000"). */
MV_UI_API mv_result mv_list_view_set_source(mv_widget *list, size_t row_count,
                                            mv_list_text_fn text_fn, void *userdata);
MV_UI_API mv_result mv_list_view_scroll_to(mv_widget *list, size_t row);

/* Scroll a widget's ScrollView / ListView ancestors so it is visible. */
MV_UI_API mv_result mv_widget_scroll_into_view(mv_widget *widget);

MV_EXTERN_C_END

/* ========================================================================= */
/* Tooltips, tabs, trees, menus, images, tables and pickers                  */
/* ========================================================================= */

/* Cell text for a virtualized table, like mv_list_text_fn. */
typedef size_t (*mv_table_text_fn)(size_t row, size_t column, char *buffer, size_t buffer_size,
                                   void *userdata);

/* Flags of a menu item (mv_menu_add_item). */
enum mv_menu_item_flags {
    MV_MENU_ITEM_DISABLED = 1U << 0,
    MV_MENU_ITEM_CHECKABLE = 1U << 1, /* a check mark toggles when chosen */
    MV_MENU_ITEM_CHECKED = 1U << 2
};

/* How an image fills its widget (mv_image_set_fit). */
enum mv_image_fit {
    MV_IMAGE_FIT_CONTAIN = 0, /* whole image, aspect kept (default) */
    MV_IMAGE_FIT_COVER = 1,   /* fills the widget, aspect kept, edges cropped */
    MV_IMAGE_FIT_STRETCH = 2, /* fills the widget, aspect not kept */
    MV_IMAGE_FIT_NONE = 3     /* natural size (1 image pixel = 1 logical
                                 pixel), centered and cropped */
};

MV_EXTERN_C_BEGIN

/* Tooltip: create, change or (NULL or "") remove the TOOLTIP child of
 * `widget`. Tooltips appear half a second after the pointer rests on the
 * widget, at once when it gets keyboard focus, and close on Escape. Their
 * text is also the widget's accessible description. */
MV_UI_API mv_result mv_widget_set_tooltip(mv_widget *widget, const char *text_utf8);

/* TabView: append a page (a COLUMN widget owned by the tab view) whose tab
 * shows `title_utf8`. Rename a tab with mv_widget_set_text(page). Only the
 * current page is laid out, painted and reachable with Tab.
 * Keys: Left/Right/Home/End on the tab strip, Ctrl+Tab / Ctrl+Shift+Tab
 * and Ctrl+PageDown / Ctrl+PageUp from anywhere inside the view. */
MV_UI_API mv_result mv_tab_view_add_page(mv_widget *tabs, const char *title_utf8, mv_widget **out_page);

/* TreeView. Node ids are never 0 and never reused by a tree. `parent_id`
 * 0 adds a top-level node. Only the rows on screen are shaped, painted
 * and published to assistive technology (as TREE_ITEMs with their level
 * and their place among their siblings). Keys: Up/Down, Page Up/Down,
 * Home/End, Right expands or goes to the first child, Left collapses or
 * goes to the parent, * expands all siblings, Enter activates. */
MV_UI_API mv_result mv_tree_view_add_node(mv_widget *tree, uint32_t parent_id, const char *text_utf8,
                                          uint32_t *out_id);
/* Removes the node and its descendants. */
MV_UI_API mv_result mv_tree_view_remove_node(mv_widget *tree, uint32_t id);
MV_UI_API mv_result mv_tree_view_clear(mv_widget *tree);
MV_UI_API mv_result mv_tree_view_set_node_text(mv_widget *tree, uint32_t id, const char *text_utf8);
MV_UI_API size_t mv_tree_view_get_node_text(const mv_widget *tree, uint32_t id, char *buffer,
                                            size_t buffer_size);
MV_UI_API mv_result mv_tree_view_set_expanded(mv_widget *tree, uint32_t id, bool expanded);
MV_UI_API bool mv_tree_view_is_expanded(const mv_widget *tree, uint32_t id);
MV_UI_API size_t mv_tree_view_node_count(const mv_widget *tree);
/* Expands the node's ancestors and scrolls it into view. */
MV_UI_API mv_result mv_tree_view_scroll_to(mv_widget *tree, uint32_t id);

/* MenuBar and Menu. "&File" shows "File" with F as its mnemonic: Alt+F
 * opens the menu from anywhere in the window, F picks the item while its
 * menu is open. mv_menu_bar_add_menu returns a MENU widget owned by the
 * bar. A non-zero `key` (enum mv_key) with `modifiers` is the item's
 * shortcut: it chooses the item from anywhere in the window (after the
 * focused widget, like window shortcuts) and is shown at the right of the
 * item. `out_index` (optional) receives the item's index, which
 * EVENT_ACTIVATE reports as the menu's value; separators take an index too. */
MV_UI_API mv_result mv_menu_bar_add_menu(mv_widget *bar, const char *title_utf8, mv_widget **out_menu);
MV_UI_API mv_result mv_menu_add_item(mv_widget *menu, const char *text_utf8, uint32_t key, uint32_t modifiers,
                                     uint32_t flags, uint32_t *out_index);
MV_UI_API mv_result mv_menu_add_separator(mv_widget *menu, uint32_t *out_index);
MV_UI_API mv_result mv_menu_set_item_enabled(mv_widget *menu, uint32_t index, bool enabled);
MV_UI_API mv_result mv_menu_set_item_checked(mv_widget *menu, uint32_t index, bool checked);
MV_UI_API bool mv_menu_is_item_checked(const mv_widget *menu, uint32_t index);

/* Splitter: false (default) puts the panes side by side, true one above
 * the other. The divider moves with the pointer, or with the arrow keys
 * (Shift: 1 px), Home/End and Enter (collapse / restore the first pane)
 * while it has focus. */
MV_UI_API mv_result mv_splitter_set_vertical(mv_widget *splitter, bool vertical);

/* Image: copies `width` x `height` RGBA8 pixels (`stride` bytes per row,
 * straight alpha unless `premultiplied`). The widget's natural size is the
 * image's in logical pixels; it is resampled once per size and scale. */
MV_UI_API mv_result mv_image_set_pixels(mv_widget *image, int32_t width, int32_t height, int32_t stride,
                                        const void *pixels, bool premultiplied);
/* enum mv_image_fit. */
MV_UI_API mv_result mv_image_set_fit(mv_widget *image, uint32_t fit);

/* Table: columns, then rows whose cells come from `text_fn` (called only
 * for the rows on screen). `width` <= 0 shares the remaining width.
 * Keys: Up/Down, Page Up/Down, Home/End move the selected row, Left/Right
 * the current cell, Enter activates. */
MV_UI_API mv_result mv_table_add_column(mv_widget *table, const char *title_utf8, float width);
MV_UI_API size_t mv_table_column_count(const mv_widget *table);
MV_UI_API mv_result mv_table_set_source(mv_widget *table, size_t row_count, mv_table_text_fn text_fn,
                                        void *userdata);
MV_UI_API mv_result mv_table_scroll_to(mv_widget *table, size_t row);
/* Column of the current cell (keyboard), from 0. */
MV_UI_API size_t mv_table_current_column(const mv_widget *table);

/* DatePicker: the date as a proleptic Gregorian calendar date (month 1-12,
 * day 1-31). MV_ERROR_INVALID_ARGUMENT for dates that do not exist. A new
 * picker shows today's date. The calendar opens with Alt+Down, F4, Space or
 * Enter: arrows move a day or a week, Page Up/Down a month (Shift: a
 * year), Home/End the week's start and end, Enter picks, Escape closes. */
MV_UI_API mv_result mv_date_picker_set_date(mv_widget *picker, int32_t year, uint32_t month, uint32_t day);
MV_UI_API mv_result mv_date_picker_get_date(const mv_widget *picker, int32_t *out_year, uint32_t *out_month,
                                            uint32_t *out_day);

/* ColorPicker: the chosen color (alpha is ignored: colors are opaque).
 * Its palette opens like a date picker's calendar; arrows move in it. */
MV_UI_API mv_result mv_color_picker_set_color(mv_widget *picker, mv_color color);
MV_UI_API mv_result mv_color_picker_get_color(const mv_widget *picker, mv_color *out_color);

MV_EXTERN_C_END

/* ========================================================================= */
/* Desktop integration: windows, pop-outs, drag and drop, dialogs            */
/* ========================================================================= */

/* ---- Multiple windows -------------------------------------------------- */

/* One payload of a widget drag (copied when the drag starts). */
typedef struct mv_drag_source_desc {
    uint32_t struct_size; /* sizeof(mv_drag_source_desc) */
    /* A drag starts (the pointer moved 4 px with the button held, or
     * Ctrl+Shift+D on the focused source): fill `data` (text and/or files,
     * see mv_drag_data in window.h; the strings are copied right after the
     * call) and `*actions` (enum mv_drag_action bits). Return false to not
     * start a drag. */
    bool (*provide)(mv_widget *source, mv_drag_data *data, uint32_t *actions, void *userdata);
    /* The drag ended: `action` is what the target did, or
     * MV_DRAG_ACTION_NONE when it was cancelled or refused. May be NULL. */
    void (*finished)(mv_widget *source, uint32_t action, void *userdata);
    void *userdata;
} mv_drag_source_desc;

/* What a drop target sees. */
typedef struct mv_drop_event {
    uint32_t struct_size;   /* sizeof(mv_drop_event) */
    uint32_t type;          /* MV_EVENT_DRAG_ENTER, _DRAG_OVER, _DRAG_LEAVE, _DROP */
    mv_point position;      /* window logical coordinates (keyboard drags:
                               the target's center) */
    uint32_t formats;       /* enum mv_drag_format bits offered */
    uint32_t actions;       /* enum mv_drag_action bits the source allows */
    uint32_t modifiers;
    bool from_keyboard;     /* Ctrl+Shift+D, Tab, Enter */
    bool from_self;         /* the drag started in this process */
    mv_widget *source;      /* the source widget when it is in this app */
    /* DROP only: the payload, valid during the call. */
    const char *text;       /* NULL when the drag has no text */
    const char *const *files;
    uint32_t file_count;
} mv_drop_event;

/* Answer ENTER / OVER with the action the drop would do (one of `actions`),
 * or MV_DRAG_ACTION_NONE to refuse; the target is highlighted while it
 * accepts. The answer to DROP is the action done. */
typedef uint32_t (*mv_drop_fn)(mv_widget *target, const mv_drop_event *event, void *userdata);

MV_EXTERN_C_BEGIN

/* The app's open windows (pop-outs and built-in dialogs included), in
 * creation order. */
MV_UI_API size_t mv_app_window_count(const mv_app *app);
MV_UI_API mv_ui_window *mv_app_window_at(const mv_app *app, size_t index);
/* By default mv_app_run returns when the last window closes (unless a tray
 * icon exists). With false it keeps running until mv_app_quit. */
MV_UI_API mv_result mv_app_set_quit_on_last_window_closed(mv_app *app, bool quit);

/* An owned window stays above its owner, minimizes with it and has no
 * taskbar button of its own. NULL makes it top-level again. */
MV_UI_API mv_result mv_ui_window_set_owner(mv_ui_window *window, mv_ui_window *owner);
MV_UI_API mv_ui_window *mv_ui_window_get_owner(const mv_ui_window *window);

/* ---- Moving widgets between windows ------------------------------------ */

/*
 * Move `widget` and its subtree under `new_parent` at child position
 * `index` (SIZE_MAX or the child count: last), in the same or another
 * window of the app. Widgets, their state, signal bindings, connections and
 * accessibility nodes move with it (screen readers see the subtree leave
 * one window and appear in the other). Open menus and popups in the subtree
 * close; keyboard focus inside it follows it to the new window.
 * Overlays (MODAL, CONTEXT_MENU, MENU, TOOLTIP) and window roots cannot be
 * moved; `new_parent` must not be inside the subtree.
 */
MV_UI_API mv_result mv_widget_reparent(mv_widget *widget, mv_widget *new_parent, size_t index);

/*
 * Pop-out windows: move `widget` into a new window owned by its window
 * (desc NULL: a resizable window titled with the widget's accessible label,
 * as large as the widget). The window closes and the widget goes back to
 * its place on mv_widget_dock(), when the window's close button is used,
 * or when its owner closes. EVENT_DOCK is emitted on the widget both ways.
 */
MV_UI_API mv_result mv_widget_pop_out(mv_widget *widget, const mv_ui_window_desc *desc,
                                      mv_ui_window **out_window);
MV_UI_API mv_result mv_widget_dock(mv_widget *widget);
/* The pop-out window holding `widget`, or NULL when it is docked. */
MV_UI_API mv_ui_window *mv_widget_popout_window(const mv_widget *widget);

/* ---- Drag and drop ------------------------------------------------------ */

/*
 * Make `widget` a drag source (desc NULL: no longer one). Drags between
 * widgets of the app's windows stay inside MiyovUI; when the pointer leaves
 * the window the drag becomes an OS drag (mv_window_start_drag), so it can
 * be dropped in other apps, the file manager, or another MiyovUI window.
 * Keyboard alternative (WCAG 2.1.1): Ctrl+Shift+D on the focused source (or
 * a focused descendant) picks it up, Tab / Shift+Tab move between the drop
 * targets that accept it (in every window of the app), Enter drops and
 * Escape cancels. Screen readers follow the highlighted target.
 */
MV_UI_API mv_result mv_widget_set_drag_source(mv_widget *widget, const mv_drag_source_desc *desc);
/*
 * Make `widget` a drop target for `formats` (enum mv_drag_format bits; 0
 * removes it) from other widgets and from the OS (files from the file
 * manager, text from other apps). The nearest target under the pointer that
 * accepts gets the events and is outlined in the theme's accent color.
 */
MV_UI_API mv_result mv_widget_set_drop_target(mv_widget *widget, uint32_t formats, mv_drop_fn callback,
                                              void *userdata);
/* The drop target outlined right now in the widget's window, or NULL. */
MV_UI_API mv_widget *mv_ui_window_drop_highlight(const mv_ui_window *window);
/* Start a keyboard drag from `source` (what Ctrl+Shift+D does). */
MV_UI_API mv_result mv_widget_start_keyboard_drag(mv_widget *source);
/* True while a widget drag (pointer or keyboard) is in progress. */
MV_UI_API bool mv_app_drag_active(const mv_app *app);

/* ---- Dialogs ------------------------------------------------------------ */

/*
 * mv_file_dialog_show / mv_message_box_show (desktop.h) parented to a
 * framework window, with built-in MiyovUI dialogs where the desktop has no
 * native service (Linux without a portal, kdialog or zenity): the callback
 * then reports backend "builtin". MIYOV_DIALOG_BACKEND=builtin forces them.
 * `parent` may be NULL. The callback runs on the UI thread.
 */
MV_UI_API mv_result mv_ui_file_dialog_show(mv_app *app, mv_ui_window *parent, const mv_file_dialog_desc *desc,
                                      mv_dialog_fn callback, void *userdata);
MV_UI_API mv_result mv_ui_message_box_show(mv_app *app, mv_ui_window *parent, const mv_message_box_desc *desc,
                                      mv_dialog_fn callback, void *userdata);

MV_EXTERN_C_END

/* ========================================================================= */
/* Reactive signals                                                          */
/* ========================================================================= */

enum mv_signal_kind {
    MV_SIGNAL_NUMBER = 0,
    MV_SIGNAL_TEXT = 1
};

typedef void (*mv_signal_fn)(mv_signal *signal, void *userdata);
/* Recompute a computed signal from its dependencies: read them and call
 * mv_signal_set_number / _text on `target`. */
typedef void (*mv_signal_compute_fn)(mv_signal *target, void *userdata);

MV_EXTERN_C_BEGIN

MV_UI_API mv_result mv_signal_create_number(mv_app *app, double initial, mv_signal **out_signal);
MV_UI_API mv_result mv_signal_create_text(mv_app *app, const char *initial_utf8,
                                          mv_signal **out_signal);
/* A signal recomputed whenever one of `deps` changes (and once now). */
MV_UI_API mv_result mv_signal_create_computed(mv_app *app, uint32_t kind, mv_signal *const *deps,
                                              size_t dep_count, mv_signal_compute_fn compute,
                                              void *userdata, mv_signal **out_signal);
/* Unbinds widgets and drops subscribers. Computed signals that depend on it
 * stop updating. mv_app_destroy destroys the signals still alive. */
MV_UI_API void mv_signal_destroy(mv_signal *signal);

MV_UI_API uint32_t mv_signal_get_kind(const mv_signal *signal);
/* Setting an equal value notifies nobody. Wrong kind: MV_ERROR_INVALID_ARGUMENT. */
MV_UI_API mv_result mv_signal_set_number(mv_signal *signal, double value);
MV_UI_API double mv_signal_get_number(const mv_signal *signal);
MV_UI_API mv_result mv_signal_set_text(mv_signal *signal, const char *text_utf8);
MV_UI_API size_t mv_signal_get_text(const mv_signal *signal, char *buffer, size_t buffer_size);

MV_UI_API mv_result mv_signal_subscribe(mv_signal *signal, mv_signal_fn callback, void *userdata,
                                        uint32_t *out_subscription_id);
MV_UI_API mv_result mv_signal_unsubscribe(mv_signal *signal, uint32_t subscription_id);

MV_EXTERN_C_END

/* ========================================================================= */
/* Accordions, links, toasts, combo boxes; widget opacity and translation    */
/* ========================================================================= */

/* Completion of a COMBO_BOX (mv_combo_box_set_completion). */
enum mv_combo_completion {
    MV_COMBO_PREFIX = 0,   /* suggestions start with the text (default) */
    MV_COMBO_CONTAINS = 1, /* suggestions contain the text anywhere */
    MV_COMBO_NONE = 2      /* every item, unfiltered */
};

MV_EXTERN_C_BEGIN

/* StatusBar: the message is its text (mv_widget_set_text); its children
 * (labels, progress bars, buttons) sit at its right end. */

/* Expander: open or close with mv_widget_set_value (1 / 0) or the
 * keyboard on its header: Space, Enter, Right (open), Left (close). Its
 * content height animates (see mv_app_set_animations). */

/* Accordion: add a section (an EXPANDER owned by the accordion) titled
 * `title_utf8`; put content into it. With multiple = false (default),
 * opening one section closes the others. */
MV_UI_API mv_result mv_accordion_add_section(mv_widget *accordion, const char *title_utf8,
                                             mv_widget **out_expander);
MV_UI_API mv_result mv_accordion_set_multiple(mv_widget *accordion, bool multiple);

/* Hyperlink: the link target (published to assistive technology as its
 * URL). Activating a link with no EVENT_ACTIVATE connection opens it with
 * mv_desktop_open_url. Visited links are drawn in text.secondary. */
MV_UI_API mv_result mv_hyperlink_set_url(mv_widget *link, const char *url_utf8);
MV_UI_API size_t mv_hyperlink_get_url(const mv_widget *link, char *buffer, size_t buffer_size);

/* Toast: show `text_utf8` at the bottom of the window for `duration_ms`
 * (0 = until closed; 4000 is usual). The timer pauses while the pointer is
 * on the toast or it has focus. The text is announced at once (an
 * assertive live region when `urgent`, else polite). A toast with an
 * action (mv_toast_set_action) shows a button: F6 moves the focus to it,
 * Escape closes the toast and returns the focus, Enter runs the action
 * (EVENT_ACTIVATE, then the toast closes). EVENT_CLOSE fires however it closes. */
MV_UI_API mv_result mv_toast_show(mv_widget *toast, const char *text_utf8, uint32_t duration_ms, bool urgent);
MV_UI_API mv_result mv_toast_set_action(mv_widget *toast, const char *label_utf8);

/* ComboBox: how items are filtered while typing; the popup opens as you
 * type, with Alt+Down / F4, or the button. Up/Down move in the
 * suggestions, Enter picks one (or submits the text), Escape closes. */
MV_UI_API mv_result mv_combo_box_set_completion(mv_widget *combo, uint32_t completion);
/* Suggestions shown now (filtered), for tests and screen-reader checks. */
MV_UI_API size_t mv_combo_box_suggestion_count(const mv_widget *combo);

/* Calendar: like mv_date_picker_set_date / _get_date (which also accept a
 * CALENDAR). Keys: arrows a day or a week, Page Up/Down a month (Shift: a
 * year), Home/End the week's start and end, Enter or Space chooses. The
 * first column is the locale's first day of the week. Dates outside
 * mv_widget_set_range(min_days, max_days, 0) are disabled. */

/* ---- widget opacity and translation (used by animations) ------------- */

/* Draw the widget and its children with `opacity` (0..1, default 1).
 * At 0 the widget is still laid out and focusable; hide it to remove it. */
MV_UI_API mv_result mv_widget_set_opacity(mv_widget *widget, float opacity);
MV_UI_API float mv_widget_get_opacity(const mv_widget *widget);
/* Offset the widget's drawing from its layout position, in logical
 * pixels, without moving anything else (pointer hit testing keeps the
 * layout position: translations are for short transitions). */
MV_UI_API mv_result mv_widget_set_translation(mv_widget *widget, float dx, float dy);
MV_UI_API mv_result mv_widget_get_translation(const mv_widget *widget, float *out_dx, float *out_dy);

MV_EXTERN_C_END

/* ========================================================================= */
/* Animations and transitions                                                */
/* ========================================================================= */

/* Easing curves. CUBIC_BEZIER uses mv_animation_desc.bezier (x1 y1 x2 y2,
 * as in CSS cubic-bezier()). */
enum mv_easing {
    MV_EASE_LINEAR = 0,
    MV_EASE_IN = 1,          /* cubic-bezier(0.42, 0, 1, 1) */
    MV_EASE_OUT = 2,         /* cubic-bezier(0, 0, 0.58, 1) */
    MV_EASE_IN_OUT = 3,      /* cubic-bezier(0.42, 0, 0.58, 1) */
    MV_EASE_STANDARD = 4,    /* cubic-bezier(0.2, 0, 0, 1): Fluent / Material */
    MV_EASE_OUT_BACK = 5,    /* overshoots a little, then settles */
    MV_EASE_SPRING = 6,      /* a damped spring (critically damped by default) */
    MV_EASE_CUBIC_BEZIER = 7
};

/* What an animation drives (mv_animation_desc.property). */
enum mv_animation_property {
    MV_ANIMATE_CALLBACK = 0,    /* only on_update is called */
    MV_ANIMATE_OPACITY = 1,     /* mv_widget_set_opacity */
    MV_ANIMATE_TRANSLATE_X = 2, /* mv_widget_set_translation, x */
    MV_ANIMATE_TRANSLATE_Y = 3, /* mv_widget_set_translation, y */
    MV_ANIMATE_VALUE = 4,       /* mv_widget_set_value (sliders, progress bars) */
    MV_ANIMATE_WIDTH = 5,       /* mv_widget_set_size, width */
    MV_ANIMATE_HEIGHT = 6,      /* mv_widget_set_size, height */
    MV_ANIMATE_SIGNAL = 7       /* mv_signal_set_number on `signal` */
};

/* Enter / exit transitions (mv_widget_set_transition). */
enum mv_transition {
    MV_TRANSITION_NONE = 0,
    MV_TRANSITION_FADE = 1,
    MV_TRANSITION_SLIDE_UP = 2,    /* enters from below, fading in */
    MV_TRANSITION_SLIDE_DOWN = 3,  /* enters from above */
    MV_TRANSITION_SLIDE_LEFT = 4,  /* enters from the right */
    MV_TRANSITION_SLIDE_RIGHT = 5  /* enters from the left */
};

/* Whether animations run (mv_app_set_animations). */
enum mv_animation_mode {
    MV_ANIMATIONS_SYSTEM = 0, /* follow the desktop's "reduce motion" (default) */
    MV_ANIMATIONS_ON = 1,
    MV_ANIMATIONS_OFF = 2     /* every animation jumps to its end at once */
};

/* MV_ANIMATION_REPEAT_FOREVER for mv_animation_desc.repeat. */
#define MV_ANIMATION_REPEAT_FOREVER 0xFFFFFFFFU

typedef void (*mv_animation_fn)(mv_app *app, uint32_t animation_id, double value, void *userdata);

typedef struct mv_animation_desc {
    uint32_t struct_size;   /* sizeof(mv_animation_desc) */
    uint32_t property;      /* enum mv_animation_property */
    mv_widget *widget;      /* the widget of OPACITY ... HEIGHT */
    mv_signal *signal;      /* the number signal of SIGNAL */
    double from;            /* start value; NAN = the property's value now */
    double to;
    uint32_t duration_ms;   /* 0 = jump to `to` on the next frame */
    uint32_t delay_ms;
    uint32_t easing;        /* enum mv_easing */
    float bezier[4];        /* MV_EASE_CUBIC_BEZIER control points */
    uint32_t repeat;        /* extra runs: 0 = once, MV_ANIMATION_REPEAT_FOREVER */
    bool alternate;         /* every other run goes back from `to` to `from` */
    mv_animation_fn on_update; /* optional: every frame, with the value */
    mv_animation_fn on_finish; /* optional: once, at the end or when cancelled */
    void *userdata;
} mv_animation_desc;

/* Counts for tests and the inspector (mv_app_get_stats). */
typedef struct mv_app_stats {
    uint32_t struct_size;   /* sizeof(mv_app_stats) */
    uint32_t windows;
    uint32_t timers;        /* app timers pending, the animation clock included */
    uint32_t animations;    /* running or delayed */
    uint32_t signals;
    uint32_t models;
    uint64_t animation_frames; /* frames the animation clock has ticked */
} mv_app_stats;

MV_EXTERN_C_BEGIN

/*
 * Start an animation. All animations of an app share one frame clock (a
 * 16 ms app timer) that exists only while one is running: when the last
 * finishes or is cancelled the timer is removed, so an idle app makes no
 * wakeups. Widgets that are destroyed cancel their animations.
 * `out_animation_id` (optional) receives a non-zero id. A new animation of
 * the same widget property replaces the running one (from where it is).
 */
MV_UI_API mv_result mv_animation_start(mv_app *app, const mv_animation_desc *desc, uint32_t *out_animation_id);
/* Stop it; `finish` jumps to its end value first. on_finish runs. */
MV_UI_API mv_result mv_animation_cancel(mv_app *app, uint32_t animation_id, bool finish);
MV_UI_API bool mv_animation_is_running(const mv_app *app, uint32_t animation_id);
/* Shorthand: animate `property` of `widget` from its current value. */
MV_UI_API mv_result mv_widget_animate(mv_widget *widget, uint32_t property, double to, uint32_t duration_ms,
                                      uint32_t easing, uint32_t *out_animation_id);
/* The eased progress of `easing` at `t` in 0..1 (tests, custom drawing). */
MV_UI_API double mv_easing_apply(uint32_t easing, const float *bezier, double t);

/* Enter and exit transitions: mv_widget_set_visible(true) plays the enter
 * transition, mv_widget_set_visible(false) the exit transition before the
 * widget is hidden, mv_widget_destroy_animated the exit transition before
 * it is destroyed. MV_TRANSITION_NONE (default) changes at once. */
MV_UI_API mv_result mv_widget_set_transition(mv_widget *widget, uint32_t transition, uint32_t duration_ms,
                                             uint32_t easing);
MV_UI_API mv_result mv_widget_destroy_animated(mv_widget *widget);

MV_UI_API mv_result mv_app_set_animations(mv_app *app, uint32_t mode);
/* Whether animations run now (the mode, and the desktop for SYSTEM). */
MV_UI_API bool mv_app_animations_enabled(const mv_app *app);
MV_UI_API mv_result mv_app_get_stats(const mv_app *app, mv_app_stats *out_stats);

MV_EXTERN_C_END

/* ========================================================================= */
/* Theming: accent colors, fonts and styles                                  */
/* ========================================================================= */

/* What the app takes from the desktop (mv_app_set_follow_system). */
enum mv_follow_system_flags {
    MV_FOLLOW_ACCENT = 1U << 0,       /* the accent color (default on) */
    MV_FOLLOW_COLOR_SCHEME = 1U << 1, /* light / dark (default off: the app
                                         picks with mv_app_set_color_scheme) */
    MV_FOLLOW_REDUCED_MOTION = 1U << 2 /* MV_ANIMATIONS_SYSTEM (default on) */
};

typedef struct mv_style mv_style; /* named token overrides */

MV_EXTERN_C_BEGIN

/* The desktop settings the app follows; default MV_FOLLOW_ACCENT |
 * MV_FOLLOW_REDUCED_MOTION. Changes are picked up live
 * (mv_desktop_watch_appearance). mv_app_set_color_scheme turns
 * MV_FOLLOW_COLOR_SCHEME off. */
MV_UI_API mv_result mv_app_set_follow_system(mv_app *app, uint32_t flags);
MV_UI_API uint32_t mv_app_get_follow_system(const mv_app *app);

/* Accent color for every theme: buttons' and toggles' fill, selection,
 * focus ring and links are derived from it (accent.text picked for
 * contrast). NULL returns to the desktop's accent (MV_FOLLOW_ACCENT) or
 * the theme's own. */
MV_UI_API mv_result mv_app_set_accent_color(mv_app *app, const mv_color *accent);
/* The accent in effect now. */
MV_UI_API mv_color mv_app_get_accent_color(const mv_app *app);

/* Font size of widget text in logical pixels (0 = the theme's,
 * font.size); with mv_app_set_font_family the app's font. */
MV_UI_API mv_result mv_app_set_font_size(mv_app *app, float size);

/*
 * A style: theme token overrides under a name, applied to widgets with
 * mv_widget_set_style_name and inherited by their descendants (the nearest
 * styled ancestor wins). Tokens are the theme's (ui.h, "Built-in themes"):
 * colors ("accent", "control.background", "text"...), numbers
 * ("control.radius", "font.size"), plus "font.family" (mv_style_set_font).
 * A style may be based on another (`base_name`, NULL for none), whose
 * tokens it extends. Owned by the app; mv_app_destroy frees them.
 * MV_ERROR_ALREADY_EXISTS if the name is taken.
 */
MV_UI_API mv_result mv_style_create(mv_app *app, const char *name, const char *base_name, mv_style **out_style);
MV_UI_API mv_style *mv_style_find(const mv_app *app, const char *name);
MV_UI_API mv_result mv_style_set_color(mv_style *style, const char *token, mv_color color);
MV_UI_API mv_result mv_style_set_number(mv_style *style, const char *token, float value);
/* `family_chain` NULL keeps the family, `size` <= 0 the size; `weight`
 * 0 keeps the weight (enum mv_font_weight otherwise). */
MV_UI_API mv_result mv_style_set_font(mv_style *style, const char *family_chain, float size, uint32_t weight);
/* NULL or "" removes the widget's style. Every widget using a style
 * repaints when the style changes. */
MV_UI_API mv_result mv_widget_set_style_name(mv_widget *widget, const char *style_name);
MV_UI_API size_t mv_widget_get_style_name(const mv_widget *widget, char *buffer, size_t buffer_size);
/* A resolved token of the widget (its style chain, then its window's
 * theme), for tests and custom widgets. MV_ERROR_NOT_FOUND if unknown. */
MV_UI_API mv_result mv_widget_get_theme_color(const mv_widget *widget, const char *token, mv_color *out_color);
MV_UI_API mv_result mv_widget_get_theme_number(const mv_widget *widget, const char *token, float *out_value);

MV_EXTERN_C_END

/* ========================================================================= */
/* Model / view data binding                                                 */
/* ========================================================================= */

/*
 * A model is a table of rows with text cells, optionally nested (rows have
 * a parent row: a tree). Rows have ids (non-zero, never reused by a model)
 * that views keep across sorting and filtering. Views bound with
 * mv_widget_set_model follow every change:
 *
 *   LIST_VIEW            top-level rows, the display column
 *   TABLE                top-level rows, a column per model column
 *                        (columns added from the model's titles if the
 *                        table has none)
 *   TREE_VIEW            the whole tree, the display column
 *   DROPDOWN, COMBO_BOX  top-level rows as items
 *
 * On top of the reactive signals: a filter can follow a text signal (the
 * views update as it changes), and mv_model_count_signal gives a number
 * signal of the rows that pass the filter, to bind to a label or compute
 * from. A view's selection is reported as a row id (mv_widget_get_model_row,
 * EVENT_SELECT) and can be bound two-way to a number signal holding a row id
 * (mv_widget_bind_model_row).
 */

typedef struct mv_model mv_model;

enum mv_model_change {
    MV_MODEL_ROWS_INSERTED = 0,
    MV_MODEL_ROWS_REMOVED = 1,
    MV_MODEL_CELLS_CHANGED = 2,
    MV_MODEL_RESET = 3 /* sorted, filtered, cleared: read everything again */
};

/* Model changes (mv_model_subscribe): `row_id` is the row inserted,
 * removed or changed (0 for RESET). */
typedef void (*mv_model_fn)(mv_model *model, uint32_t change, uint32_t row_id, void *userdata);

MV_EXTERN_C_BEGIN

MV_UI_API mv_result mv_model_create(mv_app *app, uint32_t column_count, mv_model **out_model);
/* Unbinds every view. mv_app_destroy destroys the models still alive. */
MV_UI_API void mv_model_destroy(mv_model *model);
MV_UI_API uint32_t mv_model_column_count(const mv_model *model);
MV_UI_API mv_result mv_model_set_column_title(mv_model *model, uint32_t column, const char *title_utf8);
/* The column lists, trees and dropdowns show (default 0). */
MV_UI_API mv_result mv_model_set_display_column(mv_model *model, uint32_t column);

/* Insert a row under `parent_id` (0 = top level) before child position
 * `index` (SIZE_MAX = last), with `cell_count` cells (missing cells are
 * empty). `out_row_id` (optional) receives its id. */
MV_UI_API mv_result mv_model_insert_row(mv_model *model, uint32_t parent_id, size_t index,
                                        const char *const *cells_utf8, uint32_t cell_count, uint32_t *out_row_id);
/* Removes the row and its descendants. */
MV_UI_API mv_result mv_model_remove_row(mv_model *model, uint32_t row_id);
MV_UI_API mv_result mv_model_clear(mv_model *model);
MV_UI_API mv_result mv_model_set_cell(mv_model *model, uint32_t row_id, uint32_t column, const char *text_utf8);
MV_UI_API size_t mv_model_get_cell(const mv_model *model, uint32_t row_id, uint32_t column, char *buffer,
                                   size_t buffer_size);
/* Children of `parent_id` (0 = top level) in model order, unfiltered. */
MV_UI_API size_t mv_model_child_count(const mv_model *model, uint32_t parent_id);
MV_UI_API uint32_t mv_model_child_at(const mv_model *model, uint32_t parent_id, size_t index);
MV_UI_API uint32_t mv_model_parent(const mv_model *model, uint32_t row_id);
MV_UI_API bool mv_model_contains(const mv_model *model, uint32_t row_id);

/* Order the rows (every level) by `column`: numbers by value, other text
 * by the app locale's alphabetical order ignoring case; ties keep their
 * order. `column` < 0 restores insertion order. Views keep their selected
 * row. */
MV_UI_API mv_result mv_model_sort(mv_model *model, int32_t column, bool descending);
/* Show only rows whose `column` (< 0: any column) contains the text of
 * `text_signal`, ignoring case; a tree keeps the ancestors of matching
 * rows. The views update whenever the signal changes. NULL removes the
 * filter. */
MV_UI_API mv_result mv_model_set_filter(mv_model *model, mv_signal *text_signal, int32_t column);
/* Rows that pass the filter: top level for lists and tables. */
MV_UI_API size_t mv_model_visible_count(const mv_model *model);
MV_UI_API uint32_t mv_model_visible_at(const mv_model *model, size_t index);
/* A number signal holding mv_model_visible_count, owned by the model. */
MV_UI_API mv_signal *mv_model_count_signal(mv_model *model);

MV_UI_API mv_result mv_model_subscribe(mv_model *model, mv_model_fn callback, void *userdata,
                                       uint32_t *out_subscription_id);
MV_UI_API mv_result mv_model_unsubscribe(mv_model *model, uint32_t subscription_id);

/* Bind a LIST_VIEW, TABLE, TREE_VIEW, DROPDOWN or COMBO_BOX to `model`
 * (NULL, or destroying the model, unbinds: lists and tables empty,
 * trees, dropdowns and combo boxes keep what they show). Replaces the
 * widget's own source, nodes or items. */
MV_UI_API mv_result mv_widget_set_model(mv_widget *widget, mv_model *model);
MV_UI_API mv_model *mv_widget_get_model(const mv_widget *widget);
/* The model row the view has selected (0 = none), and select one. */
MV_UI_API uint32_t mv_widget_get_model_row(const mv_widget *widget);
MV_UI_API mv_result mv_widget_select_model_row(mv_widget *widget, uint32_t row_id);
/* Two-way: the view selects the row id in `signal` (a number signal) and
 * writes the user's selection back. NULL unbinds. */
MV_UI_API mv_result mv_widget_bind_model_row(mv_widget *widget, mv_signal *signal);

MV_EXTERN_C_END

/* ========================================================================= */
/* Printing and print preview                                                */
/* ========================================================================= */

/* Draw page `page` (from 0) of a document onto `canvas`, which is
 * info->width x info->height logical pixels at info->scale (logical pixels
 * are points, 1/72 inch, times the zoom of the preview). The page is white before the call. Use `text` for text
 * (mv_text_layout_draw). Return false to stop printing (an error). */
typedef struct mv_print_page_info {
    uint32_t struct_size;  /* sizeof(mv_print_page_info) */
    uint32_t page;         /* from 0 */
    uint32_t page_count;
    float width;           /* logical pixels (points) */
    float height;
    float scale;           /* physical pixels per logical pixel */
    mv_rect content;       /* the page minus its margins, logical */
    mv_text_context *text; /* the app's text context */
    bool preview;          /* drawn for the preview window, not the printer */
} mv_print_page_info;

typedef bool (*mv_print_page_fn)(mv_canvas *canvas, const mv_print_page_info *info, void *userdata);
/* The preview window closed: MV_OK after printing or saving, else
 * MV_ERROR_CANCELLED or the print error. */
typedef void (*mv_print_result_fn)(mv_app *app, mv_result status, void *userdata);

typedef struct mv_ui_print_desc {
    uint32_t struct_size;  /* sizeof(mv_ui_print_desc) */
    const char *title;     /* document name */
    uint32_t page_count;   /* >= 1 */
    mv_print_page_fn draw_page;
    void *userdata;
    mv_print_result_fn on_done; /* optional */
    const mv_print_job_desc *job; /* paper, printer, dpi (0 = 300 for
                              printers, 150 for PDF), copies, flags; NULL =
                              defaults (A4 or Letter, default printer).
                              Copied */
    float margin_mm;       /* page margins (info->content); 0 = 15 mm */
} mv_ui_print_desc;

MV_EXTERN_C_BEGIN

/*
 * Open a print preview window owned by `owner`: the pages drawn by
 * draw_page at the window's zoom, a printer list ("Save as PDF..." first),
 * copies, portrait or landscape, page range, zoom, Print and Close. Keys:
 * Page Up/Down and Home/End change the page, Ctrl+P prints, Ctrl+plus and
 * Ctrl+minus zoom, Escape closes. The page is announced as
 * "Page 2 of 5" (an IMAGE node with the page's alternative text from the
 * document title). Only the shown page is rendered, once per zoom.
 * "System dialog..." opens mv_print_dialog_show where there is one.
 * `out_window` (optional) receives the preview window.
 */
MV_UI_API mv_result mv_ui_print_preview(mv_ui_window *owner, const mv_ui_print_desc *desc,
                                        mv_ui_window **out_window);
/* Print without a preview: every page rendered at the job's dpi and sent
 * to desc->job's printer or output_file; on_done reports the result. */
MV_UI_API mv_result mv_ui_print(mv_app *app, const mv_ui_print_desc *desc);

MV_EXTERN_C_END

/* ========================================================================= */
/* Developer tools: widget inspector                                         */
/* ========================================================================= */

MV_EXTERN_C_BEGIN

/*
 * Open (or bring back) the inspector for `target`: a window with the
 * target's widget tree (kind, text, style), the selected widget's
 * properties (bounds, value, state, accessibility role and name, theme
 * tokens) refreshed live, and its bounds outlined in the target window.
 * "Pick" then a click in the target selects the widget under the pointer.
 * The inspector refreshes only while the target changes (no timers).
 * mv_app_set_inspector_shortcut(app, true) makes Ctrl+Shift+I open it from
 * any window (MIYOV_INSPECTOR=1 does the same without code).
 * `out_inspector` (optional) receives its window.
 */
MV_UI_API mv_result mv_ui_inspector_open(mv_ui_window *target, mv_ui_window **out_inspector);
/* MV_ERROR_NOT_FOUND when no inspector is open. */
MV_UI_API mv_result mv_ui_inspector_close(mv_app *app);
MV_UI_API mv_result mv_ui_inspector_select(mv_app *app, mv_widget *widget);
MV_UI_API mv_widget *mv_ui_inspector_selected(const mv_app *app);
MV_UI_API mv_result mv_app_set_inspector_shortcut(mv_app *app, bool enabled);

MV_EXTERN_C_END

#endif /* MIYOV_UI_H */
