#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# Runs an X11 native test on its own private X server (Xvfb), never on the
# desktop you are logged in to: the test's synthetic clicks, window moves and
# Xft.dpi/XSETTINGS changes stay inside that server.
#   x11_session.sh wm <test> [args]     with a window manager (openbox, or
#                                       the command in MIYOV_TEST_X11_WM)
#   x11_session.sh nowm <test> [args]   with no window manager at all
# Exits 77 (skipped) when Xvfb or the window manager is not installed.
#
# To try the test against another window manager:
#   MIYOV_TEST_X11_WM="mutter --x11 --replace" ctest --preset linux-native
#   MIYOV_TEST_X11_WM="kwin_x11 --replace"     ctest --preset linux-native
#   MIYOV_TEST_X11_WM="xfwm4 --replace"        ctest --preset linux-native
set -u
mode="$1"
shift

command -v Xvfb >/dev/null 2>&1 || {
    echo "SKIP  Xvfb not installed (sudo apt install xvfb)"
    exit 77
}
wm="${MIYOV_TEST_X11_WM:-openbox}"
if [ "$mode" = wm ]; then
    wm_bin="${wm%% *}"
    command -v "$wm_bin" >/dev/null 2>&1 || {
        echo "SKIP  window manager '$wm_bin' not installed (sudo apt install openbox)"
        exit 77
    }
fi

tmp="$(mktemp -d)"
chmod 700 "$tmp"
xpid=""
wpid=""
cleanup() {
    [ -n "$wpid" ] && kill "$wpid" 2>/dev/null
    [ -n "$xpid" ] && kill "$xpid" 2>/dev/null
    wait 2>/dev/null
    rm -rf "$tmp"
}
trap cleanup EXIT INT TERM

# Xvfb picks a free display number and writes it to fd 3.
Xvfb -displayfd 3 -screen 0 1920x1080x24 -nolisten tcp -noreset 3>"$tmp/display" >"$tmp/xvfb.log" 2>&1 &
xpid=$!
i=0
while [ ! -s "$tmp/display" ] && [ $i -lt 100 ]; do
    sleep 0.1
    i=$((i + 1))
done
[ -s "$tmp/display" ] || { echo "FAIL  Xvfb did not start"; cat "$tmp/xvfb.log"; exit 1; }

# Nothing from the logged-in session reaches the test.
unset WAYLAND_DISPLAY SWAYSOCK XDG_SESSION_TYPE XDG_CURRENT_DESKTOP DESKTOP_SESSION GDK_SCALE QT_SCALE_FACTOR
DISPLAY=":$(head -n 1 "$tmp/display")"
export DISPLAY
export XDG_RUNTIME_DIR="$tmp"
export MIYOV_TEST_PRIVATE_DISPLAY=1
echo "NOTE  private X server $DISPLAY (Xvfb 1920x1080)"

if [ "$mode" = wm ]; then
    if command -v dbus-run-session >/dev/null 2>&1; then
        dbus-run-session -- sh -c "exec $wm" >"$tmp/wm.log" 2>&1 &
    else
        sh -c "exec $wm" >"$tmp/wm.log" 2>&1 &
    fi
    wpid=$!
    echo "NOTE  window manager: $wm"
    # The test waits until a WM owns WM_S0 (and fails if none does).
    export MIYOV_TEST_EXPECT_WM=1
fi

"$@"
rc=$?
if [ $rc -ne 0 ] && [ $rc -ne 77 ] && [ -n "$wpid" ] && [ -s "$tmp/wm.log" ]; then
    echo "---- window manager log ----"
    tail -n 20 "$tmp/wm.log"
fi
exit $rc
