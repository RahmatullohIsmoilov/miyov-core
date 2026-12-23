# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""One class per widget."""

from __future__ import annotations

import datetime
from dataclasses import dataclass
from typing import TYPE_CHECKING, Any, Callable, Dict, Iterable, List, Optional, Sequence, Tuple, Union, cast

from . import _aio, _miyov
from ._base import Container, Handler, Model, Signal, Text, Tr, Widget, parse_shortcut
from ._enums import Completion, ImageFit, _Kind, _MenuFlag, _Prop, _WidgetEvent
from ._style import Color

if TYPE_CHECKING:
    from typing_extensions import Unpack

    from ._base import WidgetOptions

__all__ = [
    "Accordion", "Button", "Calendar", "Card", "Checkbox", "ColorPicker", "Column", "ComboBox", "ContextMenu",
    "DatePicker", "Dropdown", "Expander", "GroupBox", "Hyperlink", "Image", "Label", "ListView", "Menu", "MenuBar",
    "MenuItem", "MenuSeparator", "Modal", "NumberInput", "ProgressBar", "RadioGroup", "Row", "ScrollView",
    "Separator", "Slider", "Spinner", "Splitter", "StatusBar", "Tab", "TabView", "Table", "TableColumn", "TextArea",
    "TextInput", "Toast", "Toggle", "Toolbar", "TreeView",
]

_EPOCH = datetime.date(1970, 1, 1)


# ---- shared parts ------------------------------------------------------------------------------------

class _TextWidget(Widget):
    """A widget with a text."""

    @property
    def text(self) -> str:
        return self._native.text

    @text.setter
    def text(self, value: Text) -> None:
        self._set_text(value)


class _TextContainer(Container, _TextWidget):
    """A container with a text, such as a title."""


class _NumberWidget(Widget):
    """A widget with a number in a range."""

    @property
    def value(self) -> float:
        return self._native.value

    @value.setter
    def value(self, value: Union[float, Signal[float]]) -> None:
        self._set_value(value)

    def set_range(self, minimum: float, maximum: float, step: float = 0.0) -> None:
        """Limits of the value; ``step`` 0 allows everything between."""
        self._native.set_range(minimum, maximum, step)


class _CheckWidget(_TextWidget):
    """A widget that is on or off."""

    _TWO_WAY = (_Prop.VALUE,)

    def __init__(self, text: Text = "", checked: Union[bool, Signal[bool]] = False, *,
                 on_change: Optional[Callable[[bool], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options, text)
        self.checked = checked
        self.on_change = on_change
        self._finish(options)

    @property
    def checked(self) -> bool:
        return self._native.value != 0

    @checked.setter
    def checked(self, value: Union[bool, Signal[bool]]) -> None:
        self._set_value(value)

    on_change = Handler[Callable[[bool], object]](_WidgetEvent.CHANGE, lambda w: (w.checked,))
    """``on_change(checked)`` after every change."""


class _ModelWidget(Widget):
    """A widget that can show a Model."""

    _model: Optional[Model]
    _row_signal: Optional[Signal[float]]

    def _attach(self, native: _miyov.Widget) -> None:
        super()._attach(native)
        self._model = None
        self._row_signal = None

    @property
    def model(self) -> Optional[Model]:
        return self._model

    @model.setter
    def model(self, model: Optional[Model]) -> None:
        self._native.set_model(None if model is None else model._native)
        self._model = model

    @property
    def selected_row(self) -> Optional[int]:
        """With a model: the id of the selected row."""
        return self._native.model_row or None

    @selected_row.setter
    def selected_row(self, row: Union[int, None, Signal[float]]) -> None:
        if isinstance(row, Signal):
            self._native.bind_model_row(row._native)
            self._row_signal = row
            return
        if self._row_signal is not None:
            self._native.bind_model_row(None)
            self._row_signal = None
        self._native.model_row = row or 0

    on_select = Handler[Callable[[Optional[int]], object]](_WidgetEvent.SELECT, lambda w: (w.selected_row,))
    """With a model: ``on_select(row id or None)`` when another row is selected."""


class _IndexWidget(Widget):
    """A widget whose value is the index of a choice."""

    _TWO_WAY = (_Prop.VALUE,)

    @property
    def selected(self) -> Optional[int]:
        """Index of the selected entry, None if there is none."""
        value = int(self._native.value)
        return None if value < 0 else value

    @selected.setter
    def selected(self, index: Union[int, None, Signal[float]]) -> None:
        self._set_value(-1 if index is None else index)

    on_change = Handler[Callable[[Optional[int]], object]](_WidgetEvent.CHANGE, lambda w: (w.selected,))
    """``on_change(index or None)`` when the selection changes."""


class _ItemWidget(Widget):
    """A widget with a list of texts to choose from."""

    _items: List[str]

    def _attach(self, native: _miyov.Widget) -> None:
        super()._attach(native)
        self._items = []

    @property
    def items(self) -> List[str]:
        return list(self._items)

    @items.setter
    def items(self, items: Iterable[object]) -> None:
        self._native.clear_items()
        self._items = []
        for item in items:
            self.add_item(item)

    def add_item(self, item: object) -> None:
        self._native.add_item(str(item))
        self._items.append(str(item))


# ---- containers ----------------------------------------------------------------------------------------

class Column(Container):
    """Lays its children out from top to bottom."""

    _KIND = _Kind.COLUMN

    def __init__(self, **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        self._finish(options)


class Row(Container):
    """Lays its children out from left to right."""

    _KIND = _Kind.ROW

    def __init__(self, **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        self._finish(options)


class ScrollView(Container):
    """A column that scrolls when its children need more room."""

    _TWO_WAY = (_Prop.VALUE,)
    _KIND = _Kind.SCROLL_VIEW

    def __init__(self, *, on_scroll: Optional[Callable[[float], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        self.on_scroll = on_scroll
        self._finish(options)

    @property
    def offset(self) -> float:
        """How far it is scrolled down, in logical pixels."""
        return self._native.value

    @offset.setter
    def offset(self, value: Union[float, Signal[float]]) -> None:
        self._set_value(value)

    on_scroll = Handler[Callable[[float], object]](_WidgetEvent.CHANGE, lambda w: (w.offset,))
    """``on_scroll(offset)`` after scrolling."""


class Splitter(Container):
    """Two children with a divider the user can move."""

    _TWO_WAY = (_Prop.VALUE,)
    _KIND = _Kind.SPLITTER

    def __init__(self, *, vertical: bool = False, position: Union[float, Signal[float], None] = None,
                 on_change: Optional[Callable[[float], object]] = None, **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        self.vertical = vertical
        if position is not None:
            self.position = position
        self.on_change = on_change
        self._finish(options)

    @property
    def vertical(self) -> bool:
        """True: one child above the other. False: side by side."""
        return self._vertical

    @vertical.setter
    def vertical(self, vertical: bool) -> None:
        self._native.set_vertical(vertical)
        self._vertical = vertical

    def _attach(self, native: _miyov.Widget) -> None:
        super()._attach(native)
        self._vertical = False

    @property
    def position(self) -> float:
        """Size of the first child, in logical pixels."""
        return self._native.value

    @position.setter
    def position(self, value: Union[float, Signal[float]]) -> None:
        self._set_value(value)

    on_change = Handler[Callable[[float], object]](_WidgetEvent.CHANGE, lambda w: (w.position,))
    """``on_change(position)`` when the divider moves."""


class GroupBox(_TextContainer):
    """A frame with a caption around its children."""

    _KIND = _Kind.GROUP_BOX

    def __init__(self, text: Text = "", **options: "Unpack[WidgetOptions]") -> None:
        self._create(options, text)
        self._finish(options)


class Card(_TextContainer):
    """A raised surface with an optional title."""

    _KIND = _Kind.CARD

    def __init__(self, text: Text = "", **options: "Unpack[WidgetOptions]") -> None:
        self._create(options, text)
        self._finish(options)


class Toolbar(Container):
    """A row of buttons and other controls that is one Tab stop; the arrow
    keys move inside it."""

    _KIND = _Kind.TOOLBAR

    def __init__(self, **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        self._finish(options)


class StatusBar(_TextContainer):
    """The bar at the bottom: a message that screen readers announce, and
    children at its right end."""

    _KIND = _Kind.STATUS_BAR

    def __init__(self, text: Text = "", **options: "Unpack[WidgetOptions]") -> None:
        self._create(options, text)
        self._finish(options)


class Expander(_TextContainer):
    """A header that shows or hides its children. In an Accordion it is one
    of the sections."""

    _TWO_WAY = (_Prop.VALUE,)
    _KIND = _Kind.EXPANDER

    def __init__(self, text: Text = "", expanded: Union[bool, Signal[bool]] = False, *,
                 on_change: Optional[Callable[[bool], object]] = None, **options: "Unpack[WidgetOptions]") -> None:
        self._title = str(text)
        self._create(options, text)
        self.expanded = expanded
        self.on_change = on_change
        self._finish(options)

    @property
    def expanded(self) -> bool:
        return self._native.value != 0

    @expanded.setter
    def expanded(self, value: Union[bool, Signal[bool]]) -> None:
        self._set_value(value)

    on_change = Handler[Callable[[bool], object]](_WidgetEvent.CHANGE, lambda w: (w.expanded,))
    """``on_change(expanded)`` when it opens or closes."""


class Accordion(Container):
    """Expanders of which only one is open at a time (``multiple`` allows
    more)::

        with mv.Accordion():
            with mv.Expander("Network"):
                ...
    """

    _KIND = _Kind.ACCORDION

    def __init__(self, *, multiple: bool = False, **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        if multiple:
            self._native.set_multiple(True)
        self._finish(options)

    def _add(self, kind: int, child: Widget) -> _miyov.Widget:
        if not isinstance(child, Expander):
            raise TypeError(f"an Accordion holds Expander widgets, not {type(child).__name__}")
        return self._native.add_section(child._title)


class TabView(Container):
    """Pages under a strip of tabs::

        with mv.TabView():
            with mv.Tab("General"):
                ...
    """

    _TWO_WAY = (_Prop.VALUE,)
    _KIND = _Kind.TAB_VIEW

    def __init__(self, *, on_change: Optional[Callable[[int], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        self.on_change = on_change
        self._finish(options)

    def _add(self, kind: int, child: Widget) -> _miyov.Widget:
        if not isinstance(child, Tab):
            raise TypeError(f"a TabView holds Tab pages, not {type(child).__name__}")
        return self._native.add_page(child._title)

    @property
    def current(self) -> int:
        """Index of the page shown."""
        return int(self._native.value)

    @current.setter
    def current(self, index: Union[int, Signal[float]]) -> None:
        self._set_value(index)

    on_change = Handler[Callable[[int], object]](_WidgetEvent.CHANGE, lambda w: (w.current,))
    """``on_change(index)`` when another page is shown."""


class Tab(_TextContainer):
    """A page of a TabView: a column whose text is the tab's title."""

    def __init__(self, text: Text, **options: "Unpack[WidgetOptions]") -> None:
        self._title = str(text)
        self._create(options, text)
        self._finish(options)

    def _create(self, options: "WidgetOptions", text: Optional[Text] = None) -> None:
        from ._base import _current_parent
        parent = options.get("parent") or _current_parent.get()
        if not isinstance(parent, TabView):
            raise RuntimeError("Tab: create it inside `with mv.TabView():`")
        super()._create(options, text)


class Modal(_TextContainer):
    """A dialog over its window. It is hidden until ``open()``."""

    _KIND = _Kind.MODAL

    def __init__(self, text: Text = "", *, on_close: Optional[Callable[[], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options, text)
        self.on_close = on_close
        self._finish(options)

    def open(self) -> None:
        self._native.open()

    def close(self) -> None:
        self._native.close()

    @property
    def is_open(self) -> bool:
        return self._native.is_open

    on_close = Handler[Callable[[], object]](_WidgetEvent.CLOSE)
    """``on_close()`` however it closes."""


# ---- texts and buttons -----------------------------------------------------------------------------------

class Label(_TextWidget):
    """Text, wrapped where needed."""

    _KIND = _Kind.LABEL

    def __init__(self, text: Text = "", **options: "Unpack[WidgetOptions]") -> None:
        self._create(options, text)
        self._finish(options)


class Button(_TextWidget):
    """A push button."""

    _KIND = _Kind.BUTTON

    def __init__(self, text: Text = "", on_click: Optional[Callable[[], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options, text)
        self.on_click = on_click
        self._finish(options)

    on_click = Handler[Callable[[], object]](_WidgetEvent.ACTIVATE)
    """``on_click()`` when it is pressed, also with the keyboard."""


class Hyperlink(_TextWidget):
    """A text link. It opens ``url``, unless there is an ``on_click``."""

    _KIND = _Kind.HYPERLINK

    def __init__(self, text: Text, url: str = "", *, on_click: Optional[Callable[[], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options, text)
        self.url = url
        self.on_click = on_click
        self._finish(options)

    @property
    def url(self) -> str:
        return self._native.url

    @url.setter
    def url(self, url: str) -> None:
        self._native.url = url

    on_click = Handler[Callable[[], object]](_WidgetEvent.ACTIVATE)
    """``on_click()`` instead of opening the URL."""


class Separator(Widget):
    """A line: vertical in a Row or Toolbar, horizontal elsewhere."""

    _KIND = _Kind.SEPARATOR

    def __init__(self, **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        self._finish(options)


# ---- input -------------------------------------------------------------------------------------------------

class TextInput(_TextWidget):
    """One line of text to edit."""

    _TWO_WAY = (_Prop.TEXT,)
    _KIND = _Kind.TEXT_INPUT

    def __init__(self, text: Text = "", *, placeholder: str = "",
                 on_change: Optional[Callable[[str], object]] = None,
                 on_submit: Optional[Callable[[str], object]] = None, **options: "Unpack[WidgetOptions]") -> None:
        self._create(options, text)
        self.placeholder = placeholder
        self.on_change = on_change
        self.on_submit = on_submit
        self._finish(options)

    def _attach(self, native: _miyov.Widget) -> None:
        super()._attach(native)
        self._placeholder = ""

    @property
    def placeholder(self) -> str:
        """The hint shown while it is empty."""
        return self._placeholder

    @placeholder.setter
    def placeholder(self, text: str) -> None:
        if text != self._placeholder:
            self._native.set_placeholder(text)
            self._placeholder = text

    on_change = Handler[Callable[[str], object]](_WidgetEvent.CHANGE, lambda w: (w.text,))
    """``on_change(text)`` after every edit."""
    on_submit = Handler[Callable[[str], object]](_WidgetEvent.SUBMIT, lambda w: (w.text,))
    """``on_submit(text)`` on Enter."""


class TextArea(_TextWidget):
    """Several lines of text to edit."""

    _TWO_WAY = (_Prop.TEXT,)
    _KIND = _Kind.TEXT_AREA

    def __init__(self, text: Text = "", *, on_change: Optional[Callable[[str], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options, text)
        self.on_change = on_change
        self._finish(options)

    on_change = Handler[Callable[[str], object]](_WidgetEvent.CHANGE, lambda w: (w.text,))
    """``on_change(text)`` after every edit."""


class Checkbox(_CheckWidget):
    """A box to tick."""

    _KIND = _Kind.CHECKBOX


class Toggle(_CheckWidget):
    """A switch."""

    _KIND = _Kind.TOGGLE


class Slider(_NumberWidget):
    """A number chosen by dragging. ``step`` 0: any value in the range."""

    _TWO_WAY = (_Prop.VALUE,)
    _KIND = _Kind.SLIDER

    def __init__(self, value: Union[float, Signal[float]] = 0.0, *, minimum: float = 0.0, maximum: float = 100.0,
                 step: float = 0.0, on_change: Optional[Callable[[float], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        self.set_range(minimum, maximum, step)
        self.value = value
        self.on_change = on_change
        self._finish(options)

    on_change = Handler[Callable[[float], object]](_WidgetEvent.CHANGE, lambda w: (w.value,))
    """``on_change(value)`` after every change."""


class NumberInput(_NumberWidget):
    """A number to type or to step up and down. It shows as many decimals
    as ``step`` has."""

    _TWO_WAY = (_Prop.VALUE,)
    _KIND = _Kind.SPIN_BOX

    def __init__(self, value: Union[float, Signal[float]] = 0.0, *, minimum: float = 0.0, maximum: float = 100.0,
                 step: float = 1.0, on_change: Optional[Callable[[float], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        self.set_range(minimum, maximum, step)
        self.value = value
        self.on_change = on_change
        self._finish(options)

    on_change = Handler[Callable[[float], object]](_WidgetEvent.CHANGE, lambda w: (w.value,))
    """``on_change(value)`` after every change."""


class Dropdown(_ItemWidget, _IndexWidget, _ModelWidget):
    """A choice from a list that pops up."""

    _KIND = _Kind.DROPDOWN

    def __init__(self, items: Iterable[object] = (), selected: Union[int, None, Signal[float]] = None, *,
                 model: Optional[Model] = None, on_change: Optional[Callable[[Optional[int]], object]] = None,
                 on_select: Optional[Callable[[Optional[int]], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        if model is not None:
            self.model = model
        else:
            self.items = items
        if selected is not None:
            self.selected = selected
        self.on_change = on_change
        self.on_select = on_select
        self._finish(options)

    def open(self) -> None:
        self._native.open()

    def close(self) -> None:
        self._native.close()

    @property
    def is_open(self) -> bool:
        return self._native.is_open


class RadioGroup(_ItemWidget, _IndexWidget):
    """Radio buttons, one per item."""

    _KIND = _Kind.RADIO_GROUP

    def __init__(self, items: Iterable[object] = (), selected: Union[int, None, Signal[float]] = None, *,
                 on_change: Optional[Callable[[Optional[int]], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        self.items = items
        if selected is not None:
            self.selected = selected
        self.on_change = on_change
        self._finish(options)


class ComboBox(_ItemWidget, _TextWidget):
    """Text to edit, with suggestions while typing."""

    _TWO_WAY = (_Prop.TEXT,)
    _KIND = _Kind.COMBO_BOX

    def __init__(self, items: Iterable[object] = (), text: Text = "", *, placeholder: str = "",
                 completion: Completion = Completion.PREFIX, on_change: Optional[Callable[[str], object]] = None,
                 on_submit: Optional[Callable[[str], object]] = None, **options: "Unpack[WidgetOptions]") -> None:
        self._create(options, text)
        self.items = items
        if placeholder:
            self._native.set_placeholder(placeholder)
        if completion != Completion.PREFIX:
            self._native.set_completion(int(completion))
        self.on_change = on_change
        self.on_submit = on_submit
        self._finish(options)

    @property
    def matched(self) -> Optional[int]:
        """Index of the item that the text is, None if it is none of them."""
        value = int(self._native.value)
        return None if value < 0 else value

    @property
    def suggestion_count(self) -> int:
        return self._native.suggestion_count

    on_change = Handler[Callable[[str], object]](_WidgetEvent.CHANGE, lambda w: (w.text,))
    """``on_change(text)`` after every edit."""
    on_submit = Handler[Callable[[str], object]](_WidgetEvent.SUBMIT, lambda w: (w.text,))
    """``on_submit(text)`` on Enter."""


class _DateWidget(Widget):
    @property
    def date(self) -> datetime.date:
        return datetime.date(*self._native.date)

    @date.setter
    def date(self, date: datetime.date) -> None:
        self._native.date = (date.year, date.month, date.day)

    on_change = Handler[Callable[[datetime.date], object]](_WidgetEvent.CHANGE, lambda w: (w.date,))
    """``on_change(date)`` when another day is chosen."""


class DatePicker(_DateWidget):
    """A date field with a calendar that pops up. It starts with today."""

    _KIND = _Kind.DATE_PICKER

    def __init__(self, date: Optional[datetime.date] = None, *,
                 on_change: Optional[Callable[[datetime.date], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        if date is not None:
            self.date = date
        self.on_change = on_change
        self._finish(options)

    def open(self) -> None:
        self._native.open()

    def close(self) -> None:
        self._native.close()

    @property
    def is_open(self) -> bool:
        return self._native.is_open


class Calendar(_DateWidget):
    """A month to pick a day from, between ``minimum`` and ``maximum``."""

    _KIND = _Kind.CALENDAR

    def __init__(self, date: Optional[datetime.date] = None, *, minimum: Optional[datetime.date] = None,
                 maximum: Optional[datetime.date] = None,
                 on_change: Optional[Callable[[datetime.date], object]] = None,
                 on_activate: Optional[Callable[[datetime.date], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        if minimum is not None or maximum is not None:
            first, last = minimum or datetime.date.min, maximum or datetime.date.max
            self._native.set_range((first - _EPOCH).days, (last - _EPOCH).days, 0.0)
        if date is not None:
            self.date = date
        self.on_change = on_change
        self.on_activate = on_activate
        self._finish(options)

    on_activate = Handler[Callable[[datetime.date], object]](_WidgetEvent.ACTIVATE, lambda w: (w.date,))
    """``on_activate(date)`` on Enter or a double click."""


def _rgb(color: Color) -> Tuple[float, float, float]:
    if isinstance(color, str):
        digits = color[1:]
        if color[:1] == "#" and len(digits) in (6, 8):
            try:
                r, g, b = (int(digits[i:i + 2], 16) / 255 for i in (0, 2, 4))
                return r, g, b
            except ValueError:
                pass
        raise ValueError(f"color {color!r} is not '#rrggbb'")
    return color[0], color[1], color[2]


class ColorPicker(Widget):
    """A color field with a palette that pops up."""

    _KIND = _Kind.COLOR_PICKER

    def __init__(self, color: Color = "#000000", *, on_change: Optional[Callable[[str], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        self.color = color
        self.on_change = on_change
        self._finish(options)

    @property
    def color(self) -> str:
        """The color as "#rrggbb"."""
        return "#%02x%02x%02x" % tuple(round(part * 255) for part in self._native.color)

    @color.setter
    def color(self, color: Color) -> None:
        self._native.color = _rgb(color)

    def open(self) -> None:
        self._native.open()

    def close(self) -> None:
        self._native.close()

    @property
    def is_open(self) -> bool:
        return self._native.is_open

    on_change = Handler[Callable[[str], object]](_WidgetEvent.CHANGE, lambda w: (w.color,))
    """``on_change("#rrggbb")`` when another color is chosen."""


# ---- lists, tables and trees ----------------------------------------------------------------------------------

class ListView(_IndexWidget, _ModelWidget):
    """Rows of text, any number of them: only the rows on screen cost time.

    Give it ``items`` (a sequence of texts), a ``model``, or, for rows that
    are made when they are needed, ``count`` and ``text=function(index)``.
    The first two are the smoothest, because scrolling needs no Python then.
    """

    _KIND = _Kind.LIST_VIEW

    def __init__(self, items: Iterable[object] = (), *, model: Optional[Model] = None, count: int = 0,
                 text: Optional[Callable[[int], str]] = None, selected: Union[int, None, Signal[float]] = None,
                 on_change: Optional[Callable[[Optional[int]], object]] = None,
                 on_activate: Optional[Callable[[int], object]] = None,
                 on_select: Optional[Callable[[Optional[int]], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        if model is not None:
            self.model = model
        elif text is not None:
            self.set_source(count, text)
        else:
            self.set_items(items)
        if selected is not None:
            self.selected = selected
        self.on_change = on_change
        self.on_activate = on_activate
        self.on_select = on_select
        self._finish(options)

    def set_items(self, items: Iterable[object]) -> None:
        """Show these texts instead."""
        self._native.set_list_items([str(item) for item in items])

    def set_source(self, count: int, text: Callable[[int], str]) -> None:
        """Show ``count`` rows; ``text(index)`` is asked for those on screen."""
        self._native.set_list_source(count, text)

    def scroll_to(self, index: int) -> None:
        self._native.list_scroll_to(index)

    on_activate = Handler[Callable[[int], object]](_WidgetEvent.ACTIVATE, lambda w: (w.selected,))
    """``on_activate(index)`` on Enter or a double click."""


@dataclass(frozen=True)
class TableColumn:
    """A column of a Table; ``width`` None shares the room that is left."""

    title: str
    width: Optional[float] = None


class Table(_IndexWidget, _ModelWidget):
    """Rows with several columns; only the rows on screen cost time.

    Give it ``rows`` (a sequence of rows), a ``model`` (whose columns it
    takes when ``columns`` is empty), or ``count`` and
    ``text=function(row, column)``.
    """

    _KIND = _Kind.TABLE

    def __init__(self, columns: Iterable[Union[str, TableColumn]] = (), rows: Iterable[Sequence[object]] = (), *,
                 model: Optional[Model] = None, count: int = 0, text: Optional[Callable[[int, int], str]] = None,
                 selected: Union[int, None, Signal[float]] = None,
                 on_change: Optional[Callable[[Optional[int]], object]] = None,
                 on_activate: Optional[Callable[[int], object]] = None,
                 on_select: Optional[Callable[[Optional[int]], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        for column in columns:
            self.add_column(column)
        if model is not None:
            self.model = model
        elif text is not None:
            self.set_source(count, text)
        else:
            self.set_rows(rows)
        if selected is not None:
            self.selected = selected
        self.on_change = on_change
        self.on_activate = on_activate
        self.on_select = on_select
        self._finish(options)

    def add_column(self, column: Union[str, TableColumn]) -> None:
        if isinstance(column, str):
            column = TableColumn(column)
        self._native.add_column(column.title, column.width or 0.0)

    @property
    def column_count(self) -> int:
        return self._native.column_count

    @property
    def current_column(self) -> int:
        """Column of the cell that the arrow keys are on."""
        return self._native.current_column

    def set_rows(self, rows: Iterable[Sequence[object]]) -> None:
        """Show these rows instead."""
        self._native.set_table_rows([[str(cell) for cell in row] for row in rows])

    def set_source(self, count: int, text: Callable[[int, int], str]) -> None:
        """Show ``count`` rows; ``text(row, column)`` is asked for those on
        screen."""
        self._native.set_table_source(count, text)

    def scroll_to(self, row: int) -> None:
        self._native.table_scroll_to(row)

    on_activate = Handler[Callable[[int], object]](_WidgetEvent.ACTIVATE, lambda w: (w.selected,))
    """``on_activate(row)`` on Enter or a double click."""


class TreeView(_ModelWidget):
    """Texts in a tree. ``add()`` returns a node's id::

        tree = mv.TreeView()
        documents = tree.add("Documents")
        tree.add("notes.txt", parent=documents)
    """

    _TWO_WAY = (_Prop.VALUE,)
    _KIND = _Kind.TREE_VIEW

    def __init__(self, *, model: Optional[Model] = None,
                 on_change: Optional[Callable[[Optional[int]], object]] = None,
                 on_activate: Optional[Callable[[int], object]] = None,
                 on_select: Optional[Callable[[Optional[int]], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        if model is not None:
            self.model = model
        self.on_change = on_change
        self.on_activate = on_activate
        self.on_select = on_select
        self._finish(options)

    def add(self, text: object, *, parent: int = 0, expanded: bool = False) -> int:
        """Add a node at the end of ``parent`` (0: the top level); returns
        its id."""
        node = self._native.add_node(parent, str(text))
        if expanded:
            self._native.set_expanded(node, True)
        return node

    def remove(self, node: int) -> None:
        """Remove a node and everything under it."""
        self._native.remove_node(node)

    def clear(self) -> None:
        self._native.clear_nodes()

    def __len__(self) -> int:
        return self._native.node_count

    def __bool__(self) -> bool:
        return True

    def text(self, node: int) -> str:
        return self._native.node_text(node)

    def set_text(self, node: int, text: object) -> None:
        self._native.set_node_text(node, str(text))

    def is_expanded(self, node: int) -> bool:
        return self._native.is_expanded(node)

    def expand(self, node: int, expanded: bool = True) -> None:
        self._native.set_expanded(node, expanded)

    def scroll_to(self, node: int) -> None:
        """Open the nodes above it and scroll it into view."""
        self._native.scroll_to_node(node)

    @property
    def selected(self) -> Optional[int]:
        """Id of the selected node, None if there is none."""
        return int(self._native.value) or None

    @selected.setter
    def selected(self, node: Union[int, None, Signal[float]]) -> None:
        self._set_value(0 if node is None else node)

    on_change = Handler[Callable[[Optional[int]], object]](_WidgetEvent.CHANGE, lambda w: (w.selected,))
    """``on_change(node id or None)`` when the selection changes."""
    on_activate = Handler[Callable[[int], object]](_WidgetEvent.ACTIVATE, lambda w: (w.selected,))
    """``on_activate(node id)`` on Enter or a double click."""


# ---- menus ------------------------------------------------------------------------------------------------------

class MenuBar(Container):
    """The menus of a window::

        with mv.MenuBar():
            with mv.Menu("&File"):
                mv.MenuItem("&Open", open_file, shortcut="Ctrl+O")
                mv.MenuSeparator()
                mv.MenuItem("&Quit", app.quit, shortcut="Ctrl+Q")

    The letter after ``&`` picks a menu with Alt, and an item while its menu
    is open.
    """

    _KIND = _Kind.MENU_BAR

    def __init__(self, **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        self._finish(options)

    def _add(self, kind: int, child: Widget) -> _miyov.Widget:
        if not isinstance(child, Menu):
            raise TypeError(f"a MenuBar holds Menu widgets, not {type(child).__name__}")
        return self._native.add_menu(child._title)


class Menu(Container):
    """A menu of MenuItems: in a MenuBar, or anywhere else as a menu that
    opens with ``open()`` or as another widget's ``context_menu``."""

    _KIND = _Kind.MENU
    _entries: "Dict[int, MenuItem]"

    def __init__(self, text: Text = "", *, on_close: Optional[Callable[[], object]] = None,
                 **options: "Unpack[WidgetOptions]") -> None:
        self._title = str(text)
        self._create(options, text if isinstance(text, (Signal, Tr)) else None)
        self.on_close = on_close
        self._finish(options)

    def _attach(self, native: _miyov.Widget) -> None:
        super()._attach(native)
        self._entries = {}

    def _add(self, kind: int, child: Widget) -> _miyov.Widget:
        raise TypeError(f"a Menu holds MenuItem and MenuSeparator, not {type(child).__name__}")

    def _add_item(self, item: "MenuItem", text: str, key: int, mods: int, flags: int) -> int:
        index = self._native.add_menu_item(text, key, mods, flags)
        if not self._entries:
            entries, native = self._entries, self._native

            def chosen() -> None:
                entry = entries.get(int(native.value))
                if entry is not None:
                    entry._chosen()

            native.connect(int(_WidgetEvent.ACTIVATE), chosen)
        self._entries[index] = item
        return index

    @property
    def items(self) -> "List[MenuItem]":
        return list(self._entries.values())

    def open(self, x: Optional[float] = None, y: Optional[float] = None) -> None:
        """Open it at a place in the window, or at the focused widget."""
        self._native.open(None if x is None or y is None else (x, y))

    def close(self) -> None:
        self._native.close()

    @property
    def is_open(self) -> bool:
        return self._native.is_open

    on_close = Handler[Callable[[], object]](_WidgetEvent.CLOSE)
    """``on_close()`` however it closes."""


def _surrounding_menu(what: str) -> Menu:
    from ._base import _current_parent
    menu = _current_parent.get()
    if not isinstance(menu, Menu):
        raise RuntimeError(f"{what}: create it inside `with mv.Menu(...):` or pass menu=")
    return menu


class MenuItem:
    """An entry of a Menu. ``shortcut`` such as "Ctrl+S" works in the whole
    window. A ``checkable`` item turns on and off; ``on_change(checked)``
    tells."""

    def __init__(self, text: Union[str, Tr], on_click: Optional[Callable[[], object]] = None, *,
                 shortcut: Optional[str] = None, checkable: bool = False, checked: bool = False,
                 on_change: Optional[Callable[[bool], object]] = None, enabled: bool = True,
                 menu: Optional[Menu] = None) -> None:
        self._menu = menu if menu is not None else _surrounding_menu("MenuItem")
        self.text = str(text)
        self.on_click = on_click
        self.on_change = on_change
        self.checkable = checkable or checked or on_change is not None
        key, mods = (0, 0) if shortcut is None else parse_shortcut(shortcut)
        flags = _MenuFlag(0)
        if not enabled:
            flags |= _MenuFlag.DISABLED
        if self.checkable:
            flags |= _MenuFlag.CHECKABLE
        if checked:
            flags |= _MenuFlag.CHECKED
        self._enabled = enabled
        self._index = self._menu._add_item(self, self.text, int(key), int(mods), int(flags))

    def __repr__(self) -> str:
        return f"<MenuItem {self.text!r}>"

    def _chosen(self) -> None:
        if self.on_change is not None:
            _aio.call(self.on_change, self.checked)
        if self.on_click is not None:
            _aio.call(self.on_click)

    @property
    def enabled(self) -> bool:
        return self._enabled

    @enabled.setter
    def enabled(self, enabled: bool) -> None:
        self._menu._native.set_item_enabled(self._index, enabled)
        self._enabled = enabled

    @property
    def checked(self) -> bool:
        return self._menu._native.is_item_checked(self._index)

    @checked.setter
    def checked(self, checked: bool) -> None:
        self._menu._native.set_item_checked(self._index, checked)


class MenuSeparator:
    """A line between the items of a Menu."""

    def __init__(self, *, menu: Optional[Menu] = None) -> None:
        (menu if menu is not None else _surrounding_menu("MenuSeparator"))._native.add_separator()


class ContextMenu(_ItemWidget):
    """A plain list of choices that pops up; ``on_choose(index)`` tells which
    one. Menu has shortcuts, check marks and separators as well."""

    _KIND = _Kind.CONTEXT_MENU

    def __init__(self, items: Iterable[object] = (), *, on_choose: Optional[Callable[[int], object]] = None,
                 on_close: Optional[Callable[[], object]] = None, **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        self.items = items
        self.on_choose = on_choose
        self.on_close = on_close
        self._finish(options)

    def open(self, x: Optional[float] = None, y: Optional[float] = None) -> None:
        """Open it at a place in the window, or at the focused widget."""
        self._native.open(None if x is None or y is None else (x, y))

    def close(self) -> None:
        self._native.close()

    @property
    def is_open(self) -> bool:
        return self._native.is_open

    on_choose = Handler[Callable[[int], object]](_WidgetEvent.ACTIVATE, lambda w: (int(w._native.value),))
    """``on_choose(index)`` when an item is chosen."""
    on_close = Handler[Callable[[], object]](_WidgetEvent.CLOSE)
    """``on_close()`` however it closes."""


# ---- pictures and progress --------------------------------------------------------------------------------------------

class Image(_TextWidget):
    """A picture from RGBA pixels, 8 bits each. ``text`` describes it to
    screen readers."""

    _KIND = _Kind.IMAGE

    def __init__(self, pixels: Optional[bytes] = None, width: int = 0, height: int = 0, *, text: Text = "",
                 fit: ImageFit = ImageFit.CONTAIN, **options: "Unpack[WidgetOptions]") -> None:
        self._create(options, text)
        if fit != ImageFit.CONTAIN:
            self._native.set_fit(int(fit))
        if pixels is not None:
            self.set_pixels(pixels, width, height)
        self._finish(options)

    def set_pixels(self, pixels: bytes, width: int, height: int, *, stride: int = 0,
                   premultiplied: bool = False) -> None:
        """Show another picture. ``stride`` is the bytes per row (0: no
        padding)."""
        self._native.set_pixels(pixels, width, height, stride, premultiplied)

    def set_fit(self, fit: ImageFit) -> None:
        self._native.set_fit(int(fit))


class ProgressBar(_NumberWidget, _TextWidget):
    """How far something is. ``text`` names it for screen readers."""

    _KIND = _Kind.PROGRESS_BAR

    def __init__(self, value: Union[float, Signal[float]] = 0.0, *, minimum: float = 0.0, maximum: float = 100.0,
                 text: Text = "", **options: "Unpack[WidgetOptions]") -> None:
        self._create(options, text)
        self.set_range(minimum, maximum)
        self.value = value
        self._finish(options)


class Spinner(_TextWidget):
    """Turns while something is going on. ``text`` names it for screen
    readers."""

    _KIND = _Kind.SPINNER

    def __init__(self, running: Union[bool, Signal[bool]] = True, *, text: Text = "",
                 **options: "Unpack[WidgetOptions]") -> None:
        self._create(options, text)
        self.running = running
        self._finish(options)

    @property
    def running(self) -> bool:
        return self._native.value != 0

    @running.setter
    def running(self, value: Union[bool, Signal[bool]]) -> None:
        self._set_value(value)


class Toast(Widget):
    """A message that appears for a moment at the bottom of the window::

        saved = mv.Toast()
        saved.show("Saved")
    """

    _KIND = _Kind.TOAST

    def __init__(self, *, action: Optional[str] = None, on_action: Optional[Callable[[], object]] = None,
                 on_close: Optional[Callable[[], object]] = None, **options: "Unpack[WidgetOptions]") -> None:
        self._create(options)
        if action is not None:
            self._native.set_action(action)
        self.on_action = on_action
        self.on_close = on_close
        self._finish(options)

    def show(self, text: object, *, duration_ms: int = 4000, urgent: bool = False) -> None:
        """Show a message; ``duration_ms`` 0 keeps it until it is closed."""
        self._native.show_toast(str(text), duration_ms, urgent)

    def close(self) -> None:
        self._native.close()

    @property
    def is_open(self) -> bool:
        return self._native.is_open

    on_action = Handler[Callable[[], object]](_WidgetEvent.ACTIVATE)
    """``on_action()`` when its button is pressed."""
    on_close = Handler[Callable[[], object]](_WidgetEvent.CLOSE)
    """``on_close()`` however it closes."""
