#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# The text_editor example read like Orca reads it, on a private X server
# and a private AT-SPI bus (never your desktop):
#   x11_session.sh nowm sh atspi_session.sh sh editor_atspi.sh <text_editor> <editor_atspi_check.py>
# Starts the editor, runs the pyatspi client (which also measures the
# editor's idle CPU and wakeups while connected, and closes it through its
# Close button), then checks the editor exited cleanly.
set -u
editor="$1"
check="$2"
[ -x "$editor" ] || { echo "FAIL  $editor is not built (cmake --build ... --target text_editor)"; exit 1; }
py=""
for p in python3 python3.12 /usr/bin/python3; do
    if "$p" -I -c 'import pyatspi' 2>/dev/null; then py="$p"; break; fi
done
[ -n "$py" ] || { echo "SKIP  no python3 with pyatspi (sudo apt install python3-pyatspi)"; exit 77; }

"$editor" --chrome linux &
pid=$!
"$py" -I "$check" "$pid"
rc=$?
# The client pressed Close; give the editor a moment to exit on its own.
i=0
while kill -0 "$pid" 2>/dev/null && [ $i -lt 50 ]; do
    sleep 0.1
    i=$((i + 1))
done
if kill -0 "$pid" 2>/dev/null; then
    echo "FAIL  the editor is still running after Close"
    kill "$pid" 2>/dev/null
    wait "$pid" 2>/dev/null
    exit 1
fi
wait "$pid"
editor_rc=$?
if [ "$editor_rc" -eq 0 ]; then
    echo "PASS  the editor exited cleanly after Close (exit 0)"
else
    echo "FAIL  the editor exited with $editor_rc"
    [ "$rc" -ne 0 ] || rc=1
fi
exit $rc
