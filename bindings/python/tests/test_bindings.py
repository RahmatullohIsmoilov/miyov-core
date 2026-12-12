# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
"""Smoke test for the Phase 0 bindings. Usage: test_bindings.py <build/bindings/python>"""

import sys
import threading
import time

sys.path.insert(0, sys.argv[1])

import vexel  # noqa: E402
import vexel.core as vxc  # noqa: E402

assert vexel.api_version() == vxc.api_version()
assert vexel.__version__ == "0.0.1", vexel.__version__

# Library mode: caller-owned loop.
events = []
win = vxc.Window("py", 200, 100, chrome=vxc.CHROME_MACOS)
win.set_on_event(lambda ev: events.append(ev.type))
assert win.size == (200, 100)
assert vxc.poll_events()
assert events == [vxc.EVENT_RESIZE, vxc.EVENT_PAINT], events

# GIL is released while blocked: a Python thread can run and wake the loop.
ticks = []


def worker():
    for _ in range(5):
        ticks.append(1)
        time.sleep(0.005)
    win.invalidate((0.0, 0.0, 10.0, 10.0))


t = threading.Thread(target=worker)
t.start()
assert vxc.wait_events()  # blocks until worker invalidates
t.join()
assert len(ticks) == 5
assert events[-1] == vxc.EVENT_PAINT

win.request_close()
assert not vxc.poll_events()
assert win.is_closed

# Framework mode: App.run() with the GIL released, quit from a thread.
app = vexel.App("py-app", vexel.CHROME_WIN11)
win2 = vexel.Window("py2", 100, 100)
threading.Timer(0.05, lambda: app.quit(3)).start()
assert app.run() == 3
del win2

print("python bindings: all checks passed")
