# Threads and asyncio

Everything belongs to the thread that made the `App`. Callbacks run there, one
at a time, so a slow callback holds up the window. Two ways to do slow work:

## asyncio

Start the app with `run_async()`. Then `async def` works for every callback:

```python
import asyncio
import miyov as mv

app = mv.App("Weather")

async def refresh() -> None:
    label.text = "Loading"
    await asyncio.sleep(0.2)  # your request goes here
    label.text = "21 degrees"

with mv.Window("Weather", 300, 160):
    label = mv.Label("Press Refresh")
    mv.Button("Refresh", refresh)

app.run_async()
```

## Threads

Another thread gives its results to the window with `app.post()`, which runs a
function on the thread of the app:

```python
import threading
import miyov as mv

app = mv.App("Sum")
progress = mv.Signal(0.0)

def show(percent: float) -> None:
    progress.value = percent

def work() -> None:
    total = 0
    for i in range(1, 101):
        total += sum(range(10_000))
        app.post(show, i)

with mv.Window("Sum", 300, 160):
    mv.ProgressBar(progress, text="Working")
    mv.Button("Start", lambda: threading.Thread(target=work, daemon=True).start())

app.run()
```

Only `app.post()` and `app.quit()` may be called from other threads.

Layout, drawing and waiting run without Python's global lock (GIL), so your
threads compute meanwhile. While the app runs, threads that compute all the time
take shorter turns, so that animations stay even next to them.
