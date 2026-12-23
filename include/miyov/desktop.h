/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The MiyovUI Authors
 *
 * miyov/desktop.h -- Layer 1 desktop integration (part of miyov-window):
 * native file, folder and message-box dialogs, the system tray icon with
 * its menu, and OS notifications.
 *
 *                 Windows                       Linux (X11 and Wayland)
 *   files/folder  IFileOpenDialog/SaveDialog    XDG Desktop Portal FileChooser,
 *                                               else kdialog / zenity
 *   message box   TaskDialogIndirect            kdialog / zenity
 *                 (MessageBoxW fallback)        (the portal has no message box)
 *   tray icon     Shell_NotifyIconW             StatusNotifierItem + dbusmenu
 *   notification  Windows toast (WinRT)         org.freedesktop.Notifications
 *
 * Nothing here links GTK, Qt or libdbus: Linux speaks the D-Bus wire
 * protocol itself on one helper thread that is started on first use and
 * sleeps in poll() while nothing happens (no timers: 0 wakeups when idle).
 * Where no native service exists the call reports MV_ERROR_UNSUPPORTED
 * (as the callback's status for dialogs, whose services are discovered
 * asynchronously); Framework mode (miyov/ui.h) then shows its own dialogs,
 * drawn with MiyovUI widgets.
 *
 * Every callback runs on the UI thread, from mv_poll_events() /
 * mv_wait_events(), never from inside the call that registered it. Call
 * the functions here on the UI thread.
 *
 * Environment: MIYOV_DIALOG_BACKEND=portal|kdialog|zenity|none picks one
 * Linux dialog service; none (Linux and Windows) makes every dialog report
 * MV_ERROR_UNSUPPORTED, which tests the Framework fallback.
 */
#ifndef MIYOV_DESKTOP_H
#define MIYOV_DESKTOP_H

#include "miyov/base.h"
#include "miyov/window.h"

/* ========================================================================= */
/* Application identity                                                      */
/* ========================================================================= */

MV_EXTERN_C_BEGIN

/*
 * Who the app is, for the desktop: `app_id` is a stable reverse-DNS id
 * ("org.example.Notes", letters, digits, '.', '-' and '_'), `display_name`
 * what people read ("Notes"). Windows uses the id as the
 * AppUserModelID of the process and of its toasts (registered under
 * HKCU\Software\Classes\AppUserModelId with the display name, so toasts
 * work without a Start menu shortcut); Linux uses the id as the tray
 * item's Id and the notifications' "desktop-entry" hint, and the display
 * name as their app_name. Call it before the
 * first tray icon or notification. Without it, the id is
 * "MiyovUI.<executable name>" and the name the executable name.
 */
MV_WINDOW_API mv_result mv_desktop_set_app_info(const char *app_id, const char *display_name);

MV_EXTERN_C_END

/* ========================================================================= */
/* Dialogs                                                                   */
/* ========================================================================= */

enum mv_file_dialog_kind {
    MV_FILE_DIALOG_OPEN = 0,  /* choose existing files */
    MV_FILE_DIALOG_SAVE = 1,  /* choose a file name to write (asks before
                                 replacing an existing file) */
    MV_FILE_DIALOG_FOLDER = 2 /* choose a folder */
};

enum mv_file_dialog_flags {
    MV_FILE_DIALOG_MULTIPLE = 1U << 0 /* OPEN: allow several files */
};

/* A filter of the file type list, e.g. {"Images", "*.png;*.jpg"}. */
typedef struct mv_file_filter {
    const char *name;     /* UTF-8 */
    const char *patterns; /* ';'-separated glob patterns: "*.png;*.jpg" */
} mv_file_filter;

typedef struct mv_file_dialog_desc {
    uint32_t struct_size;  /* sizeof(mv_file_dialog_desc) */
    uint32_t kind;         /* enum mv_file_dialog_kind */
    uint32_t flags;        /* enum mv_file_dialog_flags */
    mv_window *parent;     /* optional: the dialog is modal to this window */
    const char *title;     /* UTF-8, NULL = the system's */
    const char *accept_label; /* text of the accept button, NULL = system's */
    const char *folder;    /* UTF-8 initial folder, NULL = system default */
    const char *file_name; /* SAVE: suggested file name */
    const mv_file_filter *filters; /* may be NULL */
    uint32_t filter_count;
    uint32_t filter_index; /* filter selected first */
} mv_file_dialog_desc;

enum mv_message_icon {
    MV_MESSAGE_INFO = 0,
    MV_MESSAGE_WARNING = 1,
    MV_MESSAGE_ERROR = 2,
    MV_MESSAGE_QUESTION = 3
};

/* Button sets of a message box. */
enum mv_message_buttons {
    MV_MESSAGE_BUTTONS_OK = 0,
    MV_MESSAGE_BUTTONS_OK_CANCEL = 1,
    MV_MESSAGE_BUTTONS_YES_NO = 2,
    MV_MESSAGE_BUTTONS_YES_NO_CANCEL = 3
};

/* The button that closed a message box (mv_dialog_result.button). */
enum mv_message_button {
    MV_MESSAGE_BUTTON_NONE = 0,
    MV_MESSAGE_BUTTON_OK = 1,
    MV_MESSAGE_BUTTON_CANCEL = 2,
    MV_MESSAGE_BUTTON_YES = 3,
    MV_MESSAGE_BUTTON_NO = 4
};

typedef struct mv_message_box_desc {
    uint32_t struct_size; /* sizeof(mv_message_box_desc) */
    mv_window *parent;    /* optional: modal to this window */
    const char *title;    /* UTF-8 window title */
    const char *message;  /* UTF-8 main text */
    const char *detail;   /* UTF-8 secondary text, may be NULL */
    uint32_t icon;        /* enum mv_message_icon */
    uint32_t buttons;     /* enum mv_message_buttons */
    uint32_t default_button; /* enum mv_message_button, NONE = the first */
} mv_message_box_desc;

/* The outcome of a dialog. Pointers are valid during the callback only. */
typedef struct mv_dialog_result {
    uint32_t struct_size;  /* sizeof(mv_dialog_result) */
    /* MV_OK: chosen. MV_ERROR_CANCELLED: dismissed (a message box closed
     * with Escape or its close button reports CANCEL, or NO when it has no
     * Cancel button, with MV_OK). MV_ERROR_UNSUPPORTED: no dialog service
     * on this desktop. Anything else: the service failed. */
    mv_result status;
    uint32_t path_count;   /* file dialogs: chosen paths */
    const char *const *paths; /* UTF-8 absolute paths */
    uint32_t filter_index; /* file dialogs: filter in effect, or UINT32_MAX */
    uint32_t button;       /* message boxes: enum mv_message_button */
    const char *backend;   /* who showed it: "ifiledialog", "taskdialog",
                              "messagebox" (Windows), "portal", "kdialog",
                              "zenity" (Linux), or "none" */
} mv_dialog_result;

typedef void (*mv_dialog_fn)(const mv_dialog_result *result, void *userdata);

MV_EXTERN_C_BEGIN

/*
 * Show a file, save or folder dialog. Returns at once; `callback` runs
 * exactly once on the UI thread with the outcome (if this returns MV_OK;
 * never if it returns an error). The parent window, if any, takes no
 * input meanwhile (Windows disables it; portals and helpers are modal to
 * it), but keeps painting: the dialog runs on its own thread (Windows)
 * or in another process (Linux).
 */
MV_WINDOW_API mv_result mv_file_dialog_show(const mv_file_dialog_desc *desc, mv_dialog_fn callback,
                                            void *userdata);

/* Show a message box; like mv_file_dialog_show. */
MV_WINDOW_API mv_result mv_message_box_show(const mv_message_box_desc *desc, mv_dialog_fn callback,
                                            void *userdata);

/* Dialogs shown and not yet answered (tests, shutdown). */
MV_WINDOW_API uint32_t mv_dialog_pending_count(void);

MV_EXTERN_C_END

/* ========================================================================= */
/* System tray icon                                                          */
/* ========================================================================= */

typedef struct mv_tray mv_tray;

/* A tray icon image: straight-alpha RGBA8, top row first. Square images of
 * 16 to 256 pixels work everywhere; give the largest you have (Windows
 * scales it to the taskbar's size, Linux hosts pick a size). */
typedef struct mv_icon_image {
    int32_t width;
    int32_t height;
    int32_t stride;        /* bytes per row */
    const uint8_t *pixels; /* RGBA8 */
} mv_icon_image;

enum mv_tray_item_flags {
    MV_TRAY_ITEM_DISABLED = 1U << 0,
    MV_TRAY_ITEM_CHECKABLE = 1U << 1, /* shows a check mark when CHECKED */
    MV_TRAY_ITEM_CHECKED = 1U << 2,
    MV_TRAY_ITEM_SEPARATOR = 1U << 3  /* a line; label ignored */
};

/* One item of the tray icon's menu. Items with a parent_id form that
 * item's submenu; parents come before their children. "&Quit" makes Q the
 * access key ("&&" is a literal '&'). */
typedef struct mv_tray_menu_item {
    uint32_t id;        /* non-zero, unique in the menu */
    uint32_t parent_id; /* 0 = top level */
    const char *label;  /* UTF-8 */
    uint32_t flags;     /* enum mv_tray_item_flags */
} mv_tray_menu_item;

enum mv_tray_event_type {
    MV_TRAY_EVENT_ACTIVATE = 0,  /* primary click, or Enter/Space on the
                                    icon (keyboard) */
    MV_TRAY_EVENT_SECONDARY = 1, /* middle click (Linux), or a click with
                                    the secondary button where the host
                                    shows no menu */
    MV_TRAY_EVENT_MENU_ITEM = 2, /* a menu item was chosen: item_id */
    MV_TRAY_EVENT_STATUS = 3     /* mv_tray_get_status() changed */
};

enum mv_tray_status {
    MV_TRAY_STATUS_PENDING = 0,    /* registering with the host */
    MV_TRAY_STATUS_VISIBLE = 1,    /* shown in the tray */
    MV_TRAY_STATUS_UNAVAILABLE = 2 /* no tray host runs (e.g. GNOME without
                                      the AppIndicator extension); it is
                                      shown if one starts later */
};

typedef struct mv_tray_event {
    uint32_t struct_size; /* sizeof(mv_tray_event) */
    uint32_t type;        /* enum mv_tray_event_type */
    mv_tray *tray;
    uint32_t item_id;     /* MENU_ITEM */
    int32_t x;            /* screen position of the click, physical pixels, */
    int32_t y;            /* where the host reports it (else 0) */
} mv_tray_event;

typedef void (*mv_tray_fn)(const mv_tray_event *event, void *userdata);

typedef struct mv_tray_desc {
    uint32_t struct_size;     /* sizeof(mv_tray_desc) */
    const char *tooltip;      /* UTF-8; also the accessible name */
    mv_icon_image icon;       /* required */
    mv_tray_fn callback;      /* may be NULL */
    void *userdata;
} mv_tray_desc;

MV_EXTERN_C_BEGIN

/*
 * Add an icon to the system tray (Windows notification area; the
 * StatusNotifierItem host of KDE, GNOME with AppIndicator, Xfce, Cinnamon,
 * MATE, LXQt, sway's waybar...). A process may have several. While a tray
 * icon exists, mv_wait_events() keeps blocking and returning true even
 * when no window is open, so tray-only apps can run.
 */
MV_WINDOW_API mv_result mv_tray_create(const mv_tray_desc *desc, mv_tray **out_tray);
MV_WINDOW_API void mv_tray_destroy(mv_tray *tray);
MV_WINDOW_API mv_result mv_tray_set_icon(mv_tray *tray, const mv_icon_image *icon);
MV_WINDOW_API mv_result mv_tray_set_tooltip(mv_tray *tray, const char *tooltip_utf8);
/* Replace the menu (copied). count 0 removes it: then a secondary click is
 * MV_TRAY_EVENT_SECONDARY. */
MV_WINDOW_API mv_result mv_tray_set_menu(mv_tray *tray, const mv_tray_menu_item *items, uint32_t count);
/* Change one item's flags (check marks, enabled state) without rebuilding. */
MV_WINDOW_API mv_result mv_tray_set_item_flags(mv_tray *tray, uint32_t item_id, uint32_t flags);
MV_WINDOW_API uint32_t mv_tray_get_status(const mv_tray *tray);
/* Number of live tray icons. */
MV_WINDOW_API uint32_t mv_tray_count(void);

/*
 * Tests and automation: act as the tray host would. `type` ACTIVATE or
 * SECONDARY clicks the icon; MENU_ITEM chooses `item_id` from its menu (it
 * must exist and be enabled). On Linux this goes through the real D-Bus
 * objects (StatusNotifierItem.Activate, com.canonical.dbusmenu Event), on
 * Windows through the icon's real window messages.
 */
MV_WINDOW_API mv_result mv_tray_simulate(mv_tray *tray, uint32_t type, uint32_t item_id);

MV_EXTERN_C_END

/* ========================================================================= */
/* Notifications                                                             */
/* ========================================================================= */

enum mv_notification_urgency {
    MV_NOTIFICATION_LOW = 0,
    MV_NOTIFICATION_NORMAL = 1,
    MV_NOTIFICATION_CRITICAL = 2 /* stays until dismissed where supported */
};

enum mv_notification_event_type {
    MV_NOTIFICATION_EVENT_ACTIVATED = 0, /* the notification was clicked */
    MV_NOTIFICATION_EVENT_ACTION = 1,    /* a button: action_index */
    MV_NOTIFICATION_EVENT_DISMISSED = 2, /* closed by the user, timed out or
                                            mv_notification_close */
    MV_NOTIFICATION_EVENT_FAILED = 3     /* the OS refused to show it
                                            (notifications turned off) */
};

typedef struct mv_notification_event {
    uint32_t struct_size; /* sizeof(mv_notification_event) */
    uint32_t type;        /* enum mv_notification_event_type */
    uint32_t id;          /* from mv_notification_show */
    uint32_t action_index;
} mv_notification_event;

typedef void (*mv_notification_fn)(const mv_notification_event *event, void *userdata);

typedef struct mv_notification_desc {
    uint32_t struct_size;     /* sizeof(mv_notification_desc) */
    const char *title;        /* UTF-8, required */
    const char *body;         /* UTF-8, may be NULL */
    mv_icon_image icon;       /* optional (pixels NULL = the app's) */
    const char *const *actions; /* button labels, at most 3, may be NULL */
    uint32_t action_count;
    uint32_t urgency;         /* enum mv_notification_urgency */
    mv_notification_fn callback; /* may be NULL */
    void *userdata;
} mv_notification_desc;

MV_EXTERN_C_BEGIN

/*
 * Show an OS notification. `out_id` (optional) receives a non-zero id for
 * mv_notification_close and the events. Delivery is asynchronous: when the
 * desktop has no notification service the callback gets
 * MV_NOTIFICATION_EVENT_FAILED.
 */
MV_WINDOW_API mv_result mv_notification_show(const mv_notification_desc *desc, uint32_t *out_id);
MV_WINDOW_API mv_result mv_notification_close(uint32_t id);

MV_EXTERN_C_END

/* ========================================================================= */
/* Phase 6: appearance, opening links, watching files                       */
/* ========================================================================= */

/* What the desktop says about how apps should look (mv_desktop_get_appearance).
 *
 *                 Windows                          Linux
 *   accent        HKCU ...\Explorer\Accent         XDG Desktop Portal Settings
 *                 AccentColorMenu (DWM fallback)   org.freedesktop.appearance
 *                                                  accent-color; without it
 *                                                  (Ubuntu 24.04)
 *                                                  the Yaru theme's color, from
 *                                                  org.gnome.desktop.interface
 *                                                  gtk-theme
 *   color scheme  ...\Themes\Personalize           org.freedesktop.appearance
 *                 AppsUseLightTheme                color-scheme
 *   motion        SPI_GETCLIENTAREAANIMATION       org.gnome.desktop.interface
 *                 ("Animation effects")            enable-animations
 *
 * MIYOV_APPEARANCE=off reports nothing (has_* false), for tests and for
 * apps that want their own look regardless of the desktop. */
enum mv_appearance_scheme {
    MV_APPEARANCE_SCHEME_NO_PREFERENCE = 0,
    MV_APPEARANCE_SCHEME_DARK = 1,
    MV_APPEARANCE_SCHEME_LIGHT = 2
};

typedef struct mv_appearance {
    uint32_t struct_size;  /* sizeof(mv_appearance), set by the caller */
    bool has_accent;       /* the desktop has an accent color */
    mv_color accent;       /* opaque sRGB */
    uint32_t color_scheme; /* enum mv_appearance_scheme */
    bool reduced_motion;   /* the user turned animations off */
} mv_appearance;

/* Called on the UI thread after the desktop's appearance changed. */
typedef void (*mv_appearance_fn)(const mv_appearance *appearance, void *userdata);

/* Called on the UI thread when a watched file or folder changed
 * (mv_file_watch_add). `path` is the watched path. Changes are coalesced:
 * one call per 100 ms burst of writes. */
typedef void (*mv_file_watch_fn)(const char *path, void *userdata);

MV_EXTERN_C_BEGIN

/* The current appearance. Never blocks for long: on Linux the first call
 * asks the portal (on the D-Bus thread, at most 250 ms) and the answer is
 * cached; later changes arrive through mv_desktop_watch_appearance. */
MV_WINDOW_API mv_result mv_desktop_get_appearance(mv_appearance *out_appearance);
/* Call `callback` whenever the appearance changes (WM_SETTINGCHANGE and
 * WM_DWMCOLORIZATIONCOLORCHANGED on Windows, the portal's SettingChanged
 * signal on Linux). Costs no wakeups while nothing changes. */
MV_WINDOW_API mv_result mv_desktop_watch_appearance(mv_appearance_fn callback, void *userdata,
                                                    uint32_t *out_watch_id);
MV_WINDOW_API mv_result mv_desktop_unwatch_appearance(uint32_t watch_id);
/* Test hook: deliver `appearance` to the watchers (and to later
 * mv_desktop_get_appearance calls) as if the desktop had sent it; NULL
 * returns to the desktop's own values. */
MV_WINDOW_API mv_result mv_desktop_simulate_appearance(const mv_appearance *appearance);

/*
 * Open `url` (http, https, mailto or file) with the desktop's handler:
 * ShellExecuteW on Windows, the portal's OpenURI then xdg-open on Linux.
 * Returns at once; MV_ERROR_INVALID_ARGUMENT for other schemes or control
 * characters. MIYOV_OPEN_URL_LOG=<file> appends the URL to that file
 * instead of opening it (tests).
 */
MV_WINDOW_API mv_result mv_desktop_open_url(const char *url_utf8);

/*
 * Watch a file or a folder (not recursive) for changes: inotify on Linux,
 * ReadDirectoryChangesW on Windows, each on one helper thread that sleeps
 * in the kernel (0 wakeups while nothing changes). Watching a file watches
 * its folder and reports only that file (editors that save by renaming a
 * new file over the old one are seen). `out_watch_id` receives a non-zero
 * id. Used by Python hot reload.
 */
MV_WINDOW_API mv_result mv_file_watch_add(const char *path_utf8, mv_file_watch_fn callback, void *userdata,
                                          uint32_t *out_watch_id);
MV_WINDOW_API mv_result mv_file_watch_remove(uint32_t watch_id);
MV_WINDOW_API uint32_t mv_file_watch_count(void);

MV_EXTERN_C_END

#endif /* MIYOV_DESKTOP_H */
