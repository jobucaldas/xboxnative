#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Every patches/mesa-src/*.patch must apply, in order, with `patch --fuzz=0` (what build-mesa-d3d12.sh and
# build-mesa-dzn.sh do) to the Mesa tarball pinned in deps.pin. A hunk whose context does not match the pinned
# source breaks both Mesa builds on any clean tree, and nothing else in CI notices (the recipe tests are dry runs).
# Uses the build scripts' cached tarball when present, otherwise downloads the pinned one into a temp dir and
# verifies its SHA-256 first. Only the files the patches touch are extracted.
set -euo pipefail
root="$(cd "$(dirname "$0")/../../.." && pwd)"
read -r url sha < <(awk '$1=="mesa-src"{print $2, $3}' "$root/deps.pin")
[[ -n ${url:-} && ${sha:-} =~ ^[0-9a-f]{64}$ ]] || { echo "FAIL deps.pin has no mesa-src pin"; exit 1; }
read -r mirror_url mirror_sha < <(awk '$1=="mesa-src-mirror"{print $2, $3}' "$root/deps.pin") || true
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
base="$(basename "$url")"
local_tar="$root/third_party/mesa-d3d12-build/$base"
cache_dir="${MESA_TARBALL_CACHE_DIR:-${RUNNER_TEMP:+$RUNNER_TEMP/mesa-tarball}}"
cached_tar="${cache_dir:+$cache_dir/$base}"
downloaded=0
if [[ -f $local_tar ]]; then
  tar_file="$local_tar"
elif [[ -n $cached_tar && -f $cached_tar ]] && echo "$sha  $cached_tar" | sha256sum -c - >/dev/null 2>&1; then
  tar_file="$cached_tar"
else
  tar_file="$tmp/$base"
  curl_flags=(--proto '=https' --connect-timeout 15 --speed-limit 1024 --speed-time 30 --max-time 300 --retry 2 --retry-delay 5 --retry-all-errors)
  if ! curl -fsSL "${curl_flags[@]}" -o "$tar_file" "$url"; then
    if [[ -n ${mirror_url:-} && ${mirror_sha:-} == "$sha" ]]; then
      rm -f "$tar_file"
      curl -fsSL "${curl_flags[@]}" -o "$tar_file" "$mirror_url"
    else
      exit 1
    fi
  fi
  downloaded=1
fi
echo "$sha  $tar_file" | sha256sum -c - >/dev/null || { echo "FAIL SHA-256 mismatch for $tar_file"; exit 1; }
if [[ $downloaded -eq 1 && -n $cached_tar ]]; then
  if mkdir -p "$cache_dir" 2>/dev/null; then
    cache_tmp="$cache_dir/.$base.tmp.$$"
    if ! { cp "$tar_file" "$cache_tmp" && mv -f "$cache_tmp" "$cached_tar"; }; then
      rm -f "$cache_tmp"
    fi
  fi
fi
top=$(basename "$url" .tar.xz)
patches=("$root"/patches/mesa-src/*.patch)
# Paths each patch edits (the `+++` side), minus the a/ b/ prefix; files a patch creates are not in the tarball.
mapfile -t files < <(grep -h '^+++ ' "${patches[@]}" | awk '{print $2}' | sed 's#^b/##' | sort -u)
mkdir "$tmp/src"
tar -C "$tmp/src" -xf "$tar_file" "${files[@]/#/$top/}" 2>/dev/null || true
for p in "${patches[@]}"; do
  patch --batch --fuzz=0 -d "$tmp/src/$top" -p1 <"$p" >"$tmp/patch.log" 2>&1 \
    || { echo "FAIL $(basename "$p") does not apply to $top with --fuzz=0"; tail -5 "$tmp/patch.log"; exit 1; }
done
echo "MESA PATCHES PASS: ${#patches[@]} patches apply in order to $top with --fuzz=0"
