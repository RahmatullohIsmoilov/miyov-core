# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""Numbers, dates and names as people write them. ``locale`` is a tag such
as "de-CH"; without one, the App's locale counts."""

from __future__ import annotations

import datetime
from typing import Optional

from . import _base, _miyov
from ._enums import DateStyle, NameWidth, Plural

__all__ = [
    "first_weekday", "format_currency", "format_date", "format_number", "format_percent", "format_time",
    "locale_is_rtl", "month_name", "parse_number", "plural_category", "resolve_locale", "system_locale",
    "weekday_name",
]

_EPOCH = datetime.date(1970, 1, 1)


def _tag(locale: Optional[str]) -> str:
    if locale is not None:
        return locale
    app = _base._current_app
    return app.locale if app is not None and app.alive else system_locale()


def system_locale() -> str:
    """The user's locale."""
    return _miyov.locale_system()


def resolve_locale(locale: str) -> str:
    """The built-in locale that is used for a tag."""
    return _miyov.locale_resolve(locale)


def locale_is_rtl(locale: Optional[str] = None) -> bool:
    """Whether it is written from right to left."""
    return _miyov.locale_is_rtl(_tag(locale))


def format_number(value: float, *, decimals: Optional[int] = None, grouping: bool = True,
                  locale: Optional[str] = None) -> str:
    """``decimals`` None: as many as the number needs."""
    return _miyov.format_number(_tag(locale), value, -1 if decimals is None else decimals, grouping)


def format_percent(fraction: float, *, decimals: int = 0, locale: Optional[str] = None) -> str:
    """0.25 as "25%"."""
    return _miyov.format_percent(_tag(locale), fraction, decimals)


def format_currency(amount: float, currency: str, *, decimals: Optional[int] = None,
                    locale: Optional[str] = None) -> str:
    """``currency`` is an ISO code such as "EUR"."""
    return _miyov.format_currency(_tag(locale), amount, currency, -1 if decimals is None else decimals)


def parse_number(text: str, *, locale: Optional[str] = None) -> Optional[float]:
    """A number typed the locale's way, None if it is not one."""
    return _miyov.parse_number(_tag(locale), text)


def format_date(date: datetime.date, style: DateStyle = DateStyle.MEDIUM, *, locale: Optional[str] = None) -> str:
    return _miyov.format_date(_tag(locale), (datetime.date(date.year, date.month, date.day) - _EPOCH).days,
                              int(style))


def format_time(time: datetime.time, *, seconds: bool = False, locale: Optional[str] = None) -> str:
    return _miyov.format_time(_tag(locale), time.hour * 3600 + time.minute * 60 + time.second, seconds)


def month_name(month: int, width: NameWidth = NameWidth.WIDE, *, locale: Optional[str] = None) -> str:
    """``month`` from 1 to 12."""
    return _miyov.month_name(_tag(locale), month, int(width))


def weekday_name(weekday: int, width: NameWidth = NameWidth.WIDE, *, locale: Optional[str] = None) -> str:
    """``weekday`` as in ``date.weekday()``: 0 is Monday."""
    return _miyov.weekday_name(_tag(locale), weekday, int(width))


def first_weekday(*, locale: Optional[str] = None) -> int:
    """The day a week starts with: 0 is Monday, 6 is Sunday."""
    return _miyov.first_weekday(_tag(locale))


def plural_category(number: float, *, locale: Optional[str] = None) -> Plural:
    """The plural form a language uses for a number."""
    return Plural(_miyov.plural_category(_tag(locale), number))
