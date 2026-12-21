#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the offline dsound.dll ordinal and d3d9.dll PIX route test under ASan and UBSan,
# then the dsound ring and engine-state tests that share the module.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-dx-dsound-routes.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  "$here/x86-dx-dsound-routes.cpp" "$here/../x86_host.cpp" -o "$tmp/x86-dx-dsound-routes"
"$tmp/x86-dx-dsound-routes"
bash "$here/../../uwph/dsound/ring-test.sh"
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror "$here/../../uwph/dsound/engine-state-test.cpp" -o "$tmp/engine-state-test"
"$tmp/engine-state-test"
