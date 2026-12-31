#include "mtsdf_common.hlsli"

SamplerState samLinear : register(s0);
Texture2D colorTexture : register(t0);
Texture2D depthTexture : register(t1);

struct PSInput
{
    float4 pos        : SV_Position;
    float2 uv         : TEXCOORD0;
    float4 color      : TEXCOORD1;
    float3 addColor   : TEXCOORD2;
    nointerpolation float4 uvRect     : TEXCOORD3;
    nointerpolation float2 boldPremul : TEXCOORD4;
    nointerpolation int    ch         : TEXCOORD5;
    float4 clipPos    : TEXCOORD6;
    float4 projA      : TEXCOORD7;
    float4 projB      : TEXCOORD8;
    float4 depthParam : TEXCOORD9;
};

float4 main(PSInput inp) : SV_Target0
{
    float4 col = SampleUiBoldOrMtsdf(colorTexture, samLinear, inp.uv, inp.uvRect, inp.boldPremul.x, inp.ch);
    float baseA = col.a * inp.color.a;
    float fade = ComputeUiDepthFade(depthTexture, samLinear, inp.clipPos, inp.projA, inp.projB, inp.depthParam);
    float outA = baseA * fade;
    float3 rgb = min(col.rgb * inp.color.rgb + inp.addColor, 1.0);
    float pm = lerp(1.0, outA, inp.boldPremul.y);
    return float4(rgb * pm, outA);
}
