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
#include "vexel/desktop.h"
#include "vexel/render.h"
#include "vexel/text.h"
#include "vexel/layout.h"
#include "vexel/a11y.h"
#include "vexel/print.h"
#include "vexel/i18n.h"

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
    VX_WIDGET_RADIO_GROUP = 14, /* items as radio buttons; value = selected; ON_CHANGE */

    /* Phase 4 widget pack. */
    VX_WIDGET_TAB_VIEW = 15,    /* pages under a tab strip (vx_tab_view_add_page);
                                   value = current page; ON_CHANGE */
    VX_WIDGET_PROGRESS_BAR = 16,/* value in range (vx_widget_set_range,
                                   default 0..100); text = accessible name */
    VX_WIDGET_TOOLTIP = 17,     /* text shown while its parent is hovered or
                                   has keyboard focus; takes no space
                                   (or vx_widget_set_tooltip) */
    VX_WIDGET_TREE_VIEW = 18,   /* virtualized expandable nodes
                                   (vx_tree_view_add_node); value = selected
                                   node id or 0; ON_CHANGE, ON_ACTIVATE */
    VX_WIDGET_MENU_BAR = 19,    /* menus (vx_menu_bar_add_menu); F10, Alt or
                                   Alt+mnemonic open them */
    VX_WIDGET_MENU = 20,        /* popup menu: items with mnemonics, shortcuts,
                                   checks and separators (vx_menu_add_item);
                                   ON_ACTIVATE with value = item; ON_CLOSE */
    VX_WIDGET_SPIN_BOX = 21,    /* number input: value in range by step,
                                   typed or stepped; text = accessible name;
                                   ON_CHANGE */
    VX_WIDGET_TEXT_AREA = 22,   /* multi-line text: caret, selection,
                                   clipboard, undo/redo, IME; text; ON_CHANGE */
    VX_WIDGET_SPLITTER = 23,    /* its first two children with a divider
                                   between them; value = first pane's size */
    VX_WIDGET_IMAGE = 24,       /* pixels (vx_image_set_pixels); text =
                                   alternative text */
    VX_WIDGET_TABLE = 25,       /* virtualized rows of columns (vx_table_*);
                                   value = selected row or -1; ON_CHANGE,
                                   ON_ACTIVATE */
    VX_WIDGET_DATE_PICKER = 26, /* date field with a calendar popup; value =
                                   days since 1970-01-01; ON_CHANGE */
    VX_WIDGET_COLOR_PICKER = 27,/* color field with a palette popup; value =
                                   0xRRGGBB; ON_CHANGE */

    /* Phase 6 widget pack 2. */
    VX_WIDGET_TOOLBAR = 28,     /* a row of buttons and other controls: one Tab
                                   stop, arrows / Home / End move between its
                                   items; buttons in it are drawn flat */
    VX_WIDGET_STATUS_BAR = 29,  /* bottom bar: text = the message (a polite
                                   live region, read without moving focus),
                                   children = fields at its right end */
    VX_WIDGET_GROUP_BOX = 30,   /* framed group with a caption (text) */
    VX_WIDGET_CARD = 31,        /* raised surface with an optional title (text) */
    VX_WIDGET_EXPANDER = 32,    /* header (text) that shows or hides its
                                   children; value 0/1 = expanded; ON_CHANGE */
    VX_WIDGET_ACCORDION = 33,   /* its EXPANDER children, at most one open
                                   (vx_accordion_set_multiple); Up/Down/Home/
                                   End move between headers */
    VX_WIDGET_HYPERLINK = 34,   /* text link (vx_hyperlink_set_url); Enter or a
                                   click: ON_ACTIVATE, or opens the URL when
                                   nothing is connected */
    VX_WIDGET_SPINNER = 35,     /* busy indicator, spinning while shown with
                                   value != 0 (default 1); text = accessible
                                   name */
    VX_WIDGET_TOAST = 36,       /* transient message over the window bottom
                                   (vx_toast_show); a live region; ON_ACTIVATE
                                   (its action), ON_CLOSE */
    VX_WIDGET_SEPARATOR = 37,   /* a line: vertical in a row or toolbar,
                                   horizontal elsewhere */
    VX_WIDGET_COMBO_BOX = 38,   /* editable text with suggestions (items)
                                   filtered as you type; text; value = the
                                   item the text matches or -1; ON_CHANGE
                                   (text), ON_SUBMIT */
    VX_WIDGET_CALENDAR = 39     /* month grid; value = days since 1970-01-01;
                                   ON_CHANGE, ON_ACTIVATE (Enter, double click) */
};

/* Another name for VX_WIDGET_SPIN_BOX. */
#define VX_WIDGET_NUMBER_INPUT VX_WIDGET_SPIN_BOX

/* Notifications (vx_widget_connect). */
enum vx_widget_signal {
    VX_WIDGET_ON_ACTIVATE = 0, /* button pressed, row or menu item chosen */
    VX_WIDGET_ON_CHANGE = 1,   /* value or text changed by the user or code */
    VX_WIDGET_ON_SUBMIT = 2,   /* Enter in a text input */
    VX_WIDGET_ON_CLOSE = 3,    /* dialog or menu closed */
    VX_WIDGET_ON_FOCUS = 4,    /* gained or lost keyboard focus */
    VX_WIDGET_ON_DOCK = 5,     /* popped out into its own window or docked
                                  back (vx_widget_popout_window tells which) */
    VX_WIDGET_ON_SELECT = 6    /* a model-bound view selected another row
                                  (vx_widget_get_model_row) */
};

/* Properties that can be bound to signals (vx_widget_bind). */
enum vx_widget_property {
    VX_WIDGET_PROP_TEXT = 0,    /* text signal; two-way for TEXT_INPUT */
    VX_WIDGET_PROP_VALUE = 1,   /* number signal; two-way for interactive widgets */
    VX_WIDGET_PROP_ENABLED = 2, /* number signal: non-zero = enabled */
    VX_WIDGET_PROP_VISIBLE = 3, /* number signal: non-zero = visible */
    VX_WIDGET_PROP_OPACITY = 4  /* number signal 0..1 (vx_widget_set_opacity) */
};

typedef void (*vx_widget_fn)(vx_widget *widget, uint32_t signal, void *userdata);

/* Row text for a virtualized list: write row `index` as UTF-8 into
 * `buffer` (NUL-terminated) and return its length, snprintf style. Called
 * only for rows on screen (and for the a11y nodes of those rows). */
typedef size_t (*vx_list_text_fn)(size_t index, char *buffer, size_t buffer_size,
                                  void *userdata);

VX_EXTERN_C_BEGIN

/* Create a widget as the last child of `parent`. MODAL, CONTEXT_MENU,
 * MENU and TOOLTIP are overlays: they are owned by `parent` but take no
 * space in its layout. */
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
/* Range of a slider, spin box or progress bar; step 0 = continuous (keys
 * move by 1/100 of the range). A spin box shows as many decimals as its
 * step has (step 0.25: "1.25"). */
VX_UI_API vx_result vx_widget_set_range(vx_widget *widget, double min, double max, double step);

/* Items of a dropdown, radio group, context menu or combo box. */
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

/* Open or close a MODAL, CONTEXT_MENU, MENU, DROPDOWN, DATE_PICKER,
 * COLOR_PICKER or TOOLTIP. `at` positions a context menu or menu (logical
 * window coordinates; NULL = at the focused widget). */
VX_UI_API vx_result vx_widget_open(vx_widget *widget, const vx_point *at);
VX_UI_API vx_result vx_widget_close(vx_widget *widget);
VX_UI_API bool vx_widget_is_open(const vx_widget *widget);

/* Right click or Shift+F10 on `widget` opens `menu` (a CONTEXT_MENU or
 * MENU widget; NULL removes it). */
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
/* Phase 4 widget pack                                                       */
/* ========================================================================= */

/* Cell text for a virtualized table, like vx_list_text_fn. */
typedef size_t (*vx_table_text_fn)(size_t row, size_t column, char *buffer, size_t buffer_size,
                                   void *userdata);

/* Flags of a menu item (vx_menu_add_item). */
enum vx_menu_item_flags {
    VX_MENU_ITEM_DISABLED = 1U << 0,
    VX_MENU_ITEM_CHECKABLE = 1U << 1, /* a check mark toggles when chosen */
    VX_MENU_ITEM_CHECKED = 1U << 2
};

/* How an image fills its widget (vx_image_set_fit). */
enum vx_image_fit {
    VX_IMAGE_FIT_CONTAIN = 0, /* whole image, aspect kept (default) */
    VX_IMAGE_FIT_COVER = 1,   /* fills the widget, aspect kept, edges cropped */
    VX_IMAGE_FIT_STRETCH = 2, /* fills the widget, aspect not kept */
    VX_IMAGE_FIT_NONE = 3     /* natural size (1 image pixel = 1 logical
                                 pixel), centered and cropped */
};

VX_EXTERN_C_BEGIN

/* Tooltip: create, change or (NULL or "") remove the TOOLTIP child of
 * `widget`. Tooltips appear half a second after the pointer rests on the
 * widget, at once when it gets keyboard focus, and close on Escape. Their
 * text is also the widget's accessible description. */
VX_UI_API vx_result vx_widget_set_tooltip(vx_widget *widget, const char *text_utf8);

/* TabView: append a page (a COLUMN widget owned by the tab view) whose tab
 * shows `title_utf8`. Rename a tab with vx_widget_set_text(page). Only the
 * current page is laid out, painted and reachable with Tab.
 * Keys: Left/Right/Home/End on the tab strip, Ctrl+Tab / Ctrl+Shift+Tab
 * and Ctrl+PageDown / Ctrl+PageUp from anywhere inside the view. */
VX_UI_API vx_result vx_tab_view_add_page(vx_widget *tabs, const char *title_utf8, vx_widget **out_page);

/* TreeView. Node ids are never 0 and never reused by a tree. `parent_id`
 * 0 adds a top-level node. Only the rows on screen are shaped, painted
 * and published to assistive technology (as TREE_ITEMs with their level
 * and their place among their siblings). Keys: Up/Down, Page Up/Down,
 * Home/End, Right expands or goes to the first child, Left collapses or
 * goes to the parent, * expands all siblings, Enter activates. */
VX_UI_API vx_result vx_tree_view_add_node(vx_widget *tree, uint32_t parent_id, const char *text_utf8,
                                          uint32_t *out_id);
/* Removes the node and its descendants. */
VX_UI_API vx_result vx_tree_view_remove_node(vx_widget *tree, uint32_t id);
VX_UI_API vx_result vx_tree_view_clear(vx_widget *tree);
VX_UI_API vx_result vx_tree_view_set_node_text(vx_widget *tree, uint32_t id, const char *text_utf8);
VX_UI_API size_t vx_tree_view_get_node_text(const vx_widget *tree, uint32_t id, char *buffer,
                                            size_t buffer_size);
VX_UI_API vx_result vx_tree_view_set_expanded(vx_widget *tree, uint32_t id, bool expanded);
VX_UI_API bool vx_tree_view_is_expanded(const vx_widget *tree, uint32_t id);
VX_UI_API size_t vx_tree_view_node_count(const vx_widget *tree);
/* Expands the node's ancestors and scrolls it into view. */
VX_UI_API vx_result vx_tree_view_scroll_to(vx_widget *tree, uint32_t id);

/* MenuBar and Menu. "&File" shows "File" with F as its mnemonic: Alt+F
 * opens the menu from anywhere in the window, F picks the item while its
 * menu is open. vx_menu_bar_add_menu returns a MENU widget owned by the
 * bar. A non-zero `key` (enum vx_key) with `modifiers` is the item's
 * shortcut: it chooses the item from anywhere in the window (after the
 * focused widget, like window shortcuts) and is shown at the right of the
 * item. `out_index` (optional) receives the item's index, which
 * ON_ACTIVATE reports as the menu's value; separators take an index too. */
VX_UI_API vx_result vx_menu_bar_add_menu(vx_widget *bar, const char *title_utf8, vx_widget **out_menu);
VX_UI_API vx_result vx_menu_add_item(vx_widget *menu, const char *text_utf8, uint32_t key, uint32_t modifiers,
                                     uint32_t flags, uint32_t *out_index);
VX_UI_API vx_result vx_menu_add_separator(vx_widget *menu, uint32_t *out_index);
VX_UI_API vx_result vx_menu_set_item_enabled(vx_widget *menu, uint32_t index, bool enabled);
VX_UI_API vx_result vx_menu_set_item_checked(vx_widget *menu, uint32_t index, bool checked);
VX_UI_API bool vx_menu_is_item_checked(const vx_widget *menu, uint32_t index);

/* Splitter: false (default) puts the panes side by side, true one above
 * the other. The divider moves with the pointer, or with the arrow keys
 * (Shift: 1 px), Home/End and Enter (collapse / restore the first pane)
 * while it has focus. */
VX_UI_API vx_result vx_splitter_set_vertical(vx_widget *splitter, bool vertical);

/* Image: copies `width` x `height` RGBA8 pixels (`stride` bytes per row,
 * straight alpha unless `premultiplied`). The widget's natural size is the
 * image's in logical pixels; it is resampled once per size and scale. */
VX_UI_API vx_result vx_image_set_pixels(vx_widget *image, int32_t width, int32_t height, int32_t stride,
                                        const void *pixels, bool premultiplied);
/* enum vx_image_fit. */
VX_UI_API vx_result vx_image_set_fit(vx_widget *image, uint32_t fit);

/* Table: columns, then rows whose cells come from `text_fn` (called only
 * for the rows on screen). `width` <= 0 shares the remaining width.
 * Keys: Up/Down, Page Up/Down, Home/End move the selected row, Left/Right
 * the current cell, Enter activates. */
VX_UI_API vx_result vx_table_add_column(vx_widget *table, const char *title_utf8, float width);
VX_UI_API size_t vx_table_column_count(const vx_widget *table);
VX_UI_API vx_result vx_table_set_source(vx_widget *table, size_t row_count, vx_table_text_fn text_fn,
                                        void *userdata);
VX_UI_API vx_result vx_table_scroll_to(vx_widget *table, size_t row);
/* Column of the current cell (keyboard), from 0. */
VX_UI_API size_t vx_table_current_column(const vx_widget *table);

/* DatePicker: the date as a proleptic Gregorian calendar date (month 1-12,
 * day 1-31). VX_ERROR_INVALID_ARGUMENT for dates that do not exist. A new
 * picker shows today's date. The calendar opens with Alt+Down, F4, Space or
 * Enter: arrows move a day or a week, Page Up/Down a month (Shift: a
 * year), Home/End the week's start and end, Enter picks, Escape closes. */
VX_UI_API vx_result vx_date_picker_set_date(vx_widget *picker, int32_t year, uint32_t month, uint32_t day);
VX_UI_API vx_result vx_date_picker_get_date(const vx_widget *picker, int32_t *out_year, uint32_t *out_month,
                                            uint32_t *out_day);

/* ColorPicker: the chosen color (alpha is ignored: colors are opaque).
 * Its palette opens like a date picker's calendar; arrows move in it. */
VX_UI_API vx_result vx_color_picker_set_color(vx_widget *picker, vx_color color);
VX_UI_API vx_result vx_color_picker_get_color(const vx_widget *picker, vx_color *out_color);

VX_EXTERN_C_END

/* ========================================================================= */
/* Desktop integration: windows, pop-outs, drag and drop, dialogs            */
/* ========================================================================= */

/* ---- Multiple windows -------------------------------------------------- */

/* One payload of a widget drag (copied when the drag starts). */
typedef struct vx_drag_source_desc {
    uint32_t struct_size; /* sizeof(vx_drag_source_desc) */
    /* A drag starts (the pointer moved 4 px with the button held, or
     * Ctrl+Shift+D on the focused source): fill `data` (text and/or files,
     * see vx_drag_data in window.h; the strings are copied right after the
     * call) and `*actions` (enum vx_drag_action bits). Return false to not
     * start a drag. */
    bool (*provide)(vx_widget *source, vx_drag_data *data, uint32_t *actions, void *userdata);
    /* The drag ended: `action` is what the target did, or
     * VX_DRAG_ACTION_NONE when it was cancelled or refused. May be NULL. */
    void (*finished)(vx_widget *source, uint32_t action, void *userdata);
    void *userdata;
} vx_drag_source_desc;

/* What a drop target sees. */
typedef struct vx_drop_event {
    uint32_t struct_size;   /* sizeof(vx_drop_event) */
    uint32_t type;          /* VX_EVENT_DRAG_ENTER, _DRAG_OVER, _DRAG_LEAVE, _DROP */
    vx_point position;      /* window logical coordinates (keyboard drags:
                               the target's center) */
    uint32_t formats;       /* enum vx_drag_format bits offered */
    uint32_t actions;       /* enum vx_drag_action bits the source allows */
    uint32_t modifiers;
    bool from_keyboard;     /* Ctrl+Shift+D, Tab, Enter */
    bool from_self;         /* the drag started in this process */
    vx_widget *source;      /* the source widget when it is in this app */
    /* DROP only: the payload, valid during the call. */
    const char *text;       /* NULL when the drag has no text */
    const char *const *files;
    uint32_t file_count;
} vx_drop_event;

/* Answer ENTER / OVER with the action the drop would do (one of `actions`),
 * or VX_DRAG_ACTION_NONE to refuse; the target is highlighted while it
 * accepts. The answer to DROP is the action done. */
typedef uint32_t (*vx_drop_fn)(vx_widget *target, const vx_drop_event *event, void *userdata);

VX_EXTERN_C_BEGIN

/* The app's open windows (pop-outs and built-in dialogs included), in
 * creation order. */
VX_UI_API size_t vx_app_window_count(const vx_app *app);
VX_UI_API vx_ui_window *vx_app_window_at(const vx_app *app, size_t index);
/* By default vx_app_run returns when the last window closes (unless a tray
 * icon exists). With false it keeps running until vx_app_quit. */
VX_UI_API vx_result vx_app_set_quit_on_last_window_closed(vx_app *app, bool quit);

/* An owned window stays above its owner, minimizes with it and has no
 * taskbar button of its own. NULL makes it top-level again. */
VX_UI_API vx_result vx_ui_window_set_owner(vx_ui_window *window, vx_ui_window *owner);
VX_UI_API vx_ui_window *vx_ui_window_get_owner(const vx_ui_window *window);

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
VX_UI_API vx_result vx_widget_reparent(vx_widget *widget, vx_widget *new_parent, size_t index);

/*
 * Pop-out windows: move `widget` into a new window owned by its window
 * (desc NULL: a resizable window titled with the widget's accessible label,
 * as large as the widget). The window closes and the widget goes back to
 * its place on vx_widget_dock(), when the window's close button is used,
 * or when its owner closes. ON_DOCK is emitted on the widget both ways.
 */
VX_UI_API vx_result vx_widget_pop_out(vx_widget *widget, const vx_ui_window_desc *desc,
                                      vx_ui_window **out_window);
VX_UI_API vx_result vx_widget_dock(vx_widget *widget);
/* The pop-out window holding `widget`, or NULL when it is docked. */
VX_UI_API vx_ui_window *vx_widget_popout_window(const vx_widget *widget);

/* ---- Drag and drop ------------------------------------------------------ */

/*
 * Make `widget` a drag source (desc NULL: no longer one). Drags between
 * widgets of the app's windows stay inside VexelUI; when the pointer leaves
 * the window the drag becomes an OS drag (vx_window_start_drag), so it can
 * be dropped in other apps, the file manager, or another VexelUI window.
 * Keyboard alternative (WCAG 2.1.1): Ctrl+Shift+D on the focused source (or
 * a focused descendant) picks it up, Tab / Shift+Tab move between the drop
 * targets that accept it (in every window of the app), Enter drops and
 * Escape cancels. Screen readers follow the highlighted target.
 */
VX_UI_API vx_result vx_widget_set_drag_source(vx_widget *widget, const vx_drag_source_desc *desc);
/*
 * Make `widget` a drop target for `formats` (enum vx_drag_format bits; 0
 * removes it) from other widgets and from the OS (files from the file
 * manager, text from other apps). The nearest target under the pointer that
 * accepts gets the events and is outlined in the theme's accent color.
 */
VX_UI_API vx_result vx_widget_set_drop_target(vx_widget *widget, uint32_t formats, vx_drop_fn callback,
                                              void *userdata);
/* The drop target outlined right now in the widget's window, or NULL. */
VX_UI_API vx_widget *vx_ui_window_drop_highlight(const vx_ui_window *window);
/* Start a keyboard drag from `source` (what Ctrl+Shift+D does). */
VX_UI_API vx_result vx_widget_start_keyboard_drag(vx_widget *source);
/* True while a widget drag (pointer or keyboard) is in progress. */
VX_UI_API bool vx_app_drag_active(const vx_app *app);

/* ---- Dialogs ------------------------------------------------------------ */

/*
 * vx_file_dialog_show / vx_message_box_show (desktop.h) parented to a
 * framework window, with built-in VexelUI dialogs where the desktop has no
 * native service (Linux without a portal, kdialog or zenity): the callback
 * then reports backend "builtin". VEXEL_DIALOG_BACKEND=builtin forces them.
 * `parent` may be NULL. The callback runs on the UI thread.
 */
VX_UI_API vx_result vx_ui_file_dialog(vx_app *app, vx_ui_window *parent, const vx_file_dialog_desc *desc,
                                      vx_dialog_fn callback, void *userdata);
VX_UI_API vx_result vx_ui_message_box(vx_app *app, vx_ui_window *parent, const vx_message_box_desc *desc,
                                      vx_dialog_fn callback, void *userdata);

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


/* ========================================================================= */
/* Phase 6 widget pack 2                                                     */
/* ========================================================================= */

/* Completion of a COMBO_BOX (vx_combo_box_set_completion). */
enum vx_combo_completion {
    VX_COMBO_PREFIX = 0,   /* suggestions start with the text (default) */
    VX_COMBO_CONTAINS = 1, /* suggestions contain the text anywhere */
    VX_COMBO_NONE = 2      /* every item, unfiltered */
};

VX_EXTERN_C_BEGIN

/* StatusBar: the message is its text (vx_widget_set_text); its children
 * (labels, progress bars, buttons) sit at its right end. */

/* Expander: open or close with vx_widget_set_value (1 / 0) or the
 * keyboard on its header: Space, Enter, Right (open), Left (close). Its
 * content height animates (see vx_app_set_animations). */

/* Accordion: add a section (an EXPANDER owned by the accordion) titled
 * `title_utf8`; put content into it. With multiple = false (default),
 * opening one section closes the others. */
VX_UI_API vx_result vx_accordion_add_section(vx_widget *accordion, const char *title_utf8,
                                             vx_widget **out_expander);
VX_UI_API vx_result vx_accordion_set_multiple(vx_widget *accordion, bool multiple);

/* Hyperlink: the link target (published to assistive technology as its
 * URL). Activating a link with no ON_ACTIVATE connection opens it with
 * vx_desktop_open_url. Visited links are drawn in text.secondary. */
VX_UI_API vx_result vx_hyperlink_set_url(vx_widget *link, const char *url_utf8);
VX_UI_API size_t vx_hyperlink_get_url(const vx_widget *link, char *buffer, size_t buffer_size);

/* Toast: show `text_utf8` at the bottom of the window for `duration_ms`
 * (0 = until closed; 4000 is usual). The timer pauses while the pointer is
 * on the toast or it has focus. The text is announced at once (an
 * assertive live region when `urgent`, else polite). A toast with an
 * action (vx_toast_set_action) shows a button: F6 moves the focus to it,
 * Escape closes the toast and returns the focus, Enter runs the action
 * (ON_ACTIVATE, then the toast closes). ON_CLOSE fires however it closes. */
VX_UI_API vx_result vx_toast_show(vx_widget *toast, const char *text_utf8, uint32_t duration_ms, bool urgent);
VX_UI_API vx_result vx_toast_set_action(vx_widget *toast, const char *label_utf8);

/* ComboBox: how items are filtered while typing; the popup opens as you
 * type, with Alt+Down / F4, or the button. Up/Down move in the
 * suggestions, Enter picks one (or submits the text), Escape closes. */
VX_UI_API vx_result vx_combo_box_set_completion(vx_widget *combo, uint32_t completion);
/* Suggestions shown now (filtered), for tests and screen-reader checks. */
VX_UI_API size_t vx_combo_box_suggestion_count(const vx_widget *combo);

/* Calendar: like vx_date_picker_set_date / _get_date (which also accept a
 * CALENDAR). Keys: arrows a day or a week, Page Up/Down a month (Shift: a
 * year), Home/End the week's start and end, Enter or Space chooses. The
 * first column is the locale's first day of the week. Dates outside
 * vx_widget_set_range(min_days, max_days, 0) are disabled. */

/* ---- widget opacity and translation (used by animations) ------------- */

/* Draw the widget and its children with `opacity` (0..1, default 1).
 * At 0 the widget is still laid out and focusable; hide it to remove it. */
VX_UI_API vx_result vx_widget_set_opacity(vx_widget *widget, float opacity);
VX_UI_API float vx_widget_get_opacity(const vx_widget *widget);
/* Offset the widget's drawing from its layout position, in logical
 * pixels, without moving anything else (pointer hit testing keeps the
 * layout position: translations are for short transitions). */
VX_UI_API vx_result vx_widget_set_translation(vx_widget *widget, float dx, float dy);
VX_UI_API vx_result vx_widget_get_translation(const vx_widget *widget, float *out_dx, float *out_dy);

VX_EXTERN_C_END

/* ========================================================================= */
/* Animations and transitions                                                */
/* ========================================================================= */

/* Easing curves. CUBIC_BEZIER uses vx_animation_desc.bezier (x1 y1 x2 y2,
 * as in CSS cubic-bezier()). */
enum vx_easing {
    VX_EASE_LINEAR = 0,
    VX_EASE_IN = 1,          /* cubic-bezier(0.42, 0, 1, 1) */
    VX_EASE_OUT = 2,         /* cubic-bezier(0, 0, 0.58, 1) */
    VX_EASE_IN_OUT = 3,      /* cubic-bezier(0.42, 0, 0.58, 1) */
    VX_EASE_STANDARD = 4,    /* cubic-bezier(0.2, 0, 0, 1): Fluent / Material */
    VX_EASE_OUT_BACK = 5,    /* overshoots a little, then settles */
    VX_EASE_SPRING = 6,      /* a damped spring (critically damped by default) */
    VX_EASE_CUBIC_BEZIER = 7
};

/* What an animation drives (vx_animation_desc.property). */
enum vx_animation_property {
    VX_ANIMATE_CALLBACK = 0,    /* only on_update is called */
    VX_ANIMATE_OPACITY = 1,     /* vx_widget_set_opacity */
    VX_ANIMATE_TRANSLATE_X = 2, /* vx_widget_set_translation, x */
    VX_ANIMATE_TRANSLATE_Y = 3, /* vx_widget_set_translation, y */
    VX_ANIMATE_VALUE = 4,       /* vx_widget_set_value (sliders, progress bars) */
    VX_ANIMATE_WIDTH = 5,       /* vx_widget_set_size, width */
    VX_ANIMATE_HEIGHT = 6,      /* vx_widget_set_size, height */
    VX_ANIMATE_SIGNAL = 7       /* vx_signal_set_number on `signal` */
};

/* Enter / exit transitions (vx_widget_set_transition). */
enum vx_transition {
    VX_TRANSITION_NONE = 0,
    VX_TRANSITION_FADE = 1,
    VX_TRANSITION_SLIDE_UP = 2,    /* enters from below, fading in */
    VX_TRANSITION_SLIDE_DOWN = 3,  /* enters from above */
    VX_TRANSITION_SLIDE_LEFT = 4,  /* enters from the right */
    VX_TRANSITION_SLIDE_RIGHT = 5  /* enters from the left */
};

/* Whether animations run (vx_app_set_animations). */
enum vx_animation_mode {
    VX_ANIMATIONS_SYSTEM = 0, /* follow the desktop's "reduce motion" (default) */
    VX_ANIMATIONS_ON = 1,
    VX_ANIMATIONS_OFF = 2     /* every animation jumps to its end at once */
};

/* VX_ANIMATION_REPEAT_FOREVER for vx_animation_desc.repeat. */
#define VX_ANIMATION_REPEAT_FOREVER 0xFFFFFFFFU

typedef void (*vx_animation_fn)(vx_app *app, uint32_t animation_id, double value, void *userdata);

typedef struct vx_animation_desc {
    uint32_t struct_size;   /* sizeof(vx_animation_desc) */
    uint32_t property;      /* enum vx_animation_property */
    vx_widget *widget;      /* the widget of OPACITY ... HEIGHT */
    vx_signal *signal;      /* the number signal of SIGNAL */
    double from;            /* start value; NAN = the property's value now */
    double to;
    uint32_t duration_ms;   /* 0 = jump to `to` on the next frame */
    uint32_t delay_ms;
    uint32_t easing;        /* enum vx_easing */
    float bezier[4];        /* VX_EASE_CUBIC_BEZIER control points */
    uint32_t repeat;        /* extra runs: 0 = once, VX_ANIMATION_REPEAT_FOREVER */
    bool alternate;         /* every other run goes back from `to` to `from` */
    vx_animation_fn on_update; /* optional: every frame, with the value */
    vx_animation_fn on_finish; /* optional: once, at the end or when cancelled */
    void *userdata;
} vx_animation_desc;

/* Counts for tests and the inspector (vx_app_get_stats). */
typedef struct vx_app_stats {
    uint32_t struct_size;   /* sizeof(vx_app_stats) */
    uint32_t windows;
    uint32_t timers;        /* app timers pending, the animation clock included */
    uint32_t animations;    /* running or delayed */
    uint32_t signals;
    uint32_t models;
    uint64_t animation_frames; /* frames the animation clock has ticked */
} vx_app_stats;

VX_EXTERN_C_BEGIN

/*
 * Start an animation. All animations of an app share one frame clock (a
 * 16 ms app timer) that exists only while one is running: when the last
 * finishes or is cancelled the timer is removed, so an idle app makes no
 * wakeups. Widgets that are destroyed cancel their animations.
 * `out_animation_id` (optional) receives a non-zero id. A new animation of
 * the same widget property replaces the running one (from where it is).
 */
VX_UI_API vx_result vx_animation_start(vx_app *app, const vx_animation_desc *desc, uint32_t *out_animation_id);
/* Stop it; `finish` jumps to its end value first. on_finish runs. */
VX_UI_API vx_result vx_animation_cancel(vx_app *app, uint32_t animation_id, bool finish);
VX_UI_API bool vx_animation_is_running(const vx_app *app, uint32_t animation_id);
/* Shorthand: animate `property` of `widget` from its current value. */
VX_UI_API vx_result vx_widget_animate(vx_widget *widget, uint32_t property, double to, uint32_t duration_ms,
                                      uint32_t easing, uint32_t *out_animation_id);
/* The eased progress of `easing` at `t` in 0..1 (tests, custom drawing). */
VX_UI_API double vx_easing_apply(uint32_t easing, const float *bezier, double t);

/* Enter and exit transitions: vx_widget_set_visible(true) plays the enter
 * transition, vx_widget_set_visible(false) the exit transition before the
 * widget is hidden, vx_widget_destroy_animated the exit transition before
 * it is destroyed. VX_TRANSITION_NONE (default) changes at once. */
VX_UI_API vx_result vx_widget_set_transition(vx_widget *widget, uint32_t transition, uint32_t duration_ms,
                                             uint32_t easing);
VX_UI_API vx_result vx_widget_destroy_animated(vx_widget *widget);

VX_UI_API vx_result vx_app_set_animations(vx_app *app, uint32_t mode);
/* Whether animations run now (the mode, and the desktop for SYSTEM). */
VX_UI_API bool vx_app_animations_enabled(const vx_app *app);
/* Advance every animation by `ms` now, as if that time had passed (tests,
 * screenshots); runs one frame clock tick. */
VX_UI_API vx_result vx_app_advance_animations(vx_app *app, uint32_t ms);
VX_UI_API vx_result vx_app_get_stats(const vx_app *app, vx_app_stats *out_stats);

VX_EXTERN_C_END

/* ========================================================================= */
/* Theming: accent colors, fonts and styles                                  */
/* ========================================================================= */

/* What the app takes from the desktop (vx_app_set_follow_system). */
enum vx_follow_system_flags {
    VX_FOLLOW_ACCENT = 1U << 0,       /* the accent color (default on) */
    VX_FOLLOW_COLOR_SCHEME = 1U << 1, /* light / dark (default off: the app
                                         picks with vx_app_set_color_scheme) */
    VX_FOLLOW_REDUCED_MOTION = 1U << 2 /* VX_ANIMATIONS_SYSTEM (default on) */
};

typedef struct vx_style vx_style; /* named token overrides */

VX_EXTERN_C_BEGIN

/* The desktop settings the app follows; default VX_FOLLOW_ACCENT |
 * VX_FOLLOW_REDUCED_MOTION. Changes are picked up live
 * (vx_desktop_watch_appearance). vx_app_set_color_scheme turns
 * VX_FOLLOW_COLOR_SCHEME off. */
VX_UI_API vx_result vx_app_set_follow_system(vx_app *app, uint32_t flags);
VX_UI_API uint32_t vx_app_get_follow_system(const vx_app *app);

/* Accent color for every theme: buttons' and toggles' fill, selection,
 * focus ring and links are derived from it (accent.text picked for
 * contrast). NULL returns to the desktop's accent (VX_FOLLOW_ACCENT) or
 * the theme's own. */
VX_UI_API vx_result vx_app_set_accent_color(vx_app *app, const vx_color *accent);
/* The accent in effect now. */
VX_UI_API vx_color vx_app_get_accent_color(const vx_app *app);

/* Font size of widget text in logical pixels (0 = the theme's,
 * font.size); with vx_app_set_font_family the app's font. */
VX_UI_API vx_result vx_app_set_font_size(vx_app *app, float size);

/*
 * A style: theme token overrides under a name, applied to widgets with
 * vx_widget_set_style and inherited by their descendants (the nearest
 * styled ancestor wins). Tokens are the theme's (ui.h, "Built-in themes"):
 * colors ("accent", "control.background", "text"...), numbers
 * ("control.radius", "font.size"), plus "font.family" (vx_style_set_font).
 * A style may be based on another (`base_name`, NULL for none), whose
 * tokens it extends. Owned by the app; vx_app_destroy frees them.
 * VX_ERROR_ALREADY_EXISTS if the name is taken.
 */
VX_UI_API vx_result vx_style_create(vx_app *app, const char *name, const char *base_name, vx_style **out_style);
VX_UI_API vx_style *vx_style_find(const vx_app *app, const char *name);
VX_UI_API vx_result vx_style_set_color(vx_style *style, const char *token, vx_color color);
VX_UI_API vx_result vx_style_set_number(vx_style *style, const char *token, float value);
/* `family_chain` NULL keeps the family, `size` <= 0 the size; `weight`
 * 0 keeps the weight (enum vx_font_weight otherwise). */
VX_UI_API vx_result vx_style_set_font(vx_style *style, const char *family_chain, float size, uint32_t weight);
/* NULL or "" removes the widget's style. Every widget using a style
 * repaints when the style changes. */
VX_UI_API vx_result vx_widget_set_style_name(vx_widget *widget, const char *style_name);
VX_UI_API size_t vx_widget_get_style_name(const vx_widget *widget, char *buffer, size_t buffer_size);
/* A resolved token of the widget (its style chain, then its window's
 * theme), for tests and custom widgets. VX_ERROR_NOT_FOUND if unknown. */
VX_UI_API vx_result vx_widget_get_theme_color(const vx_widget *widget, const char *token, vx_color *out_color);
VX_UI_API vx_result vx_widget_get_theme_number(const vx_widget *widget, const char *token, float *out_value);

VX_EXTERN_C_END

/* ========================================================================= */
/* Model / view data binding                                                 */
/* ========================================================================= */

/*
 * A model is a table of rows with text cells, optionally nested (rows have
 * a parent row: a tree). Rows have ids (non-zero, never reused by a model)
 * that views keep across sorting and filtering. Views bound with
 * vx_widget_set_model follow every change:
 *
 *   LIST_VIEW            top-level rows, the display column
 *   TABLE                top-level rows, a column per model column
 *                        (columns added from the model's titles if the
 *                        table has none)
 *   TREE_VIEW            the whole tree, the display column
 *   DROPDOWN, COMBO_BOX  top-level rows as items
 *
 * On top of the reactive signals: a filter can follow a text signal (the
 * views update as it changes), and vx_model_count_signal gives a number
 * signal of the rows that pass the filter, to bind to a label or compute
 * from. A view's selection is reported as a row id (vx_widget_get_model_row,
 * ON_SELECT) and can be bound two-way to a number signal holding a row id
 * (vx_widget_bind_model_row).
 */

typedef struct vx_model vx_model;

enum vx_model_change {
    VX_MODEL_ROWS_INSERTED = 0,
    VX_MODEL_ROWS_REMOVED = 1,
    VX_MODEL_CELLS_CHANGED = 2,
    VX_MODEL_RESET = 3 /* sorted, filtered, cleared: read everything again */
};

/* Model changes (vx_model_subscribe): `row_id` is the row inserted,
 * removed or changed (0 for RESET). */
typedef void (*vx_model_fn)(vx_model *model, uint32_t change, uint32_t row_id, void *userdata);

VX_EXTERN_C_BEGIN

VX_UI_API vx_result vx_model_create(vx_app *app, uint32_t column_count, vx_model **out_model);
/* Unbinds every view. vx_app_destroy destroys the models still alive. */
VX_UI_API void vx_model_destroy(vx_model *model);
VX_UI_API uint32_t vx_model_column_count(const vx_model *model);
VX_UI_API vx_result vx_model_set_column_title(vx_model *model, uint32_t column, const char *title_utf8);
/* The column lists, trees and dropdowns show (default 0). */
VX_UI_API vx_result vx_model_set_display_column(vx_model *model, uint32_t column);

/* Insert a row under `parent_id` (0 = top level) before child position
 * `index` (SIZE_MAX = last), with `cell_count` cells (missing cells are
 * empty). `out_row_id` (optional) receives its id. */
VX_UI_API vx_result vx_model_insert_row(vx_model *model, uint32_t parent_id, size_t index,
                                        const char *const *cells_utf8, uint32_t cell_count, uint32_t *out_row_id);
/* Removes the row and its descendants. */
VX_UI_API vx_result vx_model_remove_row(vx_model *model, uint32_t row_id);
VX_UI_API vx_result vx_model_clear(vx_model *model);
VX_UI_API vx_result vx_model_set_cell(vx_model *model, uint32_t row_id, uint32_t column, const char *text_utf8);
VX_UI_API size_t vx_model_get_cell(const vx_model *model, uint32_t row_id, uint32_t column, char *buffer,
                                   size_t buffer_size);
/* Children of `parent_id` (0 = top level) in model order, unfiltered. */
VX_UI_API size_t vx_model_child_count(const vx_model *model, uint32_t parent_id);
VX_UI_API uint32_t vx_model_child_at(const vx_model *model, uint32_t parent_id, size_t index);
VX_UI_API uint32_t vx_model_parent(const vx_model *model, uint32_t row_id);
VX_UI_API bool vx_model_contains(const vx_model *model, uint32_t row_id);

/* Order the rows (every level) by `column`: numbers by value, other text
 * by the app locale's alphabetical order ignoring case; ties keep their
 * order. `column` < 0 restores insertion order. Views keep their selected
 * row. */
VX_UI_API vx_result vx_model_sort(vx_model *model, int32_t column, bool descending);
/* Show only rows whose `column` (< 0: any column) contains the text of
 * `text_signal`, ignoring case; a tree keeps the ancestors of matching
 * rows. The views update whenever the signal changes. NULL removes the
 * filter. */
VX_UI_API vx_result vx_model_set_filter(vx_model *model, vx_signal *text_signal, int32_t column);
/* Rows that pass the filter: top level for lists and tables. */
VX_UI_API size_t vx_model_visible_count(const vx_model *model);
VX_UI_API uint32_t vx_model_visible_at(const vx_model *model, size_t index);
/* A number signal holding vx_model_visible_count, owned by the model. */
VX_UI_API vx_signal *vx_model_count_signal(vx_model *model);

VX_UI_API vx_result vx_model_subscribe(vx_model *model, vx_model_fn callback, void *userdata,
                                       uint32_t *out_subscription_id);
VX_UI_API vx_result vx_model_unsubscribe(vx_model *model, uint32_t subscription_id);

/* Bind a LIST_VIEW, TABLE, TREE_VIEW, DROPDOWN or COMBO_BOX to `model`
 * (NULL, or destroying the model, unbinds: lists and tables empty,
 * trees, dropdowns and combo boxes keep what they show). Replaces the
 * widget's own source, nodes or items. */
VX_UI_API vx_result vx_widget_set_model(vx_widget *widget, vx_model *model);
VX_UI_API vx_model *vx_widget_get_model(const vx_widget *widget);
/* The model row the view has selected (0 = none), and select one. */
VX_UI_API uint32_t vx_widget_get_model_row(const vx_widget *widget);
VX_UI_API vx_result vx_widget_select_model_row(vx_widget *widget, uint32_t row_id);
/* Two-way: the view selects the row id in `signal` (a number signal) and
 * writes the user's selection back. NULL unbinds. */
VX_UI_API vx_result vx_widget_bind_model_row(vx_widget *widget, vx_signal *signal);

VX_EXTERN_C_END

/* ========================================================================= */
/* Printing and print preview                                                */
/* ========================================================================= */

/* Draw page `page` (from 0) of a document onto `canvas`: a headless
 * software canvas of info->width x info->height logical pixels at
 * info->scale (logical pixels are points, 1/72 inch, times the zoom of
 * the preview). The page is white before the call. Use `text` for text
 * (vx_text_layout_draw). Return false to stop printing (an error). */
typedef struct vx_print_page_info {
    uint32_t struct_size;  /* sizeof(vx_print_page_info) */
    uint32_t page;         /* from 0 */
    uint32_t page_count;
    float width;           /* logical pixels (points) */
    float height;
    float scale;           /* physical pixels per logical pixel */
    vx_rect content;       /* the page minus its margins, logical */
    vx_text_context *text; /* the app's text context */
    bool preview;          /* drawn for the preview window, not the printer */
} vx_print_page_info;

typedef bool (*vx_print_page_fn)(vx_canvas *canvas, const vx_print_page_info *info, void *userdata);
/* The preview window closed: VX_OK after printing or saving, else
 * VX_ERROR_CANCELLED or the print error. */
typedef void (*vx_print_result_fn)(vx_app *app, vx_result status, void *userdata);

typedef struct vx_ui_print_desc {
    uint32_t struct_size;  /* sizeof(vx_ui_print_desc) */
    const char *title;     /* document name */
    uint32_t page_count;   /* >= 1 */
    vx_print_page_fn draw_page;
    void *userdata;
    vx_print_result_fn on_done; /* optional */
    vx_print_job_desc job; /* paper, printer, dpi (0 = 300 for printers,
                              150 for PDF), copies, flags; struct_size 0
                              = defaults (A4 or Letter, default printer) */
    float margin_mm;       /* page margins (info->content); 0 = 15 mm */
} vx_ui_print_desc;

VX_EXTERN_C_BEGIN

/*
 * Open a print preview window owned by `owner`: the pages drawn by
 * draw_page at the window's zoom, a printer list ("Save as PDF..." first),
 * copies, portrait or landscape, page range, zoom, Print and Close. Keys:
 * Page Up/Down and Home/End change the page, Ctrl+P prints, Ctrl+plus and
 * Ctrl+minus zoom, Escape closes. The page is announced as
 * "Page 2 of 5" (an IMAGE node with the page's alternative text from the
 * document title). Only the shown page is rendered, once per zoom.
 * "System dialog..." opens vx_print_dialog_show where there is one.
 * `out_window` (optional) receives the preview window.
 */
VX_UI_API vx_result vx_ui_print_preview(vx_ui_window *owner, const vx_ui_print_desc *desc,
                                        vx_ui_window **out_window);
/* Print without a preview: every page rendered at the job's dpi and sent
 * to desc->job's printer or output_file; on_done reports the result. */
VX_UI_API vx_result vx_ui_print(vx_app *app, const vx_ui_print_desc *desc);

VX_EXTERN_C_END

/* ========================================================================= */
/* Developer tools: widget inspector                                         */
/* ========================================================================= */

VX_EXTERN_C_BEGIN

/*
 * Open (or bring back) the inspector for `target`: a window with the
 * target's widget tree (kind, text, style), the selected widget's
 * properties (bounds, value, state, accessibility role and name, theme
 * tokens) refreshed live, and its bounds outlined in the target window.
 * "Pick" then a click in the target selects the widget under the pointer.
 * The inspector refreshes only while the target changes (no timers).
 * vx_app_set_inspector_shortcut(app, true) makes Ctrl+Shift+I open it from
 * any window (VEXEL_INSPECTOR=1 does the same without code).
 * `out_inspector` (optional) receives its window.
 */
VX_UI_API vx_result vx_ui_inspector_open(vx_ui_window *target, vx_ui_window **out_inspector);
/* VX_ERROR_NOT_FOUND when no inspector is open. */
VX_UI_API vx_result vx_ui_inspector_close(vx_app *app);
VX_UI_API vx_result vx_ui_inspector_select(vx_app *app, vx_widget *widget);
VX_UI_API vx_widget *vx_ui_inspector_selected(const vx_app *app);
VX_UI_API vx_result vx_app_set_inspector_shortcut(vx_app *app, bool enabled);

VX_EXTERN_C_END

#endif /* VEXEL_UI_H */
