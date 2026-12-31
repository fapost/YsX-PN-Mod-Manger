#include "mtsdf_common.hlsli"

SamplerState samLinear : register(s0);
Texture2D colorTexture : register(t0);

struct PSInput
{
    float4 pos        : SV_Position;
    float2 uv         : TEXCOORD0;
    float4 color      : TEXCOORD1;
    float3 addColor   : TEXCOORD2;
    nointerpolation float4 uvRect     : TEXCOORD3;
    nointerpolation float2 boldPremul : TEXCOORD4;
    nointerpolation int    ch         : TEXCOORD5;
};

float4 main(PSInput inp) : SV_Target0
{
    float4 col = SampleUiBoldOrMtsdf(colorTexture, samLinear, inp.uv, inp.uvRect, inp.boldPremul.x, inp.ch);
    float outA = col.a * inp.color.a;
    float3 rgb = min(col.rgb * inp.color.rgb + inp.addColor, 1.0);
    float pm = lerp(1.0, outA, inp.boldPremul.y);
    return float4(rgb * pm, outA);
}
