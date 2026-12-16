#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Host compiler only: menu state, PE32+ RT_STRING parser, WindowPlacement and
# WindowInfo Win64 layouts carry no Windows dependency
set -euo pipefail
here="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
work="$(mktemp -d "${TMPDIR:-/tmp}/u32c-owned-routes.XXXXXX")"
trap 'rm -rf "$work"' EXIT
out="$work/owned-routes-test"
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -pedantic "$here/owned-routes-test.cpp" -o "$out"
"$out"
