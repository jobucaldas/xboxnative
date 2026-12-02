#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# build-diag-fixtures.sh OUTDIR -> OUTDIR/{fixture-crt.exe,play-vulkan-dzn.exe,
# play-d3d9.exe,play-d3d9-triangle.exe,play-d3d9-triangle-variants.exe,
# play-d3d9-textured.exe,play-d3d10.exe,play-d3d10-triangle.exe,
# play-d3d10-compile.exe,play-d3d11.exe,play-d3d12.exe,play-opengl.exe} - the console self-test's
# fixtures (selftest_plan.h).
#
# These are the same guest programs tests/play-runtime.sh builds for the
# off-device runner, compiled from this repository's sources so the package
# carries no third-party binary. Each is a few KB. The 32-bit one is built with
# the i686 mingw CRT, as x86-guest.sh builds it; the 64-bit ones link
# /nodefaultlib and import only what Play routes.
#
# Toolchain: the mingw import libraries are found through the compiler itself
# (`-print-file-name`), never a hardcoded prefix; the versioned llvm tools fall
# back to their unversioned names, as the shim builds do.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
out="${1:?output directory required}"
stamp_dir="${STAMP_DIR:-$out}"
mkdir -p "$out" "$stamp_dir"
work=$(mktemp -d "${TMPDIR:-/tmp}/diag-fixtures.XXXXXX")
trap 'rm -rf "$work"' EXIT

JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"
cc64="${MINGW64_CC:-$(command -v x86_64-w64-mingw32-g++ || true)}"
[[ -n $cc64 ]] || { echo "build-diag-fixtures: no x86_64-w64-mingw32-g++" >&2; exit 1; }
mingw_lib=$(dirname "$("$cc64" -print-file-name=libkernel32.a)")
lld_bin=$(command -v lld-link-19 || command -v lld-link || true)
[[ -n $lld_bin ]] || { echo "build-diag-fixtures: no lld-link" >&2; exit 1; }
clangxx_bin=$(command -v clang++-19 || command -v clang++ || true)
[[ -n $clangxx_bin ]] || { echo "build-diag-fixtures: no clang++" >&2; exit 1; }
lld() { "$lld_bin" "$@"; }
clangxx() { "$clangxx_bin" "$@"; }

cc32="${I686_CC:-$(command -v i686-w64-mingw32-gcc || true)}"
if [[ -z $cc32 ]]; then
  # NixOS: the i686 mingw gcc wrapper lives in the store but is not on PATH.
  cc32=$(ls -d /nix/store/*-i686-w64-mingw32-gcc-wrapper-*/bin/i686-w64-mingw32-gcc 2>/dev/null | head -n1 || true)
fi
[[ -n $cc32 ]] || { echo "build-diag-fixtures: no i686-w64-mingw32-gcc (set I686_CC)" >&2; exit 1; }
extra=()
for d in /nix/store/*-mcfgthread-i686-w64-mingw32-*/lib; do [[ -d $d ]] && extra+=("-L$d"); done
rc32="$(dirname "$cc32")/i686-w64-mingw32-windres"
[[ -x $rc32 ]] || { echo "build-diag-fixtures: no i686-w64-mingw32-windres" >&2; exit 1; }

ver64=$("$clangxx_bin" --version | head -n1)
ver_lld=$("$lld_bin" --version 2>/dev/null | head -n1 || true)
ver32=$("$cc32" --version | head -n1)

# The 64-bit fixtures: no CRT, no exceptions, but WITH unwind tables. Play maps
# these into the launcher and runs them on the guest thread, so a fault inside
# one has to be unwindable to that thread's __try/__except or the launcher dies
# with no crash record (see src/xbox-test/uwph/d3d9/build.sh). A fixture that
# dies silently would hide the very thing the self-test is there to show.
fixture_flags=(-O1 -fno-stack-protector -fno-exceptions -fno-rtti)
common=(/nodefaultlib /subsystem:windows,6.02 /appcontainer /dynamicbase /nxcompat)
libs=("$mingw_lib/libkernel32.a" "$mingw_lib/libuser32.a")

fixture_hash() {
  local meta=$1; shift
  {
    printf '%s\n' "$meta"
    sha256sum "${BASH_SOURCE[0]}" "$@"
  } | sha256sum | awk '{print $1}'
}

build_x64_fixture() {
  local name=$1 src=$2 entry=$3 reloc=$4 cflags_str=$5 xlibs_csv=$6
  shift 6
  local exe="$out/$name.exe" stamp="$stamp_dir/.$name.stamp"
  local hash
  hash=$(fixture_hash "$ver64|$ver_lld|$mingw_lib|$entry|$reloc|$cflags_str|$xlibs_csv" "$here/$src" "$@")
  if [[ "${FORCE_REBUILD:-0}" != 1 && -s "$exe" && -f "$stamp" ]] && [[ "$(cat "$stamp")" == "$hash" ]]; then
    return 0
  fi
  rm -f "$stamp"
  local cflags=() xlink=() lib
  if [[ -n $cflags_str ]]; then read -r -a cflags <<< "$cflags_str"; fi
  if [[ -n $xlibs_csv ]]; then
    IFS=',' read -r -a _xlibs <<< "$xlibs_csv"
    for lib in "${_xlibs[@]}"; do xlink+=("$mingw_lib/$lib"); done
  fi
  clangxx --target=x86_64-w64-windows-gnu "${fixture_flags[@]}" "${cflags[@]}" -c "$here/$src" -o "$work/$name.obj"
  lld "${common[@]}" "/entry:$entry" "/include:$reloc" "/out:$work/$name.exe" \
    "$work/$name.obj" "${xlink[@]}" "${libs[@]}"
  mv -f "$work/$name.exe" "$exe"
  printf '%s\n' "$hash" > "$work/$name.hash"
}

build_crt_fixture() {
  local name="fixture-crt"
  local exe="$out/$name.exe" stamp="$stamp_dir/.$name.stamp"
  local hash
  hash=$(fixture_hash "$ver32|${extra[*]}" \
    "$here/x86-guest/fixture-crt.c" "$here/x86-guest/fixture-crt.rc" "$here/x86-guest/fixture-crt.manifest")
  if [[ "${FORCE_REBUILD:-0}" != 1 && -s "$exe" && -f "$stamp" ]] && [[ "$(cat "$stamp")" == "$hash" ]]; then
    return 0
  fi
  rm -f "$stamp"
  # The .rc is preprocessed, and the wrapper's preprocessor is the cross gcc.
  PATH="$(dirname "$cc32"):$PATH" "$rc32" -O coff -I "$here/x86-guest" -i "$here/x86-guest/fixture-crt.rc" -o "$work/$name.res"
  "$cc32" -O1 -Wall -Wextra -Werror "${extra[@]}" -o "$work/$name.exe" "$here/x86-guest/fixture-crt.c" "$work/$name.res" -luser32 -lwinmm -lshlwapi
  mv -f "$work/$name.exe" "$exe"
  printf '%s\n' "$hash" > "$work/$name.hash"
}

pids=()
wait_all() {
  local rc=0 p
  for p in "${pids[@]}"; do wait "$p" || rc=1; done
  pids=()
  return "$rc"
}
launch() {
  "$@" &
  pids+=($!)
  if (( ${#pids[@]} >= JOBS )); then
    local head="${pids[0]}"
    pids=("${pids[@]:1}")
    if ! wait "$head"; then
      wait_all || true
      exit 1
    fi
  fi
}

launch build_x64_fixture play-vulkan-dzn play-vulkan-dzn.cpp vk_dzn_entry vk_relocation "-fno-builtin" ""
# The draw fixture (research/VULKAN-COVERAGE.md): pipeline + draw + compute +
# push constants + timeline semaphore + synchronization2 + dynamic rendering,
# with pixel and buffer readbacks. The SPIR-V is checked in beside the sources
# (tests/spirv, regenerated with embed-spirv.py) and embedded through
# tests/vulkan_spirv.h.
launch build_x64_fixture play-vulkan-draw play-vulkan-draw.cpp vk_draw_entry vk_draw_relocation "-fno-builtin" "" "$here/vulkan_spirv.h"
launch build_x64_fixture play-d3d9 play-d3d9.cpp d3d9_entry d3d9_relocation "" "libd3d9.a"
launch build_x64_fixture play-d3d9-triangle play-d3d9-triangle.cpp d3d9_triangle_entry d3d9_triangle_relocation "" "libd3d9.a"
# The triangle drawn several ways (the dxilconv sampler-fault variants): one
# guest, the variants ordered so the crash-shaped one runs first and every
# later one's SELFTEST RESULT line is already out if it still faults.
launch build_x64_fixture play-d3d9-triangle-variants play-d3d9-triangle-variants.cpp d3d9_triangle_variants_entry d3d9_triangle_variants_relocation "" "libd3d9.a"
launch build_x64_fixture play-d3d9-textured play-d3d9-textured.cpp d3d9_textured_entry d3d9_textured_relocation "" "libd3d9.a"
launch build_x64_fixture play-d3d10 play-d3d10.cpp d3d10_entry d3d10_relocation "" "libd3d10.a,libdxgi.a,libuuid.a"
# The D3D10 drawing fixture draws with the committed SM4 bytecode (the D3D11
# fixture's SM5 would be refused by a D3D10 device) and reads every pass back.
launch build_x64_fixture play-d3d10-triangle play-d3d10-triangle.cpp d3d10tri_entry d3d10tri_relocation "" "libd3d10.a,libdxgi.a,libuuid.a" "$here/d3d10_bytecode.h"
# The compile fixture proves the donor bridge: D3D10CompileShader through the
# shim's by-name d3dcompiler_47 load (Play serves the probed Wine donor), the
# compiled vs_4_0 drawn and read back. Exit 42 only when the compile produced a
# real DXBC and the draw landed.
launch build_x64_fixture play-d3d10-compile play-d3d10-compile.cpp d3d10compile_entry d3d10compile_relocation "" "libd3d10.a,libdxgi.a,libuuid.a"
# The OpenGL fixture runs the startup path an SDL3 GL game takes (issue #176): opengl32.dll from the runtime directory (Mesa's d3d12 WGL
# driver), a pixel format through gdi32's forwarded wgl*, a context, a cleared
# frame presented with SwapBuffers and a glReadPixels readback. Exit 42 only
# when the rendered pixel came back; 43 is BLOCKED (never a pass).
launch build_x64_fixture play-opengl play-opengl.cpp opengl_entry opengl_relocation "" ""
# The D3D11 fixture draws with the committed DXBC and reads the pixels back; it
# statically imports d3d11.dll, which the console has natively and Play routes.
# The include path carries the shaders beside the fixture's sources.
launch build_x64_fixture play-d3d11 play-d3d11.cpp d3d_entry d3d_relocation "-I$here" "libd3d11.a,libdxgi.a,libdxguid.a" \
  "$here/wine_probe.h" "$here/../../uwph/host/shaders/triangle_bytecode.h" "$here/../../uwph/host/shaders/stage_bytecode.h" "$here/../../uwph/host/shaders/depth_bytecode.h" "$here/d3d10_bytecode.h"
# The D3D12 fixture draws the same triangle through a minimal PSO and reads it
# back; it statically imports d3d12.dll, which the console has natively.
launch build_x64_fixture play-d3d12 play-d3d12.cpp d3d12_entry d3d12_relocation "-I$here" "libd3d12.a,libdxgi.a,libdxguid.a" \
  "$here/../../uwph/host/shaders/triangle_bytecode.h" "$here/compute_bytecode.h" "$here/dxil_bytecode.h"
# The 32-bit fixture: a mingw-CRT PE32 program the interpreter runs to exit 42
# (x86-guest.sh asserts the same binary's stdout and exit code under Wine).
launch build_crt_fixture
wait_all

# A fixture that does not fit the package's budget is a build failure, not a
# surprise on the console.
for f in "$out"/*.exe; do
  size=$(stat -c%s "$f")
  [[ $size -lt 5242880 ]] || { echo "build-diag-fixtures: $(basename "$f") is $size bytes (limit 5 MB)" >&2; exit 1; }
done
# A 64-bit fixture with no exception directory could not be unwound out of if it
# faults, so the launcher would die with no crash record and the self-test would
# report nothing at all. Gate the images the guest thread runs.
for f in "$out"/play-*.exe; do
  python3 -I "$here/../../uwph/d3d9/check-unwind-data.py" "$f"
done

# Commit stamps only after all builds and gates pass.
for h in "$work"/*.hash; do
  [[ -f $h ]] || continue
  base=$(basename "$h" .hash)
  mv -f "$h" "$stamp_dir/.$base.stamp"
done
ls -l "$out"
