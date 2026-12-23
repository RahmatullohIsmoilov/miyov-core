# Phase 5 checklist: desktop integration

Phase 5 connects MiyovUI to the desktop around it:

1. **Native dialogs**: file open/save, folder picker and message boxes
   (`include/miyov/desktop.h`). Windows uses `IFileDialog` and
   `TaskDialogIndirect` (MessageBoxW as fallback) on their own STA thread.
   Linux uses the XDG Desktop Portal over D-Bus, then `kdialog` or `zenity`.
   It needs no GTK in-process. Where none of them exists, Framework mode
   shows its own built-in dialogs (`mv_ui_file_dialog_show`, `mv_ui_message_box_show`).
2. **Tray icon with a menu** (`Shell_NotifyIconW` on Windows,
   StatusNotifierItem + `com.canonical.dbusmenu` on Linux) and **OS
   notifications** (WinRT toasts on Windows, `org.freedesktop.Notifications`
   on Linux), with actions and click events.
3. **Drag and drop**: files and text from the OS into the app (OLE
   `IDropTarget`, XDND v5, `wl_data_device`), out of the app
   (`mv_window_start_drag`), and between widgets and windows
   (`mv_widget_set_drag_source` / `mv_widget_set_drop_target`). Accepting
   targets get a highlight. The keyboard alternative is
   Ctrl+Shift+D, Tab / Shift+Tab, Enter, Escape.
4. **Several windows**: several top-level windows per app, owned windows
   (`mv_window_set_owner`, `mv_ui_window_set_owner`), reparenting a widget
   subtree between windows (`mv_widget_reparent`) and pop-outs
   (`mv_widget_pop_out` / `mv_widget_dock`, the close button docks).
5. **Budgets**: the idle budgets hold with a tray icon and three windows
   open (`desktop_demo --measure-idle`).

Everything is a C11 API in Layer 1 (`miyov-window`) or Layer 2 (`miyov-ui`,
built only on the public headers), and is reachable from Python:
`import miyov.core` (dialogs, tray, notifications, windows, OS drag and
drop) and `import miyov` (windows, owners, pop-outs, widget drag and drop,
built-in dialogs).

Reference machines:

- **Windows 11**, Visual Studio Developer Command Prompt, repository at
  `D:\hppppppp\My_Projects\miyovcore\miyov-core`.
- **Ubuntu 24.04 in VirtualBox**, GNOME, repository at `~/miyov-core`.

## What runs automatically

| Check | Where | What it proves |
|---|---|---|
| `test_desktop_window` | ctest, every OS, ASan/UBSan | Layer 1: owned windows, the loop's tasks and retain count, drops from outside (simulated), drags between two windows of the process (copy, move, refused, cancelled), argument checks for every dialog, tray and notification call, and that every service reports `MV_ERROR_UNSUPPORTED` instead of hanging when the desktop has none |
| `test_desktop_dbus` | ctest, Linux, private `dbus-run-session` | the real D-Bus paths against fake services (`tests/tools/mock_desktop`): portal file chooser (open, save, cancel), a fake `zenity` on `PATH`, tray registration with a watcher, Activate and a dbusmenu click, notifications clicked, answered with a button, expired and closed |
| `test_desktop_ui` | ctest, every OS, ASan/UBSan | Layer 2: windows and owners, reparenting (focus, a11y nodes and connections move with the subtree), pop-out and dock both ways, pointer drags (4 px threshold, highlight, refusal, Escape, leaving the window becomes an OS drag), keyboard drags across windows, files from the OS, built-in dialogs driven by keys, dialogs dismissed when the app goes |
| `python.desktop` | ctest with `MIYOV_BUILD_PYTHON`, CI Python job (Ubuntu and Windows) | the same features from Python, in `miyov.core` and `miyov`, with the GIL released while dialogs, drags and layout run |
| `native.dnd.x11` | `-L native`, Linux | real XDND between two MiyovUI windows and a foreign Xlib client in both directions (copy, move, refused, Escape, leave, files only), `WM_TRANSIENT_FOR` for owned windows |
| `native.dnd.wayland.sway` | `-L native`, Linux with sway | real `wl_data_device` drags between two windows and another process in both directions |
| `native.desktop.win32` | `-L native`, Windows | real dialogs found by title and answered (IFileDialog, TaskDialog, MessageBoxW), the parent disabled meanwhile, the tray icon's window messages, a toast, owned windows (`GWLP_HWNDPARENT`), OLE drag and drop with SendInput between two windows and a foreign window in both directions |
| `run.desktop_demo`, `budget.idle.desktop_demo` | ctest | the demo runs. After keyboard drags between windows and a pop-out round trip, three windows open and a tray icon idle under 20 MB private, at 0% CPU and at most 1 wakeup per second across all threads |
| `budget.idle_tray.desktop_demo` | ctest, Linux | the same with the tray icon registered with a (fake) tray host on a private session bus, so its D-Bus connection is idle too |
| `native.desktop_demo.win32` | `-L native`, Windows | the demo used like a person would, with real mouse and keyboard input and UI Automation (as Narrator reads it): the Open dialog with the "Text files" filter and two files, Save as with `basket.txt` suggested and the replace question, a folder picked; the TaskDialog (Yes / No / Cancel, No the default, Escape is Cancel, Yes empties the basket); the tray icon found in the taskbar, clicked, its menu read and Quit; Banana dragged into the Basket (outlined meanwhile), Cherry into a RichEdit window of another process, files from that process into the Basket; the keyboard drag (Narrator's focus and the active window follow it into Notes and back); Notes owned, without a taskbar button, above the main window and minimized with it; the Inspector popped out and docked by its close button |
| `native.desktop_demo.x11` | `-L native`, Linux, private Xvfb + openbox + AT-SPI | the same on X11, read as Orca reads it: zenity's file dialogs (filter, two files, replace question, folder) and message box; Banana into the Basket with the outline, Cherry dragged into gedit, text selected in gedit dragged into the Basket; the keyboard drag with the focus and the active window following into Notes and back; Notes transient for the main window, above it and minimized with it; the pop-out and dock |
| `native.desktop_demo.sway` | `-L native`, Linux, private headless sway | the tray icon in a real waybar tray (StatusNotifierItem): its pixels in the bar, a left click reaching the app, the right-click menu (dbusmenu) with Show windows, Send a notification and Quit; the notification in a real mako with the app's text and both buttons, "Open basket" reaching the app; Quit ending the app with exit code 0 |
| CI only | GitHub Actions | the demo's idle budget on Xvfb, weston and a real Win32 desktop with a `Shell_NotifyIcon` icon |

## Get the code and build

Until the Phase 5 PR is merged, the code is on the branch
`claude/project-thread-n1u2o5`. After the merge, use `main`.

**Windows 11** (Developer Command Prompt):

```bat
cd /d D:\hppppppp\My_Projects\miyovcore\miyov-core
git fetch origin
git checkout claude/project-thread-n1u2o5
git pull
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release --output-on-failure
ctest --preset windows-native -R "native.desktop" --output-on-failure -V
build\windows-release\examples\desktop_demo.exe --exercise --measure-idle 10
build\windows-release\examples\desktop_demo.exe
```

`native.desktop.win32` and `native.desktop_demo.win32` open dialogs, click
the tray icon and drag with the real mouse for about two minutes: leave the
mouse and keyboard alone while they run. They stop (ABORT) rather than
send a key to another app's window.

Python (once: `pip install nanobind`):

```bat
cmake --preset windows-python
cmake --build --preset windows-python
ctest --preset windows-python -R python --output-on-failure
```

**Ubuntu 24.04:**

```bash
cd ~/miyov-core
git fetch origin && git checkout claude/project-thread-n1u2o5 && git pull
cmake --preset linux-release && cmake --build --preset linux-release
ctest --preset linux-release --output-on-failure
ctest --preset linux-native -R "native[.](dnd|desktop_demo)" --output-on-failure -V
./build/linux-release/examples/desktop_demo --exercise --measure-idle 10
./build/linux-release/examples/desktop_demo
```

The native tests start their own private X server, sway session, tray
(waybar), notification server (mako) and AT-SPI bus, so nothing happens on
your desktop. They need
`sudo apt install xvfb openbox sway grim waybar mako-notifier zenity gedit at-spi2-core python3-pyatspi`.
Without those they are reported as skipped.

Python (once: `pip install nanobind`):

```bash
cmake --preset linux-python && cmake --build --preset linux-python
ctest --preset linux-python -R python --output-on-failure
```

## What still needs a person

The tests above do items 1 to 8 of the earlier list by program on both
systems: dialogs, message boxes, the tray icon and its menu, notifications
(mako on Linux), drags to and from another app, the keyboard drag, owned
windows, pop-outs and the idle budgets. What they can't do is look at the
parts that GNOME or the Windows shell draw, or listen to a screen reader.
Once per release, start `desktop_demo` (above) and check:

1. **GNOME's file dialogs (Ubuntu).** On GNOME the dialogs come from the
   XDG Desktop Portal, not zenity. "Open..." shows the "Text files" filter
   and allows two files; "Save as..." suggests `basket.txt`; the status
   line ends with "(portal)".
2. **The tray icon in the shell.** The blue square is in the notification
   area (Windows) or in Ubuntu's top bar (the AppIndicator extension, on by
   default), and its tooltip reads "MiyovUI desktop demo". On Windows the
   menu also opens from the keyboard: Win+B, arrows to the icon, Shift+F10.
3. **Toasts and GNOME notifications.** "Notify" shows a Windows toast or a
   GNOME notification with the icon and the "Open basket" and "Dismiss"
   buttons. Clicking a button shows up on the status line.
4. **Drags from real file managers and browsers.** Drag a file from
   Explorer or Files into the Basket: its path is listed. Drag selected text
   from a browser into the Basket.
5. **Screen reader speech.** With Narrator or Orca on: Tab to Apple,
   Ctrl+Shift+D, Tab. The target's name is read as the outline moves to
   Notes and back.

## Notes

- zenity 4 (Ubuntu 24.04) suggests a save name only for a file that
  already exists, so `basket.txt` is not pre-filled there (the portal and
  kdialog fill it in), and Escape in its Yes / No / Cancel box answers No.
- A keyboard drag whose target is in another window activates that window
  (`mv_window_activate`), because screen readers only follow the focus of
  the active window. Enter or Escape returns to the window it started in.
- Linux dialog backend order: portal, then `kdialog` on KDE (otherwise
  `zenity`), then the other helper, then Framework mode's built-in dialogs.
  `MIYOV_DIALOG_BACKEND=portal|kdialog|zenity|none` forces one (`none` also
  on Windows: every dialog reports `MV_ERROR_UNSUPPORTED`). In Framework
  mode `builtin` forces the built-in dialogs.
- `MIYOV_TASKDIALOG=0` makes Windows message boxes use `MessageBoxW`.
- GNOME shows tray icons only with the AppIndicator extension (on by
  default in Ubuntu). Without a tray host the icon reports
  `MV_TRAY_STATUS_UNAVAILABLE` and appears when a host starts.
- Windows toasts need an app id with a Start menu shortcut. MiyovUI
  registers the app id given to `mv_desktop_set_app_info` for the current
  user, so toasts work for unpackaged apps.
