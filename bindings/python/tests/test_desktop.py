# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""Phase 5 from Python, on the headless window backend:

miyov.core (Library mode): owned windows, drops from "outside", a drag
between two windows, loop_post from another thread, callback errors,
dialogs / tray / notifications with no desktop services (Linux), tray
events (Windows).

miyov (Framework mode): reparenting, pop-out and dock, widget drag and
drop with the keyboard and files dropped from the OS, the built-in
dialogs driven by keys.

Usage: test_desktop.py <build/bindings/python>
"""

import os
import sys
import tempfile
import threading

sys.path.insert(0, sys.argv[1])
os.environ.setdefault("MIYOV_WINDOW_BACKEND", "headless")
os.environ.setdefault("MIYOV_RENDER_BACKEND", "software")
if sys.platform.startswith("linux"):
    # No session bus and no dialog helper: every service reports, nothing hangs.
    os.environ.pop("DBUS_SESSION_BUS_ADDRESS", None)
    os.environ["XDG_RUNTIME_DIR"] = "/nonexistent-miyov-python-test"
# No native dialog may open (nobody would answer it): they all report UNSUPPORTED.
os.environ["MIYOV_DIALOG_BACKEND"] = "none"

import miyov as mv  # noqa: E402
import miyov.core as mvc  # noqa: E402
from miyov import DragData  # noqa: E402

DragAction = mvc.DragAction
DragFormat = mvc.DragFormat
EventType = mvc.EventType


def pump(until=lambda: False, rounds=200):
    for _ in range(rounds):
        if until():
            return True
        mvc.wait_events(10)
    return until()


# ---- miyov.core ---------------------------------------------------------------------------

main = mvc.Window("Main", 320, 240)
assert mvc.backend_name() == "headless", mvc.backend_name()
tool = mvc.Window("Tool", 200, 100, owner=main)
assert tool.is_owned_by(main) and tool.has_owner
tool.set_owner(None)
assert not tool.has_owner
tool.set_owner(main)
assert tool.is_owned_by(main)

# Drops from outside: answer COPY, read text and files.
events = []


def on_main(e):
    events.append(e)
    if e.type in (EventType.DRAG_ENTER, EventType.DRAG_OVER):
        main.set_drop_action(DragAction.COPY)


main.on_event(on_main)
main.set_drop_target(DragFormat.TEXT | DragFormat.FILES)
main.simulate_drop(EventType.DRAG_ENTER, 10, 20, text="hello", files=["/tmp/a b.txt", "/tmp/c.png"],
                   actions=DragAction.COPY | DragAction.MOVE)
mvc.poll_events()
main.simulate_drop(EventType.DRAG_OVER, 30, 40)
mvc.poll_events()
main.simulate_drop(EventType.DROP, 30, 40, text="hello", files=["/tmp/a b.txt", "/tmp/c.png"])
mvc.poll_events()
types = [e.type for e in events if e.type >= EventType.DRAG_ENTER]
assert types == [EventType.DRAG_ENTER, EventType.DRAG_OVER, EventType.DROP], types
drop = [e for e in events if e.type == EventType.DROP][0]
assert drop.action == DragAction.COPY and not drop.from_self and drop.x == 30, drop
assert main.drop_text() == "hello"
assert main.drop_files() == ["/tmp/a b.txt", "/tmp/c.png"], main.drop_files()

# A drag between the two windows of this process.
tool_events = []


def on_tool(e):
    tool_events.append(e)
    if e.type in (EventType.DRAG_ENTER, EventType.DRAG_OVER):
        tool.set_drop_action(DragAction.MOVE)


tool.on_event(on_tool)
tool.set_drop_target(DragFormat.TEXT)
events.clear()
main.start_drag(text="moved text", actions=DragAction.COPY | DragAction.MOVE)
tool.simulate_drop(EventType.DRAG_ENTER, 5, 5)
mvc.poll_events()
enter = [e for e in tool_events if e.type == EventType.DRAG_ENTER][0]
assert enter.from_self and enter.formats == DragFormat.TEXT, enter
tool.simulate_drop(EventType.DROP, 5, 5)
mvc.poll_events()
assert tool.drop_text() == "moved text"
finished = [e for e in events if e.type == EventType.DRAG_FINISHED]
assert finished and finished[0].action == DragAction.MOVE, finished

# loop_post from another thread runs on this one.
ran = []
t = threading.Thread(target=lambda: mvc.loop_post(lambda: ran.append(threading.get_ident())))
t.start()
t.join()
assert pump(lambda: bool(ran))
assert ran == [threading.get_ident()]

# An exception in a callback comes back from the poll that ran it.
main.on_event(lambda e: 1 / 0)
main.simulate_drop(EventType.DRAG_ENTER, 1, 1, text="x")
try:
    mvc.poll_events()
    raise AssertionError("expected ZeroDivisionError")
except ZeroDivisionError:
    pass
main.on_event(None)
mvc.poll_events()

# Desktop services.
mvc.set_app_info("dev.miyovui.PythonTest", "Python Test")
icon = bytes([0x20, 0x90, 0xE0, 0xFF]) * (16 * 16)
results = []
mvc.file_dialog(results.append, kind=mvc.FileDialog.OPEN, title="Open", filters=[("Text", "*.txt")],
                multiple=True, parent=main)
mvc.message_box(results.append, "Hello", title="Python", buttons=mvc.MessageButtons.YES_NO)
assert mvc.dialog_pending_count() == 2
assert pump(lambda: len(results) == 2)
assert mvc.dialog_pending_count() == 0
note = []
nid = mvc.notify("Hi", "from Python", actions=["Open"], callback=note.append, icon=icon, icon_width=16,
                 icon_height=16)
assert nid != 0
assert all(r.status == mvc.Result.ERROR_UNSUPPORTED and r.backend == "none" for r in results), results
if sys.platform.startswith("linux"):
    try:
        mvc.Tray(icon, 16, 16, "tray")
        raise AssertionError("no session bus: no tray")
    except ValueError:
        pass
    assert pump(lambda: bool(note))
    assert note[0].type == mvc.NotificationEventType.FAILED and note[0].id == nid, note
elif sys.platform == "win32":
    tray_events = []
    tray = mvc.Tray(icon, 16, 16, "MiyovUI Python test", tray_events.append)
    tray.set_menu([mvc.TrayMenuItem(1, "&Open"), mvc.TrayMenuItem(2, None), mvc.TrayMenuItem(3, "&Quit")])
    tray.simulate(mvc.TrayEventType.ACTIVATE)
    tray.simulate(mvc.TrayEventType.MENU_ITEM, 3)
    assert pump(lambda: len([e for e in tray_events if e.type != mvc.TrayEventType.STATUS]) >= 2), tray_events
    assert mvc.tray_count() == 1
    tray.destroy()
    assert mvc.tray_count() == 0
    mvc.close_notification(nid)
    pump(rounds=50)
tool.destroy()
main.destroy()
mvc.poll_events()

# ---- miyov (Framework mode) ---------------------------------------------------------------

app = mv.App("test_desktop", chrome=mv.Chrome.WIN11)
clicks = []
with mv.Window("One", 480, 360) as w1:
    with mv.Column(accessible_label="Inspector") as panel:
        button = mv.Button("Apply", lambda: clicks.append(1))
w2 = mv.Window("Two", 480, 360)
assert app.windows == [w1, w2]
w2.owner = w1
assert w2.owner is w1
w2.owner = None
assert w2.owner is None

w1.update()
panel.move_to(w2.root)
assert panel.window is w2 and button.window is w2
w2.update()
x, y, bw, bh = button.frame
w2.click(x + bw / 2, y + bh / 2)
assert clicks == [1]
panel.move_to(w1.root, 0)
assert w1.root.children[0] is panel

docks = []
panel.on_dock = docks.append
pw = panel.pop_out("Inspector", 300, 200)
assert len(app.windows) == 3 and panel.popout_window is pw and pw.owner is w1
assert docks == [True]
panel.dock()
assert panel.popout_window is None and len(app.windows) == 2
pw = panel.pop_out()
pw.close()  # the close button docks it
assert panel.window is w1 and docks == [True, False, True, False], docks
# The App freed the docked pop-out: its wrapper says so instead of crashing.
assert not pw.is_open
pw.update()  # a no-op once closed
try:
    pw.root
    raise AssertionError("a freed pop-out window was usable")
except RuntimeError as e:
    assert "closed" in str(e), e

# Widget drag and drop: keyboard, and files from the OS.
with w1:
    source = mv.Button("Drag me")
    with mv.Column(accessible_label="Files") as files_zone:
        mv.Label("Files here")
with w2, mv.Column(accessible_label="Drop zone") as zone:
    mv.Label("Drop here")
ended = []
source.set_drag_source(lambda: DragData("dragged"), ended.append)
got = []


def on_zone(e):
    got.append(e)
    return DragAction.COPY


zone.set_drop_target(DragFormat.TEXT, on_zone)
files_zone.set_drop_target(DragFormat.FILES, on_zone)
w1.update()
w2.update()
source.focus()
w1.press("Ctrl+Shift+D")
assert app.drag_active
assert w2.drop_highlight is zone
w1.press("Enter")
assert not app.drag_active
drops = [e for e in got if e.type == EventType.DROP]
assert drops and drops[0].text == "dragged" and drops[0].from_keyboard and drops[0].source is source, got
assert ended == [DragAction.COPY], ended

got.clear()
fx, fy, fw, fh = files_zone.frame
photo = DragData(files=["/tmp/photo.png"])
w1.simulate_drop(EventType.DRAG_ENTER, fx + fw / 2, fy + fh / 2, photo)
assert w1.drop_highlight is files_zone
w1.simulate_drop(EventType.DROP, fx + fw / 2, fy + fh / 2, photo)
assert [e.files for e in got if e.type == EventType.DROP] == [["/tmp/photo.png"]], got

# Built-in dialogs, driven by keys.
os.environ["MIYOV_DIALOG_BACKEND"] = "builtin"
answers = []
app.message_box("Save changes?", answers.append, parent=w1, buttons=mv.MessageButtons.YES_NO_CANCEL)
dialog = app.windows[-1]
assert dialog.owner is w1
dialog.press("Enter")
assert answers == [mv.MessageButton.YES], answers

with tempfile.TemporaryDirectory() as d:
    open(os.path.join(d, "notes.txt"), "w").close()
    picked = []
    app.file_dialog(picked.append, parent=w1, folder=d)
    dialog = app.windows[-1]
    dialog.type_text("notes.txt")
    dialog.press("Enter")
    assert picked and picked[0].ok and picked[0].backend == "builtin", picked
    assert os.path.basename(picked[0].path) == "notes.txt", picked

    picked.clear()
    app.file_dialog(picked.append, mv.FileDialog.SAVE, parent=w1, folder=d, file_name="new.txt")
    app.windows[-1].press("Escape")
    assert picked and picked[0].status == mv.Result.ERROR_CANCELLED and picked[0].path is None, picked

app.destroy()
print("all checks passed")
