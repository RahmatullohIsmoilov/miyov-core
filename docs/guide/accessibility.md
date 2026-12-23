# Accessibility

Every widget tells screen readers what it is, what it says and what state it is
in: Narrator and NVDA on Windows, Orca on Linux. The Tab key reaches every
control, and the focus is always visible. You get this without doing anything.

Three things are yours:

- **Name what has no text.** An image or an input without a label needs one:

```python
mv.TextInput(placeholder="Search", accessible_label="Search in notes")
mv.Slider(50, accessible_label="Volume")
```

- **Make tabs follow the reading order.** Focus moves in the order in which you
  make the widgets.
- **Do not say anything with color alone.**

To see what a screen reader sees, open the [inspector](tools.md), or print
`widget.a11y()`.
