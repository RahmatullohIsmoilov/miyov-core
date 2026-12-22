// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Private to miyov-window: the platform side of miyov/desktop.h.
//
// desktop.cpp checks arguments, owns the C handles and brings every result
// back to the UI thread. desktop_win32.cpp and desktop_linux.cpp implement
// the functions below; their callbacks may run on any thread.

#pragma once

#include "miyov/desktop.h"
#include "window_impl.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace miyov::window::desktop {

struct AppInfo {
    std::string id;           // reverse-DNS id
    std::string display_name; // what people read
};
// Filled with defaults on first use. UI thread.
const AppInfo &app_info();

struct FileDialogRequest {
    uint32_t kind = MV_FILE_DIALOG_OPEN;
    uint32_t flags = 0;
    mv_window *parent = nullptr;
    std::string parent_handle; // portal "x11:<hex>" (Linux), filled on the UI thread
    std::string title;
    std::string accept_label;
    std::string folder;
    std::string file_name;
    std::vector<std::pair<std::string, std::string>> filters; // name, "*.a;*.b"
    uint32_t filter_index = 0;
};

struct MessageBoxRequest {
    mv_window *parent = nullptr;
    std::string parent_handle;
    std::string title;
    std::string message;
    std::string detail;
    uint32_t icon = MV_MESSAGE_INFO;
    uint32_t buttons = MV_MESSAGE_BUTTONS_OK;
    uint32_t default_button = MV_MESSAGE_BUTTON_NONE;
};

struct DialogOutcome {
    mv_result status = MV_ERROR_UNKNOWN;
    std::vector<std::string> paths;
    uint32_t filter_index = UINT32_MAX;
    uint32_t button = MV_MESSAGE_BUTTON_NONE;
    std::string backend = "none";
};

// Called exactly once, from any thread.
using DialogDone = std::function<void(DialogOutcome)>;

// Start a dialog; `done` reports the outcome. An error return means `done`
// will not be called.
mv_result platform_file_dialog(FileDialogRequest request, DialogDone done);
mv_result platform_message_box(MessageBoxRequest request, DialogDone done);
// Called on the UI thread before a dialog shows / after it is answered (the
// Windows backend disables and re-enables the parent).
void platform_dialog_parent(mv_window *parent, bool dialog_open);

// ---- tray ------------------------------------------------------------------

struct IconData {
    int32_t width = 0;
    int32_t height = 0;
    std::vector<uint8_t> rgba; // straight alpha, tightly packed
};

struct TrayItem {
    uint32_t id = 0;
    uint32_t parent_id = 0;
    std::string label;
    uint32_t flags = 0;
};

// Events from the platform tray, any thread: delivered to the tray with
// this serial on the UI thread if it still exists.
void tray_emit(uint64_t tray_serial, uint32_t type, uint32_t item_id, int32_t x, int32_t y);
void tray_set_status(uint64_t tray_serial, uint32_t status);

class TrayImpl {
  public:
    TrayImpl() = default;
    TrayImpl(const TrayImpl &) = delete;
    TrayImpl &operator=(const TrayImpl &) = delete;
    virtual ~TrayImpl() = default;
    virtual mv_result set_icon(const IconData &icon) = 0;
    virtual mv_result set_tooltip(const std::string &tooltip) = 0;
    virtual mv_result set_menu(const std::vector<TrayItem> &items) = 0;
    virtual mv_result set_item_flags(uint32_t id, uint32_t flags) = 0;
    virtual mv_result simulate(uint32_t type, uint32_t item_id) = 0;
};

// nullptr with *out_result set on failure.
std::unique_ptr<TrayImpl> platform_tray_create(uint64_t serial, const IconData &icon, const std::string &tooltip,
                                               mv_result *out_result);

// ---- notifications -------------------------------------------------------------

struct NotificationRequest {
    uint32_t id = 0; // ours
    std::string title;
    std::string body;
    IconData icon; // empty = none
    std::vector<std::string> actions;
    uint32_t urgency = MV_NOTIFICATION_NORMAL;
};

// Events, any thread (delivered to the callback on the UI thread; DISMISSED
// and FAILED end the notification).
void notification_emit(uint32_t id, uint32_t type, uint32_t action_index);

mv_result platform_notification_show(const NotificationRequest &request);
mv_result platform_notification_close(uint32_t id);

// ---- Phase 6: appearance and links -------------------------------------------------

// Read the desktop's appearance (UI thread; quick: the registry on
// Windows, the cached portal answer on Linux, whose first call waits at
// most 250 ms). False when the desktop says nothing.
bool platform_read_appearance(mv_appearance &out);
// Start listening for changes (idempotent). Changes call
// appearance_changed().
void platform_watch_appearance();
// Any thread: the desktop's appearance may have changed; re-read on the UI
// thread and tell the watchers if it did.
void appearance_changed();
// Open a checked URL with the desktop's handler. Returns at once.
mv_result platform_open_url(const std::string &url);

// Labels with "&" access keys: "&Open" -> "Open" (Windows keeps them).
std::string strip_access_keys(const std::string &label);
// The executable's file name without directory or extension.
std::string executable_name();

} // namespace miyov::window::desktop
