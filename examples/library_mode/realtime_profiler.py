# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""A profiler that draws itself 120 times a second (Library Mode).

The program owns the loop: ``for frame in mvc.frames(120)``. It shows

* how evenly its frames appear, against the time a frame has at that rate,
* what the last frame spent its time on,
* the processor time and memory of this process, sampled by a second thread.

Press W to start or stop threads that compute in Python all the time: the
frames should stay even. Space pauses the graphs, Escape quits.

    pip install miyov-ui
    python realtime_profiler.py [--fps 120 | --fps screen] [--busy 2]

It needs nothing but miyov-ui and Python's standard library.
"""

import argparse
import contextlib
import ctypes
import os
import sys
import threading
import time
from collections import deque

import miyov.core as mvc

BACKGROUND = "#16181d"
PANEL = "#1f232b"
GRID = "#39404d"
LINE = "#7d8798"
TEXT = "#e8eaed"
MUTED = "#9aa3b2"
GOOD = "#4cc38a"
LATE = "#ff6b5e"
BLUE = "#5aa9ff"
SCOPE_COLORS = {"numbers": "#c58af9", "graphs": BLUE, "text": "#ffb454", "render": GOOD}

GAP = 12
HEADER = 64


# ---- what is measured ---------------------------------------------------------------------------

def memory_mb():
    """The private memory of this process in MB."""
    if sys.platform == "win32":
        class Counters(ctypes.Structure):
            _fields_ = [("cb", ctypes.c_uint32), ("faults", ctypes.c_uint32)] + [
                (name, ctypes.c_size_t) for name in
                ("peak_working_set", "working_set", "peak_paged_pool", "paged_pool", "peak_nonpaged_pool",
                 "nonpaged_pool", "pagefile", "peak_pagefile", "private")]

        kernel32 = ctypes.WinDLL("kernel32")
        kernel32.GetCurrentProcess.restype = ctypes.c_void_p
        query = kernel32.K32GetProcessMemoryInfo
        query.argtypes = [ctypes.c_void_p, ctypes.POINTER(Counters), ctypes.c_uint32]
        counters = Counters(cb=ctypes.sizeof(Counters))
        query(kernel32.GetCurrentProcess(), ctypes.byref(counters), counters.cb)
        return counters.private / 1e6
    with open("/proc/self/statm", encoding="ascii") as statm:
        _, resident, shared = statm.read().split()[:3]
    return (int(resident) - int(shared)) * os.sysconf("SC_PAGE_SIZE") / 1e6


class Sampler:
    """Reads processor time and memory ten times a second, on its own thread."""

    INTERVAL = 0.1

    def __init__(self):
        self.cpu = deque(maxlen=300)  # percent of one processor core
        self.memory = deque(maxlen=300)
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, name="sampler")
        self._thread.start()

    def _run(self):
        wall, used = time.perf_counter(), time.process_time()
        while not self._stop.wait(self.INTERVAL):
            now, now_used = time.perf_counter(), time.process_time()
            self.cpu.append((now_used - used) / (now - wall) * 100)
            self.memory.append(memory_mb())
            wall, used = now, now_used

    def close(self):
        self._stop.set()
        self._thread.join()


class BusyThreads:
    """Threads that compute in Python and never sleep."""

    def __init__(self):
        self._threads = []
        self._stop = threading.Event()

    def __len__(self):
        return len(self._threads)

    def start(self, count):
        self._stop = threading.Event()
        self._threads = [threading.Thread(target=self._run, args=(self._stop,)) for _ in range(count)]
        for thread in self._threads:
            thread.start()

    def stop(self):
        self._stop.set()
        for thread in self._threads:
            thread.join()
        self._threads = []

    @staticmethod
    def _run(stop):
        x = 0
        while not stop.is_set():
            for _ in range(1000):
                x = (x * 31 + 7) % 1000003


class Scopes:
    """How long the named parts of a frame take, smoothed over some frames."""

    def __init__(self):
        self.ms = dict.fromkeys(SCOPE_COLORS, 0.0)

    @contextlib.contextmanager
    def __call__(self, name):
        start = time.perf_counter()
        yield
        self.add(name, (time.perf_counter() - start) * 1000)

    def add(self, name, ms):
        self.ms[name] += (ms - self.ms[name]) * 0.1


# ---- the window ---------------------------------------------------------------------------------

class Profiler:
    def __init__(self, fps, busy):
        self.window = mvc.Window("Realtime profiler", 900, 600)
        self.canvas = mvc.Canvas(self.window)
        self.window.on_event(self.on_event)
        self.width, self.height = 900, 600
        self.fps = fps or self.window.refresh_rate
        self.budget = 1000 / self.fps
        self.big = mvc.Font(size=26, weight=mvc.FontWeight.SEMIBOLD)
        self.font = mvc.Font(size=13)
        self.gaps = deque(maxlen=max(60, round(self.fps * 4)))  # ms from one shown frame to the next
        self.summary = (0.0, 0.0, 0)
        self.scopes = Scopes()
        self.sampler = Sampler()
        self.busy = BusyThreads()
        self.busy_count = max(1, busy)
        if busy:
            self.busy.start(busy)
        self.paused = False
        self.shown = 0.0  # when the last frame appeared

    def close(self):
        self.busy.stop()
        self.sampler.close()

    def on_event(self, event):
        if event.type == mvc.EventType.RESIZE:
            self.width, self.height = event.width, event.height
        elif event.type == mvc.EventType.KEY and event.pressed and not event.repeat:
            if event.key == mvc.Key.ESCAPE:
                self.window.close()
            elif event.key == mvc.Key.SPACE:
                self.paused = not self.paused
            elif event.key == mvc.Key.W:
                if len(self.busy):
                    self.busy.stop()
                else:
                    self.busy.start(self.busy_count)

    def draw(self, frame):
        canvas, scope = self.canvas, self.scopes
        with canvas:
            with scope("numbers"):
                if frame.index % 30 == 0 and self.gaps and not self.paused:
                    ordered = sorted(self.gaps)
                    late = sum(gap > self.budget * 1.5 for gap in ordered)
                    self.summary = (ordered[len(ordered) // 2], ordered[len(ordered) * 99 // 100], late)
            canvas.clear(BACKGROUND)
            inner = self.width - 2 * GAP
            space = self.height - HEADER - 4 * GAP
            with scope("graphs"):
                y = HEADER
                frames = (GAP, y, inner, space * 0.45)
                self.graph(frames, self.gaps, self.gaps.maxlen, self.budget * 2.5, self.budget, self.budget * 1.5)
                y += frames[3] + GAP
                parts = (GAP, y, inner, space * 0.2)
                self.timeline(parts)
                y += parts[3] + GAP
                half = (inner - GAP) / 2
                cpu = (GAP, y, half, space * 0.35)
                memory = (GAP * 2 + half, y, half, space * 0.35)
                cpu_values, memory_values = list(self.sampler.cpu), list(self.sampler.memory)
                self.graph(cpu, cpu_values, self.sampler.cpu.maxlen, max(110.0, max(cpu_values, default=0.0) * 1.2), 100.0)
                self.graph(memory, memory_values, self.sampler.memory.maxlen,
                           max(memory_values, default=1.0) * 1.3)
            with scope("text"):
                median, slowest, late = self.summary
                canvas.draw_text(f"{1000 / median if median else 0:.0f} frames a second", GAP, 14, self.big, TEXT)
                busy = f"{len(self.busy)} busy Python threads" if len(self.busy) else "no busy threads"
                state = "paused" if self.paused else busy
                canvas.draw_text(f"{state}   (W: threads, Space: pause, Esc: quit)", self.width / 2, 24, self.font,
                                 MUTED, max_width=self.width / 2 - GAP, align=mvc.TextAlign.END)
                self.label(frames, f"Time between frames: median {median:.2f} ms, 99% under {slowest:.2f} ms, "
                                   f"{late} of {len(self.gaps)} late")
                self.label(parts, "One frame:  " + "   ".join(f"{name} {ms:.2f} ms" for name, ms in scope.ms.items()))
                self.label(cpu, f"Processor: {cpu_values[-1] if cpu_values else 0:.0f}% of one core")
                self.label(memory, f"Private memory: {memory_values[-1] if memory_values else 0:.1f} MB")
        # Leaving the canvas rendered the frame and showed it when it was due.
        scope.add("render", canvas.render_time * 1000)
        if self.shown and not self.paused:
            self.gaps.append((canvas.last_present - self.shown) * 1000)
        self.shown = canvas.last_present

    def label(self, box, text):
        self.canvas.draw_text(text, box[0] + 10, box[1] + 7, self.font, TEXT, max_width=box[2] - 20)

    def graph(self, box, values, capacity, top, line=None, late=float("inf")):
        """Bars, the newest at the right; those over ``late`` are red."""
        x, y, width, height = box
        canvas = self.canvas
        canvas.fill_rect(x, y, width, height, PANEL, radius=8)
        floor, tall = y + height - 6, max(1.0, height - 40)
        step = (width - 20) / capacity
        left = x + 10 + step * (capacity - len(values))
        for i, value in enumerate(values):
            bar = min(1.0, value / top) * tall
            canvas.fill_rect(left + i * step, floor - bar, max(1.0, step), bar, LATE if value > late else BLUE)
        if line is not None:
            canvas.fill_rect(x + 10, floor - line / top * tall, width - 20, 1, LINE)

    def timeline(self, box):
        """The parts of a frame one after the other, on the time it has."""
        x, y, width, height = box
        canvas = self.canvas
        canvas.fill_rect(x, y, width, height, PANEL, radius=8)
        scale, at = (width - 20) / self.budget, x + 10
        canvas.fill_rect(at, y + 32, width - 20, max(1.0, height - 42), GRID, radius=4)
        for name, ms in self.scopes.ms.items():
            part = min(ms * scale, x + width - 10 - at)
            if part > 0:
                canvas.fill_rect(at, y + 32, part, max(1.0, height - 42), SCOPE_COLORS[name])
                at += part


def main():
    parser = argparse.ArgumentParser(description="A profiler that draws itself 120 times a second.")
    parser.add_argument("--fps", default="120", help="frames a second, or 'screen' for the screen's own rate")
    parser.add_argument("--busy", type=int, default=0, help="start with this many busy Python threads")
    parser.add_argument("--seconds", type=float, default=0.0, help="quit after this long and print a summary")
    args = parser.parse_args()

    profiler = Profiler(None if args.fps == "screen" else float(args.fps), args.busy)
    try:
        for frame in mvc.frames(profiler.fps):
            profiler.draw(frame)
            if args.seconds and frame.time >= args.seconds:
                break
    finally:
        profiler.close()
    if args.seconds:
        gaps = sorted(profiler.gaps)
        late = sum(gap > profiler.budget * 1.5 for gap in gaps)
        print(f"last {len(gaps)} frames at {profiler.fps:.0f} Hz: median {gaps[len(gaps) // 2]:.2f} ms, "
              f"99% under {gaps[len(gaps) * 99 // 100]:.2f} ms, {late} late")


if __name__ == "__main__":
    main()
