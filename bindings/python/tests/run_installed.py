# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""Runs the Python tests against the installed miyov-ui wheel, each in its own
process, the way ctest runs them against a build folder.

Usage: python -I run_installed.py
"""

import os
import pathlib
import subprocess
import sys
import sysconfig

TESTS = ("test_bindings.py", "test_library.py", "test_desktop.py", "test_phase6.py", "test_examples.py", "test_docs.py",
         "test_package.py")

SKIPPED = 77


def main() -> int:
    here = pathlib.Path(__file__).resolve().parent
    package_dir = sysconfig.get_path("platlib")
    if not (pathlib.Path(package_dir) / "miyov").is_dir():
        print(f"miyov-ui is not installed in {package_dir}")
        return 1
    failed = []
    for name in TESTS:
        result = subprocess.run([sys.executable, "-I", str(here / name), package_dir],
                                env=dict(os.environ, MIYOV_LEAK_WARNINGS="1"), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
        output = result.stdout.decode("utf-8", "replace")
        ok = result.returncode in (0, SKIPPED) and "nanobind: leaked" not in output
        print(f"{'ok  ' if ok else 'FAIL'} {name} (exit code {result.returncode})", flush=True)
        if not ok:
            sys.stdout.buffer.write(result.stdout)
            sys.stdout.flush()
            failed.append(name)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
