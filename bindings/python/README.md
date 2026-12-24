# MiyovUI for Python

Native desktop windows for Windows and Linux, from one small package. No
browser and no other packages: the download is about 3 MB, and an idle window
uses no CPU.

This is a test version. The interface may still change until 0.1.0.

```
pip install --pre miyov-ui
```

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

- **`import miyov`**: widgets, signals, themes, keyboard focus and screen reader
  support. You describe the window, MiyovUI runs it.
- **`import miyov.core`**: a window, a canvas, text and layout. You write the
  loop, for tools that draw all the time.
- **`miyov package`** makes what people without Python can use: an installer on
  Windows, a `.deb`, `.rpm`, AppImage or Flatpak on Linux.

It needs Python 3.10 or newer, on 64-bit Windows 10 or 11, or on Linux with glibc
2.28 or newer.

- [Guides and tutorials](https://github.com/RahmatullohIsmoilov/miyov-core/tree/main/docs)
- [Examples](https://github.com/RahmatullohIsmoilov/miyov-core/tree/main/examples)
- [What to test, and how to report it](https://github.com/RahmatullohIsmoilov/miyov-core/blob/main/docs/beta.md)
- [How it compares with Qt and others](https://github.com/RahmatullohIsmoilov/miyov-core#why-miyovui)

Apache-2.0, also for closed and paid apps.
