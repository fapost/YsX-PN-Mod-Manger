#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "fish_logic.h"
#include "ysx_mod_plugin.h"
#include "ysx_plugin_util.h"
#include "ysx_overlay_quad.h"
#include "ysx_save_service.h"
#include "ysx_ui_service.h"

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace {

constexpr size_t kMaxVisibleIslands = 64;

const YsXModHostAPI*    g_api = nullptr;
const YsXUiServiceV1*   g_ui = nullptr;
const YsXSaveServiceV1* g_save = nullptr;
std::string g_mod_dir;
uint32_t g_hud_layer_id = 0;
std::atomic<bool> g_enabled{true};

struct TrackerConfig {
    int badge_offset_x = 26;
    int badge_offset_y = -22;
    float badge_scale = 1.0f;
    int show_zero_islands = 0;
    int show_summary = 1;
    int show_hover_list = 1;
    int dock_to_map_window = 1;
    int panel_x = 28;
    int panel_y = 112;
    float ui_scale = 1.0f;
    int use_story_filter = 1;
};
SRWLOCK g_cfg_lock = SRWLOCK_INIT;
TrackerConfig g_cfg{};
std::atomic<uint32_t> g_cfg_rev{1};

void LogInfo(const char* code, const char* msg) {
    if (g_api && g_api->log_info) g_api->log_info("FISH_TRACKER", code, msg);
}

void LogWarn(const char* code, const char* msg) {
    if (g_api && g_api->log_warn) g_api->log_warn("FISH_TRACKER", code, msg);
}

std::wstring Utf8ToWide(const char* s) {
    return (s && *s) ? ysx_util::Utf8ToWide(s) : std::wstring{};
}

float ReadIniFloatW(const wchar_t* sec, const wchar_t* key, float def_val, const wchar_t* path) {
    wchar_t buf[64]{};
    if (GetPrivateProfileStringW(sec, key, L"", buf, static_cast<DWORD>(std::size(buf)), path) == 0) {
        return def_val;
    }
    wchar_t* endp = nullptr;
    const float v = std::wcstof(buf, &endp);
    return (endp != buf && std::isfinite(v)) ? v : def_val;
}

void LoadConfig() {
    if (g_mod_dir.empty()) return;
    const std::wstring wpath = Utf8ToWide((g_mod_dir + "config.ini").c_str());
    if (wpath.empty()) return;
    const wchar_t* wp = wpath.c_str();

    TrackerConfig next{};
    next.badge_offset_x    = GetPrivateProfileIntW(L"Badge", L"offset_x",          next.badge_offset_x,    wp);
    next.badge_offset_y    = GetPrivateProfileIntW(L"Badge", L"offset_y",          next.badge_offset_y,    wp);
    next.badge_scale       = std::clamp(ReadIniFloatW(L"Badge", L"scale",          next.badge_scale,       wp), 0.5f, 2.0f);
    next.show_zero_islands = GetPrivateProfileIntW(L"Badge", L"show_zero_islands", next.show_zero_islands, wp);
    next.show_summary       = GetPrivateProfileIntW(L"Panel", L"show_summary",       next.show_summary,       wp);
    next.show_hover_list    = GetPrivateProfileIntW(L"Panel", L"show_hover_list",    next.show_hover_list,    wp);
    next.dock_to_map_window = GetPrivateProfileIntW(L"Panel", L"dock_to_map_window", next.dock_to_map_window, wp);
    next.panel_x            = GetPrivateProfileIntW(L"Panel", L"panel_x",            next.panel_x,            wp);
    next.panel_y            = GetPrivateProfileIntW(L"Panel", L"panel_y",            next.panel_y,            wp);
    next.ui_scale           = std::clamp(ReadIniFloatW(L"Panel", L"ui_scale",        next.ui_scale,           wp), 0.6f, 1.8f);
    next.use_story_filter  = GetPrivateProfileIntW(L"Logic", L"use_story_filter",  next.use_story_filter,  wp);

    AcquireSRWLockExclusive(&g_cfg_lock);
    g_cfg = next;
    ReleaseSRWLockExclusive(&g_cfg_lock);
    g_cfg_rev.fetch_add(1, std::memory_order_release);
}

TrackerConfig GetConfigSnapshot() {
    AcquireSRWLockShared(&g_cfg_lock);
    TrackerConfig copy = g_cfg;
    ReleaseSRWLockShared(&g_cfg_lock);
    return copy;
}

// ---------- Core Service Read-Only Queries (Zero Engine Offsets in Plugin) ----------

bool ReadItemNameUtf8(uint32_t item_id, char* out, size_t cap) {
    return g_ui && g_ui->get_game_text_name &&
           g_ui->get_game_text_name(YSX_UI_TEXT_ITEM, item_id, out, cap) != 0;
}

bool ReadIslandNameUtf8(uint32_t island_id, char* out, size_t cap) {
    return g_ui && g_ui->get_game_text_name &&
           g_ui->get_game_text_name(YSX_UI_TEXT_ISLAND, island_id, out, cap) != 0;
}

fish_tracker::MapWindowBox MakeMapWindowBox(const YsXUiSeaChartState& snap) {
    fish_tracker::MapWindowBox box{};
    box.open   = (snap.info_win_open != 0u);
    box.root_x = snap.info_root_x;
    box.root_y = snap.info_root_y;
    box.win_x  = snap.info_win_x;
    box.win_y  = snap.info_win_y;
    box.win_w  = snap.info_win_w;
    box.win_h  = snap.info_win_h;
    return box;
}

// ---------- Pre-Baked Retina-Crisp Fish Badge Atlas (1 GPU Draw Call for All Islands) ----------

// Atlas layout: 8 cols x 5 rows = 40 cells of 64x32 px (total 512x160).
// Cell idx = count (0..39): rounded navy pill + 4x4 SSAA vector fish icon + bold outlined count.
constexpr int kBadgeCellW = 64;
constexpr int kBadgeCellH = 32;
constexpr int kAtlasCols  = 8;
constexpr int kAtlasRows  = 5;
constexpr int kAtlasW     = kBadgeCellW * kAtlasCols; // 512
constexpr int kAtlasH     = kBadgeCellH * kAtlasRows; // 160

inline void PremulBlend(uint32_t& dst, float sr, float sg, float sb, float sa) {
    if (sa <= 0.001f) return;
    sa = std::min(1.0f, sa);
    const float da = ((dst >> 24) & 0xFFu) / 255.0f;
    const float dr = ((dst >> 16) & 0xFFu) / 255.0f;
    const float dg = ((dst >>  8) & 0xFFu) / 255.0f;
    const float db = ( dst        & 0xFFu) / 255.0f;
    const float inv = 1.0f - sa;
    const float out_a = std::min(1.0f, sa + da * inv);
    const float out_r = std::min(1.0f, sr * sa + dr * inv);
    const float out_g = std::min(1.0f, sg * sa + dg * inv);
    const float out_b = std::min(1.0f, sb * sa + db * inv);
    dst = (static_cast<uint32_t>(std::lround(out_a * 255.0f)) << 24) |
          (static_cast<uint32_t>(std::lround(out_r * 255.0f)) << 16) |
          (static_cast<uint32_t>(std::lround(out_g * 255.0f)) << 8) |
          (static_cast<uint32_t>(std::lround(out_b * 255.0f)));
}

// Signed distance to a rounded box centered at (0,0) with half-extents (hx, hy) and corner radius r.
inline float SdfRoundedBox(float px, float py, float hx, float hy, float r) {
    const float qx = std::fabs(px) - (hx - r);
    const float qy = std::fabs(py) - (hy - r);
    const float ox = std::max(qx, 0.0f);
    const float oy = std::max(qy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
}

// Returns fish coverage class at local icon coordinate (u, v) in [-1, 1] x [-1, 1] (facing right).
// 0 = outside, 1 = body/fin fill, 2 = dark eye, 3 = eye highlight.
inline int EvalFishShape(float u, float v) {
    // Eye near head (right side, slightly above midline)
    const float ex = u - 0.50f;
    const float ey = v + 0.14f;
    const float ed2 = ex * ex + ey * ey;
    if (ed2 < 0.011f) {
        const float hx = ex + 0.03f;
        const float hy = ey + 0.03f;
        return (hx * hx + hy * hy < 0.0022f) ? 3 : 2;
    }

    // Main fusiform body (tapered ellipse pointing right, slight tail taper on left)
    const float bx = (u - 0.14f) / 0.78f;
    const float taper = 1.0f - 0.24f * std::max(0.0f, -bx);
    const float by = v / (0.56f * std::max(0.35f, taper));
    if (bx * bx + by * by <= 1.0f) return 1;

    // Forked tail fin on the left (-0.98 <= u <= -0.44)
    if (u >= -0.98f && u <= -0.42f) {
        const float t = (-0.42f - u) / 0.56f; // 0 at peduncle, 1 at tail tips
        const float outer_y = 0.14f + 0.56f * t;
        const float notch_y = std::max(0.0f, (t - 0.42f) * 0.62f);
        const float av = std::fabs(v);
        if (av <= outer_y && av >= notch_y) return 1;
    }

    // Dorsal fin on top (-0.28 <= u <= 0.34, v < -0.30)
    if (u >= -0.28f && u <= 0.36f && v <= -0.28f && v >= -0.82f) {
        const float t = (u + 0.28f) / 0.64f; // 0..1
        const float fin_top = -0.34f - 0.44f * std::sin(t * 3.14159265f) * (1.0f - 0.25f * t);
        if (v >= fin_top) return 1;
    }

    // Ventral fin underneath (-0.18 <= u <= 0.24, v > 0.30)
    if (u >= -0.18f && u <= 0.24f && v >= 0.30f && v <= 0.72f) {
        const float t = (u + 0.18f) / 0.42f;
        const float fin_bot = 0.32f + 0.34f * std::sin(t * 3.14159265f);
        if (v <= fin_bot) return 1;
    }

    return 0;
}

void DrawFishBadgeCell(uint32_t* atlas, int cell_x, int cell_y, int count, HDC gdi_dc, HFONT font,
                       uint32_t* scratch_bits, int scratch_w, int scratch_h) {
    const bool high_count = (count >= 5);
    const bool zero_count = (count == 0);

    // 1. Pill background + subtle border + drop shadow
    const float cx = kBadgeCellW * 0.5f;
    const float cy = kBadgeCellH * 0.5f;
    for (int y = 0; y < kBadgeCellH; ++y) {
        uint32_t* row = atlas + (cell_y + y) * kAtlasW + cell_x;
        for (int x = 0; x < kBadgeCellW; ++x) {
            const float px = (x + 0.5f) - cx;
            const float py = (y + 0.5f) - cy;

            // Soft drop shadow
            const float sd_sh = SdfRoundedBox(px, py - 1.5f, cx - 2.0f, cy - 2.5f, 11.0f);
            if (sd_sh < 2.5f) {
                const float sa = std::clamp((2.5f - sd_sh) / 3.2f, 0.0f, 1.0f) * 0.52f;
                PremulBlend(row[x], 0.0f, 0.0f, 0.0f, sa);
            }

            // Main pill SDF
            const float sd = SdfRoundedBox(px, py, cx - 2.5f, cy - 3.0f, 10.5f);
            if (sd < 0.9f) {
                const float cov = std::clamp(0.9f - sd, 0.0f, 1.0f);
                const float grad = static_cast<float>(y) / static_cast<float>(kBadgeCellH);
                // Deep marine slate gradient
                float br = zero_count ? 0.14f : (0.06f + 0.03f * (1.0f - grad));
                float bg = zero_count ? 0.17f : (0.14f + 0.07f * (1.0f - grad));
                float bb = zero_count ? 0.21f : (0.24f + 0.10f * (1.0f - grad));
                PremulBlend(row[x], br, bg, bb, cov * 0.90f);

                // Crisp luminous rim
                if (sd > -1.7f) {
                    const float rim = std::clamp(1.0f - std::fabs(sd + 0.55f) / 1.15f, 0.0f, 1.0f);
                    if (high_count) {
                        PremulBlend(row[x], 1.00f, 0.80f, 0.34f, rim * cov * 0.96f); // gold rim
                    } else if (zero_count) {
                        PremulBlend(row[x], 0.55f, 0.62f, 0.70f, rim * cov * 0.75f);
                    } else {
                        PremulBlend(row[x], 0.38f, 0.88f, 0.98f, rim * cov * 0.94f); // aqua cyan rim
                    }
                }
            }
        }
    }

    // 2. 4x4 SSAA stylized vector fish icon on left half (x=5..33, y=5..27)
    const float fish_cx = 19.5f;
    const float fish_cy = 16.0f;
    const float fish_rx = 12.2f;
    const float fish_ry = 9.5f;
    for (int y = 4; y < kBadgeCellH - 4; ++y) {
        uint32_t* row = atlas + (cell_y + y) * kAtlasW + cell_x;
        for (int x = 4; x < 35; ++x) {
            int fill_hits = 0, eye_hits = 0, hi_hits = 0, outline_hits = 0;
            for (int sy = 0; sy < 4; ++sy) {
                for (int sx = 0; sx < 4; ++sx) {
                    const float fx = (x + (sx + 0.5f) * 0.25f - fish_cx) / fish_rx;
                    const float fy = (y + (sy + 0.5f) * 0.25f - fish_cy) / fish_ry;
                    const int cls = EvalFishShape(fx, fy);
                    if (cls == 1) ++fill_hits;
                    else if (cls == 2) ++eye_hits;
                    else if (cls == 3) ++hi_hits;
                    else {
                        // 1px dark outline check around silhouette
                        const float d = 0.10f;
                        if (EvalFishShape(fx + d, fy) || EvalFishShape(fx - d, fy) ||
                            EvalFishShape(fx, fy + d) || EvalFishShape(fx, fy - d)) {
                            ++outline_hits;
                        }
                    }
                }
            }
            if (outline_hits > 0 && (fill_hits + eye_hits + hi_hits) < 16) {
                PremulBlend(row[x], 0.03f, 0.07f, 0.12f, (outline_hits / 16.0f) * 0.92f);
            }
            if (fill_hits > 0) {
                const float t = std::clamp((y - 7.0f) / 18.0f, 0.0f, 1.0f);
                // Warm golden-aqua fish gradient
                float fr = zero_count ? 0.55f : (high_count ? (1.00f - 0.05f * t) : (0.36f + 0.58f * (1.0f - t)));
                float fg = zero_count ? 0.60f : (high_count ? (0.86f - 0.26f * t) : (0.94f - 0.16f * t));
                float fb = zero_count ? 0.66f : (high_count ? (0.32f - 0.12f * t) : (1.00f - 0.12f * t));
                PremulBlend(row[x], fr, fg, fb, fill_hits / 16.0f);
            }
            if (eye_hits > 0) {
                PremulBlend(row[x], 0.05f, 0.08f, 0.13f, eye_hits / 16.0f);
            }
            if (hi_hits > 0) {
                PremulBlend(row[x], 1.0f, 1.0f, 1.0f, hi_hits / 16.0f);
            }
        }
    }

    // 3. Bold outlined count digits on right half (x=34..60)
    if (!gdi_dc || !font || !scratch_bits) return;
    wchar_t num_buf[8]{};
    swprintf_s(num_buf, L"%d", count);

    HGDIOBJ old_font = SelectObject(gdi_dc, font);
    SIZE sz{};
    const int nlen = static_cast<int>(wcslen(num_buf));
    GetTextExtentPoint32W(gdi_dc, num_buf, nlen, &sz);
    const int pad = 2;
    const int mw = std::min(scratch_w, static_cast<int>(sz.cx) + pad * 2);
    const int mh = std::min(scratch_h, static_cast<int>(sz.cy) + pad * 2);
    for (int r = 0; r < mh; ++r) {
        std::memset(scratch_bits + r * scratch_w, 0, static_cast<size_t>(mw) * 4);
    }

    SetBkMode(gdi_dc, TRANSPARENT);
    SetTextColor(gdi_dc, RGB(255, 255, 255));
    TextOutW(gdi_dc, pad, pad, num_buf, nlen);
    GdiFlush();
    SelectObject(gdi_dc, old_font);

    // Center text horizontally inside [34, 60] and vertically inside [0, 32]
    const int dst_x0 = 34 + std::max(0, (26 - static_cast<int>(sz.cx)) / 2) - pad;
    const int dst_y0 = (kBadgeCellH - static_cast<int>(sz.cy)) / 2 - pad;

    const float tr = high_count ? 1.00f : 0.98f;
    const float tg = high_count ? 0.92f : 0.98f;
    const float tb = high_count ? 0.56f : 1.00f;

    // 1px dark outline pass + foreground pass
    for (int py = 0; py < mh; ++py) {
        for (int px = 0; px < mw; ++px) {
            const uint32_t pix = scratch_bits[py * scratch_w + px];
            const float cov = static_cast<float>(pix & 0xFFu) / 255.0f;
            if (cov <= 0.04f) continue;
            const int ax = dst_x0 + px;
            const int ay = dst_y0 + py;
            for (int oy = -1; oy <= 1; ++oy) {
                for (int ox = -1; ox <= 1; ++ox) {
                    if (ox == 0 && oy == 0) continue;
                    const int tx = ax + ox;
                    const int ty = ay + oy;
                    if (tx >= 2 && tx < kBadgeCellW - 2 && ty >= 2 && ty < kBadgeCellH - 2) {
                        PremulBlend(atlas[(cell_y + ty) * kAtlasW + cell_x + tx], 0.02f, 0.05f, 0.09f, cov * 0.85f);
                    }
                }
            }
        }
    }
    for (int py = 0; py < mh; ++py) {
        for (int px = 0; px < mw; ++px) {
            const uint32_t pix = scratch_bits[py * scratch_w + px];
            const float cov = static_cast<float>(pix & 0xFFu) / 255.0f;
            if (cov <= 0.04f) continue;
            const int ax = dst_x0 + px;
            const int ay = dst_y0 + py;
            if (ax >= 2 && ax < kBadgeCellW - 2 && ay >= 2 && ay < kBadgeCellH - 2) {
                PremulBlend(atlas[(cell_y + ay) * kAtlasW + cell_x + ax], tr, tg, tb, cov);
            }
        }
    }
}

struct BadgeBatchRenderer {
    ID3D11Device* dev = nullptr;
    ysx_overlay::QuadPipeline pipe{};
    ID3D11Buffer* batch_vb = nullptr;
    ID3D11Texture2D* atlas_tex = nullptr;
    ID3D11ShaderResourceView* atlas_srv = nullptr;

    void Release() {
        auto rel = [](auto*& p) { if (p) { p->Release(); p = nullptr; } };
        rel(atlas_srv);
        rel(atlas_tex);
        rel(batch_vb);
        pipe.Release();
        dev = nullptr;
    }

    bool EnsureInit(ID3D11Device* d, ID3D11DeviceContext* ctx) {
        if (!d || !ctx) return false;
        if (dev == d && atlas_srv && batch_vb && pipe.vs) return true;
        Release();

        if (!pipe.Init(d, D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_BLEND_ONE)) {
            Release();
            return false;
        }

        D3D11_BUFFER_DESC vbd{};
        vbd.ByteWidth = static_cast<UINT>(sizeof(ysx_overlay::QuadVert) * 6 * kMaxVisibleIslands);
        vbd.Usage = D3D11_USAGE_DYNAMIC;
        vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        vbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(d->CreateBuffer(&vbd, nullptr, &batch_vb)) || !batch_vb) {
            Release();
            return false;
        }

        // Rasterize all 40 badge cells (0..39) ONCE into CPU BGRA buffer and upload
        std::vector<uint32_t> pixels(static_cast<size_t>(kAtlasW) * kAtlasH, 0u);
        HDC dc = CreateCompatibleDC(nullptr);
        HFONT font = CreateFontW(-19, 0, 0, 0, FW_HEAVY, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
        constexpr int sw = 64, sh = 40;
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = sw;
        bmi.bmiHeader.biHeight = -sh;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        uint32_t* sbits = nullptr;
        HBITMAP dib = dc ? CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, reinterpret_cast<void**>(&sbits), nullptr, 0) : nullptr;
        HGDIOBJ old_bmp = (dc && dib) ? SelectObject(dc, dib) : nullptr;

        for (int n = 0; n < kAtlasCols * kAtlasRows; ++n) {
            const int cx = (n % kAtlasCols) * kBadgeCellW;
            const int cy = (n / kAtlasCols) * kBadgeCellH;
            DrawFishBadgeCell(pixels.data(), cx, cy, n, dc, font, sbits, sw, sh);
        }

        if (dc && old_bmp) SelectObject(dc, old_bmp);
        if (dib) DeleteObject(dib);
        if (font) DeleteObject(font);
        if (dc) DeleteDC(dc);

        if (!ysx_overlay::CreateDynamicBgraTexture(d, kAtlasW, kAtlasH, &atlas_tex, &atlas_srv) ||
            !ysx_overlay::UploadBgraTexture(ctx, atlas_tex, pixels.data(), kAtlasW, kAtlasH)) {
            Release();
            return false;
        }
        dev = d;
        return true;
    }

    struct DrawItem {
        float x0, y0, x1, y1;
        int count;
    };

    void DrawBatch(ID3D11Device* d, ID3D11DeviceContext* ctx, IDXGISwapChain* sc,
                   int screen_w, int screen_h, const DrawItem* items, size_t item_count) {
        if (!items || item_count == 0 || !EnsureInit(d, ctx) || !sc) return;

        ID3D11Texture2D* bb = nullptr;
        if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb))) || !bb) return;
        ID3D11RenderTargetView* rtv = nullptr;
        const HRESULT hr_rtv = d->CreateRenderTargetView(bb, nullptr, &rtv);
        bb->Release();
        if (FAILED(hr_rtv) || !rtv) return;

        const size_t n = std::min(item_count, kMaxVisibleIslands);
        D3D11_MAPPED_SUBRESOURCE vms{};
        if (SUCCEEDED(ctx->Map(batch_vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &vms))) {
            auto* out_v = static_cast<ysx_overlay::QuadVert*>(vms.pData);
            const float inv_w = 2.0f / static_cast<float>(screen_w);
            const float inv_h = 2.0f / static_cast<float>(screen_h);
            const float cell_du = 1.0f / static_cast<float>(kAtlasCols);
            const float cell_dv = 1.0f / static_cast<float>(kAtlasRows);

            for (size_t i = 0; i < n; ++i) {
                const int cell = std::clamp(items[i].count, 0, kAtlasCols * kAtlasRows - 1);
                const float u0 = (cell % kAtlasCols) * cell_du;
                const float v0 = (cell / kAtlasCols) * cell_dv;
                const float u1 = u0 + cell_du;
                const float v1 = v0 + cell_dv;

                const float l = items[i].x0 * inv_w - 1.0f;
                const float r = items[i].x1 * inv_w - 1.0f;
                const float t = 1.0f - items[i].y0 * inv_h;
                const float b = 1.0f - items[i].y1 * inv_h;

                ysx_overlay::QuadVert* q = out_v + i * 6;
                q[0] = {l, t, u0, v0};
                q[1] = {r, t, u1, v0};
                q[2] = {r, b, u1, v1};
                q[3] = {l, t, u0, v0};
                q[4] = {r, b, u1, v1};
                q[5] = {l, b, u0, v1};
            }
            ctx->Unmap(batch_vb, 0);

            ysx_overlay::D3D11StateGuard guard(ctx);
            D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(screen_w), static_cast<float>(screen_h), 0.0f, 1.0f};
            ctx->RSSetViewports(1, &vp);
            ctx->OMSetRenderTargets(1, &rtv, nullptr);
            const float bf[4] = {0, 0, 0, 0};
            ctx->OMSetBlendState(pipe.blend, bf, 0xFFFFFFFFu);
            ctx->OMSetDepthStencilState(pipe.ds, 0);
            ctx->RSSetState(pipe.rast);
            UINT stride = sizeof(ysx_overlay::QuadVert), offset = 0;
            ctx->IASetInputLayout(pipe.il);
            ctx->IASetVertexBuffers(0, 1, &batch_vb, &stride, &offset);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader(pipe.vs, nullptr, 0);
            ctx->PSSetShader(pipe.ps, nullptr, 0);
            ctx->PSSetShaderResources(0, 1, &atlas_srv);
            ctx->PSSetSamplers(0, 1, &pipe.samp);
            ctx->Draw(static_cast<UINT>(n * 6), 0);
        }
        rtv->Release();
    }
};

BadgeBatchRenderer g_badges{};

// Corner summary + hovered-island list surface (owned by core_ui, only re-rendered on state change)
YsXUiSurface* g_panel_surf = nullptr;
int g_panel_w = 0;
int g_panel_h = 0;

struct PanelCacheKey {
    bool valid = false;
    uint64_t fed_mask = 0;
    uint64_t in_bag_mask = 0;
    uint64_t missing_mask = 0;
    uint32_t hovered_island = 0;
    uint64_t hovered_island_missing = 0;
    uint32_t cfg_rev = 0;
    int surf_w = 0;
    int surf_h = 0;
    bool docked = false;
    bool attached_to_window = false;
    fish_tracker::UiLang lang = fish_tracker::UiLang::En;

    bool Equals(const PanelCacheKey& o) const {
        return valid == o.valid && fed_mask == o.fed_mask && in_bag_mask == o.in_bag_mask &&
               missing_mask == o.missing_mask && hovered_island == o.hovered_island &&
               hovered_island_missing == o.hovered_island_missing && cfg_rev == o.cfg_rev &&
               surf_w == o.surf_w && surf_h == o.surf_h && docked == o.docked &&
               attached_to_window == o.attached_to_window && lang == o.lang;
    }
};
PanelCacheKey g_panel_cache{};

const wchar_t* PickLang(fish_tracker::UiLang lang, const wchar_t* zh, const wchar_t* ja, const wchar_t* en) {
    return (lang == fish_tracker::UiLang::Zh) ? zh : (lang == fish_tracker::UiLang::Ja ? ja : en);
}

std::wstring FishNameW(size_t idx) {
    char buf[96]{};
    const auto& f = fish_tracker::kPenguinFish[idx];
    return Utf8ToWide(ReadItemNameUtf8(f.item_id, buf, sizeof(buf)) ? buf : f.fallback_name);
}

std::wstring IslandNameW(uint32_t island_id) {
    char buf[128]{};
    return Utf8ToWide(ReadIslandNameUtf8(island_id, buf, sizeof(buf)) ? buf : fish_tracker::FallbackIslandName(island_id));
}

PanelCacheKey MakePanelKey(const fish_tracker::FishProgress& prog, uint32_t hov_id, uint64_t hov_mask,
                           int w, int h, bool docked, bool attached, fish_tracker::UiLang lang) {
    return {true, prog.fed_mask, prog.in_bag_unfed_mask, prog.missing_unfed_mask,
            hov_id, hov_mask, g_cfg_rev.load(std::memory_order_acquire),
            w, h, docked, attached, lang};
}

void MaybeHotReloadConfig(ULONGLONG now) {
    static ULONGLONG s_last_stat_ms = 0;
    static FILETIME s_last_ft{};
    static bool s_ft_valid = false;
    if (now - s_last_stat_ms < 500ULL) return;
    s_last_stat_ms = now;
    if (g_mod_dir.empty()) return;
    const std::wstring wini = Utf8ToWide((g_mod_dir + "config.ini").c_str());
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!wini.empty() && GetFileAttributesExW(wini.c_str(), GetFileExInfoStandard, &fad)) {
        if (!s_ft_valid ||
            fad.ftLastWriteTime.dwLowDateTime != s_last_ft.dwLowDateTime ||
            fad.ftLastWriteTime.dwHighDateTime != s_last_ft.dwHighDateTime) {
            s_last_ft = fad.ftLastWriteTime;
            s_ft_valid = true;
            LoadConfig();
        }
    }
}

bool EnsurePanelSurface(int tex_w, int tex_h, bool& size_changed) {
    size_changed = false;
    if (!g_panel_surf) {
        g_panel_surf = g_ui->create_surface(tex_w, tex_h);
        if (!g_panel_surf) return false;
        g_panel_w = tex_w;
        g_panel_h = tex_h;
        size_changed = true;
    } else if (g_panel_w != tex_w || g_panel_h != tex_h) {
        if (!g_ui->resize_surface(g_panel_surf, tex_w, tex_h)) return false;
        g_panel_w = tex_w;
        g_panel_h = tex_h;
        size_changed = true;
    }
    return true;
}

void DrawDockedMapInfoPanel(const YsXUiRenderContext* ctx, const TrackerConfig& cfg,
                            const YsXUiSeaChartState& snap, const fish_tracker::FishProgress& prog,
                            uint64_t hovered_missing_mask, bool hovered_has_fishing,
                            fish_tracker::UiLang lang, float res_scale) {
    const bool show_island = (cfg.show_hover_list != 0) && (snap.hovered_island_id != 0u) && hovered_has_fishing;
    const bool show_summary = (cfg.show_summary != 0);
    if (!show_island && !show_summary) return;

    const int missing_on_hover = show_island ? fish_tracker::PopCount64(hovered_missing_mask) : 0;
    const bool show_tuna_note = show_summary &&
                                ((prog.missing_unfed_mask & (1ULL << fish_tracker::kOnyxTunaIndex)) != 0ULL);

    // 2-column compact fish grid (up to 10 slots = max 5 lines)
    constexpr int kMaxFishSlots = 10;
    const int fish_slots = (show_island && missing_on_hover > 0) ? std::min(missing_on_hover, kMaxFishSlots) : 0;
    const int fish_rows  = (fish_slots + 1) / 2;

    // Height calculation in 1080p virtual reference pixels (aligned to mapmenu_window.lay rhythm)
    const float pad_top_ref     = 11.0f;
    const float pad_bot_ref     = 12.0f;
    const float stat_row_h_ref  = 34.0f;
    const float fish_row_h_ref  = 24.0f;
    const float divider_h_ref   = 10.0f;
    const float foot_row_h_ref  = 22.0f;

    float panel_h_ref = pad_top_ref + pad_bot_ref;
    if (show_island) {
        panel_h_ref += stat_row_h_ref;
        if (fish_rows > 0) panel_h_ref += static_cast<float>(fish_rows) * fish_row_h_ref + 4.0f;
    }
    if (show_island && show_summary) panel_h_ref += divider_h_ref;
    if (show_summary) {
        panel_h_ref += foot_row_h_ref;
        if (show_tuna_note) panel_h_ref += foot_row_h_ref;
    }

    const fish_tracker::DockedPanelRect dock = fish_tracker::ComputeDockedPanelRect(MakeMapWindowBox(snap), panel_h_ref);
    const int tex_w = std::clamp(static_cast<int>(std::lround(dock.width_ref * res_scale)), 260, 1400);
    const int tex_h = std::clamp(static_cast<int>(std::lround(panel_h_ref * res_scale)), 32, 900);

    bool size_changed = false;
    if (!EnsurePanelSurface(tex_w, tex_h, size_changed)) return;

    const PanelCacheKey key = MakePanelKey(
        prog, show_island ? snap.hovered_island_id : 0u,
        show_island ? hovered_missing_mask : 0ULL,
        tex_w, tex_h, true, dock.attached_to_window, lang);
    const bool dirty = size_changed || !g_panel_cache.Equals(key);

    if (dirty) {
        g_ui->surface_clear(g_panel_surf);

        // Native ui_win02.dds translucent slate-charcoal body + antique brass frame
        const int bw  = std::max(2, static_cast<int>(std::lround(2.0f * res_scale)));
        const int pip = std::max(4, static_cast<int>(std::lround(5.0f * res_scale)));
        g_ui->surface_fill_rect(g_panel_surf, 0, 0, tex_w, tex_h, 40, 46, 50, 198);
        g_ui->surface_fill_rect(g_panel_surf, bw, bw, tex_w - bw * 2, bw, 24, 28, 30, 80);
        g_ui->surface_fill_rect(g_panel_surf, bw, tex_h - bw * 2, tex_w - bw * 2, bw, 20, 24, 26, 95);
        g_ui->surface_fill_rect(g_panel_surf, 0, 0, bw, tex_h, 114, 106, 80, 248);
        g_ui->surface_fill_rect(g_panel_surf, tex_w - bw, 0, bw, tex_h, 114, 106, 80, 248);
        g_ui->surface_fill_rect(g_panel_surf, 0, tex_h - bw, tex_w, bw, 114, 106, 80, 248);
        if (dock.attached_to_window) {
            g_ui->surface_fill_rect(g_panel_surf, bw, 0, tex_w - bw * 2, std::max(1, bw / 2), 114, 106, 80, 155);
        } else {
            g_ui->surface_fill_rect(g_panel_surf, 0, 0, tex_w, bw, 114, 106, 80, 248);
            g_ui->surface_fill_rect(g_panel_surf, 0, 0, pip, pip, 134, 124, 94, 255);
            g_ui->surface_fill_rect(g_panel_surf, tex_w - pip, 0, pip, pip, 134, 124, 94, 255);
        }
        g_ui->surface_fill_rect(g_panel_surf, 0, tex_h - pip, pip, pip, 134, 124, 94, 255);
        g_ui->surface_fill_rect(g_panel_surf, tex_w - pip, tex_h - pip, pip, pip, 134, 124, 94, 255);

        const int col_inset = std::max(16, static_cast<int>(std::lround(fish_tracker::kMapWinTextInsetRef * res_scale)));
        const int col_right = tex_w - col_inset;
        const int col2_x    = col_inset + std::max(80, (col_right - col_inset) / 2 + static_cast<int>(std::lround(4.0f * res_scale)));

        const int stat_px = std::max(14, static_cast<int>(std::lround(23.5f * res_scale)));
        const int fish_px = std::max(11, static_cast<int>(std::lround(17.0f * res_scale)));
        const int foot_px = std::max(11, static_cast<int>(std::lround(16.0f * res_scale)));

        int y = static_cast<int>(std::lround(pad_top_ref * res_scale));
        wchar_t line[192]{};

        if (show_island) {
            if (!dock.attached_to_window) {
                swprintf_s(line, L"%ls", IslandNameW(snap.hovered_island_id).c_str());
            } else {
                swprintf_s(line, L"%ls", PickLang(lang, L"企鹅待喂", L"ペンギン未給餌", L"Penguin Fish"));
            }
            g_ui->surface_draw_outlined_text(g_panel_surf, col_inset, y, stat_px, line, 246, 246, 244, 255, 0);

            if (missing_on_hover == 0) {
                g_ui->surface_draw_outlined_text(g_panel_surf, col_right, y, stat_px,
                                                 PickLang(lang, L"已完成", L"完了", L"Done"), 146, 240, 176, 255, 1);
            } else {
                swprintf_s(line, PickLang(lang, L"缺 %d 种", L"未所持 %d", L"Need %d"), missing_on_hover);
                g_ui->surface_draw_outlined_text(g_panel_surf, col_right, y, stat_px, line, 255, 224, 126, 255, 1);
            }
            y += static_cast<int>(std::lround(stat_row_h_ref * res_scale));

            if (fish_rows > 0) {
                const bool has_more = (missing_on_hover > kMaxFishSlots);
                const int max_named = has_more ? (kMaxFishSlots - 1) : fish_slots;
                const int fstep = static_cast<int>(std::lround(fish_row_h_ref * res_scale));
                int slot = 0;
                for (size_t i = 0; i < fish_tracker::kPenguinFishCount && slot < max_named; ++i) {
                    if ((hovered_missing_mask & (1ULL << i)) == 0ULL) continue;
                    swprintf_s(line, L"· %ls", FishNameW(i).c_str());
                    g_ui->surface_draw_outlined_text(g_panel_surf, (slot % 2 == 0) ? col_inset : col2_x,
                                                     y + (slot / 2) * fstep, fish_px, line, 236, 240, 244, 250, 0);
                    ++slot;
                }
                if (has_more) {
                    swprintf_s(line, PickLang(lang, L"· 其余 %d 种...", L"· 他 %d 種...", L"· +%d more..."),
                               missing_on_hover - slot);
                    g_ui->surface_draw_outlined_text(g_panel_surf, (slot % 2 == 0) ? col_inset : col2_x,
                                                     y + (slot / 2) * fstep, fish_px, line, 218, 206, 168, 245, 0);
                }
                y += fish_rows * fstep + static_cast<int>(std::lround(4.0f * res_scale));
            }
        }

        if (show_island && show_summary) {
            const int div_h = static_cast<int>(std::lround(divider_h_ref * res_scale));
            const int div_pad = std::max(10, col_inset - static_cast<int>(std::lround(14.0f * res_scale)));
            g_ui->surface_fill_rect(g_panel_surf, div_pad, y + div_h / 2 - 1, tex_w - div_pad * 2, 1, 134, 124, 94, 145);
            y += div_h;
        }

        if (show_summary) {
            const int frow_h = static_cast<int>(std::lround(foot_row_h_ref * res_scale));
            g_ui->surface_draw_outlined_text(g_panel_surf, col_inset, y, foot_px,
                                             PickLang(lang, L"企鹅喂鱼", L"ペンギン給餌", L"Penguin"), 224, 218, 200, 245, 0);
            swprintf_s(line, PickLang(lang, L"已喂 %d/39 · 背包 %d · 缺 %d",
                                      L"済 %d/39 · 所持 %d · 未 %d", L"Fed %d/39 · Bag %d · Need %d"),
                       prog.fed_count, prog.in_bag_unfed_count, prog.missing_unfed_count);
            const uint8_t sr = (prog.missing_unfed_count == 0) ? 146 : 168;
            const uint8_t sg = (prog.missing_unfed_count == 0) ? 240 : 228;
            const uint8_t sb = (prog.missing_unfed_count == 0) ? 176 : 246;
            g_ui->surface_draw_outlined_text(g_panel_surf, col_right, y, foot_px, line, sr, sg, sb, 250, 1);
            y += frow_h;

            if (show_tuna_note) {
                const std::wstring wtuna = FishNameW(fish_tracker::kOnyxTunaIndex);
                g_ui->surface_draw_outlined_text(g_panel_surf, col_inset, y, foot_px,
                                                 PickLang(lang, L"海域专属缺货", L"海域限定未所持", L"Sea Only Missing"),
                                                 236, 200, 118, 245, 0);
                g_ui->surface_draw_outlined_text(g_panel_surf, col_right, y, foot_px, wtuna.c_str(), 255, 224, 132, 255, 1);
            }
        }

        g_panel_cache = key;
    }

    const float dst_x = static_cast<float>(ctx->safe_left) + dock.left_ref * res_scale;
    const float dst_y = static_cast<float>(ctx->safe_top)  + dock.top_ref  * res_scale;
    g_ui->surface_present(ctx, g_panel_surf, dst_x, dst_y,
                          dst_x + static_cast<float>(tex_w), dst_y + static_cast<float>(tex_h),
                          dirty ? 1 : 0);
}

void DrawCornerPanel(const YsXUiRenderContext* ctx, const TrackerConfig& cfg,
                     const YsXUiSeaChartState& snap, const fish_tracker::FishProgress& prog,
                     uint64_t hovered_missing_mask, bool hovered_has_fishing, float res_scale) {
    if (!g_ui || snap.sub_menu_open || (!cfg.show_summary && !cfg.show_hover_list)) return;

    char sample_fish[96]{};
    const bool got_sample = ReadItemNameUtf8(fish_tracker::kPenguinFish[0].item_id, sample_fish, sizeof(sample_fish));
    const fish_tracker::UiLang lang = got_sample ? fish_tracker::DetectUiLangFromUtf8(sample_fish) : fish_tracker::UiLang::En;

    if (cfg.dock_to_map_window != 0) {
        DrawDockedMapInfoPanel(ctx, cfg, snap, prog, hovered_missing_mask, hovered_has_fishing, lang, res_scale);
        return;
    }

    const uint32_t hovered_island_id = snap.hovered_island_id;
    const float pscale = res_scale * cfg.ui_scale;
    const bool show_hover = (cfg.show_hover_list != 0) && (hovered_island_id != 0u) && hovered_has_fishing;
    const bool show_tuna_note = ((prog.missing_unfed_mask & (1ULL << fish_tracker::kOnyxTunaIndex)) != 0ULL);

    const int missing_on_hover = show_hover ? fish_tracker::PopCount64(hovered_missing_mask) : 0;
    const int listed_fish_lines = std::min(missing_on_hover, 10);
    const bool has_overflow = (missing_on_hover > 10);

    int total_lines = 0;
    if (cfg.show_summary) {
        total_lines += 2;
        if (show_tuna_note) total_lines += 1;
    }
    if (show_hover) {
        total_lines += 1; // island header
        total_lines += (missing_on_hover == 0) ? 1 : (listed_fish_lines + (has_overflow ? 1 : 0));
    }
    if (total_lines == 0) return;

    const int line_h = std::max(14, static_cast<int>(std::lround(21.0f * pscale)));
    const int pad_x  = std::max(8,  static_cast<int>(std::lround(12.0f * pscale)));
    const int pad_y  = std::max(6,  static_cast<int>(std::lround(10.0f * pscale)));
    const int sep_h  = (cfg.show_summary && show_hover) ? std::max(6, static_cast<int>(std::lround(10.0f * pscale))) : 0;

    const int tex_w = std::clamp(static_cast<int>(std::lround(340.0f * pscale)), 220, 720);
    const int tex_h = std::clamp(pad_y * 2 + total_lines * line_h + sep_h + 4, 48, 720);

    bool size_changed = false;
    if (!EnsurePanelSurface(tex_w, tex_h, size_changed)) return;

    const PanelCacheKey key = MakePanelKey(
        prog, show_hover ? hovered_island_id : 0u,
        show_hover ? hovered_missing_mask : 0ULL,
        tex_w, tex_h, false, false, lang);
    const bool dirty = size_changed || !g_panel_cache.Equals(key);

    if (dirty) {
        g_ui->surface_clear(g_panel_surf);
        g_ui->surface_fill_rect(g_panel_surf, 0, 0, tex_w, tex_h, 12, 24, 40, 212);
        g_ui->surface_fill_rect(g_panel_surf, 0, 0, tex_w, 2, 92, 210, 242, 220);
        g_ui->surface_fill_rect(g_panel_surf, 0, tex_h - 2, tex_w, 2, 92, 210, 242, 160);
        g_ui->surface_fill_rect(g_panel_surf, 0, 0, 2, tex_h, 92, 210, 242, 180);
        g_ui->surface_fill_rect(g_panel_surf, tex_w - 2, 0, 2, tex_h, 92, 210, 242, 180);

        const int title_px = std::max(11, static_cast<int>(std::lround(15.0f * pscale)));
        const int body_px  = std::max(10, static_cast<int>(std::lround(13.5f * pscale)));
        int y = pad_y;
        wchar_t line[192]{};

        if (cfg.show_summary) {
            swprintf_s(line, PickLang(lang, L"企鹅喂鱼 · 缺货待喂: %d / 39",
                                      L"ペンギン給餌 · 未所持未給餌: %d / 39", L"Penguin Fish · Need Catch: %d / 39"),
                       prog.missing_unfed_count);
            const uint8_t hr = (prog.missing_unfed_count == 0) ? 130 : 120;
            const uint8_t hg = (prog.missing_unfed_count == 0) ? 245 : 230;
            const uint8_t hb = (prog.missing_unfed_count == 0) ? 170 : 255;
            g_ui->surface_draw_outlined_text(g_panel_surf, pad_x, y, title_px, line, hr, hg, hb, 255, 0);
            y += line_h;

            swprintf_s(line, PickLang(lang, L"已喂企鹅: %d   背包待喂: %d",
                                      L"給餌済: %d   所持未給餌: %d", L"Fed: %d   In Bag (Unfed): %d"),
                       prog.fed_count, prog.in_bag_unfed_count);
            g_ui->surface_draw_outlined_text(g_panel_surf, pad_x, y, body_px, line, 232, 238, 245, 245, 0);
            y += line_h;

            if (show_tuna_note) {
                const std::wstring wtuna = FishNameW(fish_tracker::kOnyxTunaIndex);
                swprintf_s(line, PickLang(lang, L"海域专属: %ls (未喂缺货)",
                                          L"海域限定: %ls (未所持)", L"Sea Only: %ls (missing)"), wtuna.c_str());
                g_ui->surface_draw_outlined_text(g_panel_surf, pad_x, y, body_px, line, 255, 212, 108, 255, 0);
                y += line_h;
            }
        }

        if (show_hover) {
            if (cfg.show_summary) {
                y += sep_h / 2;
                g_ui->surface_fill_rect(g_panel_surf, pad_x, y - 2, tex_w - pad_x * 2, 1, 92, 210, 242, 120);
                y += sep_h / 2;
            }

            const std::wstring wisl = IslandNameW(hovered_island_id);
            swprintf_s(line, PickLang(lang, L"[%ls] 缺货待喂: %d",
                                      L"[%ls] 未所持未給餌: %d", L"[%ls] Missing: %d"),
                       wisl.c_str(), missing_on_hover);
            g_ui->surface_draw_outlined_text(g_panel_surf, pad_x, y, title_px, line, 255, 232, 140, 255, 0);
            y += line_h;

            if (missing_on_hover == 0) {
                g_ui->surface_draw_outlined_text(
                    g_panel_surf, pad_x, y, body_px,
                    PickLang(lang, L"  该岛可钓鱼种均已喂完或背包已有",
                             L"  この島の対象魚はすべて完了/所持済",
                             L"  All catchable fish here fed or in bag"),
                    150, 240, 175, 245, 0);
            } else {
                int shown = 0;
                for (size_t i = 0; i < fish_tracker::kPenguinFishCount && shown < 10; ++i) {
                    if ((hovered_missing_mask & (1ULL << i)) == 0ULL) continue;
                    swprintf_s(line, L" · %ls", FishNameW(i).c_str());
                    g_ui->surface_draw_outlined_text(g_panel_surf, pad_x, y, body_px, line, 242, 248, 255, 250, 0);
                    y += line_h;
                    ++shown;
                }
                if (has_overflow) {
                    swprintf_s(line, PickLang(lang, L" · 以及其余 %d 种...", L" · 他 %d 種...", L" · +%d more..."),
                               missing_on_hover - shown);
                    g_ui->surface_draw_outlined_text(g_panel_surf, pad_x, y, body_px, line, 185, 215, 235, 240, 0);
                }
            }
        }

        g_panel_cache = key;
    }

    const float dst_x = static_cast<float>(ctx->safe_left) + static_cast<float>(cfg.panel_x) * res_scale;
    const float dst_y = static_cast<float>(ctx->safe_top)  + static_cast<float>(cfg.panel_y) * res_scale;
    g_ui->surface_present(ctx, g_panel_surf, dst_x, dst_y,
                          dst_x + static_cast<float>(tex_w), dst_y + static_cast<float>(tex_h),
                          dirty ? 1 : 0);
}

void OnRenderHudLayer(const YsXUiRenderContext* ctx, void*) {
    if (!g_enabled.load(std::memory_order_relaxed) || !ctx || !g_ui || !g_save ||
        ctx->screen_width <= 0 || ctx->screen_height <= 0) {
        return;
    }

    YsXUiSeaChartState snap{};
    snap.struct_size = sizeof(snap);
    if (!g_ui->get_sea_chart_state(&snap) || !snap.open) {
        return; // Zero overhead outside Sea Chart
    }

    MaybeHotReloadConfig(GetTickCount64());
    const TrackerConfig cfg = GetConfigSnapshot();

    const auto is_flag = [&](uint32_t fid) -> bool { return g_save->read_vanilla_flag(fid) != 0; };
    const auto item_cnt = [&](uint32_t iid) -> uint32_t { return g_save->read_vanilla_item_count(iid); };
    const fish_tracker::FishProgress prog = fish_tracker::ComputeFishProgress(is_flag, item_cnt);

    const float res_scale = std::max(0.5f, std::min(static_cast<float>(ctx->screen_width) / 1920.0f,
                                                    static_cast<float>(ctx->screen_height) / 1080.0f));
    const float badge_w = 50.0f * res_scale * cfg.badge_scale;
    const float badge_h = 25.0f * res_scale * cfg.badge_scale;
    const float ox = static_cast<float>(cfg.badge_offset_x) * res_scale;
    const float oy = static_cast<float>(cfg.badge_offset_y) * res_scale;

    BadgeBatchRenderer::DrawItem draw_items[kMaxVisibleIslands]{};
    size_t draw_count = 0;

    for (size_t i = 0; i < snap.island_count && draw_count < kMaxVisibleIslands; ++i) {
        const auto& pt = snap.islands[i];
        const uint64_t isl_fish = fish_tracker::GetIslandFishMask(pt.island_id, cfg.use_story_filter != 0, is_flag);
        if (isl_fish == 0ULL) continue;

        const uint64_t missing_here = isl_fish & prog.missing_unfed_mask;
        const int missing_cnt = fish_tracker::PopCount64(missing_here);
        if (missing_cnt == 0 && !cfg.show_zero_islands) continue;

        float sx = 0.0f, sy = 0.0f;
        if (!fish_tracker::ProjectWorldToScreen(snap.view, snap.proj, pt.wx, pt.wy, pt.wz,
                                                ctx->screen_width, ctx->screen_height, sx, sy)) {
            continue;
        }
        // Clip out islands off-screen when zoomed in
        if (sx < -32.0f || sx > static_cast<float>(ctx->screen_width) + 32.0f ||
            sy < -32.0f || sy > static_cast<float>(ctx->screen_height) + 32.0f) {
            continue;
        }

        const float bx0 = std::clamp(sx + ox - badge_w * 0.5f, 4.0f, static_cast<float>(ctx->screen_width) - badge_w - 4.0f);
        const float by0 = std::clamp(sy + oy - badge_h * 0.5f, 4.0f, static_cast<float>(ctx->screen_height) - badge_h - 4.0f);
        draw_items[draw_count++] = {bx0, by0, bx0 + badge_w, by0 + badge_h, missing_cnt};
    }

    if (draw_count > 0 && ctx->d3d11_device && ctx->d3d11_context && ctx->swapchain) {
        g_badges.DrawBatch(static_cast<ID3D11Device*>(ctx->d3d11_device),
                           static_cast<ID3D11DeviceContext*>(ctx->d3d11_context),
                           static_cast<IDXGISwapChain*>(ctx->swapchain),
                           ctx->screen_width, ctx->screen_height,
                           draw_items, draw_count);
    }

    uint64_t hover_isl_fish = 0ULL;
    if (snap.hovered_island_id != 0u) {
        hover_isl_fish = fish_tracker::GetIslandFishMask(snap.hovered_island_id, cfg.use_story_filter != 0, is_flag);
    }
    DrawCornerPanel(ctx, cfg, snap, prog,
                    hover_isl_fish & prog.missing_unfed_mask, hover_isl_fish != 0ULL, res_scale);
}

} // namespace

extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api) {
    if (!api) return 0;
    g_api = api;
    g_mod_dir = api->mod_dir ? api->mod_dir : "";
    g_enabled.store(api->initial_enabled != 0, std::memory_order_release);

    g_ui = ysx_util::GetService<YsXUiServiceV1>(api, YSX_UI_SERVICE_NAME, 1u);
    const size_t min_ui_sz = offsetof(YsXUiServiceV1, get_game_text_name) + sizeof(g_ui->get_game_text_name);
    if (!g_ui || g_ui->struct_size < min_ui_sz ||
        !g_ui->register_hud_layer || !g_ui->create_surface || !g_ui->surface_present ||
        !g_ui->get_sea_chart_state || !g_ui->get_game_text_name) {
        LogWarn("NO_CORE_UI", "Required service 'ysx.ui' v1 (updated ui_core) is not loaded.");
        ysx_util::ReportStatus(api, YSX_MOD_STATUS_FAILED, "缺少新版 ui_core");
        return 0;
    }

    g_save = ysx_util::GetService<YsXSaveServiceV1>(api, "ysx.save", 1u);
    const size_t min_save_sz = offsetof(YsXSaveServiceV1, read_vanilla_item_count) + sizeof(g_save->read_vanilla_item_count);
    if (!g_save || g_save->size < min_save_sz ||
        !g_save->read_vanilla_flag || !g_save->read_vanilla_item_count) {
        LogWarn("NO_SAVE_CORE", "Required service 'ysx.save' v1 (updated save_core) is not loaded.");
        ysx_util::ReportStatus(api, YSX_MOD_STATUS_FAILED, "缺少新版 save_core");
        return 0;
    }

    LoadConfig();

    YsXUiHudLayerDesc layer{};
    layer.struct_size = sizeof(layer);
    layer.mod_id      = api->mod_id;
    layer.z_order     = 120;
    layer.on_render   = &OnRenderHudLayer;
    layer.user_data   = nullptr;
    g_hud_layer_id = g_ui->register_hud_layer(&layer);
    if (!g_hud_layer_id) {
        LogWarn("LAYER_FAIL", "Failed to register Sea Chart fish tracker HUD layer.");
        return 0;
    }

    ysx_util::ReportStatus(api, YSX_MOD_STATUS_OK,
                           g_enabled.load(std::memory_order_acquire) ? "海图喂鱼提示已就绪" : "已关闭");
    LogInfo("READY", "Sea Chart Penguin Fish Tracker ready (39 feedable species, 41 islands).");
    return 1;
}

extern "C" __declspec(dllexport) void YsXMod_OnToggle(int enabled) {
    g_enabled.store(enabled != 0, std::memory_order_release);
    if (enabled) {
        LoadConfig();
        g_panel_cache.valid = false;
    }
    ysx_util::ReportStatus(g_api, YSX_MOD_STATUS_OK, enabled ? "海图喂鱼提示已就绪" : "已关闭");
    LogInfo("TOGGLE", enabled ? "Fish tracker enabled." : "Fish tracker disabled.");
}

extern "C" __declspec(dllexport) void YsXMod_Shutdown(void) {
    if (g_ui) {
        if (g_hud_layer_id && g_ui->unregister_hud_layer) {
            g_ui->unregister_hud_layer(g_hud_layer_id);
            g_hud_layer_id = 0;
        }
        if (g_panel_surf && g_ui->destroy_surface) {
            g_ui->destroy_surface(g_panel_surf);
            g_panel_surf = nullptr;
        }
    }
    g_badges.Release();
    LogInfo("SHUTDOWN", "Sea Chart Penguin Fish Tracker shut down cleanly.");
}
