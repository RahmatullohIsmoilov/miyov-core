# Phase 2 checklist: text, layout and accessibility

Most of Phase 2 is checked by programs, in CI and on your machines. This
page lists what runs automatically, the exact commands for the two
reference machines, and the short list that still needs a person (a screen
reader speaking, a person typing with a real input method).

Reference machines:

- **Windows 11**, Visual Studio 2026 Developer Command Prompt, repository at
  `D:\hppppppp\My_Projects\vexelcore\vexel-core`.
- **Ubuntu 24.04 in VirtualBox**, X11 session, repository at `~/vexel-core`.

## Get the code and build

Until the Phase 2 PR is merged, the code is on the branch
`claude/project-thread-wm5lfz`. After the merge, use `main`.

The first configure downloads FreeType, HarfBuzz, SheenBidi, libunibreak
(git, pinned tags) and the AccessKit C release (about 72 MB, pinned by
SHA-256), so it needs network access once per build directory.

**Windows 11** (x64 Native Tools / Developer Command Prompt for VS 2026):

```bat
cd /d D:\hppppppp\My_Projects\vexelcore\vexel-core
git fetch origin
git checkout claude/project-thread-wm5lfz
git pull
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release
ctest --preset windows-native
set ED=build\windows-release\examples\text_editor.exe
```

`budget.idle.hello_window` opens a window and measures it while idle for
about 14 seconds. Park the mouse on the taskbar until it finishes: moving
over the window repaints hover states, and after a frame the GPU device
(and its 15 to 20 MB of driver memory) is kept for 10 seconds by design.

**Ubuntu 24.04:**

```bash
sudo apt update
sudo apt install build-essential cmake ninja-build git pkg-config \
    libx11-dev libxtst-dev libwayland-dev libwayland-bin wayland-protocols \
    libxkbcommon-dev libvulkan-dev libfontconfig-dev fonts-noto-core fonts-noto-cjk
# For the native tests (each runs in its own private display and D-Bus):
sudo apt install xvfb openbox sway grim weston ibus ibus-libpinyin \
    at-spi2-core python3-pyatspi libglib2.0-bin dbus-daemon
cd ~/vexel-core
git fetch origin && git checkout claude/project-thread-wm5lfz && git pull
cmake --preset linux-release && cmake --build --preset linux-release
ctest --preset linux-release
ctest --preset linux-native
ED=./build/linux-release/examples/text_editor
```

`ctest --preset linux-asan` / `windows-asan` run the same unit tests under
the sanitizers (ASan + UBSan + LeakSanitizer on Linux, ASan on MSVC).

## What runs automatically

**Unit tests (no window, `ctest --preset *-release`):**

| Test | What it checks |
|---|---|
| `test_text` | HarfBuzz shaping, font fallback chains (bundled fonts, then fontconfig / DirectWrite), line wrapping, multi-line measurement, RTL (Arabic, Hebrew) and CJK shaping, bidi caret movement, hit testing, multi-line UTF-8 selection rects, grapheme boundaries, glyph atlas (grayscale, subpixel, color) |
| `test_layout` | Flexbox (grow/shrink with min/max freezing, wrap, alignment, auto margins, automatic minimum size, reverse directions, percentages, aspect ratio, absolute positioning) and Grid (fixed, fr, intrinsic tracks, spans, auto placement), incremental relayout |
| `test_layout_fuzz` | 2,000 random trees: finite output, determinism, and incremental relayout equal to a fresh solve; failures are reduced to a minimal tree |
| `test_a11y` | the accessibility tree: change tracking for incremental publishing, removal, UTF-8 validation, a 20,000-deep and 10,000-wide tree |
| `test_render` | glyph atlas quads on the canvas (coverage, subpixel, color, clipping) |
| `bench_long_document`, `.scale2` | the 16.7 ms frame budget, see below |

**Native tests (`ctest --preset *-native`):** each one runs on its own
window. On Linux each starts a private display server (Xvfb or headless
sway) and, for accessibility, a private D-Bus and AT-SPI bus, so nothing
reaches your desktop and you can keep working while they run. On Windows
input is posted only to the test's own window.

| Test | What it checks |
|---|---|
| `native.text_input.win32` | `WM_CHAR` text (Latin, Cyrillic, CJK, an emoji surrogate pair), no text for control keys, IME attach/detach with text input, an IMM32 composition string shown as `VX_EVENT_IME_COMPOSITION` and committed as text (Japanese IME loaded for the test thread in CI) |
| `native.text_input.x11` | XIM: Shift, Cyrillic and Katakana keysyms, dead key composition, no text for control keys |
| `native.ime.ibus.x11` | a private `ibus-daemon` with the libpinyin engine: typing `ni` shows a composition, Space commits a Chinese character, Escape commits nothing, disabling text input ends the composition |
| `native.text_input.wayland.sway` | xkbcommon typing (Shift, a Russian layout group, a dead key), key repeat on a timer that stops on release, and text-input-v3 driven by a stand-in input method (activation only while text input is enabled, preedit, commit) |
| `native.a11y.atspi.x11` | AccessKit to AT-SPI, read by pyatspi like Orca: roles, names, description, states, focus, screen positions at 150%, the click action, an incremental update seen by the client, and the idle budget with AccessKit's threads running |
| `native.a11y.uia.win32` | AccessKit to UI Automation, read by an IUIAutomation client thread like Narrator: control types, FullDescription, toggle state, IsEnabled, bounding rectangle at the window's DPI, per-monitor DPI awareness of the threads UI Automation calls the provider on (hosted CI monitors are at 100%, so this is the check that covers other scales there; run it on a 125% or 150% display too), the Invoke pattern and an incremental update |

**Frame-time budget:** `bench_long_document` scrolls and edits a
2,000-paragraph multi-script document (about 450 KB of UTF-8 cycled from
`tests/data/multiscript.txt`) headless: shaping with vexel-text, layout with
vexel-layout (a scroll view with one measured node per paragraph), and
painting the whole 1280x800 frame on the software renderer, at scale 1 and
2. Every frame after the first must take at most 16.7 ms, and the first
frame (cold glyph atlas, font fallback) at most 100 ms. CI writes p50, p95
and the worst frame to the job summary. On the development machine the
worst frame was 7.4 ms at scale 1 and 9.4 ms at scale 2. To run it yourself:

```bat
build\windows-release\tests\bench_long_document.exe
build\windows-release\tests\bench_long_document.exe --scale 2
```

```bash
./build/linux-release/tests/bench_long_document
./build/linux-release/tests/bench_long_document --scale 2
```

## What still needs a person

CI cannot hear a screen reader or watch a person type with an input
method's candidate window. Start the editor (`%ED%` or `$ED`); it prints
whether accessibility was published.

**Windows 11**

- [ ] **Narrator** (Ctrl+Win+Enter): focus the editor window. Narrator
      reads "VexelUI text editor", then the "Clear" button and the
      "Document" edit field. Caps+Right moves between them. With the
      "Clear" button in focus, Caps+Enter clears the text.
- [ ] **Accessibility Insights for Windows** (free, from Microsoft): hover
      the window in Live Inspect. The tree shows a window with a button
      "Clear" and an edit "Document"; the highlight boxes sit on the
      button and the text area. Run its FastPass: no errors expected
      except possibly "name/value" notes on the document value.
- [ ] **Japanese IME** (Settings > Time & language > Language & region > add
      Japanese, then Win+Space to switch): type `nihongo`, the underlined
      composition appears inline at the caret, Space shows the candidate
      window next to the caret (not at the top-left of the screen), Enter
      commits 日本語.
- [ ] **Chinese (Microsoft Pinyin)**: type `nihao`, pick 你好 from the
      candidate list with a number key.
- [ ] Selection: Shift+arrows and mouse drag across the Arabic and Hebrew
      lines select the right characters, and the highlight follows the text
      visually (it may split into several boxes on mixed lines).
- [ ] Move the window to a monitor with another scale (or change the scale
      in Settings > Display): text stays sharp, and the Narrator/Accessibility
      Insights highlight boxes still match.

**Ubuntu 24.04 (X11 session)**

- [ ] **Orca** (Super+Alt+S, or `orca` in a terminal): focus the editor.
      Orca reads the window, the "Clear" push button and the "Document"
      text. Accerciser (`sudo apt install accerciser`) shows the same tree.
- [ ] **IBus pinyin** (Settings > Keyboard > add "Chinese (Intelligent
      Pinyin)", Super+Space to switch): type `nihao`, the composition shows
      inline at the caret, the candidate popup sits under the caret, Space
      commits 你好.
- [ ] **Fcitx 5** instead of IBus (`sudo apt install fcitx5 fcitx5-chinese-addons`,
      `im-config -n fcitx5`, log out and in): the same steps work.
- [ ] Dead keys: with the "English (US, intl., with dead keys)" layout,
      `'` then `e` types é.
- [ ] Idle: leave the editor alone with Orca running; `top -p $(pgrep text_editor)`
      shows 0.0% CPU.

**Not covered anywhere yet:** macOS (no backend before v0.3), the Wayland
session on a real GNOME/KDE desktop (the test uses sway with a stand-in
input method), and color emoji on Linux without a color emoji font
installed (`fonts-noto-color-emoji`).
