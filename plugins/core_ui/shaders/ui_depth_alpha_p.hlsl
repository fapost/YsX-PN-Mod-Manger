#include "mtsdf_common.hlsli"

SamplerState samLinear : register(s0);
Texture2D colorTexture : register(t0);
Texture2D depthTexture : register(t1);

struct PSInput
{
    float4 pos        : SV_Position;
    float3 uvPremul   : TEXCOORD0;
    float4 color      : TEXCOORD1;
    float3 addColor   : TEXCOORD2;
    float4 clipPos    : TEXCOORD3;
    nointerpolation int ch : TEXCOORD4;
    float4 projA      : TEXCOORD5;
    float4 projB      : TEXCOORD6;
    float4 depthParam : TEXCOORD7;
};

float4 main(PSInput inp) : SV_Target0
{
    float2 uvFw = fwidth(inp.uvPremul.xy);
    float4 col = colorTexture.Sample(samLinear, inp.uvPremul.xy);
    if (inp.ch == 2)
    {
        float sd = MtsdfMedian(col.rgb);
        float spr = MtsdfScreenPxRange(colorTexture, uvFw);
        col = float4(1.0, 1.0, 1.0, saturate((sd - 0.5) * spr + 0.5));
    }
    else if (inp.ch >= 0)
    {
        col = float4(1.0, 1.0, 1.0, col[inp.ch]);
    }
    float3 rgb = min(col.rgb * inp.color.rgb + inp.addColor, 1.0);
    float baseA = col.a * inp.color.a;
    float fade = ComputeUiDepthFade(depthTexture, samLinear, inp.clipPos, inp.projA, inp.projB, inp.depthParam);
    float outA = baseA * fade;
    float pm = lerp(1.0, outA, inp.uvPremul.z);
    return float4(rgb * pm, outA);
}
