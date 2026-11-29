Triangle shaders target Shader Model 5.0 (DXBC). They are compiled off-device;
the UWP app only imports D3D11, with no D3DCompile dependency.

Regenerate on Linux from this directory:

```sh
x86_64-w64-mingw32-g++ compile.cpp -static -ld3dcompiler -o /tmp/d3tri-compile.exe
env -u DP_PASS -u TS_AUTHKEY WINEDEBUG=-all wine /tmp/d3tri-compile.exe
python3 embed.py
```

Original generation used Wine 10's d3dcompiler_47. Both raw DXBC and embedded
arrays are checked in, alongside their HLSL and compiler utility source. The
geometry-shader utility also builds `halo_gs.dxbc` from `gs_halo.hlsl`; run
`python3 embed.py` after compiling to refresh the fixture's embedded shader.

The compute (`cs_pattern.hlsl`, `cs_5_0`) and tessellation (`tess.hlsl`, `vs_5_0`,
`hs_5_0`, `ds_5_0`, `ps_5_0`) fixtures build the same way, with `stage_compile.cpp`
in place of `compile.cpp`; `embed.py` writes them to `stage_bytecode.h`.
