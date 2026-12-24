# Languages

Mark texts with `mv.tr()`. Widgets that show them change when the language does:

```python
app.load_translations("de", b'msgid "Save"\nmsgstr "Speichern"\n')
save = mv.Button(mv.tr("Save"))
app.locale = "de"
```

`load_translations` takes the path of a `.po` file, the format of gettext, or its
contents as bytes, so translators can use the tools they know. `app.translate_plural()` picks the right
form for a number.

Numbers, dates and money have functions of their own:

```python
import datetime

mv.format_number(1234.5, locale="de")
mv.format_date(datetime.date(2026, 5, 1), mv.DateStyle.LONG, locale="fr")
mv.format_currency(9.99, "EUR", locale="es")
```

Texts in Arabic, Hebrew, Hindi, Chinese, Japanese and other scripts are shaped and
broken into lines correctly, input methods work in every text field, and windows
in right-to-left languages are mirrored.
