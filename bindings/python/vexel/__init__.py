# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
"""VexelUI, Framework mode (Layer 2).

    import vexel as vx
    app = vx.App("demo", chrome=vx.CHROME_MACOS)
    app.run()        # GIL released while the loop blocks

For Library mode with a caller-owned loop, use ``import vexel.core``.
"""

from ._vexel import (  # noqa: F401
    CHROME_LINUX,
    CHROME_MACOS,
    CHROME_NATIVE,
    CHROME_NONE,
    CHROME_WIN11,
    App,
    Window,
    api_version,
    api_version_string,
)
from . import core  # noqa: F401

__version__ = api_version_string()
__all__ = [
    "App",
    "Window",
    "core",
    "api_version",
    "api_version_string",
    "CHROME_NATIVE",
    "CHROME_NONE",
    "CHROME_MACOS",
    "CHROME_WIN11",
    "CHROME_LINUX",
]
