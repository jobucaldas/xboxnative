#!/bin/bash
# Builds Play's DirectSound compatibility DLL on the console's XAudio2 engine.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
out="${1:?output directory required}"
stamp_dir="${STAMP_DIR:-$out}"
mkdir -p "$out" "$stamp_dir"
stamp_file="$stamp_dir/.dsound.stamp"
stamp="$({ sha256sum "$here/dsound.cpp" "$here/dsound.def" "$here/ring.h" "${BASH_SOURCE[0]}"; x86_64-w64-mingw32-g++ --version | head -1; } | sha256sum | cut -d' ' -f1)"
if [ "${FORCE_REBUILD:-0}" != 1 ] && [ -s "$out/dsound.dll" ] && [ -f "$stamp_file" ] && [ "$(cat "$stamp_file")" = "$stamp" ]; then
  exit 0
fi
rm -f "$stamp_file"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mingw_lib=$(dirname "$(x86_64-w64-mingw32-g++ -print-file-name=libkernel32.a)")
x86_64-w64-mingw32-g++ -c -O2 -std=c++17 -fno-builtin -fno-tree-loop-distribute-patterns \
    -fno-exceptions -fno-rtti -fno-stack-protector -Wall -Wextra -Wno-unused-parameter \
    "$here/dsound.cpp" -o "$work/dsound.obj"
if command -v lld-link-19 >/dev/null 2>&1; then link() { lld-link-19 "$@"; }; else link() { lld-link "$@"; }; fi
link /dll /noentry /nodefaultlib /subsystem:windows,6.02 /appcontainer /dynamicbase /nxcompat \
    /def:"$here/dsound.def" /out:"$out/dsound.dll" "$work/dsound.obj" /libpath:"$mingw_lib" libkernel32.a libuuid.a
rwx=$(llvm-readobj --sections "$out/dsound.dll" | awk '/Name: \./{n=$2;w=0;x=0} /IMAGE_SCN_MEM_WRITE/{w=1} /IMAGE_SCN_MEM_EXECUTE/{x=1} /^ *\]$/{if(w&&x)print n}')
[[ -z $rwx ]] || { echo "dsound.dll has writable code section(s): $rwx" >&2; exit 1; }
for name in DirectSoundCreate DirectSoundCreate8 DirectSoundEnumerateA DirectSoundEnumerateW DirectSoundCaptureCreate DirectSoundCaptureCreate8 DirectSoundCaptureEnumerateA DirectSoundCaptureEnumerateW DirectSoundFullDuplexCreate GetDeviceID waveOutGetNumDevs waveOutGetDevCapsA waveOutGetDevCapsW waveOutOpen waveOutPrepareHeader waveOutWrite waveOutUnprepareHeader waveOutReset waveOutClose waveOutGetPosition waveOutPause waveOutRestart waveOutSetVolume waveOutGetVolume waveInGetNumDevs waveInGetDevCapsA waveInGetDevCapsW waveInGetPosition waveInOpen waveInClose waveInPrepareHeader waveInUnprepareHeader waveInAddBuffer waveInReset waveInStart waveInStop; do
    llvm-readobj --coff-exports "$out/dsound.dll" | grep "Name: ${name}$" >/dev/null || { echo "dsound.dll does not export $name" >&2; exit 1; }
done
for ordinal in 1 2 3 6 7 8 9 10 11 12; do
    llvm-readobj --coff-exports "$out/dsound.dll" | grep "Ordinal: $ordinal$" >/dev/null || { echo "dsound.dll does not export ordinal $ordinal" >&2; exit 1; }
done
printf '%s\n' "$stamp" > "$stamp_file"
