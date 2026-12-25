#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# RaiseException(0x406D1388) (the 4-parameter thread-naming exception) through the guest SEH
# dispatch, built with ASan+UBSan: a FS:[0] handler continuing, a top-level filter continuing,
# dispatch with ESP just above the committed stack limit, and the unhandled cases. Real Windows
# and Wine 11 do not swallow it either: with no handler or filter that continues it the process
# ends unhandled. Deterministic and console-free.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
cc32="${I686_CC:-$(command -v i686-w64-mingw32-gcc || true)}"
if [[ -z $cc32 ]]; then
  cc32=$(ls -d /nix/store/*-i686-w64-mingw32-gcc-wrapper-*/bin/i686-w64-mingw32-gcc 2>/dev/null | head -n1 || true)
fi
cc=("$cc32")
if [[ -z $cc32 ]]; then
  # No mingw: clang can still link this freestanding fixture against Wine's import libraries.
  command -v clang >/dev/null && [[ -d /usr/lib/wine/i386-windows ]] || { echo "x86-seh-raise: no i686 PE toolchain (set I686_CC)" >&2; exit 1; }
  cc=(clang --target=i686-w64-windows-gnu -fuse-ld=lld -L/usr/lib/wine/i386-windows)
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-seh-raise.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -g -mno-red-zone -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Werror \
  "$here/x86-seh-raise.cpp" -o "$tmp/x86-seh-raise"
run() {  # mode, wanted exit-line, wanted text
  "${cc[@]}" -O1 -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables \
    -mno-sse -mno-mmx -mno-80387 -nostdlib -Wl,--entry,_fixture_start@0 -Wl,--subsystem,console -Wl,--no-seh -DMODE="$1" \
    -o "$tmp/m$1.exe" "$here/x86-seh-raise/fixture.c" -lkernel32
  out=$("$tmp/x86-seh-raise" "$tmp/m$1.exe" 2>&1) || { echo "X86-SEH-RAISE FAIL: mode $1 harness crashed"; echo "$out"; exit 1; }
  grep -q -- "$2" <<<"$out" || { echo "X86-SEH-RAISE FAIL: mode $1 wanted '$2'"; echo "$out"; exit 1; }
  echo "X86-SEH-RAISE PASS: $3"
}
ok='seh-raise: code=406D1388 flags=00000000 count=00000004 p0=00001000 hits=00000001'
run 1 "$ok"$'' "FS:[0] handler returning ExceptionContinueExecution resumed after RaiseException with the full record"
run 2 "hits=00000002" "a searching handler then a top-level filter returning CONTINUE_EXECUTION resumed"
run 3 "$ok"$'' "top-level filter alone resumed with an empty FS:[0] chain"
run 4 "near=1" "dispatch with ESP just above the committed stack limit grew the stack and resumed"
for m in 5 6 7; do
  run "$m" "fault: .*unhandled guest exception 0x406D1388" "mode $m ends unhandled naming the exception, like Windows with no debugger"
  if grep -q 'seh-raise:' <<<"$out"; then echo "X86-SEH-RAISE FAIL: mode $m resumed an unhandled raise"; exit 1; fi
done
