// Compute fixture for play-d3d11: two groups of 32 threads each write one
// uint into a raw UAV. The value depends on SV_DispatchThreadID, so a
// dispatch that runs one group, or none, leaves the buffer's sentinel in place.
RWByteAddressBuffer dst : register(u0);
[numthreads(32, 1, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    dst.Store(id.x * 4, id.x * 0x9E3779B1u ^ 0xA5A50000u);
}
