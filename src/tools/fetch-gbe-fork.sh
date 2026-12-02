#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# fetch-gbe-fork.sh [outdir] -> <outdir>/steam_api*.dll, steamclient*.dll, LICENSE, SOURCE.txt (default: out/gbe-fork)
# Fetches the pinned gbe_fork release (`gbe-fork-win`, `gbe-fork-license` in deps.pin, SHA-256 verified) and
# extracts the regular x64/x86 Steam API providers and the emulated x64/x86 Steam clients (for SteamStub games).
# gbe_fork is LGPL-3.0. Outputs are git-ignored and must never be committed.
# Needs: curl, 7z, sha256sum. Cache: third_party/gbe-fork/<sha prefix>/ (git-ignored).
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
out=${1:-$root/out/gbe-fork}
read -r _ url sha < <(grep -E '^gbe-fork-win[[:space:]]' "$root/deps.pin") || { echo "gbe-fork-win missing from deps.pin" >&2; exit 2; }
read -r _ lurl lsha < <(grep -E '^gbe-fork-license[[:space:]]' "$root/deps.pin") || { echo "gbe-fork-license missing from deps.pin" >&2; exit 2; }
for t in curl 7z sha256sum; do command -v "$t" >/dev/null || { echo "missing tool: $t" >&2; exit 2; }; done
work=$root/third_party/gbe-fork/${sha:0:16}; mkdir -p "$work" "$out"
stamp="$out/.gbe-fork.stamp"
stamp_key="$sha $lsha $(sha256sum "${BASH_SOURCE[0]}" | awk '{print $1}')"
if [[ "${FORCE_REBUILD:-0}" != 1 && -f "$stamp" \
   && -s "$out/steam_api64.dll" && -s "$out/steam_api.dll" \
   && -s "$out/steamclient64.dll" && -s "$out/steamclient.dll" \
   && -s "$out/LICENSE" && -s "$out/SOURCE.txt" ]] \
   && [[ "$(cat "$stamp")" == "$stamp_key" ]]; then
  echo "gbe_fork (cached) -> $out"
  exit 0
fi
rm -f "$stamp"
fetch() { # url sha file
  if [[ ! -f $3 ]]; then curl -fsSL -o "$3.part" "$1"; mv "$3.part" "$3"; fi
  echo "$2  $3" | sha256sum -c - >/dev/null || { echo "SHA-256 mismatch for $3; deleting" >&2; rm -f "$3"; exit 1; }
}
fetch "$url" "$sha" "$work/$(basename "$url")"
fetch "$lurl" "$lsha" "$work/LICENSE"
rm -rf "$work/x"; 7z x -y -o"$work/x" "$work/$(basename "$url")" 'release/regular/x64/steam_api64.dll' \
  'release/regular/x86/steam_api.dll' 'release/steamclient_experimental/steamclient64.dll' \
  'release/steamclient_experimental/steamclient.dll' >/dev/null
cp "$work/x/release/regular/x64/steam_api64.dll" "$work/x/release/regular/x86/steam_api.dll" \
  "$work/x/release/steamclient_experimental/steamclient64.dll" "$work/x/release/steamclient_experimental/steamclient.dll" \
  "$work/LICENSE" "$out/"
# Static export-table audit of the two providers (core + custom-signaling exports). It only reports, so a provider
# without the custom-signaling exports is logged and the fetch still succeeds. Nothing is executed or loaded.
if command -v python3 >/dev/null; then
  python3 -I "$root/src/tools/check-steam-provider-exports.py" "$out/steam_api64.dll" || echo "note: steam_api64.dll export audit could not run" >&2
  python3 -I "$root/src/tools/check-steam-provider-exports.py" "$out/steam_api.dll" || echo "note: steam_api.dll export audit could not run" >&2
else
  echo "note: python3 not found, skipping the steam_api export audit" >&2
fi
printf 'gbe_fork %s\nsha256 %s\nlicense LGPL-3.0 (LICENSE)\nsource https://github.com/Detanup01/gbe_fork/tree/%s\n' \
  "$url" "$sha" "$(basename "$(dirname "$url")")" > "$out/SOURCE.txt"
printf '%s\n' "$stamp_key" > "$stamp"
echo "gbe_fork steam_api64.dll, steam_api.dll, steamclient64.dll, steamclient.dll -> $out"
