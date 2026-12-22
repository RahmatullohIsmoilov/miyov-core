# Phase 2 checklist: text, layout and accessibility

Most of Phase 2 is checked by programs, in CI and on your machines. This
page lists what runs automatically, the exact commands for the two
reference machines, and the short list that still needs a person (a screen
reader speaking, a person typing with a real input method).

Reference machines:

- **Windows 11**, Visual Studio 2026 Developer Command Prompt, repository at
  `D:\hppppppp\My_Projects\miyovcore\miyov-core`.
- **Ubuntu 24.04 in VirtualBox**, X11 session, repository at `~/miyov-core`.

## Get the code and build

Until the Phase 2 PR is merged, the code is on the branch
`claude/project-thread-wm5lfz`. After the merge, use `main`.

The first configure downloads FreeType, HarfBuzz, SheenBidi, libunibreak
(git, pinned tags) and the AccessKit C release (about 72 MB, pinned by
SHA-256), so it needs network access once per build directory.

**Windows 11** (x64 Native Tools / Developer Command Prompt for VS 2026):

```bat
cd /d D:\hppppppp\My_Projects\miyovcore\miyov-core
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
    fcitx5 fcitx5-chinese-addons at-spi2-core python3-pyatspi libglib2.0-bin dbus-daemon
cd ~/miyov-core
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
| `test_text` | HarfBuzz shaping, font fallback chains (bundled fonts, then fontconfig / DirectWrite), line wrapping, multi-line measurement, RTL (Arabic, Hebrew) and CJK shaping, bidi caret movement, hit testing, multi-line UTF-8 selection rects, grapheme boundaries, glyph atlas (grayscale, subpixel, color); the editor's Shift+arrow and mouse-drag selections across its Arabic and Hebrew lines (the highlight covers exactly the selected characters, split into boxes on mixed lines); bitmap color emoji (CBDT, like Noto Color Emoji) scaled from their strike, the skin-tone sequence as one glyph, and a skin tone the font lacks never drawn as an empty box |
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
| `native.text_input.win32` | `WM_CHAR` text (Latin, Cyrillic, CJK, an emoji surrogate pair), no text for control keys, IME attach/detach with text input, an IMM32 composition string shown as `MV_EVENT_IME_COMPOSITION` and committed as text (Japanese IME loaded for the test thread in CI) |
| `native.text_input.x11` | XIM: Shift, Cyrillic and Katakana keysyms, dead key composition, no text for control keys |
| `native.ime.ibus.x11` | a private `ibus-daemon` (with its own panel) and the libpinyin engine over XIM: typing `nihao` shows a composition, the candidate popup opens just under the caret, Space commits 你好, Escape commits nothing, disabling text input ends the composition |
| `native.ime.fcitx5.x11` | the same steps through a private Fcitx 5 with its Pinyin engine (`fcitx5-chinese-addons`) over XIM, including the candidate popup under the caret |
| `native.ime.fcitx5.wayland.sway` | Fcitx 5 as sway's real Wayland input method (input-method-v2): `nihao` composes, Space commits 你好, keys type directly with text input disabled. Its popup is a surface only the compositor places, so the popup position is checked on X11 |
| `native.text_input.wayland.sway` | xkbcommon typing (Shift, a Russian layout group, a dead key), key repeat on a timer that stops on release, and text-input-v3 driven by a stand-in input method (activation only while text input is enabled, preedit, commit) |
| `native.a11y.atspi.x11.*` | AccessKit to AT-SPI, read by pyatspi like Orca: roles, names, description, states, focus, a text input's Text interface (text, characters, a word, selection, caret), the click action, an incremental update seen by the client, and the idle budget with AccessKit's threads running. Screen positions: the window is moved three times (the client asks for two of the moves through a button) and after each move the window, a button, the text input and a character are reported where they are drawn on screen (client origin measured over a separate X connection, plus logical rect times scale; the root window's pixels show the button and the text there). Runs at scale 1.0 and 1.5 (`scale1.0`, `scale1.5`), borderless with no window manager, and decorated inside an openbox frame (`wm.scale*`: reparented, `_NET_FRAME_EXTENTS`) |
| `native.editor.atspi.x11.scale1.0`, `.scale1.5` | the real `text_editor` read like Orca reads it: the window frame, the "Clear" push button and its description, the "Document" multi-line entry, the caption buttons and the reading order; the document's Text interface (the sample text, the caret, lines and words in English, Russian and Arabic, character boxes), the caret and a selection set by the client and applied by the editor; the client moves the editor's window twice (Xlib) and, where it opened and after each move, the "Clear" button's AT-SPI box lies exactly on the drawn button (screen pixels 2 px inside and outside each edge) and the first character's screen box is its window box plus the window's position; then 10 s idle with the client still connected (CPU at most 0.5%, at most 1 wakeup/s across all threads); Clear empties the document and Close ends the editor with exit code 0 |
| `native.a11y.uia.win32` | AccessKit to UI Automation, read by an IUIAutomation client thread like Narrator: control types, FullDescription, toggle state, IsEnabled, bounding rectangle at the window's DPI, per-monitor DPI awareness of the threads UI Automation calls the provider on, the Invoke pattern, an incremental update, and the bounding rectangle again after a `WM_DPICHANGED` to another scale and back (what Windows sends when the window moves to another monitor) |
| `native.editor.uia.win32` | the real `text_editor`, read from another process like Narrator: window name, the "Clear", "Minimize", "Maximize", "Close" buttons and the "Document" edit with the sample text, the reading order Narrator's Caps+Right walks, highlight boxes at the display's scale, keyboard focus in the document, the document's Text pattern (whole text, caret at the end, the first line and word as Narrator reads them, the first line's box on screen, and Select moving the editor's real selection), and Invoke on Clear (empties the document), Maximize (maximizes, renamed "Restore") and Close (exits) |
| `native.editor.axe.win32` | Axe.Windows, the rules engine behind Accessibility Insights FastPass, on the running editor; every error is printed and fails the test. Uses a .NET 8 SDK when one is installed, else the newest SDK; the first run downloads the Axe.Windows package. Skipped, with the reason, when there is no SDK or when the SDK's compiler cannot start because Windows lacks the CET fixes .NET 9 and later need ("Your Windows doesn't fully support CET": install the .NET 8 SDK or Windows updates) |
| `native.ime_keys.win32` | the installed Microsoft Japanese IME and Microsoft Pinyin, typed with real key presses: `nihongo` composes にほんご inline at the caret, Space converts to 日本語, a second Space opens the candidate list next to the caret, Enter commits; `nihao` then `1` commits 你好. Keys go only to the test's own foreground window. Runs where Japanese or Chinese (Simplified) is installed as a keyboard language and skips elsewhere. CI runs it for real in the "Windows IME typing (Japanese, Pinyin)" job, which installs both keyboards and sets `MIYOV_TEST_REQUIRE_IME=1` so that a missing IME, a window that cannot reach the foreground, or a candidate list that never appears fails the job. This is where the test lives for machines that cannot download language features |

**Frame-time budget:** `bench_long_document` scrolls and edits a
2,000-paragraph multi-script document (about 450 KB of UTF-8 cycled from
`tests/data/multiscript.txt`) headless: shaping with miyov-text, layout with
miyov-layout (a scroll view with one measured node per paragraph), and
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

Most of the old Windows list is now automated (see the table above). Run
`ctest --preset windows-native` and keep the keyboard and mouse still for
the minute it takes. Real Japanese and Pinyin typing runs in CI (the
"Windows IME typing" job installs both keyboards); locally it runs only
where they are installed, and skips otherwise. What is left needs a person:

- [ ] **Narrator speech** (Ctrl+Win+Enter): focus the editor. Narrator says
      "MiyovUI text editor", then "Clear, button" and "Document, edit";
      Caps+Right walks Clear, Document, Minimize, Maximize, Close; with
      "Clear" in focus, Caps+Enter clears the text. (The test checks the
      tree, order and actions Narrator reads, not what it says aloud.)
- [ ] **Look at the boxes**: with Narrator on, its blue focus box sits on the
      button and on the text area, also after dragging the window to a
      monitor with another scale (the test covers the numbers with a
      simulated scale change; a real second monitor is the final word).
- [ ] **Candidate window** (optional, only with the Japanese keyboard
      installed): glance at the candidate list next to the caret. CI checks
      its position on every push.
- [ ] **Sharp text** after a scale change (only visible to the eye).

**Ubuntu 24.04 (X11 session)**

The tree Orca reads, IBus and Fcitx 5 Pinyin (with the popup position),
dead keys and idle with a screen reader client connected are automated
(see the table above). What is left needs a person:

- [ ] **Orca speech** (Super+Alt+S, or `orca` in a terminal): focus the
      editor and listen: the window, "Clear push button", "Document" and
      its text read by line and word with the arrow keys.
- [ ] **Your own desktop session**: IBus or Fcitx 5 as configured by GNOME
      (Settings > Keyboard), not the private daemons the tests start.

**Not covered anywhere yet:** macOS (no backend before v0.3), the Wayland
session on a real GNOME/KDE desktop (the tests use sway, with a stand-in
input method and with Fcitx 5), the on-screen position of accessibility
boxes in a Wayland session (Wayland does not tell clients where their
windows are, so mv_window_get_screen_bounds reports it as unknown and
AT-SPI positions there stay window-relative, as with GTK 4; on X11 they are
screen-correct, see `native.a11y.atspi.x11.*`), and the colors of emoji on Linux need a color emoji font
installed (`fonts-noto-color-emoji`, present on Ubuntu desktops by default).
