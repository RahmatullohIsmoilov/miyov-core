# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""Hot reload: see a change as soon as you save the file.

Put the widgets in a function ``build(window)`` of a module of its own::

    # ui.py
    import miyov as mv

    def build(window):
        mv.Label("Hello")
        mv.Button("Click me")

    # main.py
    import miyov as mv
    import miyov.reload
    import ui

    app = mv.App("Demo")
    window = mv.Window("Demo", 640, 480)
    with window:
        ui.build(window)
    miyov.reload.hot_reload(window, ui)  # now edit ui.py and save it
    app.run()

Or without a main.py: ``python -m miyov.reload ui.py`` opens a window and
builds it, after calling ``ui.setup(app, window)`` if there is one.

Files are watched by the system, which costs nothing while they do not
change, and saves within 100 ms count as one. When a reload fails, the
traceback is printed and the app goes on: with the old widgets if the
module could not be imported, or with the error in the window if ``build``
failed.
"""

from __future__ import annotations

import importlib
import importlib.util
import os
import sys
import traceback
import types
from typing import Callable, Iterable, List, Optional, Sequence, Union

from . import core as _core
from ._app import App, Window
from ._widgets import Label

__all__ = ["HotReloader", "hot_reload", "main"]


class HotReloader:
    """Watches files and rebuilds a window from a module; made by
    ``hot_reload()``."""

    def __init__(self, window: Window, module: types.ModuleType, build: str, paths: Iterable[str],
                 on_reload: "Optional[Callable[[HotReloader], object]]") -> None:
        self.window = window
        self.module = module
        self.build_name = build
        self.on_reload = on_reload
        self.reloads = 0
        self.failures = 0
        self.last_error: Optional[str] = None
        self.paths: List[str] = []
        self._watches: List[int] = []
        for path in map(os.path.abspath, paths):
            if path not in self.paths:
                self.paths.append(path)
                self._watches.append(_core.file_watch_add(path, self._changed))

    @property
    def watching(self) -> bool:
        return bool(self._watches)

    def stop(self) -> None:
        """Stop watching."""
        for watch in self._watches:
            try:
                _core.file_watch_remove(watch)
            except (KeyError, ValueError, RuntimeError):
                pass  # the last window is gone, and the watches with it
        self._watches = []

    def _changed(self, path: str) -> None:
        if not self.window.is_open:
            self.stop()
        elif self._watches:
            self.reload()

    def reload(self) -> bool:
        """Import the module again and rebuild the window now; True if that
        worked."""
        try:
            self.module = importlib.reload(self.module)
        except Exception:  # keep the app alive and the old widgets shown
            self._failed(f"reloading {self.module.__name__}")
            return False
        build = getattr(self.module, self.build_name, None)
        if not callable(build):
            self.last_error = f"{self.module.__name__} has no {self.build_name}(window)"
            self.failures += 1
            print("miyov.reload: " + self.last_error, file=sys.stderr)
            return False
        focus = _focus_path(self.window)
        root = self.window.root
        root.clear()
        try:
            with self.window:
                build(self.window)
        except Exception:
            self._failed(f"{self.module.__name__}.{self.build_name}(window)")
            root.clear()
            Label(f"Reload failed:\n{self.last_error}", parent=root)
            return False
        _restore_focus(self.window, focus)
        self.window.update()
        self.reloads += 1
        self.last_error = None
        if self.on_reload is not None:
            self.on_reload(self)
        return True

    def _failed(self, what: str) -> None:
        self.failures += 1
        self.last_error = traceback.format_exc()
        print(f"miyov.reload: {what} failed:\n{self.last_error}", file=sys.stderr)


def _focus_path(window: Window) -> List[int]:
    """Child indexes from the root down to the focused widget."""
    path: List[int] = []
    widget = window.focus
    while widget is not None and widget.parent is not None:
        siblings = widget.parent.children
        path.append(siblings.index(widget) if widget in siblings else 0)
        widget = widget.parent
    return path[::-1]


def _restore_focus(window: Window, path: Sequence[int]) -> None:
    widget = window.root
    for index in path:
        children = widget.children
        if index >= len(children):
            return
        widget = children[index]  # type: ignore[assignment]
    if path:
        try:
            widget.focus()
        except (ValueError, RuntimeError):
            pass  # another widget now, which takes no focus


def hot_reload(window: Window, module: Union[types.ModuleType, str], *, build: str = "build",
               paths: Iterable[str] = (),
               on_reload: Optional[Callable[[HotReloader], object]] = None) -> HotReloader:
    """Rebuild ``window`` with ``module.build(window)`` whenever the module's
    file or one of ``paths`` changes."""
    if isinstance(module, str):
        module = importlib.import_module(module)
    files = list(paths)
    source = getattr(module, "__file__", None)
    if source:
        files.insert(0, source)
    if not files:
        raise ValueError("hot_reload: the module has no file; pass paths=")
    return HotReloader(window, module, build, files, on_reload)


def _import_path(path: str) -> types.ModuleType:
    path = os.path.abspath(path)
    name = os.path.splitext(os.path.basename(path))[0]
    folder = os.path.dirname(path)
    if folder not in sys.path:
        sys.path.insert(0, folder)
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise ImportError(f"cannot import {path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


def main(argv: Optional[Sequence[str]] = None) -> int:
    """python -m miyov.reload ui.py [title]: show ui.build(window) and
    rebuild it whenever the file is saved."""
    args = list(sys.argv[1:] if argv is None else argv)
    if not args or args[0] in ("-h", "--help"):
        print(main.__doc__)
        return 0 if args else 2
    module = _import_path(args[0])
    title = args[1] if len(args) > 1 else module.__name__
    app = App(title)
    window = Window(title, 800, 600)
    setup = getattr(module, "setup", None)
    if callable(setup):
        setup(app, window)
    with window:
        module.build(window)
    reloader = hot_reload(window, module)
    try:
        return app.run()
    finally:
        reloader.stop()


if __name__ == "__main__":
    sys.exit(main())
