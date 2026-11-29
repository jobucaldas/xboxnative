#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline tests for the Epic/GOG/Amazon store clients and the LAN pairing page
# (scripted HTTP fakes plus real loopback sockets).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
bin=$(mktemp /tmp/multi-store-test.XXXXXX)
trap 'rm -f "$bin"' EXIT
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -pthread "$here/multi-store-test.cpp" -o "$bin"
"$bin"
