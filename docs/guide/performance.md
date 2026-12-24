# Memory, CPU and frame rate

An idle window uses no CPU, does not wake the processor up, and stays under 20 MB
of private memory. CI checks this for every change; the limits are in
[Performance budgets](../roadmap-performance.md).

What keeps your app that way:

- **Do not poll.** Change a signal when something happens, instead of asking with
  a timer. `mvc.file_watch_add()` tells you when a file changes.
- **Give long lists a model or a function**, not one widget per row.
- **Draw in Library mode only when something changed:** `mvc.wait_events()`
  sleeps, `mvc.frames()` does not. Stop drawing in a window that is minimized.
- **Stop animations that nobody sees.** One that repeats for ever keeps the
  processor awake.

On Windows, a graphics driver takes about 20 MB in every program that uses the
graphics chip. A window therefore starts without it, and uses it for smooth
animations longer than 0.3 seconds, heavy drawing and very large windows. It gives the
memory back after 10 seconds without a change, or when the window is minimized
or in the background. `MIYOV_GPU_START=1` starts with the graphics chip.

## Frame rate

Animations in Framework mode follow the screen: 60, 120, 144 frames a second. In
Library mode, `mvc.frames(window.refresh_rate)` does. `frame.time` is the time that
the frame will be shown, so compute positions from it and not from a count of
frames.

`window.frame_stats` tells how long layout and drawing took. The environment
variable `MIYOV_REFRESH_RATE=120` runs animations at another rate than the
system reports.
