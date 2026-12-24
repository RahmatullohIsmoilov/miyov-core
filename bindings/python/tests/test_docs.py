# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""Every Python example in the documentation runs, on the headless backend.

A block that imports miyov is a whole program: its loop ends after a moment.
The others are parts: they run with an `app` and inside a `window`.

Usage: python -I test_docs.py <folder with the miyov package>
"""

import asyncio
import itertools
import os
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[3]
DOCS = ROOT / "docs"
PYPI_PAGE = ROOT / "bindings" / "python" / "README.md"


def run_block(package: str, code: str) -> None:
    sys.path.insert(0, package)
    os.environ["MIYOV_WINDOW_BACKEND"] = "headless"
    os.environ["MIYOV_RENDER_BACKEND"] = "software"
    import miyov as mv
    import miyov.core as mvc

    def step(app: mv.App) -> int:
        for _ in range(20):
            app.step(5)
        for window in app.windows:
            window.update()
            for widget in everything(window.root):
                if isinstance(widget, mv.Button):  # its callback runs too
                    widget.focus()
                    if window.is_open and widget.has_focus:
                        window.press("Enter")
        app.quit()
        return 0

    def everything(widget: mv.Widget) -> "list[mv.Widget]":
        return [widget] + [w for child in widget.children for w in everything(child)]

    run_async = mv.App.run_async

    def short_async(app: mv.App, main: object = None) -> int:
        async def press() -> None:
            for window in app.windows:
                window.update()
                window.focus_next()
                window.press("Enter")
            await asyncio.sleep(0.4)
            app.quit()
        return run_async(app, press())

    frames, wait_events = mvc.frames, mvc.wait_events
    left = iter(range(3))
    mv.App.run = step  # type: ignore[method-assign, assignment]
    mv.App.run_async = short_async  # type: ignore[method-assign, assignment]
    mvc.frames = lambda fps=60.0: itertools.islice(frames(fps), 3)  # type: ignore[assignment]
    mvc.wait_events = lambda timeout_ms=None: wait_events(1) and next(left, None) is not None

    names: "dict[str, object]" = {"__name__": "__main__", "mv": mv, "mvc": mvc}
    if re.search(r"^import miyov", code, re.M) and "set_app_info" not in code:
        exec(compile(code, "block", "exec"), names)
        return
    app = mv.App("Docs")
    with mv.Window("Docs", 640, 480) as window:
        names.update(app=app, window=window)
        exec(compile(code, "block", "exec"), names)
    for name in ("app",):
        step(names[name])  # type: ignore[arg-type]
    app.destroy()


def main() -> int:
    failed = 0
    blocks = []
    for page in [PYPI_PAGE, *sorted(DOCS.rglob("*.md"))]:
        if "reference" in page.parts or "checklists" in page.parts:
            continue
        text = page.read_text(encoding="utf-8")
        for found in re.finditer(r"^```python\n(.*?)^```", text, re.M | re.S):
            blocks.append((f"{page.relative_to(ROOT)}:{text[:found.start()].count(chr(10)) + 1}", found[1]))
    # Each in a process of its own, a few at a time.
    waiting, running = list(blocks), []
    while waiting or running:
        while waiting and len(running) < 4:
            place, code = waiting.pop(0)
            running.append((place, subprocess.Popen(
                [sys.executable, "-I", __file__, sys.argv[1], "--block", code], stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT)))
        place, process = running.pop(0)
        output = process.communicate(timeout=60)[0].decode("utf-8", "replace")
        if process.returncode != 0 or "Traceback" in output:
            failed += 1
            print(f"FAIL {place}\n{output}")
    print(f"{len(blocks) - failed} of {len(blocks)} examples in the documentation run")
    return 1 if failed or len(blocks) < 20 else 0


if __name__ == "__main__":
    if "--block" in sys.argv:
        run_block(sys.argv[1], sys.argv[3])
    else:
        sys.exit(main())
