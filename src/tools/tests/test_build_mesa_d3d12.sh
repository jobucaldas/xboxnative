#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline check of the Mesa d3d12 recipe: the pin parses with a SHA-256, the d3d12 driver and WGL target are
# requested, and nothing unpinned (LLVM, GLES/EGL, Vulkan, video) is pulled in. Never downloads anything.
set -euo pipefail
cd "$(dirname "$0")/../../.."
txt=$(bash src/tools/build-mesa-d3d12.sh --dry-run)
echo "$txt" | grep -Eq '^mesa-src url=https://[^ ]+ sha256=[0-9a-f]{64} '
for opt in -Dplatforms=windows -Dgallium-drivers=d3d12,softpipe -Dgallium-d3d12-graphics=enabled -Dllvm=disabled -Dvulkan-drivers= -Degl=disabled -Dglx=disabled; do
  echo "$txt" | grep -qF -- "$opt" || { echo "FAIL missing $opt"; exit 1; }
done
echo "$txt" | grep -qF 'outputs: opengl32.dll libgallium_wgl.dll'
# The pinned DirectX-Headers commit is a full 40-hex hash and both Play patches are applied.
echo "$txt" | grep -Eq 'directx-headers=[^ ]+@[0-9a-f]{40} '
echo "$txt" | grep -qF 'patches: 0001-play-corewindow-wgl.patch 0002-play-d3d12-command-queue-fallback.patch'
echo "$txt" | grep -qF '0007-play-dzn-dxbc-checksum.patch' || { echo "FAIL d3d12 recipe omits unsigned-DXIL checksum patch"; exit 1; }
for opt in -Dzlib=disabled; do echo "$txt" | grep -qF -- "$opt" || { echo "FAIL missing $opt"; exit 1; }; done
# 0012 makes a failed PSO create return NULL with a log line instead of exiting the process, caches the failure
# so the same key is not recompiled, and releases the draw's temporary buffers when no PSO is bound.
echo "$txt" | grep -qF '0012-play-d3d12-pso-failure-no-exit.patch' || { echo "FAIL d3d12 recipe omits PSO failure patch"; exit 1; }
p=patches/mesa-src/0012-play-d3d12-pso-failure-no-exit.patch
grep -Eq '^- *std::_Exit\(hr\);' $p || { echo "FAIL 0012 does not remove std::_Exit(hr)"; exit 1; }
grep -Eq '^\+#include "util/log\.h"' $p || { echo "FAIL 0012 omits util/log.h include"; exit 1; }
grep -Eq '^\+ *mesa_loge\("D3D12: CreatePipelineState failed: ' $p || { echo "FAIL 0012 omits CreatePipelineState log"; exit 1; }
grep -Eq '^\+ *mesa_loge\("D3D12: CreateGraphicsPipelineState failed: ' $p || { echo "FAIL 0012 omits CreateGraphicsPipelineState log"; exit 1; }
grep -Eq '^\+ *if \(!ctx->current_gfx_pso\) \{' $p || { echo "FAIL 0012 omits current_gfx_pso null check"; exit 1; }
grep -Eq '^\+ *pipe_resource_reference\(&index_buffer, NULL\);' $p || { echo "FAIL 0012 does not release index_buffer"; exit 1; }
grep -Eq '^\+ *pipe_resource_reference\(&patched_indirect.buffer, NULL\);' $p || { echo "FAIL 0012 does not release patched_indirect.buffer"; exit 1; }
grep -Eq '^- +if \(!data->pso\) \{' $p || { echo "FAIL 0012 does not remove the !data->pso branch"; exit 1; }
grep -Eq '^- +FREE\(data\);' $p || { echo "FAIL 0012 does not remove FREE(data) from the failed-create branch"; exit 1; }
grep -Eq '^\+ +if \(data->pso\)' $p || { echo "FAIL 0012 omits the data->pso guard in delete_gfx_entry"; exit 1; }
grep -Eq '^\+ +data->pso->Release\(\);' $p || { echo "FAIL 0012 does not keep the guarded data->pso->Release"; exit 1; }
grep -q 'Mesa' NOTICE || { echo "FAIL Mesa is not listed in NOTICE"; exit 1; }
echo "MESA-D3D12 RECIPE PASS"
