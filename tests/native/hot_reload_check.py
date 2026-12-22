# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# docs/checklists/phase-6.md step 7 on a real window: `python -m
# vexel.reload ui.py` with the ui.py from the checklist, then ui.py is
# edited and saved the way an editor saves it, and the window is read
# through AT-SPI (as Orca reads it) after each save:
#
#   * "Hello" becomes "Hello again" in the same window (same process, same
#     X window: rebuilt in place, not restarted)
#   * the focus stays on "Click me", where it was before the save
#   * a syntax error prints the traceback, and the app keeps running with
#     the last good UI
#   * fixing the file rebuilds it again
#
#   x11_session.sh nowm sh atspi_session.sh sh hot_reload_x11.sh \
#       <python with vexel> <PYTHONPATH> hot_reload_check.py
import os
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import pyatspi  # noqa: E402

import gallery_checklist_x11 as base  # noqa: E402

TITLE = "Hot reload check"
base.TITLE = TITLE
failures = 0

UI = '''import vexel

def build(root):
    root.add(vexel.Kind.LABEL, "%s")
    root.add(vexel.Kind.BUTTON, "Click me")
'''
BROKEN = '''import vexel

def build(root)
    root.add(vexel.Kind.LABEL, "never shown")
'''


def check(ok, what):
    global failures
    print("%s  %s" % ("PASS" if ok else "FAIL", what), flush=True)
    if not ok:
        failures += 1
    return ok


def save(path, text):
    """What an editor does on save: write a new file and move it over."""
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        f.write(text)
    os.replace(tmp, path)


def labels(window):
    return [n.name for n in base.walk(window) if n.getRoleName() == "label"]


def focused_name(window):
    n = base.focused(window)
    return (n.name or "") if n is not None else ""


def main():
    python, pythonpath = sys.argv[1], os.path.abspath(sys.argv[2])
    folder = tempfile.mkdtemp(prefix="vexel-reload-")
    ui = os.path.join(folder, "ui.py")
    save(ui, UI % "Hello")
    err_path = os.path.join(folder, "stderr.txt")
    env = dict(os.environ, PYTHONPATH=pythonpath, PYTHONDONTWRITEBYTECODE="1")
    env.pop("VEXEL_APPEARANCE", None)
    with open(err_path, "w") as err:
        proc = subprocess.Popen([python, "-m", "vexel.reload", ui, TITLE], env=env, stderr=err, cwd=folder)
    x11 = None
    try:
        window = base.find_window()
        if not check(window is not None, "python -m vexel.reload ui.py opens \"%s\"" % TITLE):
            with open(err_path, encoding="utf-8", errors="replace") as f:
                print("---- its stderr (exit %s)\n%s" % (proc.poll(), f.read()), flush=True)
            return
        check(base.wait_for(lambda: "Hello" in labels(window), 5.0), "it shows Hello (%s)" % labels(window))
        x11 = base.X11()
        base.wait_for(lambda: x11.find(TITLE) is not None, 5.0)
        xwin = x11.find(TITLE)
        if not check(xwin is not None, "its X window"):
            return
        x11.focus(xwin)
        time.sleep(0.3)
        for _ in range(4):
            if focused_name(window) == "Click me":
                break
            x11.key("Tab")
            base.wait_for(lambda: focused_name(window) == "Click me", 0.5)
        check(focused_name(window) == "Click me", "Tab: focus on Click me (%s)" % focused_name(window))

        save(ui, UI % "Hello again")
        check(base.wait_for(lambda: "Hello again" in labels(window), 5.0),
              "saved with \"Hello again\": the window shows it (%s)" % labels(window))
        check(proc.poll() is None and x11.find(TITLE) == xwin, "in the same window: rebuilt in place, not restarted")
        check(base.wait_for(lambda: focused_name(window) == "Click me", 2.0),
              "the focus stayed on Click me (%s)" % focused_name(window))

        save(ui, BROKEN)
        traceback = ""

        def reported():
            nonlocal traceback
            with open(err_path, encoding="utf-8", errors="replace") as f:
                traceback = f.read()
            return "SyntaxError" in traceback

        check(base.wait_for(reported, 5.0), "a syntax error prints the traceback (%s)"
              % (traceback.strip().splitlines()[-1] if traceback.strip() else "nothing on stderr"))
        time.sleep(0.5)
        check(proc.poll() is None, "and the app keeps running")
        check("Hello again" in labels(window) and "never shown" not in labels(window),
              "with the last good UI (%s)" % labels(window))

        save(ui, UI % "Hello, fixed")
        check(base.wait_for(lambda: "Hello, fixed" in labels(window), 5.0),
              "fixing the file rebuilds it (%s)" % labels(window))
        check(base.wait_for(lambda: focused_name(window) == "Click me", 2.0),
              "and the focus is still on Click me (%s)" % focused_name(window))
    finally:
        if x11 is not None:
            x11.close()
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
        for name in ("ui.py", "stderr.txt"):
            try:
                os.remove(os.path.join(folder, name))
            except OSError:
                pass
        try:
            import shutil
            shutil.rmtree(folder, ignore_errors=True)
        except Exception:
            pass


if __name__ == "__main__":
    try:
        main()
    except Exception as e:  # report, never hang the test
        check(False, "hot reload check raised %r" % (e,))
    print("%d check(s) failed" % failures, flush=True)
    sys.exit(min(failures, 100))
