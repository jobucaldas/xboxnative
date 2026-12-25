#!/bin/bash
# Build only the record API DLL and a CRT-free mapped regression PE.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../.." && pwd)   # repo root: defaults below must not depend on the cwd
export PATH="$HOME/.local/bin:$PATH"
here="$(cd "$(dirname "$0")" && pwd)"   # before cd: callers pass a relative path
cd "$here"
out=${1:-out}; mkdir -p "$out/layout" "$out/obj"
CB=${UWP_CROSSBUILD:-$root/out/uwp-crossbuild}
FORCE_REBUILD="${FORCE_REBUILD:-0}"
mingw_lib=$(dirname "$(x86_64-w64-mingw32-g++ -print-file-name=libkernel32.a)")
if command -v lld-link-19 >/dev/null 2>&1; then link() { lld-link-19 "$@"; }; else link() { lld-link "$@"; }; fi
clang_ver="$("${CLANG_CL:-clang-cl}" --version 2>/dev/null | head -1 || clang-cl --version 2>/dev/null | head -1 || true)"
gxx_ver="$(x86_64-w64-mingw32-g++ --version | head -1)"

uwp_stamp="$({ sha256sum "$here"/core.cpp "$here"/test.cpp "$here"/*.h "$here"/core.def \
  "$here/../gdi32/device_caps.h" "$here/../hid/pad_device.h" \
  "$here/../d3d9/check-unwind-data.py" "$here/build.sh" \
  "$CB/scripts/build.sh" "$CB/include/msvc-compat.h" && \
  printf '%s\n%s\n' "$clang_ver" "$gxx_ver"; } | sha256sum | cut -d' ' -f1)"
uwp_stamp_file="$out/.u32c-uwp.stamp"

if [ "$FORCE_REBUILD" = 1 ] || [ ! -s "$out/layout/uwph-u32c.dll" ] || [ ! -s "$out/layout/u32c-test.exe" ] || \
   [ ! -f "$uwp_stamp_file" ] || [ "$(cat "$uwp_stamp_file")" != "$uwp_stamp" ]; then
  rm -f "$uwp_stamp_file"
  UWP_OBJ_DIR="$out/u32c-obj" "$CB/scripts/build.sh" --uwp --out "$out/layout/uwph-u32c.dll" --link-arg /dll --link-arg /def:core.def core.cpp -- /MT /O2 /DNDEBUG &
  p1=$!
  (
    printf "LIBRARY uwph-u32c.dll\nEXPORTS\n uwph_atom_add\n uwph_atom_find\n uwph_atom_delete\n uwph_u32c_key_event\n uwph_u32c_input_set_fallback\n uwph_u32c_input_release_all\n uwph_u32c_synthetic_key\n uwph_u32c_synthetic_release_all\n uwph_u32c_input_totals\n uwph_u32c_input_key\n uwph_u32c_input_pointer\n uwph_u32c_input_wheel\n uwph_u32c_raw_key\n uwph_u32c_raw_mouse\n uwph_u32c_pads\n uwph_u32c_pads_test\n uwph_u32c_pads_test_end\n uwph_u32c_pads_current\n" > "$out/obj/atoms.def"
    x86_64-w64-mingw32-dlltool -d "$out/obj/atoms.def" -l "$out/obj/atoms.a"
    # Unwind tables stay ON: Play maps this PE and calls its entry in the launcher's
    # process, so a fault inside it must be unwindable or the launcher dies with no
    # crash record (see src/xbox-test/uwph/d3d9/build.sh).
    x86_64-w64-mingw32-g++ -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -c -Os -fno-stack-protector -fno-exceptions -fno-rtti test.cpp -o "$out/obj/test.obj"
    link /nodefaultlib /entry:u32c_entry /subsystem:windows,6.02 /appcontainer /dynamicbase /nxcompat /out:"$out/layout/u32c-test.exe" "$out/obj/test.obj" /libpath:"$mingw_lib" libkernel32.a libuser32.a "$out/obj/atoms.a"
    python3 -I "$here/../d3d9/check-unwind-data.py" "$out/layout/u32c-test.exe"
  ) &
  p2=$!
  rc=0
  wait "$p1" || rc=1
  wait "$p2" || rc=1
  [ "$rc" -eq 0 ] || exit 1
  printf '%s\n' "$uwp_stamp" > "$uwp_stamp_file"
fi

if [ "${UWPH_USER32_SKIP_OFFDEVICE:-0}" != 1 ]; then
  off_stamp="$({ sha256sum "$here/offdevice.cpp" "$here/../../app/host/wxl_mapper.h" \
    "$here/../../shared/wine_load_config.h" "$here/../../shared/msvc_load_config.h" \
    "$here/build.sh" "$CB/scripts/build.sh" "$CB/include/msvc-compat.h" && printf '%s\n' "$clang_ver"; } | sha256sum | cut -d' ' -f1)"
  off_stamp_file="$out/.u32c-offdevice.stamp"
  if [ "$FORCE_REBUILD" = 1 ] || [ ! -s "$out/layout/u32c-offdevice.exe" ] || \
     [ ! -f "$off_stamp_file" ] || [ "$(cat "$off_stamp_file")" != "$off_stamp" ]; then
    rm -f "$off_stamp_file"
    # Off-device only (desktop Win32, not UWP): maps uwph-u32c.dll through the real
    # wxl loader with desktop VirtualAlloc/VirtualProtect, then runs u32c-test.exe's
    # entry against it. Exercises this lane's logic before any console window.
    UWP_OBJ_DIR="$out/offdevice-obj" "$CB/scripts/build.sh" --out "$out/layout/u32c-offdevice.exe" offdevice.cpp -- /MT /O1 /EHsc
    printf '%s\n' "$off_stamp" > "$off_stamp_file"
  fi
fi
