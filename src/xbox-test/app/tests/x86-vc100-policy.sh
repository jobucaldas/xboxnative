#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline check of the VC++ 2010 donor routing policy and the donor build list; needs no donor DLLs.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-vc100-policy.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
dry=$(bash "$root/src/tools/build-wine-donors.sh" --dry-run "$tmp/out")
grep -q 'runtime-x86=msvcr100 msvcp100 ' <<<"$dry" || { echo "x86-vc100-policy: dry-run does not list msvcr100 msvcp100 first in runtime-x86" >&2; exit 1; }
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  "$here/x86-vc100-policy.cpp" -o "$tmp/x86-vc100-policy"
"$tmp/x86-vc100-policy"
