#!/bin/bash
# build.sh [OUTDIR=./out] -> out/layout, out/xbtest.msix (signed with out/test.pfx), out/test.cer
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)   # repo root: defaults below must not depend on the cwd
export PATH="$HOME/.local/bin:$PATH"
here="$(cd "$(dirname "$0")" && pwd)"; cd "$here"; out="${1:-out}"   # relative paths: clang-cl treats /abs/paths as options
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"
BUILD_PAR="${BUILD_PAR:-3}"
FORCE_REBUILD="${FORCE_REBUILD:-0}"
stamps="$out/obj/stamps"
CB="${UWP_CROSSBUILD:-$root/out/uwp-crossbuild}"
donors="$here/../../../out/wine-donors"
ui_assets="$here/../../../out/ui-assets"

lld_bin=$(command -v lld-link-19 || command -v lld-link || true)
[[ -n $lld_bin ]] || { echo "build.sh: no lld-link" >&2; exit 1; }
clang_ver=$("${CLANG_CL:-clang-cl}" --version 2>/dev/null | head -1 || true)

mkdir -p "$out/layout" "$out/obj" "$stamps" \
  "$out/layout/fonts" "$out/layout/k32t" "$out/layout/donors" \
  "$out/layout/runtime" "$out/layout/runtime/x86" "$out/layout/steam-provider/gbe"
python3 "$here/../../tools/xbox/gen-gap-routes.py"

par_pids=()
wait_par() {
  local rc=0 p
  for p in "${par_pids[@]}"; do wait "$p" || rc=1; done
  par_pids=()
  return "$rc"
}
run_par() {
  "$@" &
  par_pids+=($!)
  if (( ${#par_pids[@]} >= BUILD_PAR )); then
    local head="${par_pids[0]}"
    par_pids=("${par_pids[@]:1}")
    if ! wait "$head"; then
      wait_par || true
      exit 1
    fi
  fi
}

job_donors() {
  # Donors are always built from deps.pin, never copied from a host Wine install.
  bash "$here/../../tools/build-wine-donors.sh" "$donors"
  python3 -I "$here/donors/inspect.py" --donor-dir "$donors" --output "$out/obj/donor_imports.generated.h"
  cp "$donors"/{avrt,dinput8,hid,psapi,setupapi,shcore,version}.dll "$out/layout/donors/"
  cp "$donors"/{SHA256SUMS,SOURCE.txt,0001-pe-rodata.patch,0002-d3dcompiler-static-vkd3d.patch,0003-donor-critical-section-flags.patch,0004-vkd3d-hlsl-flatten-sm1-if.patch} "$here/donors/COPYING.LIB" "$here/donors/LICENSE" "$out/layout/donors/"
  # Wine's HLSL shader compiler (d3dcompiler_47, static vkd3d): xgameFinal.exe
  # imports D3DCompile/D3DDisassemble/D3DGetBlobPart/D3DReflect and the d3d10
  # shim's Compiler::get() loads the DLL by name. It is a probed Wine donor, so
  # it lives in donors/ beside the others; the loader serves guest loads through
  # donor_pe::exported after the probe gate. graphics/SHA256SUMS lists only the
  # graphics donors: merge the two manifests so every donor beside the others
  # verifies against the shipped checksums.
  (cd "$donors" && cat SHA256SUMS graphics/SHA256SUMS) > "$out/layout/donors/SHA256SUMS"
  cp "$donors"/graphics/*.dll "$out/layout/donors/"
  # Wine's C++ runtime (msvcp140 family, concrt140) for games without their own copy.
  cp "$donors"/runtime/*.dll "$donors"/runtime/SHA256SUMS "$out/layout/runtime/"
  # PE32 games use the pinned i686 VC100/VC110/VC120 CRT donors only when they do not
  # ship their own copies beside the executable.
  cp "$donors"/runtime/x86/*.dll "$donors"/runtime/x86/SHA256SUMS "$out/layout/runtime/x86/"
  cp "$donors"/SOURCE.txt "$here/donors/COPYING.LIB" "$here/donors/LICENSE" "$out/layout/runtime/"
}

job_ui_assets() {
  # UI toolkit (issue #51): stb_truetype.h for the launcher's compile, and the Selawik fonts it loads at runtime.
  bash "$here/../../tools/fetch-ui-assets.sh" "$ui_assets"
  cp "$ui_assets"/{selawk.ttf,selawksb.ttf,selawkb.ttf,LICENSE-Selawik.txt,LICENSE-stb.txt,SOURCE.txt} "$out/layout/fonts/"
}

job_sqlite() {
  if [ "$FORCE_REBUILD" = 1 ]; then rm -f "$out/obj/sqlite3.lib"; fi
  bash ../uwph/host/build-sqlite-lib.sh "$out/obj/sqlite3.lib"
}

build_vendor_lib() {
  local stamp_file="$out/obj/vendor.lib.stamp"
  local stamp
  stamp=$({ sha256sum qrcodegen.cpp qrcodegen.hpp vendor/zlib/*.c vendor/zlib/*.h vendor/lzma/*.c vendor/lzma/*.h vendor/zstd/zstddeclib.c "$CB/scripts/build.sh" "$CB/include/msvc-compat.h"; printf '%s\n' "$clang_ver"; } | sha256sum | awk '{print $1}')
  if [ "$FORCE_REBUILD" != 1 ] && [ -s "$out/obj/vendor.lib" ] && [ -f "$stamp_file" ] && [ "$(cat "$stamp_file")" = "$stamp" ]; then
    return 0
  fi
  rm -f "$stamp_file"
  UWP_OBJ_DIR="$out/vendor-obj" "$CB/scripts/build.sh" --uwp --static-lib \
    --out "$out/obj/vendor.lib" --jobs "$JOBS" \
    qrcodegen.cpp vendor/zlib/inflate.c vendor/zlib/inftrees.c vendor/zlib/inffast.c \
    vendor/zlib/adler32.c vendor/zlib/crc32.c vendor/zlib/zutil.c \
    vendor/lzma/LzmaDec.c vendor/zstd/zstddeclib.c -- /MT /O2 /DNDEBUG
  printf '%s\n' "$stamp" > "$stamp_file"
}

build_x86_host_lib() {
  local stamp_file="$out/obj/x86_host.lib.stamp"
  local stamp
  # Follow local includes, including inactive branches, without scanning launcher UI headers
  stamp=$(python3 -I - "$CB" "$clang_ver" <<'PY'
import hashlib
import re
import sys
from pathlib import Path

cb = Path(sys.argv[1])
app = Path.cwd()
includes = re.compile(rb'(?m)^[ \t]*#[ \t]*include[ \t]*["<]([^">]+)[">]')
inputs = {app / 'x86_host.cpp', app / 'x86_route.h', *app.glob('host/x86/*.h'),
          cb / 'scripts/build.sh', cb / 'include/msvc-compat.h'}
files = {}
while inputs:
    path = inputs.pop().resolve()
    if path in files:
        continue
    data = path.read_bytes()
    files[path] = hashlib.sha256(data).digest()
    for name in includes.findall(data):
        for directory in (path.parent, app):
            candidate = directory / name.decode()
            if candidate.is_file():
                inputs.add(candidate)
                break
stamp = hashlib.sha256(sys.argv[2].encode() + b'\0')
for path, digest in sorted(files.items()):
    stamp.update(str(path).encode() + b'\0' + digest)
print(stamp.hexdigest())
PY
)
  if [ "$FORCE_REBUILD" != 1 ] && [ -s "$out/obj/x86_host.lib" ] && [ -f "$stamp_file" ] && [ "$(cat "$stamp_file")" = "$stamp" ]; then
    return 0
  fi
  rm -f "$stamp_file"
  UWP_OBJ_DIR="$out/x86-host-obj" "$CB/scripts/build.sh" --uwp --static-lib \
    --out "$out/obj/x86_host.lib" x86_host.cpp -- /MT /O2 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /I.
  printf '%s\n' "$stamp" > "$stamp_file"
}

# Phase A: prerequisites for xbtest.exe and donor/font/vendor staging.
run_par job_ui_assets
run_par job_sqlite
run_par build_x86_host_lib
run_par job_donors
run_par build_vendor_lib
wait_par || exit 1

build_xbtest() {
  if [ "$FORCE_REBUILD" = 1 ]; then rm -f "$out/obj/pch.h.pch" "$out/obj/pch.obj"; fi
  # Windows headers are case-insensitive, while xwin on Linux keeps C++/WinRT headers lowercase.
  local cppwinrt="${UWP_XWIN_ROOT:-$HOME/.cache/uwp-crossbuild/xwin}/sdk/include/cppwinrt/winrt"
  if [[ -d "$cppwinrt" ]]; then
    local header
    while IFS= read -r header; do
      if [[ ! -e "$cppwinrt/$header" && -f "$cppwinrt/${header,,}" ]]; then
        mkdir -p "$out/obj/winrt"
        ln -sf "$cppwinrt/${header,,}" "$out/obj/winrt/$header"
      fi
    done < <(sed -n 's/^[[:space:]]*#include[[:space:]]*<winrt\/\([^>]*\)>.*/\1/p' "$here/pch.h" "$here/main.cpp" "$here"/*.h "$here"/host/*.h)
  fi
  # host/tls_slot0.cpp must stay the FIRST object: it reserves the start of the launcher's static TLS
  # block so guest EXEs that assume TLS slot 0 (MSVC /GA code) get it. See host/tls_slot0.cpp.
  UWP_OBJ_DIR="$out/obj" "$CB/scripts/build.sh" --uwp --pch pch.h \
    --link-arg "$out/obj/sqlite3.lib" --link-arg "$out/obj/vendor.lib" \
    --link-arg "$out/obj/x86_host.lib" \
    --out "$out/layout/xbtest.exe" --jobs "$JOBS" \
    host/tls_slot0.cpp main.cpp \
    --link-arg bcrypt.lib --link-arg ws2_32.lib \
    -- /MT /O2 /DNDEBUG /FIpch.h /D_CRT_SECURE_NO_WARNINGS /I. "/I$out/obj" "/I$ui_assets" /I../uwph/host/third_party/sqlite
}

build_audio() {
  STAMP_DIR="$stamps" bash ../audio/build.sh "$out/layout"
}

build_play_tls() {
  # Separate native TLS slots for mapped guest modules. Windows initializes each
  # carrier's static storage on every native guest thread; never replace GS/TEB.
  local stamp_file="$out/obj/play-tls.stamp"
  local stamp slot ok=1
  stamp=$({ sha256sum ../uwph/host/tls_carrier.cpp "$CB/scripts/build.sh" "$CB/include/msvc-compat.h"; printf '%s\n' "$clang_ver"; } | sha256sum | awk '{print $1}')
  for slot in $(seq -w 0 47); do
    if [ ! -s "$out/layout/play-tls-$slot.dll" ]; then ok=0; break; fi
  done
  if [ "$FORCE_REBUILD" != 1 ] && [ "$ok" = 1 ] && [ -f "$stamp_file" ] && [ "$(cat "$stamp_file")" = "$stamp" ]; then
    return 0
  fi
  rm -f "$stamp_file"
  UWP_OBJ_DIR="$out/carrier-00-obj" "$CB/scripts/build.sh" --uwp \
    --out "$out/layout/play-tls-00.dll" --link-arg /dll ../uwph/host/tls_carrier.cpp -- /MT /O2 /GS-
  for slot in $(seq -w 1 47); do
    cp "$out/layout/play-tls-00.dll" "$out/layout/play-tls-$slot.dll"
  done
  printf '%s\n' "$stamp" > "$stamp_file"
}

build_user32() {
  UWPH_USER32_SKIP_OFFDEVICE=1 bash ../uwph/user32/build.sh
  cp ../uwph/user32/out/layout/{uwph-u32c.dll,u32c-test.exe} "$out/layout/"
}

build_directory_test_dll() {
  # Nested packaged DLL proves SetDllDirectory affects an actual load.
  local stamp_file="$out/obj/directory-test.stamp"
  local stamp
  stamp=$({ sha256sum ../shared/tests/search-dll.c; x86_64-w64-mingw32-gcc --version | head -1; "$lld_bin" --version 2>/dev/null | head -1 || true; } | sha256sum | awk '{print $1}')
  if [ "$FORCE_REBUILD" != 1 ] && [ -s "$out/layout/k32t/directory-test.dll" ] && [ -f "$stamp_file" ] && [ "$(cat "$stamp_file")" = "$stamp" ]; then
    return 0
  fi
  rm -f "$stamp_file"
  x86_64-w64-mingw32-gcc -c -Os -fno-stack-protector ../shared/tests/search-dll.c -o "$out/obj/search-dll.obj"
  "$lld_bin" /dll /noentry /subsystem:windows,6.02 /appcontainer /dynamicbase /nxcompat \
    /out:"$out/layout/k32t/directory-test.dll" "$out/obj/search-dll.obj"
  printf '%s\n' "$stamp" > "$stamp_file"
}

build_d3d10() {
  # Play's D3D10 shim (source in uwph/d3d10): the console has no d3d10.dll or
  # d3d10_1.dll, and one PE answers both names plus d3d10core.dll.
  STAMP_DIR="$stamps" bash ../uwph/d3d10/build.sh "$out/layout/runtime"
}

build_d3d9() {
  # Play's D3D9 shim (source in uwph/d3d9, issue #172): the console has
  # no d3d9.dll. It serves the device, buffers, textures, states and drawing over
  # D3D11, and translates shader model 1-3 bytecode with the DLL below.
  STAMP_DIR="$stamps" bash ../uwph/d3d9/build.sh "$out/layout/runtime"
}

build_dsound() {
  # DirectSound 8 uses the same packaged XAudio2 engine as the launcher audio path.
  STAMP_DIR="$stamps" bash ../uwph/dsound/build.sh "$out/layout/runtime"
}

build_d3d9_translator() {
  # The shim's shader translator (src/tools/build-d3d9-translator.sh): DXUP's
  # dx9asm built from pinned source. The shim loads it by name, so it lives in the
  # runtime directory beside the shims; Play's loader serves it from there.
  local d3d9tr="$here/../../../out/d3d9-translator"
  bash "$here/../../tools/build-d3d9-translator.sh" "$d3d9tr"
  cp "$d3d9tr"/d3d9translator.dll "$d3d9tr"/000*-play-*.patch "$out/layout/runtime/"
  cp "$d3d9tr/SHA256SUMS" "$out/layout/runtime/SHA256SUMS-d3d9translator"
  cp "$d3d9tr/SOURCE.txt" "$out/layout/runtime/SOURCE-d3d9translator.txt"
}

build_mono_fna_chain() {
  STAMP_DIR="$stamps" bash "$here/../../tools/fetch-mono.sh" "$out/layout/runtime/mono" && \
  STAMP_DIR="$stamps" bash "$here/../../tools/build-fna.sh" "$out/layout/runtime/fna" && \
  STAMP_DIR="$stamps" "${PLAY_MESA_RUNNER:-bash}" "$here/../../tools/build-fna-native.sh" "$out/layout/runtime"
}

build_mesa_dzn_chain() {
  # OpenGL for games that load OPENGL32.DLL (issue #176): Mesa's d3d12 driver, built from the pinned source.
  # Play maps these from runtime/ after any copy the game ships. PLAY_MESA=0 builds a launcher without them (Play's
  # failing WGL stubs then answer, as before); the Mesa build needs meson, ninja, python mako and pyyaml.
  if [ "${PLAY_MESA:-1}" != 0 ]; then
    local mesa="$here/../../../out/mesa-d3d12"
    "${PLAY_MESA_RUNNER:-bash}" "$here/../../tools/build-mesa-d3d12.sh" "$mesa" --build
    cp "$mesa"/{opengl32.dll,libgallium_wgl.dll,LICENSE-Mesa.rst,LICENSE-DirectX-Headers} "$out/layout/runtime/"
    mkdir -p "$out/layout/runtime/mesa-patches"; cp "$mesa"/patches/*.patch "$out/layout/runtime/mesa-patches/"
    cp "$mesa/SHA256SUMS" "$out/layout/runtime/SHA256SUMS-mesa"; cp "$mesa/SOURCE.txt" "$out/layout/runtime/SOURCE-mesa.txt"
  fi
  # dzn is part of the Vulkan stack: a build failure fails the launcher build rather than silently shipping the null
  # ICD alone. PLAY_DZN=0 is the explicit way to package without it (the loader then lists only the null ICD).
  if [ "${PLAY_VULKAN:-1}" != 0 ] && [ "${PLAY_DZN:-1}" != 0 ]; then
    local dzn="$here/../../../out/mesa-dzn"
    "${PLAY_MESA_RUNNER:-bash}" "$here/../../tools/build-mesa-dzn.sh" "$dzn" --build
    cp "$dzn"/{vulkan_dzn.dll,vulkan-dzn.json,LICENSE-Mesa.rst,LICENSE-DirectX-Headers} "$out/layout/runtime/"
    mkdir -p "$out/layout/runtime/dzn-patches"; cp "$dzn"/patches/*.patch "$out/layout/runtime/dzn-patches/"
    cp "$dzn/SHA256SUMS" "$out/layout/runtime/SHA256SUMS-dzn"; cp "$dzn/SOURCE.txt" "$out/layout/runtime/SOURCE-dzn.txt"
  fi
}

build_vulkan_loader() {
  # Vulkan for games that load vulkan-1.dll (issue #177): the Khronos loader built from the pinned source,
  # Mesa's dzn driver (Vulkan on D3D12) as the real ICD, and a null ICD that reports zero physical devices as the
  # fallback when dzn cannot initialise. PLAY_VULKAN=0 builds a launcher without them (LoadLibrary("vulkan-1.dll") then
  # fails as it did before). The dzn build needs the same UCRT mingw/meson toolchain as the Mesa OpenGL block.
  local vk="$here/../../../out/vulkan-loader"
  bash "$here/../../tools/build-vulkan-loader.sh" "$vk" --build
  cp "$vk"/{vulkan-1.dll,vulkan-null-icd.dll,vulkan-null-icd.json} "$out/layout/runtime/"
  cp "$vk"/{LICENSE-Vulkan-Loader.txt,LICENSE-Vulkan-Headers.md} "$out/layout/runtime/"
  cp "$vk/SHA256SUMS" "$out/layout/runtime/SHA256SUMS-vulkan"; cp "$vk/SOURCE.txt" "$out/layout/runtime/SOURCE-vulkan.txt"
}

build_gbe() {
  # Steam API provider for owned games (gbe_fork, pinned release; never committed).
  local gbe="$here/../../../out/gbe-fork"
  bash "$here/../../tools/fetch-gbe-fork.sh" "$gbe"
  cp "$gbe"/{steam_api64.dll,steam_api.dll,steamclient64.dll,steamclient.dll,LICENSE,SOURCE.txt} "$out/layout/steam-provider/gbe/"
}

build_diag_fixtures() {
  # Console self-test fixtures (selftest.h): the same guest programs the off-device
  # runner builds (tests/play-runtime.sh), packed into layout\diag so the installed
  # package can exercise the Vulkan, D3D9, D3D10 and 32-bit paths on the console.
  # Built from this repository's sources at package time; PLAY_SELFTEST=0 omits them.
  STAMP_DIR="$stamps" bash "$here/tests/build-diag-fixtures.sh" "$out/layout/diag"
}

# Phase B: disjoint launcher, shim, runtime, provider, and fixture builds.
run_par build_xbtest
run_par build_audio
run_par build_play_tls
run_par build_user32
run_par build_directory_test_dll
run_par build_d3d10
run_par build_d3d9
run_par build_dsound
run_par build_d3d9_translator
run_par build_mono_fna_chain
if [ "${PLAY_MESA:-1}" != 0 ] || { [ "${PLAY_VULKAN:-1}" != 0 ] && [ "${PLAY_DZN:-1}" != 0 ]; }; then
  run_par build_mesa_dzn_chain
fi
if [ "${PLAY_VULKAN:-1}" != 0 ]; then
  run_par build_vulkan_loader
fi
run_par build_gbe
if [ "${PLAY_SELFTEST:-1}" != 0 ]; then
  run_par build_diag_fixtures
fi
wait_par || exit 1

# Phase C: manifest staging, version stamp, cert generation, and package signing.
cp -r "$here/Assets" "$here/AppxManifest.xml" "$out/layout/"
# Runtime tests consume this layout directly and do not need an MSIX or signing tools.
if [ "${PLAY_LAYOUT_ONLY:-0}" = 1 ]; then
  echo "Play runtime layout ready: $out/layout"
  exit 0
fi
# PACKAGE_VERSION=a.b.c.d (set by `xn console`) stamps only the packaged copy; the tracked manifest is untouched.
if [ -n "${PACKAGE_VERSION:-}" ]; then
  [[ $PACKAGE_VERSION =~ ^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "PACKAGE_VERSION must be a.b.c.d" >&2; exit 2; }
  sed -i -E "s/(<Identity [^>]*Version=\")[0-9.]+(\")/\1$PACKAGE_VERSION\2/" "$out/layout/AppxManifest.xml"
fi
# test certificate (subject must equal manifest Publisher); created once, never committed
# A cert from before the publisher rename (or any other subject) is replaced.
if [ ! -f "$out/test.pfx" ] || ! openssl x509 -in "$out/test.pem" -noout -subject 2>/dev/null | grep -q "CN *= *xboxnative-dev"; then
  openssl req -x509 -newkey rsa:2048 -nodes -keyout "$out/test.key" -out "$out/test.pem" -days 825 -subj "/CN=xboxnative-dev" \
    -addext "basicConstraints=critical,CA:FALSE" -addext "keyUsage=critical,digitalSignature" -addext "extendedKeyUsage=codeSigning,1.3.6.1.5.5.7.3.3" 2>/dev/null
  openssl pkcs12 -export -out "$out/test.pfx" -inkey "$out/test.key" -in "$out/test.pem" -passout pass:test
  openssl x509 -in "$out/test.pem" -outform DER -out "$out/test.cer"
fi
rm -f "$out/xbtest.msix" "$out/xbtest-unsigned.msix"
makemsix pack -d "$out/layout" -p "$out/xbtest-unsigned.msix"
osslsigncode sign -pkcs12 "$out/test.pfx" -pass test -h sha256 -in "$out/xbtest-unsigned.msix" -out "$out/xbtest.msix"
ls -l "$out/xbtest.msix"
