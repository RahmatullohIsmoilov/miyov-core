# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""Every widget and desktop feature of MiyovUI in one window (Framework Mode).

Each page is one function below, so this file is also a place to copy from.
The status bar at the bottom says what the last thing you did sent to the
program.

    pip install miyov-ui
    python gallery.py [--page Lists] [--style macos] [--dark]

It needs nothing but miyov-ui.
"""

import argparse
import datetime
import os
import tempfile

import miyov as mv
import miyov.core as mvc

STYLES = {"native": mv.Chrome.NATIVE, "windows": mv.Chrome.WIN11, "macos": mv.Chrome.MACOS, "linux": mv.Chrome.LINUX}

PAGE = mv.Style(width="100%", padding=16, gap=14, align="stretch")
FILL = mv.Style(grow=1, shrink=1, basis=0, align="stretch")
LINE = mv.Style(gap=12, align="center", wrap=True)
WIDE = mv.Style(width=260)


def picture(size=64):
    """RGBA pixels of a round, colorful badge."""
    pixels = bytearray()
    middle = (size - 1) / 2
    for y in range(size):
        for x in range(size):
            inside = (x - middle) ** 2 + (y - middle) ** 2 <= middle ** 2
            pixels += bytes((60 + 180 * x // size, 90, 60 + 180 * y // size, 255 if inside else 0))
    return bytes(pixels)


class Gallery:
    def __init__(self, app, page=None):
        self.app = app
        self.status = mv.Signal("Ready")
        self.tray = None
        with mv.Window("MiyovUI gallery", 980, 700, style=mv.Style(padding=0, gap=0, align="stretch")) as self.window:
            self.menus()
            self.tools()
            with mv.TabView(style=FILL) as self.tabs:
                for title, build in self.pages().items():
                    with mv.Tab(title, style=mv.Style(padding=0, gap=0, align="stretch")):
                        with mv.ScrollView(style=FILL), mv.Column(style=PAGE):
                            build()
            mv.StatusBar(self.status)
            self.toast = mv.Toast(action="Undo", on_action=lambda: self.say("Undo pressed"))
            self.modal()
        if page is not None:
            self.tabs.current = list(self.pages()).index(page)

    def pages(self):
        return {"Buttons": self.buttons, "Input": self.input, "Containers": self.containers, "Lists": self.lists,
                "Motion": self.motion, "Desktop": self.desktop, "Looks": self.looks}

    def say(self, *what):
        self.status.value = " ".join(str(part) for part in what)

    def tell(self, name):
        """A callback that shows its arguments in the status bar."""
        return lambda *values: self.say(f"{name}:", *values)

    def close(self):
        if self.tray is not None:
            self.tray.destroy()
            self.tray = None

    # ---- menus, tools and the dialog of the window ----

    def menus(self):
        with mv.MenuBar():
            with mv.Menu("&File"):
                mv.MenuItem("&Open\u2026", self.open_file, shortcut="Ctrl+O")
                mv.MenuItem("&Print preview\u2026", self.print_preview, shortcut="Ctrl+P")
                mv.MenuSeparator()
                mv.MenuItem("&Quit", self.app.quit, shortcut="Ctrl+Q")
            with mv.Menu("&View"):
                mv.MenuItem("&Dark", checkable=True, checked=self.app.dark, on_change=self.set_dark)
                mv.MenuItem("&Inspector", lambda: self.app.open_inspector(self.window), shortcut="Ctrl+Shift+I")
            with mv.Menu("&Help"):
                mv.MenuItem("&About", lambda: self.about.open(), shortcut="F1")

    def tools(self):
        with mv.Toolbar():
            mv.Button("Open", self.open_file, tooltip="Choose a file (Ctrl+O)")
            mv.Button("Notify", self.notify, tooltip="Show a notification of the system")
            mv.Separator()
            mv.Button("About", lambda: self.about.open(), tooltip="A dialog inside the window (F1)")

    def modal(self):
        with mv.Modal("About this gallery", on_close=lambda: self.say("dialog closed")) as self.about:
            mv.Label(f"MiyovUI {mv.__version__}, drawn with {mvc.backend_name()} windows.")
            mv.Button("Close", lambda: self.about.close())

    # ---- the pages ----

    def buttons(self):
        with mv.Row(style=LINE):
            mv.Button("Button", lambda: self.say("Button pressed"))
            mv.Button("Accent", lambda: self.say("Accent pressed"),
                      style=mv.Style(text_color="#ffffff", tokens={"control.background": "#0a7aff"}))
            mv.Button("Not now", enabled=False)
            mv.Hyperlink("A link", on_click=lambda: self.say("link opened"))
        with mv.Row(style=LINE):
            mv.Checkbox("Checkbox", checked=True, on_change=self.tell("Checkbox"))
            mv.Toggle("Toggle", on_change=self.tell("Toggle"))
        mv.RadioGroup(["Small", "Medium", "Large"], 1, on_change=self.tell("Size"))
        mv.Separator()
        count = mv.Signal(0)
        with mv.Row(style=LINE):
            mv.Button("Add one", lambda: setattr(count, "value", count.value + 1))
            mv.Label(count.map(lambda n: f"A signal keeps this text up to date: {n:.0f}"))
        with mv.Menu() as menu:
            mv.MenuItem("Copy", lambda: self.say("Copy"))
            mv.MenuItem("Paste", enabled=False)
        target = mv.Label("Right-click here for a menu.")
        target.context_menu = menu
        with mv.Row(style=LINE):
            choices = mv.ContextMenu(["First", "Second", "Third"], on_choose=self.tell("Chosen"))
            mv.Button("Open a menu here", lambda: choices.open())

    def input(self):
        with mv.Row(style=mv.Style(gap=24, align="start", wrap=True)):
            with mv.Column(style=mv.Style(gap=10)):
                mv.TextInput(placeholder="One line", on_change=self.tell("Text"), on_submit=self.tell("Enter"),
                             style=WIDE, accessible_label="One line of text")
                mv.TextArea("Several lines,\nin any language: \u0633\u0644\u0627\u0645, \u4f60\u597d, "
                            "\u041f\u0440\u0438\u0432\u0435\u0442 \U0001f44b", accessible_label="Several lines",
                            style=mv.Style(width=260, height=110))
                mv.ComboBox(["Apple", "Apricot", "Banana", "Cherry"], placeholder="Type to search",
                            on_change=self.tell("Fruit"), style=WIDE, accessible_label="Fruit")
                mv.Dropdown(["Low", "Normal", "High"], 1, on_change=self.tell("Priority"), style=WIDE,
                            accessible_label="Priority")
            with mv.Column(style=mv.Style(gap=10)):
                mv.NumberInput(5, minimum=0, maximum=10, step=0.5, on_change=self.tell("Number"),
                               accessible_label="Number")
                mv.Slider(40, on_change=lambda value: self.say(f"Slider: {value:.0f}"), style=WIDE,
                          accessible_label="Slider")
                mv.DatePicker(datetime.date(2026, 7, 1), on_change=self.tell("Date"), accessible_label="Date")
                mv.ColorPicker("#0a7aff", on_change=self.tell("Color"), accessible_label="Color")
            mv.Calendar(datetime.date(2026, 7, 1), on_change=self.tell("Day"))

    def containers(self):
        with mv.Row(style=mv.Style(gap=16, align="stretch")):
            with mv.Card("Card", style=mv.Style(grow=1, shrink=1, basis=0)):
                mv.Label("A raised surface with a title.")
            with mv.GroupBox("Group box", style=mv.Style(grow=1, shrink=1, basis=0)):
                mv.Checkbox("Things that belong together")
        with mv.Accordion(style=mv.Style(align="stretch")):
            with mv.Expander("An accordion", expanded=True):
                mv.Label("Only one section is open at a time.")
            with mv.Expander("Its second section"):
                mv.Label("Opening this one closed the other.")
        with mv.Splitter(position=260, on_change=lambda at: self.say(f"Splitter: {at:.0f}"),
                         style=mv.Style(height=110)):
            mv.Label("Drag the line, or focus it and press the arrow keys.")
            mv.Label("The other side.")
        with mv.Card("Pop out", style=mv.Style(align="start")) as card:
            mv.Label("Any widget can move to a window of its own.")
            mv.Button("Pop out", lambda: self.pop(card))

    def pop(self, widget):
        if widget.popout_window is None:
            widget.pop_out("Popped out", 320, 160)
        else:
            widget.dock()

    def lists(self):
        search = mv.Signal("")
        model = mv.Model(["Name", "Kind", "Size"])
        model.extend((f"File {i:03}", ("Text", "Picture", "Music")[i % 3], f"{(i * 37) % 900} KB") for i in range(300))
        model.set_filter(search)
        with mv.Row(style=LINE):
            mv.TextInput(search, placeholder="Filter the table", style=WIDE, accessible_label="Filter the table")
            mv.Button("Sort by kind", lambda: model.sort(1))
            mv.Label("Rows shown:")
            model.bind_count(mv.Label())
        mv.Table(model=model, on_change=self.tell("Row"), style=mv.Style(height=190), accessible_label="Files")
        half = mv.Style(grow=1, shrink=1, basis=0, height=230)
        with mv.Row(style=mv.Style(gap=16)):
            mv.ListView(count=100_000, text=lambda i: f"Row {i + 1:,} of 100,000", on_change=self.tell("List"),
                        style=half, accessible_label="A long list")
            tree = mv.TreeView(on_change=self.tell("Node"), style=half, accessible_label="Folders")
            for folder in ("Documents", "Pictures", "Music"):
                node = tree.add(folder, expanded=folder == "Documents")
                for i in range(1, 4):
                    tree.add(f"{folder[:-1]} {i}", parent=node)

    def motion(self):
        level = mv.Signal(35.0)
        busy = mv.Signal(True)
        with mv.Row(style=LINE):
            mv.ProgressBar(level, style=WIDE, accessible_label="Progress")
            mv.Button("Fill", lambda: self.app.animate(0, 100, 1200, lambda v: setattr(level, "value", v)))
            mv.Spinner(busy, text="Working")
            mv.Checkbox("Spinner", busy)
        with mv.Row(style=LINE):
            box = mv.Image(picture(), 64, 64, text="A colorful badge", style=mv.Style(width=64, height=64))
            mv.Button("Fade", lambda: box.animate(mv.Animate.OPACITY, 0.2 if box.opacity > 0.5 else 1.0, 400))
            mv.Button("Move", lambda: box.animate(mv.Animate.TRANSLATE_Y, 24 if box.translation[1] < 12 else 0, 500,
                                                  mv.Easing.SPRING))
        shown = mv.Signal(True)
        mv.Checkbox("Show the card", shown)
        with mv.Card("Enter and leave", visible=shown) as card:
            mv.Label("Transitions run whenever a widget is shown or hidden.")
        card.set_transition(mv.Transition.SLIDE_UP, 250)
        with mv.Row(style=LINE):
            mv.Button("Show a toast", lambda: self.toast.show("Saved"))

    def desktop(self):
        with mv.Card("Dialogs of the system"), mv.Row(style=LINE):
            mv.Button("Open a file\u2026", self.open_file)
            mv.Button("Ask\u2026", lambda: self.app.message_box(
                "Save your changes?", lambda button: self.say("Answer:", button.name), parent=self.window,
                detail="This is only an example.", buttons=mv.MessageButtons.YES_NO_CANCEL))
            mv.Button("Print preview\u2026", self.print_preview)
            mv.Button("Save as PDF", self.save_pdf)
        with mv.Card("Tray and notifications"), mv.Row(style=LINE):
            mv.Button("Notify", self.notify)
            mv.Button("Tray icon on or off", self.toggle_tray)
        with mv.Card("Drag and drop"), mv.Row(style=mv.Style(gap=16, align="stretch")):
            source = mv.Button("Drag me to the box, or to another program")
            source.set_drag_source(lambda: mv.DragData(text="Hello from MiyovUI"), self.tell("Drag ended"))
            target = mv.GroupBox("Drop text or files here", style=mv.Style(width=300, height=70))
            target.set_drop_target(mv.DragFormat.TEXT | mv.DragFormat.FILES, self.dropped)

    def dropped(self, event):
        if event.type == mv.EventType.DROP:
            self.say("Dropped:", event.text or ", ".join(event.files))
        return mv.DragAction.COPY

    def looks(self):
        styles = list(STYLES)
        now = styles.index(next(name for name, chrome in STYLES.items() if chrome == self.window.chrome))
        with mv.Row(style=LINE):
            mv.Label("Window style")
            mv.Dropdown(["Of the system", "Windows 11", "macOS", "Linux"], now,
                        accessible_label="Window style",
                        on_change=lambda i: setattr(self.window, "chrome", STYLES[styles[i]]))
            mv.Toggle("Dark", checked=self.app.dark, on_change=self.set_dark)
            mv.Label("Accent")
            mv.ColorPicker("#0a7aff", accessible_label="Accent color",
                           on_change=lambda color: setattr(self.app, "accent_color", color))
        for msgid, german in (("Good morning", "Guten Morgen"), ("Language", "Sprache")):
            self.app.add_translation("de", msgid, german)
        date = mv.Signal("")

        def language(index):
            self.app.locale = ("en-US", "de-DE", "uz-UZ")[index]
            date.value = f"{mv.format_date(datetime.date(2026, 7, 1))}   {mv.format_number(1234567.89)}"

        with mv.Card("Languages"):
            with mv.Row(style=LINE):
                mv.Label(mv.tr("Language"))
                mv.Dropdown(["English", "Deutsch", "O\u02bbzbekcha"], 0, on_change=language,
                            accessible_label="Language")
                mv.Label(mv.tr("Good morning"))
            mv.Label(date)
        language(0)
        with mv.Card("A style of its own", style=mv.Style(background="#fff4d6", text_color="#5b4300",
                                                          accent="#d98e04", corner_radius=14)):
            mv.Label("Colors, corners and fonts can change for one widget and all it holds.")
            mv.Slider(60, accessible_label="Styled slider", style=WIDE)

    # ---- what the desktop features do ----

    def set_dark(self, dark):
        self.app.dark = dark

    def open_file(self):
        self.app.file_dialog(lambda result: self.say("File:", result.path or "none chosen"), parent=self.window,
                             filters=[("Pictures", "*.png;*.jpg"), ("All files", "*")])

    def notify(self):
        mvc.notify("MiyovUI gallery", "A notification of the system.", actions=["Reply"],
                   callback=lambda event: self.say("Notification:", event.type.name))

    def toggle_tray(self):
        if self.tray is not None:
            self.close()
            return
        try:
            self.tray = mvc.Tray(picture(32), 32, 32, "MiyovUI gallery",
                                 lambda event: self.say("Tray:", event.type.name))
        except (ValueError, RuntimeError) as error:  # some Linux desktops have no tray
            self.say("No tray icon here:", error)
            return
        self.tray.set_menu([mvc.TrayMenuItem(1, "Say hello"), mvc.TrayMenuItem(2, None), mvc.TrayMenuItem(3, "More")])

    def draw_page(self, page, info):
        x, y, width, _ = info.content
        page.fill_rect(x, y, width, 4, "#0a7aff")
        page.draw_text(f"Page {info.page + 1} of {info.page_count}", x, y + 20, size=20)

    def print_preview(self):
        self.app.print_preview(self.window, self.draw_page, 3, title="MiyovUI gallery")

    def save_pdf(self):
        path = os.path.join(tempfile.gettempdir(), "miyov-gallery.pdf")
        self.app.print(self.draw_page, 3, title="MiyovUI gallery", output_file=path,
                       on_done=lambda result: self.say("PDF:", path if result == mv.Result.OK else result.name))


def main():
    parser = argparse.ArgumentParser(description="Every widget and desktop feature of MiyovUI.")
    parser.add_argument("--page", help="the page to start with, such as Lists")
    parser.add_argument("--style", choices=list(STYLES), default="native", help="title bar and buttons")
    parser.add_argument("--dark", action="store_true")
    parser.add_argument("--seconds", type=float, default=0.0, help="quit after this long")
    args = parser.parse_args()

    app = mv.App("MiyovUI gallery", chrome=STYLES[args.style], dark=args.dark or None)
    gallery = Gallery(app, args.page)
    if args.seconds:
        app.after(round(args.seconds * 1000), app.quit)
    try:
        code = app.run()
    finally:
        gallery.close()
    raise SystemExit(code)


if __name__ == "__main__":
    main()
