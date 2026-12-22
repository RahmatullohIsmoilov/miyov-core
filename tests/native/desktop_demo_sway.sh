#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# The desktop_demo's tray icon and notifications against real hosts, on a
# private headless sway with waybar (StatusNotifierItem tray) and mako
# (freedesktop notifications), on the private AT-SPI bus:
#   atspi_session.sh sh desktop_demo_sway.sh <desktop_demo> <desktop_demo_sway.py> <vpointer_wayland>
set -u
demo="$1"
check="$2"
export MIYOV_VPOINTER="$3"
[ -x "$MIYOV_VPOINTER" ] || { echo "FAIL  $MIYOV_VPOINTER is not built"; exit 1; }
[ -x "$demo" ] || { echo "FAIL  $demo is not built (cmake --build ... --target desktop_demo)"; exit 1; }
for tool in sway swaymsg grim waybar mako makoctl; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "SKIP  $tool not installed (sudo apt install sway grim waybar mako-notifier)"
        exit 77
    }
done
py=""
for p in python3 python3.12 /usr/bin/python3 /usr/bin/python3.12; do
    if "$p" -I -c 'import pyatspi' 2>/dev/null; then py="$p"; break; fi
done
[ -n "$py" ] || { echo "SKIP  no python3 with pyatspi (sudo apt install python3-pyatspi)"; exit 77; }

runtime="$(mktemp -d)"
chmod 700 "$runtime"
export XDG_RUNTIME_DIR="$runtime"
unset DISPLAY WAYLAND_DISPLAY SWAYSOCK
spid=""
dpid=""
cleanup() {
    [ -n "$dpid" ] && kill "$dpid" 2>/dev/null
    pkill -P $$ waybar 2>/dev/null
    pkill -P $$ mako 2>/dev/null
    [ -n "$spid" ] && kill "$spid" 2>/dev/null
    wait 2>/dev/null
    rm -rf "$runtime"
}
trap cleanup EXIT

# The tray sits in a waybar at the top of a single 1280x800 output.
cat >"$runtime/waybar.json" <<'JSON'
{ "layer": "top", "position": "top", "height": 32, "modules-left": [], "modules-right": ["tray"],
  "tray": { "icon-size": 24, "spacing": 8 } }
JSON
cat >"$runtime/sway.cfg" <<'CFG'
output HEADLESS-1 scale 1 pos 0 0 res 1280x800
default_border none
focus_follows_mouse no
xwayland disable
CFG
WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_LIBINPUT_NO_DEVICES=1 WLR_RENDERER=pixman \
    sway -c "$runtime/sway.cfg" >"$runtime/sway.log" 2>&1 &
spid=$!
i=0
while [ ! -S "$runtime/wayland-1" ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
[ -S "$runtime/wayland-1" ] || { echo "FAIL  sway did not start"; cat "$runtime/sway.log"; exit 1; }
export WAYLAND_DISPLAY=wayland-1
SWAYSOCK="$(ls "$runtime"/sway-ipc.*.sock 2>/dev/null | head -n 1)"
export SWAYSOCK
export MIYOV_WINDOW_BACKEND=wayland

waybar -c "$runtime/waybar.json" >"$runtime/waybar.log" 2>&1 &
mako >"$runtime/mako.log" 2>&1 &
# waybar's tray registers org.kde.StatusNotifierWatcher and a host; mako
# owns org.freedesktop.Notifications. Allow 20 s: a first start of GTK on a
# busy machine is slow.
tray_up() {
    gdbus call --session --dest org.kde.StatusNotifierWatcher --object-path /StatusNotifierWatcher \
        --method org.freedesktop.DBus.Properties.Get org.kde.StatusNotifierWatcher \
        IsStatusNotifierHostRegistered 2>/dev/null | grep -q true
}
i=0
until tray_up && makoctl list >/dev/null 2>&1; do
    i=$((i + 1))
    if [ $i -gt 200 ]; then
        tray_up || echo "FAIL  waybar's tray did not register a StatusNotifierItem host in 20 s"
        makoctl list >/dev/null 2>&1 || echo "FAIL  mako did not start in 20 s"
        echo "---- waybar log ----"; tail -n 30 "$runtime/waybar.log"
        echo "---- mako log ----"; tail -n 30 "$runtime/mako.log"
        exit 1
    fi
    sleep 0.1
done

"$demo" --require-tray >"$runtime/demo.log" 2>&1 &
dpid=$!
"$py" -I "$check" "$dpid"
rc=$?
if [ $rc -eq 0 ]; then
    wait "$dpid"
    code=$?
    dpid=""
    if [ $code -eq 0 ]; then
        echo "PASS  the demo exited with code 0"
    else
        echo "FAIL  the demo exited with code $code"
        rc=1
    fi
fi
if [ $rc -ne 0 ]; then
    echo "---- demo log ----"; cat "$runtime/demo.log"
    echo "---- waybar log ----"; tail -n 20 "$runtime/waybar.log"
fi
exit $rc
