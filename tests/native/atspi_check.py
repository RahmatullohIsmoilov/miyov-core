# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# AT-SPI client side of native.a11y.atspi: reads the tree that
# test_a11y_atspi publishes through AccessKit, the way Orca would.
#   atspi_check.py <window name> [positions]
# Prints PASS/FAIL lines; exit code = number of failures.
#
# On-screen extents: the app's "Move window" button moves the window, then
# is renamed "Moved <n>" with a description saying where the client area
# and the frame are on screen (measured by the app through its own X
# connection) and the scale. Every extent below must match what is drawn
# there: client origin + logical rect x scale.
import sys
import time

import pyatspi
from gi.repository import Atspi

failures = 0


def check(ok, what):
    global failures
    print(("PASS  " if ok else "FAIL  ") + what, flush=True)
    failures += 0 if ok else 1


def find_window(name, timeout=10.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        desktop = pyatspi.Registry.getDesktop(0)
        for app in desktop:
            if app is None:
                continue
            for child in app:
                if child is not None and child.name == name:
                    return app, child
        time.sleep(0.1)
    return None, None


def find(node, role, name=None):
    for child in node:
        if child is None:
            continue
        if child.getRole() == role and (name is None or child.name == name):
            return child
        found = find(child, role, name)
        if found is not None:
            return found
    return None


def wait_for(predicate, timeout=5.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if predicate():
            return True
        time.sleep(0.05)
    return predicate()


def scaled(client, rect, scale):
    """Screen rectangle of a logical client rect (whole pixels)."""
    x, y, w, h = rect
    return (client[0] + round(x * scale), client[1] + round(y * scale), round(w * scale), round(h * scale))


def check_positions(window, button, entry, positions):
    mover = find(window, pyatspi.ROLE_PUSH_BUTTON, "Moved 1")
    check(mover is not None, "the app's \"Move window\" button (already moved once)")
    if mover is None:
        return
    for n in range(1, positions + 1):
        if n > 1:
            action = mover.queryAction()
            action.doAction([action.getName(i) for i in range(action.nActions)].index("click"))
        if not wait_for(lambda: mover.name == "Moved %d" % n, timeout=10.0):
            check(False, "the window moved (still %r)" % mover.name)
            return
        f = mover.description.split()
        client = (int(f[1]), int(f[2]), int(f[3]), int(f[4]))
        frame = (int(f[6]), int(f[7]), int(f[8]), int(f[9]))
        scale = float(f[11])
        where = " at position %d (client %d,%d, scale %.2f)" % (n, client[0], client[1], scale)

        # The window node: AccessKit reports the client area (its content),
        # not the window manager's frame around it.
        ext = window.queryComponent().getExtents(pyatspi.DESKTOP_COORDS)
        got = (ext.x, ext.y, ext.width, ext.height)
        check(got == client, "window extents %s = its client area %s (frame %s)%s" % (got, client, frame, where))
        # Button at logical (10, 20, 120, 30).
        ext = button.queryComponent().getExtents(pyatspi.DESKTOP_COORDS)
        got = (ext.x, ext.y, ext.width, ext.height)
        want = scaled(client, (10, 20, 120, 30), scale)
        check(got == want, "button extents on screen %s, drawn at %s%s" % (got, want, where))
        # Text input at logical (10, 100, 300, 28).
        ext = entry.queryComponent().getExtents(pyatspi.DESKTOP_COORDS)
        got = (ext.x, ext.y, ext.width, ext.height)
        want = scaled(client, (10, 100, 300, 28), scale)
        check(got == want, "text input extents on screen %s, drawn at %s%s" % (got, want, where))
        # 'w': run at logical (12, 104), character at +34, 10 x 20.
        got = tuple(entry.queryText().getCharacterExtents(3, pyatspi.DESKTOP_COORDS))
        want = scaled(client, (12 + 34, 104, 10, 20), scale)
        check(got == want, "extents of 'w' on screen %s, drawn at %s%s" % (got, want, where))
        # Window-relative coordinates (client area) do not depend on where
        # the window is.
        ext = button.queryComponent().getExtents(pyatspi.WINDOW_COORDS)
        got = (ext.x, ext.y)
        want = (round(10 * scale), round(20 * scale))
        check(got == want, "button extents relative to the window %s (want %s)%s" % (got, want, where))


def main():
    app, window = find_window(sys.argv[1])
    check(window is not None, "the window is on the AT-SPI desktop")
    if window is None:
        return
    check(app.getRole() == pyatspi.ROLE_APPLICATION, "it belongs to an application object")
    check(window.getRole() == pyatspi.ROLE_FRAME, "the root window node is a frame")

    button = find(window, pyatspi.ROLE_PUSH_BUTTON, "Save changes")
    check(button is not None, "button \"Save changes\" with role push button")
    box = find(window, pyatspi.ROLE_CHECK_BOX, "Wrap lines")
    check(box is not None, "check box \"Wrap lines\"")
    entry = find(window, pyatspi.ROLE_ENTRY)
    check(entry is not None and entry.name == "Search", "text input \"Search\" is an entry")
    if button is None or box is None or entry is None:
        return
    check(entry.description == "Find in document", "description is exposed")

    # The window's language, inherited by everything in it, as a Unix locale
    # (what Orca picks its voice from) and as a text attribute.
    locales = [Atspi.Accessible.get_object_locale(n) for n in (window, button, entry)]
    check(locales == ["pt_BR"] * 3, "window, button and entry are in pt_BR (got %s)" % locales)
    attributes = Atspi.Text.get_default_attributes(entry)
    check(attributes.get("language") == "pt-BR", "the entry's text is in pt-BR (got %s)" % attributes)

    states = button.getState()
    check(states.contains(pyatspi.STATE_FOCUSABLE), "button is focusable")
    check(states.contains(pyatspi.STATE_FOCUSED), "button has the keyboard focus")
    check(box.getState().contains(pyatspi.STATE_CHECKED), "check box is checked")
    disabled = find(window, pyatspi.ROLE_PUSH_BUTTON, "Disabled")
    check(disabled is not None and not disabled.getState().contains(pyatspi.STATE_ENABLED),
          "disabled button is not enabled")

    # Text interface from the entry's text run.
    text = entry.queryText()
    check(text.getText(0, -1) == "\u4f60\u597d world",
          "entry text through the Text interface (got %r)" % (text.getText(0, -1),))
    check(text.characterCount == 8, "8 characters (got %d)" % text.characterCount)
    check(text.getNSelections() == 1 and tuple(text.getSelection(0)) == (0, 2),
          "selection covers the two Chinese characters")
    check(text.caretOffset == 2, "caret after the selection (got %d)" % text.caretOffset)
    word = text.getStringAtOffset(5, pyatspi.TEXT_GRANULARITY_WORD)
    check(word[0].strip() == "world" and word[1] == 3,
          "word at offset 5 is \"world\" from 3 (got %r)" % (tuple(word),))
    check_positions(window, button, entry, int(sys.argv[2]) if len(sys.argv) > 2 else 1)

    # Invoke the button: the app's action handler runs, the app renames it
    # and publishes only that node.
    action = button.queryAction()
    names = [action.getName(i) for i in range(action.nActions)]
    check("click" in names, "button offers a click action (%s)" % ", ".join(names))
    if "click" in names:
        action.doAction(names.index("click"))
    check(wait_for(lambda: button.name == "Saved"), "incremental update renames the button to \"Saved\"")


if __name__ == "__main__":
    try:
        main()
    except Exception as e:  # report, never hang the test
        check(False, "AT-SPI client raised %r" % (e,))
    sys.exit(min(failures, 100))
