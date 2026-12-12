# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
"""VexelUI, Library mode (Layer 1): the caller owns the loop.

    import vexel.core as vxc
    win = vxc.Window("demo", 640, 400, chrome=vxc.CHROME_WIN11)
    while vxc.wait_events():   # GIL released while blocked
        ...
"""

from ._vexel import (  # noqa: F401
    CHROME_LINUX,
    CHROME_MACOS,
    CHROME_NATIVE,
    CHROME_NONE,
    CHROME_WIN11,
    EVENT_CLOSE_REQUESTED,
    EVENT_PAINT,
    EVENT_RESIZE,
    Event,
    Window,
    api_version,
    api_version_string,
    poll_events,
    wait_events,
    wake_event_loop,
)
