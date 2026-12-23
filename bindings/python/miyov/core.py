# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""MiyovUI, Library mode (Layer 1): windows, drawing, text and layout for a
loop you own::

    import miyov.core as mvc

    window = mvc.Window("Hello", 480, 320)
    canvas = mvc.Canvas(window)
    font = mvc.Font(size=24)

    def on_event(event: mvc.Event) -> None:
        if event.type == mvc.EventType.PAINT:
            with canvas:
                canvas.clear("#202020")
                canvas.draw_text("Hello", 20, 20, font, "#ffffff")

    window.on_event(on_event)
    while mvc.wait_events():
        pass

``wait_events()`` sleeps until something happens, so an idle program uses
no CPU. For animation, ``for frame in mvc.frames(120):`` runs the loop at a
steady rate; with asyncio, use ``mvc.run(main())``.

Everything here belongs to the thread that made the first window, except
``loop_post()`` and ``wake()``, which any thread may call. Callbacks run on
that thread, inside ``poll_events()`` and ``wait_events()``. Waiting, text
layout and drawing run with Python's GIL released, so other Python threads
keep running meanwhile.
"""

from __future__ import annotations

import asyncio
import contextlib
import dataclasses
import math
import sys
import threading
import time
from dataclasses import dataclass
from typing import (Any, AsyncIterator, Callable, Coroutine, Dict, Iterator, List, Mapping, Optional, Sequence, Set, Tuple,
                    TypeVar, Union)

from . import _aio
from ._enums import (Backend, CaretMotion, Chrome, ColorScheme, DragAction, DragFormat, EventType, FileDialog,
                     FontWeight, Key, MessageButton, MessageButtons, MessageIcon, Mod, MouseButton,
                     NotificationEventType, Result, TextAlign, TrayEventType, TrayItem, TrayStatus, Urgency,
                     WindowFlag)
from ._miyov import api_version, api_version_string
from ._miyov import core as _core
from ._style import Align, Color, LayoutStyle, Length, Track, track

__all__ = [
    "Align", "Appearance", "Backend", "Canvas", "CaretMotion", "Chrome", "Color", "ColorScheme", "DialogResult",
    "DragAction", "DragFormat", "Event", "EventType", "FileDialog", "Font", "FontMetrics", "FontWeight", "Frame",
    "Image", "Key", "LayoutNode", "LayoutStyle", "Length", "MessageButton", "MessageButtons", "MessageIcon", "Mod",
    "MouseButton", "NotificationEvent", "NotificationEventType", "PrintJob", "Rect", "Result", "TextAlign",
    "TextLayout", "Track", "Tray", "TrayEvent", "TrayEventType", "TrayItem", "TrayMenuItem", "TrayStatus", "Urgency",
    "Window", "WindowFlag", "api_version", "api_version_string", "appearance", "backend_name", "close_notification",
    "dialog_pending_count", "file_dialog", "file_watch_add", "file_watch_count", "file_watch_remove", "frames",
    "frames_async", "loop_post", "loop_release", "loop_retain", "message_box", "notify", "open_url",
    "open_window_count", "poll_events", "print_dpi_size", "printers", "register_font", "register_font_data", "run",
    "set_app_info", "simulate_appearance", "smooth_threads", "tray_count", "unwatch_appearance", "wait_events",
    "wake", "watch_appearance", "windows_closed",
]

_T = TypeVar("_T")
Rect = Tuple[float, float, float, float]
"""x, y, width, height in logical pixels."""

# ---- the loop ----------------------------------------------------------------------------

FOREVER = 0xFFFFFFFF


def poll_events() -> bool:
    """Dispatch the events that are waiting and return at once. False when
    no window is open any more."""
    return _core.poll_events()


def wait_events(timeout_ms: Optional[int] = None) -> bool:
    """Sleep until an event arrives (or ``timeout_ms`` passed) and dispatch
    what is waiting. False when no window is open any more."""
    return _core.wait_events(FOREVER if timeout_ms is None else max(0, timeout_ms))


def wake() -> None:
    """Make a ``wait_events()`` in progress return. Any thread may call it."""
    _core.wake()


def loop_post(fn: Callable[..., object], *args: object) -> None:
    """Run ``fn(*args)`` on the UI thread soon. Any thread may call it."""
    _core.loop_post((lambda: _aio.call(fn, *args)) if args else (lambda: _aio.call(fn)))


def loop_retain() -> None:
    """Keep ``wait_events()`` waiting while no window is open (a tray app)."""
    _core.loop_retain()


def loop_release() -> None:
    """Undo one ``loop_retain()``."""
    _core.loop_release()


def open_window_count() -> int:
    return _core.open_window_count()


def backend_name() -> str:
    """"win32", "x11", "wayland" or "headless"; "none" before the first window."""
    return _core.backend_name()


smooth_threads = _aio.smooth_threads


@dataclass(frozen=True)
class Frame:
    """One turn of ``frames()``. Animate with ``time``: it is the moment the
    frame appears, so motion stays even when Python runs a little late."""

    index: int
    time: float  # seconds since the first frame
    delta: float  # seconds since the previous frame


class _Pace:
    """When the frames of a steady rate are due.

    Drawing in Python needs the GIL, and a busy Python thread may hand it
    over late. So a frame starts ahead of its time, by as much as the last
    ones needed (``lead``), and ``Canvas.end()`` holds the finished frame
    back until its time comes, which takes no GIL.
    """

    def __init__(self, fps: float) -> None:
        if not fps > 0:
            raise ValueError("fps must be more than 0")
        self.period = 1.0 / fps
        self.start = self.due = _core.clock()
        self.index = 0
        self.last = 0.0
        self.least = min(0.001, self.period / 8)
        self.most = self.period
        # Other threads may be busy: do not wait for the first late frame.
        self.lead = self.least if threading.active_count() == 1 else self.most

    def frame(self) -> Frame:
        """The frame that is due next."""
        now = _core.clock()
        if now - self.due > self.period / 2:
            # Too late for this one: skip frames, but keep the rhythm.
            self.due += math.ceil((now - self.due) / self.period) * self.period
        time = self.due - self.start
        frame = Frame(self.index, time, time - self.last)
        self.last = time
        self.index += 1
        _core.present_at(self.due)
        return frame

    def drawn(self) -> None:
        """The loop body is done with the frame."""
        slack = _core.present_slack()
        needed = self.least if slack is None else (self.lead - slack) * 1.2 + self.least / 2
        self.lead = min(self.most, max(self.least, needed, self.lead * 0.9995))
        self.due += self.period

    def starts(self) -> float:
        """When to start the next frame, on ``_core.clock()``."""
        return self.due - self.lead


@contextlib.contextmanager
def _precise_timers() -> Iterator[None]:
    """Windows rounds waits to 15.6 ms unless asked for 1 ms."""
    if sys.platform != "win32":
        yield
        return
    import ctypes
    winmm = ctypes.WinDLL("winmm")
    winmm.timeBeginPeriod(1)
    try:
        yield
    finally:
        winmm.timeEndPeriod(1)


def frames(fps: float = 60.0) -> Iterator[Frame]:
    """Run the event loop at ``fps`` turns a second until every window is
    closed; draw in the body::

        for frame in mvc.frames(120):
            with canvas:
                ...

    Between frames it sleeps in ``wait_events()``. Busy Python threads do
    not disturb the rhythm: each frame starts early enough, and appears when
    it is due. ``frames(window.refresh_rate)`` draws as often as the window's
    screen shows a new picture.
    """
    pace = _Pace(fps)
    with smooth_threads(), _precise_timers():
        is_open = _core.poll_events()
        while is_open:
            yield pace.frame()
            pace.drawn()
            is_open = _core.wait_events_until(pace.starts())
            while is_open and pace.starts() > _core.clock():  # an event came first
                is_open = _core.wait_events_until(pace.starts())


async def frames_async(fps: float = 60.0) -> AsyncIterator[Frame]:
    """``frames()`` for asyncio, under ``run()``: other tasks run between
    frames."""
    pace = _Pace(fps)
    with _precise_timers():
        while _core.open_window_count() > 0:
            yield pace.frame()
            pace.drawn()
            await asyncio.sleep(max(0.0, pace.starts() - _core.clock()))


_closed_waiters: "List[asyncio.Future[None]]" = []


async def windows_closed() -> None:
    """Under ``run()``: wait until every window is closed."""
    if _core.open_window_count() == 0:
        return
    waiter: "asyncio.Future[None]" = asyncio.get_running_loop().create_future()
    _closed_waiters.append(waiter)
    try:
        await waiter
    finally:
        _closed_waiters.remove(waiter)


def run(main: Coroutine[Any, Any, _T]) -> _T:
    """``asyncio.run(main)`` with window events::

        async def main():
            window = mvc.Window("Hello")
            ...
            await mvc.windows_closed()

        mvc.run(main())

    Window callbacks and tasks share this thread, so neither needs locks,
    and an ``async def`` callback runs as a task. While nothing happens the
    thread sleeps: there is no polling. The loop is a selector loop, which on
    Windows has no asyncio subprocesses and pipes.
    """
    def pump(timeout_ms: Optional[int]) -> None:
        _core.wait_events(FOREVER if timeout_ms is None else timeout_ms) if timeout_ms != 0 else _core.poll_events()
        if _closed_waiters and _core.open_window_count() == 0:
            for waiter in _closed_waiters:
                if not waiter.done():
                    waiter.set_result(None)

    async def start() -> _T:
        return await main

    _core.loop_retain()
    try:
        return _aio.run(lambda loop: start(), pump, _core.wake)
    finally:
        main.close()  # if it never started
        _core.loop_release()


# ---- windows --------------------------------------------------------------------------------

class Event:
    """A window event. ``type`` says which of the other fields are set."""

    type: EventType
    # MOUSE_MOVE, MOUSE_BUTTON, MOUSE_WHEEL and drags: logical pixels.
    # MOVE: the window's place on screen, physical pixels.
    x: float = 0.0
    y: float = 0.0
    button: int = 0  # a MouseButton
    clicks: int = 0  # 2 for a double click
    delta_x: float = 0.0  # wheel notches
    delta_y: float = 0.0
    pressed: bool = False  # MOUSE_BUTTON, KEY
    modifiers: int = 0  # Mod flags
    key: int = 0  # KEY: a Key
    repeat: bool = False  # KEY: held down
    text: str = ""  # TEXT_INPUT
    width: int = 0  # RESIZE
    height: int = 0
    scale: float = 1.0  # DPI_CHANGED
    damage: Tuple[int, int, int, int] = (0, 0, 0, 0)  # PAINT: physical pixels
    focused: bool = False  # FOCUS
    maximized: bool = False  # WINDOW_STATE
    minimized: bool = False
    formats: int = 0  # drags: DragFormat flags on offer
    actions: int = 0  # drags: DragAction flags the source allows
    action: int = 0  # DROP, DRAG_FINISHED: the DragAction done
    from_self: bool = False  # the drag began in this program

    def __init__(self, type: int, **fields: Any) -> None:
        self.__dict__.update(fields)
        self.type = EventType(type)

    def __repr__(self) -> str:
        shown = ", ".join(f"{k}={v!r}" for k, v in self.__dict__.items() if k != "type")
        return f"<Event {self.type.name}{': ' if shown else ''}{shown}>"


_open_windows: "Set[Window]" = set()  # a window stays open even if the program does not keep it


class Window(_core.Window):
    """A bare window: its events go to one callback, and you draw it."""

    def __init__(self, title: str = "", width: int = 640, height: int = 480, *,
                 flags: WindowFlag = WindowFlag.RESIZABLE, chrome: Chrome = Chrome.NATIVE,
                 owner: Optional["Window"] = None) -> None:
        super().__init__(title, width, height, int(flags), owner, int(chrome))
        self._canvases: "List[Canvas]" = []
        self._callback: Optional[Callable[[Event], object]] = None
        _open_windows.add(self)

        def dispatch(fields: Dict[str, Any]) -> None:
            if "keycode" in fields:
                fields["key"] = fields.pop("keycode")
            try:
                if self._callback is not None:
                    _aio.call(self._callback, Event(**fields))
            finally:
                if fields["type"] == EventType.CLOSE_REQUESTED:
                    self.destroy()

        super().on_event(dispatch)

    def on_event(self, callback: Optional[Callable[[Event], object]]) -> None:  # type: ignore[override]
        """Send every event of the window to ``callback`` (None: to nobody).
        CLOSE_REQUESTED is the last one: the window closes after it."""
        self._callback = callback

    def destroy(self) -> None:
        """Close the window now and free what is drawn on it."""
        super().destroy()
        self._canvases.clear()
        _open_windows.discard(self)

    def close(self) -> None:
        """Close the window as its close button does, with an event."""
        self.request_close()


# ---- drawing ------------------------------------------------------------------------------------

@dataclass(frozen=True)
class FontMetrics:
    ascent: float
    descent: float
    line_gap: float
    line_height: float


class Font(_core.Font):
    """A font at one size, in logical pixels.

    ``family`` may list several names, tried in order; "sans-serif",
    "serif" and "monospace" always work. Characters no family has come from
    the system's fonts, color emoji included.
    """

    def __init__(self, family: str = "sans-serif", size: float = 14.0, weight: int = FontWeight.REGULAR,
                 italic: bool = False) -> None:
        super().__init__(family, size, int(weight), italic)

    @property
    def metrics(self) -> FontMetrics:  # type: ignore[override]
        return FontMetrics(*super().metrics)

    def measure(self, text: str, max_width: float = 0.0) -> Tuple[float, float]:
        """(width, height) of the text, wrapped at ``max_width`` if given."""
        layout = _core.TextLayout(text, self, max_width)
        return layout.width, layout.height


class TextLayout(_core.TextLayout):
    """Text shaped and wrapped once, to draw many times or to edit: it maps
    between points and positions in the text, which count characters as
    ``text[position]`` does."""

    def __init__(self, text: str, font: Font, *, max_width: float = 0.0, align: TextAlign = TextAlign.START,
                 line_spacing: float = 1.0) -> None:
        super().__init__(text, font, max_width, int(align), line_spacing)
        self.text = text
        # The native side counts UTF-8 bytes.
        self._utf8 = None if text.isascii() else text.encode("utf-8")

    def _byte(self, position: int) -> int:
        return position if self._utf8 is None else len(self.text[:max(0, position)].encode("utf-8"))

    def _position(self, byte: int) -> int:
        return byte if self._utf8 is None else len(self._utf8[:byte].decode("utf-8", "ignore"))

    def hit_test(self, x: float, y: float) -> int:
        """The position nearest a point."""
        return self._position(super().hit_test(x, y))

    def caret(self, offset: int) -> Rect:
        """Where a caret at a position goes: x, y, width, height."""
        return super().caret(self._byte(offset))

    def selection(self, start: int, end: int) -> List[Rect]:
        """Rectangles that cover the text from ``start`` to ``end``."""
        return super().selection(self._byte(start), self._byte(end))

    def move_caret(self, offset: int, motion: int) -> int:
        """Where a CaretMotion leads: whole characters as people see them,
        words, lines."""
        return self._position(super().move_caret(self._byte(offset), int(motion)))


Image = _core.Image


class Canvas(_core.Canvas):
    """Draws on a window. Draw inside ``with canvas:``; the frame appears
    when the block ends, and nothing changes if it raises."""

    def __init__(self, window: Window, backend: Backend = Backend.AUTO) -> None:
        super().__init__(window, int(backend))
        window._canvases.append(self)

    def frame(self, damage: Optional[Tuple[int, int, int, int]] = None) -> "Canvas":
        """``with canvas.frame(event.damage):`` redraws only that part."""
        self.set_damage(damage)
        return self

    def __enter__(self) -> "Canvas":
        self.begin()
        return self

    def __exit__(self, exc_type: object, exc: object, tb: object) -> None:
        if exc_type is None:
            self.end()
        else:
            self.discard()

    @contextlib.contextmanager
    def clip(self, x: float, y: float, width: float, height: float) -> Iterator[None]:
        """Draw only inside the rectangle during the block."""
        self.push_clip(x, y, width, height)
        try:
            yield
        finally:
            self.pop_clip()

    @property
    def backend(self) -> Backend:
        return Backend(super().backend)


def register_font(family: str, path: str) -> None:
    """Make a .ttf, .otf or .ttc file usable as ``family`` in Font."""
    _core.register_font(family, path)


def register_font_data(family: str, data: bytes) -> None:
    """Make a font in memory usable as ``family`` in Font."""
    _core.register_font_data(family, data)


# ---- layout ------------------------------------------------------------------------------------------

Placement = Union[int, Tuple[int, int]]
"""A grid line, from 1 (negative: from the end), or (line, span)."""


class LayoutNode(_core.LayoutNode):
    """A box in a flexbox or grid layout::

        row = mvc.LayoutNode(mvc.LayoutStyle(direction="row", gap=8), children=[
            mvc.LayoutNode(mvc.LayoutStyle(width=100)),
            mvc.LayoutNode(mvc.LayoutStyle(grow=1)),
        ])
        row.compute(640, 480)
        x, y, width, height = row.children[1].frame

    ``columns`` and ``rows`` make it a grid; ``column`` and ``row`` place it
    in its parent's grid. ``measure(available_width, available_height)``
    gives the size of content such as text.
    """

    def __init__(self, style: Optional[LayoutStyle] = None, *, children: Sequence["LayoutNode"] = (),
                 columns: Optional[Sequence[Track]] = None, rows: Optional[Sequence[Track]] = None,
                 auto_columns: Optional[Track] = None, auto_rows: Optional[Track] = None,
                 column: Optional[Placement] = None, row: Optional[Placement] = None,
                 measure: Optional[Callable[[float, float], Tuple[float, float]]] = None) -> None:
        fixed: Dict[str, object] = {}
        if columns is not None or rows is not None:
            fixed["display"] = 1
        if auto_columns is not None:
            fixed["grid_auto_columns"] = track(auto_columns)
        if auto_rows is not None:
            fixed["grid_auto_rows"] = track(auto_rows)
        for axis, place in (("column", column), ("row", row)):
            if place is not None:
                start, span = place if isinstance(place, tuple) else (place, 1)
                fixed[f"grid_{axis}_start"], fixed[f"grid_{axis}_span"] = start, span
        self._fixed = fixed
        self._style = style if style is not None else LayoutStyle()
        super().__init__({**fixed, **self._style._layout_fields()})
        for axis_index, tracks in enumerate((columns, rows)):
            if tracks is not None:
                self.set_tracks(axis_index, [track(t) for t in tracks])
        if measure is not None:
            self.set_measure(measure)
        for child in children:
            self.insert(child)

    @property
    def style(self) -> LayoutStyle:
        return self._style

    @style.setter
    def style(self, style: LayoutStyle) -> None:
        self.set_style({**self._fixed, **style._layout_fields()})
        self._style = style

    def append(self, child: "LayoutNode") -> None:
        self.insert(child)

    @property
    def absolute_frame(self) -> Rect:
        """``frame`` relative to the root instead of the parent."""
        x, y, width, height = self.frame
        parent = self.parent
        while parent is not None:
            px, py, _, _ = parent.frame
            x, y, parent = x + px, y + py, parent.parent
        return x, y, width, height


# ---- dialogs ------------------------------------------------------------------------------------------

@dataclass(frozen=True)
class DialogResult:
    """How a file dialog or message box ended."""

    status: Result
    paths: List[str]
    filter_index: int
    button: MessageButton
    backend: str  # what showed it: "windows", "portal", "builtin", ...

    @property
    def ok(self) -> bool:
        return self.status == Result.OK

    @property
    def path(self) -> Optional[str]:
        """The file or folder chosen, None if there is none."""
        return self.paths[0] if self.paths else None


def _dialog(callback: Callable[[DialogResult], object]) -> Callable[[Dict[str, Any]], None]:
    if not callable(callback):
        raise TypeError("the callback must be callable")

    def done(d: Dict[str, Any]) -> None:
        _aio.call(callback, DialogResult(Result(d["status"]), list(d["paths"]), d["filter_index"],
                                         MessageButton(d["button"]), d["backend"]))

    return done


def file_dialog(callback: Callable[[DialogResult], object], kind: FileDialog = FileDialog.OPEN, *,
                title: Optional[str] = None, folder: Optional[str] = None, file_name: Optional[str] = None,
                filters: Optional[Sequence[Tuple[str, str]]] = None, filter_index: int = 0, multiple: bool = False,
                parent: Optional[Window] = None, accept_label: Optional[str] = None) -> None:
    """Show the system's file dialog; ``callback`` gets the result.
    ``filters`` are (name, patterns) pairs such as ("Images", "*.png;*.jpg")."""
    _core.file_dialog(_dialog(callback), int(kind), title, folder, file_name,
                      None if filters is None else list(filters), filter_index, multiple, parent, accept_label)


def message_box(callback: Callable[[DialogResult], object], message: str, *, title: Optional[str] = None,
                detail: Optional[str] = None, icon: MessageIcon = MessageIcon.INFO,
                buttons: MessageButtons = MessageButtons.OK, default_button: MessageButton = MessageButton.NONE,
                parent: Optional[Window] = None) -> None:
    """Show the system's message box; ``callback`` gets the button."""
    _core.message_box(_dialog(callback), message, title, detail, int(icon), int(buttons), int(default_button), parent)


def dialog_pending_count() -> int:
    return _core.dialog_pending_count()


# ---- tray and notifications ----------------------------------------------------------------------------

@dataclass(frozen=True)
class TrayEvent:
    type: TrayEventType
    item_id: int  # MENU_ITEM
    x: int
    y: int


@dataclass(frozen=True)
class TrayMenuItem:
    """An entry of a tray menu. A ``label`` of None is a separator; ``parent``
    is the id of the submenu it belongs to."""

    id: int
    label: Optional[str]
    flags: TrayItem = TrayItem(0)
    parent: int = 0


_trays: "Set[Tray]" = set()


class Tray(_core.Tray):
    """An icon in the system tray, ``icon`` as RGBA pixels."""

    def __init__(self, icon: bytes, width: int, height: int, tooltip: str = "",
                 callback: Optional[Callable[[TrayEvent], object]] = None) -> None:
        native: Optional[Callable[[Dict[str, Any]], None]] = None
        if callback is not None:
            fn = callback

            def dispatch(d: Dict[str, Any]) -> None:
                _aio.call(fn, TrayEvent(TrayEventType(d["type"]), d["item_id"], d["x"], d["y"]))

            native = dispatch
        super().__init__(icon, width, height, tooltip, native)
        _trays.add(self)

    def destroy(self) -> None:
        """Take the icon away."""
        super().destroy()
        _trays.discard(self)

    def set_menu(self, items: Sequence[TrayMenuItem]) -> None:  # type: ignore[override]
        super().set_menu([(i.id, i.parent, i.label, int(i.flags) | (TrayItem.SEPARATOR if i.label is None else 0))
                          for i in items])

    @property
    def status(self) -> TrayStatus:
        return TrayStatus(super().status)


def tray_count() -> int:
    return _core.tray_count()


@dataclass(frozen=True)
class NotificationEvent:
    type: NotificationEventType
    id: int
    action_index: int  # ACTION: the button pressed


def notify(title: str, body: Optional[str] = None, *, actions: Optional[Sequence[str]] = None,
           urgency: Urgency = Urgency.NORMAL, callback: Optional[Callable[[NotificationEvent], object]] = None,
           icon: Optional[bytes] = None, icon_width: int = 0, icon_height: int = 0) -> int:
    """Show a system notification; returns its id."""
    native: Optional[Callable[[Dict[str, Any]], None]] = None
    if callback is not None:
        fn = callback

        def dispatch(d: Dict[str, Any]) -> None:
            _aio.call(fn, NotificationEvent(NotificationEventType(d["type"]), d["id"], d["action_index"]))

        native = dispatch
    return _core.notify(title, body, None if actions is None else list(actions), int(urgency), native, icon,
                        icon_width, icon_height)


def close_notification(notification_id: int) -> None:
    _core.close_notification(notification_id)


# ---- the desktop -------------------------------------------------------------------------------------------

@dataclass(frozen=True)
class Appearance:
    """What the user chose in the desktop's settings."""

    accent: Optional[Tuple[float, float, float]] = None
    color_scheme: ColorScheme = ColorScheme.NO_PREFERENCE
    reduced_motion: bool = False


def _appearance(d: Mapping[str, Any]) -> Appearance:
    return Appearance(d["accent"], ColorScheme(d["color_scheme"]), d["reduced_motion"])


def appearance() -> Appearance:
    return _appearance(_core.appearance())


def watch_appearance(callback: Callable[[Appearance], object]) -> int:
    """Call ``callback`` whenever the desktop's appearance changes; returns
    an id for ``unwatch_appearance()``."""
    return _core.watch_appearance(lambda d: _aio.call(callback, _appearance(d)))


def unwatch_appearance(watch_id: int) -> None:
    _core.unwatch_appearance(watch_id)


def simulate_appearance(value: Optional[Appearance]) -> None:
    """Tests: act as if the desktop had this appearance (None: stop)."""
    if value is None:
        _core.simulate_appearance(None)
        return
    fields = dataclasses.asdict(value)
    fields["color_scheme"] = int(value.color_scheme)
    _core.simulate_appearance(fields)


def set_app_info(app_id: str, display_name: str) -> None:
    """Name the program for notifications and the tray, before using them."""
    _core.set_app_info(app_id, display_name)


def open_url(url: str) -> None:
    """Open an http, https, file or mailto link with the desktop's program."""
    _core.open_url(url)


def file_watch_add(path: str, callback: Callable[[str], object]) -> int:
    """Call ``callback(path)`` after a file, or something in a folder,
    changed; returns an id for ``file_watch_remove()``."""
    return _core.file_watch_add(path, lambda changed: _aio.call(callback, changed))


def file_watch_remove(watch_id: int) -> None:
    _core.file_watch_remove(watch_id)


def file_watch_count() -> int:
    return _core.file_watch_count()


# ---- printing ------------------------------------------------------------------------------------------------

def printers() -> List[Tuple[str, bool]]:
    """(name, is the default) of every printer, the default first."""
    return _core.printers()


def print_dpi_size(paper_width_mm: float = 0.0, paper_height_mm: float = 0.0, dpi: float = 0.0,
                   landscape: bool = False) -> Tuple[int, int]:
    """Size in pixels of a page image for that paper and resolution."""
    return _core.print_dpi_size(paper_width_mm, paper_height_mm, dpi, landscape)


class PrintJob(_core.PrintJob):
    """Pages of RGBA pixels to print or to write as a PDF."""

    def submit(self, done: Optional[Callable[[Result, str], object]] = None) -> None:  # type: ignore[override]
        """Print on a helper thread; ``done(status, detail)`` when finished."""
        if done is None:
            super().submit(None)
            return
        fn = done
        super().submit(lambda status, detail: _aio.call(fn, Result(status), detail))
