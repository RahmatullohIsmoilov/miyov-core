# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# The running text_editor (pid in argv[1]) read through AT-SPI with pyatspi,
# the way Orca reads it: the window, its buttons and the document's text
# (Text interface: characters, words, lines, caret, selection), actions,
# and the editor's idle CPU and wakeups while this client stays connected.
# On X11 it also moves the editor's window (Xlib through ctypes) and checks
# that AT-SPI puts the "Clear" button where it is drawn on screen, before
# and after each move, at the scale the editor runs at.
# Ends by pressing the window's Close button.
import ctypes
import ctypes.util
import os
import sys
import time

import pyatspi

failures = 0
SAMPLE_START = "VexelUI text editor: type, select, and use your input method here.\n"


def check(ok, what):
    global failures
    print("%s  %s" % ("PASS" if ok else "FAIL", what), flush=True)
    if not ok:
        failures += 1


def children(node):
    try:
        return [node.getChildAtIndex(i) for i in range(node.childCount)]
    except Exception:
        return []


def find(node, pred, depth=0):
    if node is None or depth > 12:
        return None
    for c in children(node):
        if c is None:
            continue
        try:
            if pred(c):
                return c
        except Exception:
            pass
        f = find(c, pred, depth + 1)
        if f is not None:
            return f
    return None


def wait_for(predicate, timeout=5.0):
    end = time.time() + timeout
    while time.time() < end:
        try:
            if predicate():
                return True
        except Exception:
            pass
        time.sleep(0.05)
    try:
        return bool(predicate())
    except Exception:
        return False


def find_window(timeout=15.0):
    end = time.time() + timeout
    while time.time() < end:
        desktop = pyatspi.Registry.getDesktop(0)
        for app in children(desktop):
            for w in children(app):
                if w is not None and w.name == "VexelUI text editor":
                    return app, w
        time.sleep(0.2)
    return None, None


def process_counters(pid):
    """CPU ticks (user + system) and context switches of every thread."""
    ticks = 0
    switches = 0
    for tid in os.listdir("/proc/%d/task" % pid):
        base = "/proc/%d/task/%s/" % (pid, tid)
        try:
            with open(base + "stat") as f:
                fields = f.read().rsplit(")", 1)[1].split()
            ticks += int(fields[11]) + int(fields[12])  # utime, stime
            with open(base + "status") as f:
                for line in f:
                    if line.startswith(("voluntary_ctxt_switches:", "nonvoluntary_ctxt_switches:")):
                        switches += int(line.split(":")[1])
        except (FileNotFoundError, ProcessLookupError, IndexError):
            pass
    return ticks, switches


class X11:
    """Just enough Xlib (ctypes, no extra packages) to move the editor's
    window and read screen pixels on the private Xvfb."""

    class XImage(ctypes.Structure):
        _fields_ = [("width", ctypes.c_int), ("height", ctypes.c_int), ("xoffset", ctypes.c_int),
                    ("format", ctypes.c_int), ("data", ctypes.POINTER(ctypes.c_ubyte)),
                    ("byte_order", ctypes.c_int), ("bitmap_unit", ctypes.c_int),
                    ("bitmap_bit_order", ctypes.c_int), ("bitmap_pad", ctypes.c_int), ("depth", ctypes.c_int),
                    ("bytes_per_line", ctypes.c_int), ("bits_per_pixel", ctypes.c_int)]

    def __init__(self):
        name = ctypes.util.find_library("X11") or "libX11.so.6"
        self.x = ctypes.CDLL(name)
        x = self.x
        x.XOpenDisplay.restype = ctypes.c_void_p
        x.XOpenDisplay.argtypes = [ctypes.c_char_p]
        x.XDefaultRootWindow.restype = ctypes.c_ulong
        x.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
        x.XQueryTree.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong),
                                 ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.POINTER(ctypes.c_ulong)),
                                 ctypes.POINTER(ctypes.c_uint)]
        x.XFetchName.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_char_p)]
        x.XFree.argtypes = [ctypes.c_void_p]
        x.XMoveWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_int]
        x.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
        x.XTranslateCoordinates.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_int,
                                            ctypes.c_int, ctypes.POINTER(ctypes.c_int),
                                            ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_ulong)]
        x.XGetImage.restype = ctypes.POINTER(X11.XImage)
        x.XGetImage.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_int, ctypes.c_uint,
                                ctypes.c_uint, ctypes.c_ulong, ctypes.c_int]
        x.XCloseDisplay.argtypes = [ctypes.c_void_p]
        self.dpy = x.XOpenDisplay(None)
        if not self.dpy:
            raise RuntimeError("no X display")
        self.root = x.XDefaultRootWindow(self.dpy)

    def find(self, title, window=None):
        window = window or self.root
        root = ctypes.c_ulong()
        parent = ctypes.c_ulong()
        kids = ctypes.POINTER(ctypes.c_ulong)()
        n = ctypes.c_uint()
        if not self.x.XQueryTree(self.dpy, window, ctypes.byref(root), ctypes.byref(parent), ctypes.byref(kids),
                                 ctypes.byref(n)):
            return None
        children = [kids[i] for i in range(n.value)]
        if kids:
            self.x.XFree(kids)
        for child in children:
            name = ctypes.c_char_p()
            if self.x.XFetchName(self.dpy, child, ctypes.byref(name)) and name.value is not None:
                found = name.value.decode("utf-8", "replace") == title
                self.x.XFree(name)
                if found:
                    return child
            found = self.find(title, child)
            if found is not None:
                return found
        return None

    def origin(self, window):
        x = ctypes.c_int()
        y = ctypes.c_int()
        child = ctypes.c_ulong()
        self.x.XTranslateCoordinates(self.dpy, window, self.root, 0, 0, ctypes.byref(x), ctypes.byref(y),
                                     ctypes.byref(child))
        return x.value, y.value

    def move(self, window, x, y):
        self.x.XMoveWindow(self.dpy, window, x, y)
        self.x.XSync(self.dpy, 0)

    def pixel(self, x, y):
        img = self.x.XGetImage(self.dpy, self.root, x, y, 1, 1, 0xFFFFFFFF, 2)  # ZPixmap
        if not img:
            return None
        image = img.contents
        b, g, r = image.data[0], image.data[1], image.data[2]  # 32 bpp, little-endian BGRX
        self.x.XFree(image.data)
        self.x.XFree(img)
        return r, g, b

    def close(self):
        self.x.XCloseDisplay(self.dpy)


CLEAR_FILL = (217, 222, 235)  # vx_color{0.85, 0.87, 0.92}: the "Clear" button
TOOLBAR_FILL = (240, 240, 245)  # vx_color{0.94, 0.94, 0.96}: the toolbar around it


def near(rgb, want, tolerance=12):
    return rgb is not None and all(abs(a - b) <= tolerance for a, b in zip(rgb, want))


def check_clear_on_screen(x11, xwin, clear, where):
    """The "Clear" button's AT-SPI box lies on the drawn button: 2 px inside
    each edge is the button, 2 px outside is the toolbar."""
    ext = clear.queryComponent().getExtents(pyatspi.DESKTOP_COORDS)
    ox, oy = x11.origin(xwin)
    x, y, w, h = ext.x, ext.y, ext.width, ext.height
    cx, cy = x + w // 2, y + h // 2

    def sample():
        return ([x11.pixel(cx, y + 2), x11.pixel(cx, y + h - 3), x11.pixel(x + 2, cy), x11.pixel(x + w - 3, cy)],
                [x11.pixel(cx, y - 3), x11.pixel(cx, y + h + 2), x11.pixel(x - 3, cy), x11.pixel(x + w + 2, cy)])

    # The accessibility tree can be published before the first frame
    # reaches the screen (all black on a busy runner): give it 3 s.
    deadline = time.time() + 3.0
    inside, outside = sample()
    while time.time() < deadline and not (all(near(p, CLEAR_FILL) for p in inside)
                                          and all(near(p, TOOLBAR_FILL) for p in outside)):
        time.sleep(0.1)
        inside, outside = sample()
    check(w > 0 and h > 0 and ox <= x and oy <= y,
          "\"Clear\" extents (%d,%d %dx%d) are inside the window at (%d,%d)%s" % (x, y, w, h, ox, oy, where))
    check(all(near(p, CLEAR_FILL) for p in inside) and all(near(p, TOOLBAR_FILL) for p in outside),
          "\"Clear\" is drawn exactly in its AT-SPI box%s (inside %s, outside %s)" % (where, inside, outside))
    return x - ox, y - oy


def check_text_on_screen(x11, xwin, doc, where):
    """The document's first character: its screen box is its window box
    moved by the window's place on screen."""
    text = doc.queryText()
    screen = tuple(text.getCharacterExtents(0, pyatspi.DESKTOP_COORDS))
    local = tuple(text.getCharacterExtents(0, pyatspi.WINDOW_COORDS))
    ox, oy = x11.origin(xwin)
    check(local[2] > 0 and screen == (local[0] + ox, local[1] + oy, local[2], local[3]),
          "first character on screen %s = in the window %s + (%d,%d)%s" % (screen, local, ox, oy, where))


def check_moves(window, clear, doc):
    try:
        x11 = X11()
    except (OSError, RuntimeError) as e:
        check(False, "Xlib for the move checks (%s)" % (e,))
        return
    try:
        xwin = x11.find("VexelUI text editor")
        check(xwin is not None, "the editor's X window")
        if xwin is None:
            return
        rel = check_clear_on_screen(x11, xwin, clear, " where the editor opened")
        check_text_on_screen(x11, xwin, doc, " where the editor opened")
        for target in ((311, 187), (1250, 640)):
            before = clear.queryComponent().getExtents(pyatspi.DESKTOP_COORDS)
            x11.move(xwin, *target)
            moved = wait_for(lambda: x11.origin(xwin) == target and
                             clear.queryComponent().getExtents(pyatspi.DESKTOP_COORDS).x != before.x)
            check(moved, "the window moved to %s and AT-SPI followed" % (target,))
            time.sleep(0.3)  # the repaint after the move
            where = " after moving to %s" % (target,)
            check(check_clear_on_screen(x11, xwin, clear, where) == rel,
                  "\"Clear\" keeps its place inside the window%s" % where)
            check_text_on_screen(x11, xwin, doc, where)
    finally:
        x11.close()


def press(node, name="click"):
    action = node.queryAction()
    names = [action.getName(i) for i in range(action.nActions)]
    if name not in names:
        return False
    return action.doAction(names.index(name))


def main():
    pid = int(sys.argv[1])
    app, window = find_window()
    check(window is not None, "the editor window \"VexelUI text editor\" is on the AT-SPI desktop")
    if window is None:
        return
    check(window.getRole() == pyatspi.ROLE_FRAME, "the window is a frame")

    clear = find(window, lambda n: n.getRole() == pyatspi.ROLE_PUSH_BUTTON and n.name == "Clear")
    doc = find(window, lambda n: n.name == "Document")
    buttons = {name: find(window, lambda n, name=name: n.getRole() == pyatspi.ROLE_PUSH_BUTTON and n.name == name)
               for name in ("Minimize", "Maximize", "Close")}
    check(clear is not None, "push button \"Clear\"")
    check(clear is not None and clear.description == "Delete all text", "\"Clear\" has its description")
    check(doc is not None and doc.getRole() == pyatspi.ROLE_ENTRY, "\"Document\" is a text entry")
    check(doc is not None and doc.getState().contains(pyatspi.STATE_MULTI_LINE), "\"Document\" is multi-line")
    for name, node in buttons.items():
        check(node is not None, "caption button \"%s\"" % name)
    order = [c.name for c in children(window)]
    check(order == ["Clear", "Document", "Minimize", "Maximize", "Close"],
          "reading order: %s" % ", ".join(order))
    if clear is None or doc is None or None in buttons.values():
        return

    # Text interface: what Orca reads by character, word and line.
    text = doc.queryText()
    whole = text.getText(0, -1)
    check(whole.startswith(SAMPLE_START), "the document text is the sample (%d characters)" % text.characterCount)
    check(text.characterCount == len(whole), "characterCount matches the text")
    check(text.caretOffset == len(whole), "the caret is at the end (got %d)" % text.caretOffset)
    line = text.getStringAtOffset(0, pyatspi.TEXT_GRANULARITY_LINE)
    check(line[0] == SAMPLE_START and line[1] == 0, "the first line reads as one line (%r)" % (line[0],))
    word = text.getStringAtOffset(2, pyatspi.TEXT_GRANULARITY_WORD)
    check(word[0].strip() == "VexelUI" and word[1] == 0, "the first word is \"VexelUI\" (%r)" % (word[0],))
    second = text.getStringAtOffset(len(SAMPLE_START) + 1, pyatspi.TEXT_GRANULARITY_LINE)
    check(second[0].startswith("Русский"),
          "the second line is the Russian one (%r)" % (second[0][:20],))
    rtl = whole.find("العربية")
    check(rtl > 0 and text.getStringAtOffset(rtl + 1, pyatspi.TEXT_GRANULARITY_WORD)[0].strip() ==
          "العربية", "an Arabic word reads as one word")
    ext = text.getCharacterExtents(0, pyatspi.WINDOW_COORDS)
    check(ext[2] > 0 and ext[3] > 0, "the first character has a box (%s)" % (tuple(ext),))

    # On screen, where the editor draws it, wherever the window goes (X11).
    if os.environ.get("DISPLAY") and not os.environ.get("WAYLAND_DISPLAY"):
        check_moves(window, clear, doc)

    # The client moves the caret and selects: the editor applies it.
    text.setCaretOffset(5)
    check(wait_for(lambda: text.caretOffset == 5), "setting the caret moves the editor's caret")
    text.addSelection(0, 7) if text.getNSelections() == 0 else text.setSelection(0, 0, 7)
    check(wait_for(lambda: text.getNSelections() == 1 and tuple(text.getSelection(0)) == (0, 7)),
          "selecting \"VexelUI\" selects it in the editor")

    # Idle with this client connected: no CPU, at most 1 wakeup/s across
    # all of the editor's threads (AccessKit's included).
    time.sleep(1.0)
    t0, s0 = process_counters(pid)
    start = time.time()
    time.sleep(10.0)
    t1, s1 = process_counters(pid)
    seconds = time.time() - start
    hz = os.sysconf("SC_CLK_TCK")
    cpu = 100.0 * (t1 - t0) / hz / seconds
    wakeups = (s1 - s0) / seconds
    check(cpu <= 0.5, "idle CPU with a screen reader client connected: %.2f%% over %.0f s" % (cpu, seconds))
    check(wakeups <= 1.0, "idle wakeups across all threads: %.2f/s (budget 1/s)" % wakeups)

    # Actions: Clear empties the document; Close ends the editor.
    check(press(clear), "\"Clear\" offers a click action")
    check(wait_for(lambda: doc.queryText().characterCount == 0), "the document is empty after \"Clear\"")
    check(press(buttons["Close"]), "\"Close\" offers a click action")


if __name__ == "__main__":
    try:
        main()
    except Exception as e:  # report, never hang the test
        check(False, "AT-SPI client raised %r" % (e,))
    print("%d check(s) failed" % failures, flush=True)
    sys.exit(min(failures, 100))
