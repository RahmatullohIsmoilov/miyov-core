# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""What every widget shares: the ``with`` nesting, properties that follow
signals, callbacks, signals and models."""

from __future__ import annotations

import threading
import weakref
from contextvars import ContextVar, Token
from typing import (TYPE_CHECKING, Any, Callable, Dict, Generic, Iterable, List, Optional, Sequence, Tuple,
                    Type, TypeVar, Union, cast, overload)

from . import _aio, _miyov
from ._enums import (Animate, DragAction, DragFormat, Easing, EventType, Key, Mod, ModelChange, Transition, _Kind, _Prop,
                     _WidgetEvent)
from ._style import Color, LayoutStyle, Style, merge

if TYPE_CHECKING:
    from typing_extensions import Self, TypedDict, Unpack

    from ._app import App, Window

    class WidgetOptions(TypedDict, total=False):
        """Options every widget takes."""

        parent: Optional["Container"]
        style: "StyleLike"
        visible: Union[bool, "Signal[Any]"]
        enabled: Union[bool, "Signal[Any]"]
        opacity: Union[float, "Signal[float]"]
        tooltip: Optional[str]
        accessible_label: Optional[str]
        on_focus: Optional[Callable[[bool], object]]

T = TypeVar("T")
U = TypeVar("U")
F = TypeVar("F", bound=Callable[..., object])
W = TypeVar("W", bound="Widget")

StyleLike = Union[Style, LayoutStyle, str, Sequence[LayoutStyle], None]
"""A Style, several (later ones win), or the name of one made with App.define_style."""

_current_app: "Optional[App]" = None
_current_parent: "ContextVar[Optional[Container]]" = ContextVar("miyov_parent", default=None)


def current_app(what: str) -> "App":
    if _current_app is None or not _current_app.alive:
        raise RuntimeError(f"{what}: create an App first, such as app = mv.App(\"My app\")")
    return _current_app


def set_current_app(app: "Optional[App]") -> None:
    global _current_app
    _current_app = app


def app_is_current(app: "App") -> bool:
    return _current_app is app


# ---- texts and signals -------------------------------------------------------------------------

class Tr:
    """A text to translate, made by ``mv.tr()``. Widgets showing it follow
    ``App.locale``."""

    __slots__ = ("context", "msgid")

    def __init__(self, msgid: str, context: Optional[str] = None) -> None:
        self.msgid = msgid
        self.context = context

    def __str__(self) -> str:
        return current_app("tr").translate(self.msgid, context=self.context)

    def __repr__(self) -> str:
        return f"tr({self.msgid!r})"


def tr(msgid: str, *, context: Optional[str] = None) -> Tr:
    """Mark a widget's text for translation: ``mv.Button(mv.tr("Open"))``."""
    return Tr(msgid, context)


class Subscription:
    """A callback that is connected until ``cancel()``."""

    def __init__(self, cancel: Callable[[], None]) -> None:
        self._cancel: Optional[Callable[[], None]] = cancel

    @property
    def active(self) -> bool:
        return self._cancel is not None

    def cancel(self) -> None:
        if self._cancel is not None:
            cancel, self._cancel = self._cancel, None
            cancel()


class Signal(Generic[T]):
    """A value that widgets follow::

        volume = mv.Signal(50.0)
        mv.Slider(value=volume)
        mv.Label(volume.map(lambda v: f"{v:.0f}%"))

    Give one to a widget instead of a plain text, number or bool. Input
    widgets also write what the user does back into it. Setting a plain value
    on an input widget changes its signal; on any other widget it ends the
    connection. Numbers read as float, whatever was put in; use ``App.post`` to set one from another
    thread.
    """

    @overload
    def __init__(self: "Signal[bool]", value: bool, *, app: "Optional[App]" = ...) -> None: ...
    @overload
    def __init__(self: "Signal[float]", value: float, *, app: "Optional[App]" = ...) -> None: ...
    @overload
    def __init__(self: "Signal[str]", value: str, *, app: "Optional[App]" = ...) -> None: ...

    def __init__(self, value: Any, *, app: "Optional[App]" = None) -> None:
        self._is_bool = isinstance(value, bool)
        self._computed_from: Optional[Tuple[Callable[[], Any], Tuple[Signal[Any], ...]]] = None
        self._app = app if app is not None else current_app("Signal")
        self._native = _miyov.Signal(self._app._native, value if isinstance(value, str) else float(value))

    @property
    def value(self) -> T:
        raw = self._native.value
        return cast(T, bool(raw) if self._is_bool else raw)

    @value.setter
    def value(self, value: T) -> None:
        self._native.value = value if isinstance(value, str) else float(cast(float, value))

    def on_change(self, callback: Callable[[T], object]) -> Subscription:
        """Call ``callback(new value)`` after every change."""
        me = weakref.ref(self)  # or the signal could never be freed

        def changed() -> None:
            signal = me()
            if signal is not None:
                _aio.call(callback, signal.value)

        app, native = self._app, self._native
        token = native.on_change(changed)
        return Subscription(lambda: native.unsubscribe(token) if app.alive else None)

    @overload
    def map(  # pyright: ignore[reportOverlappingOverload]
        self, fn: Callable[[T], bool]) -> "Signal[bool]": ...
    @overload
    def map(self, fn: Callable[[T], float]) -> "Signal[float]": ...
    @overload
    def map(self, fn: Callable[[T], str]) -> "Signal[str]": ...

    def map(self, fn: Callable[[T], Any]) -> "Signal[Any]":
        """A signal that is always ``fn(this value)``."""
        return _computed(lambda: fn(self.value), (self,))

    def __repr__(self) -> str:
        return f"<Signal {self.value!r}>"


@overload
def computed(  # pyright: ignore[reportOverlappingOverload]
    fn: Callable[[], bool], *signals: Signal[Any]) -> Signal[bool]: ...
@overload
def computed(fn: Callable[[], float], *signals: Signal[Any]) -> Signal[float]: ...
@overload
def computed(fn: Callable[[], str], *signals: Signal[Any]) -> Signal[str]: ...


def computed(fn: Callable[[], Any], *signals: Signal[Any]) -> Signal[Any]:
    """A signal worked out from others: ``fn()`` runs again whenever one of
    ``signals`` changes::

        area = mv.computed(lambda: width.value * height.value, width, height)
    """
    return _computed(fn, signals)


def _computed(fn: Callable[[], Any], signals: Sequence[Signal[Any]]) -> Signal[Any]:
    if not signals:
        raise ValueError("computed: name the signals it depends on")
    result: Signal[Any] = Signal(fn(), app=signals[0]._app)
    links: List[Subscription] = []

    app = result._app

    def cancel() -> None:
        for link in links:
            link.cancel()

    def unlink(_: object) -> None:
        # The garbage collector may be running on another thread.
        if threading.get_ident() == app._thread:
            cancel()
        elif app.alive:
            app._native.post(cancel)

    # The result needs its sources and the function; the sources know the
    # result only as long as something uses it.
    target = weakref.ref(result, unlink)
    result._computed_from = (fn, tuple(signals))

    def update(_: object) -> None:
        out = target()
        if out is not None and out._computed_from is not None:
            out.value = out._computed_from[0]()

    links.extend(s.on_change(update) for s in signals)
    return result


Text = Union[str, Tr, Signal[Any]]
"""What a widget shows: a text, ``mv.tr(...)``, or a Signal."""


# ---- models ---------------------------------------------------------------------------------------

class Model:
    """Rows of text cells, shown by ListView, Table, TreeView and Dropdown.
    Rows have ids that stay the same when the model is sorted or filtered::

        files = mv.Model(["Name", "Size"])
        files.append("notes.txt", "2 KB")
        mv.Table(model=files)
    """

    def __init__(self, columns: Sequence[str], *, app: "Optional[App]" = None) -> None:
        self._app = app if app is not None else current_app("Model")
        self._native = _miyov.Model(self._app._native, list(columns))
        self._filter: Optional[Signal[str]] = None

    def append(self, *cells: object) -> int:
        """Add a row at the end; returns its id."""
        return self.insert(cells)

    def extend(self, rows: Iterable[Sequence[object]]) -> List[int]:
        return [self.insert(row) for row in rows]

    def insert(self, cells: Sequence[object], *, parent: int = 0, index: Optional[int] = None) -> int:
        """Add a row, under ``parent`` for a tree; returns its id."""
        return self._native.insert([str(c) for c in cells], parent, -1 if index is None else index)

    def remove(self, row: int) -> None:
        self._native.remove(row)

    def clear(self) -> None:
        self._native.clear()

    def cell(self, row: int, column: int = 0) -> str:
        return self._native.cell(row, column)

    def set_cell(self, row: int, column: int, value: object) -> None:
        self._native.set_cell(row, column, str(value))

    def row(self, row: int) -> List[str]:
        return self._native.row(row)

    def children(self, parent: int = 0) -> List[int]:
        """Ids of the rows under ``parent`` (0: the top level)."""
        return self._native.children(parent)

    def parent(self, row: int) -> int:
        return self._native.parent(row)

    def __contains__(self, row: object) -> bool:
        return isinstance(row, int) and row in self._native

    def __len__(self) -> int:
        """Rows at the top level."""
        return len(self._native)

    @property
    def column_count(self) -> int:
        return self._native.column_count

    def set_column_title(self, column: int, title: str) -> None:
        self._native.set_column_title(column, title)

    def set_display_column(self, column: int) -> None:
        """The column shown by lists, trees and dropdowns."""
        self._native.set_display_column(column)

    def sort(self, column: Optional[int], *, descending: bool = False) -> None:
        """Sort by a column; None goes back to the order of insertion."""
        self._native.sort(-1 if column is None else column, descending)

    def set_filter(self, text: Optional[Signal[str]], column: Optional[int] = None) -> None:
        """Show only rows containing the signal's text (None: all rows)."""
        self._native.set_filter(None if text is None else text._native, -1 if column is None else column)
        self._filter = text

    @property
    def visible(self) -> List[int]:
        """Ids of the top-level rows that pass the filter, in order."""
        return self._native.visible

    @property
    def visible_count(self) -> int:
        return self._native.visible_count

    def bind_count(self, widget: "Widget") -> None:
        """Show ``visible_count`` as the widget's text."""
        self._native.bind_count(widget._native, int(_Prop.TEXT))

    def on_change(self, callback: Callable[[ModelChange, int], object]) -> Subscription:
        """Call ``callback(what changed, row id)`` after every change."""
        app, native = self._app, self._native
        token = native.subscribe(lambda change, row: _aio.call(callback, ModelChange(change), row))
        return Subscription(lambda: native.unsubscribe(token) if app.alive else None)

    def destroy(self) -> None:
        """Remove it from the widgets that show it and free it now."""
        self._native.destroy()


# ---- keyboard shortcuts ---------------------------------------------------------------------------

_MODIFIERS = {"ctrl": Mod.CTRL, "control": Mod.CTRL, "shift": Mod.SHIFT, "alt": Mod.ALT, "super": Mod.SUPER,
              "win": Mod.SUPER, "cmd": Mod.SUPER}
_KEYS = {"-": Key.MINUS, "=": Key.EQUAL, "[": Key.LEFT_BRACKET, "]": Key.RIGHT_BRACKET, "\\": Key.BACKSLASH,
         ";": Key.SEMICOLON, "'": Key.APOSTROPHE, "`": Key.GRAVE, ",": Key.COMMA, ".": Key.PERIOD, "/": Key.SLASH,
         "esc": Key.ESCAPE, "del": Key.DELETE, "ins": Key.INSERT, "return": Key.ENTER}


def parse_shortcut(text: str) -> Tuple[Key, Mod]:
    """The key and modifiers of a shortcut such as "Ctrl+Shift+S", "F5" or
    "Alt+Page Up"."""
    *names, last = [part.strip() for part in text.split("+")]
    mods = Mod(0)
    for name in names:
        if name.lower() not in _MODIFIERS:
            raise ValueError(f"shortcut {text!r}: {name!r} is not Ctrl, Shift, Alt or Super")
        mods |= _MODIFIERS[name.lower()]
    key = _KEYS.get(last.lower())
    if key is None:
        name = last.upper().replace(" ", "_")
        key = Key.__members__.get("D" + name if name.isdigit() else name)
    if key is None:
        raise ValueError(f"shortcut {text!r}: there is no key {last!r} (see miyov.Key)")
    return key, mods


# ---- callbacks and drag and drop ----------------------------------------------------------------------

class Handler(Generic[F]):
    """A callback property such as ``Button.on_click``: assign a function,
    or None to disconnect it."""

    def __init__(self, event: int, args: Callable[[Any], Tuple[object, ...]] = lambda w: ()) -> None:
        self._event = int(event)
        self._args = args

    def __set_name__(self, owner: type, name: str) -> None:
        self._name = name

    @overload
    def __get__(self, widget: None, owner: type) -> "Self": ...
    @overload
    def __get__(self, widget: "Widget", owner: type) -> Optional[F]: ...

    def __get__(self, widget: "Optional[Widget]", owner: type) -> Any:
        if widget is None:
            return self
        entry = widget._handlers.get(self._name)
        return entry[1] if entry is not None else None

    def __set__(self, widget: "Widget", callback: Optional[F]) -> None:
        old = widget._handlers.pop(self._name, None)
        if old is not None:
            widget._native.disconnect(old[0])
        if callback is None:
            return
        if not callable(callback):
            raise TypeError(f"{self._name} must be a function, not {type(callback).__name__}")
        fn, args = callback, self._args
        connection = widget._native.connect(self._event, lambda: _aio.call(fn, *args(widget)))
        widget._handlers[self._name] = (connection, callback)


class DragData:
    """What a drag carries: text, files, or both."""

    def __init__(self, text: Optional[str] = None, files: Optional[Sequence[str]] = None,
                 actions: DragAction = DragAction.COPY) -> None:
        self.text = text
        self.files = None if files is None else list(files)
        self.actions = actions


class DropEvent:
    """What a drop target sees. ``type`` is DRAG_ENTER, DRAG_OVER,
    DRAG_LEAVE or DROP; ``text`` and ``files`` come with DROP."""

    def __init__(self, d: Dict[str, Any]) -> None:
        self.type = EventType(d["type"])
        self.x: float = d["x"]
        self.y: float = d["y"]
        self.formats = DragFormat(d["formats"])
        self.actions = DragAction(d["actions"])
        self.modifiers: int = d["modifiers"]
        self.from_keyboard: bool = d["from_keyboard"]
        self.from_self: bool = d["from_self"]
        self.source: Optional[Widget] = None if d["source"] is None else wrap(d["source"])
        self.text: Optional[str] = d.get("text")
        self.files: List[str] = d.get("files", [])


# ---- widgets --------------------------------------------------------------------------------------------

_classes: "Dict[int, Type[Widget]]" = {}


def wrap(native: _miyov.Widget) -> "Widget":
    """The Python widget of a native one, made if there is none yet."""
    known = native.peer
    if known is not None:
        return cast(Widget, known)
    cls = _classes.get(native.kind, Container)
    widget = cls.__new__(cls)
    widget._attach(native)
    native.peer = widget
    return widget


class Widget:
    """The base of every widget. Create widgets inside ``with`` blocks of
    windows and containers; the App owns them, so you only need to keep the
    ones you want to change later.

    Options every widget takes: ``style``, ``visible``, ``enabled``,
    ``opacity``, ``tooltip``, ``accessible_label``, ``on_focus`` and
    ``parent`` (instead of the surrounding ``with`` block).
    """

    _KIND: int = 0
    _TWO_WAY: Tuple[int, ...] = ()  # the _Prop that the user can change
    _native: _miyov.Widget
    _handlers: Dict[str, Tuple[int, Any]]
    _bound: Dict[int, Signal[Any]]
    _style: StyleLike
    _context_menu: "Optional[Widget]"

    def __init_subclass__(cls, **kwargs: Any) -> None:
        super().__init_subclass__(**kwargs)
        # A class of the package stands for its kind; apps may subclass it.
        if "_KIND" in cls.__dict__:
            _classes[int(cls._KIND)] = cls

    def __init__(self) -> None:
        raise TypeError(f"{type(self).__name__} cannot be created directly")

    # ---- creation, for subclasses ----
    def _attach(self, native: _miyov.Widget) -> None:
        self._native = native
        self._handlers = {}
        self._bound = {}
        self._style = None
        self._context_menu = None

    def _create(self, options: "WidgetOptions", text: Optional[Text] = None) -> None:
        parent = options.pop("parent", None) or _current_parent.get()
        if parent is None:
            raise RuntimeError(f"{type(self).__name__}: create it inside `with mv.Window(...):` or a container's "
                               "`with` block, or pass parent=")
        self._attach(parent._add(type(self)._KIND, self))
        self._native.peer = self
        if text is not None:
            self._set_text(text)

    def _finish(self, options: "WidgetOptions") -> None:
        """Apply the options every widget takes."""
        for name, value in options.items():
            if name not in _OPTIONS:
                raise TypeError(f"{type(self).__name__} has no option {name!r}")
            if value is not None:
                setattr(self, name, value)

    def _follow(self, prop: int, value: object) -> bool:
        """Bind a property to a Signal; False if `value` is not one. What
        the user can edit stays bound then, and the plain value goes to the
        signal too."""
        if isinstance(value, Signal):
            self._native.bind(prop, value._native)
            self._bound[prop] = value  # a signal lives as long as something uses it
            return True
        if prop in self._bound and prop not in self._TWO_WAY:
            del self._bound[prop]
            self._native.bind(prop, None)
        return False

    def _set_text(self, value: Text) -> None:
        if self._follow(_Prop.TEXT, value):
            return
        if isinstance(value, Tr):
            self._native.set_text_key(value.msgid, value.context)
        else:
            self._native.text = str(value)

    def _set_value(self, value: Union[float, Signal[Any]]) -> None:
        if not self._follow(_Prop.VALUE, value):
            self._native.value = float(cast(float, value))

    # ---- identity ----
    def __repr__(self) -> str:
        name = type(self).__name__
        if not self._native.alive:
            return f"<{name} (destroyed)>"
        text = self._native.text
        return f"<{name} {text!r}>" if text else f"<{name}>"

    def __eq__(self, other: object) -> bool:
        return isinstance(other, Widget) and self._native == other._native

    def __hash__(self) -> int:
        return hash(self._native)

    @property
    def alive(self) -> bool:
        """False once the widget was destroyed; using it then raises."""
        return self._native.alive

    # ---- the tree ----
    @property
    def parent(self) -> "Optional[Container]":
        native = self._native.parent
        return None if native is None else cast(Container, wrap(native))

    @property
    def children(self) -> "List[Widget]":
        return [wrap(n) for n in self._native.children if n.kind != _Kind.TOOLTIP]

    @property
    def window(self) -> "Window":
        from ._app import wrap_window
        native = self._native.window
        if native is None:
            raise RuntimeError("the widget is not in a window")
        return wrap_window(native)

    def move_to(self, parent: "Container", index: Optional[int] = None) -> None:
        """Move the widget, with everything in it, to another container,
        also in another window."""
        self._native.reparent(parent._native, -1 if index is None else index)

    def destroy(self, *, animated: bool = False) -> None:
        """Remove the widget and everything in it. ``animated`` plays its
        transition first."""
        if animated:
            self._native.destroy_animated()
        else:
            self._native.destroy()

    # ---- options ----
    @property
    def visible(self) -> bool:
        return self._native.visible

    @visible.setter
    def visible(self, value: Union[bool, Signal[Any]]) -> None:
        if not self._follow(_Prop.VISIBLE, value):
            self._native.visible = bool(value)

    @property
    def enabled(self) -> bool:
        return self._native.enabled

    @enabled.setter
    def enabled(self, value: Union[bool, Signal[Any]]) -> None:
        if not self._follow(_Prop.ENABLED, value):
            self._native.enabled = bool(value)

    @property
    def opacity(self) -> float:
        return self._native.opacity

    @opacity.setter
    def opacity(self, value: Union[float, Signal[float]]) -> None:
        if not self._follow(_Prop.OPACITY, value):
            self._native.opacity = float(cast(float, value))

    @property
    def tooltip(self) -> Optional[str]:
        for child in self._native.children:
            if child.kind == _Kind.TOOLTIP:
                return child.text
        return None

    @tooltip.setter
    def tooltip(self, text: Optional[str]) -> None:
        self._native.set_tooltip(text)

    @property
    def accessible_label(self) -> str:
        """What a screen reader calls the widget. Set None to go back to
        its own text."""
        return cast(str, self._native.a11y()["label"])

    @accessible_label.setter
    def accessible_label(self, text: Optional[str]) -> None:
        self._native.set_accessible_label(text)

    @property
    def style(self) -> StyleLike:
        return self._style

    @style.setter
    def style(self, style: StyleLike) -> None:
        app = _app_of(self._native)
        named: Optional[str] = style if isinstance(style, str) else None
        wanted = app._named_layout(named) if named is not None else merge(cast(Any, style))
        if isinstance(wanted, Style) and wanted.base is not None:
            wanted = app._named_layout(wanted.base) | wanted
        fields = wanted._layout_fields()
        if fields or self._style is not None:
            self._native.set_layout(fields)
        if named is None:
            named = app._theme_style(wanted) if isinstance(wanted, Style) else ""
        if named != self._native.style:
            self._native.style = named
        self._style = style

    on_focus = Handler[Callable[[bool], object]](_WidgetEvent.FOCUS, lambda w: (w.has_focus,))
    """``on_focus(focused)`` when the widget gets or loses the keyboard focus."""

    # ---- focus and place ----
    def focus(self) -> None:
        """Give the widget the keyboard focus."""
        self._native.focus()

    @property
    def has_focus(self) -> bool:
        return self._native.has_focus

    @property
    def frame(self) -> Tuple[float, float, float, float]:
        """x, y, width and height in the window, after the last layout."""
        return self._native.frame

    def scroll_into_view(self) -> None:
        self._native.scroll_into_view()

    @property
    def context_menu(self) -> "Optional[Widget]":
        """The Menu or ContextMenu a right click or Shift+F10 opens."""
        return self._context_menu

    @context_menu.setter
    def context_menu(self, menu: "Optional[Widget]") -> None:
        self._native.set_context_menu(None if menu is None else menu._native)
        self._context_menu = menu

    # ---- animation ----
    def animate(self, what: Animate, to: float, duration_ms: int = 200, easing: Easing = Easing.STANDARD) -> int:
        """Move a property smoothly from where it is to ``to``; returns an id
        for ``App.cancel_animation()``."""
        return self._native.animate(int(what), to, duration_ms, int(easing))

    def set_transition(self, transition: Transition, duration_ms: int = 200,
                       easing: Easing = Easing.STANDARD) -> None:
        """How the widget appears and disappears when ``visible`` changes
        and with ``destroy(animated=True)``."""
        self._native.set_transition(int(transition), duration_ms, int(easing))

    @property
    def translation(self) -> Tuple[float, float]:
        """Offset of the drawing from the widget's place, for effects."""
        return self._native.translation

    @translation.setter
    def translation(self, offset: Tuple[float, float]) -> None:
        self._native.translation = offset

    # ---- drag and drop ----
    def set_drag_source(self, provide: Optional[Callable[[], Optional[DragData]]],
                        finished: Optional[Callable[[DragAction], object]] = None) -> None:
        """Let the user drag the widget. ``provide()`` gives the data when a
        drag starts (None: no drag now); ``finished(action)`` tells what the
        target did. Ctrl+Shift+D does the same with the keyboard."""
        if provide is None:
            self._native.set_drag_source(None)
            return
        give, done = provide, finished

        def data() -> Optional[Tuple[Optional[str], Optional[List[str]], int]]:
            d = give()
            return None if d is None else (d.text, d.files, int(d.actions))

        self._native.set_drag_source(
            data, None if done is None else lambda action: _aio.call(done, DragAction(action)))

    def set_drop_target(self, formats: DragFormat,
                        callback: Optional[Callable[[DropEvent], Optional[DragAction]]]) -> None:
        """Accept drops of ``formats``. ``callback(event)`` answers with the
        action a drop does, or None to refuse. None instead of a callback
        stops accepting."""
        if callback is None:
            self._native.set_drop_target(0, None)
            return
        fn = callback

        def answer(d: Dict[str, Any]) -> int:
            action = fn(DropEvent(d))
            return 0 if action is None else int(action)

        self._native.set_drop_target(int(formats), answer)

    def start_keyboard_drag(self) -> None:
        """What Ctrl+Shift+D does on a focused drag source."""
        self._native.start_keyboard_drag()

    # ---- pop-out windows ----
    def pop_out(self, title: Optional[str] = None, width: int = 0, height: int = 0) -> "Window":
        """Move the widget into a window of its own; closing that window
        brings it back."""
        from ._app import wrap_window
        return wrap_window(self._native.pop_out(title, width, height))

    def dock(self) -> None:
        """Bring a popped-out widget back."""
        self._native.dock()

    @property
    def popout_window(self) -> "Optional[Window]":
        from ._app import wrap_window
        native = self._native.popout_window
        return None if native is None else wrap_window(native)

    on_dock = Handler[Callable[[bool], object]](_WidgetEvent.DOCK, lambda w: (w.popout_window is not None,))
    """``on_dock(popped_out)`` after the widget popped out or came back."""

    # ---- the theme and accessibility, for tests and custom drawing ----
    def theme_color(self, token: str) -> Tuple[float, float, float, float]:
        """A color of the theme as this widget sees it."""
        return self._native.theme_color(token)

    def theme_number(self, token: str) -> float:
        return self._native.theme_number(token)

    def a11y(self) -> Dict[str, Any]:
        """What a screen reader is told about the widget."""
        return self._native.a11y()


_OPTIONS = frozenset({"style", "visible", "enabled", "opacity", "tooltip", "accessible_label", "on_focus"})


class Container(Widget):
    """A widget that holds others: use it in a ``with`` statement."""

    _tokens: "List[Token[Optional[Container]]]"

    def _attach(self, native: _miyov.Widget) -> None:
        super()._attach(native)
        self._tokens = []

    def _add(self, kind: int, child: Widget) -> _miyov.Widget:
        """Create the native widget of a new child."""
        return self._native.add(int(kind))

    def __enter__(self) -> "Self":
        self._tokens.append(_current_parent.set(self))
        return self

    def __exit__(self, exc_type: object, exc: object, tb: object) -> None:
        _current_parent.reset(self._tokens.pop())

    def clear(self) -> None:
        """Destroy everything in it."""
        for child in self._native.children:
            if child.kind != _Kind.TOOLTIP:
                child.destroy()


def _app_of(native: _miyov.Widget) -> "App":
    from ._app import app_of
    return app_of(native.app)


__all__ = [
    "Color", "Container", "DragData", "DropEvent", "Handler", "Model", "Signal", "StyleLike",
    "Subscription", "Text", "Tr", "Widget", "computed", "parse_shortcut", "tr",
]
