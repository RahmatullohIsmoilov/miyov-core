#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# Runs a test under a private IBus daemon with the libpinyin engine, inside
# the private X server of x11_session.sh (its own D-Bus session too), so the
# IBus of your desktop session is never used or reconfigured.
#   x11_session.sh nowm sh ibus_session.sh <test> [args]
# Exits 77 (skipped) when ibus or ibus-libpinyin is not installed.
set -u
command -v ibus-daemon >/dev/null 2>&1 || { echo "SKIP  ibus not installed (sudo apt install ibus ibus-libpinyin)"; exit 77; }
command -v dbus-run-session >/dev/null 2>&1 || { echo "SKIP  dbus-run-session missing"; exit 77; }
engine=""
for dir in /usr/libexec /usr/lib/ibus /usr/lib/x86_64-linux-gnu/ibus; do
    [ -x "$dir/ibus-engine-libpinyin" ] && engine=1
done
[ -n "$engine" ] || { echo "SKIP  ibus-libpinyin not installed"; exit 77; }

exec dbus-run-session -- sh -c '
    export IBUS_ADDRESS_FILE="$XDG_RUNTIME_DIR/ibus-address"
    export XDG_CONFIG_HOME="$XDG_RUNTIME_DIR/config"
    export GSETTINGS_BACKEND=memory
    # With its own panel (ibus-ui-gtk3), which draws the candidate popup.
    ibus-daemon --xim --replace --daemonize --verbose >/dev/null 2>&1
    # Let the panel start first: it applies the default engine list when it
    # connects, which would replace an engine chosen before that.
    i=0
    until ibus engine >/dev/null 2>&1 || [ $i -ge 50 ]; do sleep 0.1; i=$((i + 1)); done
    sleep 2
    # "ibus engine NAME" can return 1 even when it worked: check by reading back.
    i=0
    until [ "$(ibus engine 2>/dev/null)" = libpinyin ] || [ $i -ge 50 ]; do
        ibus engine libpinyin >/dev/null 2>&1
        sleep 0.2
        i=$((i + 1))
    done
    [ "$(ibus engine 2>/dev/null)" = libpinyin ] || { echo "FAIL  could not select the libpinyin engine"; exit 1; }
    echo "NOTE  private ibus-daemon with engine $(ibus engine)"
    sleep 0.5
    XMODIFIERS=@im=ibus "$@"
    rc=$?
    ibus exit >/dev/null 2>&1
    exit $rc
' sh "$@"
