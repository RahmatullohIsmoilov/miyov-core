# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# The running widget_gallery (Framework mode) read and operated through
# AT-SPI with pyatspi, the way Orca does: every one of the 12 core widgets
# must be in the tree with its role, name, state and value, and screen
# reader actions (press, check, set value, set text, open popups, choose)
# must work. The 10,000-row list must publish only its visible rows. Ends by
# pressing the window's Close button.
import ctypes
import ctypes.util
import os
import sys
import time

import pyatspi

failures = 0
TITLE = "MiyovUI Widget Gallery"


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


def label_text(node):
    try:
        return node.queryText().getText(0, -1)
    except Exception:
        pass
    try:
        return node.name or ""
    except Exception:
        return ""


def press(node, what):
    try:
        action = node.queryAction()
        ok = action.nActions > 0 and action.doAction(0)
    except Exception as e:
        ok = False
        print("      %s: %s" % (what, e))
    check(bool(ok), "%s: screen reader action accepted" % what)


def focus_x11_window(title):
    """Give the gallery the X input focus (there is no window manager in the
    private session to do it), so AT-SPI reports the focused widget."""
    if not os.environ.get("DISPLAY"):
        return False
    path = ctypes.util.find_library("X11")
    if not path:
        return False
    x = ctypes.CDLL(path)
    x.XOpenDisplay.restype = ctypes.c_void_p
    x.XOpenDisplay.argtypes = [ctypes.c_char_p]
    x.XDefaultRootWindow.restype = ctypes.c_ulong
    x.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
    x.XQueryTree.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong),
                             ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.POINTER(ctypes.c_ulong)),
                             ctypes.POINTER(ctypes.c_uint)]
    x.XFetchName.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_char_p)]
    x.XSetInputFocus.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_ulong]
    x.XFlush.argtypes = [ctypes.c_void_p]
    x.XCloseDisplay.argtypes = [ctypes.c_void_p]
    dpy = x.XOpenDisplay(None)
    if not dpy:
        return False
    root = x.XDefaultRootWindow(dpy)
    r = ctypes.c_ulong()
    p = ctypes.c_ulong()
    kids = ctypes.POINTER(ctypes.c_ulong)()
    n = ctypes.c_uint()
    ok = False
    if x.XQueryTree(dpy, root, ctypes.byref(r), ctypes.byref(p), ctypes.byref(kids), ctypes.byref(n)):
        for i in range(n.value):
            name = ctypes.c_char_p()
            if x.XFetchName(dpy, kids[i], ctypes.byref(name)) and name.value == title.encode():
                x.XSetInputFocus(dpy, kids[i], 2, 0)  # RevertToParent, CurrentTime
                ok = True
    x.XFlush(dpy)
    x.XCloseDisplay(dpy)
    return ok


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


def status(window):
    # The status line is the last label of the root panel.
    labels = [n for n in walk(window) if n.getRoleName() == "label"]
    return label_text(labels[-1]) if labels else ""


def main():
    window = find_window()
    check(window is not None, "gallery window '%s' found on the AT-SPI bus" % TITLE)
    if window is None:
        return
    check(window.getRoleName() == "frame", "window role is frame")
    if focus_x11_window(TITLE):
        check(wait_for(lambda: has_state(window, pyatspi.STATE_ACTIVE)), "window is active after X input focus")

    # ---- the widgets, by role and accessible name --------------------------------
    widgets = {
        "Button": ("push button", "Save"),
        "TextInput": ("entry", "Name"),
        "Checkbox": ("check box", "Remember me"),
        "Toggle": ("toggle button", "Dark mode"),
        "RadioGroup": ("panel", "Window style"),
        "Slider": ("slider", "Volume"),
        "Dropdown": ("combo box", "Accent color"),
        "ListView": ("list", "Files"),
        "ScrollView": (None, "Release notes"),
    }
    found = {}
    for kind, (role, name) in widgets.items():
        node = find(window, role, name)
        found[kind] = node
        check(node is not None, "%s: '%s' with role %s" % (kind, name, role or "any"))
        if node is not None and kind != "ScrollView":
            check(has_state(node, pyatspi.STATE_FOCUSABLE), "%s is focusable (Tab reaches it)" % kind)

    title = find(window, "label", None)
    check(title is not None and label_text(title) == "MiyovUI widget gallery",
          "Label: text '%s' is readable" % (label_text(title) if title else ""))

    radios = [n for n in children(found["RadioGroup"])] if found["RadioGroup"] else []
    check(len(radios) == 3 and all(r.getRoleName() == "radio button" for r in radios),
          "RadioGroup: 3 radio buttons (%d)" % len(radios))

    # Virtualized list: only rows on screen are published.
    rows = children(found["ListView"]) if found["ListView"] else []
    check(0 < len(rows) < 40, "ListView: %d of 10000 rows published (visible only)" % len(rows))
    check(len(rows) > 0 and rows[0].name.startswith("Document 1"), "ListView: first row is labeled")

    # ---- actions ----------------------------------------------------------------------
    if found["Button"]:
        press(found["Button"], "Button 'Save'")
        check(wait_for(lambda: status(window) == "Pressed: Save"), "Button: activation reached the app")

    if found["Checkbox"]:
        press(found["Checkbox"], "Checkbox")
        check(wait_for(lambda: has_state(found["Checkbox"], pyatspi.STATE_CHECKED)), "Checkbox: now checked")

    if found["Toggle"]:
        press(found["Toggle"], "Toggle 'Dark mode'")
        # AccessKit exposes a switch as a toggle button: "pressed" when on.
        check(wait_for(lambda: has_state(found["Toggle"], pyatspi.STATE_PRESSED)
                       or has_state(found["Toggle"], pyatspi.STATE_CHECKED)), "Toggle: now on")
        press(found["Toggle"], "Toggle 'Dark mode' again")

    if len(radios) == 3:
        press(radios[0], "Radio 'macOS'")
        check(wait_for(lambda: has_state(radios[0], pyatspi.STATE_CHECKED)), "RadioGroup: macOS selected")
        check(wait_for(lambda: status(window).startswith("Window style: macos")),
              "RadioGroup: chrome switched to macOS at runtime (%s)" % status(window))
        press(radios[2], "Radio 'Linux'")
        check(wait_for(lambda: status(window).startswith("Window style: linux")), "RadioGroup: back to Linux")

    if found["Slider"]:
        value = found["Slider"].queryValue()
        check(value.minimumValue == 0 and value.maximumValue == 100 and value.currentValue == 60,
              "Slider: value 60 in 0..100 (%s)" % value.currentValue)
        value.currentValue = 75
        check(wait_for(lambda: value.currentValue == 75), "Slider: screen reader set the value to 75")
        check(wait_for(lambda: any(label_text(n) == "Volume: 75%" for n in walk(window) if n.getRoleName() == "label")),
              "Slider: bound label follows (two-way signal)")

    if found["TextInput"]:
        try:
            found["TextInput"].queryEditableText().setTextContents("Ada")
        except Exception as e:
            print("      setTextContents: %s" % e)
        check(wait_for(lambda: label_text(found["TextInput"]) == "Ada"),
              "TextInput: text set through EditableText ('%s')" % label_text(found["TextInput"]))

    if found["Dropdown"]:
        press(found["Dropdown"], "Dropdown")
        # AccessKit 0.24's AT-SPI adapter does not export the expanded state
        # (UI Automation gets it through ExpandCollapse); the open popup's
        # options are what Orca reads here.
        wait_for(lambda: len(children(found["Dropdown"])) == 5)
        options = children(found["Dropdown"])
        check(len(options) == 5, "Dropdown: 5 options published while open (%d)" % len(options))
        if len(options) == 5:
            press(options[2], "Dropdown option 'Orange'")
            check(wait_for(lambda: len(children(found["Dropdown"])) == 0), "Dropdown: closed, options removed")
            check(wait_for(lambda: status(window) == "Accent color = 2"), "Dropdown: choice reached the app")

    # ---- dialog -----------------------------------------------------------------------
    opener = find(window, "push button", "Open dialog…")
    check(opener is not None, "Button 'Open dialog...' found")
    if opener is not None:
        check(find(window, "dialog", "Discard changes?") is None, "Modal: hidden while closed")
        press(opener, "Open dialog")
        dialog = None

        def dialog_open():
            nonlocal dialog
            dialog = find(window, "dialog", "Discard changes?")
            return dialog is not None
        check(wait_for(dialog_open), "Modal: dialog 'Discard changes?' published")
        if dialog is not None:
            check(has_state(dialog, pyatspi.STATE_MODAL), "Modal: has the modal state")
            keep = find(dialog, "push button", "Keep editing")
            check(keep is not None and wait_for(lambda: has_state(keep, pyatspi.STATE_FOCUSED)),
                  "Modal: focus moved into the dialog")
            if keep is not None:
                press(keep, "Modal button 'Keep editing'")
                check(wait_for(lambda: find(window, "dialog", "Discard changes?") is None), "Modal: closed")
                check(wait_for(lambda: status(window) == "Dialog: Keep editing"), "Modal: result reached the app")

    # ---- close ------------------------------------------------------------------------
    close = find(window, "push button", "Close")
    check(close is not None, "caption button 'Close' published")
    if close is not None:
        press(close, "Close")


if __name__ == "__main__":
    try:
        main()
    except Exception as e:
        check(False, "unexpected error: %r" % e)
    print("%s" % ("all checks passed" if failures == 0 else "%d check(s) failed" % failures), flush=True)
    sys.exit(1 if failures else 0)
