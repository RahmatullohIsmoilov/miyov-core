#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# The widget_gallery example (Framework mode, all 12 widgets) read and
# operated like Orca does, on a private X server and AT-SPI bus:
#   x11_session.sh nowm sh atspi_session.sh sh gallery_atspi.sh <widget_gallery> <gallery_atspi_check.py>
# Starts the gallery, runs the pyatspi client (which ends by pressing the
# window's Close button), then checks the gallery exited cleanly.
set -u
gallery="$1"
check="$2"
shift 2 # the rest goes to the check script (e.g. --pinyin)
[ -x "$gallery" ] || { echo "FAIL  $gallery is not built (cmake --build ... --target widget_gallery)"; exit 1; }
py=""
for p in python3 python3.12 /usr/bin/python3 /usr/bin/python3.12; do
    if "$p" -I -c 'import pyatspi' 2>/dev/null; then py="$p"; break; fi
done
[ -n "$py" ] || { echo "SKIP  no python3 with pyatspi (sudo apt install python3-pyatspi)"; exit 77; }

"$gallery" --chrome linux &
pid=$!
"$py" -I "$check" "$pid" "$@"
rc=$?
i=0
while kill -0 "$pid" 2>/dev/null && [ $i -lt 50 ]; do
    sleep 0.1
    i=$((i + 1))
done
if kill -0 "$pid" 2>/dev/null; then
    echo "FAIL  the gallery is still running after Close"
    kill "$pid" 2>/dev/null
    wait "$pid" 2>/dev/null
    exit 1
fi
wait "$pid"
gallery_rc=$?
if [ "$gallery_rc" -eq 0 ]; then
    echo "PASS  the gallery exited cleanly after Close (exit 0)"
else
    echo "FAIL  the gallery exited with $gallery_rc"
    [ "$rc" -ne 0 ] || rc=1
fi
exit $rc
