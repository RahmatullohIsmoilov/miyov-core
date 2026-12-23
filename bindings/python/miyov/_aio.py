# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""asyncio on the UI thread, without polling.

An asyncio event loop spends its idle time inside its selector. UiSelector
waits for window events there instead, while a helper thread sleeps in the
real selector and wakes the UI thread when a socket or another thread needs
the asyncio loop. An idle program therefore makes no wakeups.
"""

from __future__ import annotations

import asyncio
import contextlib
import math
import selectors
import socket
import sys
import threading
from typing import Any, Callable, Coroutine, Dict, Iterator, List, Mapping, Optional, Tuple, TypeVar

_T = TypeVar("_T")

# How long a thread that computes in Python may keep the GIL while another
# waits for it (sys.setswitchinterval). Python's default of 5 ms is most of
# a frame at 120 Hz. Several busy threads also hand it to each other, and the
# UI thread may miss a few turns: the shorter a turn, the sooner it gets one.
SWITCH_INTERVAL = 0.000005


@contextlib.contextmanager
def smooth_threads() -> Iterator[None]:
    """While active, busy Python threads hand the GIL over within
    microseconds, so that they cannot hold up the UI."""
    before = sys.getswitchinterval()
    if before <= SWITCH_INTERVAL:
        yield
        return
    sys.setswitchinterval(SWITCH_INTERVAL)
    try:
        yield
    finally:
        sys.setswitchinterval(before)


class UiSelector(selectors.BaseSelector):
    """A selector that waits in the UI's event loop.

    ``pump(timeout_ms)`` dispatches UI events, waiting at most that long
    (None: as long as it takes); ``wake()`` ends a wait from any thread.
    """

    def __init__(self, pump: Callable[[Optional[int]], None], wake: Callable[[], None]) -> None:
        self._real = selectors.DefaultSelector()
        self._pump = pump
        self._wake = wake
        self._cond = threading.Condition()
        self._thread: Optional[threading.Thread] = None
        self._watching = False  # the helper is in, or on its way into, the real selector
        self._fired = False  # it came back because something is ready
        self._closing = False
        # Written to get the helper out of the real selector.
        self._out, self._in = socket.socketpair()
        self._out.setblocking(False)
        self._in.setblocking(False)
        self._real.register(self._out, selectors.EVENT_READ)

    # ---- the helper thread ----
    def _watch(self) -> None:
        while True:
            with self._cond:
                self._cond.wait_for(lambda: self._watching or self._closing)
                if self._closing:
                    return
            try:
                self._real.select(None)
            except (OSError, ValueError):
                pass  # a file was closed under it: let the asyncio loop find out
            with self._cond:
                self._watching = False
                self._fired = True
                self._cond.notify_all()
            self._wake()

    def _start(self) -> None:
        with self._cond:
            if self._watching or self._fired:
                return
            self._watching = True
            if self._thread is None:
                self._thread = threading.Thread(target=self._watch, name="miyov-asyncio", daemon=True)
                self._thread.start()
            else:
                self._cond.notify_all()

    def _stop(self) -> None:
        """Get the helper out of the real selector, to change or read it."""
        with self._cond:
            if self._watching:
                self._in.send(b"x")
                self._cond.wait_for(lambda: not self._watching)
            self._fired = False
        try:
            while self._out.recv(64):
                pass
        except BlockingIOError:
            pass

    # ---- selectors.BaseSelector ----
    def register(self, fileobj: Any, events: int, data: Any = None) -> selectors.SelectorKey:
        self._stop()
        return self._real.register(fileobj, events, data)

    def unregister(self, fileobj: Any) -> selectors.SelectorKey:
        self._stop()
        return self._real.unregister(fileobj)

    def modify(self, fileobj: Any, events: int, data: Any = None) -> selectors.SelectorKey:
        self._stop()
        return self._real.modify(fileobj, events, data)

    def select(self, timeout: Optional[float] = None) -> List[Tuple[selectors.SelectorKey, int]]:
        ready = self._ready()
        if ready or (timeout is not None and timeout <= 0):
            self._pump(0)
            return ready
        self._start()
        self._pump(None if timeout is None else math.ceil(timeout * 1000))
        return self._ready()

    def _ready(self) -> List[Tuple[selectors.SelectorKey, int]]:
        with self._cond:
            if self._watching:
                return []  # nothing yet: the helper is still waiting
        self._stop()
        return [(key, mask) for key, mask in self._real.select(0) if key.fileobj is not self._out]

    def close(self) -> None:
        self._stop()
        with self._cond:
            self._closing = True
            self._cond.notify_all()
        if self._thread is not None:
            self._thread.join()
        self._real.close()
        self._out.close()
        self._in.close()

    def get_map(self) -> Mapping[Any, selectors.SelectorKey]:
        return self._real.get_map()


def run(main: Callable[[asyncio.AbstractEventLoop], Coroutine[Any, Any, _T]],
        pump: Callable[[Optional[int]], None], wake: Callable[[], None]) -> _T:
    """asyncio.run() on a loop that also runs the UI."""
    try:
        asyncio.get_running_loop()
    except RuntimeError:
        pass
    else:
        raise RuntimeError("an asyncio loop is already running in this thread")
    loop = asyncio.SelectorEventLoop(UiSelector(pump, wake))
    failure: "asyncio.Future[None]" = loop.create_future()
    _failures[loop] = failure

    async def until_done() -> _T:
        task = loop.create_task(main(loop))
        both: "set[asyncio.Future[Any]]" = {task, failure}
        await asyncio.wait(both, return_when=asyncio.FIRST_COMPLETED)
        if failure.done():
            failure.result()  # raises what an async UI callback raised
        return await task

    try:
        asyncio.set_event_loop(loop)
        with smooth_threads():
            return loop.run_until_complete(until_done())
    finally:
        try:
            tasks = asyncio.all_tasks(loop)
            for task in tasks:
                task.cancel()
            if tasks:
                loop.run_until_complete(asyncio.gather(*tasks, return_exceptions=True))
            loop.run_until_complete(loop.shutdown_asyncgens())
            loop.run_until_complete(loop.shutdown_default_executor())
        finally:
            _failures.pop(loop, None)
            asyncio.set_event_loop(None)
            loop.close()


def call(fn: Callable[..., object], *args: object) -> None:
    """Call a UI callback; an ``async def`` one becomes a task of the
    running asyncio loop."""
    result = fn(*args)
    if asyncio.iscoroutine(result):
        try:
            loop = asyncio.get_running_loop()
        except RuntimeError:
            result.close()
            raise RuntimeError(f"{getattr(fn, '__qualname__', fn)!s} is an async function: run the app with "
                               "App.run_async() or miyov.core.run()") from None
        task = loop.create_task(result)
        _tasks.add(task)
        task.add_done_callback(_finished)


_failures: "Dict[asyncio.AbstractEventLoop, asyncio.Future[None]]" = {}
_tasks: "set[asyncio.Task[Any]]" = set()  # asyncio itself keeps only weak references


def _finished(task: "asyncio.Task[Any]") -> None:
    _tasks.discard(task)
    if task.cancelled():
        return
    error = task.exception()
    failure = _failures.get(task.get_loop())
    if error is not None and failure is not None and not failure.done():
        failure.set_exception(error)  # ends run(), as an error in a plain callback does
