#!/bin/bash
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
out="${1:?output directory required}"
stamp_dir="${STAMP_DIR:-$out}"
mkdir -p "$out" "$stamp_dir"
mingw_lib=$(dirname "$(x86_64-w64-mingw32-g++ -print-file-name=libkernel32.a)")
if command -v lld-link-19 >/dev/null 2>&1; then link() { lld-link-19 "$@"; }; else link() { lld-link "$@"; }; fi
stamp_file="$stamp_dir/.audio-tone.stamp"
stamp="$({ sha256sum "$here/tone.cpp" "${BASH_SOURCE[0]}"; x86_64-w64-mingw32-g++ --version | head -1; } | sha256sum | cut -d' ' -f1)"
if [ "${FORCE_REBUILD:-0}" != 1 ] && [ -s "$out/audio-tone.dll" ] && [ -f "$stamp_file" ] && [ "$(cat "$stamp_file")" = "$stamp" ]; then
  exit 0
fi
rm -f "$stamp_file"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
x86_64-w64-mingw32-g++ -c -O2 -fno-exceptions -fno-rtti -fno-stack-protector "$here/tone.cpp" -o "$work/audio-tone.obj"
link /dll /noentry /nodefaultlib /subsystem:windows,6.02 /appcontainer /dynamicbase /nxcompat /implib:"$work/audio-tone.lib" /out:"$out/audio-tone.dll" "$work/audio-tone.obj" /libpath:"$mingw_lib" libkernel32.a libole32.a
printf '%s\n' "$stamp" > "$stamp_file"
