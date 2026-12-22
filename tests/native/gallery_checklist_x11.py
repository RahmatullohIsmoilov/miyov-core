# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# docs/checklists/phase-3.md, steps 1-9, 11 and 12, done by a program on
# the real widget_gallery: real mouse clicks and key presses through XTest
# on a private Xvfb with a window manager (openbox, or mutter), read back
# the way a person or Orca would see them: the window's place and size from
# the X server, screen pixels, and every widget's role, name, state, value
# and text through AT-SPI.
#
#   x11_session.sh wm sh atspi_session.sh sh gallery_atspi.sh \
#       <widget_gallery> gallery_checklist_x11.py
#   ... sh ibus_session.sh sh atspi_session.sh ... --pinyin   (step 6, Pinyin)
#
# Not here: what Orca speaks out loud (the text it speaks is checked), and
# the Windows-only parts (snap layouts, Narrator, monitors with other DPI),
# which test_gallery_win32 covers.
import ctypes
import ctypes.util
import os
import sys
import time

import pyatspi

failures = 0
TITLE = "MiyovUI Widget Gallery"
PINYIN = "--pinyin" in sys.argv[2:]


def check(ok, what):
    global failures
    print("%s  %s" % ("PASS" if ok else "FAIL", what), flush=True)
    if not ok:
        failures += 1


def note(what):
    print("NOTE  %s" % what, flush=True)


# ---- AT-SPI helpers ---------------------------------------------------------------------


def children(node):
    try:
        return [node.getChildAtIndex(i) for i in range(node.childCount)]
    except Exception:
        return []


def walk(node, depth=0):
    if node is None or depth > 14:
        return
    for c in children(node):
        if c is None:
            continue
        yield c
        yield from walk(c, depth + 1)


def find(root, role=None, name=None):
    for n in walk(root):
        try:
            if (role is None or n.getRoleName() == role) and (name is None or n.name == name):
                return n
        except Exception:
            pass
    return None


def find_all(root, role):
    out = []
    for n in walk(root):
        try:
            if n.getRoleName() == role:
                out.append(n)
        except Exception:
            pass
    return out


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


def has_state(node, state):
    try:
        return node.getState().contains(state)
    except Exception:
        return False


def text_of(node):
    try:
        return node.queryText().getText(0, -1)
    except Exception:
        pass
    try:
        return node.name or ""
    except Exception:
        return ""


def value_of(node):
    try:
        return node.queryValue().currentValue
    except Exception:
        return None


def extents(node):
    e = node.queryComponent().getExtents(pyatspi.DESKTOP_COORDS)
    return e.x, e.y, e.width, e.height


def center(node):
    x, y, w, h = extents(node)
    return x + w // 2, y + h // 2


def focused(window):
    for n in walk(window):
        if has_state(n, pyatspi.STATE_FOCUSED):
            return n
    return None


def focused_names(window):
    """The focused node's name and its parent's (a radio group or a list
    publishes its focused radio button or row)."""
    n = focused(window)
    if n is None:
        return ("", "")
    try:
        parent = n.parent.name if n.parent is not None else ""
    except Exception:
        parent = ""
    return (n.name or "", parent or "")


def find_window(timeout=20.0):
    end = time.time() + timeout
    while time.time() < end:
        desktop = pyatspi.Registry.getDesktop(0)
        for app in children(desktop):
            for w in children(app):
                if w is not None and w.name == TITLE:
                    return w
        time.sleep(0.2)
    return None


def status_text(window):
    labels = [n for n in walk(window) if n.getRoleName() == "label"]
    return text_of(labels[-1]) if labels else ""


# ---- X11 through ctypes (no extra packages) -------------------------------------------


class XWindowAttributes(ctypes.Structure):
    _fields_ = [("x", ctypes.c_int), ("y", ctypes.c_int), ("width", ctypes.c_int), ("height", ctypes.c_int),
                ("border_width", ctypes.c_int), ("depth", ctypes.c_int), ("visual", ctypes.c_void_p),
                ("root", ctypes.c_ulong), ("c_class", ctypes.c_int), ("bit_gravity", ctypes.c_int),
                ("win_gravity", ctypes.c_int), ("backing_store", ctypes.c_int), ("backing_planes", ctypes.c_ulong),
                ("backing_pixel", ctypes.c_ulong), ("save_under", ctypes.c_int), ("colormap", ctypes.c_ulong),
                ("map_installed", ctypes.c_int), ("map_state", ctypes.c_int), ("all_event_masks", ctypes.c_long),
                ("your_event_mask", ctypes.c_long), ("do_not_propagate_mask", ctypes.c_long),
                ("override_redirect", ctypes.c_int), ("screen", ctypes.c_void_p)]


class XImage(ctypes.Structure):
    _fields_ = [("width", ctypes.c_int), ("height", ctypes.c_int), ("xoffset", ctypes.c_int),
                ("format", ctypes.c_int), ("data", ctypes.POINTER(ctypes.c_ubyte)),
                ("byte_order", ctypes.c_int), ("bitmap_unit", ctypes.c_int),
                ("bitmap_bit_order", ctypes.c_int), ("bitmap_pad", ctypes.c_int), ("depth", ctypes.c_int),
                ("bytes_per_line", ctypes.c_int), ("bits_per_pixel", ctypes.c_int)]


class XClientMessageEvent(ctypes.Structure):
    _fields_ = [("type", ctypes.c_int), ("serial", ctypes.c_ulong), ("send_event", ctypes.c_int),
                ("display", ctypes.c_void_p), ("window", ctypes.c_ulong), ("message_type", ctypes.c_ulong),
                ("format", ctypes.c_int), ("data", ctypes.c_long * 5), ("pad", ctypes.c_long * 12)]


# Xlib's default error handler exits the process. A request on a window that
# is not viewable yet (a slow VM: the window manager has not mapped it) must
# not end the whole run, so errors are counted instead.
class XErrorEvent(ctypes.Structure):
    _fields_ = [("type", ctypes.c_int), ("display", ctypes.c_void_p), ("resourceid", ctypes.c_ulong),
                ("serial", ctypes.c_ulong), ("error_code", ctypes.c_ubyte), ("request_code", ctypes.c_ubyte),
                ("minor_code", ctypes.c_ubyte)]


XErrorHandler = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.POINTER(XErrorEvent))
x_errors = []


@XErrorHandler
def _on_x_error(_dpy, event):
    e = event.contents
    x_errors.append((e.error_code, e.request_code))
    if e.error_code == 3:  # BadWindow: a window closed while the tree was walked
        return 0
    print("NOTE  X error %d on request %d (ignored)" % (e.error_code, e.request_code))
    return 0


class X11:
    def __init__(self):
        self.x = ctypes.CDLL(ctypes.util.find_library("X11") or "libX11.so.6")
        self.t = ctypes.CDLL(ctypes.util.find_library("Xtst") or "libXtst.so.6")
        x, t = self.x, self.t
        vp, ul, ci, cu = ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_uint
        x.XOpenDisplay.restype = vp
        x.XOpenDisplay.argtypes = [ctypes.c_char_p]
        x.XDefaultRootWindow.restype = ul
        x.XDefaultRootWindow.argtypes = [vp]
        x.XQueryTree.argtypes = [vp, ul, ctypes.POINTER(ul), ctypes.POINTER(ul),
                                 ctypes.POINTER(ctypes.POINTER(ul)), ctypes.POINTER(cu)]
        x.XFetchName.argtypes = [vp, ul, ctypes.POINTER(ctypes.c_char_p)]
        x.XFree.argtypes = [vp]
        x.XSync.argtypes = [vp, ci]
        x.XFlush.argtypes = [vp]
        x.XTranslateCoordinates.argtypes = [vp, ul, ul, ci, ci, ctypes.POINTER(ci), ctypes.POINTER(ci),
                                            ctypes.POINTER(ul)]
        x.XGetWindowAttributes.argtypes = [vp, ul, ctypes.POINTER(XWindowAttributes)]
        x.XGetImage.restype = ctypes.POINTER(XImage)
        x.XGetImage.argtypes = [vp, ul, ci, ci, cu, cu, ul, ci]
        x.XKeysymToKeycode.restype = ctypes.c_ubyte
        x.XKeysymToKeycode.argtypes = [vp, ul]
        x.XStringToKeysym.restype = ul
        x.XStringToKeysym.argtypes = [ctypes.c_char_p]
        x.XMapRaised.argtypes = [vp, ul]
        x.XSetInputFocus.argtypes = [vp, ul, ci, ul]
        x.XInternAtom.restype = ul
        x.XInternAtom.argtypes = [vp, ctypes.c_char_p, ci]
        x.XChangeProperty.argtypes = [vp, ul, ul, ul, ci, ci, ctypes.c_char_p, ci]
        x.XCloseDisplay.argtypes = [vp]
        x.XGetWindowProperty.argtypes = [vp, ul, ul, ctypes.c_long, ctypes.c_long, ci, ul, ctypes.POINTER(ul),
                                         ctypes.POINTER(ci), ctypes.POINTER(ul), ctypes.POINTER(ul),
                                         ctypes.POINTER(ctypes.POINTER(ctypes.c_ubyte))]
        x.XSendEvent.argtypes = [vp, ul, ci, ctypes.c_long, ctypes.POINTER(XClientMessageEvent)]
        t.XTestFakeKeyEvent.argtypes = [vp, cu, ci, ul]
        t.XTestFakeButtonEvent.argtypes = [vp, cu, ci, ul]
        t.XTestFakeMotionEvent.argtypes = [vp, ci, ci, ci, ul]
        x.XSetErrorHandler.restype = ctypes.c_void_p
        x.XSetErrorHandler.argtypes = [XErrorHandler]
        x.XSetErrorHandler(_on_x_error)
        self.dpy = x.XOpenDisplay(None)
        if not self.dpy:
            raise RuntimeError("no X display")
        self.root = x.XDefaultRootWindow(self.dpy)

    def close(self):
        self.x.XCloseDisplay(self.dpy)

    # windows
    def find(self, title, window=None):
        window = window or self.root
        root = ctypes.c_ulong()
        parent = ctypes.c_ulong()
        kids = ctypes.POINTER(ctypes.c_ulong)()
        n = ctypes.c_uint()
        if not self.x.XQueryTree(self.dpy, window, ctypes.byref(root), ctypes.byref(parent), ctypes.byref(kids),
                                 ctypes.byref(n)):
            return None
        found_kids = [kids[i] for i in range(n.value)]
        if kids:
            self.x.XFree(kids)
        for child in found_kids:
            name = ctypes.c_char_p()
            if self.x.XFetchName(self.dpy, child, ctypes.byref(name)) and name.value is not None:
                same = name.value.decode("utf-8", "replace") == title
                self.x.XFree(name)
                if same:
                    return child
            sub = self.find(title, child)
            if sub is not None:
                return sub
        return None

    def geometry(self, window):
        """(x, y, width, height, viewable) of `window` on the screen."""
        a = XWindowAttributes()
        self.x.XGetWindowAttributes(self.dpy, window, ctypes.byref(a))
        x = ctypes.c_int()
        y = ctypes.c_int()
        child = ctypes.c_ulong()
        self.x.XTranslateCoordinates(self.dpy, window, self.root, 0, 0, ctypes.byref(x), ctypes.byref(y),
                                     ctypes.byref(child))
        return x.value, y.value, a.width, a.height, a.map_state == 2  # IsViewable

    def atom(self, name):
        return self.x.XInternAtom(self.dpy, name.encode(), 0)

    def atoms(self, window, prop):
        """The ATOM list in `prop` on the client window or its WM frame's
        client (both are tried: the property lives on the client)."""
        kind = ctypes.c_ulong()
        fmt = ctypes.c_int()
        n = ctypes.c_ulong()
        after = ctypes.c_ulong()
        data = ctypes.POINTER(ctypes.c_ubyte)()
        if self.x.XGetWindowProperty(self.dpy, window, self.atom(prop), 0, 64, 0, 4,  # XA_ATOM
                                     ctypes.byref(kind), ctypes.byref(fmt), ctypes.byref(n),
                                     ctypes.byref(after), ctypes.byref(data)) != 0 or not data:
            return []
        values = [ctypes.cast(data, ctypes.POINTER(ctypes.c_ulong))[i] for i in range(n.value)]
        self.x.XFree(data)
        return values

    def minimized(self, window):
        """What a taskbar shows: hidden by the window manager. Compositing
        managers such as mutter keep a minimized window mapped and only mark
        it _NET_WM_STATE_HIDDEN, so map state alone is not enough."""
        if self.atom("_NET_WM_STATE_HIDDEN") in self.atoms(window, "_NET_WM_STATE"):
            return True
        return not self.geometry(window)[4]

    def activate(self, window):
        """What clicking the window in a taskbar does: _NET_ACTIVE_WINDOW from
        a pager (EWMH source 2), with XMapRaised for managers without EWMH."""
        ev = XClientMessageEvent()
        ev.type = 33  # ClientMessage
        ev.send_event = 1
        ev.window = window
        ev.message_type = self.atom("_NET_ACTIVE_WINDOW")
        ev.format = 32
        ev.data[0] = 2
        ev.data[1] = 0
        self.x.XSendEvent(self.dpy, self.root, 0, (1 << 19) | (1 << 20), ctypes.byref(ev))  # SubstructureNotify|Redirect
        self.x.XMapRaised(self.dpy, window)
        self.x.XSync(self.dpy, 0)

    def focus(self, window):
        # XSetInputFocus needs a viewable window, or the server answers BadMatch.
        wait_for(lambda: self.geometry(window)[4], 5.0)
        if not self.geometry(window)[4]:
            print("NOTE  the gallery window is not viewable yet; asking the window manager to activate it")
            self.activate(window)
            return
        self.x.XSetInputFocus(self.dpy, window, 2, 0)  # RevertToParent, CurrentTime
        self.x.XSync(self.dpy, 0)

    def pixel(self, px, py):
        img = self.x.XGetImage(self.dpy, self.root, px, py, 1, 1, 0xFFFFFFFF, 2)  # ZPixmap
        if not img:
            return None
        image = img.contents
        b, g, r = image.data[0], image.data[1], image.data[2]  # 32 bpp BGRX
        self.x.XFree(image.data)
        self.x.XFree(img)
        return r, g, b

    def set_xft_dpi(self, dpi):
        """What `xrdb -merge` does for Xft.dpi (the private server has no
        other resources)."""
        atom = self.x.XInternAtom(self.dpy, b"RESOURCE_MANAGER", 0)
        data = ("Xft.dpi:\t%d\n" % dpi).encode()
        self.x.XChangeProperty(self.dpy, self.root, atom, 31, 8, 0, data, len(data))  # XA_STRING, replace
        self.x.XSync(self.dpy, 0)

    # input
    def move(self, px, py):
        self.t.XTestFakeMotionEvent(self.dpy, -1, int(px), int(py), 0)
        self.x.XSync(self.dpy, 0)

    def button(self, b, down):
        self.t.XTestFakeButtonEvent(self.dpy, b, 1 if down else 0, 0)
        self.x.XSync(self.dpy, 0)

    def click(self, px, py, b=1, settle=0.15):
        self.move(px, py)
        time.sleep(0.05)
        self.button(b, True)
        self.button(b, False)
        time.sleep(settle)

    def double_click(self, px, py):
        self.move(px, py)
        time.sleep(0.05)
        for _ in range(2):
            self.button(1, True)
            self.button(1, False)
            time.sleep(0.06)
        time.sleep(0.4)

    def drag(self, x0, y0, x1, y1):
        self.move(x0, y0)
        time.sleep(0.1)
        self.button(1, True)
        time.sleep(0.1)
        for i in range(1, 11):
            self.move(x0 + (x1 - x0) * i // 10, y0 + (y1 - y0) * i // 10)
            time.sleep(0.03)
        time.sleep(0.1)
        self.button(1, False)
        time.sleep(0.5)

    def keycode(self, name):
        return self.x.XKeysymToKeycode(self.dpy, self.x.XStringToKeysym(name.encode()))

    def key(self, name, mods=(), settle=0.08):
        codes = [self.keycode(m) for m in mods]
        code = self.keycode(name)
        for c in codes:
            self.t.XTestFakeKeyEvent(self.dpy, c, 1, 0)
        self.t.XTestFakeKeyEvent(self.dpy, code, 1, 0)
        self.t.XTestFakeKeyEvent(self.dpy, code, 0, 0)
        for c in reversed(codes):
            self.t.XTestFakeKeyEvent(self.dpy, c, 0, 0)
        self.x.XSync(self.dpy, 0)
        time.sleep(settle)

    def type(self, letters):
        for ch in letters:
            self.key(ch)


# ---- the checklist ------------------------------------------------------------------------

CTRL = ("Control_L",)
SHIFT = ("Shift_L",)
ALT = ("Alt_L",)


def luminance(rgb):
    return 0.0 if rgb is None else 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2]


class Gallery:
    def __init__(self, x11, window, xwin):
        self.x11 = x11
        self.win = window
        self.xwin = xwin
        self.node = {}
        for key, role, name in (("save", "push button", "Save"), ("open", "push button", "Open dialog…"),
                                ("name", "entry", "Name"), ("remember", "check box", "Remember me"),
                                ("dark", "toggle button", "Dark mode"), ("style", "panel", "Window style"),
                                ("volume", "slider", "Volume"), ("color", "combo box", "Accent color"),
                                ("list", "list", "Files"), ("notes", None, "Release notes")):
            self.node[key] = find(window, role, name)
            check(self.node[key] is not None, "found %s \"%s\"" % (role or "widget", name))

    def geometry(self):
        return self.x11.geometry(self.xwin)

    def caption(self, name):
        return find(self.win, "push button", name)

    def radio(self, label):
        return find(self.node["style"], "radio button", label)

    def titlebar_spot(self):
        """An empty part of the title bar: right of the middle, left of the
        caption buttons."""
        x, y, w, _h, _v = self.geometry()
        btn = self.caption("Close")
        bar_h = extents(btn)[3] if btn is not None else 32
        return x + w * 6 // 10, y + max(4, bar_h // 2)

    def background_spot(self):
        """Window background: just inside the bottom-right corner."""
        x, y, w, h, _v = self.geometry()
        return x + w - 30, y + h - 12


def step1_chrome(g):
    print("---- step 1: window style switch", flush=True)
    name_size = extents(g.node["name"])[2:]
    expected = {"macOS": "left", "Windows 11": "right", "Linux": "right"}
    for label in ("Windows 11", "macOS", "Linux"):
        r = g.radio(label)
        check(r is not None, "radio button \"%s\"" % label)
        if r is None:
            continue
        g.x11.click(*center(r))
        check(wait_for(lambda: has_state(r, pyatspi.STATE_CHECKED)), "clicking \"%s\" selects it" % label)
        x, _y, w, _h, _v = g.geometry()

        def side():
            cx = center(g.caption("Close"))[0]
            return "left" if cx < x + w // 2 else "right"

        check(wait_for(lambda: side() == expected[label]),
              "%s: caption buttons on the %s (got %s)" % (label, expected[label], side()))
        check(extents(g.node["name"])[2:] == name_size,
              "%s: widgets keep their size (Name %s, was %s)" % (label, extents(g.node["name"])[2:], name_size))
        check("Window style" in status_text(g.win), "%s: the status line reports the switch" % label)
    # Ctrl+Shift+M cycles Linux -> macOS -> Windows 11 -> Linux.
    g.x11.focus(g.xwin)
    for label in ("macOS", "Windows 11", "Linux"):
        g.x11.key("m", CTRL + SHIFT)
        check(wait_for(lambda: has_state(g.radio(label), pyatspi.STATE_CHECKED)),
              "Ctrl+Shift+M cycles to \"%s\"" % label)


def step2_drag_resize(g):
    print("---- step 2: drag, double-click and resize with each style", flush=True)
    for label in ("macOS", "Windows 11", "Linux"):
        g.x11.click(*center(g.radio(label)))
        wait_for(lambda: has_state(g.radio(label), pyatspi.STATE_CHECKED))
        time.sleep(0.3)
        x0, y0, w0, h0, _v = g.geometry()
        sx, sy = g.titlebar_spot()
        g.x11.drag(sx, sy, sx + 90, sy + 50)
        check(wait_for(lambda: g.geometry()[:2] == (x0 + 90, y0 + 50), 3.0),
              "%s: dragging the title bar moves the window by (90,50) (now at %s, was %s)"
              % (label, g.geometry()[:2], (x0, y0)))
        x1, y1, w1, h1, _v = g.geometry()
        sx, sy = g.titlebar_spot()
        g.x11.double_click(sx, sy)
        check(wait_for(lambda: g.geometry()[2] >= 1900 and g.geometry()[3] >= 1000, 3.0),
              "%s: double-click on the title bar maximizes (size %s)" % (label, g.geometry()[2:4]))
        check(wait_for(lambda: g.caption("Restore") is not None),
              "%s: the maximize button now reads \"Restore\"" % label)
        sx, sy = g.titlebar_spot()
        g.x11.double_click(sx, sy)
        check(wait_for(lambda: g.geometry()[:4] == (x1, y1, w1, h1), 3.0),
              "%s: a second double-click restores (%s, want %s)" % (label, g.geometry()[:4], (x1, y1, w1, h1)))
        g.x11.drag(x1 + w1 - 3, y1 + h1 - 3, x1 + w1 + 57, y1 + h1 + 37)
        check(wait_for(lambda: g.geometry()[2:4] == (w1 + 60, h1 + 40), 3.0),
              "%s: dragging the bottom-right corner resizes by (60,40) (size %s, was %s)"
              % (label, g.geometry()[2:4], (w1, h1)))
        x2, y2, w2, h2, _v = g.geometry()
        g.x11.drag(x2 + w2 - 3, y2 + h2 - 3, x2 + w0 - 3, y2 + h0 - 3)  # back to the original size
        wait_for(lambda: g.geometry()[2:4] == (w0, h0), 3.0)
        sx, sy = g.titlebar_spot()
        g.x11.drag(sx, sy, sx - 90, sy - 50)  # and back to where it was (stays on screen)
        wait_for(lambda: g.geometry()[:2] == (x0, y0), 3.0)


def step3_captions(g):
    print("---- step 3: caption buttons", flush=True)
    for label in ("Windows 11", "macOS"):
        g.x11.click(*center(g.radio(label)))
        wait_for(lambda: has_state(g.radio(label), pyatspi.STATE_CHECKED))
        time.sleep(0.3)
        _x, _y, w0, h0, _v = g.geometry()
        g.x11.click(*center(g.caption("Minimize")))
        check(wait_for(lambda: g.x11.minimized(g.xwin), 3.0), "%s: Minimize hides the window" % label)
        g.x11.activate(g.xwin)  # what clicking it in the taskbar does
        check(wait_for(lambda: not g.x11.minimized(g.xwin), 3.0), "%s: the window comes back" % label)
        time.sleep(0.3)
        g.x11.focus(g.xwin)
        g.x11.click(*center(g.caption("Maximize")))
        check(wait_for(lambda: g.geometry()[2] >= 1900, 3.0), "%s: Maximize maximizes" % label)
        g.x11.click(*center(g.caption("Restore")))
        check(wait_for(lambda: g.geometry()[2:4] == (w0, h0), 3.0), "%s: Restore restores %s" % (label, (w0, h0)))


def step4_dark(g):
    print("---- step 4: dark mode", flush=True)
    bx, by = g.background_spot()
    tx, ty = g.titlebar_spot()
    light_bg = luminance(g.x11.pixel(bx, by))
    light_bar = luminance(g.x11.pixel(tx, ty))
    check(light_bg > 170 and light_bar > 150, "light: background %.0f and title bar %.0f are light"
          % (light_bg, light_bar))
    g.x11.click(*center(g.node["dark"]))
    check(wait_for(lambda: has_state(g.node["dark"], pyatspi.STATE_PRESSED)
                   or has_state(g.node["dark"], pyatspi.STATE_CHECKED)), "clicking \"Dark mode\" switches it on")
    check(wait_for(lambda: luminance(g.x11.pixel(bx, by)) < 80 and luminance(g.x11.pixel(tx, ty)) < 90),
          "dark: background %.0f and title bar %.0f turn dark"
          % (luminance(g.x11.pixel(bx, by)), luminance(g.x11.pixel(tx, ty))))
    g.x11.key("d", CTRL)
    check(wait_for(lambda: not has_state(g.node["dark"], pyatspi.STATE_PRESSED)
                   and not has_state(g.node["dark"], pyatspi.STATE_CHECKED)), "Ctrl+D moves the switch back")
    check(wait_for(lambda: luminance(g.x11.pixel(bx, by)) > 170), "light again after Ctrl+D")


def step5_keyboard(g):
    print("---- step 5: keyboard only", flush=True)
    g.x11.click(*center(g.node["save"]))
    g.x11.move(5, 1070)  # the mouse goes away
    order = ["Save", "Open dialog…", "Name", "Remember me", "Dark mode", "Window style", "Volume",
             "Accent color", "Release notes", "Files", "Save"]
    check(wait_for(lambda: "Save" in focused_names(g.win)), "clicking Save focuses it")
    seen = ["Save"]
    for want in order[1:]:
        g.x11.key("Tab")
        ok = wait_for(lambda: want in focused_names(g.win), 2.0)
        seen.append(want if ok else "%s?(%s)" % (want, "/".join(focused_names(g.win))))
    check(seen == order, "Tab visits %s" % ", ".join(seen))
    for want in reversed(order[:-1]):
        g.x11.key("Tab", SHIFT)
        if not wait_for(lambda: want in focused_names(g.win), 2.0):
            check(False, "Shift+Tab goes back to %s (focus on %s)" % (want, "/".join(focused_names(g.win))))
            break
    else:
        check(True, "Shift+Tab walks the same ring backwards")

    def focus_on(name):
        for _ in range(12):
            if name in focused_names(g.win):
                return True
            g.x11.key("Tab")
            wait_for(lambda: False, 0.05)
        return name in focused_names(g.win)

    check(focus_on("Remember me"), "Tab reaches Remember me")
    before = has_state(g.node["remember"], pyatspi.STATE_CHECKED)
    g.x11.key("space")
    check(wait_for(lambda: has_state(g.node["remember"], pyatspi.STATE_CHECKED) != before),
          "Space toggles Remember me")
    g.x11.key("space")
    check(focus_on("Dark mode"), "Tab reaches Dark mode")
    g.x11.key("space")
    check(wait_for(lambda: has_state(g.node["dark"], pyatspi.STATE_PRESSED)
                   or has_state(g.node["dark"], pyatspi.STATE_CHECKED)), "Space switches Dark mode on")
    g.x11.key("space")
    check(wait_for(lambda: not has_state(g.node["dark"], pyatspi.STATE_PRESSED)
                   and not has_state(g.node["dark"], pyatspi.STATE_CHECKED)), "Space switches it off")
    check(focus_on("Window style"), "Tab reaches Window style")
    styles = ["macOS", "Windows 11", "Linux"]
    now = [s for s in styles if has_state(g.radio(s), pyatspi.STATE_CHECKED)]
    cur = styles.index(now[0]) if now else 0
    nxt = styles[(cur + 1) % 3]
    g.x11.key("Right")
    check(wait_for(lambda: has_state(g.radio(nxt), pyatspi.STATE_CHECKED)),
          "Right moves Window style from %s to %s" % (styles[cur], nxt))
    g.x11.key("Left")
    check(wait_for(lambda: has_state(g.radio(styles[cur]), pyatspi.STATE_CHECKED)),
          "Left moves it back to %s" % styles[cur])
    check(focus_on("Volume"), "Tab reaches Volume")
    v0 = value_of(g.node["volume"])
    g.x11.key("Right")
    check(wait_for(lambda: value_of(g.node["volume"]) == v0 + 1), "Right raises Volume by 1 (%s)" % v0)
    g.x11.key("Left")
    check(wait_for(lambda: value_of(g.node["volume"]) == v0), "Left lowers it back")
    check(focus_on("Accent color"), "Tab reaches Accent color")
    g.x11.key("Down", ALT)
    check(wait_for(lambda: len(children(g.node["color"])) == 5), "Alt+Down opens Accent color (5 options)")
    highlighted = lambda: [n.name for n in children(g.node["color"]) if has_state(n, pyatspi.STATE_SELECTED)]
    first = highlighted()
    g.x11.key("Down")
    check(wait_for(lambda: highlighted() != first and len(highlighted()) == 1),
          "Down moves the highlight (%s -> %s)" % (first, highlighted()))
    chosen = highlighted()
    g.x11.key("Return")
    check(wait_for(lambda: len(children(g.node["color"])) == 0), "Enter closes the list")
    colors = ["Blue", "Green", "Orange", "Purple", "Graphite"]
    want = "Accent color = %d" % colors.index(chosen[0]) if len(chosen) == 1 and chosen[0] in colors else "?"
    check(wait_for(lambda: status_text(g.win) == want),
          "Enter picks %s (status: %s)" % (chosen, status_text(g.win)))
    check(focus_on("Release notes"), "Tab reaches Release notes")
    n0 = value_of(g.node["notes"])
    g.x11.key("Page_Down")
    check(wait_for(lambda: (value_of(g.node["notes"]) or 0) > (n0 or 0)), "PageDown scrolls Release notes")
    g.x11.key("Home")
    check(focus_on("Files"), "Tab reaches Files")
    g.x11.key("Down")
    g.x11.key("Down")
    sel = [r.name for r in children(g.node["list"]) if has_state(r, pyatspi.STATE_SELECTED)]
    check(len(sel) == 1, "Down selects a row in Files (%s)" % sel)
    g.x11.key("Page_Down")
    sel2 = [r.name for r in children(g.node["list"]) if has_state(r, pyatspi.STATE_SELECTED)]
    check(len(sel2) == 1 and sel2 != sel, "PageDown moves the selection (%s)" % sel2)


def step6_typing(g):
    print("---- step 6: typing, clipboard, undo", flush=True)
    g.x11.click(*center(g.node["name"]))
    check(wait_for(lambda: "Name" in focused_names(g.win)), "clicking Name focuses it")
    g.x11.key("a", CTRL)
    g.x11.key("BackSpace")
    g.x11.type("rahmat")
    check(wait_for(lambda: text_of(g.node["name"]) == "rahmat"), "typed \"rahmat\" (%r)" % text_of(g.node["name"]))
    for _ in range(3):
        g.x11.key("Left", SHIFT)
    g.x11.key("c", CTRL)
    g.x11.key("End")
    g.x11.key("v", CTRL)
    check(wait_for(lambda: text_of(g.node["name"]) == "rahmatmat"),
          "Shift+Left x3, Ctrl+C, End, Ctrl+V pastes \"mat\" (%r)" % text_of(g.node["name"]))
    g.x11.key("z", CTRL)
    check(wait_for(lambda: text_of(g.node["name"]) == "rahmat"), "Ctrl+Z undoes the paste (%r)"
          % text_of(g.node["name"]))
    g.x11.key("y", CTRL)
    check(wait_for(lambda: text_of(g.node["name"]) == "rahmatmat"), "Ctrl+Y redoes it (%r)"
          % text_of(g.node["name"]))
    g.x11.key("Return")
    check(wait_for(lambda: status_text(g.win) == "Hello: rahmatmat"),
          "Enter greets in the status line (%r)" % status_text(g.win))


def step6_pinyin(g):
    print("---- step 6: Pinyin through IBus", flush=True)
    g.x11.click(*center(g.node["name"]))
    check(wait_for(lambda: "Name" in focused_names(g.win)), "clicking Name focuses it")
    g.x11.key("a", CTRL)
    g.x11.key("BackSpace")
    time.sleep(0.5)
    g.x11.type("nihao")
    time.sleep(0.8)
    g.x11.key("space", settle=0.5)
    check(wait_for(lambda: text_of(g.node["name"]) == "你好", 4.0),
          "typing nihao + Space commits 你好 (%r)" % text_of(g.node["name"]))


def step7_menu(g):
    print("---- step 7: context menu", flush=True)
    g.x11.click(*center(g.node["name"]), b=3, settle=0.4)
    items = lambda: [n.name for n in find_all(g.win, "menu item")]
    check(wait_for(lambda: items() == ["Cut", "Copy", "Paste", "Select all"]),
          "right-click on Name opens Cut, Copy, Paste, Select all (%s)" % items())
    g.x11.key("Escape")
    check(wait_for(lambda: items() == []), "Escape closes it")
    g.x11.key("F10", SHIFT)
    check(wait_for(lambda: len(items()) == 4), "Shift+F10 opens the same menu")
    g.x11.key("Escape")
    check(wait_for(lambda: items() == []), "Escape closes it again")


def step8_dialog(g):
    print("---- step 8: dialog", flush=True)
    bx, by = g.background_spot()
    before = luminance(g.x11.pixel(bx, by))
    g.x11.click(*center(g.node["open"]))
    check(wait_for(lambda: find(g.win, "dialog", None) is not None), "\"Open dialog…\" opens a dialog")
    check(wait_for(lambda: luminance(g.x11.pixel(bx, by)) < before - 25),
          "the window dims (%.0f -> %.0f)" % (before, luminance(g.x11.pixel(bx, by))))
    check(wait_for(lambda: "Keep editing" in focused_names(g.win)), "focus is on \"Keep editing\" (%s)"
          % "/".join(focused_names(g.win)))
    ring = []
    for _ in range(4):
        g.x11.key("Tab")
        time.sleep(0.1)
        ring.append(focused_names(g.win)[0])
    check(set(ring) <= {"Keep editing", "Discard"} and len(set(ring)) == 2,
          "Tab stays inside the dialog (%s)" % ", ".join(ring))
    g.x11.key("Escape")
    check(wait_for(lambda: find(g.win, "dialog", None) is None), "Escape closes the dialog")
    check(wait_for(lambda: abs(luminance(g.x11.pixel(bx, by)) - before) < 10), "the dim goes away")


def step9_dpi(g):
    print("---- step 9: scale change (Xft.dpi 96 -> 144 -> 96)", flush=True)
    cap0 = extents(g.caption("Close"))[3]
    name0 = extents(g.node["name"])[2]
    g.x11.set_xft_dpi(144)
    check(wait_for(lambda: abs(extents(g.caption("Close"))[3] - cap0 * 1.5) <= 2, 4.0),
          "at 150%% the title bar is 1.5x as tall (%d, was %d)" % (extents(g.caption("Close"))[3], cap0))
    check(wait_for(lambda: abs(extents(g.node["name"])[2] - name0 * 1.5) <= 3, 4.0),
          "at 150%% the Name field is 1.5x as wide (%d, was %d)" % (extents(g.node["name"])[2], name0))
    g.x11.set_xft_dpi(96)
    check(wait_for(lambda: extents(g.caption("Close"))[3] == cap0 and extents(g.node["name"])[2] == name0, 4.0),
          "back at 100%% the sizes return (%d, %d)" % (extents(g.caption("Close"))[3], extents(g.node["name"])[2]))


def step11_reader(g):
    print("---- step 11: what Orca reads (Accerciser's checks)", flush=True)
    n = g.win.childCount
    check(n >= 4, "the window has %d children (content and caption buttons)" % n)
    try:
        ifaces = pyatspi.listInterfaces(g.node["name"])
    except Exception:
        ifaces = []
    check("Text" in ifaces and "EditableText" in ifaces, "the Name entry offers %s" % ", ".join(ifaces))
    check(g.node["remember"].getRoleName() == "check box", "Remember me: check box")
    check(value_of(g.node["volume"]) is not None, "Volume: slider with value %s" % value_of(g.node["volume"]))
    rows = children(g.node["list"])
    try:
        attrs = dict(a.split(":", 1) for a in rows[0].getAttributes()) if rows else {}
    except Exception:
        attrs = {}
    note("first Files row: %r, attributes %s" % (rows[0].name if rows else None, attrs))
    check(attrs.get("posinset") == "1", "Orca reads the first row as item 1 (posinset %s)" % attrs.get("posinset"))
    check(attrs.get("setsize") == "10000", "of 10000 (setsize %s)" % attrs.get("setsize"))


def step12_idle(pid):
    print("---- step 12: idle", flush=True)
    time.sleep(1.5)

    def counters():
        ticks = switches = 0
        with open("/proc/%d/stat" % pid) as f:
            parts = f.read().rsplit(")", 1)[1].split()
            ticks = int(parts[11]) + int(parts[12])
        for tid in os.listdir("/proc/%d/task" % pid):
            try:
                with open("/proc/%d/task/%s/status" % (pid, tid)) as f:
                    for line in f:
                        if line.startswith("voluntary_ctxt_switches"):
                            switches += int(line.split(":")[1])
            except FileNotFoundError:
                pass
        return ticks, switches

    t0, s0 = counters()
    start = time.time()
    time.sleep(10.0)
    t1, s1 = counters()
    secs = time.time() - start
    cpu = 100.0 * (t1 - t0) / os.sysconf("SC_CLK_TCK") / secs
    wakeups = (s1 - s0) / secs
    private = 0
    with open("/proc/%d/smaps_rollup" % pid) as f:
        for line in f:
            if line.startswith(("Private_Clean", "Private_Dirty")):
                private += int(line.split()[1])
    check(cpu <= 0.5, "idle CPU %.2f%% over %.0f s (screen reader client connected)" % (cpu, secs))
    check(wakeups <= 1.0, "idle wakeups %.2f/s across all threads (budget 1/s)" % wakeups)
    check(private / 1024.0 < 20.0, "private memory %.1f MB (budget 20 MB)" % (private / 1024.0))


def main():
    pid = int(sys.argv[1])
    window = find_window()
    check(window is not None, "gallery window '%s' on the AT-SPI bus" % TITLE)
    if window is None:
        return
    try:
        x11 = X11()
    except (OSError, RuntimeError) as e:
        check(False, "Xlib and XTest for real input (%s)" % e)
        return
    try:
        xwin = None
        wait_for(lambda: x11.find(TITLE) is not None, 5.0)
        xwin = x11.find(TITLE)
        check(xwin is not None, "the gallery's X window")
        if xwin is None:
            return
        x11.focus(xwin)
        time.sleep(0.5)
        g = Gallery(x11, window, xwin)
        if None in g.node.values():
            return
        if PINYIN:
            step6_pinyin(g)
        else:
            for step in (step1_chrome, step2_drag_resize, step3_captions, step4_dark, step5_keyboard,
                         step6_typing, step7_menu, step8_dialog, step9_dpi, step11_reader):
                try:
                    step(g)
                except Exception as e:  # one step's surprise must not hide the others
                    check(False, "%s raised %r" % (step.__name__, e))
                x11.focus(xwin)
            step12_idle(pid)
        # Close with the window's own button, as a person would.
        close = g.caption("Close")
        if close is not None:
            x11.click(*center(close))
    finally:
        x11.close()


if __name__ == "__main__":
    try:
        main()
    except Exception as e:  # report, never hang the test
        check(False, "checklist raised %r" % (e,))
    print("%d check(s) failed" % failures, flush=True)
    sys.exit(min(failures, 100))
