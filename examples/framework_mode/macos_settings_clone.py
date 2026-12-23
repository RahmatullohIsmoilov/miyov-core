# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""A settings window in the style of macOS (Framework Mode).

It has the macOS window buttons on every system, a searchable sidebar, and
pages that fade in. Appearance changes the look of the app at once. The other
settings are examples: they keep their values in signals, and change nothing
on your computer.

    pip install miyov-ui
    python macos_settings_clone.py

It needs nothing but miyov-ui.
"""

import argparse

import miyov as mv

ACCENTS = {"Blue": "#0a7aff", "Purple": "#a550a7", "Pink": "#f74f9e", "Red": "#ff5257", "Orange": "#f7821b",
           "Green": "#62ba46", "Graphite": "#8c8c8c"}

FILL = mv.Style(grow=1, shrink=1, basis=0, align="stretch")  # the room that is left, with full-width children
PAGE = mv.Style(width="100%", padding=(8, 8, 0, 16), gap=16, align="stretch")
SECTION = mv.Style(padding=(4, 16), gap=0, align="stretch", corner_radius=10)
ROW = mv.Style(align="center", gap=12, padding=(9, 0), min_height=46)
NOTE = mv.Style(font_size=12)


# ---- the parts every page is made of ------------------------------------------------------------

class Section(mv.Card):
    """A card of setting rows with a line between them."""

    def __init__(self, **options):
        super().__init__(style=SECTION, **options)
        self._rows = 0

    def row(self, title, note=None):
        """A new row; the control made in its ``with`` block goes to the right."""
        with self:
            if self._rows:
                mv.Separator()
            self._rows += 1
            row = mv.Row(style=ROW)
        with row:
            with mv.Column(style=mv.Style(grow=1, shrink=1, gap=2)):
                mv.Label(title)
                if note is not None:
                    mv.Label(note, style=NOTE, opacity=0.65)
        return row

    def toggle(self, title, value, note=None, **options):
        with self.row(title, note):
            return mv.Toggle(checked=value, accessible_label=title, **options)

    def choice(self, title, items, selected=0, note=None, **options):
        with self.row(title, note):
            return mv.Dropdown(items, selected, accessible_label=title, style=mv.Style(width=170), **options)

    def slider(self, title, value, note=None, **options):
        with self.row(title, note):
            return mv.Slider(value, accessible_label=title, style=mv.Style(width=220), **options)

    def value(self, title, text):
        with self.row(title):
            mv.Label(text, opacity=0.65)


# ---- the pages ----------------------------------------------------------------------------------

def wifi(app):
    on = mv.Signal(True)
    joined = mv.Signal("Home")
    with Section() as section:
        section.toggle("Wi-Fi", on, on.map(lambda on: "Connected" if on else "Off"))
    with mv.Column(style=mv.Style(gap=16, align="stretch"), visible=on) as networks:
        mv.Label("Known networks", style=mv.Style(font_weight=mv.FontWeight.SEMIBOLD))
        with Section() as section:
            for name in ("Home", "Office", "Coffee shop"):
                with section.row(name):
                    mv.Label("Connected", opacity=0.65, visible=joined.map(lambda now, name=name: now == name))
                    mv.Button("Connect", lambda name=name: setattr(joined, "value", name),
                              accessible_label=f"Connect to {name}",
                              visible=joined.map(lambda now, name=name: now != name))
    networks.set_transition(mv.Transition.FADE)
    with Section() as section:
        section.choice("Ask to join networks", ["Off", "Notify", "Ask"], 1)
        section.toggle("Ask to join hotspots", True)


def bluetooth(app):
    on = mv.Signal(True)
    with Section() as section:
        section.toggle("Bluetooth", on, "This computer can be found while this page is open.")
    mv.Label("My devices", style=mv.Style(font_weight=mv.FontWeight.SEMIBOLD))
    with Section(enabled=on) as section:
        for name, state in (("Headphones", "80%"), ("Keyboard", "54%"), ("Mouse", "Not connected")):
            section.value(name, state)


def general(app):
    with Section() as section:
        section.value("Name", "My computer")
        section.value("MiyovUI", mv.__version__)
        section.value("Window style", "macOS, drawn by MiyovUI")
    with Section() as section:
        section.toggle("Update automatically", True)
        section.choice("Language", ["English", "Deutsch", "O\u02bbzbekcha", "\u65e5\u672c\u8a9e"])
        with section.row("Reset all settings", "Asks first, and does nothing in this example."):
            mv.Button("Reset\u2026", lambda: app.message_box(
                "Reset all settings?", detail="This is an example, so nothing is reset.",
                buttons=mv.MessageButtons.OK_CANCEL, parent=app.windows[0]))


def appearance(app):
    accents = list(ACCENTS)

    def look(index):
        app.follow_system = mv.Follow.COLOR_SCHEME if index == 2 else mv.Follow(0)
        if index != 2:
            app.dark = index == 1

    def accent(index):
        app.accent_color = ACCENTS[accents[index]]

    with Section() as section:
        section.choice("Appearance", ["Light", "Dark", "Auto"], int(app.dark), "Auto follows the desktop.",
                       on_change=look)
        section.choice("Accent color", accents, on_change=accent)
        section.slider("Text size", 14, minimum=11, maximum=18, step=1, on_change=lambda size: app.set_font(size=size))
    with Section() as section:
        section.toggle("Animations", app.animations_enabled, "Pages fade in when you open them.",
                       on_change=lambda on: app.set_animations(mv.Animations.ON if on else mv.Animations.OFF))
    mv.Label("Preview", style=mv.Style(font_weight=mv.FontWeight.SEMIBOLD))
    with Section() as section:
        with section.row("Controls in this look"):
            mv.Checkbox("Selected", checked=True)
            mv.ProgressBar(60, style=mv.Style(width=120), accessible_label="Example progress")
            mv.Button("Button")


def sound(app):
    volume = mv.Signal(60.0)
    muted = mv.Signal(False)
    level = mv.computed(lambda: "Muted" if muted.value else f"{volume.value:.0f}%", muted, volume)
    with Section() as section:
        section.slider("Output volume", volume, level, enabled=muted.map(lambda muted: not muted))
        section.toggle("Mute", muted)
        section.choice("Output device", ["Speakers", "Headphones", "HDMI"])
    with Section() as section:
        section.slider("Alert volume", 40)
        section.toggle("Play sound on startup", True)


def displays(app):
    with Section() as section:
        section.choice("Resolution", ["Larger text", "Default", "More space"], 1)
        section.slider("Brightness", 75)
        section.toggle("Adjust brightness automatically", True)
        section.value("Refresh rate of this screen", f"{app.windows[0].refresh_rate:.0f} Hz")
    night = mv.Signal(False)
    with Section() as section:
        section.toggle("Night light", night, "Warmer colors in the evening.")
        section.slider("Warmth", 50, enabled=night)


def notifications(app):
    with Section() as section:
        section.choice("Show previews", ["Always", "When unlocked", "Never"], 1)
        section.toggle("Allow when the screen is locked", False)
    mv.Label("Apps", style=mv.Style(font_weight=mv.FontWeight.SEMIBOLD))
    with Section() as section:
        for name in ("Calendar", "Mail", "Messages", "Music"):
            section.toggle(name, name != "Music")


def battery(app):
    saver = mv.Signal(False)
    with Section() as section:
        with section.row("Battery level", saver.map(lambda on: "Low power mode" if on else "Charging")):
            mv.ProgressBar(82, style=mv.Style(width=160), accessible_label="Battery level")
            mv.Label("82%")
        section.toggle("Low power mode", saver)
        section.toggle("Optimized charging", True)


# Name, words the search finds it by, and what builds it.
PAGES = (
    ("Wi-Fi", "network internet wireless hotspot", wifi),
    ("Bluetooth", "devices headphones keyboard mouse", bluetooth),
    ("General", "about name language update reset", general),
    ("Appearance", "dark light theme accent color text size animations", appearance),
    ("Sound", "volume mute output alert speakers", sound),
    ("Displays", "screen resolution brightness night light refresh rate", displays),
    ("Notifications", "alerts previews apps", notifications),
    ("Battery", "power charging energy", battery),
)


# ---- the window ---------------------------------------------------------------------------------

class Settings:
    def __init__(self, app, first="Appearance"):
        self.app = app
        self.pages = {}  # made when they are first opened
        self.found = [name for name, _, _ in PAGES]
        self.title = mv.Signal("")
        with mv.Window("Settings", 820, 600, chrome=mv.Chrome.MACOS,
                       style=mv.Style(padding=0, gap=0, align="stretch")) as self.window:
            with mv.Row(style=FILL | mv.Style(gap=0)):
                with mv.Column(style=mv.Style(width=220, padding=12, gap=10, align="stretch")):
                    mv.TextInput(placeholder="Search", accessible_label="Search settings", on_change=self.search)
                    self.sidebar = mv.ListView(self.found, on_change=self.select, accessible_label="Settings",
                                               style=FILL)
                mv.Separator()
                with mv.Column(style=FILL | mv.Style(gap=4)):
                    mv.Label(self.title, style=mv.Style(font_size=20, font_weight=mv.FontWeight.SEMIBOLD,
                                                        margin=(16, 16, 16, 0)))
                    self.content = mv.Column(style=FILL | mv.Style(gap=0))
        self.sidebar.selected = self.found.index(first)
        self.open(first)

    def search(self, text):
        words = text.lower().split()
        self.found = [name for name, extra, _ in PAGES
                      if all(word in f"{name} {extra}".lower() for word in words)]
        self.sidebar.set_items(self.found)
        self.sidebar.selected = self.found.index(self.title.value) if self.title.value in self.found else None

    def select(self, index):
        if index is not None and index < len(self.found):
            self.open(self.found[index])

    def open(self, name):
        if name == self.title.value:
            return
        if name not in self.pages:
            build = next(build for page, _, build in PAGES if page == name)
            with self.content:
                page = mv.ScrollView(style=FILL, visible=False)
            with page, mv.Column(style=PAGE):
                build(self.app)
            self.pages[name] = page
        for other, page in self.pages.items():
            if other != name:
                page.visible = False
        self.title.value = name
        page = self.pages[name]
        page.visible = True
        page.opacity = 0.0
        page.animate(mv.Animate.OPACITY, 1.0, 180)


def main():
    parser = argparse.ArgumentParser(description="A settings window in the style of macOS.")
    parser.add_argument("--page", default="Appearance", choices=[name for name, _, _ in PAGES])
    parser.add_argument("--dark", action="store_true")
    parser.add_argument("--seconds", type=float, default=0.0, help="quit after this long")
    args = parser.parse_args()

    app = mv.App("Settings", chrome=mv.Chrome.MACOS, dark=args.dark or None)
    Settings(app, args.page)
    if args.seconds:
        app.after(round(args.seconds * 1000), app.quit)
    raise SystemExit(app.run())


if __name__ == "__main__":
    main()
