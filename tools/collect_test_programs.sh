#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# Puts the programs for beta testers, with what they need to know and the
# license texts, into miyov-test-programs-windows.zip or
# miyov-test-programs-linux.tar.gz in the current folder. Releases use it, and
# CI on every pull request, so that a mistake shows before there is a tag.
#
# Usage: tools/collect_test_programs.sh <build folder>
set -eu
build=$1
source=$(dirname "$0")/..
name=miyov-test-programs
programs="hello_window hello_app widget_gallery widget_pack_gallery app_features_gallery desktop_demo"

mkdir "$name"
cp "$source/docs/beta.md" "$source/LICENSE" "$source/NOTICE" "$build/THIRD_PARTY_LICENSES.txt" "$name"
if [ -f "$build/examples/hello_window.exe" ]; then
    for program in $programs; do
        cp "$build/examples/$program.exe" "$name"
    done
    cp "$source/tools/mem_matrix.cmd" "$name"
    7z a "$name-windows.zip" "$name"
    7z l "$name-windows.zip"
else
    for program in $programs; do
        cp "$build/examples/$program" "$name"
        strip "$name/$program"
    done
    tar czf "$name-linux.tar.gz" "$name"
    tar tvzf "$name-linux.tar.gz"
fi
