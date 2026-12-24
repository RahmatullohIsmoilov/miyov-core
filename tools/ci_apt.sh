#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# CI: installs Ubuntu packages. The mirror sometimes stops in the middle of a
# download, which would hold up a job for hours, so downloads get a time limit
# and are tried again; apt goes on where the last attempt stopped. Sometimes
# GitHub's own mirror stays slow, so the third attempt leaves it out and the
# next ones in the runner's list take over. These can be slow as well, hence
# ten attempts.
#
# Usage: tools/ci_apt.sh [--no-install-recommends] <package>...
set -eu
# Not needed, and its server is often slow.
sudo rm -f /etc/apt/sources.list.d/microsoft-prod.list /etc/apt/sources.list.d/microsoft-prod.sources

again() {
    for attempt in 1 2 3 4 5 6 7 8 9 10; do
        if sudo timeout --kill-after=10 120 "$@" -o Acquire::Retries=3 -o Acquire::http::Timeout=20; then
            return 0
        fi
        echo "attempt $attempt did not finish: $*"
        if [ "$attempt" = 2 ] && [ -f /etc/apt/apt-mirrors.txt ]; then
            sudo sed -i '/azure/d' /etc/apt/apt-mirrors.txt
        fi
        sleep 5
    done
    return 1
}

again apt-get update
again apt-get install -y --download-only "$@"
sudo apt-get install -y "$@"
