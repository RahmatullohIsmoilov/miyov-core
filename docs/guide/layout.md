# Layout

`Column` places its children from top to bottom, `Row` from left to right. A
`Style` says how much room they get. The rules are those of flexbox in CSS, in
logical pixels, so a window looks the same at every scale of the screen.

```python
with mv.Row(style=mv.Style(padding=16, gap=12, grow=1)):
    with mv.Column(style=mv.Style(width=180, gap=4)):
        mv.Button("Inbox")
        mv.Button("Archive")
    with mv.Column(style=mv.Style(grow=1, gap=8)):
        mv.Label("The rest of the window")
        mv.TextArea(style=mv.Style(grow=1))
```

| Style | Does |
|---|---|
| `width`, `height`, `min_width`... | a size: pixels, or a share of the parent such as `"50%"` |
| `grow` | takes this share of the room that is left |
| `gap` | room between the children |
| `padding`, `margin` | room inside and around; one number, `(vertical, horizontal)`, or `(left, top, right, bottom)` |
| `justify` | where the children go along the direction: `"start"`, `"center"`, `"end"`, `"space-between"` |
| `align` | where they go across it: `"start"`, `"center"`, `"end"`, `"stretch"` |
| `wrap` | goes on in the next line when there is no room |
| `absolute` with `left`, `top`, `right`, `bottom` | placed over the others |

Styles are values. Combine them with `|`; what the right one sets wins:

```python
form = mv.Style(padding=16, gap=8)
wide = form | mv.Style(width=480)
```

`ScrollView` scrolls when its children need more room, and `Splitter` puts a
divider between two children that the user can move.
