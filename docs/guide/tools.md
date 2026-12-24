# Hot reload, inspector, tests

## Hot reload

Put the widgets into a function `build(window)` in a file of its own, `ui.py`:

```python
import miyov as mv

def build(window: mv.Window) -> None:
    mv.Label("Hello")
    mv.Button("Click me")
```

Then run `python -m miyov.reload ui.py`, change the file and save it. The window
shows the change at once. `miyov.reload.hot_reload(window, ui)` does the same
inside your own program.

## Inspector

`app.set_inspector_shortcut(True)` lets Ctrl+Shift+I open a window with every
widget, its size, its style, and what screen readers see. `app.open_inspector(window)`
opens it from code.

## Tests

Tests need no screen. Set `MIYOV_WINDOW_BACKEND=headless` before the import, and
act like a user:

```python
import os
os.environ["MIYOV_WINDOW_BACKEND"] = "headless"
import miyov as mv

app = mv.App("Test")
done = []
with mv.Window("Test", 300, 200) as window:
    button = mv.Button("Save", lambda: done.append(True))
window.update()
button.focus()
window.press("Enter")
assert done == [True]
app.destroy()
```

`window.type_text()`, `window.click()` and `app.advance_animations()` do the rest.
