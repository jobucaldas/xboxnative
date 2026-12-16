#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# pc-ui-session.sh: build and run the SDL-free offline PC UI session test
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
app="$(cd "$here/.." && pwd)"
root="$(cd "$app/../../.." && pwd)"
assets="$root/out/ui-assets"

[[ -f $assets/stb_truetype.h && -f $assets/selawk.ttf && -f $assets/selawksb.ttf && -f $assets/selawkb.ttf ]] ||
  bash "$root/src/tools/fetch-ui-assets.sh" "$assets"

bin=$(mktemp /tmp/pc-ui-session.XXXXXX)
trap 'rm -f "$bin"' EXIT

"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -I"$assets" -I"$app" "$here/pc-ui-session.cpp" -o "$bin"
"$bin" "$assets"
