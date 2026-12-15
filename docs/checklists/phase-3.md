# Phase 3 checklist: framework, chrome presets and widgets

Phase 3 adds Layer 2 (`vexel-ui`, `include/vexel/ui.h`): the retained
widget tree, signals, the Tab focus ring, shortcuts, `vx_app_run()`, the
`MACOS` / `WIN11` / `LINUX` chrome presets and the 12 core widgets
(Button, Label, TextInput, ScrollView, ListView, Checkbox, Toggle,
RadioGroup, Slider, Dropdown, Modal, ContextMenu). Most of it is checked by
programs. This page lists what runs automatically, the exact commands for
the two reference machines, and the short list that needs a person.

Reference machines:

- **Windows 11**, Visual Studio Developer Command Prompt, repository at
  `D:\hppppppp\My_Projects\vexelcore\vexel-core`, display at 125%.
- **Ubuntu 24.04 in VirtualBox**, GNOME on X11, repository at `~/vexel-core`.

## What runs automatically

| Check | Where | What it proves |
|---|---|---|
| `test_framework` | ctest, every OS, ASan/UBSan | tree, signals, Tab ring order and wrap, every widget's keys, clipboard, undo/redo, Shift+F10 menus, modal focus trap, chrome and theme switching, run loop |
| `bench_framework` (+ `.scale1_5`, `.scale2`) | ctest label `bench` | ~550 widgets, 20 KB multi-script text, 10,000-row list: every frame < 16.7 ms and input to present <= 16.7 ms (scale 2 is reported only) |
| `bench.startup.framework`, `bench.startup.library` | ctest label `bench` | process start to first presented frame < 100 ms warm (`widget_gallery`, `hello_window`) |
| `budget.idle.widget_gallery`, `budget.list10k.widget_gallery` | ctest | < 20 MB private and 0% CPU idle, < 30 MB with the 10,000-row list scrolled |
| `native.latency.x11` / `native.latency.win32` | `-L native` | a real key press (XTest / SendInput) to the presented frame <= 16.7 ms |
| `native.gallery.atspi.x11` | `-L native`, Linux | all 12 widgets read and operated through AT-SPI the way Orca does |
| `native.gallery.checklist.x11` | `-L native`, Linux (openbox, and mutter in CI) | manual steps 1-9, 11 and 12 below, done with real clicks, drags and keys (XTest) on the real gallery and checked through AT-SPI, screen pixels and `/proc` |
| `native.gallery.pinyin.x11` | `-L native`, Linux | step 6 with real Pinyin: a private IBus types "nihao" + Space into Name and gets 你好 |
| `native.gallery.win32` | `-L native`, Windows | manual steps 1-10 and 12 below, done with SendInput on the real gallery and checked through UI Automation (what Narrator reads), screen pixels and the gallery's process counters |
| `layering` | ctest | `src/framework` includes only `<vexel/*.h>` |
| CI only | GitHub Actions | the gallery on Xvfb, weston and a Win32 window (idle and list budgets), under ASan on X11 and Wayland |

## Get the code and build

Until the Phase 3 PR is merged, the code is on the branch
`claude/project-thread-cdtvo2`. After the merge, use `main`.

**Windows 11** (Developer Command Prompt):

```bat
cd /d D:\hppppppp\My_Projects\vexelcore\vexel-core
git fetch origin
git checkout claude/project-thread-cdtvo2
git pull
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release
ctest --preset windows-native
set GAL=build\windows-release\examples\widget_gallery.exe
```

The `budget.idle.*` tests measure real windows while they idle, for about
22 seconds each (10 s on Windows, after the idle GPU release). Park the
mouse on the taskbar and don't type until they finish.
`native.latency.win32` types into its own window: leave the keyboard and
mouse alone while it runs. If your active keyboard has an input method
(Microsoft Pinyin), it switches its own window to a plain keyboard and back.

**Ubuntu 24.04:**

```bash
cd ~/vexel-core
git fetch origin && git checkout claude/project-thread-cdtvo2 && git pull
cmake --preset linux-release && cmake --build --preset linux-release
ctest --preset linux-release
ctest --preset linux-native
GAL=./build/linux-release/examples/widget_gallery
```

The native tests start their own private X server and D-Bus, so nothing
happens on your desktop while they run. `native.gallery.checklist.x11`
needs a window manager in that private server (`sudo apt install openbox`;
or run it under GNOME's own with
`VEXEL_TEST_X11_WM="mutter --x11 --replace" ctest --preset linux-native -R native.gallery`),
and `native.gallery.pinyin.x11` needs `sudo apt install ibus ibus-libpinyin`.
Without them they print SKIP. `ctest --preset linux-asan` and
`windows-asan` run the unit tests under the sanitizers.

## The checklist, automated

The 12 steps below are now done by programs, the way a person does them:

```bat
ctest --preset windows-native -R native.gallery --output-on-failure -V
```

```bash
ctest --preset linux-native -R native.gallery --output-on-failure -V
```

On Windows the test moves the real mouse and types into the gallery for
about a minute: leave the mouse and keyboard alone. Before every click it
checks that the gallery is under the cursor, and before every key that the
gallery is the foreground window; otherwise it sends nothing and stops with
`ABORT`. It copies "mat" in step 6 and then puts back text you had copied
(an image or files on the clipboard are not kept). If your keyboard is
Microsoft Pinyin, it switches the gallery to a plain keyboard and back.
For the scale check your whole screen goes to the next scale (125% ->
150%) for a few seconds and comes back; if the test is stopped in between,
set it back in Settings > System > Display > Scale. For the snap layouts
check it opens small white test windows over the gallery, one at a
time. They found that extending the DWM frame 1 px into the window on
every side (done to keep the drop shadow) hides the flyout, so the
backend now extends it only at the bottom edge. Transparent windows with
Mica or system acrylic need the frame over the whole window; the usual
`MARGINS{-1,-1,-1,-1}` hides the flyout the same way, so the backend
extends it up from the bottom edge instead, and the test checks the
flyout on a transparent Mica window too.

| Step | Ubuntu (`native.gallery.checklist.x11`) | Windows (`native.gallery.win32`) |
|---|---|---|
| 1 Chrome switch | automated | automated |
| 2 Drag, double-click, resize | automated | automated; the snap layouts flyout too: the test hovers the maximize button and looks for the shell's flyout window (Windows 11), after hovering a normal window, a minimal custom title bar and a plain VexelUI window, so a missing flyout says where it is lost |
| 3 Caption buttons | automated (the window comes back the way a taskbar asks) | automated (`SW_RESTORE`, as the taskbar does) |
| 4 Dark mode | automated (screen pixels) | automated (screen pixels) |
| 5 Keyboard only | automated | automated |
| 6 Typing, clipboard, undo | automated; Pinyin in `native.gallery.pinyin.x11` | automated (plain keyboard; Microsoft Pinyin is covered by `native.ime_keys.win32`) |
| 7 Context menu | automated | automated |
| 8 Dialog | automated | automated |
| 9 DPI | automated (Xft.dpi 96 -> 144 -> 96) | automated: the display scale goes one step up (125% -> 150%) the way Settings changes it and back, and with a second monitor at another scale the gallery is moved there and back |
| 10 Narrator | - | automated: names, control types, toggle states, slider value, "row 5 of 10000" |
| 11 Orca / Accerciser | automated (interfaces, roles, "1 of 10000") | - |
| 12 Idle | automated (`/proc`) | automated (process counters, as Task Manager) |

What still needs a person, once per release:

- **Hearing** Narrator and Orca speak: the tests read exactly what the
  screen readers read, but not their voice output.
- **Looking**: text is sharp, nothing is clipped, dark mode looks right,
  on your real displays (125% on Windows).

## Manual checks

To check by hand (for the points above), start the gallery from the same
prompt: `%GAL%` on Windows, `$GAL` on Ubuntu. Each step says where to click.

1. **Chrome switch.** In the left column, under "Window style", click
   "Windows 11", then "macOS", then "Linux". The title bar changes at once
   each time (traffic lights on the left for macOS, three caption buttons on
   the right for Windows 11 and Linux), and the widgets below keep their size and text.
   Ctrl+Shift+M cycles the same three.
2. **Drag and resize with each preset.** For each of the three styles from
   step 1: drag the window by an empty part of the title bar, double-click
   the title bar (maximize, then double-click again to restore), and resize
   from the bottom-right corner. On Windows 11 also hover the maximize
   button: the snap layouts flyout appears.
3. **Caption buttons.** With "Windows 11" selected, click minimize, bring
   the window back from the taskbar, click maximize, then restore. Repeat
   with the macOS yellow and green lights.
4. **Dark mode.** Click the "Dark mode" switch. Everything turns dark,
   including the title bar. Press Ctrl+D: the switch moves back.
5. **Keyboard only.** Click the "Save" button once, then put the mouse
   away. Press Tab repeatedly: the focus ring visits Save, Open dialog,
   Name, Remember me, Dark mode, Window style, Volume, Accent color,
   Release notes, Files, and wraps to Save. Shift+Tab goes back. On each:
   Space toggles Remember me and Dark mode; arrows move Window style and
   Volume; Alt+Down opens Accent color, arrows and Enter pick a color;
   Up/Down/PageDown scroll Release notes and move in Files.
6. **Typing.** Tab to Name and type your name. Select part of it with
   Shift+Left, press Ctrl+C, End, Ctrl+V. Ctrl+Z undoes the paste,
   Ctrl+Y redoes it. Enter shows a greeting in the status line at the bottom.
   On Ubuntu, switch to IBus pinyin (Super+Space), type "nihao", pick 你好.
7. **Context menu.** Right-click the Name field: Cut, Copy, Paste, Select
   all. With Name focused, Shift+F10 opens the same menu; Escape closes it.
8. **Dialog.** Click "Open dialog…". The window dims, focus is on "Keep
   editing", Tab stays inside the dialog, Escape closes it.
9. **DPI (Windows).** Drag the gallery to a monitor with another scale (or
   change Settings > System > Display > Scale from 125% to 150% and back).
   Text stays sharp and the title bar keeps its height in proportion.
10. **Screen reader (Windows).** Start Narrator (Ctrl+Win+Enter). Tab
    through the gallery: Narrator reads each name, role and state ("Remember
    me, check box, not checked", "Volume, slider, 60"). Select a row in
    Files: it reads "row 5 of 10000". Turn Narrator off with Ctrl+Win+Enter.
11. **Screen reader (Ubuntu).** Open Accerciser, select "widget_gallery" in
    the left tree, open the IPython console tab and run
    `acc.getChildCount()` on the window, then `acc.get_interfaces()` on the
    Name entry: it lists Text and EditableText. With Orca on (Super+Alt+S),
    Tab through the gallery and listen as in step 10.
12. **Idle.** Leave the gallery alone for 10 seconds. Task Manager
    (Details tab, add the "Memory (private working set)" column) or
    `top -p $(pgrep widget_gallery)` shows 0% CPU and well under 20 MB.

Close the gallery with Ctrl+Q or its close button.
