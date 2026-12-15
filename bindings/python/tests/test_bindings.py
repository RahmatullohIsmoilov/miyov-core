# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
"""Framework mode from Python: the Phase 4 widget pack driven by the
keyboard, with the screen-reader view checked, as test_widget_pack.cpp does
in C++. Runs on the headless window backend.

Usage: test_bindings.py <build/bindings/python>
"""

import os
import sys
import threading

sys.path.insert(0, sys.argv[1])
os.environ.setdefault("VEXEL_WINDOW_BACKEND", "headless")
os.environ.setdefault("VEXEL_RENDER_BACKEND", "software")

import vexel  # noqa: E402
import vexel.core as vxc  # noqa: E402
from vexel import Key, Kind, Mod, Role, State  # noqa: E402

assert vexel.api_version() == vxc.api_version()
assert vexel.__version__ == vexel.api_version_string()


def nodes(win, role):
    return [n for n in win.a11y_nodes() if n["role"] == role]


def focus_label(win):
    f = win.a11y_focus()
    return f["label"] if f else None


app = vexel.App("test_bindings", chrome=vexel.Chrome.WIN11)
win = vexel.Window(app, "Bindings", 900, 900)
root = win.root
events = []

# MenuBar + Menu: Alt+mnemonic, arrows, Enter, shortcuts.
bar = root.add(Kind.MENU_BAR)
file_menu = bar.add_menu("&File")
i_new = file_menu.add_menu_item("&New", Key.N, Mod.CTRL)
file_menu.add_separator()
i_quit = file_menu.add_menu_item("&Quit", Key.Q, Mod.CTRL)
file_menu.on_activate(lambda m: events.append(("file", int(m.value))))

# TabView with pages.
tabs = root.add(Kind.TAB_VIEW, "Settings")
general = tabs.add_page("General")
network = tabs.add_page("Network")
spin = general.add(Kind.NUMBER_INPUT, "Port")
spin.set_range(0, 65535, 1)
spin.on_change(lambda w: events.append(("spin", w.value)))
network.add(Kind.CHECKBOX, "Proxy")

# Remaining pack widgets.
progress = root.add(Kind.PROGRESS_BAR, "Upload")
tree = root.add(Kind.TREE_VIEW, "Files")
table = root.add(Kind.TABLE, "Table")
area = root.add(Kind.TEXT_AREA)
date = root.add(Kind.DATE_PICKER, "Due")
color = root.add(Kind.COLOR_PICKER, "Color")
split = root.add(Kind.SPLITTER, "Panes")
image = root.add(Kind.IMAGE, "Logo")
win.update()

# Menus.
win.key_event(Key.LEFT_ALT, True, Mod.ALT)
win.key(Key.F, Mod.ALT)
win.key_event(Key.LEFT_ALT, False, 0)
win.update()
assert file_menu.is_open
assert focus_label(win) == "New", focus_label(win)
f = win.a11y_focus()
assert f["role"] == Role.MENU_ITEM and f["shortcut"] == "Ctrl+N", f
win.key(Key.DOWN)
assert focus_label(win) == "Quit"
win.key(Key.ENTER)
assert not file_menu.is_open
assert events[-1] == ("file", i_quit), events
win.key(Key.N, Mod.CTRL)
assert events[-1] == ("file", i_new), events

# Tabs and the spin box.
win.focus_next()
assert win.focus == tabs
assert focus_label(win) == "General"
win.key(Key.TAB)
assert win.focus == spin
win.key(Key.UP)
win.key(Key.PAGE_UP)
assert spin.value == 11.0, spin.value
assert spin.a11y()["role"] == Role.SPIN_BUTTON
assert spin.a11y()["value"] == "11"
win.type_text("8080")
win.key(Key.ENTER)
assert spin.value == 8080.0
assert ("spin", 8080.0) in events
win.key(Key.PAGE_DOWN, Mod.CTRL)
assert tabs.value == 1.0
assert network.visible and not general.visible
tab_nodes = nodes(win, Role.TAB)
assert [n["label"] for n in tab_nodes] == ["General", "Network"]
assert tab_nodes[1]["state"] & State.SELECTED

# Progress bar.
progress.value = 30
assert progress.a11y()["value"] == "30%"

# Tree view.
docs = tree.add_node(0, "Documents")
tree.add_node(docs, "a.txt")
tree.add_node(0, "Music")
win.update()
tree.focus()
win.key(Key.DOWN)
win.key(Key.RIGHT)
assert tree.is_expanded(docs)
win.key(Key.DOWN)
f = win.a11y_focus()
assert f["role"] == Role.TREE_ITEM and f["label"] == "a.txt" and f["level"] == 2, f

# Table with a Python cell callback (called with the GIL re-acquired while
# the C++ side paints and publishes with it released).
table.add_column("Name")
table.add_column("Size", 80)
table.set_table_source(1000, lambda r, c: f"file{r}" if c == 0 else f"{r * 2} KB")
win.update()
table.focus()
win.key(Key.DOWN)
win.key(Key.RIGHT)
f = win.a11y_focus()
assert f["role"] == Role.CELL and f["label"] == "0 KB" and f["column_index"] == 1, f
assert len(nodes(win, Role.ROW)) < 60  # virtualized

# Text area: multi-line, undo.
area.focus()
win.type_text("one")
win.key(Key.ENTER)
win.type_text("two")
assert area.text == "one\ntwo"
win.key(Key.Z, Mod.CTRL)
assert area.text != "one\ntwo"

# Date and color pickers.
date.date = (2026, 12, 15)
assert date.a11y()["value"] == "2026-12-15"
date.focus()
win.key(Key.F4)
assert date.is_open
assert focus_label(win) == "Tuesday 15 December 2026"
win.key(Key.RIGHT)
win.key(Key.ENTER)
assert date.date == (2026, 12, 16)
color.color = (1.0, 0.0, 0.0)
assert color.a11y()["value"] == "#FF0000"
win.a11y_action(color.a11y()["id"], vexel.Action.SET_VALUE, "Blue")
assert color.a11y()["value"] == "Blue #3366FF"

# Splitter and image.
left = split.add(Kind.LIST_VIEW)
split.add(Kind.TEXT_AREA)
split.set_size(400, 120)
left.set_list_source(50, lambda i: f"Row {i}")
win.update()
split.focus()
before = split.value
win.key(Key.RIGHT)
assert split.value == before + 10
image.set_pixels(bytes([255, 0, 0, 255]) * (8 * 8), 8, 8)
win.update()
assert image.frame[2] == 8.0
assert image.a11y()["role"] == Role.IMAGE

# Tooltip: keyboard focus shows it; it is the button's description.
button = root.add(Kind.BUTTON, "Save")
button.set_tooltip("Save the file")
win.update()
assert button.a11y()["description"] == "Save the file"
button.focus()
tip = button.children[0]
assert tip.kind == Kind.TOOLTIP

# Destroyed widgets raise instead of crashing.
button.destroy()
try:
    button.text
except RuntimeError:
    pass
else:
    raise AssertionError("expected RuntimeError")
assert not tip.alive

# An exception in a callback reaches the caller.
boom = root.add(Kind.BUTTON, "Boom")
boom.on_activate(lambda w: 1 / 0)
boom.focus()
try:
    win.key(Key.ENTER)
except ZeroDivisionError:
    pass
else:
    raise AssertionError("expected ZeroDivisionError")

# App.run releases the GIL: another Python thread runs meanwhile, and a
# timer quits the loop.
ticks = []
worker = threading.Thread(target=lambda: ticks.extend(range(1000)))
app.add_timer(50, 0, lambda: app.quit(7))
worker.start()
assert app.run() == 7
worker.join()
assert len(ticks) == 1000

app.destroy()
try:
    win.root
except RuntimeError:
    pass
else:
    raise AssertionError("expected RuntimeError after App.destroy()")

print("python framework mode: 12 pack widgets OK, ABI", vexel.__version__)
