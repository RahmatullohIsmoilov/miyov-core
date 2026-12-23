# Lists, tables and trees

Only the rows on the screen cost time, so a list of a million rows opens as fast
as one of ten.

**A few rows that rarely change:** give them directly.

```python
mv.ListView(["Red", "Green", "Blue"], on_change=print, accessible_label="Colors")
```

**Rows that change, or that the user sorts and filters:** use a `Model`. Every
widget that shows it follows its changes.

```python
files = mv.Model(["Name", "Size"])
files.append("notes.txt", "2 KB")
files.append("photo.jpg", "3 MB")

search = mv.Signal("")
files.set_filter(search)
mv.TextInput(search, placeholder="Search")
mv.Table(model=files, style=mv.Style(height=200))
files.sort(0)
```

Rows of a model have ids that stay the same when it is sorted or filtered.
`append` and `insert` return them; `insert(..., parent=id)` makes a tree for
`TreeView`.

**Rows from somewhere else, made when they are needed:** give the number of rows
and a function.

```python
mv.ListView(count=1_000_000, text=lambda row: f"Row {row + 1}", accessible_label="Rows")
```
