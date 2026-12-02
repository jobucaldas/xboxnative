#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# build-fna.sh [outdir] -> pinned FNA plus XNA ABI forwarding assemblies.
# Requires git, xbuild, mcs and Mono 6.x. Source and generated assemblies are never committed.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
out=${1:-$root/out/fna}
for t in git xbuild mcs; do command -v "$t" >/dev/null || { echo "missing tool: $t (use nix shell nixpkgs#mono)" >&2; exit 2; }; done
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"
XNA_LIBS=(
  Microsoft.Xna.Framework
  Microsoft.Xna.Framework.Avatar
  Microsoft.Xna.Framework.Game
  Microsoft.Xna.Framework.GamerServices
  Microsoft.Xna.Framework.Graphics
  Microsoft.Xna.Framework.Input.Touch
  Microsoft.Xna.Framework.Net
  Microsoft.Xna.Framework.Storage
  Microsoft.Xna.Framework.Video
  Microsoft.Xna.Framework.Xact
)
FNA_LICENSES=(
  LICENSE-FNA.txt LICENSE-lzxdecoder.txt LICENSE-monoxna.txt LICENSE-FNA-NetStub.txt
  LICENSE-FAudio.txt LICENSE-FAudio-CSharp.txt LICENSE-FNA3D.txt
  LICENSE-SDL2-CS.txt LICENSE-SDL3-CS.txt LICENSE-Theorafile.txt LICENSE-dav1dfile.txt
)
repo_line() { grep -E "^$1[[:space:]]" "$root/deps.pin"; }
ensure_mono_dllmaps() {
  # Mono resolves native imports by the managed assembly name; keep the target names compatible with Play's runtime DLL search.
  local mono_config="$out/../mono/etc/mono/config"
  if [[ -f $mono_config ]]; then
    python3 -I - "$mono_config" <<'PY'
from pathlib import Path
import sys
path = Path(sys.argv[1])
text = path.read_text(encoding="utf-8")
entries = (
    '<dllmap dll="FNA3D" os="windows" target="FNA3D.dll"/>',
    '<dllmap dll="FAudio" os="windows" target="FAudio.dll"/>',
    '<dllmap dll="SDL2" os="windows" target="SDL2.dll"/>',
    '<dllmap dll="SDL3" os="windows" target="SDL3.dll"/>',
    '<dllmap dll="libtheorafile" os="windows" target="libtheorafile.dll"/>',
    '<dllmap dll="dav1dfile" os="windows" target="dav1dfile.dll"/>',
)
close = text.rfind("</configuration>")
if close < 0:
    raise SystemExit("Mono config has no closing </configuration>")
missing = [entry for entry in entries if entry not in text]
if missing:
    text = text[:close] + "\n" + "\n".join("  " + entry for entry in missing) + "\n" + text[close:]
    path.write_text(text, encoding="utf-8")
PY
  fi
}

stamp_dir="${STAMP_DIR:-$out}"
mkdir -p "$out" "$stamp_dir"
stamp="$stamp_dir/.fna.stamp"
stamp_key=$(
  {
    grep -E '^(fna|fna-netstub|fna-faudio|fna-fna3d|fna-sdl2-cs|fna-sdl3-cs|fna-theorafile|fna-dav1dfile)[[:space:]]' "$root/deps.pin"
    sha256sum "${BASH_SOURCE[0]}"
    xbuild /version 2>/dev/null | head -n1 || true
    mcs --version 2>/dev/null | head -n1 || true
  } | sha256sum | awk '{print $1}'
)
fna_cached() {
  [[ "${FORCE_REBUILD:-0}" != 1 && -f "$stamp" ]] || return 1
  [[ "$(cat "$stamp")" == "$stamp_key" ]] || return 1
  local f
  for f in FNA.dll FNA.dll.config FNA.NetStub.dll SOURCE.txt "${FNA_LICENSES[@]}"; do
    [[ -s "$out/$f" ]] || return 1
  done
  for f in "${XNA_LIBS[@]}"; do
    [[ -s "$out/$f.dll" ]] || return 1
  done
}
if fna_cached; then
  ensure_mono_dllmaps
  printf 'FNA 26.11 assemblies (cached) -> %s\n' "$out"
  exit 0
fi

pin_git_repo() {
  local key=$1 dest=$2 url=$3 rev=$4 tag=${5:-}
  if [[ -d $dest/.git && "$(git -C "$dest" rev-parse HEAD 2>/dev/null || true)" == "$rev" ]]; then
    if [[ -z $tag ]] || git -C "$dest" describe --tags --exact-match HEAD 2>/dev/null | grep -Fxq "$tag"; then
      return 0
    fi
  fi
  if [[ ! -d $dest/.git ]]; then
    rm -rf "$dest"
    mkdir -p "$(dirname "$dest")"
    git clone -q --no-checkout "$url" "$dest"
  fi
  git -C "$dest" fetch -q --depth=1 origin "$rev"
  git -C "$dest" checkout -q --detach "$rev"
  [[ $(git -C "$dest" rev-parse HEAD) == "$rev" ]] || { echo "$key checkout mismatch" >&2; exit 1; }
  if [[ -n $tag ]]; then
    git -C "$dest" fetch -q --depth=1 origin "refs/tags/$tag:refs/tags/$tag"
    git -C "$dest" describe --tags --exact-match HEAD | grep -Fxq "$tag"
  fi
}
clone_pin() {
  local key=$1 dest=$2 line url rev tag
  line=$(repo_line "$key") || { echo "$key missing from deps.pin" >&2; exit 2; }
  read -r _ url rev tag <<<"$line"
  pin_git_repo "$key" "$dest" "$url" "$rev" "${tag:-}"
}
cache="$root/third_party/fna"
mkdir -p "$cache" "$out"
rm -f "$stamp"
fna="$cache/FNA"; netstub="$cache/FNA.NetStub-src"
clone_pin fna "$fna"
clone_pin fna-netstub "$netstub"
# Materialize only the submodules pinned by the FNA 26.11 git tree.
for entry in 'lib/FAudio fna-faudio' 'lib/FNA3D fna-fna3d' 'lib/SDL2-CS fna-sdl2-cs' 'lib/SDL3-CS fna-sdl3-cs' 'lib/Theorafile fna-theorafile' 'lib/dav1dfile fna-dav1dfile'; do
  read -r path key <<<"$entry"
  line=$(repo_line "$key") || { echo "$key missing from deps.pin" >&2; exit 2; }
  read -r _ url rev <<<"$line"
  pin_git_repo "$key" "$fna/$path" "$url" "$rev"
done
# The ABI solution expects FNA.NetStub next to the FNA checkout.
rm -rf "$fna/../FNA.NetStub"
ln -s "$netstub" "$fna/../FNA.NetStub"
xbuild "$netstub/FNA.NetStub.csproj" /p:Configuration=Release /p:Platform=AnyCPU /verbosity:minimal
xbuild "$fna/FNA.csproj" /p:Configuration=Release /p:Platform=AnyCPU /verbosity:minimal
mkdir -p "$out"
cp "$fna/bin/Release/FNA.dll" "$fna/bin/Release/FNA.dll.config" "$out/"
cp "$netstub/bin/Release/FNA.NetStub.dll" "$out/"
ensure_mono_dllmaps
# Build all official XNA 4 name forwarders against FNA and the pinned network stubs.
pids=()
wait_all() {
  local rc=0 p
  for p in "${pids[@]}"; do wait "$p" || rc=1; done
  pids=()
  return "$rc"
}
for name in "${XNA_LIBS[@]}"; do
  mcs -nologo -target:library -r:"$out/FNA.dll" -r:"$out/FNA.NetStub.dll" \
    -out:"$out/$name.dll" "$fna/abi/$name.cs" &
  pids+=($!)
  if (( ${#pids[@]} >= JOBS )); then
    head="${pids[0]}"
    pids=("${pids[@]:1}")
    if ! wait "$head"; then
      wait_all || true
      exit 1
    fi
  fi
done
wait_all
cp "$fna/licenses/LICENSE" "$out/LICENSE-FNA.txt"
cp "$fna/licenses/lzxdecoder.LICENSE" "$out/LICENSE-lzxdecoder.txt"
cp "$fna/licenses/monoxna.LICENSE" "$out/LICENSE-monoxna.txt"
cp "$netstub/LICENSE" "$out/LICENSE-FNA-NetStub.txt"
cp "$fna/lib/FAudio/LICENSE" "$out/LICENSE-FAudio.txt"
cp "$fna/lib/FAudio/csharp/LICENSE" "$out/LICENSE-FAudio-CSharp.txt"
cp "$fna/lib/FNA3D/LICENSE" "$out/LICENSE-FNA3D.txt"
cp "$fna/lib/SDL2-CS/LICENSE" "$out/LICENSE-SDL2-CS.txt"
cp "$fna/lib/SDL3-CS/LICENSE" "$out/LICENSE-SDL3-CS.txt"
cp "$fna/lib/Theorafile/csharp/LICENSE" "$out/LICENSE-Theorafile.txt"
cp "$fna/lib/dav1dfile/LICENSE" "$out/LICENSE-dav1dfile.txt"
printf 'FNA 26.11 source %s\nFNA.NetStub source %s\n' \
  "$(git -C "$fna" rev-parse HEAD)" "$(git -C "$netstub" rev-parse HEAD)" > "$out/SOURCE.txt"
printf '%s\n' "$stamp_key" > "$stamp"
printf 'FNA 26.11 assemblies -> %s\n' "$out"
