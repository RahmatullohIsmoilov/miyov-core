# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""Framework mode from Python: `with` nesting, every widget class, signals,
styles and callbacks, driven by the keyboard with the screen-reader view
checked, as test_widget_pack.cpp does in C++; App.run() and
App.run_async(). Runs on the headless window backend.

Usage: test_bindings.py <build/bindings/python>
"""

import asyncio
import datetime
import gc
import os
import socket
import sys
import threading
import time
import weakref

sys.path.insert(0, sys.argv[1])
os.environ.setdefault("MIYOV_WINDOW_BACKEND", "headless")
os.environ.setdefault("MIYOV_RENDER_BACKEND", "software")

import miyov as mv  # noqa: E402
import miyov.core as mvc  # noqa: E402
from miyov import Key, Mod, Role, State  # noqa: E402

assert mv.api_version() == mvc.api_version()
assert mv.__version__ == mv.api_version_string()
missing = [name for name in mv.__all__ + mvc.__all__ if not hasattr(mv, name) and not hasattr(mvc, name)]
assert not missing, missing


def expect(error, fn, *args, **kwargs):
    try:
        fn(*args, **kwargs)
    except error as e:
        return str(e)
    raise AssertionError(f"expected {error.__name__}")


def nodes(win, role):
    return [n for n in win.a11y_nodes() if n["role"] == role]


def focus_label(win):
    f = win.a11y_focus()
    return f["label"] if f else None


# ---- widgets need a place ----
assert "create an App first" in expect(RuntimeError, mv.Window)
app = mv.App("test_bindings", chrome=mv.Chrome.WIN11)
assert mv.current_app() is app
assert "with mv.Window" in expect(RuntimeError, mv.Button, "lost")

events = []
with mv.Window("Bindings", 900, 900) as win:
    with mv.MenuBar() as bar:
        with mv.Menu("&File") as file_menu:
            new = mv.MenuItem("&New", lambda: events.append("new"), shortcut="Ctrl+N")
            mv.MenuSeparator()
            mv.MenuItem("&Quit", lambda: events.append("quit"), shortcut="Ctrl+Q")
            wrap = mv.MenuItem("&Wrap", shortcut="Ctrl+Shift+W", on_change=lambda on: events.append(("wrap", on)))
            expect(TypeError, mv.Button, "not in a menu")
        expect(TypeError, mv.Button, "not in a menu bar")
    with mv.TabView(accessible_label="Settings") as tabs:
        with mv.Tab("General") as general:
            spin = mv.NumberInput(maximum=65535, accessible_label="Port",
                                  on_change=lambda value: events.append(("spin", value)))
        with mv.Tab("Network") as network:
            mv.Checkbox("Proxy")
    progress = mv.ProgressBar(text="Upload")
    tree = mv.TreeView()
    # A cell callback runs with the GIL re-acquired while the C++ side paints
    # and publishes with it released.
    table = mv.Table(["Name", mv.TableColumn("Size", 80)], count=1000,
                     text=lambda row, column: f"file{row}" if column == 0 else f"{row * 2} KB")
    area = mv.TextArea()
    date = mv.DatePicker(datetime.date(2026, 12, 15), accessible_label="Due")
    color = mv.ColorPicker((1.0, 0.0, 0.0), on_change=events.append)
    with mv.Splitter(style=mv.Style(width=400, height=120)) as split:
        mv.ListView(count=50, text=lambda i: f"Row {i}")
        mv.TextArea()
    image = mv.Image(bytes([255, 0, 0, 255]) * (8 * 8), 8, 8, text="Logo")
assert expect(RuntimeError, mv.Label, "outside again")
win.update()
root = win.root
assert root.children[0] is bar and bar.children == [file_menu]
assert tabs.parent is root and spin.parent is general and spin.window is win

# ---- menus ----
win.key_event(Key.LEFT_ALT, True, Mod.ALT)
win.press("Alt+F")
win.key_event(Key.LEFT_ALT, False)
win.update()
assert file_menu.is_open
assert focus_label(win) == "New", focus_label(win)
f = win.a11y_focus()
assert f["role"] == Role.MENU_ITEM and f["shortcut"] == "Ctrl+N", f
win.press("Down")
assert focus_label(win) == "Quit"
win.press("Enter")
assert not file_menu.is_open and events[-1] == "quit", events
win.press("Ctrl+N")
assert events[-1] == "new", events
win.press("Ctrl+Shift+W")
assert events[-1] == ("wrap", True) and wrap.checked, events
wrap.checked = False
assert not wrap.checked
new.enabled = False
win.press("Ctrl+N")
assert events[-1] == ("wrap", True), events
for bad in ("Ctrl+Bogus", "Hyper+S", ""):
    expect(ValueError, win.shortcut, bad, print)
saves = []
save = win.shortcut("Ctrl+S", lambda: saves.append(1))
assert win.press("Ctrl+S") and saves == [1]
save.cancel()
assert not win.press("Ctrl+S") and saves == [1]

# ---- tabs and the number input ----
win.focus_next()
assert win.focus is tabs
assert focus_label(win) == "General"
win.press("Tab")
assert win.focus is spin
win.press("Up")
win.press("Page Up")
assert spin.value == 11.0, spin.value
assert spin.a11y()["role"] == Role.SPIN_BUTTON and spin.a11y()["value"] == "11"
win.type_text("8080")
win.press("Enter")
assert spin.value == 8080.0
assert ("spin", 8080.0) in events
win.press("Ctrl+Page Down")
assert tabs.current == 1 and network.visible and not general.visible
tab_nodes = nodes(win, Role.TAB)
assert [n["label"] for n in tab_nodes] == ["General", "Network"]
assert tab_nodes[1]["state"] & State.SELECTED

progress.value = 30
assert progress.a11y()["value"] == "30%"

# ---- tree, table, text ----
docs = tree.add("Documents")
tree.add("a.txt", parent=docs)
tree.add("Music")
assert len(tree) == 3 and tree.text(docs) == "Documents" and tree.selected is None
win.update()
tree.focus()
win.press("Down")
assert tree.selected == docs
win.press("Right")
assert tree.is_expanded(docs)
win.press("Down")
f = win.a11y_focus()
assert f["role"] == Role.TREE_ITEM and f["label"] == "a.txt" and f["level"] == 2, f

table.focus()
win.press("Down")
win.press("Right")
f = win.a11y_focus()
assert f["role"] == Role.CELL and f["label"] == "0 KB" and f["column_index"] == 1, f
assert table.selected == 0 and table.current_column == 1
assert len(nodes(win, Role.ROW)) < 60  # virtualized

area.focus()
win.type_text("one")
win.press("Enter")
win.type_text("two")
assert area.text == "one\ntwo"
win.press("Ctrl+Z")
assert area.text != "one\ntwo"

# ---- date and color ----
assert date.a11y()["value"] == "2026-12-15"
date.focus()
win.press("F4")
assert date.is_open
assert focus_label(win) == "Tuesday 15 December 2026"
win.press("Right")
win.press("Enter")
assert date.date == datetime.date(2026, 12, 16)
assert color.color == "#ff0000" and color.a11y()["value"] == "#FF0000"
win.a11y_action(color.a11y()["id"], mv.Action.SET_VALUE, "Blue")
assert color.a11y()["value"] == "Blue #3366FF" and events[-1] == "#3366ff"
expect(ValueError, setattr, color, "color", "red")

# ---- splitter and image ----
split.focus()
before = split.position
win.press("Right")
assert split.position == before + 10
assert image.frame[2] == 8.0 and image.a11y()["role"] == Role.IMAGE and image.a11y()["label"] == "Logo"

# ---- the other inputs, and signals: two-way for inputs ----
name = mv.Signal("Ada")
on = mv.Signal(True)
volume = mv.Signal(50)
got = []
with win, mv.Column() as form:
    entry = mv.TextInput(name, placeholder="Name", on_change=got.append,
                         on_submit=lambda text: got.append(("submit", text)))
    hello = mv.Label(name.map(lambda n: f"Hello {n}"))
    check = mv.Checkbox("On", on, on_change=got.append)
    switch = mv.Toggle("Also on", on)
    slider = mv.Slider(volume, on_change=got.append)
    both = mv.Label(mv.computed(lambda: f"{name.value} {volume.value:.0f}", name, volume))
    drop = mv.Dropdown(["a", "b"], selected=1, on_change=got.append)
    radio = mv.RadioGroup(["x", "y"], on_change=got.append)
    details = mv.Label("details", visible=on)
    rows = mv.ListView(["r0", "r1"], on_change=got.append, on_activate=lambda i: got.append(("open", i)))
win.update()
assert entry.text == "Ada" and hello.text == "Hello Ada" and both.text == "Ada 50"
entry.focus()
win.press("End")
win.type_text("!")
win.press("Enter")
assert name.value == "Ada!" and hello.text == "Hello Ada!" and got == ["Ada!", ("submit", "Ada!")], got
entry.text = "Bob"  # input widgets hand it on to their signal
assert name.value == "Bob" and both.text == "Bob 50"
hello.text = "Own text"  # others stop following
name.value = "Eve"
assert hello.text == "Own text" and entry.text == "Eve"
check.focus()
win.press("Space")
assert on.value is False and not switch.checked and not details.visible and got[-1] is False
got.clear()
volume.value = 75
assert slider.value == 75.0 and both.text == "Eve 75" and got == [75.0]
assert drop.selected == 1 and radio.selected is None
radio.selected = 0
assert got[-1] == 0
drop.selected = None
assert drop.selected is None and got[-1] is None
drop.items = ["one", "two", "three"]
assert drop.items == ["one", "two", "three"]
rows.focus()
win.press("Down")
win.press("Down")
win.press("Enter")
assert rows.selected == 1 and got[-1] == ("open", 1)
rows.set_items(["only"])
win.update()
check.on_change = None
check.checked = True
assert on.value is True and got[-1] == ("open", 1)

# ---- options and styles ----
expect(TypeError, mv.Button, "x", parent=form, colour="red")
form.children[-1].destroy()
app.define_style("danger", mv.Style(accent="#cc0000", corner_radius=10, width=90))
with form:
    styled = mv.Button("Delete", style="danger", tooltip="For ever")
    wide = mv.Button("Wide", style=[mv.Style(base="danger", height=40), mv.LayoutStyle(width=200)])
    plain = mv.Button("Plain")
win.update()
assert styled.frame[2] == 90 and wide.frame[2:] == (200, 40), (styled.frame, wide.frame)
assert styled.theme_number("control.radius") == 10 == wide.theme_number("control.radius")
assert abs(styled.theme_color("accent")[0] - 0.8) < 0.01 and plain.theme_color("accent")[2] > 0.5
styled.style = None
win.update()
assert styled.frame[2] != 90 and styled.theme_color("accent") == plain.theme_color("accent")
expect(ValueError, setattr, styled, "style", "no such style")
expect(ValueError, mv.Label, "x", parent=form, style=mv.Style(width="wide"))
assert (mv.Style(width=1, gap=2) | mv.Style(width=3)) == mv.Style(width=3, gap=2)
assert styled.tooltip == "For ever" and styled.a11y()["description"] == "For ever" and styled.children == []
styled.tooltip = None
assert styled.tooltip is None

# ---- a composite widget is a class ----


class Field(mv.Row):
    def __init__(self, caption, **options):
        super().__init__(style=mv.Style(gap=8), **options)
        with self:
            mv.Label(caption)
            self.input = mv.TextInput(accessible_label=caption)


with form:
    field = Field("City", visible=on)
assert isinstance(root.children[-1].children[-1], Field) and field.input.parent is field
field.destroy()

# ---- destroyed widgets raise instead of crashing, and nothing is kept ----
button = mv.Button("Save", lambda: None, parent=root)
gone = weakref.ref(button)
callbacks = app._native.callback_count
button.destroy()
assert not button.alive and "destroyed" in repr(button)
expect(RuntimeError, lambda: button.text)
del button
app.step()
gc.collect()
assert gone() is None
assert app._native.callback_count < callbacks
temporary = mv.Signal(1)
gone = weakref.ref(temporary)
temporary.map(str)
del temporary
gc.collect()
assert gone() is None

# ---- an exception in a callback reaches the caller ----
boom = mv.Button("Boom", lambda: 1 / 0, parent=root)
boom.focus()
expect(ZeroDivisionError, win.press, "Enter")

# ---- App.run releases the GIL, and timers and other threads work ----
order = []
ticks = []
app.after(60, lambda: app.quit(7))
app.after(5, lambda: order.append("after"))
every = app.every(10, lambda: ticks.append(1))
cancelled = app.after(20, lambda: order.append("cancelled"))
cancelled.cancel()
worker = threading.Thread(target=lambda: [app.post(order.append, i) for i in range(3)])
worker.start()
assert app.run() == 7
worker.join()
every.cancel()
assert not every.active and len(ticks) >= 2
assert sorted(map(str, order)) == ["0", "1", "2", "after"], order

async def sleeper():
    pass


expect(RuntimeError, lambda: setattr(boom, "on_click", sleeper) or win.press("Enter"))

# ---- animations need no GIL: busy Python threads do not slow them down ----
stop = False


def busy():
    x = 0
    while not stop:
        x = (x * 31 + 7) % 1000003


threads = [threading.Thread(target=busy) for _ in range(2)]
for t in threads:
    t.start()
app.set_animations(mv.Animations.ON)
win.update()
win.reset_frame_stats()
boom.animate(mv.Animate.OPACITY, 0.2, 500, mv.Easing.LINEAR)
app.after(520, app.quit)
app.run()
stop = True
for t in threads:
    t.join()
app.set_animations(mv.Animations.SYSTEM)
assert win.frame_stats.frames >= 20, win.frame_stats  # 31 without any delay
print("animation frames in 500 ms next to busy threads:", win.frame_stats.frames)

# ---- asyncio: tasks, sockets, threads and async callbacks in the UI thread ----
left, right = socket.socketpair()
log = []


async def reply():
    loop = asyncio.get_running_loop()
    reader, writer = await asyncio.open_connection(sock=left)
    log.append(await reader.readexactly(4))
    log.append(await loop.run_in_executor(None, lambda: threading.current_thread() is not threading.main_thread()))
    log.append(threading.current_thread() is threading.main_thread())
    writer.close()
    app.quit(3)


async def background():
    try:
        await asyncio.sleep(3600)
    finally:
        log.append("cancelled")


boom.on_click = reply
app.after(10, lambda: win.press("Enter"))
threading.Timer(0.1, lambda: right.sendall(b"ping")).start()
assert app.run_async(background()) == 3
right.close()
assert log == [b"ping", True, True, "cancelled"], log


async def failing():
    await asyncio.sleep(0)
    raise KeyError("async")


boom.on_click = failing
app.after(1, lambda: win.press("Enter"))
expect(KeyError, app.run_async)


async def bad_main():
    raise LookupError("main")


expect(LookupError, app.run_async, bad_main())


# An idle asyncio app sleeps: no polling. (CPU time of the whole process,
# the helper thread included.)
async def idle():
    before = time.process_time()
    await asyncio.sleep(0.5)
    log.append(time.process_time() - before)
    app.quit()


app.run_async(idle())
assert log[-1] < 0.05, log[-1]

app.destroy()
expect(RuntimeError, lambda: win.root)
expect(RuntimeError, mv.Window)
print("python framework mode: all checks passed, ABI", mv.__version__)
