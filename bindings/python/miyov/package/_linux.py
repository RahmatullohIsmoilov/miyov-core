# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""Packages for Linux: .deb, .rpm, AppImage and Flatpak."""

from __future__ import annotations

import hashlib
import io
import os
import pathlib
import platform
import re
import shutil
import subprocess
import tarfile
import time
import urllib.request
from typing import Callable, Dict, List, Optional
from xml.sax.saxutils import escape

from . import _bundle, _icon
from ._bundle import say
from ._config import Config, ConfigError

TEMPLATES = pathlib.Path(__file__).resolve().parent / "templates"

# The small program at the front of every AppImage.
_RUNTIME_URL = "https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64"
_RUNTIME_SHA256 = "2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d"

_FLATPAK_RUNTIME = "25.08"
_FLATPAK_ARGS = ("--socket=wayland", "--socket=fallback-x11", "--share=ipc", "--device=dri",
                 "--talk-name=org.freedesktop.Notifications", "--talk-name=org.kde.StatusNotifierWatcher")

# GCC release that brought a version of GLIBCXX_3.4.
_GCC_OF = {26: "9", 28: "10", 29: "11", 30: "12", 31: "13", 32: "13", 33: "14", 34: "15"}


def fill(template: str, values: Dict[str, str], quote: Callable[[str], str] = str) -> str:
    """The template with every @NAME@ replaced. Values whose name ends in
    _LINE or _ARGS are written as they are."""
    text = (TEMPLATES / template).read_text(encoding="utf-8")
    return re.sub(r"@([A-Z_]+)@", lambda m: values[m[1]] if m[1].endswith(("_LINE", "_ARGS")) else quote(values[m[1]]),
                  text)


def _values(config: Config) -> Dict[str, str]:
    return {"ID": config.id, "NAME": config.name, "PACKAGE": config.package, "VERSION": config.version,
            "SUMMARY": config.summary.rstrip("."), "PUBLISHER": config.publisher, "CONTACT": config.contact,
            "LICENSE": config.license, "HOMEPAGE": config.homepage, "CATEGORIES": ";".join(config.categories) + ";",
            "DEVELOPER_ID": ".".join(config.id.lower().split(".")[:-1]),
            "DATE": time.strftime("%Y-%m-%d", time.gmtime(_now()))}


def _now() -> int:
    """The time in the packages; SOURCE_DATE_EPOCH makes them repeatable."""
    return int(os.environ.get("SOURCE_DATE_EPOCH", time.time()))


def _desktop_text(text: str) -> str:
    return text.replace("\\", "\\\\")


def _rpm_text(text: str) -> str:
    return text.replace("%", "%%")


def make_tree(config: Config, tree: pathlib.Path, **options: object) -> None:
    """The files as they are installed, below tree/usr."""
    usr, values = tree / "usr", _values(config)
    start = _bundle.make(config, usr / "lib" / config.package)
    (usr / "bin").mkdir(parents=True)
    (usr / "bin" / config.package).symlink_to(pathlib.Path("..", "lib", config.package, start.name))

    share = usr / "share"
    for place, name, text in (
            ("applications", f"{config.id}.desktop", fill("app.desktop", values, _desktop_text)),
            ("metainfo", f"{config.id}.metainfo.xml", fill("app.metainfo.xml", dict(values, HOMEPAGE_LINE=(
                f"  <url type=\"homepage\">{escape(config.homepage)}</url>\n" if config.homepage else "")),
                lambda text: escape(text, {'"': "&quot;"})))):
        (share / place).mkdir(parents=True)
        (share / place / name).write_text(text, encoding="utf-8")
    size = _icon.png_size(config.icon)
    if size not in (256, 512, 1024):  # desktops look only in folders they know
        size, picture = 256, _icon.sizes(config.icon, (256,))[256]
    else:
        picture = config.icon.read_bytes()
    icons = share / "icons" / "hicolor" / f"{size}x{size}" / "apps"
    icons.mkdir(parents=True)
    (icons / f"{config.id}.png").write_bytes(picture)
    doc = share / "doc" / config.package
    doc.mkdir(parents=True)
    (doc / "copyright").write_text(
        f"{config.name} {config.version}\nCopyright {config.publisher}\nLicense: {config.license}\n\n"
        f"It is made with MiyovUI and the libraries below.\n\n{_bundle.license_text()}", encoding="utf-8")
    for path in [tree, *tree.rglob("*")]:
        if not path.is_symlink():
            path.chmod(0o755 if path.is_dir() or path.stat().st_mode & 0o100 else 0o644)


# ---- .deb -----------------------------------------------------------------------------------------

def _tar(add: Callable[[tarfile.TarFile], None]) -> bytes:
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w:xz", format=tarfile.GNU_FORMAT, preset=6) as tar:
        add(tar)
    return out.getvalue()


def _owned_by_root(info: tarfile.TarInfo) -> tarfile.TarInfo:
    info.uid = info.gid = 0
    info.uname = info.gname = "root"
    info.mtime = min(int(info.mtime), _now())
    return info


def _deb_runtime(tree: pathlib.Path) -> str:
    newest = _bundle.newest_symbols(tree)
    out = ["libc6 (>= " + ".".join(map(str, newest.get("GLIBC", (2, 28)))) + ")"]
    if "GLIBCXX" in newest:
        minor = newest["GLIBCXX"][-1]
        gcc = next((release for known, release in sorted(_GCC_OF.items()) if known >= minor), None)
        out += [f"libstdc++6 (>= {gcc})" if gcc else "libstdc++6", "libgcc-s1"]
    return ", ".join(out)


def deb(config: Config, tree: pathlib.Path, output: pathlib.Path, **options: object) -> pathlib.Path:
    arch = {"x86_64": "amd64", "aarch64": "arm64"}.get(platform.machine(), platform.machine())
    # 1.0.0-beta.1 comes before 1.0.0, which Debian writes with a tilde.
    version = config.version.replace("-", "~", 1)
    files = [path for path in tree.rglob("*") if path.is_file() and not path.is_symlink()]
    control = fill("control", dict(
        _values(config), VERSION=version, ARCH=arch, RUNTIME=_deb_runtime(tree),
        INSTALLED_KB=str(sum(path.stat().st_size // 1024 + 1 for path in files)),
        HOMEPAGE_LINE=f"Homepage: {config.homepage}\n" if config.homepage else ""))
    sums = "".join(f"{hashlib.md5(path.read_bytes()).hexdigest()}  {path.relative_to(tree)}\n" for path in sorted(files))

    def add_control(tar: tarfile.TarFile) -> None:
        for name, text in (("./control", control), ("./md5sums", sums)):
            data = text.encode("utf-8")
            info = tarfile.TarInfo(name)
            info.size, info.mode, info.mtime = len(data), 0o644, _now()
            tar.addfile(_owned_by_root(info), io.BytesIO(data))

    def add_files(tar: tarfile.TarFile) -> None:
        for path in sorted(tree.rglob("*")):
            tar.add(path, f"./{path.relative_to(tree)}", recursive=False, filter=_owned_by_root)

    target = output / f"{config.package}_{version}_{arch}.deb"
    with target.open("wb") as file:
        file.write(b"!<arch>\n")
        for name, data in (("debian-binary", b"2.0\n"), ("control.tar.xz", _tar(add_control)),
                           ("data.tar.xz", _tar(add_files))):
            file.write(f"{name:<16}{_now():<12}{0:<6}{0:<6}{'100644':<8}{len(data):<10}`\n".encode("ascii"))
            file.write(data + b"\n" * (len(data) % 2))
    return target


# ---- .rpm -----------------------------------------------------------------------------------------

def _tool(name: str, package: str) -> str:
    found = shutil.which(name)
    if found is None:
        raise ConfigError(f"this format needs the program `{name}` (package {package})")
    return found


def _run(command: List[str], cwd: Optional[pathlib.Path] = None) -> None:
    result = subprocess.run(command, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode != 0:
        print(result.stdout.decode("utf-8", "replace"))
        raise ConfigError(f"{pathlib.Path(command[0]).name} failed; its message is above")


def rpm(config: Config, tree: pathlib.Path, output: pathlib.Path, *, work: pathlib.Path,
        **options: object) -> pathlib.Path:
    rpmbuild = _tool("rpmbuild", "rpm-build, or rpm on Debian and Ubuntu")
    newest = _bundle.newest_symbols(tree)
    needs = ["libc.so.6(GLIBC_%s)(64bit)" % ".".join(map(str, newest.get("GLIBC", (2, 28))))]
    if "GLIBCXX" in newest:
        needs += ["libstdc++.so.6(GLIBCXX_%s)(64bit)" % ".".join(map(str, newest["GLIBCXX"])), "libgcc_s.so.1()(64bit)"]
    spec = work / f"{config.package}.spec"
    spec.write_text(fill("app.spec", dict(
        _values(config), VERSION=config.version.replace("-", "~", 1), RUNTIME=", ".join(needs), TREE=str(tree),
        HOMEPAGE_LINE=f"URL: {_rpm_text(config.homepage)}\n" if config.homepage else ""), _rpm_text), encoding="utf-8")
    top = work / "rpm"
    _run([rpmbuild, "-bb", "--quiet", "--define", f"_topdir {top}", str(spec)])
    built = next((top / "RPMS").rglob("*.rpm"))
    return pathlib.Path(shutil.copy2(built, output / built.name))


# ---- AppImage --------------------------------------------------------------------------------------

def _appimage_runtime(given: Optional[str]) -> bytes:
    if given:
        return pathlib.Path(given).read_bytes()
    if platform.machine() != "x86_64":
        raise ConfigError("AppImages for this processor need --appimage-runtime with the runtime file "
                          "from https://github.com/AppImage/type2-runtime")
    cache = pathlib.Path(os.environ.get("XDG_CACHE_HOME") or pathlib.Path.home() / ".cache") / "miyov"
    file = cache / f"appimage-runtime-{_RUNTIME_SHA256[:12]}"
    if not file.exists():
        say(f"downloading {_RUNTIME_URL}")
        try:
            with urllib.request.urlopen(_RUNTIME_URL, timeout=60) as answer:
                data = answer.read()
        except OSError as error:
            raise ConfigError(f"the AppImage runtime could not be downloaded: {error}. "
                              "Give the file with --appimage-runtime") from None
        if hashlib.sha256(data).hexdigest() != _RUNTIME_SHA256:
            raise ConfigError("the downloaded AppImage runtime is not the expected file")
        cache.mkdir(parents=True, exist_ok=True)
        file.write_bytes(data)
    return file.read_bytes()


def appimage(config: Config, tree: pathlib.Path, output: pathlib.Path, *, work: pathlib.Path,
             appimage_runtime: Optional[str] = None, **options: object) -> pathlib.Path:
    mksquashfs = _tool("mksquashfs", "squashfs-tools")
    runtime = _appimage_runtime(appimage_runtime)
    folder = work / "AppDir"
    shutil.copytree(tree, folder, symlinks=True)
    (folder / "AppRun").symlink_to(pathlib.Path("usr", "bin", config.package))
    share = pathlib.Path("usr", "share")
    icon = next((folder / share / "icons").rglob("*.png")).relative_to(folder)
    (folder / f"{config.id}.desktop").symlink_to(share / "applications" / f"{config.id}.desktop")
    (folder / f"{config.id}.png").symlink_to(icon)
    (folder / ".DirIcon").symlink_to(icon)
    squashed = work / "app.squashfs"
    _run([mksquashfs, str(folder), str(squashed), "-root-owned", "-noappend", "-quiet", "-no-progress",
          "-comp", "zstd", "-Xcompression-level", "19"])
    target = output / f"{config.package}-{config.version}-{platform.machine()}.AppImage"
    target.write_bytes(runtime + squashed.read_bytes())
    target.chmod(0o755)
    return target


# ---- Flatpak --------------------------------------------------------------------------------------

def flatpak(config: Config, tree: pathlib.Path, output: pathlib.Path, *, work: pathlib.Path,
            **options: object) -> pathlib.Path:
    """A folder that flatpak-builder builds; the finished bundle too where
    flatpak-builder is installed."""
    folder = output / f"{config.package}-{config.version}-flatpak"
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir()
    shutil.copytree(tree / "usr", folder / "files", symlinks=True)
    manifest = folder / f"{config.id}.yml"
    manifest.write_text(fill("flatpak.yml", dict(
        _values(config), FLATPAK_RUNTIME=_FLATPAK_RUNTIME,
        FINISH_ARGS="\n".join(f"  - {arg}" for arg in (*_FLATPAK_ARGS, *config.flatpak_permissions)))), encoding="utf-8")
    builder = shutil.which("flatpak-builder")
    if builder is None:
        say(f"flatpak-builder is not installed: {folder} is ready for it, see the first lines of {manifest.name}")
        return folder
    repo = work / "repo"
    _run([builder, "--user", "--install-deps-from=flathub", f"--repo={repo}", f"--state-dir={work / 'state'}",
          "--force-clean", str(work / "flatpak"), str(manifest)])
    target = output / f"{config.package}-{config.version}.flatpak"
    _run([_tool("flatpak", "flatpak"), "build-bundle", str(repo), str(target), config.id])
    shutil.rmtree(folder)
    return target


FORMATS = {"deb": deb, "rpm": rpm, "appimage": appimage, "flatpak": flatpak}
