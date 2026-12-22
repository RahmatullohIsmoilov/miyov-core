# Phase 1 checklist: windowing and canvas

Almost all of Phase 1 is now checked by programs. This page says what runs
automatically, how to run it yourself, and the short list of things a
program cannot judge, which still need a person.

Reference machines:

- **Windows 11**, Visual Studio 2026 (MSVC 19.52), real GPU.
- **Ubuntu 24.04 in VirtualBox**, weak virtual GPU, Wayland session may be
  unavailable or limited.

## Get the code and build

Until the Phase 1 PR is merged, the code is on the branch
`claude/project-thread-8lr44g`. After the merge, use `main`.

**Windows 11.** Open **x64 Native Tools Command Prompt for VS 2026** from
the Start menu. It puts MSVC, CMake and Ninja on PATH. Then run:

```bat
git clone https://github.com/RahmatullohIsmoilov/miyov-core.git
cd miyov-core
git checkout claude/project-thread-8lr44g
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release
set HW=build\windows-release\examples\hello_window.exe
```

**Ubuntu 24.04 VM:**

```bash
sudo apt update
sudo apt install build-essential cmake ninja-build git pkg-config libx11-dev libxtst-dev \
    libwayland-dev libwayland-bin wayland-protocols libvulkan-dev mesa-vulkan-drivers
# For the native interaction tests (each runs in its own private server):
sudo apt install xvfb openbox sway grim weston
git clone https://github.com/RahmatullohIsmoilov/miyov-core.git
cd miyov-core
git checkout claude/project-thread-8lr44g
cmake --preset linux-release && cmake --build --preset linux-release && ctest --preset linux-release
HW=./build/linux-release/examples/hello_window
```

`hello_window` prints the backends it picked on its first line, for example
`window=win32, renderer=direct2d (hardware, composition), scale=1.25`.
Add `--verbose` to print every resize, DPI change and painted damage rect.

## What runs automatically

`ctest --preset windows-release` / `linux-release` runs the headless unit
tests (no window needed, they pass over SSH). CI also runs sanitizers, the
binary size gate, the idle budget (Xvfb, weston headless, Win32) and Vulkan
with the validation layer.

The **interaction tests** open a real window and drive it with synthetic
mouse and keyboard input, then read the window state and screen pixels
back. CI runs them on every push. To run them yourself:

```bat
:: Windows. Takes about 30 s. Don't touch the mouse or keyboard while it runs.
ctest --preset windows-native
```

```bash
# Ubuntu, from any session (GNOME, KDE, X11 or Wayland, or over SSH). About
# 2 minutes. Nothing appears on your desktop and you can keep using it.
ctest --preset linux-native
```

On Linux every test starts its own private display server and runs there:
the X11 tests in an Xvfb with openbox (or with no window manager), the
Wayland tests in a headless sway or weston. Their synthetic clicks and their
Xft.dpi/XSETTINGS changes never reach your desktop, and each test also refuses
to press the mouse anywhere but on its own window. Run directly, outside
ctest, the test programs skip with a note. To try the X11 tests under
another window manager, install it and name it, for example:

```bash
sudo apt install mutter
MIYOV_TEST_X11_WM="mutter --x11 --replace" ctest --preset linux-native -R x11   # GNOME's WM
MIYOV_TEST_X11_WM="kwin_x11 --replace" ctest --preset linux-native -R x11       # KDE's WM
```

What they check:

| Area | Windows (SendInput, DWM) | Linux X11 (XTest, at scale 1.0 and 1.5) | Linux Wayland (sway / weston headless) |
|---|---|---|---|
| Opens at the requested logical size, no OS frame | yes | yes | yes (both) |
| Renderer picked, rounded-corner and composition attributes | yes | n/a | n/a |
| Pixels of title bar, sidebar, content match what was drawn | yes | yes | yes (sway, screenshots per output) |
| Title bar drag moves the window by the mouse delta | yes | yes | yes (sway) |
| Double-click maximize fills the work area, double-click restores | yes | yes | no (sway tiles; no maximize for floating windows) |
| No resize edges while maximized | yes | yes | no |
| Win+Left half snap, Win+Up maximize, Win+Down restore | yes | n/a | n/a |
| All 8 edges and corners resize in the right direction | yes | yes | right edge (sway) |
| Minimum size 160 x 100 holds | yes | yes | no |
| Hit-test result for every edge, the title bar and each traffic light | yes | yes | title bar, right edge, red light (sway) |
| Scale change: logical size kept, input and pixels right at the new scale, and back | yes (`WM_DPICHANGED` 150% and back) | yes (Xft.dpi 144, XSETTINGS 120 and 192, manager exit, back to 96; with and without a window manager) | yes (sway: moved between outputs at 1 and 1.5, live change to 2, back; weston: integer scale 1 and 2) |
| Traffic lights: green maximize/restore, yellow minimize, red close | yes | yes | red close (sway) |
| Server-side decorations not forced on the borderless window | n/a | n/a (Motif hints) | yes (sway with xdg-decoration, weston without) |
| Translucent window has no Windows caption buttons, at any size | yes | n/a | n/a |
| 0 repaints while idle after interaction and at minimum size | yes | yes | no |

Not covered by these tests:
- A real second monitor. On Windows a DPI change on one monitor sends the
  same `WM_DPICHANGED` message as a move to another monitor, so the logic is
  the same; only the straddle behaviour below is different. On Wayland the
  sway test does move the window between two outputs at different scales.
- The full GNOME and KDE desktops (panels, docks, gsd-xsettings). CI runs the
  X11 tests under openbox and under mutter, GNOME's window manager, and the
  tests measure maximize against the work area, so docks and panels don't
  matter. The backends use no desktop-specific code: X11 reads XSETTINGS
  (what GNOME, Xfce, MATE, Cinnamon and LXQt run) or Xft.dpi (KDE, xrdb),
  and Wayland uses only standard protocols, so the tests stand in for them
  with a minimal XSETTINGS manager, sway and weston. A compositor that forces server-side
  decorations is reported by `mv_window_has_system_frame()`, but none in CI
  does that.
- Fractional scale on weston (weston 13 has no fractional-scale-v1; sway
  covers it at 1.5).

## What still needs a person

These are the items a program can't judge or can't reach. Run `%HW%` or
`$HW` and tick each box.

**Windows 11**

- [ ] Dragging and resizing feel smooth, without lag, flicker or black
      frames. (A test can check where the window ended up, not how it felt
      on the way.)
- [ ] The first line of `%HW% --verbose` says `backdrop=acrylic (...)` or
      `backdrop=blur (...)` (blur on Windows 11 21H2 and Windows 10 before 1803). With the window active, the sidebar
      shows the blur of what's behind it, and
      the DWM drop shadow and rounded corners look right.
- [ ] Hovering the green light for a moment shows the Windows 11 snap
      layouts flyout. (The flyout is shell UI with no API to read it.)
- [ ] Use the window for a while (maximize, resize, click rows), then leave
      it alone for 12 seconds (the GPU is released after 10 s of idle, or
      at once when minimized or in the background). Task Manager > Details
      shows `hello_window.exe` at 0% CPU and under 20 MB in the Memory
      column (the budget: < 20 MB private working set when idle, GPU
      driver included, shared library pages not counted; and at most 1
      wakeup per second over all threads, which `--measure-idle` checks). Hovering a row afterwards must feel instant; `--verbose`
      prints `renderer: ...` lines with the measured release and return times.
      (`%HW% --exercise --measure-idle 10` checks the same thing; ctest
      `budget.own_memory.*` shows MiyovUI's own share on WARP, and
      `tools\mem_matrix.cmd` compares GPU settings if it is over.)
- [ ] Only with two monitors at different scales: a window straddling both
      switches scale once more than half crosses over, without flickering
      between sizes.

**Ubuntu (VirtualBox)**

- [ ] Dragging and resizing feel smooth (note the VM; a weak virtual GPU
      can lag on its own).
- [ ] If a Wayland session is available (`echo $XDG_SESSION_TYPE`): drag,
      double-click maximize, the 8 edges and the traffic lights work there
      too.
- [ ] Wayland with Settings > Displays > Scale 150%: the window re-renders
      sharp and `--verbose` prints `dpi scale 1.50`. Changing the scale while
      it runs keeps the window's size on screen.
- [ ] X11 session: Settings > Displays > Scale (or Fractional scaling) while
      `$HW --verbose` runs prints the new `dpi scale` and the window keeps
      its size on screen.

## Linux renderer choice

The default renderer on Linux is picked automatically. It is Vulkan when
the machine has a hardware GPU with a Vulkan driver, and Blend2D (CPU)
otherwise. A VirtualBox VM uses Blend2D, because its virtual GPU (vmwgfx)
has no Vulkan driver, and software Vulkan (lavapipe) is never picked: an
empty lavapipe device alone holds 17-21 MB of private memory.
`MIYOV_RENDER_BACKEND=vulkan` or `=software` forces either one.
