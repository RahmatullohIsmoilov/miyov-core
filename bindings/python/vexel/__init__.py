# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
"""VexelUI, Framework mode (Layer 2).

A retained widget tree, keyboard and screen-reader support, and the
``App.run()`` loop, on the public C11 API::

    import vexel

    app = vexel.App("Notes")
    win = vexel.Window(app, "Notes", 640, 480)
    bar = win.root.add(vexel.Kind.MENU_BAR)
    file_menu = bar.add_menu("&File")
    file_menu.add_menu_item("&Quit", vexel.Key.Q, vexel.Mod.CTRL)
    file_menu.on_activate(lambda menu: app.quit())
    win.root.add(vexel.Kind.TEXT_AREA)
    app.run()

Layout, painting and waiting for events run with the GIL released;
callbacks run on the UI thread with the GIL held. For Library mode (a
caller-owned loop), ``import vexel.core``.
"""

from ._vexel import (  # noqa: F401
    Action,
    App,
    Chrome,
    ImageFit,
    Key,
    Kind,
    MenuItem,
    Mod,
    Role,
    Signal,
    State,
    Widget,
    Window,
    api_version,
    api_version_string,
)
from . import core  # noqa: F401

__version__ = api_version_string()
__all__ = [
    "Action",
    "App",
    "Chrome",
    "ImageFit",
    "Key",
    "Kind",
    "MenuItem",
    "Mod",
    "Role",
    "Signal",
    "State",
    "Widget",
    "Window",
    "api_version",
    "api_version_string",
    "core",
]
