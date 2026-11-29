#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Mesa patch 0011 clamps the DXIL validator version Gallium's d3d12 driver asks nir_to_dxil() for to the device's
# shader model (a device whose highest model is 6.4 must not be handed validator 1.8 / PSV runtime info 52). nir_to_dxil()
# itself refuses any validator older than 1.4 (nir_to_dxil.c, dxil_validator_min_capable_version), so the clamp must
# never go below 1.4: a device (or MESA_D3D12_SHADER_MODEL_MAX cap) at SM 6.0-6.3 would otherwise fail every shader
# compile. The test compiles the patch's own added lines, not a copy of the formula, over every validator/SM pair.
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../.." && pwd)"
patch_file="$root/patches/mesa-src/0011-play-d3d12-shader-model-cap.patch"
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
awk '/^\+\+\+ .*d3d12_compiler\.cpp/{p=1;next} p && /^\+/{sub(/^\+/,"");print}' "$patch_file" >"$tmp/added.inc"
[[ -s $tmp/added.inc ]] || { echo "FAIL no added lines for d3d12_compiler.cpp in patch 0011"; exit 1; }
cat >"$tmp/test.cpp" <<'CPP'
#include <cstdio>
// The two enums from src/microsoft/compiler/dxil_versions.h (Mesa 25.3.6).
enum dxil_shader_model { SHADER_MODEL_6_0 = 0x60000, SHADER_MODEL_6_1, SHADER_MODEL_6_2, SHADER_MODEL_6_3, SHADER_MODEL_6_4,
                         SHADER_MODEL_6_5, SHADER_MODEL_6_6, SHADER_MODEL_6_7, SHADER_MODEL_6_8 };
enum dxil_validator_version { NO_DXIL_VALIDATION, DXIL_VALIDATOR_1_0 = 0x10000, DXIL_VALIDATOR_1_1, DXIL_VALIDATOR_1_2,
                             DXIL_VALIDATOR_1_3, DXIL_VALIDATOR_1_4, DXIL_VALIDATOR_1_5, DXIL_VALIDATOR_1_6,
                             DXIL_VALIDATOR_1_7, DXIL_VALIDATOR_1_8 };
static dxil_validator_version installed;
static dxil_validator_version dxil_get_validator_version(void *) { return installed; }
struct Screen { dxil_shader_model max_shader_model; };
struct Context { void *dxil_validator; };
struct Options { dxil_validator_version validator_version_max; };
static unsigned run(dxil_validator_version validator, dxil_shader_model model) {
   installed = validator;
   Screen real{model}; Screen *screen = &real;
   Context c{}; Context *ctx = &c;
   Options opts{};
   // ---- the patch's added lines ----
#include "added.inc"
   // ---- end ----
   return opts.validator_version_max;
}
int main() {
   int failures = 0;
   const dxil_validator_version validators[] = {NO_DXIL_VALIDATION, DXIL_VALIDATOR_1_4, DXIL_VALIDATOR_1_8};
   for (dxil_validator_version v : validators)
      for (unsigned minor = 0; minor <= 8; ++minor) {
         const unsigned got = run(v, dxil_shader_model(SHADER_MODEL_6_0 + minor));
         const unsigned floor_or_model = 0x10000 + (minor < 4 ? 4 : minor);   // never below 1.4, never above the model
         const unsigned want = v && unsigned(v) < floor_or_model ? unsigned(v) : floor_or_model;
         // nir_to_dxil's own acceptance rule: NO_DXIL_VALIDATION or >= 1.4; and it writes SM min(model, validator).
         const bool accepted = got == NO_DXIL_VALIDATION || got >= DXIL_VALIDATOR_1_4;
         // An installed validator older than the model is fine (nir_to_dxil lowers the SM to it); otherwise the
         // validator must be at least as new as the model.
         const bool covers_model = v && unsigned(v) < 0x10000 + minor ? true : (got & 0xffff) >= minor;
         if (got != want || !accepted || !covers_model) {
            std::printf("FAIL validator=%#x sm=6.%u -> %#x (want %#x, accepted=%d)\n", unsigned(v), minor, got, want, accepted);
            ++failures;
         }
      }
   // The console's case: no signer (dxil.dll absent) on a 6.4 device must get validator 1.4, not nir_to_dxil's 1.8 default.
   if (run(NO_DXIL_VALIDATION, SHADER_MODEL_6_4) != DXIL_VALIDATOR_1_4) { std::puts("FAIL SM 6.4, no signer, is not validator 1.4"); ++failures; }
   return failures ? 1 : 0;
}
CPP
c++ -std=c++17 -Wall -Wextra -Werror -I"$tmp" -o "$tmp/test" "$tmp/test.cpp"
"$tmp/test"
echo "PASS d3d12 validator clamp: every validator x SM 6.0-6.8 stays within nir_to_dxil's 1.4 floor and the device model"
