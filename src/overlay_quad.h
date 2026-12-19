#pragma once

#include <d3d11.h>
#include <d3dcompiler.h>

#include <cstdint>
#include <cstring>

namespace ysx_overlay {

struct QuadVert {
    float x, y, u, v;
};

constexpr char kQuadHLSL[] = R"(
struct VSIn { float2 pos : POSITION; float2 uv : TEXCOORD0; };
struct PSIn { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
Texture2D tex0 : register(t0);
SamplerState samp0 : register(s0);
PSIn VSMain(VSIn i) {
    PSIn o;
    o.pos = float4(i.pos, 0.0, 1.0);
    o.uv = i.uv;
    return o;
}
float4 PSMain(PSIn i) : SV_TARGET {
    return tex0.Sample(samp0, i.uv);
}
)";

// Shared D3D11 passthrough quad pipeline for overlays (header-only; keeps winmm.dll ABI minimal).
struct QuadPipeline {
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11InputLayout* il = nullptr;
    ID3D11Buffer* vb = nullptr;
    ID3D11SamplerState* samp = nullptr;
    ID3D11BlendState* blend = nullptr;
    ID3D11DepthStencilState* ds = nullptr;
    ID3D11RasterizerState* rast = nullptr;

    void Release() {
        auto rel = [](auto*& p) {
            if (p) {
                p->Release();
                p = nullptr;
            }
        };
        rel(rast);
        rel(ds);
        rel(blend);
        rel(samp);
        rel(vb);
        rel(il);
        rel(ps);
        rel(vs);
    }

    bool Init(ID3D11Device* dev, D3D11_FILTER filter, D3D11_BLEND src_blend) {
        if (!dev) return false;
        Release();

        ID3DBlob* vsb = nullptr;
        ID3DBlob* psb = nullptr;
        if (FAILED(D3DCompile(kQuadHLSL, sizeof(kQuadHLSL) - 1, nullptr, nullptr, nullptr,
                              "VSMain", "vs_4_0", 0, 0, &vsb, nullptr))) {
            return false;
        }
        if (FAILED(D3DCompile(kQuadHLSL, sizeof(kQuadHLSL) - 1, nullptr, nullptr, nullptr,
                              "PSMain", "ps_4_0", 0, 0, &psb, nullptr))) {
            vsb->Release();
            return false;
        }

        const HRESULT hr_vs = dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
        const HRESULT hr_ps = dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
        D3D11_INPUT_ELEMENT_DESC desc[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        const HRESULT hr_il = dev->CreateInputLayout(desc, 2, vsb->GetBufferPointer(), vsb->GetBufferSize(), &il);
        vsb->Release();
        psb->Release();
        if (FAILED(hr_vs) || FAILED(hr_ps) || FAILED(hr_il)) {
            Release();
            return false;
        }

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = filter;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        dev->CreateSamplerState(&sd, &samp);

        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = src_blend;
        bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        dev->CreateBlendState(&bd, &blend);

        D3D11_DEPTH_STENCIL_DESC dsd{};
        dsd.DepthEnable = FALSE;
        dsd.StencilEnable = FALSE;
        dev->CreateDepthStencilState(&dsd, &ds);

        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        dev->CreateRasterizerState(&rd, &rast);

        D3D11_BUFFER_DESC vbd{};
        vbd.ByteWidth = sizeof(QuadVert) * 6;
        vbd.Usage = D3D11_USAGE_DYNAMIC;
        vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        vbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev->CreateBuffer(&vbd, nullptr, &vb);

        return vs && ps && il && vb && samp && blend && ds && rast;
    }

    void UpdateRectNdc(ID3D11DeviceContext* ctx, float l, float t, float r, float b) const {
        if (!ctx || !vb) return;
        const QuadVert verts[6] = {
            {l, t, 0.0f, 0.0f}, {r, t, 1.0f, 0.0f}, {r, b, 1.0f, 1.0f},
            {l, t, 0.0f, 0.0f}, {r, b, 1.0f, 1.0f}, {l, b, 0.0f, 1.0f},
        };
        D3D11_MAPPED_SUBRESOURCE vms{};
        if (SUCCEEDED(ctx->Map(vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &vms))) {
            std::memcpy(vms.pData, verts, sizeof(verts));
            ctx->Unmap(vb, 0);
        }
    }

    void UpdateRectPixels(ID3D11DeviceContext* ctx, float x0_px, float y0_px, float x1_px, float y1_px,
                          int client_w, int client_h) const {
        if (client_w <= 0 || client_h <= 0) return;
        const float l = (x0_px / client_w) * 2.0f - 1.0f;
        const float r = (x1_px / client_w) * 2.0f - 1.0f;
        const float t = 1.0f - (y0_px / client_h) * 2.0f;
        const float b = 1.0f - (y1_px / client_h) * 2.0f;
        UpdateRectNdc(ctx, l, t, r, b);
    }

    void Draw(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* rtv,
              ID3D11ShaderResourceView* srv, int client_w, int client_h) const {
        if (!ctx || !rtv || !srv || !vs || !ps || !il || !vb) return;
        D3D11_VIEWPORT vp{0, 0, static_cast<float>(client_w), static_cast<float>(client_h), 0.0f, 1.0f};
        ctx->RSSetViewports(1, &vp);
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        const float blend_factor[4] = {0, 0, 0, 0};
        ctx->OMSetBlendState(blend, blend_factor, 0xFFFFFFFF);
        ctx->OMSetDepthStencilState(ds, 0);
        ctx->RSSetState(rast);
        UINT stride = sizeof(QuadVert), offset = 0;
        ctx->IASetInputLayout(il);
        ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vs, nullptr, 0);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->PSSetShaderResources(0, 1, &srv);
        ctx->PSSetSamplers(0, 1, &samp);
        ctx->Draw(6, 0);
    }
};

inline bool CreateDynamicBgraTexture(ID3D11Device* dev, int w, int h,
                                     ID3D11Texture2D** out_tex,
                                     ID3D11ShaderResourceView** out_srv) {
    if (!dev || w <= 0 || h <= 0 || !out_tex || !out_srv) return false;
    *out_tex = nullptr;
    *out_srv = nullptr;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(w);
    td.Height = static_cast<UINT>(h);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DYNAMIC;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(dev->CreateTexture2D(&td, nullptr, out_tex)) || !*out_tex) {
        return false;
    }
    if (FAILED(dev->CreateShaderResourceView(*out_tex, nullptr, out_srv)) || !*out_srv) {
        (*out_tex)->Release();
        *out_tex = nullptr;
        return false;
    }
    return true;
}

inline bool UploadBgraTexture(ID3D11DeviceContext* ctx, ID3D11Texture2D* tex,
                              const void* src_bgra, int w, int h) {
    if (!ctx || !tex || !src_bgra || w <= 0 || h <= 0) return false;
    D3D11_MAPPED_SUBRESOURCE ms{};
    if (FAILED(ctx->Map(tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return false;
    const auto* src = static_cast<const uint8_t*>(src_bgra);
    auto* dst = static_cast<uint8_t*>(ms.pData);
    const size_t row_bytes = static_cast<size_t>(w) * 4;
    for (int y = 0; y < h; ++y) {
        std::memcpy(dst + static_cast<size_t>(y) * ms.RowPitch,
                    src + static_cast<size_t>(y) * row_bytes,
                    row_bytes);
    }
    ctx->Unmap(tex, 0);
    return true;
}

// RAII guard saving and restoring every D3D11 pipeline slot touched by QuadPipeline::Draw.
class D3D11StateGuard {
public:
    explicit D3D11StateGuard(ID3D11DeviceContext* ctx) : ctx_(ctx) {
        if (!ctx_) return;
        ctx_->OMGetRenderTargets(1, &old_rtv_, &old_dsv_);
        ctx_->RSGetViewports(&num_vp_, &old_vp_);
        ctx_->OMGetBlendState(&old_bs_, old_bf_, &old_sm_);
        ctx_->OMGetDepthStencilState(&old_ds_, &old_sref_);
        ctx_->RSGetState(&old_rs_);
        ctx_->IAGetInputLayout(&old_il_);
        ctx_->IAGetVertexBuffers(0, 1, &old_vb_, &old_vb_stride_, &old_vb_offset_);
        ctx_->IAGetPrimitiveTopology(&old_topo_);
        ctx_->VSGetShader(&old_vs_, old_vs_ci_, &old_vs_ci_cnt_);
        ctx_->PSGetShader(&old_ps_, old_ps_ci_, &old_ps_ci_cnt_);
        ctx_->PSGetShaderResources(0, 1, &old_srv_);
        ctx_->PSGetSamplers(0, 1, &old_samp_);
    }

    ~D3D11StateGuard() {
        if (!ctx_) return;
        ctx_->OMSetRenderTargets(1, &old_rtv_, old_dsv_);
        if (num_vp_ > 0) ctx_->RSSetViewports(1, &old_vp_);
        ctx_->OMSetBlendState(old_bs_, old_bf_, old_sm_);
        ctx_->OMSetDepthStencilState(old_ds_, old_sref_);
        ctx_->RSSetState(old_rs_);
        ctx_->IASetInputLayout(old_il_);
        ctx_->IASetVertexBuffers(0, 1, &old_vb_, &old_vb_stride_, &old_vb_offset_);
        ctx_->IASetPrimitiveTopology(old_topo_);
        ctx_->VSSetShader(old_vs_, old_vs_ci_, old_vs_ci_cnt_);
        ctx_->PSSetShader(old_ps_, old_ps_ci_, old_ps_ci_cnt_);
        ctx_->PSSetShaderResources(0, 1, &old_srv_);
        ctx_->PSSetSamplers(0, 1, &old_samp_);

        auto rel = [](auto* p) { if (p) p->Release(); };
        rel(old_rtv_);
        rel(old_dsv_);
        rel(old_bs_);
        rel(old_ds_);
        rel(old_rs_);
        rel(old_il_);
        rel(old_vb_);
        rel(old_vs_);
        rel(old_ps_);
        rel(old_srv_);
        rel(old_samp_);
        for (UINT i = 0; i < old_vs_ci_cnt_; ++i) rel(old_vs_ci_[i]);
        for (UINT i = 0; i < old_ps_ci_cnt_; ++i) rel(old_ps_ci_[i]);
    }

    D3D11StateGuard(const D3D11StateGuard&) = delete;
    D3D11StateGuard& operator=(const D3D11StateGuard&) = delete;

private:
    ID3D11DeviceContext* ctx_ = nullptr;
    ID3D11RenderTargetView* old_rtv_ = nullptr;
    ID3D11DepthStencilView* old_dsv_ = nullptr;
    D3D11_VIEWPORT old_vp_{};
    UINT num_vp_ = 1;
    ID3D11BlendState* old_bs_ = nullptr;
    FLOAT old_bf_[4]{};
    UINT old_sm_ = 0;
    ID3D11DepthStencilState* old_ds_ = nullptr;
    UINT old_sref_ = 0;
    ID3D11RasterizerState* old_rs_ = nullptr;
    ID3D11InputLayout* old_il_ = nullptr;
    ID3D11Buffer* old_vb_ = nullptr;
    UINT old_vb_stride_ = 0;
    UINT old_vb_offset_ = 0;
    D3D11_PRIMITIVE_TOPOLOGY old_topo_ = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11VertexShader* old_vs_ = nullptr;
    ID3D11ClassInstance* old_vs_ci_[8]{};
    UINT old_vs_ci_cnt_ = 8;
    ID3D11PixelShader* old_ps_ = nullptr;
    ID3D11ClassInstance* old_ps_ci_[8]{};
    UINT old_ps_ci_cnt_ = 8;
    ID3D11ShaderResourceView* old_srv_ = nullptr;
    ID3D11SamplerState* old_samp_ = nullptr;
};

} // namespace ysx_overlay
