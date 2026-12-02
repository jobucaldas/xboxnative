#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# fetch-mono.sh [outdir] -> Mono's x64 runtime, .NET 4.5 BCL and MIT licence.
# The installer and extracted runtime are build inputs only; never commit them.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
out=${1:-$root/out/mono}
read -r _ url sha < <(grep -E '^mono-win-x64[[:space:]]' "$root/deps.pin") || { echo "mono-win-x64 missing from deps.pin" >&2; exit 2; }
read -r _ lurl lsha < <(grep -E '^mono-license[[:space:]]' "$root/deps.pin") || { echo "mono-license missing from deps.pin" >&2; exit 2; }
for t in curl sha256sum msiextract; do command -v "$t" >/dev/null || { echo "missing tool: $t" >&2; exit 2; }; done
cache="$root/third_party/mono/${sha:0:16}"
stamp_dir="${STAMP_DIR:-$out}"
mkdir -p "$cache" "$out" "$stamp_dir"
stamp="$stamp_dir/.mono.stamp"
stamp_key="$sha $lsha $(sha256sum "${BASH_SOURCE[0]}" | awk '{print $1}')"
if [[ "${FORCE_REBUILD:-0}" != 1 && -f "$stamp" \
   && -s "$out/mono-2.0-sgen.dll" && -s "$out/MonoPosixHelper.dll" && -s "$out/libmono-btls-shared.dll" \
   && -d "$out/lib/mono/4.5" && -s "$out/etc/mono/config" && -d "$out/etc/mono/4.5" \
   && -s "$out/LICENSE" && -s "$out/SOURCE.txt" ]] \
   && [[ "$(cat "$stamp")" == "$stamp_key" ]]; then
  echo "Mono 6.12.0.206 x64 runtime (cached) -> $out"
  exit 0
fi
rm -f "$stamp"
fetch() { # url sha file
  if [[ ! -f $3 ]]; then curl -fsSL --retry 2 -o "$3.part" "$1"; mv "$3.part" "$3"; fi
  echo "$2  $3" | sha256sum -c - >/dev/null || { echo "SHA-256 mismatch for $3; deleting" >&2; rm -f "$3"; exit 1; }
}
archive="$cache/$(basename "$url")"
fetch "$url" "$sha" "$archive"
fetch "$lurl" "$lsha" "$cache/LICENSE"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/mono-extract.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
msiextract --directory "$tmp" "$archive" >/dev/null
mono="$tmp/Mono"
[[ -f "$mono/bin/mono-2.0-sgen.dll" && -d "$mono/lib/mono/4.5" && -d "$mono/etc/mono" ]] || {
  echo "Mono MSI has an unexpected runtime layout" >&2; exit 1;
}
mkdir -p "$out/lib/mono" "$out/etc/mono"
cp "$mono/bin/mono-2.0-sgen.dll" "$mono/bin/MonoPosixHelper.dll" "$mono/bin/libmono-btls-shared.dll" "$out/"
cp -R "$mono/lib/mono/4.5" "$out/lib/mono/"
cp "$mono/etc/mono/config" "$out/etc/mono/config"
cp -R "$mono/etc/mono/4.5" "$out/etc/mono/"
cp "$cache/LICENSE" "$out/LICENSE"
printf 'Mono 6.12.0.206 Windows x64\nsource %s\nsha256 %s\nlicense MIT (LICENSE)\n' "$url" "$sha" > "$out/SOURCE.txt"
printf '%s\n' "$stamp_key" > "$stamp"
echo "Mono 6.12.0.206 x64 runtime and .NET 4.5 BCL -> $out"
