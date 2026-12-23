# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""The installed wheel on a bare system: both imports, a window on the
headless backend, a click handler and one frame drawn by the CPU.

Usage: python -I smoke.py
"""

import os

os.environ["MIYOV_WINDOW_BACKEND"] = "headless"
os.environ["MIYOV_RENDER_BACKEND"] = "software"

import miyov as mv  # noqa: E402
import miyov.core as mvc  # noqa: E402

app = mv.App()
clicks = []
with mv.Window("Smoke test", width=320, height=200) as window:
    with mv.Column():
        mv.Label("Hello")
        button = mv.Button("Click me", on_click=lambda: clicks.append(1))


def click() -> None:
    x, y, width, height = button.frame
    window.click(x + width / 2, y + height / 2)


app.after(50, click)
app.after(100, app.quit)
app.run()
assert clicks == [1], clicks

canvas = mvc.Canvas(mvc.Window("Library Mode", 64, 64))
with canvas.frame():
    canvas.clear((255, 0, 0))
pixels, width, height = canvas.read_pixels()
assert width > 0 and height > 0 and len(pixels) >= width * height * 4
print("miyov-ui", mv.__version__, "works here")
