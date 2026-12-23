# Windows and the desktop

## Several windows

Every `mv.Window` is a window of the system. `owner=` keeps one in front of
another. The app ends when the last one closes.

```python
def details() -> None:
    with mv.Window("Details", 320, 200, owner=window):
        mv.Label("More about it")

mv.Button("Details", details)
```

`widget.pop_out()` moves a widget into a window of its own, and `widget.dock()`
brings it back.

## File dialogs and messages

They are those of the system. The answer comes to a function, so the window goes
on working meanwhile:

```python
def opened(result: mv.DialogResult) -> None:
    if result.ok:
        print(result.path)

def open_file() -> None:
    app.file_dialog(opened, filters=[("Text", "*.txt;*.md")], parent=window)

mv.Button("Open", open_file)
```

## Menus and shortcuts

```python
with mv.MenuBar():
    with mv.Menu("&File"):
        mv.MenuItem("&New", lambda: print("new"), shortcut="Ctrl+N")
        mv.MenuSeparator()
        mv.MenuItem("&Quit", app.quit, shortcut="Ctrl+Q")
window.shortcut("Ctrl+F", lambda: print("find"))
```

## Drag and drop

```python
def dropped(event: mv.DropEvent) -> None:
    if event.type == mv.EventType.DROP:
        print(event.files)

mv.Label("Drop files here").set_drop_target(mv.DragFormat.FILES, dropped)
```

`set_drag_source()` is the other side. Drags also work with the keyboard.

## Tray icon and notifications

They come from Library mode and work in both:

```python
import miyov.core as mvc

mvc.set_app_info("com.example.Notes", "Notes")
mvc.notify("Saved", "notes.txt is up to date")
```

`mvc.Tray` puts an icon with a menu into the tray. GNOME shows tray icons only
with an extension; `tray.status` tells whether it is shown.
