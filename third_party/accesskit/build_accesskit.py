#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
"""Builds VexelUI's patched AccessKit (accesskit-c) static libraries.

Downloads the pinned accesskit-c release (source and C header) and the
pinned AccessKit platform crates from crates.io, checks every download
against its SHA-256 (the release's from this file, the crates' from
accesskit-c's own Cargo.lock), applies patches/*.patch, and builds one
static library per Rust target into the accesskit-c archive layout:

    <out>/include/accesskit.h
    <out>/lib/linux/x86_64/static/libaccesskit.a
    <out>/lib/windows/x86_64/msvc/static/accesskit.lib
    ...

Run it once per machine that can build a group of targets (Linux for the
Linux and MinGW targets, Windows for the MSVC ones), then merge the
outputs and zip them (--zip). .github/workflows/accesskit.yml does this
and publishes the zip as a release asset, which cmake/VexelA11y.cmake
downloads pinned by SHA-256, so building VexelUI needs no Rust.

Usage:
    build_accesskit.py --out DIR --target TRIPLE [--target TRIPLE ...]
    build_accesskit.py --zip ARCHIVE.zip --merge DIR [--merge DIR ...]
"""

import argparse
import hashlib
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zipfile

ACCESSKIT_C_VERSION = "0.24.0"
ACCESSKIT_C_URL = (
    "https://github.com/AccessKit/accesskit-c/releases/download/"
    f"{ACCESSKIT_C_VERSION}/accesskit-c-{ACCESSKIT_C_VERSION}.zip"
)
ACCESSKIT_C_SHA256 = "648da01c966ad94aef91d15b3af3ffb1f988c137368608b441e3ca4e949cc186"

# Crates patched by patches/<name>-<version>.patch; versions are the ones
# accesskit-c's Cargo.lock pins.
PATCHED_CRATES = {
    "accesskit_windows": "0.35.3",
    "accesskit_atspi_common": "0.21.2",
    "accesskit_unix": "0.24.2",
}

# Rust target -> directory in the archive, and the library file name.
TARGETS = {
    "x86_64-unknown-linux-gnu": ("linux/x86_64/static", "libaccesskit.a"),
    "i686-unknown-linux-gnu": ("linux/x86/static", "libaccesskit.a"),
    "x86_64-pc-windows-msvc": ("windows/x86_64/msvc/static", "accesskit.lib"),
    "i686-pc-windows-msvc": ("windows/x86/msvc/static", "accesskit.lib"),
    "aarch64-pc-windows-msvc": ("windows/arm64/msvc/static", "accesskit.lib"),
    "x86_64-pc-windows-gnu": ("windows/x86_64/mingw/static", "libaccesskit.a"),
    "i686-pc-windows-gnu": ("windows/x86/mingw/static", "libaccesskit.a"),
}

HERE = pathlib.Path(__file__).resolve().parent


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def download(url, dest, expected):
    print(f"download {url}", flush=True)
    request = urllib.request.Request(url, headers={"User-Agent": "vexelui-accesskit-build"})
    with urllib.request.urlopen(request) as response, open(dest, "wb") as f:
        shutil.copyfileobj(response, f)
    actual = sha256(dest)
    if actual != expected:
        sys.exit(f"{url}: SHA-256 {actual}, expected {expected}")


def lock_checksums(lock_text):
    """name -> {version: checksum} from a Cargo.lock."""
    out = {}
    for block in lock_text.split("[[package]]"):
        name = re.search(r'^name = "([^"]+)"', block, re.M)
        version = re.search(r'^version = "([^"]+)"', block, re.M)
        checksum = re.search(r'^checksum = "([^"]+)"', block, re.M)
        if name and version and checksum:
            out.setdefault(name.group(1), {})[version.group(1)] = checksum.group(1)
    return out


def prepare(work):
    """Unpacks accesskit-c and the patched crates under work; returns the accesskit-c dir."""
    archive = work / "accesskit-c.zip"
    download(ACCESSKIT_C_URL, archive, ACCESSKIT_C_SHA256)
    with zipfile.ZipFile(archive) as z:
        z.extractall(work)
    source = next(p for p in work.iterdir() if p.is_dir() and (p / "Cargo.toml").exists())
    shutil.rmtree(source / "lib", ignore_errors=True)  # upstream's prebuilt libraries

    checksums = lock_checksums((source / "Cargo.lock").read_text(encoding="utf-8"))
    patch_lines = ["", "[patch.crates-io]"]
    for name, version in PATCHED_CRATES.items():
        expected = checksums.get(name, {}).get(version)
        if expected is None:
            sys.exit(f"{name} {version} is not in accesskit-c {ACCESSKIT_C_VERSION}'s Cargo.lock")
        crate = work / f"{name}-{version}.crate"
        download(f"https://crates.io/api/v1/crates/{name}/{version}/download", crate, expected)
        with tarfile.open(crate) as t:
            t.extractall(work, filter="data")
        crate_dir = work / f"{name}-{version}"
        patch = HERE / "patches" / f"{name}-{version}.patch"
        print(f"apply {patch.name}", flush=True)
        subprocess.run(["git", "apply", "--whitespace=nowarn", str(patch)], cwd=crate_dir, check=True)
        patch_lines.append(f'{name} = {{ path = "{crate_dir.as_posix()}" }}')
    with open(source / "Cargo.toml", "a", encoding="utf-8") as f:
        f.write("\n".join(patch_lines) + "\n")
    return source


def build(args):
    out = pathlib.Path(args.out).resolve()
    with tempfile.TemporaryDirectory(prefix="vexel-accesskit-") as tmp:
        work = pathlib.Path(tmp)
        source = prepare(work)
        (out / "include").mkdir(parents=True, exist_ok=True)
        shutil.copy2(source / "include" / "accesskit.h", out / "include" / "accesskit.h")
        for name in ("LICENSE-APACHE", "LICENSE-MIT", "LICENSE.chromium", "AUTHORS"):
            if (source / name).exists():
                shutil.copy2(source / name, out / name)
        env = dict(os.environ)
        env["CARGO_PROFILE_RELEASE_DEBUG"] = "false"  # smaller download; the linker drops it anyway
        env["CARGO_TARGET_DIR"] = str(work / "target")
        for target in args.target:
            if target not in TARGETS:
                sys.exit(f"unknown target {target}; known: {', '.join(TARGETS)}")
            print(f"build {target}", flush=True)
            subprocess.run(["cargo", "build", "--release", "--lib", "--target", target], cwd=source, env=env,
                           check=True)
            subdir, filename = TARGETS[target]
            built = work / "target" / target / "release" / filename
            dest = out / "lib" / subdir
            dest.mkdir(parents=True, exist_ok=True)
            shutil.copy2(built, dest / filename)
            print(f"  {dest / filename}: {built.stat().st_size // 1024} KB", flush=True)


def merge(args):
    archive = pathlib.Path(args.zip).resolve()
    root = archive.stem  # accesskit-c-<version>-vexel.<n>/
    files = {}
    for directory in args.merge:
        base = pathlib.Path(directory).resolve()
        for path in sorted(base.rglob("*")):
            if path.is_file():
                files[path.relative_to(base).as_posix()] = path
    files["PATCHES.md"] = HERE / "README.md"
    for patch in sorted((HERE / "patches").glob("*.patch")):
        files[f"patches/{patch.name}"] = patch
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name in sorted(files):
            info = zipfile.ZipInfo(f"{root}/{name}", date_time=(2026, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            z.writestr(info, files[name].read_bytes())
    print(f"{archive}: {archive.stat().st_size // 1024} KB, SHA-256 {sha256(archive)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", help="output directory for --target builds")
    parser.add_argument("--target", action="append", default=[], help="Rust target triple (repeatable)")
    parser.add_argument("--zip", help="write a release archive from --merge directories")
    parser.add_argument("--merge", action="append", default=[], help="build output directory (repeatable)")
    args = parser.parse_args()
    if args.zip:
        merge(args)
    elif args.out and args.target:
        build(args)
    else:
        parser.error("give --out and --target, or --zip and --merge")


if __name__ == "__main__":
    main()
