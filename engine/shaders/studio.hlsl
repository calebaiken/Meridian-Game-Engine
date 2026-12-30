// Studio draws ImGui lists into an RGBA8 target. Keep the vertex contract
// synchronized with imgui_impl_dx11.cpp and the column-major clip transform.
cbuffer View : register(b0) {
    float4x4 clipFromUI;
};
Texture2D atlas : register(t0);
SamplerState filterUI : register(s0);

struct DrawVertex {
    float2 position : POSITION;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
};
struct DrawSample {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 tint : COLOR0;
};
DrawSample studioVS(DrawVertex v) {
    DrawSample p;
    p.position = mul(clipFromUI, float4(v.position, 0, 1));
    p.uv = v.uv;
    p.tint = v.color;
    return p;
}
float4 studioPS(DrawSample p) : SV_Target {
    return p.tint * atlas.Sample(filterUI, p.uv);
}
