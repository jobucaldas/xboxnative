#!/usr/bin/env bash
# Off-device (Wine) contracts of host/d3d11_diag.h on a native d3d11 device.
# Two runs: the failed-call log, then the draw summary. Separate processes
# because Wine 11.0 faults at teardown when one process both logs failures and
# draws on a real device.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p out/graphics-tests
# A NixOS mingw gcc keeps libstdc++'s gthread behind mcfgthread; point at the
# dev output when the environment names it (a distro mingw needs neither).
extra=()
[[ -n ${MCFG_INC:-} ]] && extra+=(-I"$MCFG_INC")
[[ -n ${MCFG_LIB:-} ]] && extra+=(-L"$MCFG_LIB")
x86_64-w64-mingw32-g++ -std=c++17 -O2 -static -Wall -Wextra "${extra[@]}" tests/d3d11-diag.cpp -o out/graphics-tests/d3d11-diag.exe -ld3d11 -ldxgi -ldxguid
# --build-only: the CI gate. Wine's d3d11 cannot be trusted on a runner, but the
# build alone still fails when host/d3d11_diag.h or the fixture drifts apart.
if [[ ${1:-} == --build-only ]]; then
    echo "PASS: d3d11-diag builds (compile and link only; the Wine runs are off-device)"
    exit 0
fi
WINEPREFIX=${PRUN_WINEPREFIX:-/tmp/vis-wine} WINEDEBUG=-all timeout -k 2 60 wine out/graphics-tests/d3d11-diag.exe
WINEPREFIX=${PRUN_WINEPREFIX:-/tmp/vis-wine} WINEDEBUG=-all timeout -k 2 60 wine out/graphics-tests/d3d11-diag.exe draw
WINEPREFIX=${PRUN_WINEPREFIX:-/tmp/vis-wine} WINEDEBUG=-all timeout -k 2 60 wine out/graphics-tests/d3d11-diag.exe deep-nosink
WINEPREFIX=${PRUN_WINEPREFIX:-/tmp/vis-wine} WINEDEBUG=-all timeout -k 2 60 wine out/graphics-tests/d3d11-diag.exe default-nosink
