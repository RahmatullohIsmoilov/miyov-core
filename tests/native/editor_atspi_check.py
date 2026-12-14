# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# The running text_editor (pid in argv[1]) read through AT-SPI with pyatspi,
# the way Orca reads it: the window, its buttons and the document's text
# (Text interface: characters, words, lines, caret, selection), actions,
# and the editor's idle CPU and wakeups while this client stays connected.
# Ends by pressing the window's Close button.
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
