#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# Runs a Wayland native test under its own headless compositor.
#   wayland_session.sh sway <test>        two outputs: scale 1 and 1.5
#   wayland_session.sh weston <scale> <test>
# Exits 77 (skipped) when the compositor is not installed.
set -u
mode="$1"
shift
runtime="$(mktemp -d)"
chmod 700 "$runtime"
export XDG_RUNTIME_DIR="$runtime"
export VEXEL_TEST_PRIVATE_DISPLAY=1
unset DISPLAY WAYLAND_DISPLAY SWAYSOCK
pid=""
cleanup() {
    [ -n "$pid" ] && kill "$pid" 2>/dev/null
    wait 2>/dev/null
    rm -rf "$runtime"
}
trap cleanup EXIT

wait_for() {
    i=0
    while [ ! -S "$1" ] && [ $i -lt 100 ]; do
        sleep 0.1
        i=$((i + 1))
    done
    [ -S "$1" ]
}

case "$mode" in
sway)
    command -v sway >/dev/null 2>&1 && command -v swaymsg >/dev/null 2>&1 && command -v grim >/dev/null 2>&1 || {
        echo "SKIP  sway, swaymsg or grim not installed"
        exit 77
    }
    test="$1"
    cat >"$runtime/sway.cfg" <<'EOF'
output HEADLESS-1 scale 1 pos 0 0 res 2560x1600
output HEADLESS-2 scale 1.5 pos 2560 0 res 2560x1600
for_window [app_id="dev.vexelui.app"] floating enable
default_border none
default_floating_border none
focus_follows_mouse no
xwayland disable
EOF
    WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=2 WLR_LIBINPUT_NO_DEVICES=1 WLR_RENDERER=pixman \
        sway -c "$runtime/sway.cfg" >"$runtime/sway.log" 2>&1 &
    pid=$!
    wait_for "$runtime/wayland-1" || { echo "FAIL  sway did not start"; cat "$runtime/sway.log"; exit 1; }
    sock="$(ls "$runtime"/sway-ipc.*.sock 2>/dev/null | head -n 1)"
    wait_for "$sock" || { echo "FAIL  no sway IPC socket"; exit 1; }
    WAYLAND_DISPLAY=wayland-1 VEXEL_WINDOW_BACKEND=wayland VEXEL_TEST_SWAYSOCK="$sock" "$test"
    ;;
weston)
    command -v weston >/dev/null 2>&1 || { echo "SKIP  weston not installed"; exit 77; }
    scale="$1"
    test="$2"
    weston --backend=headless --socket=wl-test --idle-time=0 --scale="$scale" >"$runtime/weston.log" 2>&1 &
    pid=$!
    wait_for "$runtime/wl-test" || { echo "FAIL  weston did not start"; cat "$runtime/weston.log"; exit 1; }
    WAYLAND_DISPLAY=wl-test VEXEL_WINDOW_BACKEND=wayland VEXEL_TEST_EXPECT_SCALE="$scale" "$test"
    ;;
*)
    echo "usage: $0 sway <test> | weston <scale> <test>"
    exit 2
    ;;
esac
