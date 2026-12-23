#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""Checks finished miyov-ui wheels: under 5 MB each, no Python dependencies,
type hints and license texts included, and on Linux no bundled libraries and
no other library needed than the C and C++ runtime.

Usage: check_wheels.py <folder>
"""

import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

MAX_BYTES = 5_000_000
REQUIRED = ("miyov/__init__.py", "miyov/core.py", "miyov/py.typed", "miyov/THIRD_PARTY_LICENSES.txt",
            "miyov/package/__init__.py", "miyov/package/templates/control")
LINUX_RUNTIME = re.compile(
    r"(libc|libm|libdl|libpthread|librt|libgcc_s|libstdc\+\+|ld-linux-x86-64)\.so\.\d+")


def linux_needs(wheel: zipfile.ZipFile, module: str) -> list[str]:
    with tempfile.TemporaryDirectory() as tmp:
        path = wheel.extract(module, tmp)
        out = subprocess.run(["readelf", "-d", path], check=True, capture_output=True, text=True).stdout
    return re.findall(r"\(NEEDED\).*\[(.+)\]", out)


def check(path: pathlib.Path) -> list[str]:
    problems = []
    size = path.stat().st_size
    if size >= MAX_BYTES:
        problems.append(f"{size} bytes, the limit is {MAX_BYTES}")
    with zipfile.ZipFile(path) as wheel:
        names = wheel.namelist()
        problems += [f"{name} is missing" for name in REQUIRED if name not in names]
        metadata = next(n for n in names if n.endswith(".dist-info/METADATA"))
        problems += re.findall(r"^Requires-Dist: .*", wheel.read(metadata).decode("utf-8"), re.M)
        if "win" in path.name and "miyov/package/launcher.exe" not in names:
            problems.append("miyov/package/launcher.exe is missing")
        if "linux" in path.name:
            if "manylinux" not in path.name:
                problems.append("not a manylinux wheel")
            modules = [n for n in names if ".so" in n]
            if len(modules) != 1:
                problems.append(f"more than one library: {modules}")
            if shutil.which("readelf"):
                for module in modules:
                    problems += [f"{module} needs {lib}" for lib in linux_needs(wheel, module)
                                 if not LINUX_RUNTIME.fullmatch(lib)]
    print(f"{'FAIL' if problems else 'ok  '} {path.name}: {size / 1e6:.2f} MB")
    for problem in problems:
        print(f"     {problem}")
    return problems


def main() -> int:
    wheels = sorted(pathlib.Path(sys.argv[1]).glob("*.whl"))
    if not wheels:
        print("no wheels found")
        return 1
    return 1 if any([check(w) for w in wheels]) else 0


if __name__ == "__main__":
    sys.exit(main())
