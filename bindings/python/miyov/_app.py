# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""The application, its windows and what belongs to neither a widget nor a
window: timers, animations, dialogs, printing and translations."""

from __future__ import annotations

import asyncio
import threading
import weakref
from dataclasses import dataclass
from typing import TYPE_CHECKING, Any, Callable, Coroutine, Dict, List, Optional, Sequence, Tuple, Union, cast

from . import _aio, _base, _miyov
from ._base import Container, DragData, Subscription, Widget, parse_shortcut, wrap
from ._enums import (Action, Animations, Chrome, DragAction, Easing, EventType, FileDialog, Follow, Key,
                     MessageButton, MessageButtons, MessageIcon, Mod, MouseButton, Result, WindowFlag)
from ._miyov import PageCanvas
from ._miyov import core as _core
from ._style import Color, LayoutStyle, Style
from .core import DialogResult, _dialog

if TYPE_CHECKING:
    from typing_extensions import Self

__all__ = ["Animation", "App", "FrameStats", "PageCanvas", "PageInfo", "Timer", "Window", "current_app", "ease"]

_APP_DEFAULT = 0xFFFFFFFF  # MV_CHROME_APP_DEFAULT, MV_WAIT_FOREVER and ..._REPEAT_FOREVER
_FOREVER = 0xFFFFFFFF

_apps: "weakref.WeakValueDictionary[int, App]" = weakref.WeakValueDictionary()


def current_app() -> "App":
    """The App made last."""
    return _base.current_app("current_app")


def ease(easing: Easing, t: float, *, bezier: Optional[Tuple[float, float, float, float]] = None) -> float:
    """How far an animation is at ``t`` from 0 to 1. ``bezier`` gives control
    points as in CSS ``cubic-bezier()``, instead of a named easing."""
    return _miyov.easing(int(easing), t, bezier)


def app_of(native: Any) -> "App":
    return _apps[id(native)]


def wrap_window(native: _miyov.Window) -> "Window":
    app = app_of(native.app)
    known = app._windows.get(native.id)
    if known is not None:
        return known
    window = Window.__new__(Window)
    window._attach(app, native)
    return window


class Timer:
    """A call that comes once or again and again until ``cancel()``."""

    def __init__(self, app: "App", delay_ms: int, interval_ms: int, callback: Callable[[], object]) -> None:
        self._app = app
        self._active = True
        self._repeats = interval_ms > 0
        fn = callback

        def fired() -> None:
            if not self._repeats:
                self._active = False
            _aio.call(fn)

        self._id = app._native.add_timer(delay_ms, interval_ms, fired)

    @property
    def active(self) -> bool:
        return self._active and self._app.alive

    def cancel(self) -> None:
        if self.active:
            self._app._native.remove_timer(self._id)
        self._active = False


class Animation:
    """A running ``App.animate``."""

    def __init__(self, app: "App", animation_id: int) -> None:
        self._app = app
        self.id = animation_id

    @property
    def running(self) -> bool:
        return self._app.alive and self._app._native.animation_running(self.id)

    def cancel(self, *, finish: bool = False) -> None:
        """Stop it where it is, or with ``finish`` at its end."""
        if self.running:
            self._app._native.cancel_animation(self.id, finish)


@dataclass(frozen=True)
class PageInfo:
    """What ``draw_page(page, info)`` is told. Sizes are in points."""

    page: int  # from 0
    page_count: int
    width: float
    height: float
    scale: float
    content: Tuple[float, float, float, float]  # inside the margins: x, y, width, height
    preview: bool


@dataclass(frozen=True)
class FrameStats:
    """Timing of the frames a window painted. ``last_present_ns`` and
    ``last_input_ns`` are on the clock of ``time.monotonic_ns()``."""

    frames: int
    last_frame_ms: float
    worst_frame_ms: float
    last_layout_ms: float
    last_widgets_painted: int
    last_present_ns: int
    last_input_ns: int


DrawPage = Callable[[PageCanvas, PageInfo], Optional[bool]]


class App:
    """The application. Make one first; windows, signals and models use the
    App made last unless they are given another::

        app = mv.App("Notes")
        with mv.Window("Notes", 640, 480):
            mv.TextArea()
        app.run()

    Everything belongs to the thread that made the App, except ``post()``
    and ``quit()``, which any thread may call.
    """

    def __init__(self, name: str = "MiyovUI", *, chrome: Chrome = Chrome.NATIVE, theme: Optional[str] = None,
                 dark: Optional[bool] = None, font: Optional[str] = None, font_size: Optional[float] = None,
                 accent: Optional[Color] = None, locale: Optional[str] = None) -> None:
        self._native = _miyov.App(name, int(chrome), theme or "")
        self._windows: "weakref.WeakValueDictionary[int, Window]" = weakref.WeakValueDictionary()
        self._styles: Dict[str, Style] = {}
        self._theme_styles: Dict[Tuple[object, ...], str] = {}
        self._running = False
        self._thread = threading.get_ident()
        self.name = name
        _apps[id(self._native)] = self
        _base.set_current_app(self)
        if dark is not None:
            self.dark = dark
        if font is not None or font_size is not None:
            self.set_font(font, font_size)
        if accent is not None:
            self.accent_color = accent
        if locale is not None:
            self.locale = locale

    # ---- the loop ----
    def run(self) -> int:
        """Show the windows and handle events until ``quit()`` or until the
        last window closes; returns the exit code. Meanwhile other Python
        threads keep running, and the UI goes first."""
        with _aio.smooth_threads():
            return self._native.run()

    def run_async(self, main: Optional[Coroutine[Any, Any, object]] = None) -> int:
        """``run()`` with asyncio: ``async def`` callbacks run as tasks, and
        so does ``main``, which is cancelled when the App quits::

            async def refresh():
                label.text = await fetch()

            mv.Button("Refresh", refresh)
            app.run_async()

        Window events and tasks share one thread, and while nothing happens
        it sleeps. The loop is a selector loop, which on Windows has no
        asyncio subprocesses and pipes.
        """
        exit_code: Optional[int] = None
        finished: "Optional[asyncio.Future[None]]" = None

        def pump(timeout_ms: Optional[int]) -> None:
            nonlocal exit_code
            timeout = _FOREVER if timeout_ms is None else timeout_ms
            if exit_code is None:
                exit_code = self._native.step(timeout)
                if exit_code is not None and finished is not None and not finished.done():
                    finished.set_result(None)
            elif timeout == 0:
                _core.poll_events()
            else:  # tasks may still be cleaning up
                _core.wait_events(timeout)

        async def until_quit(loop: asyncio.AbstractEventLoop) -> None:
            nonlocal finished
            finished = loop.create_future()
            if main is None:
                await finished
                return
            task = loop.create_task(main)
            both: "set[asyncio.Future[Any]]" = {task, finished}
            await asyncio.wait(both, return_when=asyncio.FIRST_COMPLETED)
            if task.done():
                task.result()  # raises what main raised
                await finished

        _core.loop_retain()
        try:
            _aio.run(until_quit, pump, _core.wake)
        finally:
            if main is not None:
                main.close()  # if it never started
            _core.loop_release()
        return exit_code or 0

    def step(self, timeout_ms: Optional[int] = 0) -> Optional[int]:
        """One turn of ``run()`` for a loop of your own, waiting at most
        ``timeout_ms`` for something to happen (None: as long as it takes).
        Returns None to go on, or the exit code."""
        return self._native.step(_FOREVER if timeout_ms is None else timeout_ms)

    def quit(self, exit_code: int = 0) -> None:
        """End ``run()``. Any thread may call this."""
        self._native.quit(exit_code)

    def post(self, fn: Callable[..., object], *args: object) -> None:
        """Run ``fn(*args)`` on the UI thread soon. Any thread may call this:
        it is how worker threads change widgets and signals."""
        self._native.post(lambda: _aio.call(fn, *args))

    def after(self, delay_ms: int, callback: Callable[[], object]) -> Timer:
        """Call ``callback()`` once, in ``delay_ms`` milliseconds."""
        return Timer(self, delay_ms, 0, callback)

    def every(self, interval_ms: int, callback: Callable[[], object]) -> Timer:
        """Call ``callback()`` every ``interval_ms`` milliseconds."""
        if interval_ms <= 0:
            raise ValueError("every: the interval must be at least 1 ms")
        return Timer(self, interval_ms, interval_ms, callback)

    def destroy(self) -> None:
        """Destroy every window and widget now."""
        self._native.destroy()
        if _base.app_is_current(self):
            _base.set_current_app(None)

    @property
    def alive(self) -> bool:
        return self._native.alive

    def __enter__(self) -> "Self":
        return self

    def __exit__(self, exc_type: object, exc: object, tb: object) -> None:
        self.destroy()

    @property
    def windows(self) -> "List[Window]":
        """The open windows, pop-outs and built-in dialogs included."""
        return [wrap_window(w) for w in self._native.windows]

    def set_quit_on_last_window_closed(self, quit: bool) -> None:
        """False keeps ``run()`` going without windows, until ``quit()``."""
        self._native.set_quit_on_last_window_closed(quit)

    # ---- looks ----
    @property
    def theme(self) -> str:
        """Name of the theme; "" picks one that fits each window."""
        return self._native.theme

    @theme.setter
    def theme(self, name: Optional[str]) -> None:
        self._native.set_theme(name or "")

    @property
    def dark(self) -> bool:
        return self._native.is_dark

    @dark.setter
    def dark(self, dark: bool) -> None:
        self._native.set_dark(dark)

    @property
    def accent_color(self) -> Tuple[float, float, float, float]:
        return self._native.accent_color

    @accent_color.setter
    def accent_color(self, color: Optional[Color]) -> None:
        self._native.accent_color = color

    @property
    def follow_system(self) -> Follow:
        """Which settings of the desktop the App follows."""
        return Follow(self._native.follow_system)

    @follow_system.setter
    def follow_system(self, what: Follow) -> None:
        self._native.follow_system = int(what)

    def set_font(self, family: Optional[str] = None, size: Optional[float] = None) -> None:
        """The font of all widgets; ``family`` may name several, separated by
        commas. None leaves that part as it is."""
        if family is not None:
            self._native.set_font_family(family)
        if size is not None:
            self._native.set_font_size(size)

    def add_font(self, family: str, font: Union[str, bytes]) -> None:
        """Make a font file (its path or contents) usable as ``family``."""
        if isinstance(font, bytes):
            self._native.register_font_data(family, font)
        else:
            self._native.register_font(family, font)

    def define_style(self, name: str, style: Style) -> None:
        """Name a style, for ``style="name"`` and ``Style(base="name")``. The
        name works at once in every widget that uses it, also when it is
        defined again."""
        if not name:
            raise ValueError("define_style: give the style a name")
        self._write_style(name, style)
        self._styles[name] = style

    def _write_style(self, name: str, style: Style) -> None:
        key = style._theme_key()
        base, font, tokens = cast(Tuple[Any, Any, Any], (None, (None, None, None), ()) if key is None else key)
        native = self._native.style(name) or self._native.create_style(name, base)
        for token, value in tokens:
            if isinstance(value, (int, float)):
                native.set_number(token, value)
            else:
                native.set_color(token, value)
        if font != (None, None, None):
            native.set_font(font[0], font[1] or 0.0, font[2] or 0)

    def _theme_style(self, style: Style) -> str:
        """Name of a style with the colors and fonts of `style`."""
        key = style._theme_key()
        if key is None:
            return ""
        name = self._theme_styles.get(key)
        if name is None:
            name = f"miyov.py.{len(self._theme_styles) + 1}"
            self._write_style(name, style)
            self._theme_styles[key] = name
        return name

    def _named_layout(self, name: str) -> LayoutStyle:
        """The layout part of a named style."""
        style = self._styles.get(name)
        if style is None:
            if self._native.style(name) is None:
                raise ValueError(f"there is no style {name!r}: make it with App.define_style")
            return Style()
        return style if style.base is None else self._named_layout(style.base) | style

    # ---- animation ----
    def animate(self, start: float, end: float, duration_ms: int, on_update: Callable[[float], object], *,
                on_finish: Optional[Callable[[], object]] = None, easing: Easing = Easing.STANDARD,
                delay_ms: int = 0, repeat: Optional[int] = 0, alternate: bool = False) -> Animation:
        """Call ``on_update(value)`` every frame while the value goes from
        ``start`` to ``end``. ``repeat`` adds runs (None: for ever), and
        ``alternate`` turns every other one round."""
        done = on_finish
        return Animation(self, self._native.animate(
            start, end, duration_ms, on_update, None if done is None else lambda value: _aio.call(done),
            int(easing), delay_ms, _FOREVER if repeat is None else repeat, alternate))

    def cancel_animation(self, animation_id: int, *, finish: bool = False) -> None:
        """Stop what ``Widget.animate()`` started."""
        if self._native.animation_running(animation_id):
            self._native.cancel_animation(animation_id, finish)

    def set_animations(self, mode: Animations) -> None:
        """Whether animations run; by default as the desktop is set."""
        self._native.set_animations(int(mode))

    @property
    def animations_enabled(self) -> bool:
        return self._native.animations_enabled

    def advance_animations(self, ms: int) -> None:
        """For tests and screenshots: run every animation on by ``ms`` now."""
        self._native.advance_animations(ms)

    # ---- dialogs ----
    def file_dialog(self, callback: Callable[[DialogResult], object], kind: FileDialog = FileDialog.OPEN, *,
                    parent: "Optional[Window]" = None, title: Optional[str] = None, folder: Optional[str] = None,
                    file_name: Optional[str] = None, filters: Optional[Sequence[Tuple[str, str]]] = None,
                    filter_index: int = 0, multiple: bool = False) -> None:
        """Show the system's file dialog; ``callback(result)`` gets the
        answer. ``filters`` are pairs such as ("Images", "*.png;*.jpg")."""
        self._native.file_dialog(_dialog(callback), int(kind), None if parent is None else parent._native, title,
                                 folder, file_name, None if filters is None else list(filters), filter_index,
                                 multiple)

    def message_box(self, message: str, callback: Optional[Callable[[MessageButton], object]] = None, *,
                    parent: "Optional[Window]" = None, title: Optional[str] = None, detail: Optional[str] = None,
                    icon: MessageIcon = MessageIcon.INFO, buttons: MessageButtons = MessageButtons.OK,
                    default: Optional[MessageButton] = None) -> None:
        """Show a message; ``callback(button)`` gets the button pressed."""
        fn = callback

        def done(result: DialogResult) -> None:
            if fn is not None:
                _aio.call(fn, result.button)

        self._native.message_box(_dialog(done), message, None if parent is None else parent._native, title, detail,
                                 int(icon), int(buttons), 0 if default is None else int(default))

    # ---- printing ----
    def print(self, draw_page: DrawPage, pages: int, *, title: str = "", output_file: Optional[str] = None,
              printer: Optional[str] = None, on_done: Optional[Callable[[Result], object]] = None, dpi: float = 0.0,
              copies: int = 1, landscape: bool = False, grayscale: bool = False, margin_mm: float = 0.0) -> None:
        """Print, or write a PDF with ``output_file``. ``draw_page(page,
        info)`` draws each page; returning False stops. ``on_done(status)``
        comes when it was sent or written."""
        self._native.print(_page_drawer(draw_page), pages, title, output_file, printer, _status_callback(on_done),
                           dpi, copies, landscape, grayscale, margin_mm)

    def print_preview(self, owner: "Window", draw_page: DrawPage, pages: int, *, title: str = "",
                      output_file: Optional[str] = None, printer: Optional[str] = None,
                      on_done: Optional[Callable[[Result], object]] = None, dpi: float = 0.0, copies: int = 1,
                      landscape: bool = False, grayscale: bool = False, margin_mm: float = 0.0) -> "Window":
        """``print()`` with a window that shows the pages first."""
        return wrap_window(self._native.print_preview(
            owner._native, _page_drawer(draw_page), pages, title, output_file, printer, _status_callback(on_done),
            dpi, copies, landscape, grayscale, margin_mm))

    # ---- languages ----
    @property
    def locale(self) -> str:
        """How numbers and dates are written and which translation is shown.
        Setting None goes back to the system's."""
        return self._native.locale

    @locale.setter
    def locale(self, locale: Optional[str]) -> None:
        self._native.locale = locale

    @property
    def language(self) -> str:
        """The language the texts are shown in, "" if it is not known."""
        return self._native.language

    def set_source_language(self, language: Optional[str]) -> None:
        """The language of the texts in the code, such as "en"."""
        self._native.set_source_language(language)

    def load_translations(self, locale: str, po: Union[str, bytes]) -> None:
        """Add a gettext .po file: its path, or its contents as bytes."""
        if isinstance(po, bytes):
            self._native.load_po_data(locale, po.decode("utf-8"))
        else:
            self._native.load_po(locale, po)

    def add_translation(self, locale: str, msgid: str, text: str, *, context: Optional[str] = None) -> None:
        self._native.add_translation(locale, msgid, text, context)

    def add_plural_translation(self, locale: str, msgid: str, msgid_plural: str, forms: Sequence[str], *,
                               context: Optional[str] = None) -> None:
        """``forms`` in the order of the language's plural categories."""
        self._native.add_plural_translation(locale, msgid, msgid_plural, list(forms), context)

    def clear_translations(self) -> None:
        self._native.clear_translations()

    def translate(self, msgid: str, *, context: Optional[str] = None) -> str:
        """The translation of a text, or the text itself. For a widget's
        text use ``mv.tr()``, which follows the locale."""
        return self._native.tr(msgid, context)

    def translate_plural(self, singular: str, plural: str, number: float, *, context: Optional[str] = None) -> str:
        """The form for ``number``; ``{n}`` in it becomes the number."""
        return self._native.tr_plural(singular, plural, number, context)

    # ---- the widget inspector, for development ----
    def open_inspector(self, window: "Window") -> "Window":
        """Show a window's widgets, their places and properties."""
        return wrap_window(self._native.inspector_open(window._native))

    def close_inspector(self) -> bool:
        """False if it was not open."""
        return self._native.inspector_close()

    @property
    def inspected(self) -> Optional[Widget]:
        """The widget selected in the inspector."""
        native = self._native.inspector_selected
        return None if native is None else wrap(native)

    @inspected.setter
    def inspected(self, widget: Optional[Widget]) -> None:
        self._native.inspector_select(None if widget is None else widget._native)

    def set_inspector_shortcut(self, on: bool) -> None:
        """Let Ctrl+Shift+I open the inspector."""
        self._native.set_inspector_shortcut(on)

    # ---- state, for tests ----
    @property
    def drag_active(self) -> bool:
        return self._native.drag_active

    def stats(self) -> Dict[str, int]:
        """How many windows, timers, animations, signals and models there
        are."""
        return self._native.stats()


def _page_drawer(draw_page: DrawPage) -> Callable[[PageCanvas, Dict[str, Any]], Optional[bool]]:
    if not callable(draw_page):
        raise TypeError("draw_page must be a function")
    return lambda page, info: draw_page(page, PageInfo(**info))


def _status_callback(on_done: Optional[Callable[[Result], object]]) -> Optional[Callable[[int], None]]:
    if on_done is None:
        return None
    fn = on_done
    return lambda status: _aio.call(fn, Result(status))


class Window:
    """A window. In a ``with`` statement, the widgets made inside it are its
    content, from top to bottom::

        with mv.Window("Hello", 480, 320) as win:
            mv.Label("Hello")
    """

    _app: App
    _native: _miyov.Window

    def __init__(self, title: Optional[str] = None, width: int = 800, height: int = 600, *,
                 app: Optional[App] = None, chrome: Optional[Chrome] = None, resizable: bool = True,
                 hidden: bool = False, transparent: bool = False, owner: "Optional[Window]" = None,
                 style: "_base.StyleLike" = None) -> None:
        app = app if app is not None else _base.current_app("Window")
        flags = WindowFlag(0)
        if resizable:
            flags |= WindowFlag.RESIZABLE
        if hidden:
            flags |= WindowFlag.HIDDEN
        if transparent:
            flags |= WindowFlag.TRANSPARENT
        title = app.name if title is None else title
        self._attach(app, _miyov.Window(app._native, title, width, height,
                                        _APP_DEFAULT if chrome is None else int(chrome), int(flags)))
        self._title = title
        if owner is not None:
            self.owner = owner
        if style is not None:
            self.root.style = style

    def _attach(self, app: App, native: _miyov.Window) -> None:
        self._app = app
        self._native = native
        self._title = ""
        app._windows[native.id] = self

    def __repr__(self) -> str:
        return f"<Window {self._title!r}>" if self.is_open else f"<Window {self._title!r} (closed)>"

    @property
    def app(self) -> App:
        return self._app

    @property
    def root(self) -> Container:
        """The column that holds the window's content."""
        return cast(Container, wrap(self._native.root))

    def __enter__(self) -> "Self":
        self.root.__enter__()
        return self

    def __exit__(self, exc_type: object, exc: object, tb: object) -> None:
        self.root.__exit__(exc_type, exc, tb)

    # ---- the window ----
    @property
    def title(self) -> str:
        return self._title

    @title.setter
    def title(self, title: str) -> None:
        self._native.set_title(title)
        self._title = title

    @property
    def chrome(self) -> Chrome:
        """The style of the title bar; it can change at any time."""
        return Chrome(self._native.chrome)

    @chrome.setter
    def chrome(self, chrome: Chrome) -> None:
        self._native.chrome = int(chrome)

    @property
    def theme(self) -> str:
        """Name of the theme it is drawn with."""
        return self._native.theme

    @property
    def owner(self) -> "Optional[Window]":
        """The window it stays above."""
        native = self._native.owner
        return None if native is None else wrap_window(native)

    @owner.setter
    def owner(self, owner: "Optional[Window]") -> None:
        self._native.owner = None if owner is None else owner._native

    def show(self) -> None:
        """Show a window made with ``hidden=True``."""
        self._native.show()

    def close(self) -> None:
        """What the close button does."""
        self._native.close()

    def destroy(self) -> None:
        """Close it and free its widgets now."""
        self._native.destroy()

    @property
    def refresh_rate(self) -> float:
        """Frames a second of the screen that shows the window (60.0 when the
        system does not say). Animations run at this rate."""
        return self._native.refresh_rate

    @property
    def is_open(self) -> bool:
        return self._native.is_open

    # ---- keyboard ----
    @property
    def focus(self) -> Optional[Widget]:
        """The widget with the keyboard focus."""
        native = self._native.focus
        return None if native is None else wrap(native)

    def focus_next(self, *, backward: bool = False) -> None:
        """What Tab does, or Shift+Tab."""
        self._native.focus_next(backward)

    def shortcut(self, keys: str, callback: Callable[[], object]) -> Subscription:
        """Call ``callback()`` on keys such as "Ctrl+S" or "F5"."""
        key, mods = parse_shortcut(keys)
        native = self._native
        shortcut_id = native.add_shortcut(int(key), int(mods), lambda: _aio.call(callback))
        return Subscription(lambda: native.remove_shortcut(shortcut_id) if native.is_open else None)

    # ---- for tests and automation: input as the system would send it ----
    def update(self) -> None:
        """Lay out and paint now, instead of when the loop gets to it."""
        self._native.update()

    def press(self, keys: str) -> bool:
        """Press and release keys such as "Tab" or "Ctrl+S"; False if nothing
        used them."""
        key, mods = parse_shortcut(keys)
        return self._native.key(int(key), int(mods))

    def key_event(self, key: Key, pressed: bool, modifiers: Mod = Mod(0)) -> bool:
        return self._native.key_event(int(key), pressed, int(modifiers))

    def type_text(self, text: str) -> None:
        self._native.type_text(text)

    def click(self, x: float, y: float, button: MouseButton = MouseButton.LEFT, clicks: int = 1) -> None:
        self._native.click(x, y, int(button), clicks)

    def mouse_move(self, x: float, y: float) -> None:
        self._native.mouse_move(x, y)

    def simulate_drop(self, type: EventType, x: float, y: float, data: Optional[DragData] = None) -> None:
        """Deliver a drag event of the system: DRAG_ENTER, DRAG_OVER,
        DRAG_LEAVE or DROP."""
        d = DragData(actions=DragAction(0)) if data is None else data
        self._native.simulate_drop(int(type), x, y, d.text, d.files, int(d.actions))

    @property
    def drop_highlight(self) -> Optional[Widget]:
        """The drop target that is outlined right now."""
        native = self._native.drop_highlight
        return None if native is None else wrap(native)

    @property
    def frame_stats(self) -> FrameStats:
        s = self._native.frame_stats()
        return FrameStats(**{name: s[name] for name in FrameStats.__dataclass_fields__})

    def reset_frame_stats(self) -> None:
        self._native.reset_frame_stats()

    # ---- what screen readers see ----
    def a11y_nodes(self) -> List[Dict[str, Any]]:
        return self._native.a11y_nodes()

    def a11y_focus(self) -> Optional[Dict[str, Any]]:
        return self._native.a11y_focus()

    def a11y_action(self, node_id: int, action: Action, value: Optional[Union[str, float]] = None) -> None:
        """Do what a screen reader asks for."""
        self._native.a11y_action(node_id, int(action), None if value is None else str(value))
