#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# docs/checklists/phase-6.md step 7, Python hot reload on a real window, on
# a private X server and AT-SPI bus:
#   x11_session.sh nowm sh atspi_session.sh sh hot_reload_x11.sh \
#       <python with miyov> <PYTHONPATH of the build> hot_reload_check.py
# The check script (it needs pyatspi, which may live in another Python)
# starts `python -m miyov.reload ui.py`, edits ui.py and reads the window.
set -u
python="$1"
pythonpath="$2"
check="$3"
py=""
for p in python3 python3.12 /usr/bin/python3 /usr/bin/python3.12; do
    if "$p" -I -c 'import pyatspi' 2>/dev/null; then py="$p"; break; fi
done
[ -n "$py" ] || { echo "SKIP  no python3 with pyatspi (sudo apt install python3-pyatspi)"; exit 77; }
exec "$py" -I "$check" "$python" "$pythonpath"
