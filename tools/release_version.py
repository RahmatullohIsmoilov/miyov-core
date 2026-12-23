#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""Checks that a release tag and the version in pyproject.toml agree, so that
nobody publishes 0.1.0b1 under the tag v0.1.0-beta.2.

Usage: release_version.py <tag>
"""

import pathlib
import re
import sys
import tomllib


def python_version(tag: str) -> str:
    """v0.1.0-beta.2 is 0.1.0b2 in Python's spelling."""
    found = re.fullmatch(r"v(\d+\.\d+\.\d+)(?:-(alpha|beta|rc)\.(\d+))?", tag)
    if found is None:
        raise SystemExit(f"{tag}: write a tag as v0.1.0, or v0.1.0-alpha.1, -beta.1, -rc.1")
    if found[2] is None:
        return found[1]
    return found[1] + {"alpha": "a", "beta": "b", "rc": "rc"}[found[2]] + found[3]


def main() -> int:
    wanted = python_version(sys.argv[1])
    file = pathlib.Path(__file__).resolve().parents[1] / "pyproject.toml"
    version = tomllib.loads(file.read_text(encoding="utf-8"))["project"]["version"]
    if version != wanted:
        print(f"the tag {sys.argv[1]} needs version = \"{wanted}\" in pyproject.toml, which says \"{version}\"")
        return 1
    print(f"{sys.argv[1]} is version {version}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
