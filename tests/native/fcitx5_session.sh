#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# Runs a test under a private Fcitx 5 with the Pinyin engine, inside the
# private display of x11_session.sh or wayland_session.sh, with its own
# D-Bus session and configuration directory, so the Fcitx/IBus of your
# desktop session is never used or reconfigured.
#   x11_session.sh nowm sh fcitx5_session.sh <test> [args]
# Pinyin is the group's first input method, so it is active from the start
# (no trigger key needed). Exits 77 (skipped) when fcitx5 or its Pinyin
# engine (fcitx5-chinese-addons) is not installed.
set -u
command -v fcitx5 >/dev/null 2>&1 || { echo "SKIP  fcitx5 not installed (sudo apt install fcitx5 fcitx5-chinese-addons)"; exit 77; }
command -v dbus-run-session >/dev/null 2>&1 || { echo "SKIP  dbus-run-session missing"; exit 77; }
found=""
for dir in /usr/lib/x86_64-linux-gnu/fcitx5 /usr/lib/aarch64-linux-gnu/fcitx5 /usr/lib/fcitx5 /usr/lib64/fcitx5; do
    [ -f "$dir/libpinyin.so" ] && found=1
done
[ -n "$found" ] || { echo "SKIP  the Fcitx 5 Pinyin engine is not installed (sudo apt install fcitx5-chinese-addons)"; exit 77; }

exec dbus-run-session -- sh -c '
    config="$(mktemp -d)"
    export XDG_CONFIG_HOME="$config" XDG_DATA_HOME="$config/data" XDG_CACHE_HOME="$config/cache"
    mkdir -p "$config/fcitx5/conf"
    cat > "$config/fcitx5/profile" <<PROFILE
[Groups/0]
Name=Default
Default Layout=us
DefaultIM=pinyin

[Groups/0/Items/0]
Name=pinyin
Layout=

[GroupOrder]
0=Default
PROFILE
    # No cloud lookups, no prediction: the first candidate for nihao must
    # be the same on every machine.
    printf "CloudPinyinEnabled=False\nPredictionEnabled=False\n" > "$config/fcitx5/conf/pinyin.conf"
    # XIM: send the composition to the application (on-the-spot), as IBus
    # does, instead of drawing it inside the candidate popup (the Fcitx 5
    # XIM default).
    printf "UseOnTheSpot=True\n" > "$config/fcitx5/conf/xim.conf"
    fcitx5 --replace --disable=cloudpinyin,notificationitem,kimpanel,clipboard,quickphrase \
        >"$config/fcitx5.log" 2>&1 &
    fcitx_pid=$!
    # Wait for its D-Bus name without D-Bus activation starting a second one.
    if ! gdbus wait --session --timeout 10 org.fcitx.Fcitx5 >/dev/null 2>&1; then
        echo "FAIL  fcitx5 did not start"; cat "$config/fcitx5.log"; kill $fcitx_pid 2>/dev/null; exit 1
    fi
    sleep 1
    echo "NOTE  private fcitx5 $(fcitx5 --version 2>/dev/null) with Pinyin"
    XMODIFIERS=@im=fcitx GTK_IM_MODULE=fcitx QT_IM_MODULE=fcitx "$@"
    rc=$?
    kill $fcitx_pid 2>/dev/null
    wait $fcitx_pid 2>/dev/null
    [ $rc -eq 0 ] || { echo "NOTE  fcitx5 log:"; tail -20 "$config/fcitx5.log"; }
    rm -rf "$config"
    exit $rc
' sh "$@"
