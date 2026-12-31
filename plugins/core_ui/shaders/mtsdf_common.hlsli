// Shared UI pixel shader helpers: vanilla RGBA/bitmap paths + MTSDF font path (ch == 2).
#ifndef YSX_UI_MTSDF_COMMON_HLSLI
#define YSX_UI_MTSDF_COMMON_HLSLI

static const float kMtsdfPxRange = 8.0;

// Vanilla 30-tap radial ring offsets (5 @ 4/11, 10 @ 8/11, 15 @ 1.0) from ui_bold_p.
static const float2 kVanillaBoldOffsets[30] = {
    float2( 0.363636,  0.000000), float2( 0.112370,  0.345838), float2(-0.294188,  0.213740),
    float2(-0.294188, -0.213740), float2( 0.112370, -0.345838),
    float2( 0.727273,  0.000000), float2( 0.588376,  0.427480), float2( 0.224740,  0.691678),
    float2(-0.224740,  0.691678), float2(-0.588376,  0.427480), float2(-0.727273,  0.000000),
    float2(-0.588376, -0.427480), float2(-0.224739, -0.691678), float2( 0.224740, -0.691678),
    float2( 0.588376, -0.427480),
    float2( 1.000000,  0.000000), float2( 0.913545,  0.406737), float2( 0.669131,  0.743145),
    float2( 0.309017,  0.951057), float2(-0.104529,  0.994522), float2(-0.500000,  0.866025),
    float2(-0.809017,  0.587785), float2(-0.978148,  0.207912), float2(-0.978148, -0.207912),
    float2(-0.809017, -0.587785), float2(-0.500000, -0.866025), float2(-0.104528, -0.994522),
    float2( 0.309017, -0.951056), float2( 0.669131, -0.743145), float2( 0.913546, -0.406736)
};

float MtsdfMedian(float3 v)
{
    return max(min(v.r, v.g), min(max(v.r, v.g), v.b));
}

float MtsdfScreenPxRange(Texture2D tex, float2 uvFw)
{
    float2 texSize;
    tex.GetDimensions(texSize.x, texSize.y);
    float2 unitRange = float2(kMtsdfPxRange, kMtsdfPxRange) / texSize;
    float2 screenTexSize = 1.0 / max(uvFw, 1e-6);
    return max(0.5 * dot(unitRange, screenTexSize), 1.0);
}

float4 SampleMtsdfFill(Texture2D tex, SamplerState sam, float2 uv, float2 uvFw)
{
    float4 s = tex.SampleLevel(sam, uv, 0.0);
    float sd = MtsdfMedian(s.rgb);
    float spr = MtsdfScreenPxRange(tex, uvFw);
    float alpha = saturate((sd - 0.5) * spr + 0.5);
    return float4(1.0, 1.0, 1.0, alpha);
}

float4 SampleMtsdfBold(Texture2D tex, SamplerState sam, float2 uv, float4 uvRect, float boldRadiusPx, float2 uvFw)
{
    float alpha = 0.0;
    if (all(uv >= uvRect.xy) && all(uv <= uvRect.zw))
    {
        float4 s = tex.SampleLevel(sam, uv, 0.0);
        float spr = MtsdfScreenPxRange(tex, uvFw);
        if (boldRadiusPx > 0.001)
        {
            // True single-channel SDF in A avoids sharp-corner spikes on outlines;
            // cap expand so outer glyph-box border (s.a == 0) stays strictly alpha 0 at all sizes.
            float maxExpand = max(0.0, 0.5 - 0.55 / spr);
            float expand = min(boldRadiusPx * 0.78 / kMtsdfPxRange, maxExpand);
            alpha = saturate((s.a - (0.5 - expand)) * spr + 0.5);
        }
        else
        {
            float sd = MtsdfMedian(s.rgb);
            alpha = saturate((sd - 0.5) * spr + 0.5);
        }
    }
    return float4(1.0, 1.0, 1.0, alpha);
}

float4 SampleVanillaCatmull8(Texture2D tex, SamplerState sam, float2 uv, float2 invTex, float lod, float k)
{
    float2 d1 = float2(0.757772, 0.757772) * k * invTex;
    float2 d2 = float2(2.907099, 2.907099) * k * invTex;
    float4 c = (
        tex.SampleLevel(sam, uv + float2(-d1.x, -d1.y), lod) +
        tex.SampleLevel(sam, uv + float2( d1.x, -d1.y), lod) +
        tex.SampleLevel(sam, uv + float2( d1.x,  d1.y), lod) +
        tex.SampleLevel(sam, uv + float2(-d1.x,  d1.y), lod)
    ) * 0.374876;
    c += (
        tex.SampleLevel(sam, uv + float2(-d2.x,  0.0), lod) +
        tex.SampleLevel(sam, uv + float2( d2.x,  0.0), lod) +
        tex.SampleLevel(sam, uv + float2( 0.0, -d2.y), lod) +
        tex.SampleLevel(sam, uv + float2( 0.0,  d2.y), lod)
    ) * (-0.124876);
    return max(c, 0.0);
}

float4 SampleUiBasicOrMtsdf(Texture2D tex, SamplerState sam, float2 uv, int ch)
{
    // Compute derivatives outside dynamic branch to avoid gradient warnings.
    float2 uvFw = fwidth(uv);
    float ddxU = ddx_coarse(uv.x);
    float lod = trunc(tex.CalculateLevelOfDetail(sam, uv));

    if (ch == 2)
    {
        return SampleMtsdfFill(tex, sam, uv, uvFw);
    }
    else
    {
        uint mipW, mipH, levels;
        tex.GetDimensions((uint)lod, mipW, mipH, levels);
        float2 invTex = 1.0 / float2(mipW, mipH);

        float4 col;
        if (ch >= 0)
        {
            if (ddxU > 0.000800)
            {
                float4 acc = 0.0;
                float wSum = 0.0;
                [loop]
                for (int ix = -2; ix <= 2; ++ix)
                {
                    [loop]
                    for (int iy = -2; iy <= 2; ++iy)
                    {
                        float w = (ix == 0 && iy == 0) ? 1.0 : rsqrt((float)(ix * ix + iy * iy));
                        acc += SampleVanillaCatmull8(tex, sam, uv + float2((float)ix, (float)iy) * invTex, invTex, lod, 1.0) * w;
                        wSum += w;
                    }
                }
                col = acc / wSum;
            }
            else if (ddxU > 0.000600)
            {
                float4 acc = 0.0;
                float wSum = 0.0;
                [loop]
                for (int ix = -1; ix <= 1; ++ix)
                {
                    [loop]
                    for (int iy = -1; iy <= 1; ++iy)
                    {
                        float w = (ix == 0 && iy == 0) ? 1.0 : rsqrt((float)(ix * ix + iy * iy));
                        acc += SampleVanillaCatmull8(tex, sam, uv + float2((float)ix, (float)iy) * invTex, invTex, lod, 1.0) * w;
                        wSum += w;
                    }
                }
                col = acc / wSum;
            }
            else
            {
                col = SampleVanillaCatmull8(tex, sam, uv, invTex, lod, 1.0);
            }
            col = max(col, 0.0);
            col = float4(1.0, 1.0, 1.0, col[ch]);
        }
        else
        {
            col = max(SampleVanillaCatmull8(tex, sam, uv, invTex, lod, 0.5), 0.0);
        }
        return col;
    }
}

float4 SampleBoundedVanilla(Texture2D tex, SamplerState sam, float2 uv, float4 uvRect, int ch)
{
    float4 res = float4(1.0, 1.0, 1.0, 0.0);
    if (all(uv >= uvRect.xy) && all(uv <= uvRect.zw))
    {
        float4 s = tex.SampleLevel(sam, uv, 0.0);
        res = (ch >= 0) ? float4(1.0, 1.0, 1.0, s[ch]) : s;
    }
    return res;
}

float4 SampleUiBoldOrMtsdf(Texture2D tex, SamplerState sam, float2 uv, float4 uvRect, float boldRadiusPx, int ch)
{
    float2 uvFw = fwidth(uv);
    float4 res;
    if (ch == 2)
    {
        res = SampleMtsdfBold(tex, sam, uv, uvRect, boldRadiusPx, uvFw);
    }
    else
    {
        float2 texSize;
        tex.GetDimensions(texSize.x, texSize.y);
        float2 stepUv = boldRadiusPx / texSize;

        float4 center = SampleBoundedVanilla(tex, sam, uv, uvRect, ch);
        float4 accum = center;
        float wSum = 1.0;
        [loop]
        for (uint i = 0; i < 30; ++i)
        {
            float2 off = kVanillaBoldOffsets[i];
            float4 s = SampleBoundedVanilla(tex, sam, uv + off * stepUv, uvRect, ch);
            float diff = max(s.a - center.a, 0.0);
            float w = diff * length(off);
            accum += s * diff;
            wSum += w * w;
        }
        res = accum / wSum;
    }
    return res;
}

float ComputeUiDepthFade(Texture2D depthTex, SamplerState sam, float4 clipPos, float4 projA, float4 projB, float4 depthParam)
{
    float3 ndc = clipPos.xyz / clipPos.w;
    float2 screenUv = ndc.xy * 0.5 + 0.5;
    float linZ = dot(projA.zw, float2(ndc.z, 1.0)) / dot(projB.zw, float2(ndc.z, 1.0));
    float2 depthUv = float2(screenUv.x, 1.0 - screenUv.y) * depthParam.zw;
    float dz = depthTex.SampleLevel(sam, depthUv, 0.0).x;
    float sceneZ = dot(projA.zw, float2(dz, 1.0)) / dot(projB.zw, float2(dz, 1.0));
    float diff = (linZ + depthParam.x) - sceneZ;
    return saturate(max(diff, 0.0) * depthParam.y);
}

#endif
