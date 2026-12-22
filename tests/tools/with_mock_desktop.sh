#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# Run a command with fake desktop services (mock_desktop: a tray host, a
# notification server and the file chooser portal) on the session bus.
# Meant to run inside dbus-run-session, which gives a private bus.
#
# usage: with_mock_desktop.sh MOCK_DESKTOP COMMAND [ARGS...]
set -u
mock="$1"
shift
log="$(mktemp)"
fifo="$(mktemp -u)"
mkfifo "$fifo"
# mock_desktop runs until its stdin closes: hold a FIFO open for it.
"$mock" <"$fifo" >"$log" 2>&1 &
pid=$!
exec 3>"$fifo"
rm -f "$fifo"
i=0
while ! grep -q '^ready' "$log"; do
    i=$((i + 1))
    if [ "$i" -gt 100 ] || ! kill -0 "$pid" 2>/dev/null; then
        echo "with_mock_desktop: mock_desktop did not start" >&2
        cat "$log" >&2
        kill "$pid" 2>/dev/null
        rm -f "$log"
        exit 1
    fi
    sleep 0.1
done
"$@"
status=$?
exec 3>&-
wait "$pid" 2>/dev/null
echo "--- mock_desktop log"
cat "$log"
rm -f "$log"
exit "$status"
