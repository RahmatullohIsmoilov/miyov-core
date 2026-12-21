# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
"""VexelUI, Library mode (Layer 1): the caller owns the loop.

Windows with drag and drop and owners, native dialogs, the system tray and
OS notifications, on the public C11 API (vexel/window.h, vexel/desktop.h)::

    import vexel.core as vxc

    win = vxc.Window("Drop files here", 480, 320)
    win.set_drop_target(vxc.DragFormat.FILES)

    def on_event(e):
        if e["type"] in (vxc.Event.DRAG_ENTER, vxc.Event.DRAG_OVER):
            win.set_drop_action(vxc.DragAction.COPY)
        elif e["type"] == vxc.Event.DROP:
            print(win.drop_files())

    win.on_event(on_event)
    vxc.file_dialog(lambda r: print(r["paths"]), title="Open")
    while vxc.wait_events():
        pass

poll_events() and wait_events() run with the GIL released; callbacks run
on the calling (UI) thread with the GIL held.
"""

from ._vexel import api_version, api_version_string  # noqa: F401
from ._vexel import core as _core

DragAction = _core.DragAction
DragFormat = _core.DragFormat
Event = _core.Event
FileDialog = _core.FileDialog
MessageButton = _core.MessageButton
MessageButtons = _core.MessageButtons
MessageIcon = _core.MessageIcon
Notification = _core.Notification
Result = _core.Result
Tray = _core.Tray
TrayEvent = _core.TrayEvent
TrayItem = _core.TrayItem
TrayStatus = _core.TrayStatus
Urgency = _core.Urgency
Window = _core.Window
WindowFlag = _core.WindowFlag
backend_name = _core.backend_name
close_notification = _core.close_notification
dialog_pending_count = _core.dialog_pending_count
file_dialog = _core.file_dialog
loop_post = _core.loop_post
loop_release = _core.loop_release
loop_retain = _core.loop_retain
message_box = _core.message_box
notify = _core.notify
open_window_count = _core.open_window_count
poll_events = _core.poll_events
set_app_info = _core.set_app_info
tray_count = _core.tray_count
wait_events = _core.wait_events
wake = _core.wake
# Phase 6: appearance, links, file watching, printing.
ColorScheme = _core.ColorScheme
PrintJob = _core.PrintJob
appearance = _core.appearance
file_watch_add = _core.file_watch_add
file_watch_count = _core.file_watch_count
file_watch_remove = _core.file_watch_remove
open_url = _core.open_url
print_dpi_size = _core.print_dpi_size
printers = _core.printers
simulate_appearance = _core.simulate_appearance
unwatch_appearance = _core.unwatch_appearance
watch_appearance = _core.watch_appearance

__all__ = [
    "DragAction", "DragFormat", "Event", "FileDialog", "MessageButton", "MessageButtons", "MessageIcon",
    "Notification", "Result", "Tray", "TrayEvent", "TrayItem", "TrayStatus", "Urgency", "Window", "WindowFlag",
    "api_version", "api_version_string", "backend_name", "close_notification", "dialog_pending_count",
    "file_dialog", "loop_post", "loop_release", "loop_retain", "message_box", "notify", "open_window_count",
    "poll_events", "set_app_info", "tray_count", "wait_events", "wake",
    "ColorScheme", "PrintJob", "appearance", "file_watch_add", "file_watch_count", "file_watch_remove", "open_url",
    "print_dpi_size", "printers", "simulate_appearance", "unwatch_appearance", "watch_appearance",
]
