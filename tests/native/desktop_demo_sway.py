# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# docs/checklists/phase-5.md items 3 and 4 on Linux (Wayland), done by a
# program: the desktop_demo's tray icon in a real waybar tray
# (StatusNotifierItem) and its notifications in a real mako, on a private
# headless sway:
#
#   - the icon is in the bar (its blue pixels, on a grim screenshot);
#   - a left click on it (sway's seat cursor) reaches the app;
#   - a right click opens its menu in waybar (dbusmenu), read through
#     AT-SPI; "Send a notification" shows a notification in mako with the
#     app's title, body and both action buttons;
#   - invoking "Open basket" in mako reaches the app;
#   - the menu's Quit ends the app with exit code 0.
#
#   atspi_session.sh sh desktop_demo_sway.sh <desktop_demo> desktop_demo_sway.py
import json
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import desktop_demo_x11 as dx  # noqa: E402  (AT-SPI helpers and the check counter)
import gallery_checklist_x11 as gx  # noqa: E402

check = dx.check
note = dx.note
wait_for = dx.wait_for
find = dx.find
press = dx.press
MAIN = dx.MAIN
ICON_BLUE = (0x20, 0x78, 0xF0)  # the demo's icon, outside its light stripe


def screenshot():
    """(width, height, rgb bytes) of the output, from grim's PPM."""
    data = subprocess.run(["grim", "-t", "ppm", "-"], stdout=subprocess.PIPE).stdout
    # P6\n<w> <h>\n<max>\n<pixels>
    fields = []
    pos = 0
    while len(fields) < 4:
        while data[pos:pos + 1].isspace():
            pos += 1
        if data[pos:pos + 1] == b"#":
            pos = data.index(b"\n", pos) + 1
            continue
        end = pos
        while not data[end:end + 1].isspace():
            end += 1
        fields.append(data[pos:end])
        pos = end
    pos += 1
    return int(fields[1]), int(fields[2]), data[pos:]


def find_icon(bar_height=32):
    """Centre of the demo's icon in the bar, or None."""
    w, h, px = screenshot()
    xs, ys = [], []
    for y in range(min(bar_height, h)):
        row = y * w * 3
        for x in range(w):
            i = row + x * 3
            if abs(px[i] - ICON_BLUE[0]) < 24 and abs(px[i + 1] - ICON_BLUE[1]) < 24 and \
                    abs(px[i + 2] - ICON_BLUE[2]) < 24:
                xs.append(x)
                ys.append(y)
    if len(xs) < 20:
        return None
    return (min(xs) + max(xs)) // 2, (min(ys) + max(ys)) // 2


OUTPUT = (1280, 800)  # desktop_demo_sway.sh's single output


class VirtualPointer:
    """vpointer_wayland: a wlr virtual pointer that stays plugged in (sway's IPC cursor commands
    reach no client while the seat has no pointer device)."""

    def __init__(self):
        self.p = subprocess.Popen([os.environ["VEXEL_VPOINTER"], str(OUTPUT[0]), str(OUTPUT[1])],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.ok = self.p.stdout.readline().strip() == "ok"

    def send(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()
        return self.p.stdout.readline().strip() == "ok"

    def close(self):
        try:
            self.send("quit")
        except Exception:
            pass
        self.p.wait(5)


POINTER = None


def click(x, y, button):
    POINTER.send("move %d %d" % (x, y))
    time.sleep(0.2)
    POINTER.send("click " + button)
    time.sleep(0.4)


def menu_item(name):
    """The waybar tray menu's item `name` (AT-SPI), or None."""
    for _app, w in dx.frames("waybar"):
        n = find(w, "menu item", name)
        if n is not None:
            return n
    return None


def notifications():
    try:
        out = subprocess.run(["makoctl", "list"], stdout=subprocess.PIPE, text=True).stdout
        data = json.loads(out)["data"][0]
    except Exception:
        return []
    found = []
    for n in data:
        def val(key):
            return n.get(key, {}).get("data")
        found.append({"id": val("id"), "summary": val("summary") or "", "body": val("body") or "",
                      "actions": val("actions") or {}})
    return found


def main():
    global POINTER
    pid = int(sys.argv[1])
    POINTER = VirtualPointer()
    check(POINTER.ok, "a virtual pointer on sway's seat")
    try:
        run(pid)
    finally:
        POINTER.close()


def run(pid):
    win = dx.window_named(MAIN, None, 20.0)
    check(win is not None, "the demo's main window on the AT-SPI bus")
    if win is None:
        return

    def status():
        return gx.status_text(win)

    def status_has(part, timeout=8.0):
        return wait_for(lambda: part in status(), timeout)

    print("---- 3. tray icon in waybar (StatusNotifierItem)", flush=True)
    check(status_has("Tray icon shown"), "the app sees its icon shown (status: %s)" % status())
    where = [None]
    check(wait_for(lambda: where.__setitem__(0, find_icon()) or where[0] is not None, 8.0),
          "the icon is in the bar (blue pixels at %s)" % (where[0],))
    if where[0] is None:
        return
    x, y = where[0]
    click(x, y, "left")
    check(status_has("Tray icon clicked"), "a left click reaches the app (status: %s)" % status())

    click(x, y, "right")
    item = [None]
    check(wait_for(lambda: item.__setitem__(0, menu_item("Send a notification")) or item[0] is not None, 6.0),
          "a right click opens the app's menu in waybar")
    for name in ("Show windows", "Quit"):
        check(menu_item(name) is not None, "the menu lists %s" % name)

    print("---- 4. notifications in mako", flush=True)
    if item[0] is not None:
        press(item[0])
    else:
        note("no menu: sending the notification with the Notify button")
        dx.press(find(win, "push button", "Notify"))
    shown = [None]

    def look():
        for n in notifications():
            if n["summary"] == MAIN:
                shown[0] = n
                return True
        return False

    check(wait_for(look, 8.0), "mako shows the notification")
    if shown[0] is None:
        return
    n = shown[0]
    check("in the basket" in n["body"], "with the app's text (%r)" % n["body"])
    acts = n["actions"] if isinstance(n["actions"], dict) else {}
    labels = sorted(v for k, v in acts.items() if k != "default")  # "default": a click on the body
    check(labels == ["Dismiss", "Open basket"], "and both buttons (%s)" % labels)
    subprocess.run(["makoctl", "invoke", "-n", str(n["id"]), "a0"])
    check(status_has("Notification: Open basket"), "\"Open basket\" reaches the app (status: %s)" % status())

    print("---- the tray menu's Quit", flush=True)
    click(x, y, "right")
    quit_item = [None]
    wait_for(lambda: quit_item.__setitem__(0, menu_item("Quit")) or quit_item[0] is not None, 6.0)
    if quit_item[0] is not None:
        press(quit_item[0])

    def ended():  # gone, or a zombie waiting for desktop_demo_sway.sh to collect its exit code
        try:
            with open("/proc/%d/stat" % pid) as f:
                return f.read().rsplit(")", 1)[1].split()[0] == "Z"
        except OSError:
            return True

    check(quit_item[0] is not None and wait_for(ended, 8.0), "Quit ends the app (its exit code: below)")

if __name__ == "__main__":
    try:
        main()
    except Exception as e:  # report, never hang the test
        check(False, "checklist raised %r" % (e,))
    print("%d check(s) failed" % dx.failures, flush=True)
    sys.exit(min(dx.failures, 100))
