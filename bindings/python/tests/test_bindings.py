# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
"""Phase 0 smoke test: the module builds and both entry points import.

Usage: test_bindings.py <build/bindings/python>
"""

import sys

sys.path.insert(0, sys.argv[1])

import vexel  # noqa: E402
import vexel.core as vxc  # noqa: E402

assert vexel.api_version() == vxc.api_version()
assert vexel.__version__ == "0.0.1", vexel.__version__
print("python skeleton: import vexel and vexel.core OK, ABI", vexel.__version__)
