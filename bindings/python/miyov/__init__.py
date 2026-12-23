# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""MiyovUI, Framework mode (Layer 2): widgets, signals and an app loop::

    import miyov as mv

    app = mv.App("Counter")
    count = mv.Signal(0)

    def add() -> None:
        count.value += 1

    with mv.Window("Counter", 320, 200):
        with mv.Column(style=mv.Style(padding=16, gap=8)):
            mv.Label(count.map(lambda n: f"Clicked {n:.0f} times"))
            mv.Button("Add one", add)

    app.run()

A widget belongs to the ``with`` block it is made in. Callbacks run on the
thread that runs the App, one at a time; other threads reach widgets with
``App.post()``. Layout, drawing and waiting for events run with Python's GIL
released.

For a loop of your own (Library mode), ``import miyov.core``. To see changes
to your code while the app runs, ``import miyov.reload``.
"""

from . import core
from ._app import Animation, App, FrameStats, PageCanvas, PageInfo, Timer, Window, current_app, ease
from ._base import (Container, DragData, DropEvent, Model, Signal, StyleLike, Subscription, Text, Tr, Widget,
                    computed, tr)
from ._enums import (Action, Animate, Animations, Chrome, Completion, DateStyle, DragAction, DragFormat, Easing,
                     EventType, FileDialog, Follow, FontWeight, ImageFit, Key, MessageButton, MessageButtons,
                     MessageIcon, Mod, ModelChange, MouseButton, NameWidth, Plural, Result, Role, State, Transition)
from ._locale import (first_weekday, format_currency, format_date, format_number, format_percent, format_time,
                      locale_is_rtl, month_name, parse_number, plural_category, resolve_locale, system_locale,
                      weekday_name)
from ._miyov import api_version, api_version_string
from ._style import Align, Color, LayoutStyle, Length, Style
from ._widgets import (Accordion, Button, Calendar, Card, Checkbox, ColorPicker, Column, ComboBox, ContextMenu,
                       DatePicker, Dropdown, Expander, GroupBox, Hyperlink, Image, Label, ListView, Menu, MenuBar,
                       MenuItem, MenuSeparator, Modal, NumberInput, ProgressBar, RadioGroup, Row, ScrollView,
                       Separator, Slider, Spinner, Splitter, StatusBar, Tab, Table, TableColumn, TabView, TextArea,
                       TextInput, Toast, Toggle, Toolbar, TreeView)
from .core import DialogResult

__version__ = api_version_string()

__all__ = [
    "Accordion", "Action", "Align", "Animate", "Animation", "Animations", "App", "Button", "Calendar", "Card",
    "Checkbox", "Chrome", "Color", "ColorPicker", "Column", "ComboBox", "Completion", "Container", "ContextMenu",
    "DatePicker", "DateStyle", "DialogResult", "DragAction", "DragData", "DragFormat", "DropEvent", "Dropdown",
    "Easing", "EventType", "Expander", "FileDialog", "Follow", "FontWeight", "FrameStats", "GroupBox", "Hyperlink",
    "Image", "ImageFit", "Key", "Label", "LayoutStyle", "Length", "ListView", "Menu", "MenuBar", "MenuItem",
    "MenuSeparator", "MessageButton", "MessageButtons", "MessageIcon", "Mod", "Modal", "Model", "ModelChange",
    "MouseButton", "NameWidth", "NumberInput", "PageCanvas", "PageInfo", "Plural", "ProgressBar", "RadioGroup",
    "Result", "Role", "Row", "ScrollView", "Separator", "Signal", "Slider", "Spinner", "Splitter", "State",
    "StatusBar", "Style", "StyleLike", "Subscription", "Tab", "TabView", "Table", "TableColumn", "Text", "TextArea",
    "TextInput", "Timer", "Toast", "Toggle", "Toolbar", "Tr", "Transition", "TreeView", "Widget", "Window",
    "api_version", "api_version_string", "computed", "core", "current_app", "ease", "first_weekday", "format_currency",
    "format_date", "format_number", "format_percent", "format_time", "locale_is_rtl", "month_name", "parse_number",
    "plural_category", "resolve_locale", "system_locale", "tr", "weekday_name",
]
