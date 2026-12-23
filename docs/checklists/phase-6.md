# Phase 6 checklist: widget pack 2 and app features

Phase 6 finishes the feature set before the v0.1 ABI freeze:

1. **Widget pack 2** (`include/miyov/ui.h`): Toolbar, StatusBar, GroupBox
   and Card, Expander and Accordion, Hyperlink, busy Spinner, Toast,
   Separator, an editable ComboBox with autocomplete, and a Calendar. Each
   has an accessibility node (toolbar, status, group, button + expanded
   state, link, progress + busy, alert, separator, combo box + list box,
   grid of days) and full keyboard navigation.
2. **Animations and transitions**: property animations (opacity,
   translation, size, colors, a signal's value) with easing curves, enter
   and exit transitions (fade, slide, scale) and `mv_widget_destroy_animated`.
   One 16 ms timer runs only while an animation exists; when the last one
   ends it stops, so idle is 0% CPU and no wakeups. "Reduce motion" on the
   desktop makes animations jump to their end.
3. **Theming beyond light/dark**: named styles (`mv_app_create_style`),
   font family and size, accent colors. By default the accent follows the
   OS (Windows accent color, the GNOME / portal accent on Linux; Ubuntu
   24.04 has no portal accent, there it is the color of the Yaru theme
   chosen in Settings > Appearance).
4. **Model/view**: `mv_model` (lists, trees, tables of values) on reactive
   signals, bound to List, Tree, Table and ComboBox widgets; rows are
   created only for what is visible.
5. **Localization** (`include/miyov/i18n.h`): gettext `.po` catalogs and
   translations added in code, CLDR 46 plural rules, locale-aware numbers,
   percentages, currencies, dates and times, first weekday and month /
   weekday names (CLDR data built in, `third_party/cldr/LICENSE`). Every
   window tells screen readers the language its texts are shown in: the
   locale when a catalog for it is loaded, else the language given to
   `mv_app_set_source_language`.
6. **Printing** (`include/miyov/print.h`): printers and the system print
   dialog (Windows GDI / PrintDlgEx, Linux CUPS / XDG portal), a built-in PDF
   writer, and in Framework mode `mv_ui_print` and a print preview window.
7. **Developer experience**: the widget inspector (Ctrl+Shift+I, again to close it, with
   `mv_app_set_inspector_shortcut` or `MIYOV_INSPECTOR=1`: the tree, bounds
   and properties of the selected widget) and hot reload for Python apps
   (`python -m miyov.reload app.py`, or `miyov.reload.hot_reload(...)`).

Everything is C11 in Layer 1 or Layer 2 (built only on the public headers)
and reachable from Python (`import miyov`, `import miyov.core`).

Reference machines:

- **Windows 11**, Visual Studio Developer Command Prompt, repository at
  `D:\hppppppp\My_Projects\miyovcore\miyov-core`.
- **Ubuntu 24.04 in VirtualBox**, GNOME, repository at `~/miyov-core`.

## What runs automatically

| Check | Where | What it proves |
|---|---|---|
| `test_widget_pack2` | ctest, every OS, ASan/UBSan | each of the 10 widgets: its accessibility role, name, states and actions, the keyboard (Tab, arrows, Home/End, Page Up/Down, Enter, Space, Escape, Alt+Down), autocomplete in the combo box, calendar month changes and locales, toasts that time out and stop their timer, hyperlinks that open only http(s)/mailto/file URLs |
| `test_app_features` | ctest, every OS, ASan/UBSan | easing curves; animations ending with no timer left; reduced motion; enter/exit transitions (focus and visibility while exiting); styles, fonts and accents; models with list, tree, table and combo views; plural rules, number/date formats and translations in several locales; the PDF writer; `mv_ui_print` and the print preview; the inspector; file watching |
| `python.phase6` | ctest with `MIYOV_BUILD_PYTHON`, CI Python job | the same from Python, plus hot reload of a module that is edited on disk |
| `bench_widget_pack2` (+ `.scale1_5`, `.cold_fonts` on Linux) | ctest label `bench` | each of the 10 widgets, animations and transitions frame by frame, the 5,000-row model (filtering, paging, sorting, cell edits), language, accent and theme switches in their own phase: every frame < 16.7 ms and input to present <= 16.7 ms, and no frame opens or reads a font file |
| `bench.startup.app_features` | ctest label `bench` | process start to the gallery's first presented frame < 100 ms warm (with its 5,000-row model filled) |
| `run.app_features_gallery` | ctest | the gallery starts and presents frames |
| `budget.idle.app_features_gallery` | ctest, CI on headless, Xvfb, weston and Win32 | idle under 20 MB private, ~0% CPU, at most 1 wakeup per second across all threads, no timer and no animation left |
| `budget.load.app_features_gallery` | ctest, CI on the same | after using every widget, animations, accent and font changes, all five languages, filtering 5,000 rows, the print preview and the inspector: under 30 MB private and idle again |

| `native.features.win32` | `-L native`, Windows | the "needs a person" steps below, done with real mouse and keyboard input and read the way Narrator reads them (UI Automation) and the way you see them (screen pixels): the Windows accent changed while the gallery runs and followed (the selected day's color), the Accent button's three presets and back to the system color; Animate sliding and fading the card out and back and Details opening with frames in between, then with Animation effects off jumping straight to the end; Deutsch, Français, Русский, O'zbek and English (toolbar labels, the card, the date, the currency, "5.000 Dateien" / "3 файла" / "1 файл", the calendar's first weekday); Ctrl+P, Page Down / Up, the Windows print dialog, Microsoft Print to PDF and its Save dialog, the PDF's 20 pages in the preview's page shape; Ctrl+Shift+I, a selected row outlined in the gallery in the accent color with its properties, Pick, Ctrl+Shift+I again closing it; the toolbar's arrow keys, Country with Alt+Down, the calendar's days read with their dates, Details read as expanded, the toast's live region event; then idle (CPU, wakeups, memory) with the client connected |
| `native.features.x11` | `-L native`, Linux, private Xvfb + openbox + AT-SPI + mock desktop | the same on X11, read the way Orca reads it (AT-SPI, and the announcement event it speaks a toast from): the accent and "reduce animation" come from a mock Settings portal that the test changes, the print dialog from a mock Print portal, the printer is a fake CUPS; the PDF it receives has the preview's 20 pages, and page 1 has the same banner and 40 rows as the preview on screen |
| `native.hot_reload.win32`, `native.hot_reload.x11` | `-L python_native` in the Python build (`windows-python-native`, `linux-python-native`) | step 7 on a real window: `python -m miyov.reload ui.py` with the ui.py below; saving "Hello again" rebuilds the same window in place with the focus still on "Click me"; a syntax error prints the traceback and the app keeps the last good UI; fixing the file rebuilds it again |

The tests set `MIYOV_APPEARANCE=off` and `MIYOV_PRINT_BACKEND=none`, so they
never read your desktop's theme and never reach a real printer. The
`native` tests are the exception, on purpose: `native.features.x11` runs
on its own private X server and session bus with mock desktop services, so
it never touches your desktop; `native.features.win32` changes two of your
Windows settings while it runs, the accent color and Animation effects, and
puts both back right after their step, also when it fails, aborts or is
stopped with Ctrl+C (the old values wait in
`%TEMP%\miyov-features-settings.txt`, and a run after a killed one restores
them first). It prints only to Microsoft Print to PDF, which it selects in
the print dialog and checks before pressing Print; the PDF goes to `%TEMP%`
and is deleted.

## Get the code and build

Until the Phase 6 PR is merged, the code is on the branch
`claude/project-thread-c8p806`. After the merge, use `main`.

**Windows 11** (Developer Command Prompt):

```bat
cd /d D:\hppppppp\My_Projects\miyovcore\miyov-core
git fetch origin
git checkout claude/project-thread-c8p806
git pull
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release --output-on-failure
ctest --preset windows-release -L bench -R "widget_pack2|app_features" --output-on-failure -V
ctest --preset windows-native -R native.features --output-on-failure -V
build\windows-release\examples\app_features_gallery.exe --measure-load 10
build\windows-release\examples\app_features_gallery.exe
```

`native.features.win32` clicks, types and opens the print dialog for about
two minutes: leave the mouse and keyboard alone while it runs. It stops
(ABORT) rather than send a key to another app's window.

Python (once: `pip install nanobind`):

```bat
cmake --preset windows-python
cmake --build --preset windows-python
ctest --preset windows-python -R python --output-on-failure
ctest --preset windows-python-native --output-on-failure
```

**Ubuntu 24.04:**

```bash
cd ~/miyov-core
git fetch origin && git checkout claude/project-thread-c8p806 && git pull
cmake --preset linux-release && cmake --build --preset linux-release
ctest --preset linux-release --output-on-failure
ctest --preset linux-release -L bench -R "widget_pack2|app_features" --output-on-failure -V
ctest --preset linux-native -R native.features --output-on-failure -V
./build/linux-release/examples/app_features_gallery --measure-load 10
./build/linux-release/examples/app_features_gallery
```

Python (once: `pip install nanobind`):

```bash
cmake --preset linux-python && cmake --build --preset linux-python
ctest --preset linux-python -R python --output-on-failure
ctest --preset linux-python-native --output-on-failure
```

The native tests on Ubuntu need (once):
`sudo apt install xvfb openbox libxtst-dev at-spi2-core python3-pyatspi libglib2.0-bin`.

## What still needs a person

The seven checks below run as `native.features.*` and `native.hot_reload.*`
(above). What a program cannot judge is left:

1. **How the words read.** The tests check that every label, plural, date
   and amount is the expected CLDR / translation string, not whether it is
   good Russian or O'zbek (or German and French). Pick each language in the
   gallery and read the toolbar, the card, the row count ("1 файл", "3
   файла", "5 000 файлов"; "1 fayl", "5 000 fayl") and the date.
2. **What the screen reader says out loud.** The tests check what Narrator
   and Orca are given (names, roles, states, the toast's live region
   event), not their voice or phrasing. With Narrator (Ctrl+Win+Enter) or
   Orca on, listen once to the toolbar, Country with Alt+Down, a few
   calendar days, Details and the Notify toast.
3. **Ubuntu's own dialogs and settings.** On Linux the tests use a mock
   Settings portal and a mock print dialog with a fake printer, so on the
   VM check once that GNOME's Settings > Appearance > Color and Settings >
   Accessibility > Reduce Animation reach the gallery while it runs, and
   that Ctrl+P > System dialog… opens GNOME's print dialog and "Print to
   File" writes a PDF that matches the preview. (On Windows the test drives
   the real print dialog and Microsoft Print to PDF; it changes the accent
   the way Settings does, which you already confirmed in Settings itself.)
4. **How the PDF looks.** The tests compare page counts, page shape and,
   on Linux, the rows of page 1 with the preview; open the PDF once to see
   that it looks right.

Step 7 for trying it by hand: save this as `ui.py` in any folder:

```python
import miyov

def build(root):
    root.add(miyov.Kind.LABEL, "Hello")
    root.add(miyov.Kind.BUTTON, "Click me")
```

With the Python build's `miyov` package on `PYTHONPATH`, run
`python -m miyov.reload ui.py`, change "Hello" and save: the window
rebuilds in place without restarting, and the focus stays where it was.
A syntax error prints the traceback and keeps the app running.

## Notes

- `MIYOV_APPEARANCE=off` ignores the desktop's theme, accent and reduced
  motion (tests use it). `MIYOV_PRINT_BACKEND=none` makes every printer
  call report `MV_ERROR_UNSUPPORTED`; PDF files still work.
- `MIYOV_INSPECTOR=1` turns the Ctrl+Shift+I shortcut on in any app.
- Hyperlinks open only `http`, `https`, `mailto` and `file` URLs, and never
  URLs with control characters. `MIYOV_OPEN_URL_LOG=<file>` writes them to
  a file instead of opening them (tests use it).
- Locale data is CLDR 46, generated by `tools/gen_cldr_data.py` into
  `src/framework/i18n_data.inc`.
