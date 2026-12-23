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

import miyov  # noqa: E402
import miyov.core as mvc  # noqa: E402
import miyov.reload  # noqa: E402
from miyov import Action, Animate, Easing, Key, Kind, Mod, Prop, Role, State  # noqa: E402


def nodes(win, role):
    return [n for n in win.a11y_nodes() if n["role"] == role]


def run_for(app, ms):
    app.add_timer(ms, 0, lambda: app.quit())
    app.run()


def run_until(app, cond, limit_ms=10000):
    start = time.monotonic()

    def tick():
        if cond() or (time.monotonic() - start) * 1000 > limit_ms:
            app.quit()

    timer = app.add_timer(10, 10, tick)
    app.run()
    app.remove_timer(timer)
    return cond()


app = miyov.App("phase6", chrome=miyov.Chrome.WIN11)
win = miyov.Window(app, "Phase 6", 900, 900)
root = win.root

# ---- widget pack 2 ------------------------------------------------------------------------

bar = root.add(Kind.TOOLBAR)
bar.set_accessible_label("Formatting")
bold = bar.add(Kind.BUTTON, "Bold")
italic = bar.add(Kind.BUTTON, "Italic")
bar.add(Kind.SEPARATOR)
wrap = bar.add(Kind.CHECKBOX, "Wrap")
after = root.add(Kind.BUTTON, "After")
win.update()
assert nodes(win, Role.TOOLBAR)[0]["label"] == "Formatting"
win.key(Key.TAB)
assert win.focus == bold
win.key(Key.RIGHT)
assert win.focus == italic
win.key(Key.END)
assert win.focus == wrap
win.key(Key.TAB)
assert win.focus == after
win.key(Key.TAB, Mod.SHIFT)
assert win.focus == wrap  # the toolbar remembers its item
for w in (bar, after):
    w.destroy()

status = root.add(Kind.STATUS_BAR, "Ready")
win.update()
st = nodes(win, Role.STATUS)[0]
assert st["value"] == "Ready", st
status.text = "Saved"
win.update()
assert nodes(win, Role.STATUS)[0]["value"] == "Saved"
status.destroy()

group = root.add(Kind.GROUP_BOX, "Network")
group.add(Kind.CHECKBOX, "Proxy")
card = root.add(Kind.CARD, "Storage")
card.add(Kind.LABEL, "12 GB free")
win.update()
labels = [n["label"] for n in nodes(win, Role.GROUP)]
assert "Network" in labels and "Storage" in labels, labels
group.destroy()
card.destroy()

acc = root.add(Kind.ACCORDION)
secs = [acc.add_section(t) for t in ("General", "Privacy", "About")]
secs[0].add(Kind.LABEL, "General settings")
win.update()
win.key(Key.TAB)
assert win.focus == secs[0]
win.key(Key.DOWN)
assert win.focus == secs[1]
win.key(Key.SPACE)
assert secs[1].value == 1.0
secs[0].value = 1
assert secs[1].value == 0.0  # one open at a time
node = [n for n in win.a11y_nodes() if n["label"] == "General"][0]
assert node["state"] & State.EXPANDED
acc.destroy()
app.advance_animations(1000)

link = root.add(Kind.HYPERLINK, "Website")
link.url = "https://example.org/"
win.update()
ln = nodes(win, Role.LINK)[0]
assert ln["label"] == "Website" and link.url == "https://example.org/"
win.key(Key.TAB)
win.key(Key.ENTER)
with open(URL_LOG) as f:
    assert f.read() == "https://example.org/\n"
clicked = []
link.on_activate(lambda w: clicked.append(1))
win.key(Key.ENTER)
assert clicked == [1]
link.destroy()

spin = root.add(Kind.SPINNER, "Loading")
win.update()
sp = nodes(win, Role.PROGRESS_BAR)[0]
assert sp["state"] & State.BUSY and sp["label"] == "Loading"
assert app.stats()["animations"] == 1
spin.value = 0
win.update()
assert app.stats()["timers"] == 0 and app.stats()["animations"] == 0
spin.destroy()

edit = root.add(Kind.TEXT_INPUT)
toast = root.add(Kind.TOAST)
undo = []
toast.on_activate(lambda w: undo.append(1))
closed = []
toast.on_close(lambda w: closed.append(1))
win.update()
edit.focus()
toast.set_action("Undo")
toast.show_toast("Message archived", 0)
win.update()
tn = nodes(win, Role.STATUS)[0]
assert tn["value"] == "Message archived"
assert win.focus == edit  # announced without moving focus
win.key(Key.F6)
assert win.focus == toast
win.key(Key.ENTER)
assert undo == [1] and win.focus == edit
app.advance_animations(1000)
assert closed == [1]
toast.show_toast("Offline", 0, urgent=True)
win.update()
assert nodes(win, Role.ALERT)[0]["value"] == "Offline"
toast.close()
app.advance_animations(1000)
toast.destroy()
edit.destroy()

combo = root.add(Kind.COMBO_BOX)
combo.set_accessible_label("Fruit")
for f in ("Apple", "Apricot", "Banana", "Blueberry"):
    combo.add_item(f)
win.update()
win.key(Key.TAB)
win.type_text("Ap")
assert combo.suggestion_count == 2
win.key(Key.DOWN)
assert win.a11y_focus()["label"] == "Apple"
win.key(Key.DOWN)
win.key(Key.ENTER)
assert combo.text == "Apricot" and combo.value == 1.0
combo.set_completion(miyov.Completion.CONTAINS)
combo.text = ""
win.update()
win.type_text("berry")
assert combo.suggestion_count == 1
win.key(Key.ESCAPE)
combo.destroy()

cal = root.add(Kind.CALENDAR)
cal.date = (2026, 3, 18)
app.locale = "en-US"
win.update()
cal.focus()
win.update()
assert win.a11y_focus()["label"] == "Wednesday, March 18, 2026", win.a11y_focus()
win.key(Key.RIGHT)
win.key(Key.PAGE_DOWN)
assert win.a11y_focus()["label"] == "Sunday, April 19, 2026", win.a11y_focus()
win.key(Key.ENTER)
assert cal.date == (2026, 4, 19)
assert cal.days == miyov.days_from_date(2026, 4, 19)
cal.destroy()

# ---- animations and transitions -------------------------------------------------------------

app.set_animations(miyov.Animations.ON)
btn = root.add(Kind.BUTTON, "Fade")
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
aid = app.animate(0, 10, 100, values.append, done.append, easing=Easing.LINEAR)
app.advance_animations(50)
app.advance_animations(100)
assert values and abs(values[0] - 5) < 0.5 and done == [10.0], (values, done)
assert not app.animation_running(aid)
assert abs(miyov.easing(Easing.IN_OUT, 0.5) - 0.5) < 1e-3

panel = root.add(Kind.COLUMN)
panel.add(Kind.LABEL, "Panel")
panel.set_transition(miyov.Transition.SLIDE_UP, 200, Easing.LINEAR)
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
panel.destroy_animated()
assert not panel.alive
app.advance_animations(300)
assert app.stats()["timers"] == 0
app.set_animations(miyov.Animations.OFF)
btn.animate(Animate.OPACITY, 1.0, 500)
assert btn.opacity == 1.0 and app.stats()["animations"] == 0
app.set_animations(miyov.Animations.SYSTEM)

# ---- theming ------------------------------------------------------------------------------------

base_accent = btn.theme_color("accent")
mvc.simulate_appearance({"accent": (0.8, 0.1, 0.4)})
sel = btn.theme_color("selection")
assert abs(sel[0] - 0.8) < 0.01 and abs(sel[2] - 0.4) < 0.01, sel
app.accent_color = "#1a9950"
sel = btn.theme_color("selection")
assert abs(sel[1] - 0x99 / 255) < 0.01, sel
app.accent_color = None
mvc.simulate_appearance(None)
app.follow_system = 0
assert btn.theme_color("accent") == base_accent
app.follow_system = miyov.Follow.ACCENT | miyov.Follow.REDUCED_MOTION
danger = app.create_style("danger")
danger.set_color("accent", (0.8, 0, 0)).set_number("control.radius", 10)
big = app.create_style("big", base="danger").set_font(size=20)
box = root.add(Kind.COLUMN)
inner = box.add(Kind.LABEL, "Styled")
box.style = big
assert box.style == "big"
assert inner.theme_number("control.radius") == 10 and inner.theme_number("font.size") == 20
assert app.style("danger").name == "danger" and app.style("nope") is None
try:
    app.create_style("danger")
    raise AssertionError("duplicate style")
except RuntimeError:
    pass
box.style = None
box.destroy()
btn.destroy()

# ---- reactive values and models -------------------------------------------------------------------

v = miyov.Signal(app, 3.0)
changes = []
v.on_change(lambda: changes.append(v.value))
lbl = root.add(Kind.LABEL)
lbl.bind(Prop.TEXT, v)
v.value = 7
win.update()
assert lbl.text == "7" and changes == [7.0], (lbl.text, changes)
lbl.destroy()

model = miyov.Model(app, ["Name", "Size"])
a = model.append("alpha.txt", 10)
b = model.append("beta.png", 2048)
c = model.insert(["gamma.md", "7"])
assert len(model) == 3 and model.row(b) == ["beta.png", "2048"]
events = []
model.subscribe(lambda change, row: events.append(change))
search = root.add(Kind.TEXT_INPUT)
query = miyov.Signal(app, "")
search.bind(Prop.TEXT, query)
model.set_filter(query)
lst = root.add(Kind.LIST_VIEW)
lst.set_size(300, 200)
lst.set_model(model)
table = root.add(Kind.TABLE)
table.set_size(400, 200)
table.set_model(model)
count = root.add(Kind.LABEL)
model.bind_count(count)
selected = []
lst.on_select(lambda w: selected.append(w.model_row))
win.update()
assert table.column_count == 2
assert [n["label"] for n in nodes(win, Role.LIST_ITEM)][:3] == ["alpha.txt", "beta.png", "gamma.md"]
assert count.text == "3"
lst.focus()
win.key(Key.DOWN)
win.key(Key.DOWN)
assert lst.model_row == b and selected[-1] == b
search.focus()
win.type_text("ta")
win.update()
assert model.visible == [b] and count.text == "1"
query.value = ""
model.sort(1, descending=True)
win.update()
assert model.visible == [b, a, c]
assert lst.model_row == b
model.set_cell(b, 0, "BETA.png")
win.update()
assert nodes(win, Role.LIST_ITEM)[0]["label"] == "BETA.png", [n["label"] for n in nodes(win, Role.LIST_ITEM)]
row = miyov.Signal(app, 0)
table.bind_model_row(row)
row.value = c
assert table.model_row == c
table.model_row = a
assert row.value == a
tree_model = miyov.Model(app, ["Name"])
docs = tree_model.append("Documents")
tree_model.insert(["report.pdf"], parent=docs)
tree = root.add(Kind.TREE_VIEW)
tree.set_size(300, 200)
tree.set_model(tree_model)
win.update()
assert [n["label"] for n in nodes(win, Role.TREE_ITEM)][0] == "Documents"
assert miyov.ModelChange.CELLS_CHANGED in events
model.destroy()
win.update()
assert app.stats()["models"] == 1
for w in (search, lst, table, count, tree):
    w.destroy()
tree_model.destroy()

# ---- localization ------------------------------------------------------------------------------------

assert miyov.format_number("de", 1234.5) == "1.234,5"
assert miyov.format_number("en", 1234.5, grouping=False) == "1234.5"
assert miyov.format_currency("en", 1234.5, "USD") == "$1,234.50"
assert miyov.format_percent("en", 0.25) == "25%"
assert miyov.parse_number("de", "1.234,5") == 1234.5 and miyov.parse_number("en", "x") is None
assert miyov.format_date("en", (2026, 3, 18), miyov.DateStyle.FULL) == "Wednesday, March 18, 2026"
assert miyov.format_date("de", miyov.days_from_date(2026, 3, 18), miyov.DateStyle.LONG) == "18. März 2026"
assert miyov.date_from_days(0) == (1970, 1, 1)
assert miyov.format_time("de", 15 * 3600 + 4 * 60) == "15:04"
assert miyov.plural_category("ru", 3) == miyov.Plural.FEW
assert miyov.locale_resolve("pt_PT.UTF-8") == "pt-PT"
assert miyov.locale_is_rtl("ar") and miyov.first_weekday("de") == 0
assert miyov.month_name("fr", 2) == "février" and miyov.weekday_name("en", 0) == "Monday"
app.load_po_data("de", textwrap.dedent('''\
    msgid ""
    msgstr "Plural-Forms: nplurals=2; plural=(n != 1);\\n"

    msgid "Open"
    msgstr "Öffnen"

    msgid "{n} file"
    msgid_plural "{n} files"
    msgstr[0] "{n} Datei"
    msgstr[1] "{n} Dateien"
    '''))
app.locale = "de-DE"
assert app.locale == "de"
assert app.language == "de-DE" and win.a11y_nodes()[0]["language"] == "de-DE"
assert app.tr("Open") == "Öffnen" and app.tr("Close") == "Close"
assert app.tr_plural("{n} file", "{n} files", 1234) == "1.234 Dateien"
app.add_plural_translation("ru", "{n} file", "{n} files", ["{n} файл", "{n} файла", "{n} файлов", "{n} файла"])
app.add_translation("fr", "Open", "Ouvrir")
opener = root.add(Kind.BUTTON)
opener.set_text_key("Open")
win.update()
assert opener.text == "Öffnen"
app.locale = "fr"
assert opener.text == "Ouvrir"
app.locale = "ru"
assert app.tr_plural("{n} file", "{n} files", 5) == "5 файлов"
try:
    app.load_po_data("de", 'msgid "a"\nmsgstr "b"\nmsgid oops\n')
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
    drawn.append((info["page"], info["preview"]))
    x, y, w, _ = info["content"]
    page.fill_rect(x, y, w, 30, (0.1, 0.2, 0.7))
    tw, th = page.draw_text(f"Page {info['page'] + 1} of {info['page_count']}", x, y + 40, size=14)
    assert tw > 20 and th > 10


results = []
pdf = os.path.join(TMP, "report.pdf")
app.print(draw_page, 3, title="Report", output_file=pdf, dpi=72, on_done=results.append)
assert run_until(app, lambda: results)
assert results == [0], results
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
pw.key(Key.PAGE_DOWN)
assert page_label(pw) == ["Page 2 of 2"], page_label(pw)
pw.key(Key.P, Mod.CTRL)
assert run_until(app, lambda: results)
assert results == [0] and os.path.getsize(pdf2) > 100
results.clear()
pw = app.print_preview(win, draw_page, 1, on_done=results.append)
pw.update()
pw.key(Key.ESCAPE)
run_for(app, 30)
assert len(results) == 1 and results[0] != 0, results  # cancelled

# ---- inspector ---------------------------------------------------------------------------------------------

col = root.add(Kind.COLUMN)
save = col.add(Kind.BUTTON, "Save")
win.update()
iw = app.inspector_open(win)
iw.update()
assert any(n["role"] == Role.TREE for n in iw.a11y_nodes())
app.inspector_select(save)
iw.update()
assert app.inspector_selected == save
props = [n["label"] + n["value"] for n in iw.a11y_nodes() if "Bounds:" in n["label"] + n["value"]]
assert props and "Text: Save" in props[0], props
assert app.inspector_close() and not app.inspector_close()
app.set_inspector_shortcut(True)
win.key(Key.I, Mod.CTRL | Mod.SHIFT)
assert app.inspector_close()
col.destroy()

# ---- miyov.core: appearance, links, file watching, print jobs ------------------------------------------------

ap = mvc.appearance()
assert ap["accent"] is None and ap["color_scheme"] == mvc.ColorScheme.NO_PREFERENCE  # MIYOV_APPEARANCE=off
seen = []
wid = mvc.watch_appearance(seen.append)
mvc.simulate_appearance({"color_scheme": mvc.ColorScheme.DARK, "reduced_motion": True})
assert seen and seen[-1]["color_scheme"] == mvc.ColorScheme.DARK and seen[-1]["reduced_motion"]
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
        f.write("import miyov\n\ndef build(root):\n" + textwrap.indent(text, "    ") + "\n")
    # A distinct mtime, so the import system does not use a stale .pyc.
    st = os.stat(ui_file)
    os.utime(ui_file, (st.st_atime, st.st_mtime + write_ui.n))
    write_ui.n += 2


write_ui.n = 2
write_ui('root.add(miyov.Kind.LABEL, "Version 1")\nroot.add(miyov.Kind.BUTTON, "Go")')
sys.path.insert(0, ui_dir)
import phase6_ui  # noqa: E402

for child in root.children:
    child.destroy()
phase6_ui.build(root)
win.update()
root.children[1].focus()
reloader = miyov.reload.hot_reload(app, win, phase6_ui)
assert reloader.watching and reloader.paths == [os.path.abspath(ui_file)]
write_ui('root.add(miyov.Kind.LABEL, "Version 2")\nroot.add(miyov.Kind.BUTTON, "Go")')
assert run_until(app, lambda: reloader.reloads >= 1, 5000), reloader.last_error
assert [c.text for c in root.children] == ["Version 2", "Go"]
assert win.focus == root.children[1]  # focus kept across the rebuild
# A broken edit keeps the app alive and reports it.
write_ui('raise RuntimeError("oops")')
assert run_until(app, lambda: reloader.failures >= 1, 5000)
assert "oops" in reloader.last_error and "Reload failed" in root.children[0].text
write_ui('root.add(miyov.Kind.LABEL, "Version 3")')
assert run_until(app, lambda: reloader.reloads >= 2, 5000), reloader.last_error
assert [c.text for c in root.children] == ["Version 3"]
reloader.stop()
assert mvc.file_watch_count() == 0
assert app.stats()["timers"] == 0

app.destroy()
print("phase 6 python: all checks passed")
