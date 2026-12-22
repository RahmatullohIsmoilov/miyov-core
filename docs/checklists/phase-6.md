# Phase 6 checklist: widget pack 2 and app features

Phase 6 finishes the feature set before the v0.1 ABI freeze:

1. **Widget pack 2** (`include/vexel/ui.h`): Toolbar, StatusBar, GroupBox
   and Card, Expander and Accordion, Hyperlink, busy Spinner, Toast,
   Separator, an editable ComboBox with autocomplete, and a Calendar. Each
   has an accessibility node (toolbar, status, group, button + expanded
   state, link, progress + busy, alert, separator, combo box + list box,
   grid of days) and full keyboard navigation.
2. **Animations and transitions**: property animations (opacity,
   translation, size, colors, a signal's value) with easing curves, enter
   and exit transitions (fade, slide, scale) and `vx_widget_destroy_animated`.
   One 16 ms timer runs only while an animation exists; when the last one
   ends it stops, so idle is 0% CPU and no wakeups. "Reduce motion" on the
   desktop makes animations jump to their end.
3. **Theming beyond light/dark**: named styles (`vx_app_create_style`),
   font family and size, accent colors. By default the accent follows the
   OS (Windows accent color, the GNOME / portal accent on Linux).
4. **Model/view**: `vx_model` (lists, trees, tables of values) on reactive
   signals, bound to List, Tree, Table and ComboBox widgets; rows are
   created only for what is visible.
5. **Localization** (`include/vexel/i18n.h`): gettext `.po` catalogs and
   translations added in code, CLDR 46 plural rules, locale-aware numbers,
   percentages, currencies, dates and times, first weekday and month /
   weekday names (CLDR data built in, `third_party/cldr/LICENSE`).
6. **Printing** (`include/vexel/print.h`): printers and the system print
   dialog (Windows GDI / PrintDlgEx, Linux CUPS / XDG portal), a built-in PDF
   writer, and in Framework mode `vx_ui_print` and a print preview window.
7. **Developer experience**: the widget inspector (Ctrl+Shift+I with
   `vx_app_set_inspector_shortcut` or `VEXEL_INSPECTOR=1`: the tree, bounds
   and properties of the selected widget) and hot reload for Python apps
   (`python -m vexel.reload app.py`, or `vexel.reload.hot_reload(...)`).

Everything is C11 in Layer 1 or Layer 2 (built only on the public headers)
and reachable from Python (`import vexel`, `import vexel.core`).

Reference machines:

- **Windows 11**, Visual Studio Developer Command Prompt, repository at
  `D:\hppppppp\My_Projects\vexelcore\vexel-core`.
- **Ubuntu 24.04 in VirtualBox**, GNOME, repository at `~/vexel-core`.

## What runs automatically

| Check | Where | What it proves |
|---|---|---|
| `test_widget_pack2` | ctest, every OS, ASan/UBSan | each of the 10 widgets: its accessibility role, name, states and actions, the keyboard (Tab, arrows, Home/End, Page Up/Down, Enter, Space, Escape, Alt+Down), autocomplete in the combo box, calendar month changes and locales, toasts that time out and stop their timer, hyperlinks that open only http(s)/mailto/file URLs |
| `test_app_features` | ctest, every OS, ASan/UBSan | easing curves; animations ending with no timer left; reduced motion; enter/exit transitions (focus and visibility while exiting); styles, fonts and accents; models with list, tree, table and combo views; plural rules, number/date formats and translations in several locales; the PDF writer; `vx_ui_print` and the print preview; the inspector; file watching |
| `python.phase6` | ctest with `VEXEL_BUILD_PYTHON`, CI Python job | the same from Python, plus hot reload of a module that is edited on disk |
| `bench_widget_pack2` (+ `.scale1_5`, `.cold_fonts` on Linux) | ctest label `bench` | each of the 10 widgets, animations and transitions frame by frame, the 5,000-row model (filtering, paging, sorting, cell edits), language, accent and theme switches in their own phase: every frame < 16.7 ms and input to present <= 16.7 ms, and no frame opens or reads a font file |
| `bench.startup.app_features` | ctest label `bench` | process start to the gallery's first presented frame < 100 ms warm (with its 5,000-row model filled) |
| `run.app_features_gallery` | ctest | the gallery starts and presents frames |
| `budget.idle.app_features_gallery` | ctest, CI on headless, Xvfb, weston and Win32 | idle under 20 MB private, ~0% CPU, at most 1 wakeup per second across all threads, no timer and no animation left |
| `budget.load.app_features_gallery` | ctest, CI on the same | after using every widget, animations, accent and font changes, all five languages, filtering 5,000 rows, the print preview and the inspector: under 30 MB private and idle again |

The tests set `VEXEL_APPEARANCE=off` and `VEXEL_PRINT_BACKEND=none`, so they
never read your desktop's theme and never reach a real printer.

## Get the code and build

Until the Phase 6 PR is merged, the code is on the branch
`claude/project-thread-c8p806`. After the merge, use `main`.

**Windows 11** (Developer Command Prompt):

```bat
cd /d D:\hppppppp\My_Projects\vexelcore\vexel-core
git fetch origin
git checkout claude/project-thread-c8p806
git pull
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release --output-on-failure
ctest --preset windows-release -L bench -R "widget_pack2|app_features" --output-on-failure -V
build\windows-release\examples\app_features_gallery.exe --measure-load 10
build\windows-release\examples\app_features_gallery.exe
```

Python (once: `pip install nanobind`):

```bat
cmake --preset windows-python
cmake --build --preset windows-python
ctest --preset windows-python -R python --output-on-failure
```

**Ubuntu 24.04:**

```bash
cd ~/vexel-core
git fetch origin && git checkout claude/project-thread-c8p806 && git pull
cmake --preset linux-release && cmake --build --preset linux-release
ctest --preset linux-release --output-on-failure
ctest --preset linux-release -L bench -R "widget_pack2|app_features" --output-on-failure -V
./build/linux-release/examples/app_features_gallery --measure-load 10
./build/linux-release/examples/app_features_gallery
```

Python (once: `pip install nanobind`):

```bash
cmake --preset linux-python && cmake --build --preset linux-python
ctest --preset linux-python -R python --output-on-failure
```

## What still needs a person

Start `app_features_gallery` (above) on both systems and check:

1. **The OS accent.** The accent buttons and focus rings use your desktop's
   accent color (Windows: Settings > Personalization > Colors; Ubuntu:
   Settings > Appearance > Color). Change it while the gallery runs: it
   follows. "Accent" in the toolbar cycles presets, then back to "system".
2. **Animations.** "Animate" slides and fades the card out (press it again
   to bring it back) and fades the toolbar in; the Details expander opens
   smoothly. With animations off in the OS (Windows:
   Accessibility > Visual effects > Animation effects; Ubuntu: Settings >
   Accessibility > Reduce Animation) they jump to the end.
3. **Languages.** Pick Deutsch, Français, Русский and O'zbek in the
   language dropdown: labels, the row count ("1 Zeile" / "5 Zeilen", "1
   строка" / "5 строк"), the date, the currency and the calendar's first
   weekday change.
4. **Printing.** Ctrl+P opens the preview of the table: page through it,
   then Print. Windows shows its print dialog; Ubuntu shows GNOME's (via the
   portal). Choose "Microsoft Print to PDF" / "Print to File" and open the
   file: the pages match the preview.
5. **Inspector.** Ctrl+Shift+I opens it: the tree follows the window,
   selecting a row outlines that widget in the gallery, and the properties
   show its bounds, role and value.
6. **Screen reader.** With Narrator or Orca on, Tab through the toolbar
   (arrow keys between its buttons), open the combo box with Alt+Down, move
   through the calendar with the arrows (each day is read with its date),
   expand the Details expander (read as expanded), and press "Notify": the
   toast is announced.
7. **Python hot reload.** Save this as `ui.py` in any folder:

   ```python
   import vexel

   def build(root):
       root.add(vexel.Kind.LABEL, "Hello")
       root.add(vexel.Kind.BUTTON, "Click me")
   ```

   With the Python build's `vexel` package on `PYTHONPATH`, run
   `python -m vexel.reload ui.py`, change "Hello" and save: the window
   rebuilds in place without restarting, and the focus stays where it was.
   A syntax error prints the traceback and keeps the app running.

## Notes

- `VEXEL_APPEARANCE=off` ignores the desktop's theme, accent and reduced
  motion (tests use it). `VEXEL_PRINT_BACKEND=none` makes every printer
  call report `VX_ERROR_UNSUPPORTED`; PDF files still work.
- `VEXEL_INSPECTOR=1` turns the Ctrl+Shift+I shortcut on in any app.
- Hyperlinks open only `http`, `https`, `mailto` and `file` URLs, and never
  URLs with control characters. `VEXEL_OPEN_URL_LOG=<file>` writes them to
  a file instead of opening them (tests use it).
- Locale data is CLDR 46, generated by `tools/gen_cldr_data.py` into
  `src/framework/i18n_data.inc`.
