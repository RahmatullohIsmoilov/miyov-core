#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# Runs a test on a private D-Bus session with its own AT-SPI bus and
# registry, with accessibility switched on (as a screen reader would), so
# the test never talks to your desktop's accessibility bus. The session bus
# has no service activation (tests/tools/dbus-session.conf), so desktop
# services installed on the machine (xdg-desktop-portal, gvfs, the GNOME
# keyring) never start inside the test and hold up the programs it runs.
#   atspi_session.sh <test> [args...]
# Exits 77 (skipped) when at-spi2-core or dbus-run-session is missing.
set -u
launcher=""
for p in /usr/libexec/at-spi-bus-launcher /usr/lib/at-spi2-core/at-spi-bus-launcher \
         /usr/lib/x86_64-linux-gnu/at-spi-bus-launcher; do
    [ -x "$p" ] && launcher="$p" && break
done
if [ -z "$launcher" ] || ! command -v dbus-run-session >/dev/null 2>&1 || ! command -v gdbus >/dev/null 2>&1; then
    echo "SKIP  at-spi2-core, dbus-run-session or gdbus not installed"
    exit 77
fi
export VEXEL_ATSPI_LAUNCHER="$launcher"
config="$(cd "$(dirname "$0")/../tools" && pwd)/dbus-session.conf"
[ -f "$config" ] || { echo "FAIL  $config is missing"; exit 1; }
exec dbus-run-session --config-file="$config" -- sh -c '
    "$VEXEL_ATSPI_LAUNCHER" --launch-immediately >/dev/null 2>&1 &
    launcher_pid=$!
    i=0
    until gdbus call --session --dest org.a11y.Bus --object-path /org/a11y/bus \
            --method org.a11y.Bus.GetAddress >/dev/null 2>&1; do
        i=$((i + 1))
        [ $i -gt 50 ] && { echo "FAIL  AT-SPI bus did not start"; exit 1; }
        sleep 0.1
    done
    gdbus call --session --dest org.a11y.Bus --object-path /org/a11y/bus \
        --method org.freedesktop.DBus.Properties.Set org.a11y.Status IsEnabled "<true>" >/dev/null
    "$@"
    rc=$?
    kill $launcher_pid 2>/dev/null
    exit $rc
' sh "$@"
