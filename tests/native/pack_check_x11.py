# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# docs/checklists/phase-4.md, done by a program on the real
# widget_pack_gallery: real key presses and clicks through XTest on a
# private Xvfb, read back the way Orca reads them through AT-SPI (role,
# name, state, value, text, description) and from /proc.
#
#   x11_session.sh nowm sh atspi_session.sh sh gallery_atspi.sh \
#       <widget_pack_gallery> pack_check_x11.py
#
# Every one of the 12 pack widgets: published with its role and name,
# reachable and operated with the keyboard alone, and what a screen reader
# reads changes with it. Ends with the idle budget and the window's Close
# button.
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import pyatspi  # noqa: E402

import gallery_checklist_x11 as base  # noqa: E402

TITLE = "VexelUI Widget Pack"
base.TITLE = TITLE
failures = 0

children = base.children
walk = base.walk
find = base.find
wait_for = base.wait_for
has_state = base.has_state
text_of = base.text_of
value_of = base.value_of
center = base.center
CTRL = base.CTRL
SHIFT = base.SHIFT
ALT = base.ALT


def check(ok, what):
    global failures
    print("%s  %s" % ("PASS" if ok else "FAIL", what), flush=True)
    if not ok:
        failures += 1


def focused(window):
    return base.focused(window)


def focused_name(window):
    n = focused(window)
    try:
        return n.name if n is not None else ""
    except Exception:
        return ""


def focused_role(window):
    n = focused(window)
    try:
        return n.getRoleName() if n is not None else ""
    except Exception:
        return ""


def combo_value(node):
    """What Orca reads as a combo box's value: its text, or the Value
    interface's text where the adapter has it."""
    out = []
    try:
        out.append(node.queryText().getText(0, -1))
    except Exception:
        pass
    try:
        out.append(node.queryValue().text)
    except Exception:
        pass
    try:
        out.extend("%s" % a for a in node.getAttributes())
    except Exception:
        pass
    return " ".join(x for x in out if x)


def status(window):
    return base.status_text(window)


def roles_under(node, role):
    return [n for n in walk(node) if n is not None and n.getRoleName() == role]


class Pack:
    def __init__(self, x11, window, xwin):
        self.x11 = x11
        self.win = window
        self.xwin = xwin
        self.node = {}
        for key, role, name in (("bar", "menu bar", "Main menu"),
                                ("split", "separator", "Project and sections"),
                                ("tree", "tree", "Project"),
                                ("tabs", "page tab list", "Sections"),
                                ("progress", "progress bar", "Upload progress"),
                                ("upload", "push button", "Upload more"),
                                ("port", "spin button", "Port"),
                                ("date", "combo box", "Due date"),
                                ("color", "combo box", "Accent color"),
                                ("image", "image", "Blue gradient with a white ring")):
            self.node[key] = find(window, role, name)
            check(self.node[key] is not None, "found %s \"%s\"" % (role, name))

    def key(self, name, mods=()):
        self.x11.key(name, mods)

    def focus_until(self, predicate, key="Tab", mods=(), tries=30):
        for _ in range(tries):
            if predicate():
                return True
            self.key(key, mods)
            wait_for(lambda: False, 0.05)
        return predicate()

    def tab(self, name):
        return find(self.node["tabs"], "page tab", name)


def key_binding(node):
    try:
        action = node.queryAction()
        return action.getKeyBinding(0) if action.nActions > 0 else ""
    except Exception as e:
        return "(%s)" % type(e).__name__


def step_menu(p):
    print("---- MenuBar and Menu: Alt+mnemonic, item mnemonics, shortcuts, F10", flush=True)
    titles = [n.name for n in children(p.node["bar"])]
    check(titles == ["File", "Edit", "View", "Help"], "menu bar titles %s" % titles)
    # Orca reads mnemonics and shortcuts from the Action key binding,
    # "mnemonic;sequence;accelerator" as GTK writes it.
    file_title = children(p.node["bar"])[0]
    check(key_binding(file_title) == "<Alt>f;;", "File's key binding is <Alt>f (%r)" % key_binding(file_title))
    p.key("f", ALT)
    items = []

    def file_items():
        nonlocal items
        items = [n.name for n in roles_under(p.win, "menu item") if n.name not in titles]
        return "Save" in items

    check(wait_for(file_items), "Alt+F opens File: %s" % items)
    check(items[:4] == ["New", "Open…", "Save", "Quit"], "File menu items in order, separator not read")
    check(focused_name(p.win) == "New", "the first item has focus (%s)" % focused_name(p.win))
    new = find(p.win, "menu item", "New")
    check(new is not None and key_binding(new) == "n;;<Control>n",
          "New's key binding is mnemonic n, shortcut <Control>n (%r)" % (key_binding(new) if new else None))
    p.key("Down")
    check(wait_for(lambda: focused_name(p.win) == "Open…"), "Down moves to Open…")
    p.key("s")
    check(wait_for(lambda: status(p.win) == "File: Save"), "mnemonic S chooses Save (%s)" % status(p.win))
    check(wait_for(lambda: not any(n.name == "Save" for n in roles_under(p.win, "menu item"))),
          "the menu closes after choosing")
    p.key("n", CTRL)
    check(wait_for(lambda: status(p.win) == "File: New"), "Ctrl+N fires File > New from anywhere")
    # F10 opens the first menu; Right twice: View, on Dark mode (Edit's
    # first item is disabled and skipped). Enter toggles its check.
    p.key("F10")
    check(wait_for(lambda: focused_name(p.win) == "New"), "F10 opens File on New (%s)" % focused_name(p.win))
    p.key("Right")
    check(wait_for(lambda: focused_name(p.win) == "Select all notes"),
          "Right: Edit, skipping the disabled Find (%s)" % focused_name(p.win))
    p.key("Right")
    check(wait_for(lambda: focused_name(p.win) == "Dark mode"), "Right: View on Dark mode")
    p.key("Return")
    check(wait_for(lambda: status(p.win) == "Dark mode: on"), "Enter turns dark mode on (%s)" % status(p.win))
    p.key("d", CTRL)
    check(wait_for(lambda: status(p.win) == "Dark mode: off"), "Ctrl+D turns it off again")
    p.key("v", ALT)
    dark = None
    wait_for(lambda: find(p.win, "check menu item", "Dark mode") is not None
             or find(p.win, "menu item", "Dark mode") is not None)
    dark = find(p.win, "check menu item", "Dark mode") or find(p.win, "menu item", "Dark mode")
    check(dark is not None and not has_state(dark, pyatspi.STATE_CHECKED), "Dark mode reads unchecked")
    p.key("Escape")
    check(wait_for(lambda: find(p.win, "menu item", "Dark mode") is None
                   and find(p.win, "check menu item", "Dark mode") is None), "Escape closes the menu")


def step_tree(p):
    print("---- TreeView: virtualized rows, arrows, expand and collapse", flush=True)
    rows = roles_under(p.node["tree"], "tree item")
    check(0 < len(rows) < 60, "%d of 2,040 nodes published (only the visible rows)" % len(rows))
    first = find(p.node["tree"], "tree item", "file_01.cpp")
    check(first is not None, "file_01.cpp is on screen under the expanded src")
    if first is None:
        return
    # Orca reads "1 of 40" for a folder and "1 of 50" for a file: each set
    # gets its own group, since AT-SPI takes setsize from the container.
    def set_of(node):
        attrs = dict(a.split(":", 1) for a in node.getAttributes())
        return "%s of %s" % (attrs.get("posinset", "?"), attrs.get("setsize", "?"))
    src = find(p.node["tree"], "tree item", "src")
    check(src is not None and set_of(src) == "1 of 40", "src reads 1 of 40 (%s)" % (set_of(src) if src else None))
    check(set_of(first) == "1 of 50", "file_01.cpp reads 1 of 50 (%s)" % set_of(first))
    # "src, expanded" / "collapsed": the states from VexelUI's AccessKit patch.
    check(src is not None and has_state(src, pyatspi.STATE_EXPANDABLE) and has_state(src, pyatspi.STATE_EXPANDED),
          "src reads expandable, expanded")
    check(not has_state(first, pyatspi.STATE_EXPANDABLE), "file_01.cpp is not expandable")
    p.x11.click(*center(first))
    check(wait_for(lambda: focused_name(p.win) == "file_01.cpp"), "clicking a row focuses it")
    check(wait_for(lambda: status(p.win) == "Selected: file_01.cpp"), "and selects it")
    p.key("Down")
    check(wait_for(lambda: focused_name(p.win) == "file_02.h"), "Down moves to file_02.h")
    p.key("Left")
    check(wait_for(lambda: focused_name(p.win) == "src"), "Left on a file goes to its folder")
    p.key("Left")
    check(wait_for(lambda: find(p.node["tree"], "tree item", "file_01.cpp") is None),
          "Left on an expanded folder collapses it")
    src = find(p.node["tree"], "tree item", "src")
    check(src is not None and wait_for(lambda: has_state(src, pyatspi.STATE_COLLAPSED)
                                       and not has_state(src, pyatspi.STATE_EXPANDED)),
          "and src now reads collapsed")
    p.key("Down")
    check(wait_for(lambda: focused_name(p.win) == "include"), "Down now reaches the next folder")
    p.key("Right")
    check(wait_for(lambda: find(p.node["tree"], "tree item", "file_01.h") is not None),
          "Right expands include")
    p.key("End")
    check(wait_for(lambda: focused_name(p.win) not in ("", "include")),
          "End goes to the last row (%s)" % focused_name(p.win))
    p.key("Home")
    check(wait_for(lambda: focused_name(p.win) == "src"), "Home goes back to src")
    p.key("Return")
    check(wait_for(lambda: status(p.win) == "Opened: src"), "Enter activates the row")


def step_splitter(p):
    print("---- Splitter: the divider moves with the keyboard", flush=True)
    v0 = value_of(p.node["split"])
    check(v0 == 260, "divider at 260 px (%s)" % v0)
    check(p.focus_until(lambda: focused_role(p.win) == "separator", "Tab", SHIFT),
          "Shift+Tab from the tree reaches the divider")
    p.key("Right")
    p.key("Right")
    check(wait_for(lambda: value_of(p.node["split"]) == 280), "Right x2: 280 px (%s)" % value_of(p.node["split"]))
    p.key("Left", SHIFT)
    check(wait_for(lambda: value_of(p.node["split"]) == 279), "Shift+Left: 1 px")
    p.key("Return")
    check(wait_for(lambda: value_of(p.node["split"]) == 0), "Enter collapses the first pane")
    p.key("Return")
    check(wait_for(lambda: value_of(p.node["split"]) == 279), "Enter restores it")


def step_tabs(p):
    print("---- TabView: tabs, Ctrl+Tab, only the current page is read", flush=True)
    controls = p.tab("Controls")
    check(controls is not None and has_state(controls, pyatspi.STATE_SELECTED), "Controls is the selected tab")
    p.x11.click(*center(controls))
    check(wait_for(lambda: focused_name(p.win) == "Controls"), "clicking the tab focuses it")
    p.key("Right")
    check(wait_for(lambda: has_state(p.tab("Notes"), pyatspi.STATE_SELECTED)), "Right selects Notes")
    check(wait_for(lambda: status(p.win) == "Tab: Notes"), "the app hears the change")
    check(wait_for(lambda: find(p.win, "progress bar", "Upload progress") is None),
          "the Controls page is gone from the tree")
    p.key("Tab", CTRL)
    check(wait_for(lambda: has_state(p.tab("Data"), pyatspi.STATE_SELECTED)), "Ctrl+Tab selects Data")
    p.key("Home")
    check(wait_for(lambda: has_state(p.tab("Controls"), pyatspi.STATE_SELECTED)), "Home goes back to Controls")


def step_controls(p):
    print("---- ProgressBar, Tooltip, SpinBox, DatePicker, ColorPicker, Image", flush=True)
    # Nodes of the Controls page are published again: find them anew.
    p.__init__(p.x11, p.win, p.xwin)
    check(value_of(p.node["progress"]) == 40, "ProgressBar reads 40 (%s)" % value_of(p.node["progress"]))
    p.x11.click(*center(p.node["upload"]))
    check(wait_for(lambda: value_of(p.node["progress"]) == 50), "Upload more: the bar reads 50")
    check("Adds 10%" in (p.node["upload"].description or ""), "the button's tooltip is its description")
    p.key("Tab")
    check(wait_for(lambda: focused_name(p.win) == "Port"), "Tab reaches Port")
    tip = None

    def tooltip():
        nonlocal tip
        tip = find(p.win, "tool tip", None)
        return tip is not None

    check(wait_for(tooltip, 2.0) and "TCP port" in text_of(tip), "the tooltip shows on keyboard focus")
    check(value_of(p.node["port"]) == 8080, "Port reads 8080")
    p.key("Up")
    check(wait_for(lambda: value_of(p.node["port"]) == 8081), "Up: 8081")
    p.key("Page_Down")
    check(wait_for(lambda: value_of(p.node["port"]) == 8071), "Page Down: 10 less")
    p.x11.type("443")
    p.key("Return")
    check(wait_for(lambda: value_of(p.node["port"]) == 443), "typing 443 and Enter: 443")
    check(wait_for(lambda: status(p.win) == "Port: 443"), "the app hears it")
    p.key("Escape")
    check(wait_for(lambda: find(p.win, "tool tip", None) is None), "Escape hides the tooltip")

    p.key("Tab")
    check(wait_for(lambda: focused_name(p.win) == "Due date"), "Tab reaches Due date")
    # Orca reads a closed combo box's value from its Text interface
    # (VexelUI's AccessKit patch publishes the value there).
    date = p.node["date"]
    check(wait_for(lambda: "2026-12-15" in combo_value(date)), "Due date reads 2026-12-15 (%s)" % combo_value(date))
    check(has_state(date, pyatspi.STATE_EXPANDABLE) and has_state(date, pyatspi.STATE_COLLAPSED),
          "and expandable, collapsed")
    p.key("Down", ALT)
    check(wait_for(lambda: has_state(date, pyatspi.STATE_EXPANDED)), "Alt+Down: expanded")
    check(wait_for(lambda: len(roles_under(p.node["date"], "table cell")) == 42
                   or len(roles_under(p.win, "table cell")) >= 42),
          "Alt+Down opens a 6-week calendar grid")
    check(wait_for(lambda: "15 December 2026" in focused_name(p.win)),
          "the focused day reads in full (%s)" % focused_name(p.win))
    p.key("Right")
    check(wait_for(lambda: "16 December 2026" in focused_name(p.win)), "Right: the next day")
    p.key("Page_Down")
    check(wait_for(lambda: "16 January 2027" in focused_name(p.win)), "Page Down: a month later")
    p.key("Return")
    check(wait_for(lambda: status(p.win) == "Due date: 2027-01-16"), "Enter picks it (%s)" % status(p.win))
    check(wait_for(lambda: "2027-01-16" in combo_value(date)), "and it reads 2027-01-16 (%s)" % combo_value(date))

    p.key("Tab")
    check(wait_for(lambda: focused_name(p.win) == "Accent color"), "Tab reaches Accent color")
    p.key("F4")
    check(wait_for(lambda: "Blue" in focused_name(p.win)), "F4 opens the palette on Blue (%s)" % focused_name(p.win))
    p.key("Up")
    check(wait_for(lambda: "Gray" in focused_name(p.win) or "Navy" in focused_name(p.win)),
          "Up moves in the palette (%s)" % focused_name(p.win))
    p.key("Home")
    p.key("Return")
    check(wait_for(lambda: status(p.win).startswith("Accent color: #")), "Enter picks a color (%s)" % status(p.win))
    picked = status(p.win).split(": ", 1)[-1]
    check(wait_for(lambda: picked in combo_value(p.node["color"])),
          "Accent color reads the picked color (%s, %s)" % (combo_value(p.node["color"]), picked))

    check(p.node["image"] is not None and not has_state(p.node["image"], pyatspi.STATE_FOCUSABLE),
          "Image reads its alternative text and is not a Tab stop")


def step_text_area(p):
    print("---- TextArea: typing, lines, undo", flush=True)
    p.key("Tab", CTRL)  # from the Controls page to Notes
    area = None

    def find_area():
        nonlocal area
        area = None
        for n in walk(p.win):
            if n.name == "Notes" and n.getRoleName() not in ("page tab", "scroll pane", "panel"):
                area = n
                break
        return area is not None

    check(wait_for(find_area), "the Notes text area is published (%s)" % (area.getRoleName() if area else "-"))
    if area is None:
        return
    p.x11.click(*center(area))
    check(wait_for(lambda: focused_name(p.win) == "Notes"), "clicking the text area focuses it")
    p.key("End", CTRL)
    p.x11.type("hello")
    p.key("Return")
    p.x11.type("world")
    check(wait_for(lambda: text_of(area).rstrip("\n").endswith("hello\nworld")),
          "typed two lines (...%r)" % text_of(area)[-20:])
    p.key("z", CTRL)
    check(wait_for(lambda: not text_of(area).endswith("world")), "Ctrl+Z undoes the last word")
    p.key("y", CTRL)
    check(wait_for(lambda: text_of(area).rstrip("\n").endswith("hello\nworld")), "Ctrl+Y redoes it")
    p.key("Tab")
    check(wait_for(lambda: focused_name(p.win) != "Notes"), "Tab leaves the text area (no keyboard trap)")


def step_table(p):
    print("---- Table: virtualized rows, cells, Ctrl+End", flush=True)
    data = p.tab("Data")
    if data is not None:
        p.x11.click(*center(data))
    table = None

    def find_table():
        nonlocal table
        table = find(p.win, "table", "Files")
        return table is not None

    check(wait_for(find_table), "the Files table is published")
    if table is None:
        return
    rows = roles_under(table, "table row")
    cells = roles_under(table, "table cell") + roles_under(table, "table column header")
    check(0 < len(rows) < 60, "%d of 100,000 rows published (only the visible ones)" % len(rows))
    check(len(cells) >= 4 * 5, "rows have cells and the header has 4 columns (%d)" % len(cells))
    # Orca reads "row 5 of 100001, column 2 of 4" from Table and TableCell.
    try:
        t = table.queryTable()
        check(t.nRows == 100001 and t.nColumns == 4,
              "Table interface: %d rows x %d columns (want 100,001 with the header, 4)" % (t.nRows, t.nColumns))
        header = t.getColumnHeader(1)
        check(header is not None and header.name == "Size", "column 1's header is Size (%s)" % (header and header.name))
        cell = t.getAccessibleAt(1, 0)
        check(cell is not None and cell.name.startswith("file_"), "cell (1, 0) is the first file (%s)" % (cell and cell.name))
        tc = cell.queryTableCell() if cell is not None else None
        position = tc.position if tc is not None else None
        rc = (getattr(position, "row", None), getattr(position, "column", None))
        check(rc == (1, 0), "its TableCell position is (1, 0) (%s)" % (rc,))
        headers = [h.name for h in tc.columnHeaderCells] if tc is not None else []
        check(headers == ["Name"], "and its column header is Name (%s)" % headers)
    except Exception as e:
        check(False, "Table and TableCell interfaces (%s: %s)" % (type(e).__name__, e))
    p.x11.click(*center(rows[1] if len(rows) > 1 else table))
    check(wait_for(lambda: status(p.win).startswith("Selected: row")), "clicking a row selects it")
    p.key("Down")
    p.key("End", CTRL)
    check(wait_for(lambda: status(p.win) == "Selected: row 100000"), "Ctrl+End: the last of 100,000 rows")
    p.key("Right")
    check(wait_for(lambda: "KB" in focused_name(p.win) or focused_role(p.win) == "table cell"),
          "Right moves to the Size cell (%s)" % focused_name(p.win))
    p.key("Home", CTRL)
    check(wait_for(lambda: status(p.win) == "Selected: row 1"), "Ctrl+Home: the first row")
    p.key("Return")
    check(wait_for(lambda: status(p.win) == "Opened: row 1"), "Enter activates it")


def step_idle(pid):
    base.step12_idle(pid)


def main():
    pid = int(sys.argv[1])
    window = base.find_window()
    check(window is not None, "window '%s' on the AT-SPI bus" % TITLE)
    if window is None:
        return
    try:
        x11 = base.X11()
    except (OSError, RuntimeError) as e:
        check(False, "Xlib and XTest for real input (%s)" % e)
        return
    try:
        wait_for(lambda: x11.find(TITLE) is not None, 5.0)
        xwin = x11.find(TITLE)
        check(xwin is not None, "the gallery's X window")
        if xwin is None:
            return
        x11.focus(xwin)
        time.sleep(0.5)
        p = Pack(x11, window, xwin)
        if None in p.node.values():
            return
        for step in (step_menu, step_tree, step_splitter, step_tabs, step_controls, step_text_area, step_table):
            try:
                step(p)
            except Exception as e:  # one step's surprise must not hide the others
                check(False, "%s raised %r" % (step.__name__, e))
            x11.focus(xwin)
            x11.key("Escape")
        before = base.failures
        step_idle(pid)
        global failures
        failures += base.failures - before
        close = find(window, "push button", "Close")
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
