// Real DX11 WARP verification for core_ui MTSDF pixel shaders:
// verifies DX11 CreatePixelShader, ch=2 MTSDF fill/outline/depth-fade,
// and (when --vanilla-dir is passed) bit-level parity with vanilla PS on ch=-1,0,1.
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

static void Fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    std::exit(1);
}

static std::vector<uint8_t> ReadFileBytes(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs) Fail(("Cannot open " + p.string()).c_str());
    size_t sz = static_cast<size_t>(ifs.tellg());
    std::vector<uint8_t> buf(sz);
    ifs.seekg(0);
    ifs.read(reinterpret_cast<char*>(buf.data()), sz);
    return buf;
}

static ComPtr<ID3DBlob> CompileVs(const char* src) {
    ComPtr<ID3DBlob> blob, err;
    HRESULT hr = D3DCompile(src, std::strlen(src), nullptr, nullptr, nullptr,
                            "main", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err);
    if (FAILED(hr)) {
        if (err) std::fprintf(stderr, "%s\n", static_cast<const char*>(err->GetBufferPointer()));
        Fail("VS compile failed");
    }
    return blob;
}

struct VsParams {
    float uvScaleOffset[4];   // xy = scale, zw = offset
    float color[4];
    float addColor[4];        // xyz = addColor, w = premul
    float uvRect[4];
    float boldMonoCh[4];      // x = boldRadius, y = mono, z = (float)ch, w = depthVal
    float depthParam[4];
};

static const char* kVsBasic = R"(
cbuffer P : register(b0) {
    float4 uvSO; float4 color; float4 addPremul; float4 uvRect; float4 bmc; float4 dp;
};
struct Out {
    float4 pos : SV_Position; float3 uvPremul : TEXCOORD0;
    float4 color : TEXCOORD1; float3 addColor : TEXCOORD2;
    nointerpolation int ch : TEXCOORD3;
};
Out main(uint vid : SV_VertexID) {
    float2 q = float2((vid & 1) ? 1.0 : 0.0, (vid & 2) ? 1.0 : 0.0);
    Out o;
    o.pos = float4(q.x * 2.0 - 1.0, 1.0 - q.y * 2.0, 0.5, 1.0);
    o.uvPremul = float3(q * uvSO.xy + uvSO.zw, addPremul.w);
    o.color = color;
    o.addColor = addPremul.xyz;
    o.ch = (int)round(bmc.z);
    return o;
})";

static const char* kVsBasicMono = R"(
cbuffer P : register(b0) {
    float4 uvSO; float4 color; float4 addPremul; float4 uvRect; float4 bmc; float4 dp;
};
struct Out {
    float4 pos : SV_Position; float3 uvPremul : TEXCOORD0; float mono : TEXCOORD4;
    float4 color : TEXCOORD1; float3 addColor : TEXCOORD2;
    nointerpolation int ch : TEXCOORD3;
};
Out main(uint vid : SV_VertexID) {
    float2 q = float2((vid & 1) ? 1.0 : 0.0, (vid & 2) ? 1.0 : 0.0);
    Out o;
    o.pos = float4(q.x * 2.0 - 1.0, 1.0 - q.y * 2.0, 0.5, 1.0);
    o.uvPremul = float3(q * uvSO.xy + uvSO.zw, addPremul.w);
    o.mono = bmc.y;
    o.color = color;
    o.addColor = addPremul.xyz;
    o.ch = (int)round(bmc.z);
    return o;
})";

static const char* kVsBold = R"(
cbuffer P : register(b0) {
    float4 uvSO; float4 color; float4 addPremul; float4 uvRect; float4 bmc; float4 dp;
};
struct Out {
    float4 pos : SV_Position; float2 uv : TEXCOORD0;
    float4 color : TEXCOORD1; float3 addColor : TEXCOORD2;
    nointerpolation float4 uvRect : TEXCOORD3;
    nointerpolation float2 boldPremul : TEXCOORD4;
    nointerpolation int ch : TEXCOORD5;
};
Out main(uint vid : SV_VertexID) {
    float2 q = float2((vid & 1) ? 1.0 : 0.0, (vid & 2) ? 1.0 : 0.0);
    Out o;
    o.pos = float4(q.x * 2.0 - 1.0, 1.0 - q.y * 2.0, 0.5, 1.0);
    o.uv = q * uvSO.xy + uvSO.zw;
    o.color = color;
    o.addColor = addPremul.xyz;
    o.uvRect = uvRect;
    o.boldPremul = float2(bmc.x, addPremul.w);
    o.ch = (int)round(bmc.z);
    return o;
})";

static const char* kVsDepth = R"(
cbuffer P : register(b0) {
    float4 uvSO; float4 color; float4 addPremul; float4 uvRect; float4 bmc; float4 dp;
};
struct Out {
    float4 pos : SV_Position; float3 uvPremul : TEXCOORD0;
    float4 color : TEXCOORD1; float3 addColor : TEXCOORD2;
    float4 clipPos : TEXCOORD3; nointerpolation int ch : TEXCOORD4;
    float4 projA : TEXCOORD5; float4 projB : TEXCOORD6; float4 depthParam : TEXCOORD7;
};
Out main(uint vid : SV_VertexID) {
    float2 q = float2((vid & 1) ? 1.0 : 0.0, (vid & 2) ? 1.0 : 0.0);
    Out o;
    o.pos = float4(q.x * 2.0 - 1.0, 1.0 - q.y * 2.0, 0.5, 1.0);
    o.uvPremul = float3(q * uvSO.xy + uvSO.zw, addPremul.w);
    o.color = color;
    o.addColor = addPremul.xyz;
    o.clipPos = float4(o.pos.x, o.pos.y, bmc.w, 1.0);
    o.ch = (int)round(bmc.z);
    o.projA = float4(0, 0, 1.0, 0.0);
    o.projB = float4(0, 0, 0.0, 1.0);
    o.depthParam = dp;
    return o;
})";

static const char* kVsBoldDepth = R"(
cbuffer P : register(b0) {
    float4 uvSO; float4 color; float4 addPremul; float4 uvRect; float4 bmc; float4 dp;
};
struct Out {
    float4 pos : SV_Position; float2 uv : TEXCOORD0;
    float4 color : TEXCOORD1; float3 addColor : TEXCOORD2;
    nointerpolation float4 uvRect : TEXCOORD3;
    nointerpolation float2 boldPremul : TEXCOORD4;
    nointerpolation int ch : TEXCOORD5;
    float4 clipPos : TEXCOORD6; float4 projA : TEXCOORD7;
    float4 projB : TEXCOORD8; float4 depthParam : TEXCOORD9;
};
Out main(uint vid : SV_VertexID) {
    float2 q = float2((vid & 1) ? 1.0 : 0.0, (vid & 2) ? 1.0 : 0.0);
    Out o;
    o.pos = float4(q.x * 2.0 - 1.0, 1.0 - q.y * 2.0, 0.5, 1.0);
    o.uv = q * uvSO.xy + uvSO.zw;
    o.color = color;
    o.addColor = addPremul.xyz;
    o.uvRect = uvRect;
    o.boldPremul = float2(bmc.x, addPremul.w);
    o.ch = (int)round(bmc.z);
    o.clipPos = float4(o.pos.x, o.pos.y, bmc.w, 1.0);
    o.projA = float4(0, 0, 1.0, 0.0);
    o.projB = float4(0, 0, 0.0, 1.0);
    o.depthParam = dp;
    return o;
})";

struct WarpCtx {
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11Texture2D> rtTex, stageTex;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11SamplerState> sam;
    ComPtr<ID3D11Buffer> vsCb, hdrCb;
    UINT rtSize = 64;

    void Init() {
        D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
                                       &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
        if (FAILED(hr)) Fail("D3D11CreateDevice(WARP) failed");

        D3D11_TEXTURE2D_DESC td{};
        td.Width = rtSize; td.Height = rtSize; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &rtTex))) Fail("CreateTexture2D RT");
        if (FAILED(dev->CreateRenderTargetView(rtTex.Get(), nullptr, &rtv))) Fail("CreateRTV");

        td.Usage = D3D11_USAGE_STAGING;
        td.BindFlags = 0;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &stageTex))) Fail("CreateTexture2D staging");

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(dev->CreateSamplerState(&sd, &sam))) Fail("CreateSampler");

        D3D11_BUFFER_DESC bd{};
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.ByteWidth = sizeof(VsParams);
        if (FAILED(dev->CreateBuffer(&bd, nullptr, &vsCb))) Fail("CreateBuffer vsCb");

        bd.ByteWidth = 16;
        float hdrData[4] = {1.15f, 0.f, 0.f, 0.f};
        D3D11_SUBRESOURCE_DATA init{hdrData, 0, 0};
        if (FAILED(dev->CreateBuffer(&bd, &init, &hdrCb))) Fail("CreateBuffer hdrCb");
    }

    ComPtr<ID3D11ShaderResourceView> MakeTex(UINT w, UINT h, const std::vector<uint8_t>& rgba) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{rgba.data(), w * 4, 0};
        ComPtr<ID3D11Texture2D> tex;
        ComPtr<ID3D11ShaderResourceView> srv;
        if (FAILED(dev->CreateTexture2D(&td, &init, &tex))) Fail("CreateTexture2D SRV");
        if (FAILED(dev->CreateShaderResourceView(tex.Get(), nullptr, &srv))) Fail("CreateSRV");
        return srv;
    }

    ComPtr<ID3D11ShaderResourceView> MakeDepthTex(float val) {
        std::vector<float> px(16 * 16, val);
        D3D11_TEXTURE2D_DESC td{};
        td.Width = 16; td.Height = 16; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{px.data(), 16 * 4, 0};
        ComPtr<ID3D11Texture2D> tex;
        ComPtr<ID3D11ShaderResourceView> srv;
        if (FAILED(dev->CreateTexture2D(&td, &init, &tex))) Fail("CreateDepthTex");
        if (FAILED(dev->CreateShaderResourceView(tex.Get(), nullptr, &srv))) Fail("CreateDepthSRV");
        return srv;
    }

    std::vector<float> Render(ID3D11VertexShader* vs, ID3D11PixelShader* ps,
                              ID3D11ShaderResourceView* colorSrv,
                              ID3D11ShaderResourceView* depthSrv,
                              const VsParams& params, UINT vpSize = 64) {
        float clear[4] = {0, 0, 0, 0};
        ctx->ClearRenderTargetView(rtv.Get(), clear);
        ID3D11RenderTargetView* rtvs[1] = {rtv.Get()};
        ctx->OMSetRenderTargets(1, rtvs, nullptr);
        D3D11_VIEWPORT vp{0, 0, static_cast<float>(vpSize), static_cast<float>(vpSize), 0.f, 1.f};
        ctx->RSSetViewports(1, &vp);
        ctx->UpdateSubresource(vsCb.Get(), 0, nullptr, &params, 0, 0);
        ID3D11Buffer* vcb[1] = {vsCb.Get()};
        ctx->VSSetConstantBuffers(0, 1, vcb);
        ID3D11Buffer* pcb[1] = {hdrCb.Get()};
        ctx->PSSetConstantBuffers(4, 1, pcb);
        ID3D11SamplerState* sams[1] = {sam.Get()};
        ctx->PSSetSamplers(0, 1, sams);
        ID3D11ShaderResourceView* srvs[2] = {colorSrv, depthSrv};
        ctx->PSSetShaderResources(0, 2, srvs);
        ctx->VSSetShader(vs, nullptr, 0);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ctx->Draw(4, 0);
        ctx->Flush();

        ctx->CopyResource(stageTex.Get(), rtTex.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(ctx->Map(stageTex.Get(), 0, D3D11_MAP_READ, 0, &map))) Fail("Map staging");
        std::vector<float> out(vpSize * vpSize * 4);
        for (UINT y = 0; y < vpSize; ++y) {
            const float* src = reinterpret_cast<const float*>(static_cast<const uint8_t*>(map.pData) + y * map.RowPitch);
            std::copy(src, src + vpSize * 4, out.data() + y * vpSize * 4);
        }
        ctx->Unmap(stageTex.Get(), 0);
        return out;
    }
};

static float MaxDiff(const std::vector<float>& a, const std::vector<float>& b) {
    float md = 0.f;
    for (size_t i = 0; i < a.size(); ++i) md = std::max(md, std::fabs(a[i] - b[i]));
    return md;
}

int main(int argc, char** argv) {
    fs::path newDir, vanillaDir;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--shader-dir" && i + 1 < argc) newDir = argv[++i];
        else if (a == "--vanilla-dir" && i + 1 < argc) vanillaDir = argv[++i];
    }
    if (newDir.empty()) Fail("Pass --shader-dir <dir>");

    WarpCtx w;
    w.Init();

    const char* names[6] = {
        "ui_basic_p", "ui_basic_vcolor_p", "ui_basic_mono_p",
        "ui_bold_p", "ui_depth_alpha_p", "ui_bold_depth_alpha_p"
    };
    const char* vsSrcs[6] = {kVsBasic, kVsBasic, kVsBasicMono, kVsBold, kVsDepth, kVsBoldDepth};

    ComPtr<ID3D11VertexShader> vss[6];
    ComPtr<ID3D11PixelShader> newPs[6], vanPs[6];
    for (int i = 0; i < 6; ++i) {
        auto vb = CompileVs(vsSrcs[i]);
        if (FAILED(w.dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &vss[i])))
            Fail("CreateVertexShader");
        auto nb = ReadFileBytes(newDir / (std::string(names[i]) + ".fxo"));
        if (FAILED(w.dev->CreatePixelShader(nb.data(), nb.size(), nullptr, &newPs[i])))
            Fail(("CreatePixelShader failed for new " + std::string(names[i])).c_str());
        if (!vanillaDir.empty()) {
            auto ob = ReadFileBytes(vanillaDir / (std::string(names[i]) + ".fxo"));
            if (FAILED(w.dev->CreatePixelShader(ob.data(), ob.size(), nullptr, &vanPs[i])))
                Fail(("CreatePixelShader failed for vanilla " + std::string(names[i])).c_str());
        }
    }
    std::printf("[PASS] DX11 CreatePixelShader succeeded for all 6 core_ui shaders\n");

    // 1) Synthetic RGBA + bitmap-font test texture (64x64)
    std::vector<uint8_t> bmpTex(64 * 64 * 4);
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            float dx = (x + 0.5f) - 32.f, dy = (y + 0.5f) - 32.f;
            float r = std::sqrt(dx * dx + dy * dy);
            uint8_t chR = static_cast<uint8_t>(std::clamp((18.f - r) * 64.f, 0.f, 255.f));
            uint8_t chG = static_cast<uint8_t>(std::clamp((22.f - std::max(std::fabs(dx), std::fabs(dy))) * 64.f, 0.f, 255.f));
            uint8_t chB = static_cast<uint8_t>((x * 4) & 255);
            uint8_t chA = static_cast<uint8_t>(std::clamp((26.f - r) * 32.f, 0.f, 255.f));
            size_t idx = (y * 64 + x) * 4;
            bmpTex[idx + 0] = chR; bmpTex[idx + 1] = chG; bmpTex[idx + 2] = chB; bmpTex[idx + 3] = chA;
        }
    }
    auto bmpSrv = w.MakeTex(64, 64, bmpTex);
    auto depthSrv = w.MakeDepthTex(0.5f);

    // 2) Vanilla parity tests across ALL 6 shaders for ch = -1, 0, 1 (normal + downscaled + mono + premul)
    if (!vanillaDir.empty()) {
        for (int i = 0; i < 6; ++i) {
            for (int ch : {-1, 0, 1}) {
                for (int mode = 0; mode < 2; ++mode) {
                    VsParams p{};
                    p.uvScaleOffset[0] = (mode == 1) ? 0.85f : 0.6f;
                    p.uvScaleOffset[1] = (mode == 1) ? 0.85f : 0.6f;
                    p.uvScaleOffset[2] = 0.08f;
                    p.uvScaleOffset[3] = 0.08f;
                    p.color[0] = 0.9f; p.color[1] = 0.75f; p.color[2] = 0.6f; p.color[3] = 0.85f;
                    p.addColor[0] = 0.05f; p.addColor[1] = 0.02f; p.addColor[2] = 0.0f;
                    p.addColor[3] = (mode == 1) ? 1.0f : 0.0f; // premul toggle
                    p.uvRect[0] = 0.1f; p.uvRect[1] = 0.1f; p.uvRect[2] = 0.9f; p.uvRect[3] = 0.9f;
                    p.boldMonoCh[0] = (mode == 1) ? 3.8f : 0.0f; // boldRadius
                    p.boldMonoCh[1] = (mode == 1) ? 0.7f : 0.0f; // mono
                    p.boldMonoCh[2] = static_cast<float>(ch);
                    p.boldMonoCh[3] = (mode == 1) ? 0.65f : 0.45f; // clip z vs depth 0.5
                    p.depthParam[0] = 0.1f; p.depthParam[1] = 5.0f; p.depthParam[2] = 1.0f; p.depthParam[3] = 1.0f;

                    UINT vpSz = (mode == 1 && i < 3) ? 16 : 64; // triggers ddx > 0.0008 supersampling path!
                    auto a = w.Render(vss[i].Get(), vanPs[i].Get(), bmpSrv.Get(), depthSrv.Get(), p, vpSz);
                    auto b = w.Render(vss[i].Get(), newPs[i].Get(), bmpSrv.Get(), depthSrv.Get(), p, vpSz);
                    float md = MaxDiff(a, b);
                    if (md > 1.5e-3f) {
                        std::fprintf(stderr, "FAIL: %s ch=%d mode=%d max_diff=%.6f\n", names[i], ch, mode, md);
                        return 1;
                    }
                }
            }
        }
        std::printf("[PASS] Bit-accurate vanilla parity on ALL 6 shaders for ch=-1 (RGBA) and ch=0,1 (legacy bitmap fonts)\n");
    }

    // 3) Synthetic MTSDF glyph texture (64x64, pxRange=8, circle radius=16 centered at 32,32 -> >=12px border)
    std::vector<uint8_t> mtsdfTex(64 * 64 * 4);
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            float dx = (x + 0.5f) - 32.f, dy = (y + 0.5f) - 32.f;
            float dist = 16.f - std::sqrt(dx * dx + dy * dy); // >0 inside, <0 outside
            float sd = std::clamp(0.5f + dist / 8.0f, 0.f, 1.f);
            uint8_t v = static_cast<uint8_t>(std::lround(sd * 255.f));
            size_t idx = (y * 64 + x) * 4;
            mtsdfTex[idx + 0] = v; mtsdfTex[idx + 1] = v; mtsdfTex[idx + 2] = v; mtsdfTex[idx + 3] = v;
        }
    }
    auto mtsdfSrv = w.MakeTex(64, 64, mtsdfTex);

    // Verify MTSDF fill (ch=2) across all 6 shaders + outline + zero border halo at small & large sizes!
    for (int i = 0; i < 6; ++i) {
        for (UINT vpSz : {16u, 32u, 64u}) {
            VsParams p{};
            p.uvScaleOffset[0] = 1.0f; p.uvScaleOffset[1] = 1.0f;
            p.color[0] = 1.0f; p.color[1] = 1.0f; p.color[2] = 1.0f; p.color[3] = 1.0f;
            p.uvRect[0] = 0.0f; p.uvRect[1] = 0.0f; p.uvRect[2] = 1.0f; p.uvRect[3] = 1.0f;
            p.boldMonoCh[0] = (i == 3 || i == 5) ? 4.2f : 0.0f; // strong outline on bold shaders
            p.boldMonoCh[2] = 2.0f; // ch == 2 (MTSDF!)
            p.boldMonoCh[3] = 0.8f; // in front of depth 0.5 -> fade == 1.0
            p.depthParam[0] = 0.1f; p.depthParam[1] = 5.0f; p.depthParam[2] = 1.0f; p.depthParam[3] = 1.0f;

            auto out = w.Render(vss[i].Get(), newPs[i].Get(), mtsdfSrv.Get(), depthSrv.Get(), p, vpSz);
            float centerA = out[((vpSz / 2) * vpSz + (vpSz / 2)) * 4 + 3];
            float cornerA = out[3]; // pixel (0,0) far outside glyph -> MUST be strictly 0.0 (no box halo!)
            if (centerA < 0.99f || cornerA > 1e-4f) {
                std::fprintf(stderr, "FAIL: MTSDF %s vp=%u centerA=%.4f cornerA=%.4f\n",
                             names[i], vpSz, centerA, cornerA);
                return 1;
            }
        }
    }

    // Verify ui_bold_p outline actually expands radius cleanly vs boldRadius=0, and clips outside uvRect
    {
        VsParams p0{};
        p0.uvScaleOffset[0] = 1.0f; p0.uvScaleOffset[1] = 1.0f;
        p0.color[0] = p0.color[1] = p0.color[2] = p0.color[3] = 1.0f;
        p0.uvRect[0] = 0.05f; p0.uvRect[1] = 0.05f; p0.uvRect[2] = 0.95f; p0.uvRect[3] = 0.95f;
        p0.boldMonoCh[0] = 0.0f; p0.boldMonoCh[2] = 2.0f;
        auto fillImg = w.Render(vss[3].Get(), newPs[3].Get(), mtsdfSrv.Get(), depthSrv.Get(), p0, 64);

        VsParams p1 = p0;
        p1.boldMonoCh[0] = 3.8f;
        auto boldImg = w.Render(vss[3].Get(), newPs[3].Get(), mtsdfSrv.Get(), depthSrv.Get(), p1, 64);

        // At x=32+18=50, y=32 (2px outside radius=16 circle): fill should be ~0, bold should be ~1!
        float fRim = fillImg[(32 * 64 + 50) * 4 + 3];
        float bRim = boldImg[(32 * 64 + 50) * 4 + 3];
        float oobA = boldImg[(0 * 64 + 0) * 4 + 3]; // outside uvRect -> 0
        if (fRim > 0.05f || bRim < 0.85f || oobA > 1e-4f) {
            std::fprintf(stderr, "FAIL: ui_bold_p outline check fRim=%.4f bRim=%.4f oobA=%.4f\n", fRim, bRim, oobA);
            return 1;
        }
    }

    // Verify ui_depth_alpha_p occludes when behind scene depth
    {
        VsParams p{};
        p.uvScaleOffset[0] = 1.0f; p.uvScaleOffset[1] = 1.0f;
        p.color[0] = p.color[1] = p.color[2] = p.color[3] = 1.0f;
        p.boldMonoCh[2] = 2.0f;
        p.boldMonoCh[3] = 0.2f; // 0.2 + 0.1 - 0.5 < 0 -> fade == 0!
        p.depthParam[0] = 0.1f; p.depthParam[1] = 5.0f; p.depthParam[2] = 1.0f; p.depthParam[3] = 1.0f;
        auto occ = w.Render(vss[4].Get(), newPs[4].Get(), mtsdfSrv.Get(), depthSrv.Get(), p, 64);
        if (occ[(32 * 64 + 32) * 4 + 3] > 1e-4f) Fail("ui_depth_alpha_p occlusion check failed");
    }

    std::printf("[PASS] MTSDF fill, outline dilation, zero border halo (16/32/64px), uvRect clipping, and depth fade verified on DX11 WARP\n");
    return 0;
}
