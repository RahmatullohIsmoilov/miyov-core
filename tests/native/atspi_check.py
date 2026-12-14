# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# AT-SPI client side of native.a11y.atspi: reads the tree that
# test_a11y_atspi publishes through AccessKit, the way Orca would.
#   atspi_check.py <window name>
# Prints PASS/FAIL lines; exit code = number of failures.
import sys
import time

import pyatspi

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

    states = button.getState()
    check(states.contains(pyatspi.STATE_FOCUSABLE), "button is focusable")
    check(states.contains(pyatspi.STATE_FOCUSED), "button has the keyboard focus")
    check(box.getState().contains(pyatspi.STATE_CHECKED), "check box is checked")
    disabled = find(window, pyatspi.ROLE_PUSH_BUTTON, "Disabled")
    check(disabled is not None and not disabled.getState().contains(pyatspi.STATE_ENABLED),
          "disabled button is not enabled")

    # Bounds: window client area at (100, 50) on screen, scale 1.5, button
    # at logical (10, 20, 120, 30) -> screen (115, 80, 180, 45).
    ext = button.queryComponent().getExtents(pyatspi.DESKTOP_COORDS)
    check((ext.x, ext.y, ext.width, ext.height) == (115, 80, 180, 45),
          "button extents on screen (got %d,%d %dx%d)" % (ext.x, ext.y, ext.width, ext.height))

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
    # 'w' at logical x 12 + 34, y 104, 10x20, at scale 1.5 from (100, 50).
    cx = text.getCharacterExtents(3, pyatspi.DESKTOP_COORDS)
    check(tuple(cx) == (169, 206, 15, 30), "extents of 'w' on screen (got %s)" % (tuple(cx),))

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
