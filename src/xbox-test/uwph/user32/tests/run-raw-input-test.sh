#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Host compiler only: RawInput registration, target resolution, packet ring
# and Win64 ABI layouts carry no Windows dependency.
set -euo pipefail
here="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
work="$(mktemp -d "${TMPDIR:-/tmp}/u32c-raw-input.XXXXXX")"
trap 'rm -rf "$work"' EXIT
out="$work/raw-input-test"
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -pedantic "$here/raw-input-test.cpp" -o "$out"
"$out"
