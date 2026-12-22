# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""Hot reload for MiyovUI apps written in Python.

Put the UI in a function of its own module, ``build(root)``, and let
:func:`hot_reload` rebuild it whenever you save the file::

    # ui.py
    import miyov

    def build(root):
        root.add(miyov.Kind.LABEL, "Hello")
        root.add(miyov.Kind.BUTTON, "Click me")

    # main.py
    import miyov, miyov.reload, ui

    app = miyov.App("Demo")
    win = miyov.Window(app, "Demo", 640, 480)
    ui.build(win.root)
    miyov.reload.hot_reload(app, win, ui)   # edit ui.py and save
    app.run()

Or without a main.py: ``python -m miyov.reload ui.py`` opens a window and
calls ``ui.build(root)`` (and ``ui.setup(app, window)`` first, if the
module has one).

Files are watched with ``miyov.core.file_watch_add`` (inotify on Linux,
ReadDirectoryChangesW on Windows: one helper thread asleep in the kernel,
so watching costs no wakeups while nothing changes). Saves are coalesced
over 100 ms. A reload that fails (a syntax error, an exception in
``build``) prints the traceback and keeps the app running: the previous
UI stays if the module did not import, or an error label shows what went
wrong if ``build`` failed half way.
"""

from __future__ import annotations

import importlib
import importlib.util
import os
import sys
import traceback
import types
from typing import Callable, Iterable, Optional, Union

from . import core as _core
from ._miyov import App, Kind, Widget, Window

__all__ = ["HotReloader", "hot_reload", "main"]


class HotReloader:
    """Watches files and rebuilds a window's UI from a module. Made by hot_reload()."""

    def __init__(self, app: App, window: Window, module: types.ModuleType, build: str,
                 paths: Iterable[str], on_reload: Optional[Callable[["HotReloader"], None]]):
        self.app = app
        self.window = window
        self.module = module
        self.build_name = build
        self.on_reload = on_reload
        self.reloads = 0
        self.failures = 0
        self.last_error: Optional[str] = None
        self._watches = []
        self._paths = []
        for p in paths:
            p = os.path.abspath(p)
            if p in self._paths:
                continue
            self._paths.append(p)
            self._watches.append(_core.file_watch_add(p, self._changed))

    @property
    def paths(self):
        """The files and folders watched."""
        return list(self._paths)

    @property
    def watching(self) -> bool:
        return bool(self._watches)

    def stop(self) -> None:
        """Stop watching (also when the App goes away)."""
        for w in self._watches:
            try:
                _core.file_watch_remove(w)
            except (KeyError, RuntimeError):
                pass
        self._watches = []

    def _changed(self, path: str) -> None:
        if not self._watches:
            return
        if not self.app.windows or not self.window.is_open:
            self.stop()
            return
        self.reload()

    def reload(self) -> bool:
        """Re-import the module and rebuild the UI now; True if it worked."""
        try:
            self.module = importlib.reload(self.module)
        except Exception:  # noqa: BLE001 - keep the app alive and the old UI shown
            self._failed("reloading " + getattr(self.module, "__name__", "?"))
            return False
        build = getattr(self.module, self.build_name, None)
        if not callable(build):
            self.last_error = f"{self.module.__name__} has no {self.build_name}(root)"
            self.failures += 1
            print("miyov.reload: " + self.last_error, file=sys.stderr)
            return False
        root = self.window.root
        focus_path = _focus_path(self.window)
        for child in root.children:
            child.destroy()
        try:
            build(root)
        except Exception:  # noqa: BLE001
            self._failed(f"{self.module.__name__}.{self.build_name}(root)")
            for child in root.children:
                child.destroy()
            root.add(Kind.LABEL, "Reload failed:\n" + (self.last_error or ""))
            return False
        _restore_focus(root, focus_path)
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


def _focus_path(window: Window):
    """Child indexes from the root down to the focused widget, or None."""
    f = window.focus
    path = []
    while f is not None and f.parent is not None:
        siblings = f.parent.children
        path.append(siblings.index(f) if f in siblings else 0)
        f = f.parent
    return list(reversed(path)) if path else None


def _restore_focus(root: Widget, path) -> None:
    if not path:
        return
    w = root
    for i in path:
        kids = w.children
        if i >= len(kids):
            return
        w = kids[i]
    try:
        w.focus()
    except (ValueError, RuntimeError):
        pass  # not focusable any more


def hot_reload(app: App, window: Window, module: Union[types.ModuleType, str], build: str = "build",
               paths: Optional[Iterable[str]] = None,
               on_reload: Optional[Callable[[HotReloader], None]] = None) -> HotReloader:
    """Rebuild ``window.root`` with ``module.build(root)`` whenever the module's
    file (or any of ``paths``) changes. Returns the HotReloader (keep it to
    stop watching or to read ``reloads`` / ``last_error``)."""
    if isinstance(module, str):
        module = importlib.import_module(module)
    files = list(paths) if paths is not None else []
    src = getattr(module, "__file__", None)
    if src:
        files.insert(0, src)
    if not files:
        raise ValueError("hot_reload: the module has no file; pass paths=")
    return HotReloader(app, window, module, build, files, on_reload)


def _import_path(path: str) -> types.ModuleType:
    path = os.path.abspath(path)
    name = os.path.splitext(os.path.basename(path))[0]
    folder = os.path.dirname(path)
    if folder not in sys.path:
        sys.path.insert(0, folder)
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise ImportError(f"cannot import {path}")
    mod = importlib.util.module_from_spec(spec)
    sys.modules[name] = mod
    spec.loader.exec_module(mod)
    return mod


def main(argv=None) -> int:
    """``python -m miyov.reload app.py [title]``: run app.build(root) with hot reload."""
    argv = list(sys.argv[1:] if argv is None else argv)
    if not argv or argv[0] in ("-h", "--help"):
        print(main.__doc__)
        return 0 if argv else 2
    module = _import_path(argv[0])
    title = argv[1] if len(argv) > 1 else module.__name__
    app = App(title)
    window = Window(app, title, 800, 600)
    setup = getattr(module, "setup", None)
    if callable(setup):
        setup(app, window)
    module.build(window.root)
    reloader = hot_reload(app, window, module)
    try:
        return app.run()
    finally:
        reloader.stop()


if __name__ == "__main__":
    sys.exit(main())
