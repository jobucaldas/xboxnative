// Tessellation fixture for play-d3d11: one quad patch (four control points)
// tessellated 4x4 with integer partitioning. The domain shader is the only
// stage that sees the generated domain location, and it carries it to the
// pixel shader as the colour (red = u, green = v), so the pixels prove the
// fixed-function tessellator ran and the DS used its output.
struct CP { float2 pos : POSITION; };
CP vs_main(float2 p : POSITION) { CP o; o.pos = p; return o; }

struct PatchConst { float edges[4] : SV_TessFactor; float inside[2] : SV_InsideTessFactor; };
PatchConst hs_const(InputPatch<CP, 4> p) {
    PatchConst c;
    c.edges[0] = 4; c.edges[1] = 4; c.edges[2] = 4; c.edges[3] = 4;
    c.inside[0] = 4; c.inside[1] = 4;
    return c;
}
[domain("quad")]
[partitioning("integer")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(4)]
[patchconstantfunc("hs_const")]
CP hs_main(InputPatch<CP, 4> p, uint i : SV_OutputControlPointID) { return p[i]; }

struct DSOut { float4 pos : SV_POSITION; float4 color : COLOR; };
[domain("quad")]
DSOut ds_main(PatchConst c, float2 uv : SV_DomainLocation, const OutputPatch<CP, 4> p) {
    float2 a = lerp(p[0].pos, p[1].pos, uv.x);
    float2 b = lerp(p[3].pos, p[2].pos, uv.x);
    DSOut o;
    o.pos = float4(lerp(a, b, uv.y), 0, 1);
    o.color = float4(uv, 0, 1);
    return o;
}

float4 ps_main(DSOut i) : SV_TARGET { return i.color; }
