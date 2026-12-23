# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""The type hints: the package passes mypy --strict, right use of the API
type-checks, and wrong use is reported. Skipped (exit code 77) without mypy.

Usage: check_types.py <bindings/python>
"""

import importlib.util
import os
import re
import subprocess
import sys
import tempfile

if importlib.util.find_spec("mypy") is None:
    print("skipped: mypy is not installed")
    sys.exit(77)

# Lines marked `# error` must be reported, the others must not.
SAMPLE = '''\
import miyov as mv
import miyov.core as mvc

app = mv.App("Types", dark=True)
number = mv.Signal(0)
text = mv.Signal("a")
flag = mv.Signal(True)
number.value += 1
text.value = 3  # error


def with_number(value: float) -> None: ...
def with_text(value: str) -> None: ...
async def later() -> None: ...


with mv.Window("Types") as window:
    with mv.Column(style=mv.Style(gap=2), visible=flag) as column:
        slider = mv.Slider(number, on_change=with_number, tooltip="How much")
        slider.on_change = with_text  # error
        slider.value = number
        mv.TextInput(on_change=with_text)
        mv.TextInput(on_change=with_number)  # error
        mv.Button("Save", later, enabled=flag)
        mv.Button("Save", colour="red")  # error
        mv.Label(number.map(lambda n: f"{n:.0f}"))
        mv.Label(3)  # error
    window.title = column.children[0].accessible_label


def draw(page: mv.PageCanvas, info: mv.PageInfo) -> None:
    page.fill_rect(*info.content, "#ffffff")


app.print(draw, 1)
bare = mvc.Window("Bare", 320, 200)
canvas = mvc.Canvas(bare)
bare.on_event(lambda event: print(event.type, event.nonsense))  # error
for frame in mvc.frames(120):
    with canvas:
        canvas.fill_rect(frame.time, 0, 10, 10, "#ff0000", radius=2)
        canvas.fill_rect("left", 0, 10, 10, "#ff0000")  # error
mvc.LayoutNode(mvc.LayoutStyle(align="middle"))  # error
'''

env = dict(os.environ, MYPYPATH=os.path.abspath(sys.argv[1]))
mypy = [sys.executable, "-m", "mypy", "--strict", "--no-error-summary", "--no-color-output"]
with tempfile.TemporaryDirectory() as tmp:
    mypy += ["--cache-dir", os.path.join(tmp, "cache")]
    package = subprocess.run(mypy + ["-p", "miyov"], env=env, cwd=tmp, capture_output=True, text=True)
    assert package.returncode == 0, package.stdout + package.stderr
    path = os.path.join(tmp, "sample.py")
    with open(path, "w", encoding="utf-8") as f:
        f.write(SAMPLE)
    sample = subprocess.run(mypy + [path], env=env, cwd=tmp, capture_output=True, text=True)
found = {int(n) for n in re.findall(r"sample\.py:(\d+): error", sample.stdout)}
wanted = {n for n, line in enumerate(SAMPLE.splitlines(), 1) if line.endswith("# error")}
assert found == wanted, f"wanted errors in lines {sorted(wanted)}\n{sample.stdout}{sample.stderr}"
print("types: the package and", len(SAMPLE.splitlines()), "lines of use, all as expected")
