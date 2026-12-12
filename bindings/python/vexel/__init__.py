# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
"""VexelUI, Framework mode (Layer 2) -- Phase 0 skeleton.

The declarative Framework-mode API arrives in Phase 4. For Library mode
(caller-owned loop), ``import vexel.core``.
"""

from ._vexel import api_version, api_version_string  # noqa: F401
from . import core  # noqa: F401

__version__ = api_version_string()
__all__ = ["api_version", "api_version_string", "core"]
