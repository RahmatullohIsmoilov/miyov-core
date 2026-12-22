# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# docs/checklists/phase-5.md on Linux (X11), done by a program on the real
# desktop_demo: XTest clicks, drags and key presses on a private Xvfb with
# a window manager (openbox), read back through AT-SPI (as Orca reads it),
# the X server (window properties, stacking, screen pixels) and the other
# apps involved:
#
#   1. the zenity file dialogs: the "Text files" filter, two files chosen
#      at once, the overwrite question answered, a folder picked;
#   2. the zenity message box: Yes / No / Cancel, Cancel, Yes empties the
#      basket;
#   5. drags with the real pointer: a fruit into the Basket (outlined while
#      the pointer is over it), Cherry into gedit, text selected in gedit
#      into the Basket;
#   6. the keyboard drag (Ctrl+Shift+D, Tab, Enter, Escape) with AT-SPI's
#      focus on the highlighted target, in both windows;
#   7. Notes is transient for the main window (above it, minimized with it,
#      no taskbar entry); the Inspector pops out and its close button docks
#      it.
#
#   x11_session.sh wm sh atspi_session.sh sh desktop_demo_x11.sh \
#       <desktop_demo> desktop_demo_x11.py
#
# The tray icon and notifications run against real hosts under sway
# (desktop_demo_sway.sh).
import ctypes
import os
import subprocess
import sys
import time

import pyatspi

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gallery_checklist_x11 as gx  # noqa: E402  (AT-SPI and XTest helpers)

failures = 0
MAIN = "MiyovUI desktop demo"
HOME = os.environ.get("HOME", "/tmp")


def check(ok, what):
    global failures
    print("%s  %s" % ("PASS" if ok else "FAIL", what), flush=True)
    if not ok:
        failures += 1


note = gx.note
wait_for = gx.wait_for
find = gx.find
find_all = gx.find_all
children = gx.children
walk = gx.walk
text_of = gx.text_of
center = gx.center
extents = gx.extents
has_state = gx.has_state


def frames(app_name=None):
    desktop = pyatspi.Registry.getDesktop(0)
    for app in children(desktop):
        if app is None:
            continue
        try:
            if app_name is not None and app.name != app_name:
                continue
        except Exception:
            continue
        for w in children(app):
            if w is not None:
                yield app, w


def window_named(title, app_name=None, timeout=10.0):
    found = [None]

    def look():
        for _app, w in frames(app_name):
            try:
                if w.name == title:
                    found[0] = w
                    return True
            except Exception:
                pass
        return False

    wait_for(look, timeout)
    return found[0]


def dump(root, limit=80):
    """Prints the roles and names under root (shown when a check fails, to see what is there)."""
    count = 0
    for n in walk(root):
        try:
            print("      %s %r %r" % (n.getRoleName(), n.name, text_of(n)[:40]), flush=True)
        except Exception:
            continue
        count += 1
        if count >= limit:
            break


def press(node):
    try:
        node.queryAction().doAction(0)
        return True
    except Exception:
        return False


def focused(window):
    return gx.focused(window)


def focused_name(*windows):
    for w in windows:
        n = focused(w)
        if n is not None:
            try:
                return n.name or ""
            except Exception:
                pass
    return ""


KEYSYMS = {".": "period", " ": "space", "/": "slash", "-": "minus", "_": "underscore"}


def type_text(x11, s):
    for ch in s:
        if ch in KEYSYMS:
            x11.key(KEYSYMS[ch])
        elif ch.isupper():
            x11.key(ch.lower(), gx.SHIFT)
        else:
            x11.key(ch)


class XExtra:
    """What gallery_checklist_x11.X11 lacks: transient-for, the stacking
    list, iconify and WM_DELETE_WINDOW."""

    def __init__(self, x11):
        self.x11 = x11
        x = x11.x
        x.XGetTransientForHint.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong)]
        x.XIconifyWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int]

    def transient_for(self, win):
        out = ctypes.c_ulong(0)
        if self.x11.x.XGetTransientForHint(self.x11.dpy, win, ctypes.byref(out)):
            return out.value
        return 0

    def stacking(self):
        """_NET_CLIENT_LIST_STACKING: bottom to top."""
        x11 = self.x11
        kind = ctypes.c_ulong()
        fmt = ctypes.c_int()
        n = ctypes.c_ulong()
        after = ctypes.c_ulong()
        data = ctypes.POINTER(ctypes.c_ubyte)()
        if x11.x.XGetWindowProperty(x11.dpy, x11.root, x11.atom("_NET_CLIENT_LIST_STACKING"), 0, 1024, 0, 33,
                                    ctypes.byref(kind), ctypes.byref(fmt), ctypes.byref(n), ctypes.byref(after),
                                    ctypes.byref(data)) != 0 or not data:
            return []
        values = [ctypes.cast(data, ctypes.POINTER(ctypes.c_ulong))[i] for i in range(n.value)]
        x11.x.XFree(data)
        return values

    def above(self, upper, lower):
        s = self.stacking()
        return upper in s and lower in s and s.index(upper) > s.index(lower)

    def iconify(self, win):
        self.x11.x.XIconifyWindow(self.x11.dpy, win, 0)
        self.x11.x.XSync(self.x11.dpy, 0)

    def delete(self, win):
        """What the window's close button does: WM_DELETE_WINDOW."""
        x11 = self.x11
        ev = gx.XClientMessageEvent()
        ev.type = 33
        ev.send_event = 1
        ev.window = win
        ev.message_type = x11.atom("WM_PROTOCOLS")
        ev.format = 32
        ev.data[0] = x11.atom("WM_DELETE_WINDOW")
        ev.data[1] = 0
        x11.x.XSendEvent(x11.dpy, win, 0, 0, ctypes.byref(ev))
        x11.x.XSync(x11.dpy, 0)


class Demo:
    def __init__(self, x11, xe, win, notes, xmain, xnotes):
        self.x11 = x11
        self.xe = xe
        self.win = win
        self.notes = notes
        self.xmain = xmain
        self.xnotes = xnotes

    def node(self, name, role=None, window=None):
        out = [None]
        wait_for(lambda: out.__setitem__(0, find(window or self.win, role, name)) or out[0] is not None, 5.0)
        return out[0]

    def status(self):
        return gx.status_text(self.win)

    def status_has(self, part, timeout=8.0):
        return wait_for(lambda: part in self.status(), timeout)

    def press(self, name):
        b = self.node(name, "push button")
        return b is not None and press(b)

    def zone_texts(self, window, zone):
        z = find(window, None, zone)
        return [text_of(n) for n in walk(z)] if z is not None else []

    def zone_has(self, window, zone, part, timeout=6.0):
        return wait_for(lambda: any(part in t for t in self.zone_texts(window, zone)), timeout)

    def front(self):
        self.x11.focus(self.xmain)
        time.sleep(0.3)


# ---- 7. windows -----------------------------------------------------------------------------


def step_windows(d):
    print("---- 7. windows: Notes transient for the main window, the Inspector pop-out", flush=True)
    xe = d.xe
    check(xe.transient_for(d.xnotes) == d.xmain,
          "Notes is transient for the main window (WM_TRANSIENT_FOR: no taskbar entry of its own)")
    d.x11.activate(d.xmain)
    time.sleep(0.5)
    check(wait_for(lambda: xe.above(d.xnotes, d.xmain), 3.0),
          "Notes stays above the main window after the main window is activated")
    xe.iconify(d.xmain)
    check(wait_for(lambda: d.x11.minimized(d.xnotes), 4.0), "minimizing the main window hides Notes too")
    d.x11.activate(d.xmain)
    check(wait_for(lambda: not d.x11.minimized(d.xnotes) and not d.x11.minimized(d.xmain), 4.0),
          "restoring it shows Notes again")
    d.front()

    check(d.press("Pop out / dock Inspector"), "\"Pop out / dock Inspector\" pressed")
    xinsp = [None]
    wait_for(lambda: xinsp.__setitem__(0, d.x11.find("Inspector")) or xinsp[0] is not None, 6.0)
    check(xinsp[0] is not None, "the Inspector opens in its own window")
    if xinsp[0] is None:
        return
    check(xe.transient_for(xinsp[0]) == d.xmain, "the Inspector window is transient for the main window")
    check(d.status_has("Inspector popped out"), "status: Inspector popped out")
    insp = window_named("Inspector")
    check(insp is not None and find(insp, "label", "Pop me out into my own window and back.") is not None,
          "the Inspector's text is in the new window (AT-SPI)")
    xe.delete(xinsp[0])
    check(d.status_has("Inspector docked"), "its close button docks it (status: Inspector docked)")
    check(wait_for(lambda: find(d.win, "label", "Pop me out into my own window and back.") is not None, 5.0),
          "the Inspector is back in the main window")


# ---- 6. keyboard drag -------------------------------------------------------------------------


def step_keyboard_drag(d):
    print("---- 6. keyboard drag: Ctrl+Shift+D, Tab, Enter, Escape", flush=True)
    d.front()
    apple = d.node("Apple", "push button")
    check(apple is not None, "Apple")
    if apple is None:
        return
    apple.queryComponent().grabFocus()
    time.sleep(0.3)
    d.x11.key("d", gx.CTRL + gx.SHIFT)
    check(wait_for(lambda: focused_name(d.win) == "Basket", 3.0),
          "Ctrl+Shift+D: Orca's focus is on the Basket (%s)" % focused_name(d.win))
    d.x11.key("Tab")
    check(wait_for(lambda: focused_name(d.notes) == "Notes", 3.0),
          "Tab: the focus moves to Notes, in the other window (%s)" % focused_name(d.notes, d.win))
    check(wait_for(lambda: has_state(d.notes, pyatspi.STATE_ACTIVE), 3.0),
          "the Notes window is activated with it (screen readers follow the active window)")
    d.x11.key("Tab")
    check(wait_for(lambda: focused_name(d.win) == "Basket", 3.0), "Tab again: back to the Basket")
    d.x11.key("Escape")
    check(d.status_has("Drag cancelled"), "Escape cancels (status: Drag cancelled)")
    apple.queryComponent().grabFocus()
    time.sleep(0.3)
    d.x11.key("d", gx.CTRL + gx.SHIFT)
    d.x11.key("Tab")
    d.x11.key("Return")
    check(d.status_has("Dropped into Notes with the keyboard"), "Enter drops into Notes (status line)")
    check(d.zone_has(d.notes, "Notes", "Apple"), "Notes lists Apple")
    check(wait_for(lambda: has_state(d.win, pyatspi.STATE_ACTIVE), 3.0),
          "the main window, where the drag started, is active again")


# ---- 5. drags with the pointer -------------------------------------------------------------------


def drag(x11, x0, y0, x1, y1, during=None):
    x11.move(x0, y0)
    time.sleep(0.1)
    x11.button(1, True)
    time.sleep(0.15)
    for i in range(1, 21):
        x11.move(x0 + (x1 - x0) * i // 20, y0 + (y1 - y0) * i // 20)
        time.sleep(0.04)
    time.sleep(0.3)
    x11.move(x1, y1)
    time.sleep(0.3)
    if during is not None:
        during()
    x11.button(1, False)
    time.sleep(0.6)


def start_gedit():
    path = os.path.join(HOME, "gedit notes.txt")
    with open(path, "w") as f:
        f.write("from gedit\n")
    try:
        proc = subprocess.Popen(["gedit", "--standalone", "--new-window", path], stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL)
    except OSError:
        return None, None
    frame = window_named("gedit notes.txt (~) - gedit", "gedit", 15.0)
    if frame is None:
        for _app, w in frames("gedit"):
            frame = w
    return proc, frame


def gedit_text(frame):
    for n in walk(frame):
        try:
            if n.getRoleName() == "text":
                return n
        except Exception:
            pass
    return None


def step_pointer_drags(d):
    print("---- 5. drag and drop with the pointer", flush=True)
    d.front()
    banana = d.node("Banana", "push button")
    basket = d.node("Basket")
    check(banana is not None and basket is not None, "Banana and the Basket")
    if banana is None or basket is None:
        return
    bx, by, bw, bh = extents(basket)
    edge = (bx + 1, by + bh // 2)
    before = d.x11.pixel(*edge)
    seen = [before]
    drag(d.x11, *center(banana), *center(basket), during=lambda: seen.__setitem__(0, d.x11.pixel(*edge)))
    check(seen[0] != before, "the Basket is outlined while the pointer is over it (%s -> %s)" % (before, seen[0]))
    check(d.status_has("Dropped into Basket"), "Banana dropped into the Basket (status line)")
    check(d.zone_has(d.win, "Basket", "Banana"), "the Basket lists Banana")
    time.sleep(0.4)
    bx, by, bw, bh = extents(basket)  # the Basket grew a line: look along its whole left edge
    after = [d.x11.pixel(bx + 1, y) for y in range(by + 1, by + bh - 1, 2)]
    check(seen[0] not in after, "the outline is gone after the drop")

    proc, frame = start_gedit()
    if proc is None or frame is None:
        check(False, "gedit started (sudo apt install gedit)")
        return
    try:
        xg = d.x11.find(frame.name)
        if xg is not None:
            d.x11.x.XMoveResizeWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_int,
                                                  ctypes.c_uint, ctypes.c_uint]
            d.x11.x.XMoveResizeWindow(d.x11.dpy, xg, 1420, 80, 480, 400)  # beside the demo
            d.x11.x.XSync(d.x11.dpy, 0)
            time.sleep(1.0)
        view = gedit_text(frame)
        check(view is not None, "gedit's text view (AT-SPI)")
        if view is None:
            return
        # Out of the app: Cherry into gedit.
        d.front()
        cherry = d.node("Cherry", "push button")
        vx, vy, vw, vh = extents(view)
        drag(d.x11, *center(cherry), vx + vw // 2, vy + vh // 2)
        check(d.status_has("Copied Cherry to another app"), "the demo learns gedit took a copy (%s)" % d.status())
        check(wait_for(lambda: "Cherry" in text_of(view), 5.0),
              "gedit received \"Cherry\" (%r)" % text_of(view)[:60])
        # Into the app: text selected in gedit, dragged into the Basket.
        try:
            t = view.queryText()
            n = t.characterCount
            line = text_of(view).find("from gedit")
            view.queryEditableText()
            t.addSelection(line, line + len("from gedit")) if hasattr(t, "addSelection") else None
            t.setSelection(0, line, line + len("from gedit"))
        except Exception as e:
            note("selecting through AT-SPI failed (%r); selecting with the pointer" % (e,))
        time.sleep(0.4)
        # The selection's on-screen box: from the text's character extents.
        try:
            t = view.queryText()
            i = text_of(view).find("from gedit")
            cx, cy, cw, ch = t.getCharacterExtents(i + 3, pyatspi.DESKTOP_COORDS)
            sx, sy = cx + cw // 2, cy + ch // 2
        except Exception:
            sx, sy = vx + 40, vy + 12
        d.front()
        drag(d.x11, sx, sy, *center(basket))
        check(d.status_has("Dropped into Basket from another app"), "text dragged from gedit into the Basket")
        check(d.zone_has(d.win, "Basket", "from gedit"), "the Basket lists the text from gedit")
    finally:
        proc.terminate()
        try:
            proc.wait(5)
        except Exception:
            proc.kill()


# ---- 2. message box ---------------------------------------------------------------------------------


def step_message_box(d):
    print("---- 2. message box (zenity)", flush=True)
    for round_ in range(2):
        check(d.press("Empty basket..."), "\"Empty basket...\" pressed")
        box = window_named("Empty the basket?", "zenity", 10.0)
        check(box is not None, "the message box is up")
        if box is None:
            return
        yes = find(box, "push button", "Yes")
        no = find(box, "push button", "No")
        cancel = find(box, "push button", "Cancel")
        check(yes is not None and no is not None and cancel is not None, "it asks with Yes, No and Cancel")
        check(d.status() != "" and find(d.win, "push button", "Apple") is not None,
              "the main window keeps running meanwhile (AT-SPI answers)")
        if round_ == 0:
            press(cancel)
            check(d.status_has("Answered Cancel (zenity)"), "Cancel (status: %s)" % d.status())
        else:
            press(yes)
            check(d.status_has("Answered Yes (zenity)"), "Yes (status: %s)" % d.status())
            check(wait_for(lambda: len([t for t in d.zone_texts(d.win, "Basket") if t]) <= 2, 5.0),
                  "Yes empties the basket (%s)" % d.zone_texts(d.win, "Basket"))


# ---- 1. file dialogs ---------------------------------------------------------------------------------


def rows(dialog):
    """The file list's entries by file name. GTK 4 names a whole row ("a.txt 6 bytes Text 09:36");
    GTK 3 names each cell."""
    out = {}
    for n in walk(dialog):
        try:
            role = n.getRoleName()
            name = n.name or ""
        except Exception:
            continue
        if not name:
            continue
        if role == "table cell":
            out.setdefault(name, n)
        elif role == "table row":
            for known in ("a.txt", "b.txt", "existing.txt", "picture.png", "pick me"):
                if name == known or name.startswith(known + " "):
                    out.setdefault(known, n)
    return out


def select_rows(found, names):
    """Selects the named entries of the file list, the way Orca's selection commands do (GTK 4
    reports list rows' extents relative to the list, so they cannot be clicked by position)."""
    try:
        parent = found[names[0]].parent
        sel = parent.querySelection()
        sel.clearSelection()
        for name in names:
            sel.selectChild(found[name].getIndexInParent())
        time.sleep(0.3)
        return sel.nSelectedChildren == len(names)
    except Exception as e:
        note("selecting %s failed: %r" % (names, e))
        return False


def dialog_button(dialog, names=("Open", "Save", "Select", "OK")):
    for name in names:
        b = find(dialog, "push button", name)
        if b is not None:
            return b
    return None


def step_dialogs(d):
    print("---- 1. file dialogs (zenity)", flush=True)
    # Open: the filter, two files at once.
    check(d.press("Open..."), "\"Open...\" pressed")
    dl = window_named("Open files", "zenity", 10.0)
    check(dl is not None, "the file dialog \"Open files\" is up")
    if dl is not None:
        check(wait_for(lambda: "a.txt" in rows(dl) and "b.txt" in rows(dl), 6.0),
              "it opens in the start folder and lists a.txt and b.txt")
        if "a.txt" not in rows(dl):
            dump(dl)
        check(wait_for(lambda: any(text_of(n) == "Text files" for n in walk(dl)), 3.0),
              "the \"Text files\" filter is selected")
        check("picture.png" not in rows(dl), "the filter hides picture.png")
        check(select_rows(rows(dl), ("a.txt", "b.txt")), "a.txt and b.txt selected together")
        press(dialog_button(dl))
        check(d.status_has("Chose 2 files"), "two files chosen at once (status: %s)" % d.status())
        check("(zenity)" in d.status(), "shown by zenity")

    # Save: the overwrite question.
    check(d.press("Save as..."), "\"Save as...\" pressed")
    dl = window_named("Save basket", "zenity", 10.0)
    check(dl is not None, "the file dialog \"Save basket\" is up")
    if dl is not None:
        entry = None
        for n in walk(dl):
            try:
                if n.getRoleName() in ("text", "entry") and has_state(n, pyatspi.STATE_EDITABLE):
                    entry = n
                    break
            except Exception:
                pass
        check(entry is not None, "its file name box")
        if entry is not None:
            name = text_of(entry)
            if name == "basket.txt":
                check(True, "basket.txt is suggested")
            else:
                note("basket.txt is not suggested (%r): zenity 4 shows a suggested name only for a file "
                     "that exists; the portal (GNOME, KDE) shows it" % name)
            try:
                entry.queryEditableText().setTextContents("existing.txt")
            except Exception:
                entry.queryComponent().grabFocus()
                d.x11.key("a", gx.CTRL)
                type_text(d.x11, "existing.txt")
            time.sleep(0.3)
            press(dialog_button(dl))
            confirm = [None]

            def find_replace():
                for _app, w in frames("zenity"):
                    b = find(w, "push button", "Replace")
                    if b is not None:
                        confirm[0] = b
                        return True
                return False

            check(wait_for(find_replace, 6.0), "it asks before replacing existing.txt")
            if confirm[0] is not None:
                press(confirm[0])
            check(d.status_has("existing.txt"), "the chosen file is on the status line (%s)" % d.status())

    # Folder.
    check(d.press("Choose folder..."), "\"Choose folder...\" pressed")
    dl = window_named("Choose a folder", "zenity", 10.0)
    check(dl is not None, "the folder dialog is up")
    if dl is not None:
        check(wait_for(lambda: "pick me" in rows(dl), 6.0), "it lists the folder \"pick me\"")
        check(select_rows(rows(dl), ("pick me",)), "\"pick me\" selected")
        press(dialog_button(dl))
        check(d.status_has("pick me"), "the folder is on the status line (%s)" % d.status())


def main():
    pid = int(sys.argv[1])
    win = window_named(MAIN, None, 20.0)
    notes = window_named("Notes", None, 10.0)
    check(win is not None and notes is not None, "the demo's main window and Notes on the AT-SPI bus")
    if win is None or notes is None:
        return
    x11 = gx.X11()
    try:
        xe = XExtra(x11)
        wait_for(lambda: x11.find(MAIN) is not None and x11.find("Notes") is not None, 5.0)
        xmain = x11.find(MAIN)
        xnotes = x11.find("Notes")
        check(xmain is not None and xnotes is not None, "their X windows")
        if xmain is None or xnotes is None:
            return
        d = Demo(x11, xe, win, notes, xmain, xnotes)
        d.front()
        only = os.environ.get("MIYOV_DEMO_STEPS", "")  # e.g. "dialogs,keyboard_drag" while debugging
        for step in (step_windows, step_keyboard_drag, step_pointer_drags, step_message_box, step_dialogs):
            if only and step.__name__[len("step_"):] not in only.split(","):
                continue
            try:
                step(d)
            except Exception as e:  # one step's surprise must not hide the others
                check(False, "%s raised %r" % (step.__name__, e))
            d.front()
    finally:
        x11.close()
    # Quit: the demo runs on with every window closed only while a tray
    # icon exists (this run has none), so closing the main window ends it.
    try:
        os.kill(pid, 0)
    except OSError:
        return


if __name__ == "__main__":
    try:
        main()
    except Exception as e:  # report, never hang the test
        check(False, "checklist raised %r" % (e,))
    print("%d check(s) failed" % failures, flush=True)
    sys.exit(min(failures, 100))
