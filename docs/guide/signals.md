# Signals

A `Signal` is a value that widgets follow. Give it to a widget in place of a
text, a number or a yes or no:

```python
volume = mv.Signal(50.0)
muted = mv.Signal(False)

mv.Slider(volume, enabled=muted.map(lambda m: not m))
mv.Checkbox("Mute", muted)
mv.Label(volume.map(lambda v: f"{v:.0f}%"))
```

Moving the slider changes `volume`, and the label follows. Setting
`volume.value = 10` moves the slider. There is nothing to refresh.

- **`signal.map(fn)`** makes a signal that is always `fn` of this one.
- **`mv.computed(fn, a, b)`** makes one from several.
- **`signal.on_change(fn)`** calls you with every new value. It returns a
  subscription with `cancel()`.

```python
width, height = mv.Signal(3), mv.Signal(4)
area = mv.computed(lambda: width.value * height.value, width, height)
mv.Label(area.map(lambda a: f"{a:.0f} square meters"))
```

Numbers read back as `float`, whatever you put in. A signal belongs to the
thread of its app: other threads change it [with `app.post`](threads.md).
