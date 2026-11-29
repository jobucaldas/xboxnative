// Off-device only: mingw g++ stage_compile.cpp -ld3dcompiler -o stage-compile.exe;
// run under Wine from this directory. No compiler is shipped in the package.
// Builds the compute and tessellation fixtures' DXBC (cs_pattern.hlsl, tess.hlsl).
#include <windows.h>
#include <d3dcompiler.h>
#include <cstdio>
int main() {
 struct Job { const wchar_t *src; const char *entry, *target, *out; };
 const Job jobs[]={
  {L"cs_pattern.hlsl","cs_main","cs_5_0","cs_pattern.dxbc"},
  {L"tess.hlsl","vs_main","vs_5_0","tess_vs.dxbc"},
  {L"tess.hlsl","hs_main","hs_5_0","tess_hs.dxbc"},
  {L"tess.hlsl","ds_main","ds_5_0","tess_ds.dxbc"},
  {L"tess.hlsl","ps_main","ps_5_0","tess_ps.dxbc"}};
 for(const Job &j:jobs) {
  ID3DBlob *code=nullptr,*errors=nullptr;
  HRESULT hr=D3DCompileFromFile(j.src,nullptr,nullptr,j.entry,j.target,
    D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&errors);
  if(errors) { fwrite(errors->GetBufferPointer(),1,errors->GetBufferSize(),stderr); errors->Release(); }
  if(FAILED(hr)) return 1;
  FILE *f=fopen(j.out,"wb"); if(!f) return 2;
  fwrite(code->GetBufferPointer(),1,code->GetBufferSize(),f); fclose(f); code->Release();
 }
 return 0;
}
