#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The launcher's socket diagnostic (net_probe.h) against the host's loopback:
# UDP and TCP round trips, plus the telemetry-only outbound stage. Needs no
# network beyond loopback and never touches a remote host.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
bin=$(mktemp /tmp/net-probe.XXXXXX)
trap 'rm -f "$bin"' EXIT
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror "$here/net-probe-test.cpp" -o "$bin"
"$bin"
