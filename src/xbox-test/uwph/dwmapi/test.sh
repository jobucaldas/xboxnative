#!/bin/bash
# Off-device Wine differential and guest-record host regression. No console use.
set -euo pipefail
cd "$(dirname "$0")"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
x86_64-w64-mingw32-g++ -std=c++17 -O2 -static test.cpp -o "$work/dwmapi-test.exe"
if [[ -f ../../app/out/layout/uwph-u32c.dll ]]; then
    records=$(realpath ../../app/out/layout/uwph-u32c.dll)
else
    records=$(realpath ../user32/out/layout/uwph-u32c.dll)
fi
[[ -f "$records" ]] || { echo "FAIL: uwph-u32c.dll not found ($records)" >&2; exit 1; }
result=0
WINEDEBUG=-all timeout -k 5s 30s wine "$work/dwmapi-test.exe" "$(WINEDEBUG=-all timeout 10s winepath -w "$records")" > "$work/wine.log" 2>&1 || result=$?
cat "$work/wine.log"
(( result == 0 )) || exit "$result"
if grep -Eq 'wine: Unhandled (page fault|exception)' "$work/wine.log"; then
    echo 'FAIL: Wine reported an unhandled fault despite exit 0' >&2
    exit 1
fi
