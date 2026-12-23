# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""Styles as dataclasses: LayoutStyle (sizes and placement, both modes) and
Style (LayoutStyle plus colors and fonts, Framework mode)."""

from __future__ import annotations

import dataclasses
from dataclasses import dataclass
from typing import Dict, List, Literal, Mapping, Optional, Sequence, Tuple, TypeVar, Union

__all__ = ["Align", "Color", "LayoutStyle", "Length", "Style", "Track"]

# "#rrggbb", "#rrggbbaa", or (r, g, b[, a]) with parts from 0 to 1.
Color = Union[str, Tuple[float, float, float], Tuple[float, float, float, float]]
# Logical pixels, a percentage such as "50%", or "auto".
Length = Union[float, str]
# A grid track: pixels, "50%", "1fr", "auto", "min-content", "max-content",
# or a (minimum, maximum) pair of those.
Track = Union[float, str, Tuple[Union[float, str], Union[float, str]]]
Align = Literal["auto", "start", "center", "end", "stretch", "space-between", "space-around", "space-evenly"]
# One number for all sides, (vertical, horizontal), or (left, top, right, bottom).
Edges = Union[float, Tuple[float, float], Tuple[float, float, float, float]]
MarginEdge = Union[float, Literal["auto"]]
Margin = Union[MarginEdge, Tuple[MarginEdge, MarginEdge], Tuple[MarginEdge, MarginEdge, MarginEdge, MarginEdge]]

_ALIGN = {"auto": 0, "start": 1, "center": 2, "end": 3, "stretch": 4,
          "space-between": 5, "space-around": 6, "space-evenly": 7}
_DIRECTION = {"row": 0, "column": 1, "row-reverse": 2, "column-reverse": 3}
_TRACK_WORDS = {"auto": 0, "min-content": 4, "max-content": 5}

_S = TypeVar("_S", bound="LayoutStyle")


def _choice(name: str, value: str, table: Mapping[str, int]) -> int:
    try:
        return table[value]
    except (KeyError, TypeError):
        raise ValueError(f"{name}: {value!r} is not one of {', '.join(map(repr, table))}") from None


def _length(name: str, value: Length) -> Tuple[float, int]:
    if isinstance(value, str):
        if value == "auto":
            return 0.0, 0
        if value.endswith("%"):
            try:
                return float(value[:-1]), 2
            except ValueError:
                pass
        raise ValueError(f"{name}: {value!r} is not a number, a percentage such as '50%', or 'auto'")
    return float(value), 1


def _track_size(value: Union[float, str]) -> Tuple[float, int]:
    if isinstance(value, str):
        if value in _TRACK_WORDS:
            return 0.0, _TRACK_WORDS[value]
        try:
            if value.endswith("fr"):
                return float(value[:-2]), 3
            if value.endswith("%"):
                return float(value[:-1]), 2
        except ValueError:
            pass
        raise ValueError(f"grid track: {value!r} is not a number, '50%', '1fr', 'auto', 'min-content' "
                         "or 'max-content'")
    return float(value), 1


def track(value: Track) -> Tuple[Tuple[float, int], Tuple[float, int]]:
    """A grid track as ((minimum, unit), (maximum, unit))."""
    if isinstance(value, tuple):
        return _track_size(value[0]), _track_size(value[1])
    size = _track_size(value)
    # "1fr" may not go below its content, as in CSS.
    return ((0.0, 0), size) if size[1] == 3 else (size, size)


def _four(name: str, value: object) -> List[object]:
    if isinstance(value, tuple):
        if len(value) == 2:
            return [value[1], value[0], value[1], value[0]]
        if len(value) == 4:
            return list(value)
        raise ValueError(f"{name}: give one number, (vertical, horizontal) or (left, top, right, bottom)")
    return [value] * 4


def _edges(name: str, value: Edges) -> Tuple[float, float, float, float]:
    left, top, right, bottom = (float(v) for v in _four(name, value))  # type: ignore[arg-type]
    return left, top, right, bottom


@dataclass(frozen=True)
class LayoutStyle:
    """Size and placement of a widget or LayoutNode (flexbox, as in CSS).

    Every field is optional: None keeps the widget's own setting. Combine
    styles with ``a | b``; what ``b`` sets wins.
    """

    # Size
    width: Optional[Length] = None
    height: Optional[Length] = None
    min_width: Optional[Length] = None
    min_height: Optional[Length] = None
    max_width: Optional[Length] = None
    max_height: Optional[Length] = None
    aspect_ratio: Optional[float] = None
    # Share of the free space along the parent's direction
    grow: Optional[float] = None
    shrink: Optional[float] = None
    basis: Optional[Length] = None
    # Space
    gap: Optional[Union[float, Tuple[float, float]]] = None  # or (between rows, between columns)
    padding: Optional[Edges] = None
    margin: Optional[Margin] = None
    border: Optional[Edges] = None  # room for a border: works like padding
    # Children
    direction: Optional[Literal["row", "column", "row-reverse", "column-reverse"]] = None
    wrap: Optional[Union[bool, Literal["reverse"]]] = None
    justify: Optional[Align] = None  # along the direction
    align: Optional[Align] = None  # across it
    align_content: Optional[Align] = None  # wrapped lines
    justify_items: Optional[Align] = None  # grid cells
    # This widget in its parent
    align_self: Optional[Align] = None
    justify_self: Optional[Align] = None
    absolute: Optional[bool] = None  # out of the flow, placed by left, top, right, bottom
    left: Optional[Length] = None
    top: Optional[Length] = None
    right: Optional[Length] = None
    bottom: Optional[Length] = None

    def __or__(self: _S, other: "LayoutStyle") -> _S:
        if not isinstance(other, LayoutStyle):
            return NotImplemented
        cls = type(other) if isinstance(other, type(self)) else type(self)
        merged = {f.name: getattr(self, f.name) for f in dataclasses.fields(self)}
        merged.update((f.name, getattr(other, f.name)) for f in dataclasses.fields(other)
                      if getattr(other, f.name) is not None)
        return cls(**merged)

    def _layout_fields(self) -> Dict[str, object]:
        """The mv_layout_style fields this style sets."""
        out: Dict[str, object] = {}
        for name in ("width", "height", "min_width", "min_height", "max_width", "max_height"):
            value = getattr(self, name)
            if value is not None:
                out[name] = _length(name, value)
        for name in ("left", "top", "right", "bottom"):
            value = getattr(self, name)
            if value is not None:
                out["inset_" + name] = _length(name, value)
        if self.basis is not None:
            out["flex_basis"] = _length("basis", self.basis)
        if self.aspect_ratio is not None:
            out["aspect_ratio"] = float(self.aspect_ratio)
        if self.grow is not None:
            out["flex_grow"] = float(self.grow)
        if self.shrink is not None:
            out["flex_shrink"] = float(self.shrink)
        if self.gap is not None:
            rows, columns = self.gap if isinstance(self.gap, tuple) else (self.gap, self.gap)
            out["row_gap"], out["column_gap"] = float(rows), float(columns)
        if self.padding is not None:
            out["padding"] = _edges("padding", self.padding)
        if self.border is not None:
            out["border"] = _edges("border", self.border)
        if self.margin is not None:
            sides = _four("margin", self.margin)
            if any(isinstance(v, str) and v != "auto" for v in sides):
                raise ValueError(f"margin: {self.margin!r} is not a number or 'auto'")
            out["margin"] = tuple(0.0 if v == "auto" else float(v) for v in sides)  # type: ignore[arg-type]
            out["margin_auto"] = sum(1 << i for i, v in enumerate(sides) if v == "auto")
        if self.direction is not None:
            out["direction"] = _choice("direction", self.direction, _DIRECTION)
        if self.wrap is not None:
            out["wrap"] = 2 if self.wrap == "reverse" else int(self.wrap)
        for name, field in (("justify", "justify_content"), ("align", "align_items"),
                            ("align_content", "align_content"), ("justify_items", "justify_items"),
                            ("align_self", "align_self"), ("justify_self", "justify_self")):
            value = getattr(self, name)
            if value is not None:
                out[field] = _choice(name, value, _ALIGN)
        if self.absolute is not None:
            out["position"] = int(self.absolute)
        return out


@dataclass(frozen=True)
class Style(LayoutStyle):
    """How a widget is laid out and drawn::

        mv.Button("Delete", style=mv.Style(width=120, accent="#c42b1c", corner_radius=8))

    Colors and fonts replace the theme's for the widget and everything in
    it. ``tokens`` sets any other token of the theme by name, such as
    ``{"control.background": "#202020"}``; ``base`` names a style made with
    ``App.define_style`` to start from.
    """

    text_color: Optional[Color] = None
    accent: Optional[Color] = None
    background: Optional[Color] = None  # of cards, menus and other raised surfaces
    corner_radius: Optional[float] = None
    font_family: Optional[str] = None
    font_size: Optional[float] = None
    font_weight: Optional[int] = None
    tokens: Optional[Mapping[str, Union[Color, float]]] = None
    base: Optional[str] = None

    def _theme_key(self) -> Optional[Tuple[object, ...]]:
        """Hashable description of the theme part, None if there is none."""
        tokens: Dict[str, object] = dict(self.tokens or {})
        for token, value in (("text", self.text_color), ("accent", self.accent), ("surface", self.background),
                             ("control.radius", self.corner_radius)):
            if value is not None:
                tokens[token] = value
        font = (self.font_family, self.font_size, self.font_weight)
        if not tokens and font == (None, None, None) and self.base is None:
            return None
        frozen = tuple(sorted((k, tuple(v) if isinstance(v, list) else v) for k, v in tokens.items()))
        return (self.base, font, frozen)


def merge(style: Union[LayoutStyle, Sequence[LayoutStyle], None]) -> LayoutStyle:
    """One style from a style, a list of styles (later ones win) or None."""
    if style is None:
        return Style()
    if isinstance(style, LayoutStyle):
        return style
    out: LayoutStyle = Style()
    for s in style:
        out = out | s
    return out
