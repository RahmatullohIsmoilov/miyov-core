# A notes app

A list of notes on the left, the text of the chosen one on the right. It takes
about 40 lines.

## The window

```python
import miyov as mv

app = mv.App("Notes")
with mv.Window("Notes", 640, 420):
    with mv.Splitter(style=mv.Style(grow=1), position=220):
        with mv.Column(style=mv.Style(padding=12, gap=8, align="stretch")):
            mv.Button("New note")
            mv.ListView(["First note"], accessible_label="Notes", style=mv.Style(grow=1))
        with mv.Column(style=mv.Style(padding=12, align="stretch")):
            mv.TextArea(accessible_label="Text", style=mv.Style(grow=1))
app.run()
```

Run it. The divider moves, the list takes the arrow keys, and the text field has
undo, a clipboard and input methods. `position` is the width of the left side in
logical pixels, and `align="stretch"` makes the widgets as wide as their column.

## The notes

The list shows a `Model`, whose rows have ids. The texts are in a dictionary under
the same ids.

```python
import miyov as mv

app = mv.App("Notes")
notes = mv.Model(["Title"])
texts: "dict[int, str]" = {}
current = 0

def new_note() -> None:
    row = notes.append("New note")
    texts[row] = ""
    titles.selected_row = row
    open_note(row)
    editor.focus()

def open_note(row: "int | None") -> None:
    global current
    current = row or 0
    editor.enabled = bool(row)
    editor.text = texts.get(current, "")

def typed(text: str) -> None:
    if current:
        texts[current] = text
        notes.set_cell(current, 0, text.split("\n")[0][:40] or "New note")

with mv.Window("Notes", 640, 420) as window:
    with mv.Splitter(style=mv.Style(grow=1), position=220):
        with mv.Column(style=mv.Style(padding=12, gap=8, align="stretch")):
            mv.Button("New note", new_note)
            titles = mv.ListView(model=notes, on_select=open_note, accessible_label="Notes",
                                 style=mv.Style(grow=1))
        with mv.Column(style=mv.Style(padding=12, align="stretch")):
            editor = mv.TextArea(on_change=typed, enabled=False, accessible_label="Text",
                                 style=mv.Style(grow=1))

window.shortcut("Ctrl+N", new_note)
app.run()
```

The first line of a note becomes its title while you type: `set_cell` changes the
model, and the list follows.

## From here

- [Sort and filter the notes](../guide/models.md) with a search field.
- [Open and save files](../guide/desktop.md) with the dialogs of the system.
- [Make an installer](../guide/packages.md) for it.
