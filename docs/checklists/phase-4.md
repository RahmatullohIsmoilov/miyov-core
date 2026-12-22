# Phase 4 checklist: the core widget pack

Phase 4 adds 12 more Layer 2 widgets in `src/framework/`, built only on the
public `include/miyov/*.h` headers: TabView, ProgressBar, Tooltip,
TreeView (virtualized, expand/collapse), Menu/MenuBar (mnemonics and
shortcuts), SpinBox/NumberInput, multi-line TextArea (selection, clipboard,
undo/redo, IME), Splitter, Image, a basic Table, DatePicker and a basic
ColorPicker. Each one publishes its accessibility node and works from the
keyboard alone, in C++ and in Python (`import miyov`). Most of it is
checked by programs. This page lists what runs automatically, the exact
commands for the two reference machines, and the short list that needs a
person.

Reference machines:

- **Windows 11**, Visual Studio Developer Command Prompt, repository at
  `D:\hppppppp\My_Projects\miyovcore\miyov-core`, display at 125%.
- **Ubuntu 24.04 in VirtualBox**, GNOME on X11, repository at `~/miyov-core`.

## What runs automatically

| Check | Where | What it proves |
|---|---|---|
| `test_widget_pack` | ctest, every OS, ASan/UBSan | every pack widget's keys, mouse, signals, a11y node (role, name, value, states, levels, positions, shortcuts, table indexes), the Tab ring through all 12, TextArea clipboard/undo/redo/IME composition on a 2,000-paragraph document |
| `test_text` (`test_line_clusters`) | ctest | the new public `mv_text_layout_get_line_clusters()` the TextArea uses for screen-reader text positions |
| `test_bindings.py` | CI Python job | all 12 widgets created and driven from Python (`import miyov`), GIL released during layout and rendering |
| `bench_widget_pack` (+ `.scale1_5`) | ctest label `bench` | every widget exercised in its own phase (2,040-node tree, 100,000-row table, 20 KB multi-script TextArea, 512x512 image, menus, pickers, theme switch): every frame < 16.7 ms and input to present <= 16.7 ms, per widget |
| `bench.startup.widget_pack` | ctest label `bench` | process start to first presented frame of the pack gallery < 100 ms warm |
| `run.widget_pack_gallery`, `budget.idle.widget_pack_gallery`, `budget.load.widget_pack_gallery` | ctest | the gallery runs; idle < 20 MB private, 0% CPU, <= 1 wakeup/s across all threads; and the same budgets right after every widget was used (memory under load < 30 MB) |
| `native.pack.x11` | `-L native`, Linux | all 12 widgets read and operated through AT-SPI with real key presses (XTest), the way Orca does, then the idle budget from `/proc` |
| `native.pack.win32` | `-L native`, Windows | all 12 widgets read and operated through UI Automation with SendInput, the way Narrator does (names, control types, values, ranges, expand/collapse, tree level and "1 of 40", menu access keys and "Ctrl+N", tooltips as descriptions, text), then the idle budget from the process counters |
| `layering` | ctest | `src/framework` includes only `<miyov/*.h>` |
| CI only | GitHub Actions | the pack gallery on Xvfb, weston and a Win32 window (idle and under-load budgets), under ASan on X11 and Wayland |

## Get the code and build

Until the Phase 4 PR is merged, the code is on the branch
`claude/project-thread-otn9j0`. After the merge, use `main`.

**Windows 11** (Developer Command Prompt):

```bat
cd /d D:\hppppppp\My_Projects\miyovcore\miyov-core
git fetch origin
git checkout claude/project-thread-otn9j0
git pull
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release
ctest --preset windows-native -R native.pack --output-on-failure -V
set PACK=build\windows-release\examples\widget_pack_gallery.exe
```

`native.pack.win32` presses keys and clicks in the gallery for about 40
seconds: leave the mouse and keyboard alone. Before every click it checks
that the gallery is under the cursor, and before every key that the
gallery is the foreground window; otherwise it sends nothing and stops with
`ABORT`. If your keyboard is Microsoft Pinyin, it switches the gallery to a
plain keyboard for the test and back.

**Ubuntu 24.04:**

```bash
cd ~/miyov-core
git fetch origin && git checkout claude/project-thread-otn9j0 && git pull
cmake --preset linux-release && cmake --build --preset linux-release
ctest --preset linux-release
ctest --preset linux-native -R native.pack --output-on-failure -V
PACK=./build/linux-release/examples/widget_pack_gallery
```

`native.pack.x11` starts its own private X server and D-Bus, so nothing
happens on your desktop while it runs.

The per-widget numbers: `ctest --preset linux-release -L bench -R widget_pack -V`
(or `windows-release`) prints one row per widget with its worst frame and
input latency. `$PACK --measure-idle 10` and `$PACK --measure-load 10`
(`%PACK%` on Windows) print the memory, CPU and wakeup numbers.

## What still needs a person

Once per release:

- **Hearing** Narrator and Orca speak. The tests read exactly what the
  screen readers read, but not their voice.
- **Looking**: text is sharp, nothing is clipped, dark mode looks right,
  on your real displays (125% on Windows).

Start the gallery (`%PACK%` on Windows, `$PACK` on Ubuntu), turn on the
screen reader (Narrator: Ctrl+Win+Enter; Orca: Super+Alt+S) and listen:

1. **Menus.** The menu bar reads plain "File Edit View Help". Hold Alt and
   the access letters are underlined; let go and they disappear. Alt+F:
   "File, Alt+F", then "New, Ctrl+N", with the letters underlined while the
   menu is open (a menu opened with the mouse shows none until you press a
   key in it). Down, Right, Left move
   through items and menus; the disabled "Find…" is skipped; "Word wrap"
   and "Dark mode" read checked or not checked. S in the File menu
   chooses Save. Escape closes. Ctrl+D toggles dark mode from anywhere.
2. **Tree.** Tab into "Project": "src, expanded, 1 of 40, level 1".
   Down reads files; Left/Right collapse and expand; Page Down jumps a
   page; Enter opens.
3. **Splitter.** Shift+Tab from the tree to "Project and sections":
   Left/Right move the divider, Enter collapses and restores the pane.
4. **Tabs.** Click "Controls", then Right/Left: "Notes, tab, selected".
   Ctrl+Tab cycles from inside a page.
5. **Controls page.** "Upload more" reads its tooltip; "Upload progress"
   reads 40, then 50. Tab to Port: "Port, spinner, 8080" and its tooltip;
   Up/Down/Page Up/Page Down and typing a number change it. Due date:
   Alt+Down opens the calendar, arrows read "Wednesday 16 December 2026",
   Page Down moves a month, Enter picks. Accent color: F4 opens the
   palette, arrows read the color names, Enter picks. The image reads its
   description and is not a Tab stop.
6. **Notes.** Type two lines, Ctrl+Z, Ctrl+Y; select with Shift+arrows,
   Ctrl+C, Ctrl+V. The screen reader reads the line under the caret. On
   Ubuntu with IBus pinyin, type "nihao" and pick 你好.
7. **Data.** The table reads "Files, table, 100001 rows, 4 columns" and each cell
   its row, column and header. Ctrl+End reads
   row 100000; Right/Left move between cells; Enter opens a row.
8. **Idle.** Leave the gallery alone for 10 seconds. Task Manager
   (Details tab, "Memory (private working set)") or
   `top -p $(pgrep widget_pack_gallery)` shows 0% CPU and well under 20 MB.

Close the gallery with Ctrl+Q or its close button.

## Screen-reader support and AccessKit

MiyovUI builds AccessKit 0.24 with its own patches
(`third_party/accesskit`), downloaded by CMake as a pinned release of this
repository. They add what the released AccessKit does not publish yet:
menu access keys and shortcuts (Narrator: "File, Alt+F", "New, Ctrl+N";
Orca: the key binding), and table row and column counts, cell positions
and column headers (Narrator: the Grid and Table patterns; Orca: the Table
and TableCell interfaces). `native.pack.win32` and `native.pack.x11` read
all of them.

Menu access-key underlines follow the platform: hidden until Alt is held
or a menu is used from the keyboard, and always shown when Windows'
"Underline access keys" setting (Accessibility > Keyboard) is on. The
access keys work and are announced either way.

They also add, for Orca, a closed combo box's value ("Due date,
2026-12-15, combo box") and the expanded or collapsed state of every
node that has one ("src, expanded"). The tab page reads as "scroll pane" and
the splitter divider as "separator" in Accerciser.
