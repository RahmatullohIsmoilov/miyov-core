# Phase 1 manual checklist: windowing and canvas

CI covers what a headless runner can check: unit tests (including a 150%
DPI run of the window tests), sanitizers, the binary size gate, the idle
budget on Xvfb, weston (headless) and a Win32 window, and Vulkan with the
validation layer on lavapipe. It cannot move a mouse, snap a window or
plug in a second monitor. This list covers that, on the two reference
machines:

- **Windows 11**, Visual Studio 2026 (MSVC 19.52), real GPU.
- **Ubuntu 24.04 in VirtualBox**, weak virtual GPU, Wayland session may be
  unavailable or limited.

Tick each box, and note anything odd next to it with the build commit.

## Get the code and build

Until the Phase 1 PR is merged, the code is on the branch
`claude/project-thread-8lr44g`. After the merge, use `main`.

**Windows 11.** Open **x64 Native Tools Command Prompt for VS 2026** from
the Start menu. It puts MSVC, CMake and Ninja on PATH. Then run:

```bat
git clone https://github.com/RahmatullohIsmoilov/vexel-core.git
cd vexel-core
git checkout claude/project-thread-8lr44g
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release
set HW=build\windows-release\examples\hello_window.exe
%HW% --verbose
```

**Ubuntu 24.04 VM:**

```bash
sudo apt update
sudo apt install build-essential cmake ninja-build git \
    libx11-dev libwayland-dev wayland-protocols libvulkan-dev mesa-vulkan-drivers
git clone https://github.com/RahmatullohIsmoilov/vexel-core.git
cd vexel-core
git checkout claude/project-thread-8lr44g
cmake --preset linux-release && cmake --build --preset linux-release && ctest --preset linux-release
HW=./build/linux-release/examples/hello_window
$HW --verbose
```

Every ctest should pass on both machines. They run without a window, so
they pass even over SSH.

`hello_window` prints the backends it picked on its first line, for example
`window=win32, renderer=direct2d (hardware, composition), scale=1.50`.
Add `--verbose` to print every resize, DPI change and painted damage rect.

## Windows 11

Run `%HW% --verbose`.

**Look**

- [ ] Window has no OS title bar or border; corners are rounded by DWM.
- [ ] DWM drop shadow is visible around the window.
- [ ] Sidebar is translucent (acrylic blur of what is behind the window).
      `--opaque` gives a solid sidebar.
- [ ] First line says `renderer=direct2d (hardware, composition)`
      (`direct2d (hardware)` with `--opaque`).

**Drag and title bar** (the title bar is the top 52 px, right of the
traffic lights)

- [ ] Dragging the title bar moves the window smoothly, without lag or
      flicker.
- [ ] Double-click on the title bar maximizes; double-click again restores.
- [ ] Dragging to the top edge maximizes, to a left/right edge snaps to
      half, to a corner snaps to a quarter (Aero Snap).
- [ ] Dragging a maximized window down from the title bar restores it under
      the cursor.
- [ ] Win+Up / Win+Down / Win+Left / Win+Right work.
- [ ] Right-click on the title bar (or Alt+Space) shows the system menu.

**Traffic lights** (top-left: red close, yellow minimize, green zoom)

- [ ] Hovering the buttons highlights them.
- [ ] Yellow minimizes with the normal animation; clicking the taskbar icon
      restores it.
- [ ] Green toggles maximize. Hovering green for a moment shows the Windows 11
      snap layouts flyout.
- [ ] Red closes the window and the process exits.

**8-edge resize**

- [ ] The cursor changes to the right resize arrow on all four edges and
      four corners, just inside the visible edge.
- [ ] Resizing from each of the 8 handles works; content repaints without
      black or stretched frames.
- [ ] There are no resize handles while maximized.
- [ ] Window cannot be made smaller than about 160 x 100.

**Mixed DPI (100% + 150%)**: Settings > System > Display, give one monitor
100% and the other 150%. With only one monitor, change its scale between
100% and 150% while the app runs. That sends the same `WM_DPICHANGED`
message, so it covers everything below except moving between monitors.

- [ ] Start on the 100% monitor (`scale=1.00`), drag to the 150% monitor:
      `--verbose` prints `dpi scale 1.50`, the window keeps the same
      logical size (about 1.5x the pixels) and content stays sharp.
- [ ] On the 150% monitor, the traffic lights, title bar drag area and all
      8 resize edges are exactly where they are drawn (no offset).
- [ ] Drag back to 100%: `dpi scale 1.00`, hitboxes still exact.
- [ ] Same check while the window straddles both monitors: it switches
      scale when more than half crosses over and does not flicker between
      sizes.
- [ ] Maximize on each monitor fills that monitor's work area exactly (no
      pixels leak onto the neighbour, taskbar not covered).

**Idle budget**

- [ ] `%HW% --measure-idle 10` prints `PASS` (< 20 MB private working set,
      ~0% CPU, 0 wakeups). The shared system DLL pages (d3d11, d2d1, dcomp)
      are printed separately and not budgeted.
- [ ] With the window open and untouched, Task Manager > Details shows
      `hello_window.exe` at 0% CPU and Memory (active private working set)
      under 20 MB.
- [ ] `%HW% --animate 5` reports about 120 fps on a 120 Hz+ display (vsync
      caps it at the monitor rate on 60 Hz panels).

## Ubuntu 24.04 (VirtualBox)

Check which session you are in: `echo $XDG_SESSION_TYPE` (`wayland` or
`x11`). Without VirtualBox 3D acceleration, GNOME often falls back to X11.
Run every section on the session you have; if Wayland is available, run it
on both (`VEXEL_WINDOW_BACKEND=x11` forces X11 through XWayland).

Run `$HW --verbose`. The default renderer on Linux is Blend2D (CPU):
expected first line `window=wayland, renderer=software (blend2d, wayland shm)`
or `window=x11, renderer=software (blend2d, x11)`.

**Look**

- [ ] No title bar from the window manager (borderless).
- [ ] Wayland: rounded corners and translucent sidebar. X11 without a
      compositor: square corners and an opaque sidebar are expected (no
      ARGB visual).
- [ ] No drop shadow from the compositor is expected on Linux in Phase 1
      (GNOME does not shadow client-side decorated windows; drawing our own
      shadow margin is a Layer 2 chrome job).

**Drag, maximize, resize**

- [ ] Dragging the title bar moves the window smoothly.
- [ ] Double-click on the title bar maximizes / restores.
- [ ] Dragging to the top edge maximizes; to the left/right edge tiles to
      half (GNOME edge tiling).
- [ ] Super+Up / Super+Down work.
- [ ] Traffic lights: red closes, yellow minimizes, green toggles maximize.
- [ ] All 8 edges and corners show the right cursor and resize.
- [ ] No resize handles while maximized.

**Scaling**

- [ ] Settings > Displays > Scale 150% (Wayland; enable fractional
      scaling if needed): the window re-renders sharp at 1.5x and
      `--verbose` prints `dpi scale 1.50`. Hitboxes match the drawing.
- [ ] X11: `VEXEL_SCALE=1.5 $HW --verbose` (or `Xft.dpi: 144` in
      `xrdb`) renders at 1.5x with exact hitboxes.
- [ ] Mixed DPI on Linux needs Wayland with two monitors (VirtualBox:
      Settings > Display > Monitor count 2, then different scales per
      monitor). Moving the window between them switches the scale. X11 has
      one global scale, so mixed DPI does not apply there.

**Weak GPU fallbacks**

- [ ] `VEXEL_RENDER_BACKEND=vulkan $HW` either uses Vulkan
      (`renderer=vulkan (...)`) or, if the VM has no usable Vulkan driver,
      fails with a clear message. The default (no variable) must always
      work.
- [ ] If Wayland is not available, the app falls back to X11 without any
      configuration.

**Idle budget**

- [ ] `$HW --measure-idle 10` prints `PASS`.
- [ ] Untouched window: `top -p $(pgrep hello_window)` shows 0.0% CPU, and
      `grep Private_Dirty /proc/$(pgrep hello_window)/smaps_rollup` is
      under 20 MB (20480 kB). This is the same measure as Task Manager's
      Memory column on Windows. VmRSS also counts shared library code.
- [ ] `$HW --animate 5` runs smoothly (fps depends on the VM; note the
      number).

Note: the Vulkan renderer is opt-in on Linux. On lavapipe, which is the
Vulkan driver a VirtualBox VM gets, an empty Vulkan device already holds
17-21 MB of private memory, so it cannot meet the 20 MB budget. Run
`VEXEL_RENDER_BACKEND=vulkan $HW --measure-idle 10` and note the result.
It is reported, not gated.
