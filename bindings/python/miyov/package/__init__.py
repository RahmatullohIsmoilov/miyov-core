# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""`miyov package`: turns an app into packages that people can install.

    miyov package --init                  write a miyov.toml to fill in
    miyov package                         the usual packages of this system
    miyov package --format deb,appimage   only these

On Linux it makes .deb, .rpm, AppImage and Flatpak packages, on Windows a
.zip, an installer (setup.exe) and an MSIX package. Each system makes its own
packages. Apps in Python bring their Python along; apps in C and C++ give the
path of the finished program.
"""

from __future__ import annotations

import argparse
import importlib
import os
import pathlib
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from typing import Any, Dict, List, Optional

from . import _config
from ._bundle import say
from ._config import Config, ConfigError

__all__ = ["ConfigError", "main", "package"]


def _system() -> Any:
    """The module that makes the packages of this system."""
    if sys.platform in ("win32", "linux"):
        return importlib.import_module("._windows" if sys.platform == "win32" else "._linux", __name__)
    raise ConfigError(f"`miyov package` does not know this system ({sys.platform})")


def package(folder: "str | pathlib.Path" = ".", formats: Optional[List[str]] = None,
            output: "str | pathlib.Path | None" = None, **options: Any) -> List[pathlib.Path]:
    """Package the app whose miyov.toml is in ``folder``; returns the files
    made. Without ``formats`` it makes those whose tools are installed."""
    known: Dict[str, Any] = _system().FORMATS
    for name in formats or ():
        if name not in known:
            raise ConfigError(f"there is no format {name!r} on this system; there are {', '.join(known)}")
    config: Config = _config.load(pathlib.Path(folder).resolve())
    target = pathlib.Path(output) if output is not None else config.folder / "dist"
    target.mkdir(parents=True, exist_ok=True)
    made = []
    with tempfile.TemporaryDirectory(prefix="miyov-package-") as tmp:
        work = pathlib.Path(tmp)
        tree = work / "tree"
        _system().make_tree(config, tree, **options)

        def make(name: str) -> "pathlib.Path | ConfigError":
            place = work / name
            place.mkdir()
            try:
                file: pathlib.Path = known[name](config, tree, target.resolve(), work=place, **options)
                return file
            except ConfigError as error:
                return error

        names = list(formats or known)
        # Each only reads the tree, and most of the time goes into compressing.
        with ThreadPoolExecutor(min(len(names), os.cpu_count() or 1)) as pool:
            for name, result in zip(names, pool.map(make, names)):
                if isinstance(result, ConfigError):
                    if formats:
                        raise ConfigError(f"{name}: {result}")
                    say(f"skipped {name}: {result}")
                    continue
                size = f", {result.stat().st_size / 1e6:.1f} MB" if result.is_file() else ""
                say(f"made {result}{size}")
                made.append(result)
    return made


def _init(folder: pathlib.Path) -> None:
    path = folder / "miyov.toml"
    if path.exists():
        raise ConfigError(f"there is a {path} already")
    path.write_text(_config.EXAMPLE, encoding="utf-8")
    say(f"wrote {path}: fill it in, then run `miyov package`")


def main(arguments: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(prog="miyov", description="Tools for apps made with MiyovUI.")
    commands = parser.add_subparsers(dest="command", required=True)
    pack = commands.add_parser("package", help="make packages that people can install",
                               description=(__doc__ or "").split("\n\n", 1)[1],
                               formatter_class=argparse.RawDescriptionHelpFormatter)
    pack.add_argument("folder", nargs="?", default=".", type=pathlib.Path, help="where miyov.toml is")
    pack.add_argument("--init", action="store_true", help="write a miyov.toml to start from")
    pack.add_argument("--format", help="formats to make, separated by commas")
    pack.add_argument("--output", type=pathlib.Path, help="where to put the packages (dist)")
    pack.add_argument("--appimage-runtime", metavar="FILE", help="the AppImage runtime, instead of downloading it")
    pack.add_argument("--certificate", metavar="PFX", help="sign Windows packages with this certificate; its password "
                      "is read from the environment variable MIYOV_CERTIFICATE_PASSWORD")
    args = parser.parse_args(arguments)
    try:
        if args.init:
            _init(args.folder)
            return 0
        formats = [name.strip() for name in args.format.split(",")] if args.format else None
        made = package(args.folder, formats, args.output, appimage_runtime=args.appimage_runtime,
                       certificate=args.certificate)
        return 0 if made else 1
    except ConfigError as error:
        print(f"miyov: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
