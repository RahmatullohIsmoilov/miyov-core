# Looks

## Themes and window frames

By default an app looks as on its system: the frame of Windows 11 on Windows, a
Linux frame on Linux, with the accent color of the desktop. Every look works on
every system:

```python
app = mv.App("Notes", chrome=mv.Chrome.MACOS, dark=True, accent="#0a84ff")
```

`Chrome.WIN11`, `Chrome.MACOS` and `Chrome.LINUX` set the title bar, its buttons
and the matching widgets. `app.dark = True`, `app.accent_color` and
`window.chrome` change them while the app runs.

## Styles

`Style` also has colors and fonts. They apply to the widget and everything in
it:

```python
mv.Button("Delete", style=mv.Style(accent="#c42b1c", corner_radius=8))
mv.Label("Big", style=mv.Style(font_size=28, font_weight=600))
```

Name a style to use it in many places. Defining it again changes them all at
once:

```python
app.define_style("title", mv.Style(font_size=24, font_weight=600, margin=(0, 0, 8, 0)))
mv.Label("Settings", style="title")
```

## Animation

```python
box = mv.Card("Saved")
box.animate(mv.Animate.OPACITY, 0.0, duration_ms=300)
app.animate(0, 100, 500, lambda value: None, easing=mv.Easing.OUT)
```

Animations run at the refresh rate of the screen. They do not run when the user
asked the system for less motion, and the end value is set at once.
