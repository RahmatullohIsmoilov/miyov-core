# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""miyov.toml: what `miyov package` has to know about an app."""

from __future__ import annotations

import pathlib
import re
import sys
from dataclasses import dataclass, field
from typing import Any, Dict, List, Mapping, Optional, Tuple

EXAMPLE = '''\
# What `miyov package` has to know about this app.
[app]
id = "com.example.Notes"           # reverse domain name; never change it later
name = "Notes"
version = "1.0.0"
summary = "Write things down"      # one line, without a full stop
publisher = "Example Ltd"
contact = "hello@example.com"
homepage = "https://example.com"
license = "Apache-2.0"             # an SPDX name, or "LicenseRef-proprietary"
icon = "icon.png"                  # square PNG, 256 x 256 or larger
categories = ["Utility"]           # of the freedesktop menu specification

# For an app in Python: the file to start, or "module:function".
[python]
main = "notes.py"
requirements = []                  # packages it needs besides miyov-ui

# For an app in C or C++ instead: the finished program for this system.
# [native]
# program = "build/notes"

[files]
include = []                       # more files and folders, such as "assets"
'''


class ConfigError(Exception):
    """miyov.toml does not say what is needed, or something is missing."""


@dataclass
class Config:
    folder: pathlib.Path
    id: str
    name: str
    version: str
    summary: str
    publisher: str
    contact: str
    icon: pathlib.Path
    homepage: str = ""
    license: str = "LicenseRef-proprietary"
    categories: List[str] = field(default_factory=lambda: ["Utility"])
    main: str = ""  # Python
    requirements: List[str] = field(default_factory=list)
    program: Optional[pathlib.Path] = None  # C and C++
    include: List[str] = field(default_factory=list)
    flatpak_permissions: List[str] = field(default_factory=list)
    msix_publisher: str = ""

    @property
    def package(self) -> str:
        """The name in package managers and on the command line."""
        return re.sub(r"[^a-z0-9]+", "-", self.name.lower()).strip("-")

    @property
    def numbers(self) -> Tuple[int, int, int, int]:
        """The version as Windows wants it."""
        parts = [int(n) for n in re.findall(r"\d+", re.split(r"[-+]", self.version)[0])[:3]]
        parts += [0] * (4 - len(parts))
        return parts[0], parts[1], parts[2], 0


_KEYS: Dict[str, Dict[str, type]] = {
    "app": {"id": str, "name": str, "version": str, "summary": str, "publisher": str, "contact": str, "icon": str,
            "homepage": str, "license": str, "categories": list},
    "python": {"main": str, "requirements": list},
    "native": {"program": str},
    "files": {"include": list},
    "linux": {"flatpak_permissions": list},
    "windows": {"msix_publisher": str},
}
_REQUIRED = ("id", "name", "version", "summary", "publisher", "contact", "icon")


def _checked(data: Mapping[str, Any]) -> Dict[str, Any]:
    values: Dict[str, Any] = {}
    for section, content in data.items():
        keys = _KEYS.get(section)
        if keys is None or not isinstance(content, dict):
            raise ConfigError(f"[{section}] is not a section of miyov.toml; there are {', '.join(_KEYS)}")
        for key, value in content.items():
            kind: Any = keys.get(key)
            if kind is None:
                raise ConfigError(f"[{section}] has no key {key!r}; there are {', '.join(keys)}")
            if not isinstance(value, kind) or (kind is list and not all(isinstance(v, str) for v in value)):
                raise ConfigError(f"[{section}] {key} has to be {'a list of texts' if kind is list else 'a text'}")
            if any("\n" in text for text in ([value] if kind is str else value)):
                raise ConfigError(f"[{section}] {key} may not have line breaks")
            values[key] = value
    return values


def load(folder: pathlib.Path) -> Config:
    if sys.version_info < (3, 11):
        raise ConfigError("`miyov package` needs Python 3.11 or newer; the app it packages runs with that version too")
    import tomllib
    path = folder / "miyov.toml"
    try:
        with path.open("rb") as file:
            values = _checked(tomllib.load(file))
    except FileNotFoundError:
        raise ConfigError(f"there is no {path}. `miyov package --init` writes one to start from") from None
    except tomllib.TOMLDecodeError as error:
        raise ConfigError(f"{path}: {error}") from None
    missing = [key for key in _REQUIRED if not values.get(key)]
    if missing:
        raise ConfigError(f"{path}: [app] needs {', '.join(missing)}")
    if not re.fullmatch(r"[A-Za-z][A-Za-z0-9_-]*(\.[A-Za-z][A-Za-z0-9_-]*){2,}", values["id"]):
        raise ConfigError(f"id = {values['id']!r}: write a reverse domain name such as \"com.example.Notes\"")
    if not re.fullmatch(r"\d+(\.\d+){1,2}([-+][A-Za-z0-9.]+)?", values["version"]):
        raise ConfigError(f"version = {values['version']!r}: write it such as \"1.2.0\" or \"1.2.0-beta.1\"")
    if bool(values.get("main")) == bool(values.get("program")):
        raise ConfigError(f"{path}: give either [python] main or [native] program")
    values["icon"] = _inside(folder, "icon", values["icon"])
    if values.get("program"):
        values["program"] = _inside(folder, "program", values["program"])
    config = Config(folder=folder, **values)
    if not config.package:
        raise ConfigError(f"name = {config.name!r}: it needs at least one letter from a to z or a digit")
    if config.main and ":" not in config.main:
        _inside(folder, "main", config.main)
    for entry in config.include:
        _inside(folder, "include", entry, folders=True)
    return config


def _inside(folder: pathlib.Path, key: str, name: str, *, folders: bool = False) -> pathlib.Path:
    """The file `name`, which has to be there."""
    path = folder / name
    if not (path.exists() if folders else path.is_file()):
        raise ConfigError(f"{key} = {name!r}: there is no {path}")
    return path
