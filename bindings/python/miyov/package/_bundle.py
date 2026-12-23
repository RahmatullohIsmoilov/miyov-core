# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""One folder with everything an app needs to run. All package formats
contain this folder.

An app in C or C++ is its program and files. An app in Python brings the
Python it is packaged with, so the user's computer needs none::

    notes            starts it (Notes.exe on Windows)
    app/             the app's own files
    app/__miyov__.py runs `main`
    site/            miyov-ui and the packages in `requirements`
    python/          Python without tests and developer tools
"""

from __future__ import annotations

import compileall
import os
import pathlib
import platform
import py_compile
import re
import shutil
import subprocess
import sys
import sysconfig
from typing import Dict, Iterable, List, Set, Tuple

from ._config import Config, ConfigError

HERE = pathlib.Path(__file__).resolve().parent

_NEVER = {"__pycache__", ".git", ".hg", ".svn", ".venv", "venv", "env", "node_modules", "dist", "build",
          ".mypy_cache", ".pytest_cache", ".ruff_cache", ".idea", ".vscode"}
# Parts of the standard library that only developers use, or that need Tk.
_NOT_STDLIB = {"test", "tests", "idlelib", "tkinter", "turtledemo", "ensurepip", "lib2to3", "pydoc_data",
               "site-packages", "dist-packages", "__pycache__", "lib-dynload", "turtle.py", "_pyrepl", "config"}
_NOT_MODULES = re.compile(r"(_test|_ctypes_test|_xxtest|xxlimited|_tkinter|_testcapi|_testinternal|xxsubtype)")
# What every Linux desktop has, and what has to fit the user's drivers. The
# rest comes with the app.
_SYSTEM_LIBRARIES = re.compile(
    r"(ld-linux.*|linux-vdso|libc|libm|libdl|libpthread|librt|libutil|libresolv|libnsl|libanl|libgcc_s|libstdc\+\+|"
    r"libX.*|libxcb.*|libwayland-.*|libxkbcommon.*|libGL.*|libEGL.*|libvulkan|libdrm|libgbm|libfontconfig|"
    r"libfreetype|libexpat|libz|libasound|libpulse.*)\.so.*")

BOOT = '''\
# Written by `miyov package`: starts the app.
import os
import sys

if "MIYOV_LD_LIBRARY_PATH" in os.environ:
    # The libraries next to Python are for this program, not for others that
    # it starts.
    before = os.environ.pop("MIYOV_LD_LIBRARY_PATH")
    if before:
        os.environ["LD_LIBRARY_PATH"] = before
    else:
        os.environ.pop("LD_LIBRARY_PATH", None)

here = os.path.dirname(os.path.abspath(__file__))
if sys.platform == "win32" and "--multiprocessing-fork" in sys.argv and "-c" in sys.argv:
    # multiprocessing starts "Python" for its workers, which is this app.
    at = sys.argv.index("-c")
    code = sys.argv[at + 1]
    sys.argv[:] = ["-c", *sys.argv[at + 2:]]
    sys.path[:0] = [here, os.path.join(os.path.dirname(here), "site")]
    exec(code)
    sys.exit()
sys.path[:0] = [here, os.path.join(os.path.dirname(here), "site")]
main = {main!r}
if ":" in main:
    import importlib
    module, _, function = main.partition(":")
    sys.exit(getattr(importlib.import_module(module), function)())
import runpy
sys.argv[0] = os.path.join(here, main)
runpy.run_path(sys.argv[0], run_name="__main__")
'''

LAUNCHER = '''\
#!/bin/sh
here=$(dirname "$(readlink -f "$0")")
export MIYOV_LD_LIBRARY_PATH="${LD_LIBRARY_PATH-}"
export LD_LIBRARY_PATH="$here/python/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$here/python/bin/python3" -I "$here/app/__miyov__.py" "$@"
'''


def say(text: str) -> None:
    print(text, flush=True)


def _ignore(folder: str, names: List[str]) -> Set[str]:
    return {name for name in names if name in _NEVER or name.endswith((".pyc", ".pyo"))}


def _copy(source: pathlib.Path, target: pathlib.Path) -> None:
    target.parent.mkdir(parents=True, exist_ok=True)
    if source.is_dir():
        shutil.copytree(source, target, ignore=_ignore, dirs_exist_ok=True)
    else:
        shutil.copy2(source, target)


def _app_files(config: Config, target: pathlib.Path) -> None:
    """The files of [files] include, at the same place next to the app."""
    for entry in config.include:
        source = config.folder / entry
        try:
            place = source.resolve().relative_to(config.folder.resolve())
        except ValueError:
            raise ConfigError(f"include = {entry!r}: it has to be inside {config.folder}") from None
        _copy(source, target / place)


def _compile(folder: pathlib.Path, *, keep_source: bool) -> None:
    """Python cannot write its cache into an installed app, so it comes with
    the cache. Without the source it is half the size."""
    compileall.compile_dir(folder, quiet=2, legacy=not keep_source, optimize=0, workers=1, stripdir=str(folder),
                           invalidation_mode=py_compile.PycInvalidationMode.UNCHECKED_HASH)
    if not keep_source:
        for source in folder.rglob("*.py"):
            if source.with_suffix(".pyc").exists():
                source.unlink()


def _stdlib(target: pathlib.Path) -> None:
    source = pathlib.Path(sysconfig.get_path("stdlib"))
    target.mkdir(parents=True)
    for entry in source.iterdir():
        if entry.name in _NOT_STDLIB or entry.name.startswith(("config-", "EXTERNALLY")):
            continue
        if entry.is_dir():
            if (entry / "__init__.py").exists():
                shutil.copytree(entry, target / entry.name, ignore=shutil.ignore_patterns(
                    "__pycache__", "test", "tests", "idle_test", "*.exe"))
        elif entry.suffix in (".py", ".txt"):
            shutil.copy2(entry, target / entry.name)
    _compile(target, keep_source=False)


def _needed(files: Iterable[pathlib.Path]) -> Dict[str, pathlib.Path]:
    """The shared libraries these files load, without those of the system."""
    out: Dict[str, pathlib.Path] = {}
    for file in files:
        listed = subprocess.run(["ldd", str(file)], capture_output=True, text=True).stdout
        for name, path in re.findall(r"^\s*(\S+) => (/\S+)", listed, re.M):
            if not _SYSTEM_LIBRARIES.fullmatch(name):
                out[name] = pathlib.Path(path)
    return out


def _python_linux(target: pathlib.Path, site: pathlib.Path) -> None:
    version = "python%d.%d" % sys.version_info[:2]
    lib = target / "lib"
    modules = target / sys.platlibdir / version  # where Python looks: lib64 on Fedora
    _stdlib(modules)
    dynload = modules / "lib-dynload"
    dynload.mkdir()
    for module in pathlib.Path(sysconfig.get_config_var("DESTSHARED")).glob("*.so"):
        if not _NOT_MODULES.match(module.name):
            shutil.copy2(module, dynload)
    program = target / "bin" / "python3"
    program.parent.mkdir()
    shutil.copy2(os.path.realpath(getattr(sys, "_base_executable", None) or sys.executable), program)
    program.chmod(0o755)
    lib.mkdir(exist_ok=True)
    inside = {file.name for file in site.rglob("*.so*")}  # packages bring their own
    for name, path in _needed([program, *dynload.glob("*.so"), *site.rglob("*.so*")]).items():
        if name not in inside:
            shutil.copy2(path, lib / name)
    if shutil.which("strip"):
        for file in [program, *lib.glob("*.so*"), *dynload.glob("*.so")]:
            subprocess.run(["strip", "--strip-unneeded", str(file)], stderr=subprocess.DEVNULL)


def _python_windows(target: pathlib.Path) -> None:
    base = pathlib.Path(sys.base_prefix)
    target.mkdir(parents=True)
    name = "python%d%d" % sys.version_info[:2]
    for library in (f"{name}.dll", "python3.dll", "vcruntime140.dll", "vcruntime140_1.dll"):
        if (base / library).exists():
            shutil.copy2(base / library, target)
        elif library.startswith("python"):
            raise ConfigError(f"there is no {base / library}. Package the app with the Python from python.org")
    _stdlib(target / "Lib")
    (target / "DLLs").mkdir()
    for file in (base / "DLLs").iterdir():
        if file.suffix in (".pyd", ".dll") and not _NOT_MODULES.match(file.name) and \
                not file.name.startswith(("tcl", "tk")):
            shutil.copy2(file, target / "DLLs")
    # Its search path, instead of what the registry and the environment say.
    (target / f"{name}._pth").write_text("Lib\nDLLs\n.\n", encoding="utf-8")


def _site(config: Config, target: pathlib.Path) -> None:
    """miyov-ui as it is installed here, and the app's requirements."""
    package = HERE.parent
    shutil.copytree(package, target / "miyov", ignore=shutil.ignore_patterns("__pycache__", "package", "*.pyi", "py.typed"))
    for libraries in package.parent.glob("miyov_ui*.libs"):  # the C++ runtime in the Windows wheel
        shutil.copytree(libraries, target / libraries.name)
    if not list((target / "miyov").glob("_miyov.*")):  # a build folder without installing
        import miyov._miyov as native
        shutil.copy2(str(native.__file__), target / "miyov")
    if config.requirements:
        say("installing " + ", ".join(config.requirements))
        command = [sys.executable, "-m", "pip", "install", "--quiet", "--disable-pip-version-check", "--target",
                   str(target), *config.requirements]
        if subprocess.run(command, cwd=config.folder).returncode != 0:
            raise ConfigError("pip could not install the requirements; its message is above")
        shutil.rmtree(target / "bin", ignore_errors=True)
    _compile(target, keep_source=True)


def make(config: Config, target: pathlib.Path) -> pathlib.Path:
    """Fill the empty folder `target`; returns the file that starts the app."""
    windows = sys.platform == "win32"
    target.mkdir(parents=True, exist_ok=True)
    start = target / (f"{config.package}.exe" if windows else config.package)
    if config.program is not None:
        head = config.program.read_bytes()[:4]
        if (head[:2] != b"MZ") if windows else (head != b"\x7fELF"):
            raise ConfigError(f"program: {config.program} is not a program for this system")
        _app_files(config, target)
        if start.is_dir():
            raise ConfigError(f"include: a folder {start.name!r} would be in the way of the program of that name")
        shutil.copy2(config.program, start)
        if not windows:
            start.chmod(0o755)
        return start

    app, site = target / "app", target / "site"
    app.mkdir()
    if ":" in config.main:
        module = config.main.partition(":")[0].split(".")[0]
        source = next((path for path in (config.folder / module, config.folder / f"{module}.py") if path.exists()), None)
        if source is None:
            raise ConfigError(f"main = {config.main!r}: there is no {module}.py or folder {module} in {config.folder}")
        _copy(source, app / source.name)
    else:
        _copy(config.folder / config.main, app / config.main)
    _app_files(config, app)
    (app / "__miyov__.py").write_text(BOOT.replace("{main!r}", repr(config.main)), encoding="utf-8")
    _compile(app, keep_source=True)
    _site(config, site)
    say(f"adding Python {platform.python_version()}")
    if windows:
        _python_windows(target / "python")
        from . import _windows
        _windows.make_launcher(config, start)
    else:
        _python_linux(target / "python", site)
        start.write_text(LAUNCHER, encoding="utf-8")
        start.chmod(0o755)
    return start


def programs(folder: pathlib.Path) -> List[pathlib.Path]:
    """The ELF files in a folder."""
    out = []
    for path in sorted(folder.rglob("*")):
        if path.is_file() and not path.is_symlink():
            with path.open("rb") as file:
                if file.read(4) == b"\x7fELF":
                    out.append(path)
    return out


def newest_symbols(folder: pathlib.Path) -> Dict[str, Tuple[int, ...]]:
    """The newest versions of the C and C++ runtime that the files ask for,
    such as {"GLIBC": (2, 34), "GLIBCXX": (3, 4, 30)}."""
    own = {path.name for path in programs(folder)}
    newest: Dict[str, Tuple[int, ...]] = {}
    for path in programs(folder):
        if path.name.startswith("libstdc++") and path.name in own:
            continue
        for name, version in re.findall(rb"\0(GLIBC|GLIBCXX)_(\d+(?:\.\d+)+)(?=\0)", path.read_bytes()):
            number = tuple(int(part) for part in version.split(b"."))
            newest[name.decode()] = max(newest.get(name.decode(), (0,)), number)
    return newest


def license_text() -> str:
    """The licenses of what comes with every app."""
    package = HERE.parent
    file = package / "THIRD_PARTY_LICENSES.txt"
    return file.read_text(encoding="utf-8") if file.exists() else ""
