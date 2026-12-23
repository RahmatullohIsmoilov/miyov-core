# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""MiyovUI, Framework mode (Layer 2).

A retained widget tree, keyboard and screen-reader support, and the
``App.run()`` loop, on the public C11 API::

    import miyov

    app = miyov.App("Notes")
    win = miyov.Window(app, "Notes", 640, 480)
    bar = win.root.add(miyov.Kind.MENU_BAR)
    file_menu = bar.add_menu("&File")
    file_menu.add_menu_item("&Quit", miyov.Key.Q, miyov.Mod.CTRL)
    file_menu.on_activate(lambda menu: app.quit())
    win.root.add(miyov.Kind.TEXT_AREA)
    app.run()

Layout, painting and waiting for events run with the GIL released;
callbacks run on the UI thread with the GIL held. For Library mode (a
caller-owned loop), ``import miyov.core``.
"""

from ._miyov import (  # noqa: F401
    Action,
    Animate,
    Animations,
    App,
    Chrome,
    Completion,
    DateStyle,
    Easing,
    Follow,
    ImageFit,
    Key,
    Kind,
    MenuItem,
    Mod,
    Model,
    ModelChange,
    NameWidth,
    PageCanvas,
    Plural,
    Prop,
    Role,
    Signal,
    State,
    Style,
    Transition,
    Widget,
    WidgetEvent,
    Window,
    api_version,
    api_version_string,
    date_from_days,
    days_from_date,
    easing,
    first_weekday,
    format_currency,
    format_date,
    format_number,
    format_percent,
    format_time,
    locale_is_rtl,
    locale_resolve,
    locale_system,
    month_name,
    parse_number,
    plural_category,
    weekday_name,
)
from . import core  # noqa: F401
from . import reload  # noqa: F401

__version__ = api_version_string()
__all__ = [
    "Action",
    "Animate",
    "Animations",
    "App",
    "Chrome",
    "Completion",
    "DateStyle",
    "Easing",
    "Follow",
    "ImageFit",
    "Key",
    "Kind",
    "MenuItem",
    "Mod",
    "Model",
    "ModelChange",
    "NameWidth",
    "PageCanvas",
    "Plural",
    "Prop",
    "Role",
    "Signal",
    "State",
    "Style",
    "Transition",
    "Widget",
    "WidgetEvent",
    "Window",
    "api_version",
    "api_version_string",
    "date_from_days",
    "days_from_date",
    "easing",
    "first_weekday",
    "format_currency",
    "format_date",
    "format_number",
    "format_percent",
    "format_time",
    "locale_is_rtl",
    "locale_resolve",
    "locale_system",
    "month_name",
    "parse_number",
    "plural_category",
    "weekday_name",
    "core",
    "reload",
]
