#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# The desktop_demo example (Phase 5) used like a person would, on a private
# X server and AT-SPI bus:
#   x11_session.sh wm sh atspi_session.sh sh desktop_demo_x11.sh <desktop_demo> <desktop_demo_x11.py>
# A private HOME holds the files the dialogs show; the dialogs are zenity's.
set -u
demo="$1"
check="$2"
[ -x "$demo" ] || { echo "FAIL  $demo is not built (cmake --build ... --target desktop_demo)"; exit 1; }
py=""
for p in python3 python3.12 /usr/bin/python3 /usr/bin/python3.12; do
    if "$p" -I -c 'import pyatspi' 2>/dev/null; then py="$p"; break; fi
done
[ -n "$py" ] || { echo "SKIP  no python3 with pyatspi (sudo apt install python3-pyatspi)"; exit 77; }
for tool in zenity gedit; do
    command -v "$tool" >/dev/null 2>&1 || { echo "SKIP  $tool not installed (sudo apt install zenity gedit)"; exit 77; }
done

home="$(mktemp -d)"
mkdir -p "$home/pick me"
for f in a.txt b.txt existing.txt picture.png; do echo vexel > "$home/$f"; done
export HOME="$home"
export VEXEL_WINDOW_BACKEND=x11
export VEXEL_DIALOG_BACKEND=zenity
export GTK_A11Y=atspi
export NO_AT_BRIDGE=0

"$demo" --no-tray &
pid=$!
"$py" -I "$check" "$pid"
rc=$?
kill "$pid" 2>/dev/null
wait "$pid" 2>/dev/null
pkill -P $$ zenity 2>/dev/null
rm -rf "$home"
exit $rc
