#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline PE layout rules (SectionAlignment > 0x1000, IL-only PE32 CLR assemblies) under ASan and UBSan.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/pe-layout.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined "$here/pe-layout.cpp" -o "$tmp/pe-layout"
"$tmp/pe-layout"
