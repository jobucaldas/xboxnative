#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# MSVC-style SEH unwinds (a handler calling RtlUnwind to its own FS:[0] frame, as __except_handler3 and
# __global_unwind2 do) through the guest SEH dispatch, built with ASan+UBSan: a plain unwind, an inner
# frame unwound on the way, a handler that raised again with the outer frame unwinding past both
# dispatches, a frame registered inside a handler, and an unwind across a host callback, which stays
# refused. The nested cases also need RtlUnwind to grow the stack for its scratch block, as dispatch
# does. Reuses the x86-seh-raise harness. Deterministic and console-free.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
cc32="${I686_CC:-$(command -v i686-w64-mingw32-gcc || true)}"
if [[ -z $cc32 ]]; then
  cc32=$(ls -d /nix/store/*-i686-w64-mingw32-gcc-wrapper-*/bin/i686-w64-mingw32-gcc 2>/dev/null | head -n1 || true)
fi
cc=("$cc32")
if [[ -z $cc32 ]]; then
  # No mingw: clang can still link this freestanding fixture against Wine's import libraries.
  command -v clang >/dev/null && [[ -d /usr/lib/wine/i386-windows ]] || { echo "x86-seh-unwind: no i686 PE toolchain (set I686_CC)" >&2; exit 1; }
  cc=(clang --target=i686-w64-windows-gnu -fuse-ld=lld -L/usr/lib/wine/i386-windows)
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-seh-unwind.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -g -mno-red-zone -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Werror \
  "$here/x86-seh-raise.cpp" -o "$tmp/harness"
run() {  # mode, wanted text, label
  "${cc[@]}" -O1 -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables \
    -mno-sse -mno-mmx -mno-80387 -nostdlib -Wl,--entry,_fixture_start@0 -Wl,--subsystem,console -Wl,--no-seh -DMODE="$1" \
    -o "$tmp/m$1.exe" "$here/x86-seh-unwind/fixture.c" -lkernel32
  out=$("$tmp/harness" "$tmp/m$1.exe" 2>&1) || { echo "X86-SEH-UNWIND FAIL: mode $1 harness crashed"; echo "$out"; exit 1; }
  grep -q -- "$2" <<<"$out" || { echo "X86-SEH-UNWIND FAIL: mode $1 wanted '$2'"; echo "$out"; exit 1; }
  echo "X86-SEH-UNWIND PASS: $3"
}
run 1 "seh-unwind: mode=1 recovered=1 hits=1 inner_ran=0 unwinding=0 after=0 local=0" "a handler unwinding to its own frame resumed at the recovery label"
run 2 "seh-unwind: mode=2 recovered=1 hits=1 inner_ran=1 unwinding=1 after=0 local=0" "an inner frame was called with EXCEPTION_UNWINDING on the way to the outer frame"
run 3 "seh-unwind: mode=3 recovered=1 hits=1 inner_ran=0 unwinding=1 after=0 local=0" "a handler that raised again was unwound past both dispatches"
run 4 "seh-unwind: mode=4 recovered=1 hits=1 inner_ran=0 unwinding=0 after=1 local=1" "a frame registered inside a handler unwound locally and the first exception resumed"
run 5 "fault: .*cannot unwind across a host callback frame" "an unwind across a host callback frame is still refused"
if grep -q 'seh-unwind:' <<<"$out"; then echo "X86-SEH-UNWIND FAIL: mode 5 ran past the refused unwind"; exit 1; fi
