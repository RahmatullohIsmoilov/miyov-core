# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""The app's icon in the sizes that Windows wants, without an image library."""

from __future__ import annotations

import pathlib
import struct
import zlib
from typing import Dict, List, Tuple

from ._config import ConfigError

_SIGNATURE = b"\x89PNG\r\n\x1a\n"
_CHANNELS = {0: 1, 2: 3, 4: 2, 6: 4}  # by color type; 3 is a palette


def png_size(path: pathlib.Path) -> int:
    """Width and height of the icon, which are the same."""
    data = path.read_bytes()[:24]
    if data[:8] != _SIGNATURE or len(data) < 24:
        raise ConfigError(f"icon: {path} is not a PNG picture")
    width, height = struct.unpack(">II", data[16:24])
    if width != height or width < 256:
        raise ConfigError(f"icon: {path} is {width} x {height}; it has to be square and at least 256 x 256")
    return int(width)


def _chunks(data: bytes) -> Dict[bytes, bytes]:
    out: Dict[bytes, bytes] = {}
    at = 8
    while at + 8 <= len(data):
        length = int.from_bytes(data[at:at + 4], "big")
        kind = data[at + 4:at + 8]
        out[kind] = out.get(kind, b"") + data[at + 8:at + 8 + length]
        at += length + 12
    return out


def _unfilter(raw: bytes, height: int, stride: int, step: int) -> List[bytearray]:
    rows: List[bytearray] = []
    before = bytearray(stride)
    for y in range(height):
        start = y * (stride + 1)
        kind, row = raw[start], bytearray(raw[start + 1:start + 1 + stride])
        for i in range(stride):
            left = row[i - step] if i >= step else 0
            up = before[i]
            if kind == 1:
                row[i] = (row[i] + left) & 255
            elif kind == 2:
                row[i] = (row[i] + up) & 255
            elif kind == 3:
                row[i] = (row[i] + (left + up) // 2) & 255
            elif kind == 4:
                corner = before[i - step] if i >= step else 0
                guess = left + up - corner
                a, b, c = abs(guess - left), abs(guess - up), abs(guess - corner)
                row[i] = (row[i] + (left if a <= b and a <= c else up if b <= c else corner)) & 255
        rows.append(row)
        before = row
    return rows


def read_rgba(path: pathlib.Path) -> Tuple[int, bytes]:
    """(size, RGBA pixels)"""
    size = png_size(path)
    chunks = _chunks(path.read_bytes())
    depth, color, _, _, interlaced = struct.unpack(">BBBBB", chunks[b"IHDR"][8:13])
    if depth != 8 or interlaced or (color not in _CHANNELS and color != 3):
        raise ConfigError(f"icon: save {path} as an ordinary PNG with 8 bits per channel, not interlaced")
    channels = _CHANNELS.get(color, 1)
    rows = _unfilter(zlib.decompress(chunks[b"IDAT"]), size, size * channels, channels)
    pixels = b"".join(rows)
    if color == 6:
        return size, pixels
    out = bytearray(size * size * 4)
    out[3::4] = b"\xff" * (size * size)
    if color == 3:
        palette, alpha = chunks[b"PLTE"], chunks.get(b"tRNS", b"")
        for channel in range(3):
            table = palette[channel::3].ljust(256, b"\0")
            out[channel::4] = pixels.translate(table)
        out[3::4] = pixels.translate(alpha.ljust(256, b"\xff"))
        return size, bytes(out)
    for channel in range(3):
        out[channel::4] = pixels[(channel if channels >= 3 else 0)::channels]
    if channels == 2:
        out[3::4] = pixels[1::2]
    return size, bytes(out)


def shrink(size: int, pixels: bytes, to: int) -> bytes:
    """A smaller copy: each new pixel is the mean of those it covers."""
    out = bytearray(to * to * 4)
    edges = [i * size // to for i in range(to + 1)]
    for y in range(to):
        rows = range(edges[y], edges[y + 1])
        for x in range(to):
            red = green = blue = alpha = count = 0
            for row in rows:
                at = (row * size + edges[x]) * 4
                for i in range(at, at + (edges[x + 1] - edges[x]) * 4, 4):
                    a = pixels[i + 3]
                    red += pixels[i] * a
                    green += pixels[i + 1] * a
                    blue += pixels[i + 2] * a
                    alpha += a
                    count += 1
            if alpha:
                at = (y * to + x) * 4
                out[at:at + 4] = bytes((red // alpha, green // alpha, blue // alpha, alpha // count))
    return bytes(out)


def write_png(size: int, pixels: bytes) -> bytes:
    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    rows = b"".join(b"\0" + pixels[y * size * 4:(y + 1) * size * 4] for y in range(size))
    return (_SIGNATURE + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


def sizes(path: pathlib.Path, wanted: Tuple[int, ...]) -> Dict[int, bytes]:
    """PNG pictures of the icon in these sizes, largest first."""
    size, pixels = read_rgba(path)
    out: Dict[int, bytes] = {}
    for to in sorted(wanted, reverse=True):
        if to < size:  # shrink the last one, not the original: much less work
            size, pixels = to, shrink(size, pixels, to)
        out[to] = write_png(size, pixels)
    return out


def ico(pictures: Dict[int, bytes]) -> bytes:
    """An .ico file of PNG pictures up to 256 x 256."""
    head = struct.pack("<HHH", 0, 1, len(pictures))
    at = 6 + 16 * len(pictures)
    body = b""
    for size, png in pictures.items():
        head += struct.pack("<BBBBHHII", size & 255, size & 255, 0, 0, 1, 32, len(png), at + len(body))
        body += png
    return head + body
