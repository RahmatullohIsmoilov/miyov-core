# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""The Python programs in examples/ run, and do what they show, on the
headless backend.

Usage: python -I test_examples.py <folder with the miyov package>
"""

import contextlib
import importlib.util
import io
import os
import pathlib
import sys

sys.path.insert(0, sys.argv[1])
os.environ["MIYOV_WINDOW_BACKEND"] = "headless"
os.environ["MIYOV_RENDER_BACKEND"] = "software"

import miyov as mv  # noqa: E402

EXAMPLES = pathlib.Path(__file__).resolve().parents[3] / "examples"


def load(path):
    spec = importlib.util.spec_from_file_location(path.stem, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def run(module, *args):
    """main() with these arguments; what it printed."""
    sys.argv = [module.__file__, *args]
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        try:
            module.main()
        except SystemExit as done:
            assert not done.code, done.code
    return out.getvalue()


def test_profiler():
    profiler = load(EXAMPLES / "library_mode" / "realtime_profiler.py")
    assert 1 < profiler.memory_mb() < 2000
    printed = run(profiler, "--seconds", "1", "--busy", "2")
    assert "at 120 Hz: median" in printed, printed
    print("profiler:", printed.strip())


def texts(widget):
    """Every text on a page."""
    found = [widget.text] if getattr(widget, "text", "") else []
    for child in widget.children:
        found += texts(child)
    return found


def find(widget, label):
    """The control with this accessible label."""
    if widget.accessible_label == label and not isinstance(widget, mv.Label):
        return widget
    return next(filter(None, (find(child, label) for child in widget.children)), None)


def test_settings():
    settings = load(EXAMPLES / "framework_mode" / "macos_settings_clone.py")
    run(settings, "--page", "Wi-Fi", "--seconds", "0.3")

    app = mv.App("Settings test", chrome=mv.Chrome.MACOS)
    app.set_animations(mv.Animations.OFF)
    ui = settings.Settings(app, "Wi-Fi")
    for name, _, _ in settings.PAGES:
        ui.sidebar.selected = ui.found.index(name)
        ui.select(ui.sidebar.selected)
        ui.window.update()
        assert ui.title.value == name
        assert [page for page, view in ui.pages.items() if view.visible] == [name]
        assert ui.pages[name].opacity == 1.0

    # The search looks at names and keywords, and keeps the open page.
    ui.search("dark")
    assert ui.found == ["Appearance"]
    ui.search("")
    assert len(ui.found) == len(settings.PAGES) and ui.title.value == "Battery"
    ui.search("no such thing")
    assert ui.found == []
    ui.search("")

    # Appearance changes the app.
    page = ui.pages["Appearance"]
    find(page, "Appearance").on_change(1)
    assert app.dark
    find(page, "Accent color").on_change(3)
    assert abs(app.accent_color[0] - 1.0) < 0.01

    # Joining another network moves the "Connected" there.
    page = ui.pages["Wi-Fi"]
    office = find(page, "Connect to Office")
    assert office.visible and not find(page, "Connect to Home").visible
    office.on_click()
    assert not office.visible and find(page, "Connect to Home").visible
    assert "Known networks" in texts(page)
    app.destroy()


test_profiler()
test_settings()
print("python examples: all checks passed")
