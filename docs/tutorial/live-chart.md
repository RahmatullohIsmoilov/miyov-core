# A live chart with your own loop

In Library mode you own the loop. This program draws a moving curve at the rate of
the screen, while a Python thread makes the numbers.

```python
import math
import threading
import time
from collections import deque

import miyov.core as mvc

values = deque([0.0] * 400, maxlen=400)
running = True

def measure() -> None:
    while running:
        values.append(math.sin(time.perf_counter() * 3) * 60)
        time.sleep(0.005)

threading.Thread(target=measure, daemon=True).start()

window = mvc.Window("Live chart", 440, 200)
canvas = mvc.Canvas(window)
font = mvc.Font(size=13)

for frame in mvc.frames(window.refresh_rate):
    with canvas:
        canvas.clear("#1b1b1f")
        for x, value in enumerate(list(values)):
            canvas.fill_rect(20 + x, 110 - value, 2, 2, "#4cc2ff")
        canvas.draw_text(f"{frame.time:.1f} s", 20, 12, font, "#ffffff")

running = False
```

- `frames()` waits for the right moment and ends when the last window closes.
- `with canvas:` shows the picture at the end of the block.
- Drawing and waiting run without Python's global lock, so the thread goes on.

`examples/library_mode/realtime_profiler.py` is a larger program of this kind.
