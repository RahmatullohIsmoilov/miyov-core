# Phase 5 checklist: desktop integration

Phase 5 connects VexelUI to the desktop around it:

1. **Native dialogs**: file open/save, folder picker and message boxes
   (`include/vexel/desktop.h`). Windows uses `IFileDialog` and
   `TaskDialogIndirect` (MessageBoxW as fallback) on their own STA thread.
   Linux uses the XDG Desktop Portal over D-Bus, then `kdialog` or `zenity`.
   It needs no GTK in-process. Where none of them exists, Framework mode
   shows its own built-in dialogs (`vx_ui_file_dialog`, `vx_ui_message_box`).
2. **Tray icon with a menu** (`Shell_NotifyIconW` on Windows,
   StatusNotifierItem + `com.canonical.dbusmenu` on Linux) and **OS
   notifications** (WinRT toasts on Windows, `org.freedesktop.Notifications`
   on Linux), with actions and click events.
3. **Drag and drop**: files and text from the OS into the app (OLE
   `IDropTarget`, XDND v5, `wl_data_device`), out of the app
   (`vx_window_start_drag`), and between widgets and windows
   (`vx_widget_set_drag_source` / `vx_widget_set_drop_target`). Accepting
   targets get a highlight. The keyboard alternative is
   Ctrl+Shift+D, Tab / Shift+Tab, Enter, Escape.
4. **Several windows**: several top-level windows per app, owned windows
   (`vx_window_set_owner`, `vx_ui_window_set_owner`), reparenting a widget
   subtree between windows (`vx_widget_reparent`) and pop-outs
   (`vx_widget_pop_out` / `vx_widget_dock`, the close button docks).
5. **Budgets**: the idle budgets hold with a tray icon and three windows
   open (`desktop_demo --measure-idle`).

Everything is a C11 API in Layer 1 (`vexel-window`) or Layer 2 (`vexel-ui`,
built only on the public headers), and is reachable from Python:
`import vexel.core` (dialogs, tray, notifications, windows, OS drag and
drop) and `import vexel` (windows, owners, pop-outs, widget drag and drop,
built-in dialogs).

Reference machines:

- **Windows 11**, Visual Studio Developer Command Prompt, repository at
  `D:\hppppppp\My_Projects\vexelcore\vexel-core`.
- **Ubuntu 24.04 in VirtualBox**, GNOME, repository at `~/vexel-core`.

## What runs automatically

| Check | Where | What it proves |
|---|---|---|
| `test_desktop_window` | ctest, every OS, ASan/UBSan | Layer 1: owned windows, the loop's tasks and retain count, drops from outside (simulated), drags between two windows of the process (copy, move, refused, cancelled), argument checks for every dialog, tray and notification call, and that every service reports `VX_ERROR_UNSUPPORTED` instead of hanging when the desktop has none |
| `test_desktop_dbus` | ctest, Linux, private `dbus-run-session` | the real D-Bus paths against fake services (`tests/tools/mock_desktop`): portal file chooser (open, save, cancel), a fake `zenity` on `PATH`, tray registration with a watcher, Activate and a dbusmenu click, notifications clicked, answered with a button, expired and closed |
| `test_desktop_ui` | ctest, every OS, ASan/UBSan | Layer 2: windows and owners, reparenting (focus, a11y nodes and connections move with the subtree), pop-out and dock both ways, pointer drags (4 px threshold, highlight, refusal, Escape, leaving the window becomes an OS drag), keyboard drags across windows, files from the OS, built-in dialogs driven by keys, dialogs dismissed when the app goes |
| `python.desktop` | ctest with `VEXEL_BUILD_PYTHON`, CI Python job (Ubuntu and Windows) | the same features from Python, in `vexel.core` and `vexel`, with the GIL released while dialogs, drags and layout run |
| `native.dnd.x11` | `-L native`, Linux | real XDND between two VexelUI windows and a foreign Xlib client in both directions (copy, move, refused, Escape, leave, files only), `WM_TRANSIENT_FOR` for owned windows |
| `native.dnd.wayland.sway` | `-L native`, Linux with sway | real `wl_data_device` drags between two windows and another process in both directions |
| `native.desktop.win32` | `-L native`, Windows | real dialogs found by title and answered (IFileDialog, TaskDialog, MessageBoxW), the parent disabled meanwhile, the tray icon's window messages, a toast, owned windows (`GWLP_HWNDPARENT`), OLE drag and drop with SendInput between two windows and a foreign window in both directions |
| `run.desktop_demo`, `budget.idle.desktop_demo` | ctest | the demo runs. After keyboard drags between windows and a pop-out round trip, three windows open and a tray icon idle under 20 MB private, at 0% CPU and at most 1 wakeup per second across all threads |
| `budget.idle_tray.desktop_demo` | ctest, Linux | the same with the tray icon registered with a (fake) tray host on a private session bus, so its D-Bus connection is idle too |
| CI only | GitHub Actions | the demo's idle budget on Xvfb, weston and a real Win32 desktop with a `Shell_NotifyIcon` icon |

## Get the code and build

Until the Phase 5 PR is merged, the code is on the branch
`claude/project-thread-n1u2o5`. After the merge, use `main`.

**Windows 11** (Developer Command Prompt):

```bat
cd /d D:\hppppppp\My_Projects\vexelcore\vexel-core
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

`native.desktop.win32` opens dialogs and drags with the real mouse for
about 30 seconds: leave the mouse and keyboard alone while it runs.

Python (once: `pip install nanobind`):

```bat
cmake --preset windows-python
cmake --build --preset windows-python
ctest --preset windows-python -R python --output-on-failure
```

**Ubuntu 24.04:**

```bash
cd ~/vexel-core
git fetch origin && git checkout claude/project-thread-n1u2o5 && git pull
cmake --preset linux-release && cmake --build --preset linux-release
ctest --preset linux-release --output-on-failure
ctest --preset linux-native -R "native.dnd" --output-on-failure -V
./build/linux-release/examples/desktop_demo --exercise --measure-idle 10
./build/linux-release/examples/desktop_demo
```

The native drag tests start their own private X server and sway session,
so nothing happens on your desktop. They need `sudo apt install xvfb sway
grim`. Without those they are reported as skipped.

Python (once: `pip install nanobind`):

```bash
cmake --preset linux-python && cmake --build --preset linux-python
ctest --preset linux-python -R python --output-on-failure
```

## What still needs a person

The tests answer the dialogs, click the tray icon and drag with synthetic
input. They can't see what the shell draws. Once per release, start
`desktop_demo` (above) and check:

1. **Dialogs.** "Open..." shows the system file dialog (Windows Explorer
   style. On GNOME the portal's dialog), with the "Text files" filter and
   multiple selection. "Save as..." suggests `basket.txt` and asks before
   replacing a file. "Choose folder..." picks a folder. The status line
   names what was chosen and who showed the dialog. While a dialog is
   open, the main window takes no input but keeps painting.
2. **Message box.** "Empty basket..." asks with Yes / No / Cancel. No is
   the default. Escape answers Cancel. Yes empties the basket.
3. **Tray.** The icon (a blue square) is in the notification area
   (Windows) or the top bar (Ubuntu's AppIndicator extension, which is on
   by default). Its tooltip reads "VexelUI desktop demo". Its menu has Show
   windows, Send a notification, a separator and Quit. On Windows the menu
   works from the keyboard too: Win+B, arrows to the icon, Shift+F10.
4. **Notifications.** "Notify" (or the tray menu item) shows a toast or a
   GNOME notification with the icon and the "Open basket" and "Dismiss"
   buttons. Clicking it or a button shows up on the status line.
5. **Drag and drop.** Drag Apple into the Basket: the Basket is outlined
   while the pointer is over it. Drag Banana into the Notes window. Drag
   Cherry into Notepad or gedit: the text arrives there. Drag a file from
   Explorer or Files into the Basket: its path is listed. Drag text from
   a browser into the Basket.
6. **Keyboard drag.** Tab to Apple, Ctrl+Shift+D, Tab moves the outline
   from the Basket to Notes and back. Enter drops, Escape cancels. With
   Narrator or Orca on, the target's name is read as the outline moves.
7. **Windows.** Notes stays above the main window, has no taskbar button of
   its own and minimizes with it. "Pop out / dock Inspector" moves the
   Inspector into its own window, and its close button puts it back.
8. **Idle.** With all three windows and the tray icon there, leave the demo
   alone for 10 seconds. Task Manager (Details tab, "Memory (private
   working set)") or `top -p $(pgrep desktop_demo)` shows 0% CPU and well
   under 20 MB. The `--measure-idle 10` run above prints the same numbers
   and PASS.

Quit from the tray menu. The demo keeps running with every window closed
while its tray icon exists.

## Notes

- Linux dialog backend order: portal, then `kdialog` on KDE (otherwise
  `zenity`), then the other helper, then Framework mode's built-in dialogs.
  `VEXEL_DIALOG_BACKEND=portal|kdialog|zenity|none` forces one (`none` also
  on Windows: every dialog reports `VX_ERROR_UNSUPPORTED`). In Framework
  mode `builtin` forces the built-in dialogs.
- `VEXEL_TASKDIALOG=0` makes Windows message boxes use `MessageBoxW`.
- GNOME shows tray icons only with the AppIndicator extension (on by
  default in Ubuntu). Without a tray host the icon reports
  `VX_TRAY_STATUS_UNAVAILABLE` and appears when a host starts.
- Windows toasts need an app id with a Start menu shortcut. VexelUI
  registers the app id given to `vx_desktop_set_app_info` for the current
  user, so toasts work for unpackaged apps.
