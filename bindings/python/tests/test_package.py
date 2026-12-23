# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""`miyov package`: makes the packages of a small app, looks into them, and
starts the app from the ones that run without installing.

Usage: python test_package.py <folder with the miyov package> [--install]

--install also installs the packages of this system, starts the app, and
removes them again. CI does that on its own machines; it changes the computer
it runs on.
"""

import base64
import hashlib
import io
import os
import pathlib
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import time
import zipfile
import zlib

sys.path.insert(0, sys.argv[1])
INSTALL = "--install" in sys.argv
os.environ["MIYOV_WINDOW_BACKEND"] = "headless"
os.environ["MIYOV_RENDER_BACKEND"] = "software"

if sys.version_info < (3, 11):
    print("`miyov package` needs Python 3.11 or newer")
    sys.exit(77)

from miyov.package import ConfigError, _config, _icon, _linux, _windows, main, package  # noqa: E402

WINDOWS = sys.platform == "win32"

APP = '''\
import json, multiprocessing, os, pathlib, sys
import miyov as mv
import helper

def double(n):
    return 2 * n

if __name__ == "__main__":
    app = mv.App("dev.miyovui.PackageTest")
    with mv.Window("Package test", 200, 100):
        mv.Label("Hello")
    with multiprocessing.get_context("spawn").Pool(1) as pool:
        doubled = pool.map(double, [21])
    pathlib.Path(sys.argv[1]).write_text(json.dumps({
        "arguments": sys.argv[2:], "helper": helper.WORD, "doubled": doubled, "library_path": os.environ.get("LD_LIBRARY_PATH"),
        "asset": (pathlib.Path(__file__).parent / "assets" / "word.txt").read_text(encoding="utf-8"),
        "prefix": sys.prefix, "miyov": mv.__file__}), encoding="utf-8")
'''

TOML = '''\
[app]
id = "dev.miyovui.PackageTest"
name = "Päckage & \\"Test\\" $5"
version = "1.2.3-beta.4"
summary = "Tests <packages> & 100% of them"
publisher = "The MiyovUI Authors"
contact = "test@example.com"
homepage = "https://example.com"
license = "Apache-2.0"
icon = "icon.png"
{section}
[files]
include = ["assets", "helper.py"]
'''


def picture(size):
    """A round spot that fades out, as RGBA rows."""
    out = bytearray()
    for y in range(size):
        for x in range(size):
            far = (2 * x - size) ** 2 + (2 * y - size) ** 2
            out += bytes((30, 120, 220, 255 if far < size * size else 0))
    return bytes(out)


def make_app(folder, section):
    (folder / "assets").mkdir(parents=True)
    (folder / "assets" / "word.txt").write_text("ünïcode", encoding="utf-8")
    (folder / "helper.py").write_text('WORD = "helped"\n', encoding="utf-8")
    (folder / "main.py").write_text(APP, encoding="utf-8")
    (folder / "icon.png").write_bytes(_icon.write_png(256, picture(256)))
    (folder / "miyov.toml").write_text(TOML.replace("{section}", section), encoding="utf-8")


def start(command, tmp, name, **env):
    """Starts the packaged app and reads what it wrote."""
    import json
    answer = tmp / f"answer-{name}.json"
    clean = {key: value for key, value in os.environ.items() if not key.startswith("PYTHON")}
    clean.update(env)
    result = subprocess.run([*map(str, command), str(answer), "a b", 'c"d'], cwd=tmp, env=clean, timeout=120)
    assert result.returncode == 0, (name, result.returncode)
    said = json.loads(answer.read_text(encoding="utf-8"))
    assert said["arguments"] == ["a b", 'c"d'], said
    assert said["helper"] == "helped" and said["asset"] == "ünïcode" and said["doubled"] == [42], said
    # Not this Python and not this miyov: the ones in the package.
    assert not pathlib.Path(said["miyov"]).is_relative_to(pathlib.Path(sys.argv[1]).resolve()), said
    assert pathlib.Path(said["prefix"]).resolve() != pathlib.Path(sys.prefix).resolve(), said
    return said


def fails(text, function, *args):
    try:
        function(*args)
    except ConfigError as error:
        assert text in str(error), (text, str(error))
        return
    raise AssertionError(f"no error about {text!r}")


def test_config(tmp):
    folder = tmp / "config"
    make_app(folder, '[python]\nmain = "main.py"')
    config = _config.load(folder)
    assert config.package == "p-ckage-test-5", config.package
    assert config.numbers == (1, 2, 3, 0)
    good = (folder / "miyov.toml").read_text(encoding="utf-8")
    for old, new, text in (("dev.miyovui.PackageTest", "nothing", "id"), ("icon.png", "no.png", "no.png"),
                           ("main.py", "gone.py", "gone.py"), ('name = "', 'nam = "', "nam"),
                           ('version = "1.2.3-beta.4"', 'version = "new"', "version")):
        (folder / "miyov.toml").write_text(good.replace(old, new), encoding="utf-8")
        fails(text, _config.load, folder)
    (folder / "miyov.toml").write_text(good, encoding="utf-8")
    fails("dmg", package, folder, ["dmg"])
    assert main(["package", str(folder), "--init"]) == 1  # there is one already
    empty = tmp / "empty"
    empty.mkdir()
    assert main(["package", str(empty), "--init"]) == 0
    assert (empty / "miyov.toml").read_text(encoding="utf-8") == _config.EXAMPLE
    assert main(["package", str(tmp / "nowhere")]) == 1


def test_msix(tmp):
    """The parts of an MSIX package that Windows checks: the hash of every
    block, and that each block can be unpacked alone."""
    folder = tmp / "msix"
    make_app(folder, '[python]\nmain = "main.py"')
    config = _config.load(folder)
    tree = tmp / "msix-tree"
    (tree / "data").mkdir(parents=True)
    big = b"".join(struct.pack("<I", n * 2654435761 % 2 ** 32 >> 8) for n in range(50000))
    (tree / "data" / "big file.bin").write_bytes(big)
    (tree / "data" / "empty.txt").write_bytes(b"")
    (tree / "NOTICE").write_bytes(b"no ending")
    (tree / f"{config.package}.exe").write_bytes(b"MZ")
    path = _windows.msix(config, tree, tmp)
    with zipfile.ZipFile(path) as file:
        assert file.testzip() is None
        names = file.namelist()
        assert names[-2:] == ["AppxBlockMap.xml", "[Content_Types].xml"], names
        assert file.read("data/big%20file.bin") == big
        block_map = file.read("AppxBlockMap.xml").decode("utf-8")
        assert 'PartName="/NOTICE"' in file.read("[Content_Types].xml").decode("utf-8")
        manifest = file.read("AppxManifest.xml").decode("utf-8")
        assert 'Version="1.2.3.0"' in manifest and "&amp;" in manifest
        info = file.getinfo("data/big%20file.bin")
    entry = re.search(r'<File Name="data\\big file.bin" Size="(\d+)" LfhSize="(\d+)">(.*?)</File>', block_map)
    assert entry and int(entry[1]) == len(big)
    at = info.header_offset + int(entry[2])
    raw = path.read_bytes()
    blocks = re.findall(r'Hash="(.+?)" Size="(\d+)"', entry[3])
    assert len(blocks) == -(-len(big) // 65536)
    for number, (digest, size) in enumerate(blocks):
        part = zlib.decompressobj(-15).decompress(raw[at:at + int(size)])
        assert part == big[number * 65536:(number + 1) * 65536]
        assert base64.b64encode(hashlib.sha256(part).digest()).decode() == digest
        at += int(size)
    resource = _windows.version_resource(config)
    assert struct.unpack_from("<H", resource)[0] == len(resource)
    assert struct.unpack_from("<I", resource, 40)[0] == 0xFEEF04BD
    path.unlink()


def test_setup_script(tmp):
    """The installer is made wherever NSIS is, from any files."""
    if not shutil.which("makensis") and not WINDOWS:
        print("  no NSIS here")
        return
    folder = tmp / "nsis"
    make_app(folder, '[python]\nmain = "main.py"')
    config = _config.load(folder)
    tree = tmp / "nsis-tree"
    (tree / "data $1").mkdir(parents=True)
    (tree / "data $1" / "ä b.txt").write_bytes(b"1")
    (tree / f"{config.package}.exe").write_bytes(b"MZ")
    work = tmp / "nsis-work"
    work.mkdir()
    try:
        path = _windows.setup(config, tree, tmp, work=work)
    except ConfigError as error:
        if "needs NSIS" not in str(error):
            raise
        print("  no NSIS here")
        return
    assert path.read_bytes()[:2] == b"MZ"
    path.unlink()


def ar_members(data):
    assert data[:8] == b"!<arch>\n"
    at, out = 8, {}
    while at < len(data):
        name, size = data[at:at + 16].decode().strip(), int(data[at + 48:at + 58])
        out[name] = data[at + 60:at + 60 + size]
        at += 60 + size + size % 2
    return out


def check_deb(path, *, python):
    parts = ar_members(path.read_bytes())
    assert list(parts) == ["debian-binary", "control.tar.xz", "data.tar.xz"], list(parts)
    with tarfile.open(fileobj=io.BytesIO(parts["control.tar.xz"])) as tar:
        control = tar.extractfile("./control").read().decode("utf-8")
    depends = re.search(r"^Depends: (.*)$", control, re.M)[1]
    recommends = re.search(r"^Recommends: (.*)$", control, re.M)[1]
    for name in ("libc6", "libx11-6", "libwayland-client0", "libxkbcommon0", "libfontconfig1"):
        assert name in depends, (name, depends)
    assert "fonts-noto-color-emoji" in recommends and "fonts-noto" not in depends
    with tarfile.open(fileobj=io.BytesIO(parts["data.tar.xz"])) as tar:
        members = {member.name: member for member in tar}
    assert all(member.uid == member.gid == 0 for member in members.values())
    assert "./usr/share/applications/dev.miyovui.PackageTest.desktop" in members
    assert members["./usr/bin/p-ckage-test-5"].issym()
    assert ("./usr/lib/p-ckage-test-5/python/bin/python3" in members) == python


def tool(*command):
    """Runs a checker that may not be installed."""
    if shutil.which(command[0]):
        result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        assert result.returncode == 0, (command, result.stdout)
        return result.stdout
    return None


def test_linux(tmp):
    folder = tmp / "app"
    make_app(folder, '[python]\nmain = "main.py"')
    formats = ["deb"]
    # With flatpak-builder it downloads the runtime, which only CI does.
    formats += ["flatpak"] if INSTALL or not shutil.which("flatpak-builder") else []
    formats += ["rpm"] if shutil.which("rpmbuild") else []
    options = {}
    if shutil.which("mksquashfs"):
        formats.append("appimage")
        # A stand-in, so that the test downloads nothing; CI gives the real one.
        runtime = os.environ.get("MIYOV_APPIMAGE_RUNTIME")
        if runtime is None:
            runtime = tmp / "runtime"
            runtime.write_bytes(b"\x7fELF" + bytes(124))
        options["appimage_runtime"] = str(runtime)
    print("  " + ", ".join(formats))
    made = {path.suffix[1:]: path for path in package(folder, formats, tmp / "dist", **options)}
    check_deb(made["deb"], python=True)
    tool("dpkg-deb", "-c", str(made["deb"]))
    for flat in (path for path in made.values() if path.is_dir()):
        manifest = next(flat.glob("*.yml")).read_text(encoding="utf-8")
        assert "org.freedesktop.Platform" in manifest
        assert (flat / "files" / "bin" / "p-ckage-test-5").exists()
    files = tmp / "unpacked"
    with tarfile.open(fileobj=io.BytesIO(ar_members(made["deb"].read_bytes())["data.tar.xz"])) as tar:
        tar.extractall(files, filter="tar")
    program = files / "usr" / "bin" / "p-ckage-test-5"
    said = start([program], tmp, "unpacked", LD_LIBRARY_PATH="/nowhere")
    assert said["library_path"] == "/nowhere", said
    assert start([program], tmp, "clean")["library_path"] in (None, os.environ.get("LD_LIBRARY_PATH"))
    tool("desktop-file-validate", str(next(files.rglob("*.desktop"))))
    tool("appstream-util", "validate-relax", "--nonet", str(next(files.rglob("*.metainfo.xml"))))
    if "rpm" in formats:
        needs = subprocess.run(["rpm", "-qp", "--requires", str(made["rpm"])], capture_output=True, text=True).stdout
        assert "libX11.so.6()(64bit)" in needs and "python" not in needs, needs
        assert "google-noto-color-emoji-fonts" in subprocess.run(
            ["rpm", "-qp", "--recommends", str(made["rpm"])], capture_output=True, text=True).stdout
    if "MIYOV_APPIMAGE_RUNTIME" in os.environ and "appimage" in formats:
        start([made["AppImage"], "--appimage-extract-and-run"], tmp, "appimage")
    if INSTALL:
        sudo = [] if os.geteuid() == 0 else ["sudo"]
        if shutil.which("apt-get"):
            subprocess.run([*sudo, "apt-get", "install", "-y", str(made["deb"])], check=True)
            start(["/usr/bin/p-ckage-test-5"], tmp, "deb")
            subprocess.run([*sudo, "apt-get", "remove", "-y", "p-ckage-test-5"], check=True)
        else:
            subprocess.run([*sudo, "dnf", "install", "-y", str(made["rpm"])], check=True)
            start(["/usr/bin/p-ckage-test-5"], tmp, "rpm")
            subprocess.run([*sudo, "dnf", "remove", "-y", "p-ckage-test-5"], check=True)
        assert not pathlib.Path("/usr/lib/p-ckage-test-5").exists()
        if "flatpak" in made:
            subprocess.run(["flatpak", "install", "--user", "-y", str(made["flatpak"])], check=True)
            start(["flatpak", "run", "--env=MIYOV_WINDOW_BACKEND=headless", "--env=MIYOV_RENDER_BACKEND=software",
                   f"--filesystem={tmp}", "dev.miyovui.PackageTest"], tmp, "flatpak")
            subprocess.run(["flatpak", "uninstall", "--user", "-y", "dev.miyovui.PackageTest"], check=True)

    # An app in C or C++: any program does here (not `true`, a script on some systems).
    native = tmp / "native"
    make_app(native, '[native]\nprogram = "program"')
    shutil.copy2(os.path.realpath("/bin/sh"), native / "program")
    made = package(native, ["deb"], tmp / "dist-native")
    check_deb(made[0], python=False)
    (native / "program").write_text("#!/bin/sh\n", encoding="utf-8")
    fails("not a program for this system", package, native, ["deb"], tmp / "dist-native")


def test_windows(tmp):
    folder = tmp / "app"
    make_app(folder, '[python]\nmain = "main.py"')
    made = {path.suffix[1:]: path for path in package(folder, None, tmp / "dist")}
    assert "zip" in made and "msix" in made, made
    place = tmp / "unpacked ä"
    with zipfile.ZipFile(made["zip"]) as file:
        file.extractall(place)
    program = place / "p-ckage-test-5" / "p-ckage-test-5.exe"
    start([program], tmp, "zip")
    shown = subprocess.run(["powershell", "-NoProfile", "-Command",
                            f"(Get-Item -LiteralPath '{program}').VersionInfo.ProductVersion"],
                           capture_output=True, text=True).stdout.strip()
    assert shown == "1.2.3-beta.4", shown
    if not INSTALL:
        return

    import winreg
    key = r"Software\Microsoft\Windows\CurrentVersion\Uninstall\dev.miyovui.PackageTest"
    for _ in range(2):  # the second time over the first
        subprocess.run([str(made["exe"]), "/S"], check=True, timeout=300)
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key) as entry:
        where = pathlib.Path(winreg.QueryValueEx(entry, "InstallLocation")[0])
        assert winreg.QueryValueEx(entry, "DisplayName")[0] == 'Päckage & "Test" $5'
    start([where / "p-ckage-test-5.exe"], tmp, "setup")
    (where / "mine.txt").write_text("not from the installer", encoding="utf-8")
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key) as entry:
        uninstall = winreg.QueryValueEx(entry, "QuietUninstallString")[0]
    subprocess.run(uninstall, check=True, timeout=300)
    # The uninstaller goes on as a copy of itself, to delete its own file too.
    for _ in range(600):
        left = [path.name for path in where.rglob("*")]
        if left == ["mine.txt"]:
            break
        time.sleep(0.1)
    assert left == ["mine.txt"], left
    for _ in range(100):  # the last thing it does
        try:
            winreg.OpenKey(winreg.HKEY_CURRENT_USER, key).Close()
        except FileNotFoundError:
            break
        time.sleep(0.1)
    else:
        raise AssertionError("still in the list of installed apps")
    shutil.rmtree(where)

    # An MSIX package installs when it is signed by someone the computer trusts.
    script = pathlib.Path(__file__).with_name("install_msix.ps1")
    subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(script), str(made["msix"]),
                    "dev.miyovui.PackageTest", "CN=The MiyovUI Authors", "p-ckage-test-5.exe"], check=True, timeout=300)


def run():
    tests = [test_config, test_msix, test_setup_script, test_windows if WINDOWS else test_linux]
    with tempfile.TemporaryDirectory(prefix="miyov-package-test-") as tmp:
        for test in tests:
            print(test.__name__, flush=True)
            test(pathlib.Path(tmp))
    print("ok")


if __name__ == "__main__":
    run()
