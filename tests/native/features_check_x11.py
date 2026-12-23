# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# docs/checklists/phase-6.md ("What still needs a person", steps 1-6) done
# by a program on the real app_features_gallery: real clicks and key
# presses through XTest on a private Xvfb with a window manager, read back
# the way Orca reads them (AT-SPI roles, names, states, text, the events it
# listens to) and the way a person sees them (screen pixels).
#
#   x11_session.sh wm sh atspi_session.sh sh with_mock_desktop.sh <mock_desktop> \
#       sh features_x11.sh <app_features_gallery> features_check_x11.py
#
#   1. the desktop's accent color (mock Settings portal, first the way
#      Ubuntu 24.04 stores it, as a Yaru theme name): followed live, the
#      Accent button's presets, then back to the desktop's color
#   2. animations: the Shipping card slides out and back, Details opens
#      smoothly (frames in between on screen); with "reduce animation" on
#      (enable-animations false) both jump straight to the end
#   3. languages: every label, the row count with its plural forms, the
#      date, the currency and the calendar's first weekday in English,
#      Deutsch, Francais, Russian and O'zbek
#   4. printing: Ctrl+P, paging through the preview, the system print dialog
#      (mock Print portal), a fake CUPS printer: the PDF it gets has the
#      preview's pages, and page 1 looks like the preview's page 1
#   5. the inspector: Ctrl+Shift+I, selecting a row outlines that widget in
#      the gallery in the accent color and shows its properties; Pick
#   6. what Orca reads: the toolbar with the arrow keys, the Country combo
#      box with Alt+Down, the calendar's days with their dates, Details read
#      as expanded, the toast announced
# then the idle budget with the screen reader client connected, and Close.
#
# Not here: how the wording reads to a native speaker (Russian and O'zbek)
# and what Orca's voice sounds like: those still need a person.
import ctypes
import datetime
import os
import re
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import pyatspi  # noqa: E402
from gi.repository import Gio, GLib  # noqa: E402

import gallery_checklist_x11 as base  # noqa: E402

TITLE = "MiyovUI App Features"
base.TITLE = TITLE
failures = 0

children = base.children
walk = base.walk
find = base.find
has_state = base.has_state
text_of = base.text_of
extents = base.extents
center = base.center
CTRL = base.CTRL
SHIFT = base.SHIFT
ALT = base.ALT


def check(ok, what):
    global failures
    print("%s  %s" % ("PASS" if ok else "FAIL", what), flush=True)
    if not ok:
        failures += 1
    return ok


def note(what):
    print("NOTE  %s" % what, flush=True)


# ---- events (what Orca listens to) ---------------------------------------------------------

events = []


def on_event(ev):
    try:
        src = ev.source
        events.append((time.time(), ev.type, src.getRoleName() if src is not None else "",
                       (src.name or "") if src is not None else "", str(ev.any_data or "")))
    except Exception:
        events.append((time.time(), ev.type, "", "", ""))


def pump(seconds=0.0):
    """Deliver AT-SPI events (they arrive on GLib's main context)."""
    ctx = GLib.MainContext.default()
    end = time.time() + seconds
    while True:
        while ctx.iteration(False):
            pass
        if time.time() >= end:
            return
        time.sleep(0.01)


def wait_for(predicate, timeout=5.0):
    end = time.time() + timeout
    while time.time() < end:
        pump()
        try:
            if predicate():
                return True
        except Exception:
            pass
        time.sleep(0.04)
    pump()
    try:
        return bool(predicate())
    except Exception:
        return False


# ---- the mock desktop's settings -------------------------------------------------------------

def mock(method, args=None):
    bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
    bus.call_sync("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.miyov.MockDesktop",
                  method, args, None, Gio.DBusCallFlags.NONE, 3000, None)


# ---- screen pixels -------------------------------------------------------------------------

class Screen:
    def __init__(self, x11):
        self.x11 = x11

    def grab(self, x, y, w, h):
        """(w, h, bytes BGRX rows) of the screen at x, y."""
        img = self.x11.x.XGetImage(self.x11.dpy, self.x11.root, int(x), int(y), int(w), int(h), 0xFFFFFFFF, 2)
        if not img:
            return None
        im = img.contents
        data = ctypes.string_at(im.data, im.bytes_per_line * im.height)
        stride = im.bytes_per_line
        self.x11.x.XFree(im.data)
        self.x11.x.XFree(img)
        return (int(w), int(h), stride, data)

    @staticmethod
    def pixels(shot, step=1):
        w, h, stride, data = shot
        for yy in range(0, h, step):
            row = yy * stride
            for xx in range(0, w, step):
                i = row + xx * 4
                yield data[i + 2], data[i + 1], data[i]

    @staticmethod
    def share_near(shot, rgb, tol=28, step=1):
        n = hits = 0
        for p in Screen.pixels(shot, step):
            n += 1
            if abs(p[0] - rgb[0]) <= tol and abs(p[1] - rgb[1]) <= tol and abs(p[2] - rgb[2]) <= tol:
                hits += 1
        return hits / max(1, n)

    @staticmethod
    def differ(a, b, step=6, tol=24):
        """Share of sampled pixels that differ between two grabs of one rect."""
        if a is None or b is None:
            return 1.0
        n = d = 0
        for pa, pb in zip(Screen.pixels(a, step), Screen.pixels(b, step)):
            n += 1
            if abs(pa[0] - pb[0]) > tol or abs(pa[1] - pb[1]) > tol or abs(pa[2] - pb[2]) > tol:
                d += 1
        return d / max(1, n)


def to_rgb(c):
    return tuple(int(round(v * 255)) for v in c)


def hex_rgb(s):
    s = s.lstrip("#")
    return int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16)


# ---- the gallery -----------------------------------------------------------------------------

class Gallery:
    def __init__(self, x11, window, xwin):
        self.x11 = x11
        self.win = window
        self.xwin = xwin
        self.screen = Screen(x11)
        self.toolbar = find(window, "tool bar", "Main")
        self.language = find(window, "combo box", "Language")
        self.status = find(window, "status bar")
        for what, node in (("tool bar Main", self.toolbar), ("combo box Language", self.language),
                           ("the calendar", self.calendar), ("the status bar", self.status)):
            check(node is not None, "found %s" % what)

    def ok(self):
        return None not in (self.toolbar, self.language, self.calendar, self.status)

    @property
    def calendar(self):
        """Looked up each time: when the card is hidden and shown again, its
        nodes leave the AT-SPI tree and come back as new objects."""
        for n in walk(self.win):
            if n.getRoleName() == "table" and n.parent is not None and n.parent.getRoleName() == "panel" \
                    and find(n.parent, "push button", "Previous month") is not None:
                return n.parent
        return None

    def key(self, name, mods=()):
        self.x11.key(name, mods)
        pump()

    def click(self, node):
        self.x11.click(*center(node))
        pump()

    def button(self, name):
        return find(self.toolbar, None, name)

    def card(self):
        for n in walk(self.win):
            if n.getRoleName() == "panel" and find(n, "combo box", "Country") is not None and n.name:
                return n
        return None

    def grid(self):
        return find(self.calendar, "table")

    def cells(self):
        g = self.grid()
        return [c for c in children(g) if c is not None] if g is not None else []

    def selected_day(self):
        for c in self.cells():
            if has_state(c, pyatspi.STATE_SELECTED):
                return c
        return None

    def count_label(self):
        labels = [n for n in children(self.status) if n is not None and n.getRoleName() == "label"]
        return text_of(labels[0]) if labels else ""

    def language_labels(self):
        """The date and the amount under the language box."""
        panel = self.language.parent
        return [text_of(n) for n in children(panel) if n is not None and n.getRoleName() == "label"]

    def focused(self, window=None):
        return base.focused(window or self.win)

    def focus_name(self, window=None):
        n = self.focused(window)
        return (n.name or "") if n is not None else ""

    def tab_to(self, predicate, key="Tab", mods=(), tries=40):
        seen = []
        for _ in range(tries):
            if wait_for(predicate, 0.15):
                return True
            seen.append(self.focus_name())
            self.key(key, mods)
        if wait_for(predicate, 0.5):
            return True
        note("focus went through: %s" % " > ".join(seen))
        return False

    def front(self):
        self.x11.focus(self.xwin)
        time.sleep(0.1)


def dump(node, depth=0):
    """The subtree as a screen reader sees it (printed when a check fails)."""
    for c in children(node):
        if c is None:
            continue
        print("      %s%s \"%s\" text=\"%s\"" % ("  " * depth, c.getRoleName(), c.name, text_of(c)[:60]))
        if depth < 8:
            dump(c, depth + 1)


def other_window(title_prefix):
    desktop = pyatspi.Registry.getDesktop(0)
    for app in children(desktop):
        for w in children(app):
            if w is not None and (w.name or "").startswith(title_prefix):
                return w
    return None


# ---- 1. the desktop's accent color -----------------------------------------------------------

def hue_of(rgb):
    import colorsys
    h, l, sat = colorsys.rgb_to_hls(*(v / 255.0 for v in rgb))
    return h * 360.0, sat, l


def dominant(shot):
    """The most common saturated color of a grab (quantized), or None."""
    counts = {}
    for p in Screen.pixels(shot, 2):
        h, sat, light = hue_of(p)
        if sat < 0.3 or light < 0.12 or light > 0.92:
            continue  # white, grey, black: the surface and the text
        q = (p[0] // 8, p[1] // 8, p[2] // 8)
        counts[q] = counts.get(q, 0) + 1
    if not counts:
        return None
    q = max(counts, key=counts.get)
    return (q[0] * 8 + 4, q[1] * 8 + 4, q[2] * 8 + 4)


def day_color(g):
    day = g.selected_day()
    if day is None:
        return None
    shot = g.screen.grab(*extents(day))
    return dominant(shot) if shot is not None else None


def same_hue(rgb, accent, tol=12.0):
    """The theme keeps the accent's hue and may darken it (3:1 against the
    window, so light accents such as orange are drawn a little darker)."""
    if rgb is None:
        return False
    a = hue_of(to_rgb(accent))[0]
    b = hue_of(rgb)[0]
    return min(abs(a - b), 360.0 - abs(a - b)) <= tol


def hexs(rgb):
    return "#%02X%02X%02X" % rgb if rgb is not None else "none"


def step_accent(g):
    print("---- 1. the desktop's accent color, followed live", flush=True)
    day = g.selected_day()
    check(day is not None, "the calendar has a selected day (%s)" % (day.name if day else None))
    if day is None:
        return
    purple = (0.55, 0.25, 0.85)
    teal = (0.05, 0.50, 0.55)
    # Ubuntu 24.04 first: no accent color in the portal, only the name of the
    # GTK theme (Settings > Appearance > Color). Later the portal's wins.
    for theme, c in (("Yaru-magenta", "#B34CB3"), ("Yaru-blue-dark", "#0073E5")):
        mock("SetGtkTheme", GLib.Variant("(s)", (theme,)))
        c = tuple(int(c[i:i + 2], 16) / 255.0 for i in (1, 3, 5))
        check(wait_for(lambda: same_hue(day_color(g), c), 4.0),
              "Ubuntu 24.04's %s theme, accent %s: the selected day follows (%s)"
              % (theme, hexs(to_rgb(c)), hexs(day_color(g))))
    for name, c in (("purple", purple), ("teal", teal)):
        mock("SetAccent", GLib.Variant("(ddd)", c))
        check(wait_for(lambda: same_hue(day_color(g), c), 4.0),
              "the desktop's accent changes to %s %s: the selected day follows (%s)"
              % (name, hexs(to_rgb(c)), hexs(day_color(g))))
    # The Accent button: three presets, then the desktop's color again.
    presets = [("pink", (0.85, 0.20, 0.45)), ("green", (0.10, 0.55, 0.35)), ("orange", (0.95, 0.55, 0.10)),
               ("the desktop's teal again", teal)]
    accent = g.button("Accent")
    for name, c in presets:
        g.click(accent)
        check(wait_for(lambda: same_hue(day_color(g), c), 3.0),
              "Accent: %s %s (the selected day: %s)" % (name, hexs(to_rgb(c)), hexs(day_color(g))))
    # A desktop change still reaches the app after the presets.
    mock("SetAccent", GLib.Variant("(ddd)", purple))
    check(wait_for(lambda: same_hue(day_color(g), purple), 4.0),
          "and a later desktop change is followed again (purple: %s)" % hexs(day_color(g)))


# ---- 2. animations ---------------------------------------------------------------------------

def film(g, rect, seconds):
    x, y, w, h = rect
    frames = []
    end = time.time() + seconds
    while time.time() < end:
        frames.append(g.screen.grab(x, y, w, h))
    return frames


# The window goes from one whole frame to the next (the software backend
# copies each frame onto it with one request), so a grab never shows half
# of one and half of the next: a jump to the end shows no picture in between.
def between(frames, first, last):
    """Frames that look like neither the first nor the last picture. When the two differ only
    a little (a white card on a light window is mostly text), a frame counts as in between once
    it is a quarter of that away from both."""
    tol = min(0.03, Screen.differ(first, last) / 4.0)
    return [f for f in frames if Screen.differ(f, first) > tol and Screen.differ(f, last) > tol]


def row_matches(a, b, yy, tol=24):
    """True when row yy of two grabs of one rect is the same picture (98% of it)."""
    w, h, stride, da = a
    db = b[3]
    row = yy * stride
    n = d = 0
    for xx in range(0, w, 2):
        i = row + xx * 4
        n += 1
        if abs(da[i] - db[i]) > tol or abs(da[i + 1] - db[i + 1]) > tol or abs(da[i + 2] - db[i + 2]) > tol:
            d += 1
    return d <= n * 0.02


def explain_between(mid, first, last, what):
    """What a grab in between was: a torn grab (each row from the frame before or
    the frame after, split at some line) or a picture of its own (a frame the
    app really showed). The first one is saved as a PPM next to the test, to
    look at."""
    if not mid:
        return ""
    notes = []
    for f in mid[:3]:
        h = f[1]
        labels = []
        for yy in range(h):
            new, old = row_matches(f, last, yy), row_matches(f, first, yy)
            labels.append("same" if new and old else "new" if new else "old" if old else "?")
        if "?" not in labels:
            # Rows alike in both frames say nothing; the others show where the
            # grab switched from one frame to the other.
            runs = []
            for yy, l in enumerate(labels):
                if l == "same":
                    continue
                if not runs or runs[-1][0] != l:
                    runs.append([l, yy, yy])
                runs[-1][2] = yy
            notes.append("torn grab (rows from the frame after, then from the frame before): " +
                         ", ".join("rows %d-%d %s" % (a, b, l) for l, a, b in runs))
        else:
            odd = labels.count("?")
            notes.append("a picture of its own (%d of %d rows match neither the frame before nor after)" % (odd, h))
    w, h, stride, data = mid[0]
    path = os.path.join(os.getcwd(), "features-%s.ppm" % what.replace(" ", "-"))
    try:
        with open(path, "wb") as out:
            out.write(b"P6 %d %d 255\n" % (w, h))
            for yy in range(h):
                row = yy * stride
                out.write(bytes(v for xx in range(w) for v in (data[row + xx * 4 + 2], data[row + xx * 4 + 1],
                                                              data[row + xx * 4])))
        notes.append("saved %s" % path)
    except OSError:
        pass
    return "; " + "; ".join(notes)


def toggle_card(g, rect):
    """Click Animate (the pointer is on it): the grabs of the next 0.7 s."""
    g.x11.button(1, True)
    g.x11.button(1, False)
    return film(g, rect, 0.7)


def wait_for_picture(g, rect, wanted, timeout):
    """The last grab of rect, and how long after the call it looked like `wanted` (None: never)."""
    start = time.time()
    while True:
        now = g.screen.grab(*rect)
        if Screen.differ(now, wanted) < 0.03:
            return now, time.time() - start
        if time.time() - start > timeout:
            return now, None
        time.sleep(0.02)


def step_animations(g, reduced):
    what = "reduce animation on: jumps to the end" if reduced else "animations"
    print("---- 2. %s" % what, flush=True)
    card = g.card()
    check(card is not None, "the Shipping card is shown (%s)" % (card.name if card else None))
    if card is None:
        return
    rect = extents(card)
    animate = g.button("Animate")
    g.x11.move(*center(animate))
    time.sleep(0.2)
    # The card looks different from both ends for only about 50 ms of its
    # 220 ms transition: a slow machine that stalls once in that moment shows
    # none of it. Film again then, up to three times; an app that really
    # jumps to the end does so every time.
    for attempt in range(1 if reduced else 3):
        if attempt > 0:
            note("no frames in between seen (%s): filming the card again" % missed)
        shown = g.screen.grab(*rect)
        hide = toggle_card(g, rect)
        check(wait_for(lambda: g.card() is None, 2.0), "Animate: the card is gone for the screen reader too")
        time.sleep(0.1)
        gone = g.screen.grab(*rect)
        out = between(hide, shown, gone)
        check(Screen.differ(shown, gone) > 0.03,
              "and from the screen (%.0f%% of it changed)" % (100 * Screen.differ(shown, gone)))
        show = toggle_card(g, rect)
        # A busy machine may still be sliding it in after the 0.7 s. That is
        # late, not wrong: wrong is a card that never looks as before.
        back, late = wait_for_picture(g, rect, shown, 2.0)
        into = between(show, gone, back)
        check(wait_for(lambda: g.card() is not None, 2.0), "Animate again: the card is back")
        check(late is not None, "and looks as before (%.1f%% differs)" % (100 * Screen.differ(back, shown)))
        if late is not None and late > 0.05:
            note("the app was slow: the card was complete %.0f ms after the film" % (1000 * late))
        if len(out) >= 2 and len(into) >= 2:
            break
        missed = "%d of %d grabs out, %d of %d back in" % (len(out), len(hide), len(into), len(show))
    if reduced:
        check(len(out) == 0, "no frames in between: %d of %d grabs%s"
              % (len(out), len(hide), explain_between(out, shown, gone, "hide")))
        check(len(into) == 0, "no frames in between: %d of %d grabs%s"
              % (len(into), len(show), explain_between(into, gone, back, "show")))
    else:
        check(len(out) >= 2, "it slides and fades: %d of %d grabs in between" % (len(out), len(hide)))
        check(len(into) >= 2, "it slides back in: %d of %d grabs in between" % (len(into), len(show)))
    # Details: the expander opens smoothly, or at once with reduced motion.
    details = find(g.win, "push button", "Details")
    check(details is not None and not has_state(details, pyatspi.STATE_EXPANDED), "Details reads collapsed")
    if details is None:
        return
    x, y, w, h = extents(details)
    area = (x, y, w, 150)
    closed = g.screen.grab(*area)
    g.x11.move(*center(details))
    time.sleep(0.2)
    g.x11.button(1, True)
    g.x11.button(1, False)
    frames = film(g, area, 0.6)
    opened = g.screen.grab(*area)
    mid = between(frames, closed, opened)
    check(wait_for(lambda: has_state(find(g.win, "push button", "Details"), pyatspi.STATE_EXPANDED), 2.0),
          "Details reads expanded")
    check(wait_for(lambda: find(g.win, "check box", "Gift wrap") is not None, 2.0), "its Gift wrap box is shown")
    if reduced:
        check(len(mid) == 0, "Details opens at once: %d of %d grabs in between%s"
              % (len(mid), len(frames), explain_between(mid, closed, opened, "details")))
    else:
        check(len(mid) >= 2, "Details opens smoothly: %d of %d grabs in between" % (len(mid), len(frames)))
    g.x11.button(1, True)
    g.x11.button(1, False)
    check(wait_for(lambda: not has_state(find(g.win, "push button", "Details"), pyatspi.STATE_EXPANDED), 2.0),
          "and closes again")
    time.sleep(0.6)


# ---- 3. languages ----------------------------------------------------------------------------

TOOLBAR = {
    "en": ["Animate", "Accent", "Bigger text", "Notify", "Print", "Inspector"],
    "de": ["Animieren", "Akzent", "Größerer Text", "Benachrichtigen", "Drucken", "Inspektor"],
    "fr": ["Animer", "Accent", "Texte plus grand", "Notifier", "Imprimer", "Inspecteur"],
    "ru": ["Анимация", "Акцент", "Крупнее", "Уведомить", "Печать", "Инспектор"],
    "uz": ["Animatsiya", "Urg'u", "Kattaroq matn", "Xabar berish", "Chop etish", "Inspektor"],
}
# The row count for 5,000, 10, 3 and 1 rows (CLDR plural rules: Russian
# has one / few / many, the others one / other).
COUNTS = {
    "en": ["5,000 files", "10 files", "3 files", "1 file"],
    "de": ["5.000 Dateien", "10 Dateien", "3 Dateien", "1 Datei"],
    "fr": ["5\u202f000 fichiers", "10 fichiers", "3 fichiers", "1 fichier"],
    "ru": ["5\u00a0000 файлов", "10 файлов", "3 файла", "1 файл"],
    "uz": ["5\u00a0000 fayl", "10 fayl", "3 fayl", "1 fayl"],
}
FILTERS = ["", "file_000", "3307", "file_0001."]
MONEY = {
    "en": "€1,234,567.89",
    "de": "1.234.567,89\u00a0€",
    "fr": "1\u202f234\u202f567,89\u00a0€",
    "ru": "1\u00a0234\u00a0567,89\u00a0€",
    "uz": "1\u00a0234\u00a0567,89\u00a0€",
}
MONTHS = {
    "en": ["January", "February", "March", "April", "May", "June", "July", "August", "September", "October",
           "November", "December"],
    "de": ["Januar", "Februar", "März", "April", "Mai", "Juni", "Juli", "August", "September", "Oktober",
           "November", "Dezember"],
    "fr": ["janvier", "février", "mars", "avril", "mai", "juin", "juillet", "août", "septembre", "octobre",
           "novembre", "décembre"],
    "ru": ["января", "февраля", "марта", "апреля", "мая", "июня", "июля", "августа", "сентября", "октября",
           "ноября", "декабря"],
    "uz": ["yanvar", "fevral", "mart", "aprel", "may", "iyun", "iyul", "avgust", "sentabr", "oktabr", "noyabr",
           "dekabr"],
}
WEEKDAYS = {  # Monday first
    "en": ["Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"],
    "de": ["Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag", "Samstag", "Sonntag"],
    "fr": ["lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi", "dimanche"],
    "ru": ["понедельник", "вторник", "среда", "четверг", "пятница", "суббота", "воскресенье"],
    "uz": ["dushanba", "seshanba", "chorshanba", "payshanba", "juma", "shanba", "yakshanba"],
}
FIRST_WEEKDAY = {"en": "Sunday", "de": "Montag", "fr": "lundi", "ru": "понедельник", "uz": "dushanba"}
LANGUAGES = [("de", "Deutsch"), ("fr", "Français"), ("ru", "Русский"), ("uz", "O'zbek"), ("en", "English")]


def pick_language(g, name):
    g.click(g.language)
    item = None

    def listed():
        nonlocal item
        item = None
        for n in walk(g.win):
            if n.getRoleName() in ("menu item", "list item", "option") and n.name == name:
                item = n
                return True
        return False

    if not wait_for(listed, 2.0):
        g.key("Escape")
        return False
    g.click(item)
    return wait_for(lambda: text_of(g.language) == name, 2.0)


KEYSYMS = {"_": ("minus", SHIFT), ".": ("period", ()), "-": ("minus", ()), " ": ("space", ())}


def type_filter(g, text):
    search = find(g.win, "entry", None)
    for n in walk(g.win):
        if n.getRoleName() == "entry" and n.name in ("Filter files",):
            search = n
    g.click(search)
    g.key("a", CTRL)
    g.key("BackSpace")
    for ch in text:
        g.key(*KEYSYMS.get(ch, (ch, ())))
    pump(0.1)


a11y_bus = None


def locale_of(node):
    """The node's AT-SPI Locale, straight from the app: libatspi asks once
    per object and then repeats its first answer."""
    global a11y_bus
    if a11y_bus is None:
        a11y_bus = Gio.DBusConnection.new_for_address_sync(
            os.environ["AT_SPI_BUS_ADDRESS"], Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT
            | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, None, None)
    return a11y_bus.call_sync(node.app.bus_name, node.path, "org.freedesktop.DBus.Properties", "Get",
                              GLib.Variant("(ss)", ("org.a11y.atspi.Accessible", "Locale")), None,
                              Gio.DBusCallFlags.NONE, 3000, None).unpack()[0]


def step_languages(g):
    print("---- 3. languages: labels, plurals, date, currency, first weekday", flush=True)
    today = datetime.date.today()
    for code, name in LANGUAGES:
        if not check(pick_language(g, name), "%s chosen in the Language box" % name):
            continue
        names = [n.name for n in children(g.toolbar) if n is not None and n.getRoleName() != "separator"]
        check(wait_for(lambda: [n.name for n in children(g.toolbar) if n is not None
                                and n.getRoleName() != "separator"] == TOOLBAR[code], 2.0),
              "%s: the toolbar reads %s" % (code, " | ".join(names)))
        # The language Orca picks its voice from, inherited from the window.
        locales = [locale_of(n) for n in (g.win, g.toolbar, g.status)]
        check(locales == [code] * 3, "%s: the window, toolbar and status bar say they are in it (%s)"
              % (code, ", ".join(locales)))
        card = g.card()
        check(card is not None and card.name == {"en": "Shipping", "de": "Versand", "fr": "Livraison",
                                                 "ru": "Доставка", "uz": "Yetkazish"}[code],
              "%s: the card is \"%s\"" % (code, card.name if card else None))
        labels = g.language_labels()
        date = labels[0] if labels else ""
        month = MONTHS[code][today.month - 1]
        weekday = WEEKDAYS[code][today.weekday()]
        check(month in date and weekday.lower() in date.lower() and str(today.year) in date
              and str(today.day) in date, "%s: the date \"%s\" (%s, %s)" % (code, date, weekday, month))
        money = labels[1] if len(labels) > 1 else ""
        check(money == MONEY[code], "%s: the amount \"%s\" (want \"%s\")" % (code, money, MONEY[code]))
        # The second week is all in the month: its first day is the first
        # weekday (read through the Table interface, as Orca does).
        first = ""
        try:
            cell = g.grid().queryTable().getAccessibleAt(1, 0)
            first = cell.name if cell is not None else ""
        except Exception as e:
            first = "(%s)" % type(e).__name__
        if not check(first.lower().startswith(FIRST_WEEKDAY[code].lower()),
                     "%s: the calendar's weeks start on %s (first cell \"%s\")" % (code, FIRST_WEEKDAY[code], first)):
            note("cells: %s" % [(c.getRoleName(), c.name) for c in g.cells()[:9]])
        for text, want in zip(FILTERS, COUNTS[code]):
            if text or code != LANGUAGES[0][0]:
                type_filter(g, text)
            got = ""

            def counted():
                nonlocal got
                got = g.count_label()
                return got == want

            check(wait_for(counted, 2.0), "%s: filter \"%s\": \"%s\" (want \"%s\")" % (code, text, got, want))
        type_filter(g, "")
        note("%s as shown: status \"%s\", %s" % (code, text_of(g.status), " / ".join(names)))
    check(wait_for(lambda: g.count_label() == "5,000 files", 2.0), "back in English with all 5,000 rows")


# ---- 4. printing -----------------------------------------------------------------------------

def pdf_pages(data):
    return len(re.findall(rb"/Type\s*/Page(?![s\w])", data))


def pdf_first_image(data):
    """(width, height, RGB bytes) of the first image XObject (our PDF writer)."""
    m = re.search(rb"/Width (\d+) /Height (\d+)[^>]*?/Filter /FlateDecode[^>]*?/Length (\d+)\s*>>\s*stream\r?\n", data)
    if m is None:
        m = re.search(rb"/Width (\d+)\s*/Height (\d+).*?/Length (\d+).*?stream\r?\n", data, re.S)
    if m is None:
        return None
    w, h, n = int(m.group(1)), int(m.group(2)), int(m.group(3))
    raw = zlib.decompress(data[m.end():m.end() + n])
    return w, h, raw


def column_at_banner(get, w, h):
    """x just inside the left end of the dark banner at the top of a page:
    every row's bar starts there."""
    for yy in range(0, min(h, h // 4)):
        for xx in range(w):
            p = get(xx, yy)
            if abs(p[0] - 38) < 30 and abs(p[1] - 89) < 30 and abs(p[2] - 191) < 30:
                return xx + 2
    return w // 8


def bands(column):
    """Runs (2 pixels or more: not an edge's antialiasing) of light blue (the
    table's rows) and dark blue (the banner) down a column of RGB pixels."""
    runs = []
    for p in column:
        kind = "dark" if abs(p[0] - 38) < 30 and abs(p[1] - 89) < 30 and abs(p[2] - 191) < 30 else \
            "light" if abs(p[0] - 217) < 20 and abs(p[1] - 224) < 20 and abs(p[2] - 242) < 20 else None
        if runs and runs[-1][0] == kind:
            runs[-1][1] += 1
        else:
            runs.append([kind, 1])
    dark = sum(1 for k, n in runs if k == "dark" and n >= 2)
    light = sum(1 for k, n in runs if k == "light" and n >= 2)
    return dark, light


def step_print(g):
    print("---- 4. printing: preview, the print dialog, the PDF", flush=True)
    out = os.environ.get("MIYOV_TEST_PRINTED", "")
    g.front()
    g.key("p", CTRL)
    preview = None

    def opened():
        nonlocal preview
        preview = other_window("Print preview")
        return preview is not None

    if not check(wait_for(opened, 5.0), "Ctrl+P opens the print preview"):
        return
    page = None

    def page_label(want=None):
        nonlocal page
        for n in walk(preview):
            if n.getRoleName() == "label" and text_of(n).startswith("Page "):
                page = text_of(n)
                return want is None or page == want
        return False

    check(wait_for(lambda: page_label("Page 1 of 20"), 3.0), "it shows \"%s\" (5,000 rows, 40 a page, 20 at most)" % page)
    total = 20
    image = None
    for n in walk(preview):
        if n.getRoleName() == "image":
            image = n
    # Tall enough for the whole page at 100% (it opens 960x760), so it can
    # be compared with the PDF; zoomed out only if it still does not fit.
    xprev = g.x11.find(preview.name)
    if xprev is not None:
        g.x11.x.XMoveResizeWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_int,
                                              ctypes.c_uint, ctypes.c_uint]
        g.x11.x.XMoveResizeWindow(g.x11.dpy, xprev, 0, 0, 960, 1040)
        g.x11.x.XSync(g.x11.dpy, 0)
        wait_for(lambda: extents(preview)[3] >= 1000, 3.0)
        time.sleep(0.4)
        for n in walk(preview):
            if n.getRoleName() == "image":
                image = n
    window_rect = extents(preview)
    for _ in range(4):
        if image is None or extents(image)[1] + extents(image)[3] <= window_rect[1] + window_rect[3] - 40:
            break
        g.x11.key("minus", CTRL)
        time.sleep(0.3)
        for n in walk(preview):
            if n.getRoleName() == "image":
                image = n
    time.sleep(0.3)
    image_rect = extents(image) if image is not None else None
    shot1 = g.screen.grab(*image_rect) if image is not None else None
    for want in ("Page 2 of 20", "Page 3 of 20"):
        g.x11.key("Next")
        check(wait_for(lambda: page_label(want), 2.0), "Page Down: %s" % page)
    g.x11.key("Prior")
    g.x11.key("Prior")
    check(wait_for(lambda: page_label("Page 1 of 20"), 2.0), "Page Up twice: back on page 1")
    printer = find(preview, "combo box", "Printer")
    check(printer is not None and text_of(printer) == "miyov-test-pdf",
          "the printer box lists the fake CUPS printer (%s)" % (text_of(printer) if printer else None))
    system = find(preview, "push button", "System dialog…")
    if not check(system is not None, "the preview has a System dialog… button"):
        return
    # Keyboard, as Orca users do: focus starts on Print, and the button
    # before it in the toolbar is System dialog….
    check(wait_for(lambda: g.focus_name(preview) == "Print", 2.0), "focus starts on Print (%s)" % g.focus_name(preview))
    g.x11.key("Left")
    check(wait_for(lambda: g.focus_name(preview) == "System dialog…", 2.0),
          "Left in its toolbar: System dialog… (%s)" % g.focus_name(preview))
    g.x11.key("Return")
    pdf = os.path.join(out, "job1.pdf")
    if not check(wait_for(lambda: os.path.exists(pdf) and os.path.getsize(pdf) > 0, 20.0),
                 "the system print dialog (portal) answers miyov-test-pdf, and lp gets a PDF"):
        p = other_window("Print preview")
        note("the preview says: %s" % " | ".join(text_of(n) for n in walk(p) if n.getRoleName() == "label")
             if p is not None else "the preview is gone")
    check(wait_for(lambda: other_window("Print preview") is None, 5.0), "the preview closes once it printed")
    if not os.path.exists(pdf):
        return
    time.sleep(0.3)
    with open(pdf, "rb") as f:
        data = f.read()
    try:
        with open(os.path.join(out, "lp.log")) as f:
            note(f.read().strip())
    except OSError:
        pass
    check(data.startswith(b"%PDF-"), "it is a PDF (%d bytes)" % len(data))
    check(pdf_pages(data) == total, "with the preview's %d pages (%d)" % (total, pdf_pages(data)))
    img = pdf_first_image(data)
    if not check(img is not None, "page 1 is an image the test can read"):
        return
    w, h, raw = img
    def pdf_px(xx, yy):
        i = (yy * w + xx) * 3
        return raw[i], raw[i + 1], raw[i + 2]

    cx = column_at_banner(pdf_px, w, h)
    col = [pdf_px(cx, yy) for yy in range(h)]
    pdf_bands = bands(col)
    check(pdf_bands == (1, 40), "PDF page 1: the banner and 40 rows (%d, %d)" % pdf_bands)
    if shot1 is not None:
        sw, sh, stride, sdata = shot1

        def screen_px(xx, yy):
            i = yy * stride + xx * 4
            return sdata[i + 2], sdata[i + 1], sdata[i]

        sx = column_at_banner(screen_px, sw, sh)
        scol = [screen_px(sx, yy) for yy in range(sh)]
        if not check(bands(scol) == pdf_bands, "the same as the preview's page 1 on screen (%d, %d)" % bands(scol)):
            note("screen column at x=%d of %dx%d: %s" % (sx, sw, sh, [scol[i] for i in range(0, sh, 3)]))
    if image_rect is not None:
        check(abs(w / h - image_rect[2] / max(1, image_rect[3])) < 0.02,
              "and the same page shape (PDF %dx%d px, preview %dx%d)" % (w, h, image_rect[2], image_rect[3]))


# ---- 5. the inspector ------------------------------------------------------------------------

def props_text(inspector):
    """The properties pane: the label under the tree that names the widget."""
    for n in walk(inspector):
        if n.getRoleName() == "label" and "Bounds:" in text_of(n):
            return text_of(n)
    return ""


def outline_share(g, node, rgb):
    """The accent outline 1-2 px outside the node's top edge."""
    x, y, w, h = extents(node)
    best = 0.0
    for yy in range(y - 3, y + 2):
        shot = g.screen.grab(x + 4, yy, max(1, w - 8), 1)
        if shot is not None:
            best = max(best, Screen.share_near(shot, rgb, tol=40))
    return best


def step_inspector(g):
    print("---- 5. the inspector", flush=True)
    g.front()
    g.key("i", CTRL + SHIFT)
    inspector = None

    def opened():
        nonlocal inspector
        inspector = other_window("Inspector")
        return inspector is not None

    if not check(wait_for(opened, 5.0), "Ctrl+Shift+I opens the inspector"):
        return
    # Out of the way of the gallery, as a person would put it.
    xin = g.x11.find("Inspector")
    if xin is not None:
        g.x11.x.XMoveWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_int]
        g.x11.x.XMoveWindow(g.x11.dpy, xin, 1140, 40)
        g.x11.x.XSync(g.x11.dpy, 0)
        base.wait_for(lambda: g.x11.geometry(xin)[0] >= 1100, 3.0)
        time.sleep(0.3)
    tree = None
    wait_for(lambda: find(inspector, "tree", "Widget tree") is not None, 3.0)
    tree = find(inspector, "tree", "Widget tree")
    check(tree is not None, "with its widget tree")
    if tree is None:
        return
    row = None

    def toolbar_row():
        nonlocal row
        row = None
        for n in walk(tree):
            if n.getRoleName() == "tree item" and (n.name or "").startswith("Toolbar"):
                row = n
                return True
        return False

    check(wait_for(toolbar_row, 3.0), "the tree lists the Toolbar (%s)" % (row.name if row else None))
    if row is None:
        return
    g.x11.click(*center(row))
    text = ""

    def shows():
        nonlocal text
        text = props_text(inspector)
        return text.startswith("Toolbar") and "Bounds:" in text

    if not check(wait_for(shows, 3.0), "selecting it shows its properties: %s" % text.replace("\n", " | ")[:160]):
        dump(inspector)
    check("Accessibility: toolbar" in text, "with its role (toolbar)")
    m = re.search(r"accent (#[0-9A-Fa-f]{6})", text)
    if check(m is not None, "and the theme's accent (%s)" % (m.group(1) if m else None)):
        rgb = hex_rgb(m.group(1))
        share = 0.0

        def outlined():
            nonlocal share
            share = outline_share(g, g.toolbar, rgb)
            return share >= 0.6

        check(wait_for(outlined, 3.0), "the gallery outlines the toolbar in that accent (%.0f%% of its top edge)"
              % (100 * share))
    # Pick: the next click in the gallery selects what it lands on.
    pick = find(inspector, "push button", "Pick")
    country = find(g.win, "combo box", "Country")
    if check(pick is not None and country is not None, "Pick, then a click on the Country box"):
        g.x11.click(*center(pick))
        g.x11.click(*center(country))
        check(wait_for(lambda: props_text(inspector).startswith(("ComboBox", "TextInput")), 3.0),
              "the properties show it: %s" % props_text(inspector).split("\n")[0])
    g.front()
    g.key("i", CTRL + SHIFT)
    check(wait_for(lambda: other_window("Inspector") is None, 3.0), "Ctrl+Shift+I again closes it")
    check(wait_for(lambda: outline_share(g, g.toolbar, rgb) < 0.3, 2.0) if m else True,
          "and the outline is gone")


# ---- 6. what Orca reads ----------------------------------------------------------------------

def step_reader(g):
    print("---- 6. what Orca reads", flush=True)
    g.front()
    animate = g.button("Animate")
    g.click(animate)  # the card goes; Animate again brings it back (focus is on Animate)
    g.key("Return")
    wait_for(lambda: g.card() is not None, 2.0)
    time.sleep(0.6)
    check(wait_for(lambda: g.focus_name() == "Animate", 2.0), "focus on Animate in the toolbar (%s)" % g.focus_name())
    for key, want in (("Right", "Accent"), ("Right", "Bigger text"), ("Right", "Notify"), ("Right", "Print"),
                      ("Left", "Notify"), ("End", "Inspector"), ("Home", "Animate")):
        g.key(key)
        check(wait_for(lambda: g.focus_name() == want, 2.0), "%s: %s (the separator is skipped)" % (key, g.focus_name())
              if want == "Notify" and key == "Right" else "%s: %s" % (key, g.focus_name()))
    g.key("Tab")
    check(wait_for(lambda: g.focus_name() not in TOOLBAR["en"], 2.0),
          "Tab leaves the toolbar in one step (%s)" % g.focus_name())
    # Country: Alt+Down opens the list, Down moves through it, Escape closes.
    entry = None
    for n in walk(g.win):
        if n.getRoleName() == "entry" and n.name == "Country":
            entry = n
    check(g.tab_to(lambda: g.focused() is not None and g.focused().getRoleName() == "entry"
                   and g.focus_name() == "Country"), "Tab reaches the Country box")
    box = find(g.win, "combo box", "Country")
    g.key("Down", ALT)
    check(wait_for(lambda: has_state(find(g.win, "combo box", "Country"), pyatspi.STATE_EXPANDED), 2.0),
          "Alt+Down: Country reads expanded")
    options = []

    def listed():
        nonlocal options
        options = [n.name for n in walk(g.win) if n.getRoleName() in ("list item", "option", "menu item")]
        return len(options) >= 6

    check(wait_for(listed, 2.0), "and lists %d countries (%s...)" % (len(options), ", ".join(options[:3])))
    g.key("Down")
    check(wait_for(lambda: g.focus_name() == "Uzbekistan" or has_state(
        next((n for n in walk(g.win) if n.name == "Uzbekistan"), None), pyatspi.STATE_SELECTED), 2.0),
        "Down: Uzbekistan (%s)" % g.focus_name())
    g.key("Escape")
    check(wait_for(lambda: not has_state(find(g.win, "combo box", "Country"), pyatspi.STATE_EXPANDED), 2.0),
          "Escape closes it")
    del box, entry
    # The calendar: the focused day is read with its date.
    check(g.tab_to(lambda: g.focused() is not None and g.focused().getRoleName() in ("table cell",)),
          "Tab reaches the calendar: \"%s\"" % g.focus_name())
    start = g.focus_name()
    today = datetime.date.today()
    selected = g.selected_day()
    check(selected is not None and start == selected.name, "on the selected day, read as \"%s\"" % start)

    def label(d):
        return "%s, %s %d, %d" % (WEEKDAYS["en"][d.weekday()], MONTHS["en"][d.month - 1], d.day, d.year)

    base_day = today
    try:
        base_day = datetime.datetime.strptime(start.split(", ", 1)[1], "%B %d, %Y").date()
    except (ValueError, IndexError):
        pass
    for key, delta in (("Right", 1), ("Down", 8), ("Left", 7), ("Up", 0)):
        g.key(key)
        want = label(base_day + datetime.timedelta(days=delta))
        check(wait_for(lambda: g.focus_name() == want, 2.0), "%s: \"%s\"" % (key, g.focus_name()))
    # Details: read as expanded.
    check(g.tab_to(lambda: g.focus_name() == "Details"), "Tab reaches Details")
    g.key("space")
    check(wait_for(lambda: has_state(g.focused(), pyatspi.STATE_EXPANDED), 2.0), "Space: Details reads expanded")
    g.key("space")
    check(wait_for(lambda: not has_state(g.focused(), pyatspi.STATE_EXPANDED), 2.0), "Space again: collapsed")
    # Notify: the toast is announced.
    events.clear()
    g.click(g.button("Notify"))
    toast = None

    def toast_shown():
        nonlocal toast
        toast = None
        for n in walk(g.win):
            # A toast is a live region: STATUS ("status bar" to AT-SPI) or
            # ALERT; the window's own status bar is the one with fields.
            if n.getRoleName() in ("status bar", "alert", "notification") and "Saved" in (n.name or "") \
                    and find(n, "label", "Phase 6") is None:
                toast = n
                return True
        return False

    if not wait_for(toast_shown, 3.0):
        dump(g.win)
    check(toast is not None, "Notify: a toast \"%s\" (%s)" % (toast.name if toast else None,
                                                                       toast.getRoleName() if toast else None))
    if toast is not None:
        try:
            attrs = dict(a.split(":", 1) for a in toast.getAttributes())
        except Exception:
            attrs = {}
        note("toast attributes %s" % attrs)
        heard = [e for e in events if e[1].startswith("object:announcement") and ("Saved" in e[3] or "Saved" in e[4])]
        check(bool(heard), "Orca hears it: an announcement \"%s\" (%d)" % (heard[0][4] if heard else "", len(heard)))
    status = text_of(g.status)
    check(status == "Saved", "the status bar reads \"%s\"" % status)
    g.key("F6")
    g.key("Escape")
    check(wait_for(lambda: not toast_shown(), 6.0), "F6 then Escape dismisses the toast")


def step_idle(pid):
    print("---- idle after all of it, with the screen reader client connected", flush=True)
    time.sleep(1.5)

    def counters():
        with open("/proc/%d/stat" % pid) as f:
            parts = f.read().rsplit(")", 1)[1].split()
        ticks = int(parts[11]) + int(parts[12])
        switches = 0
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
    check(cpu <= 0.5, "idle CPU %.2f%% over %.0f s" % (cpu, secs))
    check(wakeups <= 1.0, "idle wakeups %.2f/s across all threads (budget 1/s)" % wakeups)
    # After every feature was used (the preview, the inspector, five
    # languages): budget.load.app_features_gallery's 30 MB.
    check(private / 1024.0 < 30.0, "private memory %.1f MB after using everything (budget 30 MB)" % (private / 1024.0))


def main():
    pid = int(sys.argv[1])
    for kind in ("object:state-changed:focused", "object:state-changed:expanded", "object:announcement",
                 "object:children-changed", "object:property-change:accessible-name", "object:text-changed"):
        try:
            pyatspi.Registry.registerEventListener(on_event, kind)
        except Exception as e:
            note("cannot listen to %s (%s)" % (kind, e))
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
        base.wait_for(lambda: x11.find(TITLE) is not None, 5.0)
        xwin = x11.find(TITLE)
        check(xwin is not None, "the gallery's X window")
        if xwin is None:
            return
        x11.focus(xwin)
        time.sleep(0.5)
        g = Gallery(x11, window, xwin)
        if not g.ok():
            return
        def reduce_animation(on):
            mock("SetAnimations", GLib.Variant("(b)", (not on,)))
            note("desktop setting: enable-animations %s" % ("false (reduce animation on)" if on else "true"))
            time.sleep(0.3)

        steps = [("accent", step_accent),
                 ("animations", lambda g: step_animations(g, False)),
                 ("reduce animation on", lambda g: reduce_animation(True)),
                 ("animations reduced", lambda g: step_animations(g, True)),
                 ("reduce animation off", lambda g: reduce_animation(False)),
                 ("languages", step_languages),
                 ("printing", step_print),
                 ("inspector", step_inspector),
                 ("screen reader", step_reader)]
        only = os.environ.get("MIYOV_FEATURES_STEPS", "")  # e.g. "printing,inspector" (debugging)
        for name, step in steps:
            if only and name not in only.split(","):
                continue
            try:
                step(g)
            except Exception as e:  # one step's surprise must not hide the others
                check(False, "%s raised %r" % (name, e))
            x11.focus(xwin)
            time.sleep(0.2)
        step_idle(pid)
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
