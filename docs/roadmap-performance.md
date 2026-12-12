# Performance budgets: in place and planned

Status: **Phase 1 budgets are enforced by tests. Everything under "Planned"
is not implemented yet**; it records what each later phase must add, so the
budgets are not forgotten when the code they measure arrives.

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

## Planned: Phases 2 and 3 (text, layout, widgets)

These matter once there is real content to lay out and draw. Each becomes a
ctest budget test, run in CI on Windows and Linux, in the phase that adds the
code it measures.

- **Frame time under load:** under 16.7 ms per frame (60 Hz) for a window with
  many widgets and long, wrapped, mixed-script text, measured for layout and
  drawing separately, on the CPU renderer and on the GPU.
- **Input latency:** time from an input event (key press, click, pointer move)
  to the frame that shows its result on screen.
- **Startup time:** process start to the first painted window, cold and warm.
- **Memory under load:** private working set with large content, for example a
  10,000-row virtualized list with text, and that it comes back down when the
  content goes away. The idle budget above must still hold afterwards.

## Planned: Phase 4 (comparison benchmark)

The same small window (sidebar, title bar, a list of rows) built with:

- plain Win32 + Direct2D (the baseline),
- VexelUI,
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
