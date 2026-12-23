# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""Packages for Windows: a .zip, an installer and an MSIX package."""

from __future__ import annotations

import base64
import hashlib
import os
import pathlib
import platform
import re
import shutil
import struct
import subprocess
import zipfile
import zlib
from typing import Any, Dict, List, Optional, Tuple
from urllib.parse import quote
from xml.sax.saxutils import escape

from . import _bundle, _icon
from ._bundle import say
from ._config import Config, ConfigError
from ._linux import fill

_ICON_SIZES = (256, 48, 32, 16)


def _numbers(config: Config) -> str:
    return ".".join(map(str, config.numbers))


def _file_name(config: Config) -> str:
    """The app's name without what file names may not have."""
    return re.sub(r'[<>:"/\\|?*$]', "", config.name).strip(" .") or config.package


def make_tree(config: Config, tree: pathlib.Path, *, certificate: Optional[str] = None, **options: object) -> None:
    _sign(_bundle.make(config, tree), certificate)
    (tree / "LICENSES.txt").write_text(_bundle.license_text(), encoding="utf-8")


# ---- the program that starts an app in Python -------------------------------------------------------

def _aligned(data: bytes) -> bytes:
    return data + b"\0" * (-len(data) % 4)


def _version_block(key: str, value: bytes = b"", children: bytes = b"", *, text: bool = False) -> bytes:
    name = _aligned(b"\0" * 6 + (key + "\0").encode("utf-16-le"))[6:]
    body = _aligned(b"\0" * 6 + name + value)[6:] if children else name + value
    length = 6 + len(body) + len(children)
    return struct.pack("<HHH", length, len(value) // 2 if text else len(value), 1 if text or not value else 0) \
        + body + children


def version_resource(config: Config) -> bytes:
    """VS_VERSIONINFO: what Windows shows in a program's properties."""
    a, b, c, d = config.numbers
    fixed = struct.pack("<13I", 0xFEEF04BD, 0x10000, a << 16 | b, c << 16 | d, a << 16 | b, c << 16 | d, 0x3F, 0,
                        0x40004, 1, 0, 0, 0)
    strings = b""
    for key, value in (("CompanyName", config.publisher), ("FileDescription", config.name),
                       ("FileVersion", config.version), ("InternalName", config.package),
                       ("LegalCopyright", config.publisher), ("OriginalFilename", f"{config.package}.exe"),
                       ("ProductName", config.name), ("ProductVersion", config.version)):
        strings = _aligned(strings) + _version_block(key, (value + "\0").encode("utf-16-le"), text=True)
    table = _version_block("StringFileInfo", children=_version_block("040904B0", children=strings))
    names = _version_block("VarFileInfo", children=_version_block("Translation", struct.pack("<HH", 0x409, 1200)))
    return _version_block("VS_VERSION_INFO", fixed, _aligned(table) + names)


def make_launcher(config: Config, target: pathlib.Path) -> None:
    """A copy of launcher.exe with the app's icon, name and version."""
    source = pathlib.Path(__file__).resolve().parent / "launcher.exe"
    if not source.exists():
        raise ConfigError(f"there is no {source}: install miyov-ui again")
    shutil.copy2(source, target)
    pictures = _icon.sizes(config.icon, _ICON_SIZES)
    group = struct.pack("<HHH", 0, 1, len(pictures))
    resources: List[Tuple[int, int, bytes]] = []
    for number, (size, png) in enumerate(pictures.items(), 1):
        group += struct.pack("<BBBBHHIH", size & 255, size & 255, 0, 0, 1, 32, len(png), number)
        resources.append((3, number, png))  # RT_ICON
    resources += [(14, 1, group), (16, 1, version_resource(config))]  # RT_GROUP_ICON, RT_VERSION
    _update_resources(target, resources)


def _update_resources(program: pathlib.Path, resources: List[Tuple[int, int, bytes]]) -> None:
    import ctypes
    from ctypes import wintypes
    kernel32: Any = getattr(ctypes, "WinDLL")("kernel32", use_last_error=True)
    kernel32.BeginUpdateResourceW.argtypes = [wintypes.LPCWSTR, wintypes.BOOL]
    kernel32.BeginUpdateResourceW.restype = wintypes.HANDLE
    kernel32.UpdateResourceW.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, wintypes.WORD,
                                         ctypes.c_char_p, wintypes.DWORD]
    kernel32.EndUpdateResourceW.argtypes = [wintypes.HANDLE, wintypes.BOOL]
    handle = kernel32.BeginUpdateResourceW(str(program), False)
    ok = bool(handle)
    for kind, number, data in resources:
        ok = ok and bool(kernel32.UpdateResourceW(handle, kind, number, 0x409, data, len(data)))
    if handle:
        ok = bool(kernel32.EndUpdateResourceW(handle, not ok)) and ok
    if not ok:
        error = getattr(ctypes, "get_last_error")()
        raise ConfigError(f"the icon could not be written into {program} (Windows error {error})")


# ---- signing ------------------------------------------------------------------------------------------

def _windows_tool(name: str) -> Optional[str]:
    """A program on the PATH or in the newest Windows SDK."""
    found = shutil.which(name)
    if found is not None:
        return found
    kits = pathlib.Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / "Windows Kits" / "10" / "bin"
    arch = "arm64" if platform.machine() == "ARM64" else "x64"
    versions = sorted(kits.glob(f"10.*/{arch}/{name}.exe"),
                      key=lambda path: [int(n) for n in path.parts[-3].split(".")])
    return str(versions[-1]) if versions else None


def _sign(file: pathlib.Path, certificate: Optional[str]) -> None:
    if certificate is None:
        return
    signtool = _windows_tool("signtool")
    if signtool is None:
        raise ConfigError("signing needs `signtool`, which is in the Windows SDK")
    command = [signtool, "sign", "/q", "/fd", "SHA256", "/f", certificate]
    password = os.environ.get("MIYOV_CERTIFICATE_PASSWORD")
    if password:
        command += ["/p", password]
    timestamp = os.environ.get("MIYOV_TIMESTAMP_URL", "http://timestamp.digicert.com")
    if timestamp:
        command += ["/tr", timestamp, "/td", "SHA256"]
    if subprocess.run([*command, str(file)]).returncode != 0:
        raise ConfigError(f"signtool could not sign {file.name}; its message is above")


# ---- .zip ---------------------------------------------------------------------------------------------

def _files(tree: pathlib.Path) -> List[Tuple[str, pathlib.Path]]:
    return [(path.relative_to(tree).as_posix(), path) for path in sorted(tree.rglob("*")) if path.is_file()]


def zip_file(config: Config, tree: pathlib.Path, output: pathlib.Path, **options: object) -> pathlib.Path:
    """The app to unpack anywhere and start."""
    target = output / f"{config.package}-{config.version}-windows.zip"
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as out:
        for name, path in _files(tree):
            out.write(path, f"{config.package}/{name}")
    return target


# ---- the installer ------------------------------------------------------------------------------------

def _nsis_text(text: str) -> str:
    return text.replace("$", "$$").replace('"', '$\\"')


def setup(config: Config, tree: pathlib.Path, output: pathlib.Path, *, work: pathlib.Path,
          certificate: Optional[str] = None, **options: object) -> pathlib.Path:
    makensis = shutil.which("makensis")
    if makensis is None:
        for variable in ("ProgramFiles(x86)", "ProgramFiles"):
            place = pathlib.Path(os.environ.get(variable, "")) / "NSIS" / "makensis.exe"
            makensis = makensis or (str(place) if place.exists() else None)
    if makensis is None:
        raise ConfigError("this format needs NSIS, a free program from https://nsis.sourceforge.io")
    icon = work / "app.ico"
    icon.write_bytes(_icon.ico(_icon.sizes(config.icon, _ICON_SIZES)))
    files = _files(tree)

    def installed(name: str) -> str:
        return '"$INSTDIR\\' + _nsis_text(name.replace("/", "\\")) + '"'

    folders = sorted({path.relative_to(tree).as_posix() for path in tree.rglob("*") if path.is_dir()}, reverse=True)
    remove = [f"  Delete {installed(name)}" for name, _ in files] + [f"  RMDir {installed(name)}" for name in folders]
    target = output / f"{config.package}-{config.version}-setup.exe"
    script = work / "setup.nsi"
    # NSIS reads its script as UTF-8 when it starts with this mark.
    script.write_text("\ufeff" + fill("setup.nsi", {
        "ID": config.id, "NAME": config.name, "FOLDER": _file_name(config), "PROGRAM": f"{config.package}.exe",
        "VERSION": config.version, "NUMBERS": _numbers(config), "PUBLISHER": config.publisher,
        "HOMEPAGE": config.homepage, "ICON": str(icon), "OUTPUT": str(target), "TREE": str(tree),
        "INSTALLED_KB": str(sum(path.stat().st_size for _, path in files) // 1024),
        "REMOVE_LINE": "\n".join(remove)}, _nsis_text).replace("\\*.*", os.sep + "*.*"), encoding="utf-8")
    result = subprocess.run([makensis, "-V2", "-WX", str(script)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode != 0:
        print(result.stdout.decode("utf-8", "replace"))
        raise ConfigError("makensis failed; its message is above")
    _sign(target, certificate)
    return target


# ---- MSIX -----------------------------------------------------------------------------------------------

_BLOCK = 65536
_TYPES = {"png": "image/png", "xml": "application/vnd.ms-appx.manifest+xml", "exe": "application/x-msdownload",
          "dll": "application/x-msdownload"}


class _Msix:
    """Writes the file: a .zip whose block map has the hash of every 64 KB.
    Windows checks the blocks while it installs and runs the app."""

    def __init__(self, path: pathlib.Path) -> None:
        self._zip = zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED)
        self._map: List[str] = []
        self._endings: Dict[str, str] = {}
        self._others: List[str] = []

    def add(self, name: str, data: bytes) -> None:
        ending = pathlib.PurePosixPath(name).suffix[1:].lower()
        if ending and ending.isalnum():
            self._endings.setdefault(ending, _TYPES.get(ending, "application/octet-stream"))
        else:
            self._others.append(name)
        header = 30 + len(quote(name))
        blocks, packed = [], b""
        deflate = zlib.compressobj(9, zlib.DEFLATED, -15)
        for at in range(0, len(data), _BLOCK):
            block = data[at:at + _BLOCK]
            # A full flush after each block, so that each can be read alone.
            part = deflate.compress(block) + deflate.flush(zlib.Z_FULL_FLUSH)
            packed += part
            blocks.append(f'<Block Hash="{base64.b64encode(hashlib.sha256(block).digest()).decode()}" '
                          f'Size="{len(part)}"/>')
        packed += deflate.flush()
        self._write(quote(name), data, packed)
        self._map.append(f'<File Name="{escape(name.replace("/", chr(92)), {chr(34): "&quot;"})}" Size="{len(data)}" '
                         f'LfhSize="{header}">{"".join(blocks)}</File>')

    def _write(self, name: str, data: bytes, packed: bytes) -> None:
        """An entry whose compressed bytes are given."""
        info = zipfile.ZipInfo(name)
        info.compress_type = zipfile.ZIP_DEFLATED
        info.CRC, info.file_size, info.compress_size = zlib.crc32(data), len(data), len(packed)
        info.header_offset = self._zip.fp.tell()  # type: ignore[union-attr]
        self._zip.fp.write(info.FileHeader(zip64=False) + packed)  # type: ignore[union-attr]
        self._zip.start_dir = self._zip.fp.tell()  # type: ignore[union-attr]
        self._zip.filelist.append(info)
        self._zip.NameToInfo[name] = info
        self._zip._didModify = True  # type: ignore[attr-defined]

    def close(self) -> None:
        block_map = ('<?xml version="1.0" encoding="UTF-8" standalone="no"?>'
                     '<BlockMap xmlns="http://schemas.microsoft.com/appx/2010/blockmap" '
                     'HashMethod="http://www.w3.org/2001/04/xmlenc#sha256">' + "".join(self._map) + "</BlockMap>")
        self._zip.writestr("AppxBlockMap.xml", block_map)
        types = "".join(f'<Default Extension="{ending}" ContentType="{kind}"/>' for ending, kind in
                        sorted(self._endings.items()))
        types += "".join(f'<Override PartName="/{escape(quote(name))}" ContentType="application/octet-stream"/>'
                         for name in self._others)
        types += '<Override PartName="/AppxBlockMap.xml" ContentType="application/vnd.ms-appx.blockmap+xml"/>'
        self._zip.writestr("[Content_Types].xml", '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
                           '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
                           + types + "</Types>")
        self._zip.close()


def msix(config: Config, tree: pathlib.Path, output: pathlib.Path, *, certificate: Optional[str] = None,
         **options: object) -> pathlib.Path:
    target = output / f"{config.package}-{config.version}.msix"
    out = _Msix(target)
    out.add("AppxManifest.xml", fill("AppxManifest.xml", {
        "MSIX_NAME": re.sub(r"[^A-Za-z0-9.-]", "-", config.id)[:50],
        "MSIX_PUBLISHER": config.msix_publisher or f"CN={re.sub(r'[,+=<>#;]', ' ', config.publisher)}",
        "NUMBERS": _numbers(config), "ARCH": "arm64" if platform.machine() == "ARM64" else "x64",
        "NAME": config.name, "PUBLISHER": config.publisher, "SUMMARY": config.summary,
        "PROGRAM": f"{config.package}.exe"}, lambda text: escape(text, {'"': "&quot;"})).encode("utf-8"))
    for size, png in _icon.sizes(config.icon, (150, 50, 44)).items():
        out.add(f"Assets/Logo{size}.png", png)
    for name, path in _files(tree):
        out.add(name, path.read_bytes())
    out.close()
    _sign(target, certificate)
    if certificate is None:
        say(f"{target.name} is not signed: Windows installs it only after you or the Microsoft Store sign it")
    return target


FORMATS = {"zip": zip_file, "setup": setup, "msix": msix}
