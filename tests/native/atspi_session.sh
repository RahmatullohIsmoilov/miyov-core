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
# The bus launcher names its socket after the X display
# ($XDG_RUNTIME_DIR/at-spi/bus_<display>), replaces any socket already there
# and deletes it on exit. With the desktop's own runtime directory and
# DISPLAY that is the desktop's accessibility bus socket (and the AT_SPI_BUS
# property of its root window), which would leave Orca with no bus. So the
# launcher always gets a runtime directory of its own and no X display;
# clients find its bus through org.a11y.Bus on the private session bus.
# Its settings live in memory (GSETTINGS_BACKEND=memory): IsEnabled is a
# GSettings key, and with no dconf service on the private bus a write to
# dconf would be lost (and with one it would switch on accessibility in
# your own desktop's settings).
private_runtime="$(mktemp -d)"
chmod 700 "$private_runtime"
export VEXEL_ATSPI_RUNTIME="$private_runtime"
trap 'rm -rf "$private_runtime"' EXIT
config="$(cd "$(dirname "$0")/../tools" && pwd)/dbus-session.conf"
[ -f "$config" ] || { echo "FAIL  $config is missing"; exit 1; }
dbus-run-session --config-file="$config" -- sh -c '
    env -u DISPLAY -u WAYLAND_DISPLAY XDG_RUNTIME_DIR="$VEXEL_ATSPI_RUNTIME" GSETTINGS_BACKEND=memory \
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
    # Clients that look at the X display first (libatspi reads the root
    # window property AT_SPI_BUS) could find another bus there, such as the one an
    # input method started; the address in the environment comes first.
    AT_SPI_BUS_ADDRESS="$(gdbus call --session --dest org.a11y.Bus --object-path /org/a11y/bus \
        --method org.a11y.Bus.GetAddress | sed -e "s/^(.//" -e "s/.,)\$//")"
    export AT_SPI_BUS_ADDRESS
    "$@"
    rc=$?
    kill $launcher_pid 2>/dev/null
    exit $rc
' sh "$@"
