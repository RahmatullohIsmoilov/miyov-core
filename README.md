# miyov-core

The open-source core of **MiyovUI**: a dual-mode GUI engine with a C++20
engine behind a strict C11 ABI. Licensed under [Apache-2.0](LICENSE).

## Why MiyovUI

Qt-like comfort for desktop apps, in about a tenth of the size, with a simple
license.

- **Small:** a window with a button and two lists ships as one 4.4 MB program,
  with widgets, text in many scripts and screen reader support inside. The same
  window with Qt Widgets needs 40.2 MB.
- **Small in Python too:** the package is 2.5 MB on Windows and 3.3 MB on Linux.
  Qt's (`PySide6-Essentials` 6.12.1 with `shiboken6`) is 83 MB on Windows and
  85 MB on Linux.
- **Quick to start:** that window is on the screen after 99 ms, with Qt after
  142 ms. Both use about 5 MB of memory and no CPU when idle.
- **A simple license:** Apache-2.0, also for closed and paid apps. Keep the
  license and the notices.
- **Your loop or ours:** in Framework mode MiyovUI runs the app; in Library mode
  you write the loop and draw.
- **A plain C interface**, so that other languages can use it without a C++
  binding.

MiyovUI runs on Windows and Linux today, macOS is planned, and it is growing
with every release. Qt covers more systems and has more features today. MiyovUI
is for desktop apps that should start fast, stay light and use almost nothing
when idle.

The same window made with each toolkit:

| Toolkit | Startup | Idle memory | Idle CPU | Size to ship | Screen reader support |
|---|---:|---:|---:|---:|---|
| **MiyovUI** | **99 ms** | **4.9 MB** | 0 % | 4.4 MB | yes |
| Qt Widgets | 142 ms | 5.4 MB | 0 % | 40.2 MB | yes |
| Dear ImGui | 136 ms | 28.5 MB | 7.0 % | 0.6 MB | no |
| Dear ImGui, drawing only after input | 131 ms | 28.4 MB | 0 % | 0.6 MB | no |
| Tauri | 422 ms | 85.8 MB | 0.3 % | 3.1 MB, uses the WebView2 of Windows | yes |
| Electron | 285 ms | 85.8 MB | 0 % | 375 MB | yes |
| Win32 + Direct2D, the baseline | 139 ms | 23.1 MB | 0 % | 0.1 MB | not in this program, it only draws a picture |

<sub>Windows only, Linux has not been measured. Medians of 10 starts, after a
first one that is not counted, and of 3 idle runs, on an Intel Core i5-1135G7
with 8 GB and Iris Xe graphics, Windows 11 (build 22000). CPU is in percent of
one core. Qt 6.8.3 with the DLLs that `windeployqt` copies, without the C++
runtime. The [comparison benchmark](benchmarks/compare/README.md) has the
programs and how they are measured.</sub>

## State

Current state: **0.1.0 alpha**, for testing before v0.1. Both layers are
complete: Layer 1 (`libmiyov`: window, render, text, layout, a11y) and Layer 2,
the MiyovUI framework (`miyov-ui`), built only on Layer 1's public C11 headers,
both usable from C, C++20 and Python (`import miyov.core`, `import miyov`).

Phase 6, widget pack 2 and app features
([docs/checklists/phase-6.md](docs/checklists/phase-6.md)):

- **10 more widgets:** Toolbar, StatusBar, GroupBox and Card, Expander and
  Accordion, Hyperlink, a busy Spinner, Toast, Separator, an editable
  ComboBox with autocomplete and a Calendar, each with its accessibility
  node and full keyboard navigation.
- **Animations and transitions:** property animations with easing curves,
  enter and exit transitions, `mv_widget_destroy_animated`. The frame timer
  runs only while something animates, so idle stays at 0% CPU and no
  wakeups; reduced motion on the desktop is honored.
- **Theming:** named styles, fonts and font size, accent colors following
  the OS accent by default (on Ubuntu 24.04 the Yaru theme's).
- **Model/view:** `mv_model` lists, trees and tables on reactive signals,
  bound to List, Tree, Table and ComboBox, with sorting and live filtering.
- **Localization** ([`include/miyov/i18n.h`](include/miyov/i18n.h)):
  gettext `.po` catalogs, CLDR 46 plural rules, locale-aware numbers,
  currencies, dates and times. Screen readers are told the language shown.
- **Printing** ([`include/miyov/print.h`](include/miyov/print.h)): printers
  and the system print dialog on Windows and Linux, a built-in PDF writer,
  and a print preview window in Framework mode.
- **Developer tools:** a widget inspector (Ctrl+Shift+I: tree, bounds,
  properties) and hot reload for Python apps (`python -m miyov.reload app.py`).
- **Budgets:** `bench_widget_pack2` keeps every frame < 16.7 ms and input to
  present <= 16.7 ms for each new widget, animations, the 5,000-row model and
  language and theme switches; `examples/framework_mode/app_features_gallery.cpp`
  idles under 20 MB with no timer left and stays under 30 MB after every
  feature is used.

Phase 5, desktop integration
([docs/checklists/phase-5.md](docs/checklists/phase-5.md)): native file and
folder dialogs and message boxes, a tray icon with a menu, OS notifications,
drag and drop to, from and inside the app, several windows, owned windows
and pop-outs ([`include/miyov/desktop.h`](include/miyov/desktop.h),
`examples/framework_mode/desktop_demo.cpp`).

Phase 4, the core widget pack
([docs/checklists/phase-4.md](docs/checklists/phase-4.md)): TabView,
ProgressBar, Tooltip, TreeView, Menu/MenuBar, SpinBox, TextArea, Splitter,
Image, Table, DatePicker and ColorPicker, plus the Python bindings for both
layers (`examples/framework_mode/widget_pack_gallery.cpp`).

Phase 3 recap: Layer 2, the MiyovUI framework (`miyov-ui`,
[`include/miyov/ui.h`](include/miyov/ui.h)), runs on top of the Layer 1
modules, using only their public C11 headers:

- **Framework:** a retained widget tree laid out by `miyov-layout`,
  reactive signals (number, text, computed, batched, bound two-way to widget
  properties), a Tab / Shift+Tab focus ring, window and app shortcuts, timers
  and thread-safe posted tasks, and `mv_app_run()`, which paints only damaged
  rectangles and sleeps in the OS between frames (0% CPU when idle).
- **Chrome presets:** `MV_CHROME_MACOS`, `MV_CHROME_WIN11` and
  `MV_CHROME_LINUX` draw the title bar, traffic lights or caption buttons,
  set the drag regions and hit testing, and pick matching light and dark
  theme tokens. `mv_ui_window_set_chrome()` switches them at runtime on the
  next frame.
- **12 widgets:** Button, Label, TextInput (caret, selection, clipboard,
  undo/redo, IME), ScrollView, ListView (only visible rows are shaped,
  painted and published to screen readers), Checkbox, Toggle, RadioGroup,
  Slider, Dropdown, Modal and ContextMenu. Each one publishes its
  accessibility node (role, name, state, value, actions) and works with
  the keyboard alone. Plugins add more through `mv_register_widget_class`.
- **Budgets (Section 5.1, CI):** every frame < 16.7 ms with about 550
  widgets, long multi-script text and a 10,000-row list; input to presented
  frame <= 16.7 ms (headless, and from a real XTest or SendInput key press);
  first window painted < 100 ms warm in Library and Framework mode;
  < 30 MB private with the 10,000-row list scrolled.
- **examples/framework_mode/widget_gallery.cpp:** all 12 widgets, live
  chrome and dark-mode switching. `hello_app.cpp` is the smallest Framework
  app. The Phase 3 checklist, which tests now run with real input on
  Ubuntu and Windows, is in [docs/checklists/phase-3.md](docs/checklists/phase-3.md).

Phase 2 recap: Layer 1 has text, layout and accessibility:

- **miyov-text:** HarfBuzz shaping, FreeType glyph atlas (grayscale,
  subpixel and color), font fallback chains (registered fonts, then
  fontconfig or DirectWrite per character), Unicode bidi and line breaking,
  multi-line layout, caret hit testing and movement, selection rects.
- **IME:** typed text and input method composition on every backend:
  IMM32 on Windows, XIM (IBus, Fcitx) on X11, text-input-v3 plus
  xkbcommon on Wayland (`mv_window_set_text_input_enabled`,
  `MV_EVENT_IME_COMPOSITION`).
- **miyov-layout:** a standalone Flexbox and Grid solver with incremental
  relayout and a measure cache, no dependency on widgets or rendering.
- **miyov-a11y:** an accessibility tree published through AccessKit to
  Windows UI Automation (Narrator) and Linux AT-SPI (Orca).
- **Frame budget:** a 2,000-paragraph multi-script document scrolls and
  edits in under 16.7 ms per frame on the software renderer (CI gate).
- **examples/library_mode/text_editor.cpp:** a multi-script editor using all
  of the above. The Phase 2 manual checks are in
  [docs/checklists/phase-2.md](docs/checklists/phase-2.md).

Phase 1 recap:

- **miyov-window:** Win32 borderless windows with Windows 11 DWM rounded
  corners, DWM drop shadow, a blurred backdrop for translucent windows
  (system acrylic on Windows 11 22H2+, accent blur on Windows 11 21H2 and
  Windows 10 before 1803, accent acrylic on Windows 10 1803+;
  `mv_window_backdrop_description()` says which), Aero Snap and snap layouts,
  custom `WM_NCHITTEST` (drag regions, 8-way resize, caption buttons) and
  per-monitor DPI v2 (`WM_DPICHANGED`). Linux: Wayland (xdg-shell,
  client-side decorations, fractional scale) and X11 (Motif hints, EWMH
  move/resize, live scale from XSETTINGS Xft/DPI or Xft.dpi), falling back Wayland -> X11 -> headless. No desktop-specific code: tested on Xvfb with openbox, mutter (GNOME's window manager) and no window manager, and on headless sway and weston.
- **miyov-render:** rounded rects, Gaussian drop shadows, linear gradients,
  clip stack and dirty-rect frames over Direct2D 1.1 (Windows), Blend2D
  (Linux without a GPU, and the fallback everywhere) and Vulkan (Linux with a
  hardware GPU).
- **examples/library_mode/hello_window.cpp:** a macOS-style borderless window
  (traffic lights, translucent sidebar, draggable title bar) on a
  caller-owned `while (mv_poll_events())` loop, 120 Hz while animating and
  0% CPU and at most 1 wakeup per second (all threads) when idle.

> **ABI status: 0.1.0, not released yet.** From the v0.1.0 release on, later
> versions with the same major version only add to `miyov/miyov.h`: programs
> and plugins built against an older header keep working. The rules are at
> the top of [`include/miyov/base.h`](include/miyov/base.h) and
> `tests/test_abi.cpp` checks them against `tests/abi_layout.inc`. Until that
> release the API may still change. `miyov/testing.h` is never covered.

## Layout

```
include/miyov/          Public C11 ABI (the only thing consumers and miyov-pro see)
  base.h                export macros, mv_api_version(), mv_result error codes, POD types
  window.h  render.h  text.h  layout.h
  desktop.h             dialogs, tray icon, notifications (miyov-window)
  a11y.h                accessibility tree, published through AccessKit (UIA / AT-SPI)
  ui.h                  Layer 2: mv_app_run, windows with chrome presets, widgets, signals
  miyov.h               master header: includes all of the above + plugin hooks
  testing.h             simulated input for tests; not part of the stable ABI
src/common/             struct_size handling shared by both layers, header-only
src/lib/<module>/       Layer 1 (libmiyov), C++20, private *_impl.hpp per module
src/framework/          Layer 2 (miyov-ui), includes only <miyov/*.h>
bindings/python/        nanobind bindings: import miyov (Layer 2), import miyov.core (Layer 1)
examples/library_mode/hello_window.cpp, text_editor.cpp
examples/framework_mode/hello_app.cpp, widget_gallery.cpp, widget_pack_gallery.cpp, desktop_demo.cpp
tests/                  unit tests + generated C11/C++20 header checks
cmake/                  warnings/sanitizers, size gate, layering gate
.github/workflows/ci.yml
```

`base.h` and `a11y.h` go beyond the five headers the plan lists: `base.h`
holds the error codes and types every module shares, and `a11y.h` is the
public header for the `miyov-a11y` target. `miyov.h` includes both.

## Python

Both layers from Python, with type hints for every class (`py.typed`; the
package passes `mypy --strict`). Build it with the `linux-python` or
`windows-python` preset (once: `pip install nanobind`) and put
`<build folder>/bindings/python` on `PYTHONPATH`. Or build and install a
wheel, which needs nothing else at run time: `pip install .`

**Framework mode:** a widget belongs to the `with` block it is made in.

```python
import miyov as mv

app = mv.App("Counter")
count = mv.Signal(0)

def add() -> None:
    count.value += 1

with mv.Window("Counter", 320, 200):
    with mv.Column(style=mv.Style(padding=16, gap=8)):
        mv.Label(count.map(lambda n: f"Clicked {n:.0f} times"))
        mv.Button("Add one", add)

app.run()
```

Callbacks get the new value (`on_change(text)`, `on_change(checked)`), and
`async def` callbacks run as tasks under `app.run_async()`. Other threads
reach widgets with `app.post()`.

**Library mode:** you own the loop.

```python
import miyov.core as mvc

window = mvc.Window("Meter", 400, 120)
canvas = mvc.Canvas(window)
font = mvc.Font(size=20)
for frame in mvc.frames(120):
    with canvas:
        canvas.clear("#202020")
        canvas.fill_rect(20, 70, frame.time * 60 % 360, 20, "#4cc2ff", radius=10)
        canvas.draw_text(f"{frame.time:.1f} s", 20, 20, font, "#ffffff")
```

`while mvc.wait_events():` is the loop for programs that draw only when
something changes, and `mvc.run(main())` runs asyncio on the UI thread. An
idle loop makes no wakeups in either mode.

Layout, drawing and waiting run with Python's GIL released. Python threads
that compute all the time still compete for the GIL, so `frames()` starts
each frame early and shows it on time: `python.library` prints how even 120
frames a second are next to two such threads. `mvc.frames(window.refresh_rate)`
draws as often as the screen shows a new picture.

Framework animations always run at the refresh rate of the screen (the fastest
one that shows a window of the app). `MIYOV_REFRESH_RATE=120` overrides the
rate that the system reports.

## Packages of your app

`miyov package` turns an app into packages that people can install. It comes
with the wheel, needs Python 3.11 or newer, and packages apps in Python as
well as finished programs in C and C++. Each system makes its own packages.

```
miyov package --init                  # writes miyov.toml: name, version, icon, what to start
miyov package                         # everything this computer has the tools for, into dist/
miyov package --format deb,appimage   # only these
```

| Format | On | Needs | What people get |
|---|---|---|---|
| `deb` | Linux | nothing | Debian, Ubuntu, Mint |
| `rpm` | Linux | `rpmbuild` (package `rpm-build`, on Ubuntu `rpm`) | Fedora, openSUSE |
| `appimage` | Linux | `mksquashfs` (package `squashfs-tools`); downloads the AppImage runtime once | one file that runs without installing |
| `flatpak` | Linux | `flatpak-builder` and Flathub; without them, a folder that is ready for it | every distribution, Flathub |
| `zip` | Windows | nothing | a folder that runs without installing |
| `setup` | Windows | [NSIS](https://nsis.sourceforge.io) | an installer for the current user, without administrator rights |
| `msix` | Windows | `signtool` from the Windows SDK, for signing | the Microsoft Store, or your own signed package |

- An app in Python brings its Python and its `requirements` along, so the
  user needs neither. The packages work with the Linux distributions of the
  same age as the computer that made them, and newer ones: make them on the
  oldest that you support.
- The `.deb` and `.rpm` files require the libraries that the engine opens
  while it runs, and recommend the distribution's color emoji font and Vulkan.
  Flatpak runtimes have both.
- `--certificate app.pfx` signs the Windows packages; the password comes from
  the environment variable `MIYOV_CERTIFICATE_PASSWORD`. Windows warns about
  installers that nobody signed, and does not install such MSIX packages.

## Documentation

Guides, tutorials and the API reference are in `docs/`. To read them as a web
site: `pip install zensical`, `python tools/gen_docs.py` (writes the reference
from the code), `zensical serve`. ctest `python.docs` runs every Python example
in them.

To help, see [CONTRIBUTING.md](CONTRIBUTING.md). The names are covered by
[TRADEMARKS.md](TRADEMARKS.md). [docs/releasing.md](docs/releasing.md) says how a
release is made.

## Targets

| Target | Layer | Links | State |
|---|---|---|---|
| `miyov-base` | 1 | nothing | version + error strings, shared by all modules |
| `miyov-window` | 1 | base (+ user32/dwmapi, libX11, libwayland-client) | Win32, Wayland, X11 and headless backends, caller-owned loop, dirty-rect invalidation, hit testing, DPI |
| `miyov-render` | 1 | base (+ Blend2D, d2d1/d3d11/dxgi/dcomp) | Direct2D, Blend2D and Vulkan canvases, `mv_register_render_pass` |
| `miyov-text` | 1 | base (+ FreeType, HarfBuzz, SheenBidi, libunibreak, libpng/zlib; fontconfig or dwrite) | shaping, fallback, wrapping, bidi carets, selections, glyph atlas |
| `miyov-layout` | 1 | base | Flexbox and Grid solver, incremental, measure callbacks |
| `miyov-a11y` | 1 | base (+ AccessKit C, prebuilt static) | node tree published to UI Automation and AT-SPI |
| `miyov-ui` | 2 | all Layer 1 | `mv_app_run` loop, widget tree, signals, focus and shortcuts, chrome presets, 12 widgets, `mv_register_widget_class`, `mv_register_theme` |

Layer 1 modules never link each other (render consumes a `mv_surface_desc`
instead of a window).

## Backends and runtime overrides

| Surface | Window backend | Default renderer | Other renderers |
|---|---|---|---|
| Windows | `win32` | `direct2d` (hardware, WARP fallback; DirectComposition for `MV_WINDOW_TRANSPARENT`) | `software` (Blend2D + GDI) |
| Linux Wayland | `wayland` | `vulkan` on a hardware GPU, else `software` (Blend2D + wl_shm) | either, forced |
| Linux X11 | `x11` | `vulkan` on a hardware GPU, else `software` (Blend2D + XPutImage) | either, forced |
| none | `headless` | `software` | |

How Linux `AUTO` picks the renderer:

1. If no `/dev/dri` render node belongs to a GPU kernel driver with a
   Vulkan driver (i915, xe, amdgpu, nouveau, nvidia, msm, panfrost, v3d,
   asahi, virtio-gpu), it uses Blend2D without loading Vulkan at all.
   VirtualBox (vmwgfx), containers and CI runners take this path.
2. Otherwise it starts Vulkan and rejects CPU devices (lavapipe, llvmpipe,
   SwiftShader). If no hardware device is usable, it uses Blend2D.

`MIYOV_RENDER_BACKEND=vulkan` or `=software` forces either one.

Why software Vulkan is never picked: measured as private memory (the same
measure as Task Manager on Windows), the Mesa lavapipe driver holds
17-21 MB with an empty device before drawing anything, and the whole app
idles at 27-29 MB. Blend2D idles at about 4 MB, and it is faster on a CPU.
On a hardware GPU, image memory lives in VRAM. Run `hello_window
--measure-idle 10` on such a machine to see its numbers. They aren't
measured in CI, because CI has no GPU.

| Environment variable | Effect |
|---|---|
| `MIYOV_WINDOW_BACKEND=win32\|wayland\|x11\|headless` | Force the window backend (tests use `headless`). |
| `MIYOV_RENDER_BACKEND=software\|vulkan\|direct2d` | Force the renderer when the app asks for `AUTO`. |
| `MIYOV_SCALE=<float>` | DPI scale for X11 (overrides `Xft.dpi`) and headless windows. |

Blend2D (zlib license) is fetched at a pinned commit by CMake
(`MIYOV_BLEND2D_COMMIT`) unless an installed `blend2d` CMake package is
found. It is built static and without its JIT.

Phase 2 dependencies, all fetched at pinned versions and linked statically:
FreeType 2.14.1 (FreeType License), HarfBuzz 15.2.0 (MIT), SheenBidi 3.1.0
(Apache-2.0), libunibreak 8.0.1 (zlib), libpng 1.6.59 (libpng License) with
zlib 1.3.2 (zlib) for bitmap color emoji, and the AccessKit C 0.24.0 release
archive (MIT or Apache-2.0, prebuilt libraries checked against a pinned
SHA-256; `MIYOV_WITH_ACCESSKIT=OFF` leaves it out). Offline builds: set
`FETCHCONTENT_SOURCE_DIR_<NAME>` to a local copy. See [NOTICE](NOTICE).

## Options

| Option | Default | Effect |
|---|---|---|
| `MIYOV_ENABLE_SANITIZERS` | OFF | GCC/Clang: ASan + UBSan (+ LeakSanitizer on Linux). MSVC: ASan only. |
| `BUILD_SHARED_LIBS` | OFF | Shared libraries, one per module (see "Use from another CMake project"). |
| `MIYOV_SINGLE_LIBRARY` | OFF | With `BUILD_SHARED_LIBS=ON`: all modules in one `libmiyov.so` / `miyov.dll`. |
| `MIYOV_INSTALL` | ON at top level | Install rules for `find_package(MiyovCore)`. |
| `MIYOV_SYSTEM_DEPS` | OFF | Use installed HarfBuzz, FreeType, SheenBidi, libunibreak and Blend2D instead of the pinned sources (the vcpkg port does). |
| `MIYOV_BUILD_PYTHON` | OFF | Builds the Python module (`pip install nanobind` first). |
| `MIYOV_BUILD_FRAMEWORK` | ON | Build `miyov-ui`. OFF proves Layer 1 stands alone. |
| `MIYOV_BUILD_EXAMPLES` / `MIYOV_BUILD_TESTS` | ON at top level | |
| `MIYOV_WARNINGS_AS_ERRORS` | ON | `-Werror` / `/WX` |
| `MIYOV_MAX_BINARY_BYTES` | 5000000 | size gate for stripped `hello_window` |
| `MIYOV_WITH_X11` / `MIYOV_WITH_WAYLAND` / `MIYOV_WITH_VULKAN` | ON | Linux backends; each is skipped with a message if its headers are missing. |
| `MIYOV_REQUIRE_LINUX_BACKENDS` | OFF | Fail configuration unless X11, Wayland and Vulkan are all found (CI). |
| `MIYOV_WITH_FONTCONFIG` | ON | Linux system font lookup for fallback (libfontconfig-dev). |
| `MIYOV_WITH_PNG_GLYPHS` | ON | Bitmap color emoji fonts (CBDT/sbix PNG strikes such as Noto Color Emoji) through libpng. Off: those fonts are skipped and emoji fall back to monochrome fonts. |
| `MIYOV_WITH_ACCESSKIT` | ON | Publish accessibility trees through AccessKit (downloads the 72 MB release archive once). |

### Sanitizer split between Windows and Linux

MSVC has no UndefinedBehaviorSanitizer, and LeakSanitizer isn't available
with MSVC either. So `MIYOV_ENABLE_SANITIZERS=ON` gives:

- **Linux, GCC and Clang:** ASan + UBSan + LeakSanitizer, no recovery.
- **Windows, MSVC:** ASan only.

UBSan and leak coverage for the shared code therefore comes from the Linux CI
jobs. Platform-specific Windows code (Win32 window, Direct2D) is covered by
ASan only.

## CI gates (`.github/workflows/ci.yml`)

1. Every public header compiles standalone with `-std=c11 -Wpedantic -pedantic-errors -Werror` (GCC and Clang) and as C++20. The same check runs inside every CMake build (`miyov-c11-header-check`), MSVC included.
2. `miyov-window` builds and passes its tests in a build where `miyov-ui` doesn't exist.
3. Linux GCC, Linux Clang and Windows MSVC builds with warnings as errors; Linux must find all three Linux backends.
4. Sanitizers: GCC and Clang ASan+UBSan (also running `hello_window` on Xvfb and weston), MSVC ASan (see above).
5. Stripped `hello_window` (Library mode) must be under 5 MB (about 2 MB with Blend2D linked in). The minimal Framework-mode app `hello_app` is reported against the same budget but not gated: AccessKit's screen-reader stack makes it about 6.4 MB on Linux and 3.8 MB on Windows.
6. Idle budget: `hello_window --measure-idle` (at startup) and `hello_window --exercise --measure-idle` (after maximize, sidebar animation and restore, twice) must report **< 20 MB private working set when idle** (the Task Manager "Memory" column on Windows; Private_Dirty, its equivalent, on Linux; shared library pages are not counted) ~0% CPU and at most 1 wakeup per second counted over every thread in the process (frequent wakeups keep the CPU out of deep sleep even at 0% CPU; the output lists any thread that woke) on headless (ctest), X11 (Xvfb), Wayland (weston headless) and a real Win32 window with Direct2D. On Windows the 20 MB includes the GPU driver's memory in the process: an idle window releases its GPU device after 10 s, or at once when minimized or in the background, and draws the next frame on the CPU while the GPU comes back on a background thread (no stall; `--verbose` prints the measured times); ctest `budget.own_memory.*` repeats the run on WARP (`MIYOV_D3D_DRIVER=warp`) to show MiyovUI's own share, and `tools\mem_matrix.cmd` compares the GPU settings on one machine. Numbers go to the job summary. Budgets planned for later phases (frame time, input latency, startup, memory under load, and a comparison with Win32, Dear ImGui, Qt, Tauri and Electron) are in [docs/roadmap-performance.md](docs/roadmap-performance.md).
7. Vulkan renderer on lavapipe with `VK_LAYER_KHRONOS_validation`: any validation message fails the job.
8. `layering` test: `src/framework` may include only `<miyov/*.h>` (and `<miyov_abi.hpp>`, which is built on those alone).
9. `MIYOV_BUILD_PYTHON` builds and imports on Windows and Linux.
10. Phase 2: text, layout (with a fuzz test) and accessibility unit tests;
    IME tests on Win32 (IMM32), X11 (XIM and a real IBus pinyin engine) and
    Wayland (sway with a stand-in input method); AccessKit read back through
    UI Automation and AT-SPI; the 16.7 ms long-document frame budget.
11. Phase 3: framework unit tests (every widget's keys, focus ring, signals,
    chrome switching) under the sanitizers too; `bench_framework` (frame and
    input-to-present budgets at scale 1 and 1.5, scale 2 reported);
    `bench.startup.*`; idle and 10,000-row memory budgets for
    `widget_gallery` on headless, Xvfb, weston and Win32; `native.latency.*`
    (real key press to presented frame); `native.gallery.atspi.x11` (all 12
    widgets through AT-SPI); the Phase 3 checklist done with real input on
    the real gallery: `native.gallery.checklist.x11` (openbox and mutter),
    `native.gallery.pinyin.x11` (IBus) and `native.gallery.win32`
    (SendInput + UI Automation). Results go to the job summary.
12. Phases 4 to 6: unit tests for every pack widget, the desktop services
    and the app features (also under the sanitizers); `bench_widget_pack`
    and `bench_widget_pack2` (per-widget frame and input budgets at scale 1
    and 1.5, and no font read from disk during a frame); `bench.startup.*`
    for the galleries; idle and under-load memory budgets for
    `widget_pack_gallery`, `desktop_demo` and `app_features_gallery` on
    headless, Xvfb, weston and Win32; the Python tests for each phase.
13. Shared libraries on Linux and Windows: the whole test suite again, only
    `mv_*` exported (`exports.*`), and an installed copy used by a separate
    app and its plugin (`install.consumer`); the same with everything in one
    library.
14. The vcpkg port installed with vcpkg on Linux and Windows, and an app
    built with it.
15. `wheels.yml`: the wheels for Windows and Linux (Python 3.10 to 3.14), each
    under 5 MB, without dependencies, passing the Python tests; the Linux
    ones also run in small images without X11, Wayland or fontconfig. Then
    `miyov package` makes every package format of a small app with the
    finished wheel, installs it, starts it and removes it again.

**What CI cannot check:** mouse dragging, Aero Snap, double-click maximize,
edge resizing, snap layouts and moving between monitors with different DPI.
Those are in the manual list, [docs/checklists/phase-1.md](docs/checklists/phase-1.md),
for a Windows 11 machine and an Ubuntu 24.04 VM.

## Build on Windows 11 (MSVC)

Needs Visual Studio 2022 or 2026 with "Desktop development with C++"
(includes CMake, Ninja and the Windows SDK with Direct2D/DirectComposition),
and git (CMake fetches Blend2D). Open the **x64 Native Tools Command Prompt**:

```bat
cd path\to\miyov-core
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release
build\windows-release\examples\hello_window.exe
```

ASan build (run from the same prompt so the ASan DLL is on PATH):

```bat
cmake --preset windows-asan
cmake --build --preset windows-asan
ctest --preset windows-asan
```

Visual Studio can also open the folder directly (File > Open > Folder) and
uses `CMakePresets.json`.

## Build on Ubuntu 24.04

```bash
sudo apt install build-essential cmake ninja-build git \
    libx11-dev libwayland-dev wayland-protocols libxkbcommon-dev libvulkan-dev \
    libfontconfig-dev fonts-noto-core fonts-noto-cjk
# optional: clang libclang-rt-18-dev (Clang sanitizers), mesa-vulkan-drivers
cmake --preset linux-release && cmake --build --preset linux-release && ctest --preset linux-release
./build/linux-release/examples/hello_window

# ASan + UBSan (GCC by default; add -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ for Clang)
cmake --preset linux-asan && cmake --build --preset linux-asan && ctest --preset linux-asan
```

`libclang-rt-18-dev` is only needed for Clang sanitizer builds.

## Plugin hooks (for miyov-pro)

`miyov.h` declares three registration entry points. Each takes a vtable that
starts with `struct_size` and `abi_version`, so the host rejects plugins built
for an incompatible ABI (`MV_ERROR_ABI_MISMATCH`):

- `mv_register_widget_class(const mv_widget_class_vtable*, mv_widget_class_id*)`
- `mv_register_render_pass(const mv_render_pass_vtable*, mv_render_pass_id*)`
- `mv_register_theme(const mv_theme_vtable*, mv_theme_id*)`

A plugin in its own `.dll` or `.so` must share one copy of MiyovUI with the
app that loads it, so both need the shared build below.
`tests/consumer` is a small app with a plugin.

## Use from another CMake project

Install it once. `BUILD_SHARED_LIBS=ON` gives one shared library per module,
`MIYOV_SINGLE_LIBRARY=ON` on top of that puts them all into one file, and
without either you get static libraries:

```bash
cmake --preset linux-release -DBUILD_SHARED_LIBS=ON -DMIYOV_SINGLE_LIBRARY=ON   # windows-release on Windows
cmake --build --preset linux-release
cmake --install build/linux-release --prefix /path/to/miyov
```

Then, with `-DCMAKE_PREFIX_PATH=/path/to/miyov`:

```cmake
find_package(MiyovCore 0.1 CONFIG REQUIRED)
target_link_libraries(app PRIVATE Miyov::ui)      # Framework mode
target_link_libraries(app PRIVATE Miyov::window)  # or single Library mode modules
```

The target names are the same for every kind of build. With static libraries
the project needs C++ enabled (`project(app LANGUAGES C CXX)`), also when its
own code is C. The shared libraries export the `mv_*` functions and nothing else, so an app can
use its own FreeType, HarfBuzz or libpng. On Windows, put `bin` on `PATH` or
copy the DLLs next to the program. `add_subdirectory` and `FetchContent` work
too.

On Linux, X11, Wayland, xkbcommon, fontconfig and Vulkan are opened when they
are needed, so a program starts on systems without them, and its package has
to name them itself (`libx11-6`, `libwayland-client0`, `libxkbcommon0`,
`libfontconfig1`, `libvulkan1` on Debian and Ubuntu).

## Use from vcpkg

`ports/` holds an overlay port that builds this checkout (`x64-windows`,
`x64-windows-static-md`, `x64-linux`, `x64-linux-dynamic`). It is not in the
public vcpkg registry yet:

```bash
vcpkg install miyov-core --overlay-ports=/path/to/miyov-core/ports
```

In a project with its own `vcpkg.json`, list `miyov-core` under
`dependencies` and add `"overlay-ports": ["/path/to/miyov-core/ports"]` to
`vcpkg-configuration.json`. Then use `find_package(MiyovCore)` as above.
`ports/blend2d` comes along because the registry's Blend2D is too old.
