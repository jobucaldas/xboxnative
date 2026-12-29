#!/usr/bin/env bash
# Mono ImplMap signature collector: header and test strictness checks, then sanitized unit tests on pure Linux.
set -euo pipefail
app=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/mono-implmap.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
printf '#include "%s"\n' "$app/host/mono_implmap.h" > "$tmp/header_check.cpp"
warn_flags=(-std=c++17 -Wall -Wextra -Werror -Wconversion -Wsign-conversion -Wshadow)
for cxx in g++ clang++; do
    if ! command -v "$cxx" >/dev/null 2>&1; then
        echo "skip: $cxx not available"
        continue
    fi
    "$cxx" "${warn_flags[@]}" -fsyntax-only "$tmp/header_check.cpp"
    "$cxx" "${warn_flags[@]}" -fsyntax-only "$app/tests/mono-implmap.cpp"
done
g++ -std=c++17 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -fno-sanitize-recover=undefined -fno-omit-frame-pointer \
    "$app/tests/mono-implmap.cpp" -o "$tmp/mono-implmap"
"$tmp/mono-implmap"
