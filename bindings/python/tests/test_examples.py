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
import miyov.core as mvc  # noqa: E402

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


def descendants(widget):
    for child in widget.children:
        yield child
        yield from descendants(child)


def test_gallery():
    gallery = load(EXAMPLES / "framework_mode" / "gallery.py")
    run(gallery, "--page", "Lists", "--style", "macos", "--seconds", "0.3")

    app = mv.App("Gallery test")
    app.set_animations(mv.Animations.OFF)
    ui = gallery.Gallery(app)
    everything = list(descendants(ui.window.root))

    # It says "every widget": so every class of the package has to be in it.
    kinds = {name for name in mv.__all__ if isinstance(getattr(mv, name), type)
             and issubclass(getattr(mv, name), mv.Widget)} - {"Widget", "Container"}
    missing = kinds - {type(widget).__name__ for widget in everything}
    assert not missing, missing

    # Every page draws.
    for index in range(len(ui.pages())):
        ui.tabs.current = index
        ui.window.reset_frame_stats()
        ui.window.update()
        assert ui.window.frame_stats.last_widgets_painted > 5, index

    # Every button does something without an error, first on, then off.
    app.message_box = lambda message, callback=None, **options: callback(mv.MessageButton.YES)
    app.file_dialog = lambda callback, **options: callback(mv.DialogResult(mv.Result.OK, [], 0, mv.MessageButton.OK, "test"))
    gallery.mvc.notify = lambda title, body, **options: ui.say("notified")
    for button in [widget for widget in everything if isinstance(widget, mv.Button)]:
        for _ in range(2):
            if button.on_click is not None and button.enabled:
                button.on_click()
                app.advance_animations(2000)
    gallery.mvc.notify = mvc.notify
    for window in app.windows:
        if window != ui.window:
            window.destroy()

    ui.dropped(DropEvent())
    assert ui.status.value == "Dropped: a.txt"
    ui.close()
    app.destroy()


class DropEvent:
    type = mv.EventType.DROP
    text = None
    files = ["a.txt"]


test_profiler()
test_settings()
test_gallery()
print("python examples: all checks passed")
