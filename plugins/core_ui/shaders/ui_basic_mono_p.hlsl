#include "mtsdf_common.hlsli"

SamplerState samLinear : register(s0);
Texture2D colorTexture : register(t0);

cbuffer cb_ui_hdr_cbuffer : register(b4)
{
    float hdr_ui_brightness_g;
    float3 unused;
};

struct PSInput
{
    float4 pos       : SV_Position;
    float3 uvPremul  : TEXCOORD0;
    float  mono      : TEXCOORD4;
    float4 color     : TEXCOORD1;
    float3 addColor  : TEXCOORD2;
    nointerpolation int ch : TEXCOORD3;
};

float4 main(PSInput inp) : SV_Target0
{
    float4 col = SampleUiBasicOrMtsdf(colorTexture, samLinear, inp.uvPremul.xy, inp.ch);
    float luma = dot(col.rgb, float3(0.299, 0.587, 0.114));
    col.rgb = lerp(col.rgb, luma.xxx, inp.mono);
    float4 tinted = col * inp.color;
    float3 rgb = tinted.rgb * hdr_ui_brightness_g + inp.addColor;
    float pm = lerp(1.0, tinted.a, inp.uvPremul.z);
    return float4(rgb * pm, tinted.a);
}
