# Performance budgets: in place and planned

Status: **Phase 1 budgets and the Phase 2 frame-time budget are enforced by
tests. Everything under "Planned" is not implemented yet**; it records what
each later phase must add, so the budgets are not forgotten when the code
they measure arrives.

## In place (Phase 1)

| Budget | Limit | Enforced by |
|---|---|---|
| Stripped minimal window binary | < 5 MB | ctest `binary_size.hello_window` |
| Idle memory | < 20 MB private working set (Task Manager's Memory column; Private_Dirty on Linux) | ctest `budget.idle.*`, `budget.idle_after_use.*` |
| Idle CPU | ~0% (< 0.5% over the measurement) | same |
| Idle wakeups | at most 1 per second, counted in every thread of the process (window thread, GPU restart thread, driver and compositor threads, timers) | same; `hello_window --measure-idle` lists the threads that woke |
| Idle repaints | 0 frames painted while idle | native tests |

Wakeups are budgeted separately from CPU time because a process that wakes
often keeps the CPU out of its deep sleep states, which costs battery even
when each wakeup does almost nothing.

## In place (Phase 2): frame time for long text

| Budget | Limit | Enforced by |
|---|---|---|
| Frame time while scrolling and editing a long multi-script document | every frame <= 16.7 ms (60 Hz) after the first | ctest `bench_long_document` (scale 1) and `bench_long_document.scale2` |
| First frame of that document (cold glyph atlas, system font fallback) | <= 100 ms (part of the startup budget below) | same |
| Idle wakeups with the accessibility adapter attached and a screen reader bus active | at most 1 per second, all threads | `native.a11y.atspi.x11.*` |

What a frame is: input handling, shaping of changed or newly visible
paragraphs (miyov-text, HarfBuzz), layout (miyov-layout: a scroll view with
one measured node per paragraph, 2,000 paragraphs), and painting the whole
1280x800 window on the **software renderer** (no damage culling, the worst
case), including selection rects, caret and glyph upload, until
`mv_canvas_end_frame` returns. The document is about 450 KB of UTF-8 in nine
scripts with bidi paragraphs. Phases: first frame, slow scroll, page jumps,
a fast fling back up, then 600 frames of typing, deleting, selecting and
moving the caret in a mixed-script paragraph.

The run is repeated three times with identical input, and each frame's time
is its fastest of the three: shared CI machines preempt processes at random,
and a frame that is really slow is slow in every run. The raw worst frame is
printed too. The gate applies to optimized builds without sanitizers; debug
and sanitizer builds run a script one fifth as long, once, and report the
numbers only (`MIYOV_BENCH_FULL=1` runs the full script there). CI puts p50, p95 and the worst
frame for Linux GCC, Linux Clang and Windows MSVC in the job summary.

Measured on the development machine (4 cores, Linux, GCC, Release): worst
frame 7.4 ms at scale 1 and 9.4 ms at scale 2; p95 under 5 ms.

Not measured yet: GPU renderers (CI has no GPU; Direct2D runs on WARP there),
and frame time with a real window and compositor (present and vsync).

## Planned: Phase 3 (widgets) and later

- **Frame time under load, GPU:** the same 16.7 ms for a widget tree with
  many widgets and long text on Direct2D and Vulkan, measured on hardware.
- **Input latency:** time from an input event (key press, click, pointer move)
  to the frame that shows its result on screen.
- **Startup time:** process start to the first painted window, cold and
  warm, under 100 ms.
- **Memory under load:** private working set with large content, for example
  a 10,000-row virtualized list with text, under 30 MB, and that it comes
  back down when the content goes away. The idle budget above must still
  hold afterwards.

## Comparison benchmark (Phase 7)

In `benchmarks/compare`, whose README says what is measured and how.

The same small window (sidebar, title bar, a list of rows) built with:

- plain Win32 + Direct2D (the baseline),
- MiyovUI,
- Dear ImGui,
- Qt,
- Tauri,
- Electron.

Measured for each, on the same machine and in the same way as the budgets
above:

- idle memory (private working set),
- idle CPU and idle wakeups per second,
- binary size (stripped, plus runtime files that must ship with it),
- startup time to the first painted window.

**Goal:** stay within a few MB of plain Win32 + Direct2D on every measure, and
clearly beat Dear ImGui, Qt, Tauri and Electron. The benchmark's sources,
scripts and results table go in the repository so anyone can rerun them.
