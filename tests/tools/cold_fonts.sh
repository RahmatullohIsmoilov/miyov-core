#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# Drops every installed font file from the page cache (as on a freshly booted
# machine), then runs the command. GNU dd's iflag=nocache with count=0 asks
# the kernel to drop the whole file's cached pages; no privileges needed.
set -eu
fc-list --format '%{file}\n' | while IFS= read -r f; do
    dd if="$f" iflag=nocache count=0 status=none 2>/dev/null || true
done
exec "$@"
