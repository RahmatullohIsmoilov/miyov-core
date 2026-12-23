# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""`python -m miyov package`, the same as `miyov package`."""

import sys

from .package import main

if __name__ == "__main__":
    sys.exit(main())
