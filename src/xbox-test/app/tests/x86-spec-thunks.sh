#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Wine .spec thunk signatures: the generated table against the hand-written routes, the typed
# binders against a recording handler, and a negative control proving that a handler whose
# parameter kind disagrees with the spec (a wstr taken as str) does not compile.
# Needs only a C++ compiler; regenerating the header needs a Wine tree (see gen-x86-spec-thunks.py).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
cxx="${CXX:-c++}"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-spec-thunks.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"$cxx" -std=c++17 -O1 -mno-red-zone -Wall -Wextra -Werror "$here/x86-spec-thunks.cpp" -o "$tmp/x86-spec-thunks"
"$tmp/x86-spec-thunks"
cat > "$tmp/mismatch.cpp" <<EOF
#include "$here/../host/x86/x86_spec_generated.h"
using namespace x86; using namespace x86::spec;
struct Bad { uint32_t wsprintfA(Cpu&, GuestStr, GuestWStr) { return 0; } };  // spec: wsprintfA(str str)
int main() { Registry reg; Bad bad; bind_user32_wsprintfA(reg, bad); }
EOF
cat > "$tmp/match.cpp" <<EOF
#include "$here/../host/x86/x86_spec_generated.h"
using namespace x86; using namespace x86::spec;
struct Good { uint32_t wsprintfA(Cpu&, GuestStr, GuestStr) { return 0; } };
int main() { Registry reg; Good good; bind_user32_wsprintfA(reg, good); }
EOF
"$cxx" -std=c++17 -fsyntax-only "$tmp/match.cpp" || { echo "X86-SPEC-THUNKS FAIL: the matching handler does not compile"; exit 1; }
if "$cxx" -std=c++17 -fsyntax-only "$tmp/mismatch.cpp" 2>"$tmp/mismatch.err"; then
  echo "X86-SPEC-THUNKS FAIL: a handler with the wrong argument kind compiled"; exit 1
fi
grep -q 'GuestWStr' "$tmp/mismatch.err" || { echo "X86-SPEC-THUNKS FAIL: negative control failed for the wrong reason"; cat "$tmp/mismatch.err"; exit 1; }
echo "X86-SPEC-THUNKS PASS: generated signatures match the registered routes, binders decode every slot, a mismatched handler is rejected at compile time"
