#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Static contract for the d3d11 fixture's compute and tessellation passes
# (off-device, no Wine, source only; the Wine run is play-d3d11.exe itself).
#  - stage_bytecode.h is exactly what embed.py regenerates from the checked-in
#    .dxbc files, and each blob is a DXBC container whose program type matches
#    its stage (cs, vs, hs, ds, ps);
#  - the HLSL keeps the shape the pixels/words are checked against;
#  - the fixture runs compute then tessellation after GS-HALO PASS and before the
#    Wine verdict, dispatches two groups, draws a 4-control-point patch list, and
#    each pass logs and returns its own exit codes;
#  - the plan maps the mismatch codes to BLOCKED and leaves creation/Map FAIL.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
f="$here/play-d3d11.cpp"
shaders="$here/../../uwph/host/shaders"
fail(){ echo "FAIL $*"; exit 1; }

work=$(mktemp -d "${TMPDIR:-/tmp}/compute-tess.XXXXXX")
trap 'rm -rf "$work"' EXIT
cp "$shaders"/embed.py "$shaders"/*.dxbc "$work"/
python3 -I "$work/embed.py"
cmp -s "$work/stage_bytecode.h" "$shaders/stage_bytecode.h" \
    || fail "stage_bytecode.h differs from what embed.py generates from the checked-in .dxbc files"

# DXBC program type is the high half of the first SHEX/SHDR dword: ps 0, vs 1, hs 3, ds 4, cs 5.
python3 -I - "$shaders" <<'EOF' || fail "a stage blob is not a DXBC container of the expected program type"
import struct, sys
from pathlib import Path
want = {'cs_pattern': 5, 'tess_vs': 1, 'tess_hs': 3, 'tess_ds': 4, 'tess_ps': 0}
for name, ptype in want.items():
    b = (Path(sys.argv[1]) / f'{name}.dxbc').read_bytes()
    if b[:4] != b'DXBC':
        sys.exit(f'{name}: not DXBC')
    chunks = struct.unpack_from('<I', b, 28)[0]
    got = None
    for i in range(chunks):
        off = struct.unpack_from('<I', b, 32 + 4 * i)[0]
        if b[off:off + 4] in (b'SHEX', b'SHDR'):
            got = struct.unpack_from('<I', b, off + 8)[0] >> 16
    if got != ptype:
        sys.exit(f'{name}: program type {got}, want {ptype}')
EOF

c="$shaders/cs_pattern.hlsl"
grep -q 'RWByteAddressBuffer dst : register(u0)' "$c" || fail "cs_pattern.hlsl lost its raw UAV"
grep -q '\[numthreads(32, 1, 1)\]' "$c" || fail "cs_pattern.hlsl lost numthreads(32, 1, 1)"
grep -q 'SV_DispatchThreadID' "$c" || fail "cs_pattern.hlsl no longer depends on SV_DispatchThreadID"
t="$shaders/tess.hlsl"
for want in '\[domain("quad")\]' '\[partitioning("integer")\]' '\[outputcontrolpoints(4)\]' \
            'SV_TessFactor' 'SV_InsideTessFactor' 'SV_DomainLocation'; do
    grep -q "$want" "$t" || fail "tess.hlsl lost $want"
done

line(){ grep -n -- "$1" "$f" | head -1 | cut -d: -f1 || true; }
halo_pass=$(line 'PLAY-D3D11 GS-HALO PASS')
compute_call=$(line 'compute_stage(device,context))return rc')
tess_call=$(line 'tess_stage(device,context,rtv,target,staging))return rc')
wine_verdict=$(line 'BLOCKED wine-host')
for v in halo_pass compute_call tess_call wine_verdict; do
    [[ -n ${!v} ]] || fail "fixture is missing the step: $v"
done
prev=0
for v in halo_pass compute_call tess_call wine_verdict; do
    (( ${!v} > prev )) || fail "step $v (line ${!v}) is out of order"
    prev=${!v}
done

cfn=$(line 'static DWORD compute_stage(')
tfn=$(line 'static DWORD tess_stage(')
entry=$(line '^DWORD d3d_entry()')
[[ -n $cfn && -n $tfn && -n $entry ]] || fail "fixture is missing a stage function"
comp=$(sed -n "${cfn},$((tfn-1))p" "$f")
tess=$(sed -n "${tfn},$((entry-1))p" "$f")
grep -q 'Dispatch(2,1,1)' <<<"$comp" || fail "compute pass does not dispatch two groups"
grep -q 'CreateComputeShader(cs_pattern' <<<"$comp" || fail "compute pass does not use cs_pattern"
grep -q 'csOut\[i\]!=' <<<"$comp" || fail "compute pass no longer compares every word"
grep -q 'D3D11_PRIMITIVE_TOPOLOGY_4_CONTROL_POINT_PATCHLIST' <<<"$tess" || fail "tess pass lost the 4-control-point patch list"
grep -q 'Draw(4,0)' <<<"$tess" || fail "tess pass lost its one patch draw"
for s in CreateHullShader CreateDomainShader HSSetShader DSSetShader; do
    grep -q "$s" <<<"$tess" || fail "tess pass lost $s"
done
grep -q 'tessMatch' <<<"$tess" || fail "tess pass lost its pixel check"
for m in 'COMPUTE FAIL create' 'COMPUTE FAIL readback-map' 'COMPUTE FAIL pattern-mismatch' 'COMPUTE PASS' \
         'TESS FAIL create' 'TESS FAIL readback-map' 'TESS FAIL pixel-mismatch' 'TESS PASS'; do
    grep -q "PLAY-D3D11 $m" "$f" || fail "fixture does not log: $m"
done
# Each failing stage keeps a code no other stage returns, so a verdict names the step.
for body in "$comp" "$tess"; do
    dup=$(grep -o 'return [0-9]*;' <<<"$body" | grep -v 'return 0;' | sort | uniq -c | awk '$1>1{print $3}')
    [[ -z $dup ]] || fail "a stage reuses an exit code: $dup"
done
# Check every whole-word numeric use outside comments so lambda arguments like
# runSoRoute(..., 96, 97, 98) cannot collide silently with new stage codes.
code_only=$(python3 - "$f" <<'PYEOF'
import re, sys
src = open(sys.argv[1]).read()
src = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
src = re.sub(r"//.*", "", src)
src = re.sub(r'"(?:\\.|[^"\\])*"', '""', src)
print(src)
PYEOF
)
for code in 99 100 101 102 103 104; do
    [[ $(grep -c "return $code;" "$f") == 1 ]] || fail "exit code $code is not returned exactly once in the fixture"
    uses=$(grep -oE "\b$code\b" <<<"$code_only" | wc -l)
    [[ $uses == 1 ]] || fail "exit code $code collides with another numeric use in play-d3d11.cpp (count=$uses)"
done

plan="$here/../selftest_plan.h"
grep -q 'code == 104) return "BLOCKED compute-readback"' "$plan" || fail "selftest_plan.h does not map 104"
grep -q 'code == 101) return "BLOCKED tessellation"' "$plan" || fail "selftest_plan.h does not map 101"
echo "PASS stage embeds match embed.py with the right DXBC program types, HLSL keeps its shape, fixture runs compute (Dispatch(2,1,1), every word) then tessellation (patch list, Draw(4,0), pixels) after GS-HALO and before the Wine verdict, codes are unique and mapped"
