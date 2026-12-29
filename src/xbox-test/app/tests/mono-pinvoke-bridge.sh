#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Wrong-arch P/Invoke bridge, end to end on pure Linux: builds a freestanding i686 fixture DLL, then runs
# mono-pinvoke-bridge.cpp, which binds the real thunk pool to its exports through the real signature catalog and
# the real x86 library session (mono_pinvoke_probe.h) and calls the thunks directly. mono_pinvoke_probe.h is
# first checked as a header on its own with strict warnings. The driver is built with ASan and UBSan unless
# MONO_PINVOKE_BRIDGE_SANITIZE=0. The only host tools needed are the i686 mingw compiler and a C++ compiler.
# Scratch files go under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
app="$here/.."
cc32="${I686_CC:-$(command -v i686-w64-mingw32-gcc || true)}"
if [[ -z $cc32 ]]; then
  # NixOS: the i686 mingw gcc wrapper lives in the store but is not on PATH.
  cc32=$(ls -d /nix/store/*-i686-w64-mingw32-gcc-wrapper-*/bin/i686-w64-mingw32-gcc 2>/dev/null | head -n1 || true)
fi
[[ -n $cc32 ]] || { echo "mono-pinvoke-bridge: no i686-w64-mingw32-gcc (set I686_CC)" >&2; exit 1; }
tmp=$(mktemp -d "${TMPDIR:-/tmp}/mono-pinvoke-bridge.XXXXXX"); trap 'rm -rf "$tmp"' EXIT

# The header alone, with a stand-in session so the template is instantiated under the strict flags.
cat > "$tmp/header_check.cpp" <<EOF
#include "$app/host/mono_pinvoke_probe.h"
#include <string>
struct StandInResult { bool ok = true; uint32_t eax = 1, edx = 2; std::string fault; };
struct StandInSession {
    StandInResult call(uint32_t, const uint32_t*, size_t) { return {}; }
    uint32_t write_scratch_bytes(const void*, size_t, uint32_t) { return 8; }
    void scratch_reset() {}
};
inline bool header_check() {
    StandInSession session;
    const auto backend = mono_pinvoke_probe::make_library_backend(session, {});
    const uint8_t dos[64] = {};
    return backend.call && mono_pinvoke_probe::is_pe32_i386_header(dos, sizeof dos);
}
EOF
warn=(-std=c++17 -Wall -Wextra -Werror -Wconversion -Wsign-conversion -Wshadow)
for cxx in g++ clang++; do
  if ! command -v "$cxx" >/dev/null 2>&1; then echo "skip: $cxx not available"; continue; fi
  "$cxx" "${warn[@]}" -fsyntax-only "$tmp/header_check.cpp"
done

# One fixture: undecorated export names (--kill-at), as a .def-file build would give.
cat > "$tmp/fixture.c" <<'EOF'
typedef unsigned int u32;
typedef unsigned long long u64;
#define EXPORT __declspec(dllexport)
EXPORT int add(int a, int b) { return a + b; }
EXPORT int __stdcall sum3(int a, int b, int c) { return a + b + c; }
EXPORT int cstr_len(const char* text) { int n = 0; if (!text) return -1; while (text[n]) ++n; return n; }
EXPORT u64 make_u64(u32 lo, u32 hi) { return ((u64)hi << 32) | lo; }
EXPORT void trigger_fault(void) { *(volatile u32*)0 = 1; }
int __stdcall DllMain(void* instance, u32 reason, void* reserved) { (void)instance; (void)reason; (void)reserved; return 1; }
EOF
flags="-O1 -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -nostdlib"
"$cc32" $flags -shared -Wl,--entry,_DllMain@12 -Wl,--kill-at -Wl,--image-base,0x20000000 -o "$tmp/fixture.dll" "$tmp/fixture.c"

san=(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
[[ ${MONO_PINVOKE_BRIDGE_SANITIZE:-1} == 1 ]] || san=()
"${CXX:-c++}" -std=c++17 -O1 -pthread -mno-red-zone -Wall -Wextra -Werror ${san[@]+"${san[@]}"} \
  "$here/mono-pinvoke-bridge.cpp" -o "$tmp/mono-pinvoke-bridge"
set +e
out=$("$tmp/mono-pinvoke-bridge" "$tmp"); rc=$?
set -e
echo "$out"
[[ $rc -eq 0 ]] || { echo "MONO-PINVOKE-BRIDGE FAIL: driver exit $rc"; exit 1; }
grep -q '^MONO-PINVOKE-BRIDGE PASS' <<<"$out" || { echo "MONO-PINVOKE-BRIDGE FAIL: no pass line"; exit 1; }
