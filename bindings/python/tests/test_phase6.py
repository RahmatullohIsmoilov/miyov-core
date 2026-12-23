# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""Phase 6 from Python, on the headless backend:

widget pack 2 driven by the keyboard and checked as a screen reader sees
it, animations and transitions (no timer left once they end), theming,
reactive values and model/view binding, localization, printing to PDF
(with and without the preview window), the widget inspector, the Layer 1
pieces in miyov.core (appearance, links, file watching, print jobs) and
hot reload.

Usage: test_phase6.py <build/bindings/python>
"""

import datetime
import os
import sys
import tempfile
import textwrap
import time

sys.path.insert(0, sys.argv[1])
os.environ.setdefault("MIYOV_WINDOW_BACKEND", "headless")
os.environ.setdefault("MIYOV_RENDER_BACKEND", "software")
# Never read the desktop's accent or motion settings, never reach a printer.
os.environ["MIYOV_APPEARANCE"] = "off"
os.environ["MIYOV_PRINT_BACKEND"] = "none"
os.environ.pop("MIYOV_INSPECTOR", None)
TMP = tempfile.mkdtemp(prefix="miyov_phase6_")
URL_LOG = os.path.join(TMP, "urls.log")
os.environ["MIYOV_OPEN_URL_LOG"] = URL_LOG

import miyov as mv  # noqa: E402
import miyov.core as mvc  # noqa: E402
import miyov.reload  # noqa: E402
from miyov import Animate, Easing, Role, State  # noqa: E402


def nodes(win, role):
    return [n for n in win.a11y_nodes() if n["role"] == role]


def run_for(app, ms):
    app.after(ms, app.quit)
    app.run()


def run_until(app, cond, limit_ms=10000):
    start = time.monotonic()

    def tick():
        if cond() or (time.monotonic() - start) * 1000 > limit_ms:
            app.quit()

    timer = app.every(10, tick)
    app.run()
    timer.cancel()
    return cond()


app = mv.App("phase6", chrome=mv.Chrome.WIN11)
win = mv.Window("Phase 6", 900, 900)
root = win.root

# ---- widget pack 2 ------------------------------------------------------------------------

with win:
    with mv.Toolbar(accessible_label="Formatting") as bar:
        bold = mv.Button("Bold")
        italic = mv.Button("Italic")
        mv.Separator()
        wrap = mv.Checkbox("Wrap")
    after = mv.Button("After")
win.update()
assert nodes(win, Role.TOOLBAR)[0]["label"] == "Formatting"
win.press("Tab")
assert win.focus is bold
win.press("Right")
assert win.focus is italic
win.press("End")
assert win.focus is wrap
win.press("Tab")
assert win.focus is after
win.press("Shift+Tab")
assert win.focus is wrap  # the toolbar remembers its item
root.clear()

with win:
    status = mv.StatusBar("Ready")
win.update()
st = nodes(win, Role.STATUS)[0]
assert st["value"] == "Ready", st
status.text = "Saved"
win.update()
assert nodes(win, Role.STATUS)[0]["value"] == "Saved"
root.clear()

with win:
    with mv.GroupBox("Network"):
        mv.Checkbox("Proxy")
    with mv.Card("Storage"):
        mv.Label("12 GB free")
win.update()
labels = [n["label"] for n in nodes(win, Role.GROUP)]
assert "Network" in labels and "Storage" in labels, labels
root.clear()

opened = []
with win, mv.Accordion():
    with mv.Expander("General", on_change=lambda on: opened.append(("General", on))) as general:
        mv.Label("General settings")
    with mv.Expander("Privacy") as privacy:
        pass
    mv.Expander("About")
win.update()
win.press("Tab")
assert win.focus is general
win.press("Down")
assert win.focus is privacy
win.press("Space")
assert privacy.expanded
general.expanded = True
assert not privacy.expanded and opened == [("General", True)]  # one open at a time
node = [n for n in win.a11y_nodes() if n["label"] == "General"][0]
assert node["state"] & State.EXPANDED
root.clear()
app.advance_animations(1000)

with win:
    link = mv.Hyperlink("Website", "https://example.org/")
win.update()
ln = nodes(win, Role.LINK)[0]
assert ln["label"] == "Website" and link.url == "https://example.org/"
win.press("Tab")
win.press("Enter")
with open(URL_LOG) as f:
    assert f.read() == "https://example.org/\n"
clicked = []
link.on_click = lambda: clicked.append(1)
win.press("Enter")
assert clicked == [1]
link.destroy()

with win:
    spin = mv.Spinner(text="Loading")
win.update()
sp = nodes(win, Role.PROGRESS_BAR)[0]
assert sp["state"] & State.BUSY and sp["label"] == "Loading"
assert app.stats()["animations"] == 1
spin.running = False
win.update()
assert app.stats()["timers"] == 0 and app.stats()["animations"] == 0
spin.destroy()

undo = []
closed = []
with win:
    edit = mv.TextInput()
    toast = mv.Toast(action="Undo", on_action=lambda: undo.append(1), on_close=lambda: closed.append(1))
win.update()
edit.focus()
toast.show("Message archived", duration_ms=0)
win.update()
tn = nodes(win, Role.STATUS)[0]
assert tn["value"] == "Message archived"
assert win.focus is edit  # announced without moving focus
win.press("F6")
assert win.focus is toast
win.press("Enter")
assert undo == [1] and win.focus is edit
app.advance_animations(1000)
assert closed == [1]
toast.show("Offline", duration_ms=0, urgent=True)
win.update()
assert nodes(win, Role.ALERT)[0]["value"] == "Offline"
toast.close()
app.advance_animations(1000)
root.clear()

with win:
    combo = mv.ComboBox(["Apple", "Apricot", "Banana", "Blueberry"], accessible_label="Fruit")
win.update()
win.press("Tab")
win.type_text("Ap")
assert combo.suggestion_count == 2 and combo.matched is None
win.press("Down")
assert win.a11y_focus()["label"] == "Apple"
win.press("Down")
win.press("Enter")
assert combo.text == "Apricot" and combo.matched == 1
combo.destroy()
with win:
    combo = mv.ComboBox(["Apple", "Blueberry"], completion=mv.Completion.CONTAINS)
win.update()
combo.focus()
win.type_text("berry")
assert combo.suggestion_count == 1
win.press("Escape")
combo.destroy()

app.locale = "en-US"
with win:
    cal = mv.Calendar(datetime.date(2026, 3, 18), minimum=datetime.date(2026, 1, 1))
win.update()
cal.focus()
win.update()
assert win.a11y_focus()["label"] == "Wednesday, March 18, 2026", win.a11y_focus()
win.press("Right")
win.press("Page Down")
assert win.a11y_focus()["label"] == "Sunday, April 19, 2026", win.a11y_focus()
win.press("Enter")
assert cal.date == datetime.date(2026, 4, 19)
cal.date = datetime.date(2025, 12, 1)  # before the minimum
assert cal.date == datetime.date(2026, 1, 1)
cal.destroy()

# ---- animations and transitions -------------------------------------------------------------

app.set_animations(mv.Animations.ON)
with win:
    btn = mv.Button("Fade")
win.update()
btn.animate(Animate.OPACITY, 0.0, 200, Easing.LINEAR)
assert app.stats()["timers"] == 1
app.advance_animations(100)
assert abs(btn.opacity - 0.5) < 0.05
app.advance_animations(200)
assert btn.opacity == 0.0
assert app.stats()["timers"] == 0 and app.stats()["animations"] == 0
values = []
done = []
moving = app.animate(0, 10, 100, values.append, on_finish=lambda: done.append(1), easing=Easing.LINEAR)
assert moving.running
app.advance_animations(50)
app.advance_animations(100)
assert values and abs(values[0] - 5) < 0.5 and values[-1] == 10.0 and done == [1], (values, done)
assert not moving.running
moving.cancel()  # a no-op
assert abs(mv.ease(Easing.IN_OUT, 0.5) - 0.5) < 1e-3

with win, mv.Column() as panel:
    mv.Label("Panel")
panel.set_transition(mv.Transition.SLIDE_UP, 200, Easing.LINEAR)
win.update()
panel.visible = False
assert not panel.visible
app.advance_animations(100)
assert panel.opacity < 0.9
app.advance_animations(200)
assert app.stats()["timers"] == 0
panel.visible = True
win.update()
assert panel.translation[1] > 0
app.advance_animations(300)
assert panel.translation == (0.0, 0.0) and panel.opacity == 1.0
panel.destroy(animated=True)
assert not panel.alive
app.advance_animations(300)
assert app.stats()["timers"] == 0
# A list on its way out may still ask for its rows.
with win:
    leaving = mv.ListView(["one", "two"], style=mv.Style(height=100))
leaving.set_transition(mv.Transition.FADE, 200, Easing.LINEAR)
win.update()
leaving.destroy(animated=True)
app.advance_animations(100)
win.update()
app.advance_animations(300)
app.set_animations(mv.Animations.OFF)
btn.animate(Animate.OPACITY, 1.0, 500)
assert btn.opacity == 1.0 and app.stats()["animations"] == 0
app.set_animations(mv.Animations.SYSTEM)

# ---- theming ------------------------------------------------------------------------------------

base_accent = btn.theme_color("accent")
mvc.simulate_appearance(mvc.Appearance(accent=(0.8, 0.1, 0.4)))
sel = btn.theme_color("selection")
assert abs(sel[0] - 0.8) < 0.01 and abs(sel[2] - 0.4) < 0.01, sel
app.accent_color = "#1a9950"
sel = btn.theme_color("selection")
assert abs(sel[1] - 0x99 / 255) < 0.01, sel
app.accent_color = None
mvc.simulate_appearance(None)
app.follow_system = mv.Follow(0)
assert btn.theme_color("accent") == base_accent
app.follow_system = mv.Follow.ACCENT | mv.Follow.REDUCED_MOTION
app.define_style("danger", mv.Style(accent=(0.8, 0, 0), corner_radius=10))
app.define_style("big", mv.Style(base="danger", font_size=20))
with win, mv.Column(style="big") as box:
    inner = mv.Label("Styled")
assert box.style == "big"
assert inner.theme_number("control.radius") == 10 and inner.theme_number("font.size") == 20
app.define_style("danger", mv.Style(corner_radius=4))  # again: shown at once
assert inner.theme_number("control.radius") == 4
box.style = None
assert inner.theme_number("font.size") != 20
dark = app.dark
app.dark = not dark
assert app.dark is not dark and win.theme.endswith("light" if dark else "dark")
app.dark = dark
box.destroy()
btn.destroy()

# ---- reactive values and models -------------------------------------------------------------------

v = mv.Signal(3.0)
changes = []
watching = v.on_change(changes.append)
with win:
    lbl = mv.Label(v)
v.value = 7
win.update()
assert lbl.text == "7" and changes == [7.0], (lbl.text, changes)
watching.cancel()
v.value = 8
assert changes == [7.0] and not watching.active
lbl.destroy()

model = mv.Model(["Name", "Size"])
a = model.append("alpha.txt", 10)
b = model.append("beta.png", 2048)
c, = model.extend([("gamma.md", 7)])
assert len(model) == 3 and model.row(b) == ["beta.png", "2048"] and c in model
events = []
model.on_change(lambda change, row: events.append(change))
query = mv.Signal("")
model.set_filter(query)
row = mv.Signal(0)
selected = []
with win:
    search = mv.TextInput(query)
    lst = mv.ListView(model=model, on_select=selected.append, style=mv.Style(width=300, height=200))
    table = mv.Table(model=model, style=mv.Style(width=400, height=200))
    count = mv.Label()
model.bind_count(count)
win.update()
assert table.column_count == 2
assert [n["label"] for n in nodes(win, Role.LIST_ITEM)][:3] == ["alpha.txt", "beta.png", "gamma.md"]
assert count.text == "3"
lst.focus()
win.press("Down")
win.press("Down")
assert lst.selected_row == b and selected[-1] == b
search.focus()
win.type_text("ta")
win.update()
assert model.visible == [b] and count.text == "1"
query.value = ""
model.sort(1, descending=True)
win.update()
assert model.visible == [b, a, c]
assert lst.selected_row == b
model.set_cell(b, 0, "BETA.png")
win.update()
assert nodes(win, Role.LIST_ITEM)[0]["label"] == "BETA.png", [n["label"] for n in nodes(win, Role.LIST_ITEM)]
table.selected_row = row
row.value = c
assert table.selected_row == c
table.selected_row = a  # replaces the signal
assert table.selected_row == a
tree_model = mv.Model(["Name"])
docs = tree_model.append("Documents")
tree_model.insert(["report.pdf"], parent=docs)
with win:
    tree = mv.TreeView(model=tree_model, style=mv.Style(width=300, height=200))
win.update()
assert [n["label"] for n in nodes(win, Role.TREE_ITEM)][0] == "Documents"
assert mv.ModelChange.CELLS_CHANGED in events
model.destroy()
win.update()
assert app.stats()["models"] == 1
root.clear()
tree_model.destroy()

# ---- localization ------------------------------------------------------------------------------------

day = datetime.date(2026, 3, 18)
assert mv.format_number(1234.5, locale="de") == "1.234,5"
assert mv.format_number(1234.5, grouping=False, locale="en") == "1234.5"
assert mv.format_currency(1234.5, "USD", locale="en") == "$1,234.50"
assert mv.format_percent(0.25, locale="en") == "25%"
assert mv.parse_number("1.234,5", locale="de") == 1234.5 and mv.parse_number("x", locale="en") is None
assert mv.format_date(day, mv.DateStyle.FULL, locale="en") == "Wednesday, March 18, 2026"
assert mv.format_date(day, mv.DateStyle.LONG, locale="de") == "18. März 2026"
assert mv.format_time(datetime.time(15, 4), locale="de") == "15:04"
assert mv.plural_category(3, locale="ru") == mv.Plural.FEW
assert mv.resolve_locale("pt_PT.UTF-8") == "pt-PT"
assert mv.locale_is_rtl("ar") and mv.first_weekday(locale="de") == 0
assert mv.month_name(2, locale="fr") == "février" and mv.weekday_name(0, locale="en") == "Monday"
app.locale = "de"
assert mv.format_number(1234.5) == "1.234,5"  # the App's locale
app.load_translations("de", textwrap.dedent('''\
    msgid ""
    msgstr "Plural-Forms: nplurals=2; plural=(n != 1);\\n"

    msgid "Open"
    msgstr "Öffnen"

    msgid "{n} file"
    msgid_plural "{n} files"
    msgstr[0] "{n} Datei"
    msgstr[1] "{n} Dateien"
    ''').encode())
app.locale = "de-DE"
assert app.locale == "de"
assert app.language == "de-DE" and win.a11y_nodes()[0]["language"] == "de-DE"
assert app.translate("Open") == "Öffnen" and app.translate("Close") == "Close"
assert app.translate_plural("{n} file", "{n} files", 1234) == "1.234 Dateien"
app.add_plural_translation("ru", "{n} file", "{n} files", ["{n} файл", "{n} файла", "{n} файлов", "{n} файла"])
app.add_translation("fr", "Open", "Ouvrir")
with win:
    opener = mv.Button(mv.tr("Open"))
win.update()
assert opener.text == "Öffnen"
app.locale = "fr"
assert opener.text == "Ouvrir"
app.locale = "ru"
assert app.translate_plural("{n} file", "{n} files", 5) == "5 файлов"
try:
    app.load_translations("de", b'msgid "a"\nmsgstr "b"\nmsgid oops\n')
    raise AssertionError("bad .po accepted")
except ValueError as e:
    assert "line 3" in str(e), e
app.locale = "ja"  # no catalog: the texts stay in the code's language
assert app.language == ""
app.set_source_language("en")
assert app.language == "en" and win.a11y_nodes()[0]["language"] == "en"
app.set_source_language(None)
app.locale = None
opener.destroy()

# ---- printing ------------------------------------------------------------------------------------------

drawn = []


def draw_page(page, info):
    drawn.append((info.page, info.preview))
    x, y, w, _ = info.content
    page.fill_rect(x, y, w, 30, (0.1, 0.2, 0.7))
    tw, th = page.draw_text(f"Page {info.page + 1} of {info.page_count}", x, y + 40, size=14)
    assert tw > 20 and th > 10


results = []
pdf = os.path.join(TMP, "report.pdf")
app.print(draw_page, 3, title="Report", output_file=pdf, dpi=72, on_done=results.append)
assert run_until(app, lambda: results)
assert results == [mv.Result.OK], results
assert [p for p, prev in drawn] == [0, 1, 2] and not any(prev for _, prev in drawn)
with open(pdf, "rb") as f:
    data = f.read()
assert data.startswith(b"%PDF-") and data.count(b"/Type /Page\n") + data.count(b"/Type /Page ") == 3

drawn.clear()
results.clear()
pdf2 = os.path.join(TMP, "preview.pdf")
pw = app.print_preview(win, draw_page, 2, title="Invoice", output_file=pdf2, dpi=72, on_done=results.append)
pw.update()
assert drawn and drawn[0] == (0, True)


def page_label(w):
    return [n["label"] for n in w.a11y_nodes() if n["role"] == Role.LABEL and n["label"].startswith("Page ")]


assert page_label(pw) == ["Page 1 of 2"], page_label(pw)
pw.press("Page Down")
assert page_label(pw) == ["Page 2 of 2"], page_label(pw)
pw.press("Ctrl+P")
assert run_until(app, lambda: results)
assert results == [mv.Result.OK] and os.path.getsize(pdf2) > 100
results.clear()
pw = app.print_preview(win, draw_page, 1, on_done=results.append)
pw.update()
pw.press("Escape")
run_for(app, 30)
assert len(results) == 1 and results[0] == mv.Result.ERROR_CANCELLED, results  # cancelled

# ---- inspector ---------------------------------------------------------------------------------------------

with win:
    save = mv.Button("Save")
win.update()
iw = app.open_inspector(win)
iw.update()
assert any(n["role"] == Role.TREE for n in iw.a11y_nodes())
app.inspected = save
iw.update()
assert app.inspected is save
props = [n["label"] + n["value"] for n in iw.a11y_nodes() if "Bounds:" in n["label"] + n["value"]]
assert props and "Text: Save" in props[0], props
assert app.close_inspector() and not app.close_inspector()
app.set_inspector_shortcut(True)
win.press("Ctrl+Shift+I")
assert app.close_inspector()
save.destroy()

# ---- miyov.core: appearance, links, file watching, print jobs ------------------------------------------------

ap = mvc.appearance()
assert ap.accent is None and ap.color_scheme == mvc.ColorScheme.NO_PREFERENCE  # MIYOV_APPEARANCE=off
seen = []
wid = mvc.watch_appearance(seen.append)
mvc.simulate_appearance(mvc.Appearance(color_scheme=mvc.ColorScheme.DARK, reduced_motion=True))
assert seen and seen[-1].color_scheme == mvc.ColorScheme.DARK and seen[-1].reduced_motion
assert not app.animations_enabled  # the app follows reduced motion
mvc.simulate_appearance(None)
mvc.unwatch_appearance(wid)
assert app.animations_enabled
mvc.open_url("mailto:team@example.org")
with open(URL_LOG) as f:
    assert f.read().splitlines()[-1] == "mailto:team@example.org"
try:
    mvc.open_url("ftp://example.org/")
    raise AssertionError("ftp opened")
except ValueError:
    pass
assert mvc.printers() == []

job = mvc.PrintJob("Raw", output_file=os.path.join(TMP, "raw.pdf"), dpi=72)
w, h = job.page_pixels
assert (w, h) in ((595, 842), (612, 792)), (w, h)
job.add_page(bytes([255, 0, 0, 255]) * (50 * 20), 50, 20)
assert job.page_count == 1
job.write_pdf(os.path.join(TMP, "raw2.pdf"))
assert open(os.path.join(TMP, "raw2.pdf"), "rb").read(5) == b"%PDF-"
job_done = []
job.submit(lambda status, detail: job_done.append((status, detail)))
assert run_until(app, lambda: job_done)
assert job_done[0][0] == 0 and "raw.pdf" in job_done[0][1], job_done

watched = os.path.join(TMP, "watched.txt")
with open(watched, "w") as f:
    f.write("one")
hits = []
fw = mvc.file_watch_add(watched, hits.append)
assert mvc.file_watch_count() == 1
with open(watched, "w") as f:
    f.write("two")
assert run_until(app, lambda: hits, 5000), "no file change seen"
assert hits[0].endswith("watched.txt")
mvc.file_watch_remove(fw)
assert mvc.file_watch_count() == 0

# ---- hot reload -------------------------------------------------------------------------------------------------

ui_dir = os.path.join(TMP, "ui")
os.makedirs(ui_dir)
ui_file = os.path.join(ui_dir, "phase6_ui.py")


def write_ui(text):
    with open(ui_file, "w") as f:
        f.write("import miyov as mv\n\ndef build(window):\n" + textwrap.indent(text, "    ") + "\n")
    # A distinct mtime, so the import system does not use a stale .pyc.
    st = os.stat(ui_file)
    os.utime(ui_file, (st.st_atime, st.st_mtime + write_ui.n))
    write_ui.n += 2


write_ui.n = 2
write_ui('mv.Label("Version 1")\nmv.Button("Go")')
sys.path.insert(0, ui_dir)
import phase6_ui  # noqa: E402

root.clear()
with win:
    phase6_ui.build(win)
win.update()
root.children[1].focus()
reloader = miyov.reload.hot_reload(win, phase6_ui)
assert reloader.watching and reloader.paths == [os.path.abspath(ui_file)]
write_ui('mv.Label("Version 2")\nmv.Button("Go")')
assert run_until(app, lambda: reloader.reloads >= 1, 5000), reloader.last_error
assert [c.text for c in root.children] == ["Version 2", "Go"]
assert win.focus is root.children[1]  # focus kept across the rebuild
# A broken edit keeps the app alive and reports it.
write_ui('raise RuntimeError("oops")')
assert run_until(app, lambda: reloader.failures >= 1, 5000)
assert "oops" in reloader.last_error and "Reload failed" in root.children[0].text
write_ui('mv.Label("Version 3")')
assert run_until(app, lambda: reloader.reloads >= 2, 5000), reloader.last_error
assert [c.text for c in root.children] == ["Version 3"]
reloader.stop()
assert mvc.file_watch_count() == 0
assert app.stats()["timers"] == 0

app.destroy()
print("phase 6 python: all checks passed")
