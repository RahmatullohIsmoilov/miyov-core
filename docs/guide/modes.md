# Two modes

| | Framework mode | Library mode |
|---|---|---|
| Python | `import miyov as mv` | `import miyov.core as mvc` |
| C, C++ | `mv_app_run()`, `miyov-ui` | `mv_poll_events()`, `miyov-window`, `miyov-render` and others |
| Who runs the loop | MiyovUI | you |
| You work with | widgets, signals, styles | windows, events, a canvas |
| Good for | applications, dialogs, settings | meters, viewers, editors, games, your own toolkit |

Framework mode is made only of what Library mode offers in public, so both can
do the same things. Start with Framework mode unless you draw everything
yourself.

## Framework mode

A widget belongs to the `with` block it is made in:

```python
import miyov as mv

app = mv.App("Hello")
with mv.Window("Hello", 480, 320):
    with mv.Row(style=mv.Style(padding=16, gap=8)):
        name = mv.TextInput(placeholder="Your name")
        mv.Button("Greet", lambda: app.message_box(f"Hello {name.text}"))
app.run()
```

## Library mode

You own the loop. This one draws only when something changes:

```python
import miyov.core as mvc

window = mvc.Window("Hello", 480, 320)
canvas = mvc.Canvas(window)
font = mvc.Font(size=24)

def on_event(event: mvc.Event) -> None:
    if event.type == mvc.EventType.PAINT:
        with canvas:
            canvas.clear("#202020")
            canvas.draw_text("Hello", 20, 20, font, "#ffffff")

window.on_event(on_event)
while mvc.wait_events():
    pass
```

And this one draws at a steady rate:

```python
import miyov.core as mvc

window = mvc.Window("Meter", 400, 120)
canvas = mvc.Canvas(window)
for frame in mvc.frames(window.refresh_rate):
    with canvas:
        canvas.clear("#202020")
        canvas.fill_rect(20, 40, frame.time * 60 % 360, 40, "#4cc2ff", radius=10)
```
