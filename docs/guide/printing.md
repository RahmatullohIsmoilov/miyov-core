# Printing

You draw each page, in points (1/72 inch). The same function prints, writes a PDF
and fills the preview:

```python
def draw(page: mv.PageCanvas, info: mv.PageInfo) -> None:
    x, y, width, height = info.content
    page.draw_text(f"Page {info.page + 1} of {info.page_count}", x, y, size=14, max_width=width)

def preview() -> None:
    app.print_preview(window, draw, 2, title="Report", margin_mm=20)

mv.Button("Print", preview)
```

`app.print(draw, pages)` prints without a preview, and with
`output_file="report.pdf"` it writes a PDF.
