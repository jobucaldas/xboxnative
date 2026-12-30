#!/usr/bin/env bash
# Mono P/Invoke x86 classifier and thunk pool: header strictness checks, then sanitized unit tests.
set -euo pipefail
app=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/mono-pinvoke-x86.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
printf '#include "%s"\n' "$app/host/mono_pinvoke_x86.h" > "$tmp/header_check.cpp"
for cxx in g++ clang++; do
    "$cxx" -std=c++17 -Wall -Wextra -Werror -Wconversion -Wsign-conversion -Wshadow \
        -fsyntax-only "$tmp/header_check.cpp"
done
g++ -std=c++17 -O2 -pthread -Wall -Wextra -Werror -fsanitize=address,undefined \
    -fno-sanitize-recover=undefined -fno-omit-frame-pointer \
    "$app/tests/mono-pinvoke-x86.cpp" -o "$tmp/mono-pinvoke-x86"
"$tmp/mono-pinvoke-x86"
