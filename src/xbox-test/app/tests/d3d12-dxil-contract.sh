#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Off-device contract of the D3D12 DXIL PSO probe in play-d3d12.cpp (issue #175; no device, no Wine):
#   1. tests/dxil_bytecode.h carries well-formed DXIL SM 6.4 containers: DXBC header, SFI0/ISG1/OSG1/PSV0/DXIL parts
#      (plus HASH for validator 1.8), the program header and bitcode magic, the PSV runtime-info size that identifies the
#      validator version (36 = 1.4, 52 = 1.8, the "psv52" the console trace reports), and the MD5 digest;
#   2. that digest is exactly what Mesa's own patched dxil_container_write() computes (patch 0007's C, compiled here);
#   3. the fixture runs the probe through BOTH CreateGraphicsPipelineState and the ID3D12Device2::CreatePipelineState
#      stream, gates the DXIL verdict on an SM 5.0 DXBC control, logs the info queue, and never changes the exit code.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../../.." && pwd)"
f="$here/play-d3d12.cpp"
fail(){ echo "FAIL $*"; exit 1; }
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT

python3 -I "$here/dxil_fixture.py" check "$here/dxil_bytecode.h"

# (2) Mesa's checksum, compiled from patch 0007's added lines, over each blob from the header.
awk '/^@@ -355,6 \+355,112 @@/{p=1;next} /^@@ /{p=0} p && /^\+/{sub(/^\+/,"");print}' \
    "$root/patches/mesa-src/0007-play-dzn-dxbc-checksum.patch" >"$tmp/checksum.inc"
[[ -s $tmp/checksum.inc ]] || fail "could not extract dxbc_checksum from patch 0007"
cat >"$tmp/mesa_md5.c" <<'C'
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "checksum.inc"
int main(int argc, char **argv) {
   static uint8_t data[1 << 16];
   FILE *in = fopen(argv[1], "rb");
   size_t n = in ? fread(data, 1, sizeof data, in) : 0;
   uint8_t digest[16];
   if (n < 21) return 2;
   dxbc_checksum(data + 20, n - 20, digest);
   for (int i = 0; i < 16; i++) printf("%02x", digest[i]);
   return 0;
}
C
cc -O1 -Wall -I"$tmp" -o "$tmp/mesa_md5" "$tmp/mesa_md5.c"
python3 -I - "$here/dxil_bytecode.h" "$tmp" <<'PY'
import sys
sys.path.insert(0, sys.argv[1].rsplit("/", 1)[0])
import dxil_fixture
for name, blob in dxil_fixture.read_header(sys.argv[1]).items():
    open("%s/%s.bin" % (sys.argv[2], name), "wb").write(blob)
PY
for blob in "$tmp"/dxil_*.bin; do
  want=$("$tmp/mesa_md5" "$blob")
  have=$(head -c 20 "$blob" | tail -c 16 | od -An -tx1 | tr -d ' \n')
  [[ $want == "$have" ]] || fail "$(basename "$blob"): header digest $have is not Mesa's dxbc_checksum $want"
done

# (3) The fixture's probe.
for token in \
    '#include "dxil_bytecode.h"' \
    'namespace fixture_d3d12_dxil' \
    'device->CreateGraphicsPipelineState(&pso,' \
    'device->CreatePipelineState(&desc,' \
    'D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS' \
    'D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS' \
    'D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT' \
    '"sm5-dxbc-control"' \
    '"dxil-sm6.4-val1.4-md5"' '"dxil-sm6.4-val1.4-zero"' '"dxil-sm6.4-val1.8-md5"' '"dxil-sm6.4-val1.8-zero"' \
    'PLAY-D3D12 dxil-pso blob ' \
    'PLAY-D3D12 dxil-pso VERDICT path=' \
    'PLAY-D3D12 dxil-pso DIAGNOSIS (' \
    'PLAY-D3D12 dxil-pso infoqueue ' \
    'the SM 5.0 DXBC control failed on this path: not a DXIL finding' \
    'INCONCLUSIVE'; do
  grep -Fq -- "$token" "$f" || fail "fixture is missing DXIL probe token: $token"
done
# The control is variant 0 and every DXIL verdict is conditioned on it.
grep -Fq 'const bool controlOk=result[0][path]==S_OK;' "$f" || fail "DXIL verdict is not gated on the control"
# Last, void, never a gate: the call is a bare statement after the deliberate-invalid-call checks, before cleanup,
# and nothing inside the probe returns an exit code.
probe_call=$(grep -n '^    fixture_d3d12_dxil::probe(' "$f" | cut -d: -f1)
invalid=$(grep -n 'bad.Width=32;' "$f" | cut -d: -f1)
cleanup=$(grep -n '^    CloseHandle(event);' "$f" | tail -1 | cut -d: -f1)
exit_ok=$(grep -n '^    return 42;' "$f" | tail -1 | cut -d: -f1)
[[ -n $probe_call && -n $invalid && -n $cleanup && -n $exit_ok ]] || fail "probe call site not found"
(( invalid < probe_call && probe_call < cleanup && cleanup < exit_ok )) || fail "probe is not between the invalid-call checks and cleanup"
grep -Fq 'static void probe(' "$f" || fail "probe must be void"
start=$(grep -n '^namespace fixture_d3d12_dxil' "$f" | cut -d: -f1)
end=$(grep -n '^extern "C" {' "$f" | head -1 | cut -d: -f1)
if sed -n "${start},${end}p" "$f" | grep -Eq '^\s*return [0-9]+;|return [0-9]+;\s*$'; then fail "the DXIL probe must not return an exit code"; fi
echo "PASS DXIL probe: containers well-formed and Mesa-checksummed, both PSO entry points, control-gated verdict, exit code untouched"
