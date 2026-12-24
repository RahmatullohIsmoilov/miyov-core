# MiyovUI

MiyovUI makes native desktop windows for Windows and Linux from Python, C++
and C. The engine is one small library: no browser, no other packages, and an
idle window that uses no CPU.

```python
import miyov as mv

app = mv.App("Counter")
count = mv.Signal(0)

def add() -> None:
    count.value += 1

with mv.Window("Counter", 320, 200):
    with mv.Column(style=mv.Style(padding=16, gap=8)):
        mv.Label(count.map(lambda n: f"Clicked {n:.0f} times"))
        mv.Button("Add one", add)

app.run()
```

You choose who runs the show:

- **[Framework mode](guide/modes.md)** (`import miyov`): 35 and more widgets,
  signals, themes, keyboard focus and screen reader support. You describe the
  window, MiyovUI runs it.
- **[Library mode](guide/modes.md)** (`import miyov.core`): a window, a canvas,
  text and layout. You write the loop, for tools that draw all the time.

Start with [installing it](guide/install.md), or with a
[notes app](tutorial/notes.md) in about 40 lines.
