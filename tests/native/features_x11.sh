#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# docs/checklists/phase-6.md on the real app_features_gallery, on a private
# X server, AT-SPI bus and session bus with mock desktop services:
#   x11_session.sh wm sh atspi_session.sh sh with_mock_desktop.sh <mock_desktop> \
#       sh features_x11.sh <app_features_gallery> <features_check_x11.py>
#
# The desktop's accent color and "reduce animation" come from the mock
# Settings portal (the check script changes them there), the print dialog
# from the mock Print portal, and the printer is a fake CUPS: `lpstat`
# lists "miyov-test-pdf" and `lp` copies the PDF it is given into a folder
# the check script reads. Nothing reaches a real printer or your desktop.
set -u
gallery="$1"
check="$2"
shift 2
here="$(cd "$(dirname "$0")" && pwd)"
fake="$(mktemp -d)"
trap 'rm -rf "$fake"' EXIT
mkdir -p "$fake/bin" "$fake/printed"
cat >"$fake/bin/lpstat" <<'EOF'
#!/bin/sh
case "$1" in
    -e) echo "miyov-test-pdf" ;;
    -d) echo "system default destination: miyov-test-pdf" ;;
esac
exit 0
EOF
cat >"$fake/bin/lp" <<'EOF'
#!/bin/sh
# The last argument is the file; the rest is logged.
log="$MIYOV_TEST_PRINTED/lp.log"
echo "lp $*" >>"$log"
for last in "$@"; do :; done
n=$(ls "$MIYOV_TEST_PRINTED" | grep -c '\.pdf$')
cp "$last" "$MIYOV_TEST_PRINTED/job$((n + 1)).pdf"
echo "request id is miyov-test-pdf-$((n + 1)) (1 file(s))"
EOF
chmod +x "$fake/bin/lpstat" "$fake/bin/lp"
export PATH="$fake/bin:$PATH"
export MIYOV_TEST_PRINTED="$fake/printed"
# The desktop's settings are the point here: no MIYOV_APPEARANCE=off, and
# printing is on (to the fake CUPS above).
unset MIYOV_APPEARANCE MIYOV_PRINT_BACKEND
sh "$here/gallery_atspi.sh" "$gallery" "$check" "$@"
