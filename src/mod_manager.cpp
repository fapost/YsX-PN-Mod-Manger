#include "chs_mod_core.h"
#include "chs_mod_plugin.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <d3d11.h>
#include <dxgi.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace chs_mod {

namespace {

struct ModEntry {
    std::string id;           // folder name under chs_mod/mods
    std::wstring display_name;
    std::wstring desc;
    bool enabled = true;
};

std::mutex g_mods_mtx;
std::vector<ModEntry> g_mods;
std::string g_exe_dir;
std::atomic<bool> g_mods_inited{false};
std::atomic<bool> g_panel_open{false};
std::atomic<bool> g_overlay_dirty{true};
std::atomic<bool> g_needs_restart_note{false};

// ---------- Plugin Host (winmm.dll only manages loading & lifecycle) ----------
struct LoadedPlugin {
    HMODULE module = nullptr;
    YsXMod_Init_Fn init_fn = nullptr;
    YsXMod_OnToggle_Fn on_toggle_fn = nullptr;
    YsXMod_Shutdown_Fn shutdown_fn = nullptr;
    YsXModHostAPI api{};
    std::string id;
    std::string mod_dir;
    std::string exe_dir;
    bool initialized = false;
};

std::unordered_map<std::string, std::unique_ptr<LoadedPlugin>> g_plugins;
std::mutex g_present_cb_mtx;
std::vector<std::pair<std::string, YsXMod_Present_Fn>> g_present_cbs;
std::atomic<int> g_present_cb_count{0};

std::string ToLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

void* AllocNearExec(uintptr_t anchor, size_t size) {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity;
    const size_t aligned = (size + si.dwPageSize - 1) & ~(static_cast<size_t>(si.dwPageSize) - 1);
    const uintptr_t min_addr = (anchor > 0x70000000ULL) ? (anchor - 0x70000000ULL) : gran;
    const uintptr_t max_addr = anchor + 0x70000000ULL;

    for (uintptr_t addr = (anchor & ~(gran - 1)); addr < max_addr; addr += gran) {
        void* p = VirtualAlloc(reinterpret_cast<void*>(addr), aligned,
                               MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (p) return p;
    }
    for (uintptr_t addr = (anchor & ~(gran - 1)); addr > min_addr; addr -= gran) {
        void* p = VirtualAlloc(reinterpret_cast<void*>(addr), aligned,
                               MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (p) return p;
    }
    return nullptr;
}

uintptr_t Host_ScanText(const char* pattern_name, const char* ida_pattern, size_t* out_match_count) {
    AobResult res = ScanTextSection(pattern_name ? pattern_name : "", ida_pattern ? ida_pattern : "");
    if (out_match_count) *out_match_count = res.match_count;
    return res.address;
}

void* Host_AllocNearExec(uintptr_t anchor, size_t size) {
    return AllocNearExec(anchor, size);
}

void Host_LogInfo(const char* module, const char* code, const char* msg) {
    LogInfo(module ? module : "PLUGIN", code ? code : "INFO", msg ? msg : "");
}

void Host_LogWarn(const char* module, const char* code, const char* msg) {
    LogWarn(module ? module : "PLUGIN", code ? code : "WARN", msg ? msg : "");
}

void Host_LogError(const char* module, const char* code, const char* msg, int popup) {
    LogError(module ? module : "PLUGIN", code ? code : "ERR", msg ? msg : "", popup != 0);
}

void Host_RegisterPresentCallback(const char* mod_id, YsXMod_Present_Fn cb) {
    if (!mod_id || !mod_id[0]) return;
    const std::string key = ToLowerAscii(mod_id);
    std::lock_guard<std::mutex> lock(g_present_cb_mtx);
    for (auto it = g_present_cbs.begin(); it != g_present_cbs.end(); ) {
        if (it->first == key) it = g_present_cbs.erase(it);
        else ++it;
    }
    if (cb) {
        g_present_cbs.emplace_back(key, cb);
    }
    g_present_cb_count.store(static_cast<int>(g_present_cbs.size()), std::memory_order_release);
}

void LoadPluginIfPresentLocked(const ModEntry& m, const std::string& exe_dir) {
    const std::string key = ToLowerAscii(m.id);
    if (g_plugins.find(key) != g_plugins.end()) return;

    const std::string mod_dir = exe_dir + "YsX PN Mod\\mods\\" + m.id + "\\";
    const std::string dll_path = mod_dir + "plugin.dll";
    DWORD attr = GetFileAttributesA(dll_path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) return;

    HMODULE hm = LoadLibraryA(dll_path.c_str());
    if (!hm) {
        char buf[192]{};
        std::snprintf(buf, sizeof(buf), "LoadLibrary failed for %s\\plugin.dll (err=%lu)", m.id.c_str(), GetLastError());
        LogWarn("PLUGIN", "LOAD_FAIL", buf);
        return;
    }

    auto p = std::make_unique<LoadedPlugin>();
    p->module = hm;
    p->id = m.id;
    p->mod_dir = mod_dir;
    p->exe_dir = exe_dir;
    p->init_fn = reinterpret_cast<YsXMod_Init_Fn>(GetProcAddress(hm, "YsXMod_Init"));
    p->on_toggle_fn = reinterpret_cast<YsXMod_OnToggle_Fn>(GetProcAddress(hm, "YsXMod_OnToggle"));
    p->shutdown_fn = reinterpret_cast<YsXMod_Shutdown_Fn>(GetProcAddress(hm, "YsXMod_Shutdown"));

    p->api.struct_size = sizeof(YsXModHostAPI);
    p->api.api_version = YSX_MOD_PLUGIN_API_VERSION;
    p->api.mod_id = p->id.c_str();
    p->api.mod_dir = p->mod_dir.c_str();
    p->api.exe_dir = p->exe_dir.c_str();
    p->api.initial_enabled = m.enabled ? 1 : 0;
    p->api.scan_text = &Host_ScanText;
    p->api.alloc_near_exec = &Host_AllocNearExec;
    p->api.log_info = &Host_LogInfo;
    p->api.log_warn = &Host_LogWarn;
    p->api.log_error = &Host_LogError;
    p->api.register_present_callback = &Host_RegisterPresentCallback;

    if (p->init_fn) {
        p->initialized = (p->init_fn(&p->api) != 0);
        LogInfo("PLUGIN", p->initialized ? "INIT_OK" : "INIT_FAIL",
                m.id + "\\plugin.dll " + (p->initialized ? "initialized" : "init returned 0"));
    } else {
        LogWarn("PLUGIN", "NO_INIT", m.id + "\\plugin.dll missing YsXMod_Init export");
    }
    g_plugins.emplace(key, std::move(p));
}

bool NotifyPluginToggleLocked(const std::string& mod_id, bool enabled) {
    auto it = g_plugins.find(ToLowerAscii(mod_id));
    if (it == g_plugins.end() || !it->second || !it->second->on_toggle_fn) return false;
    it->second->on_toggle_fn(enabled ? 1 : 0);
    return true;
}

// Overlay geometry in client pixels
RECT g_btn_rect{0, 0, 0, 0};
RECT g_header_rect{0, 0, 0, 0};
RECT g_panel_rect{0, 0, 0, 0};
RECT g_open_dir_rect{0, 0, 0, 0};
RECT g_to_title_rect{0, 0, 0, 0};
RECT g_confirm_yes_rect{0, 0, 0, 0};
RECT g_confirm_no_rect{0, 0, 0, 0};
std::vector<RECT> g_row_rects;
int g_hover_row = -1;
bool g_hover_btn = false;
bool g_hover_open_dir = false;
bool g_hover_to_title = false;
bool g_hover_confirm_yes = false;
bool g_hover_confirm_no = false;
bool g_confirm_to_title = false;
bool g_pos_inited = false;
int g_panel_x = 0;
int g_panel_y = 0;
bool g_dragging = false;
int g_drag_off_x = 0;
int g_drag_off_y = 0;

// Dynamic Return-to-Title resolver (verified from pause menu "ToTitle" sequence)
using RetTitlePrep_Fn   = void (*)();
using RetTitleQueue_Fn  = void (*)(void*, uint64_t, uint64_t, const char*);
using RetTitleFlush_Fn  = void (*)(void*, float);

RetTitlePrep_Fn  g_fn_ret_prep  = nullptr;
RetTitleQueue_Fn g_fn_ret_queue = nullptr;
RetTitleFlush_Fn g_fn_ret_flush = nullptr;
void**           g_app_ptr_slot = nullptr;
const char*      g_str_to_title = nullptr;
std::atomic<bool> g_ret_title_ready{false};
std::atomic<bool> g_pending_return_to_title{false};

uintptr_t ResolveRipTarget(uintptr_t ins_addr, int disp_off, int ins_len) {
    int32_t disp = 0;
    std::memcpy(&disp, reinterpret_cast<const void*>(ins_addr + disp_off), 4);
    return static_cast<uintptr_t>(static_cast<int64_t>(ins_addr + ins_len) + disp);
}

void ResolveReturnToTitle() {
    const char* kPat =
        "E8 ? ? ? ? 4C 8D 0D ? ? ? ? 48 8B 0D ? ? ? ? 48 81 C1 B8 E3 01 00 E8 ? ? ? ? 48 8B 0D ? ? ? ? 0F 57 C9 48 81 C1 B8 E3 01 00 E8 ? ? ? ?";
    AobResult res = ScanTextSection("ReturnToTitle_UI", kPat);
    if (!res.address || res.match_count != 1) {
        LogWarn("MODMGR", "RET_TITLE_AOB", "Return-to-title pattern not unique or not found.");
        return;
    }
    const uintptr_t base = res.address;
    g_fn_ret_prep  = reinterpret_cast<RetTitlePrep_Fn>(ResolveRipTarget(base, 1, 5));
    g_str_to_title = reinterpret_cast<const char*>(ResolveRipTarget(base + 5, 3, 7));
    g_app_ptr_slot = reinterpret_cast<void**>(ResolveRipTarget(base + 12, 3, 7));
    g_fn_ret_queue = reinterpret_cast<RetTitleQueue_Fn>(ResolveRipTarget(base + 26, 1, 5));
    g_fn_ret_flush = reinterpret_cast<RetTitleFlush_Fn>(ResolveRipTarget(base + 48, 1, 5));

    if (!g_fn_ret_prep || !g_str_to_title || !g_app_ptr_slot || !g_fn_ret_queue || !g_fn_ret_flush) {
        LogWarn("MODMGR", "RET_TITLE_PTR", "One or more Return-to-title pointers resolved null.");
        return;
    }
    g_ret_title_ready.store(true);
    char msg[192]{};
    std::snprintf(msg, sizeof(msg),
                  "Resolved ReturnToTitle: prep=%p queue=%p flush=%p app_slot=%p cmd='%s'",
                  reinterpret_cast<void*>(g_fn_ret_prep),
                  reinterpret_cast<void*>(g_fn_ret_queue),
                  reinterpret_cast<void*>(g_fn_ret_flush),
                  reinterpret_cast<void*>(g_app_ptr_slot),
                  g_str_to_title);
    LogInfo("MODMGR", "RET_TITLE_OK", msg);
}

void ExecuteReturnToTitle() {
    if (!g_ret_title_ready.load() || !g_app_ptr_slot) return;
    uint8_t* app = static_cast<uint8_t*>(*g_app_ptr_slot);
    if (!app) {
        LogWarn("MODMGR", "RET_TITLE_NOAPP", "g_App is null; cannot return to title.");
        return;
    }
    void* mgr = app + 0x1E3B8;
    LogInfo("MODMGR", "RET_TITLE_EXEC", "Executing verified ToTitle sequence.");
    g_fn_ret_prep();
    g_fn_ret_queue(mgr, 0, 0, g_str_to_title);
    g_fn_ret_flush(mgr, 0.0f);
}

std::string Utf8ToStrTrim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string GetExeDir() {
    if (!g_exe_dir.empty()) return g_exe_dir;
    char buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        for (int i = static_cast<int>(n) - 1; i >= 0; --i) {
            if (buf[i] == '\\' || buf[i] == '/') {
                buf[i + 1] = '\0';
                break;
            }
        }
        g_exe_dir = buf;
    }
    return g_exe_dir;
}

std::unordered_map<std::string, bool> LoadModsConfig(const std::string& cfg_path) {
    std::unordered_map<std::string, bool> cfg;
    FILE* f = nullptr;
    if (fopen_s(&f, cfg_path.c_str(), "rb") != 0 || !f) return cfg;
    char line[512]{};
    while (std::fgets(line, sizeof(line), f)) {
        std::string s = Utf8ToStrTrim(line);
        if (s.empty() || s[0] == '#' || s[0] == ';') continue;
        size_t eq = s.find('=');
        if (eq == std::string::npos) continue;
        std::string k = Utf8ToStrTrim(s.substr(0, eq));
        std::string v = Utf8ToStrTrim(s.substr(eq + 1));
        if (!k.empty()) {
            cfg[k] = (v == "1" || v == "true" || v == "on" || v == "yes");
        }
    }
    std::fclose(f);
    return cfg;
}

void SaveModsConfigLocked() {
    const std::string dir = GetExeDir();
    const std::string cfg_path = dir + "YsX PN Mod\\mods.cfg";
    FILE* f = nullptr;
    if (fopen_s(&f, cfg_path.c_str(), "wb") != 0 || !f) {
        LogWarn("MODMGR", "CFG_SAVE_FAIL", "Failed to write " + cfg_path);
        return;
    }
    const char* hdr = "# Ys X Proud Nordics MOD Manager config (1=enabled, 0=disabled)\r\n";
    std::fwrite(hdr, 1, std::strlen(hdr), f);
    for (const auto& m : g_mods) {
        std::string line = m.id + "=" + (m.enabled ? "1" : "0") + "\r\n";
        std::fwrite(line.data(), 1, line.size(), f);
    }
    std::fclose(f);
}

void ReadModIni(const std::string& ini_path, ModEntry& e) {
    FILE* f = nullptr;
    if (fopen_s(&f, ini_path.c_str(), "rb") != 0 || !f) return;
    char line[1024]{};
    while (std::fgets(line, sizeof(line), f)) {
        std::string s = Utf8ToStrTrim(line);
        // Strip UTF-8 BOM if present
        if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF &&
            static_cast<unsigned char>(s[1]) == 0xBB && static_cast<unsigned char>(s[2]) == 0xBF) {
            s = s.substr(3);
        }
        if (s.empty() || s[0] == '#' || s[0] == ';') continue;
        size_t eq = s.find('=');
        if (eq == std::string::npos) continue;
        std::string k = Utf8ToStrTrim(s.substr(0, eq));
        std::string v = Utf8ToStrTrim(s.substr(eq + 1));
        if (_stricmp(k.c_str(), "name") == 0 && !v.empty()) {
            e.display_name = Utf8ToWide(v);
        } else if (_stricmp(k.c_str(), "desc") == 0 && !v.empty()) {
            e.desc = Utf8ToWide(v);
        }
    }
    std::fclose(f);
}

void ScanModsLocked() {
    g_mods.clear();
    const std::string dir = GetExeDir();
    const std::string mods_root = dir + "YsX PN Mod\\mods";
    CreateDirectoryA(mods_root.c_str(), nullptr);

    auto cfg = LoadModsConfig(dir + "YsX PN Mod\\mods.cfg");

    WIN32_FIND_DATAA fd{};
    HANDLE h = FindFirstFileA((mods_root + "\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
            if (std::strcmp(fd.cFileName, ".") == 0 || std::strcmp(fd.cFileName, "..") == 0) continue;
            ModEntry e;
            e.id = fd.cFileName;
            e.display_name = Utf8ToWide(e.id);
            e.desc = L"自定义覆写 Mod";
            auto it = cfg.find(e.id);
            if (it != cfg.end()) e.enabled = it->second;
            ReadModIni(mods_root + "\\" + e.id + "\\mod.ini", e);
            g_mods.push_back(std::move(e));
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }

    std::sort(g_mods.begin(), g_mods.end(), [](const ModEntry& a, const ModEntry& b) {
        return _stricmp(a.id.c_str(), b.id.c_str()) < 0;
    });
    for (const auto& m : g_mods) {
        LoadPluginIfPresentLocked(m, dir);
    }
    g_overlay_dirty.store(true);
}

// ---------- DX11 + GDI Overlay ----------

using Present_Fn = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT);
Present_Fn g_orig_Present = nullptr;
void** g_present_slot = nullptr;

HWND g_hwnd = nullptr;
WNDPROC g_orig_WndProc = nullptr;
ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
ID3D11Texture2D* g_tex = nullptr;
ID3D11ShaderResourceView* g_srv = nullptr;
ID3D11VertexShader* g_vs = nullptr;
ID3D11PixelShader* g_ps = nullptr;
ID3D11SamplerState* g_samp = nullptr;
ID3D11BlendState* g_blend = nullptr;
ID3D11RasterizerState* g_rast = nullptr;
ID3D11DepthStencilState* g_ds = nullptr;
ID3D11Buffer* g_vb = nullptr;
ID3D11InputLayout* g_il = nullptr;

int g_tex_w = 0;
int g_tex_h = 0;
HDC g_mem_dc = nullptr;
HBITMAP g_mem_bmp = nullptr;
void* g_bmp_bits = nullptr;
HFONT g_font_title = nullptr;
HFONT g_font_body = nullptr;
HFONT g_font_small = nullptr;

struct OverlayVert {
    float x, y, u, v;
};

const char* kOverlayHLSL = R"(
struct VSIn { float2 pos : POSITION; float2 uv : TEXCOORD0; };
struct PSIn { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
PSIn VSMain(VSIn i) {
    PSIn o;
    o.pos = float4(i.pos, 0.0, 1.0);
    o.uv = i.uv;
    return o;
}
Texture2D tex0 : register(t0);
SamplerState samp0 : register(s0);
float4 PSMain(PSIn i) : SV_TARGET {
    return tex0.Sample(samp0, i.uv);
}
)";

bool EnsureD3DResources(IDXGISwapChain* sc) {
    if (!g_dev) {
        if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_dev))) || !g_dev) {
            return false;
        }
        g_dev->GetImmediateContext(&g_ctx);
        DXGI_SWAP_CHAIN_DESC sd{};
        sc->GetDesc(&sd);
        g_hwnd = sd.OutputWindow;
    }

    if (!g_vs) {
        ID3DBlob* vsb = nullptr;
        ID3DBlob* psb = nullptr;
        if (FAILED(D3DCompile(kOverlayHLSL, std::strlen(kOverlayHLSL), nullptr, nullptr, nullptr,
                              "VSMain", "vs_4_0", 0, 0, &vsb, nullptr))) return false;
        if (FAILED(D3DCompile(kOverlayHLSL, std::strlen(kOverlayHLSL), nullptr, nullptr, nullptr,
                              "PSMain", "ps_4_0", 0, 0, &psb, nullptr))) {
            vsb->Release();
            return false;
        }
        g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &g_vs);
        g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &g_ps);
        D3D11_INPUT_ELEMENT_DESC desc[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        g_dev->CreateInputLayout(desc, 2, vsb->GetBufferPointer(), vsb->GetBufferSize(), &g_il);
        vsb->Release();
        psb->Release();

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        g_dev->CreateSamplerState(&sd, &g_samp);

        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        g_dev->CreateBlendState(&bd, &g_blend);

        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        g_dev->CreateRasterizerState(&rd, &g_rast);

        D3D11_DEPTH_STENCIL_DESC dsd{};
        dsd.DepthEnable = FALSE;
        g_dev->CreateDepthStencilState(&dsd, &g_ds);

        D3D11_BUFFER_DESC vbd{};
        vbd.ByteWidth = sizeof(OverlayVert) * 6;
        vbd.Usage = D3D11_USAGE_DYNAMIC;
        vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        vbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        g_dev->CreateBuffer(&vbd, nullptr, &g_vb);

        g_font_title = CreateFontW(-19, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
        g_font_body = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
        g_font_small = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    }
    return true;
}

void EnsureCanvas(int w, int h) {
    if (w == g_tex_w && h == g_tex_h && g_tex && g_mem_dc) return;
    if (g_srv) { g_srv->Release(); g_srv = nullptr; }
    if (g_tex) { g_tex->Release(); g_tex = nullptr; }
    if (g_mem_bmp) { DeleteObject(g_mem_bmp); g_mem_bmp = nullptr; }
    if (g_mem_dc) { DeleteDC(g_mem_dc); g_mem_dc = nullptr; }

    g_tex_w = w;
    g_tex_h = h;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    g_mem_dc = CreateCompatibleDC(nullptr);
    g_mem_bmp = CreateDIBSection(g_mem_dc, &bi, DIB_RGB_COLORS, &g_bmp_bits, nullptr, 0);
    SelectObject(g_mem_dc, g_mem_bmp);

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
    g_dev->CreateTexture2D(&td, nullptr, &g_tex);
    g_dev->CreateShaderResourceView(g_tex, nullptr, &g_srv);
    g_overlay_dirty.store(true);
}

void FillRectAlpha(int x, int y, int w, int h, uint32_t bgra) {
    if (!g_bmp_bits) return;
    auto* px = static_cast<uint32_t*>(g_bmp_bits);
    int x0 = (std::max)(0, x), y0 = (std::max)(0, y);
    int x1 = (std::min)(g_tex_w, x + w), y1 = (std::min)(g_tex_h, y + h);
    for (int py = y0; py < y1; ++py) {
        uint32_t* row = px + py * g_tex_w;
        for (int pxx = x0; pxx < x1; ++pxx) row[pxx] = bgra;
    }
}

void DrawBorderAlpha(int x, int y, int w, int h, uint32_t bgra, int t = 1) {
    FillRectAlpha(x, y, w, t, bgra);
    FillRectAlpha(x, y + h - t, w, t, bgra);
    FillRectAlpha(x, y, t, h, bgra);
    FillRectAlpha(x + w - t, y, t, h, bgra);
}

void ForceRegionOpaqueText(int x, int y, int w, int h, uint32_t min_alpha = 0xE8) {
    if (!g_bmp_bits) return;
    auto* px = static_cast<uint32_t*>(g_bmp_bits);
    int x0 = (std::max)(0, x), y0 = (std::max)(0, y);
    int x1 = (std::min)(g_tex_w, x + w), y1 = (std::min)(g_tex_h, y + h);
    for (int py = y0; py < y1; ++py) {
        uint32_t* row = px + py * g_tex_w;
        for (int pxx = x0; pxx < x1; ++pxx) {
            uint32_t c = row[pxx];
            uint32_t a = (c >> 24) & 0xFF;
            if (a < min_alpha) row[pxx] = (c & 0x00FFFFFF) | (min_alpha << 24);
        }
    }
}

void FixGdiTextAlpha(int x, int y, int w, int h) {
    // GDI DrawText writes RGB and leaves alpha=0; convert any changed pixel back to full alpha!
    if (!g_bmp_bits) return;
    auto* px = static_cast<uint32_t*>(g_bmp_bits);
    int x0 = (std::max)(0, x), y0 = (std::max)(0, y);
    int x1 = (std::min)(g_tex_w, x + w), y1 = (std::min)(g_tex_h, y + h);
    for (int py = y0; py < y1; ++py) {
        uint32_t* row = px + py * g_tex_w;
        for (int pxx = x0; pxx < x1; ++pxx) {
            uint32_t c = row[pxx];
            if ((c >> 24) == 0 && (c & 0x00FFFFFF) != 0) {
                row[pxx] = c | 0xFF000000;
            }
        }
    }
}

void DrawTextBox(const wchar_t* text, RECT rc, HFONT font, COLORREF color, UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE) {
    SetBkMode(g_mem_dc, TRANSPARENT);
    SetTextColor(g_mem_dc, color);
    SelectObject(g_mem_dc, font);
    DrawTextW(g_mem_dc, text, -1, &rc, flags);
    FixGdiTextAlpha(rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top);
}

void PaintOverlay(int client_w, int client_h) {
    const int margin = 16;
    const int btn_w = 136;
    const int btn_h = 34;
    const int panel_w = 430;
    const int row_h = 54;

    std::vector<ModEntry> mods_copy;
    {
        std::lock_guard<std::mutex> lk(g_mods_mtx);
        mods_copy = g_mods;
    }

    const bool open = g_panel_open.load();
    const int desc_x = 52;
    const int desc_r = panel_w - 86;
    const int desc_pad_top = 29;
    const int desc_pad_bot = 10;

    if (!g_mem_dc) {
        EnsureCanvas(panel_w, 64);
    }

    std::vector<int> row_heights;
    int total_rows_h = 0;
    if (mods_copy.empty()) {
        total_rows_h = row_h;
    } else {
        SelectObject(g_mem_dc, g_font_small);
        row_heights.reserve(mods_copy.size());
        for (const auto& m : mods_copy) {
            int dh = 18;
            if (!m.desc.empty()) {
                RECT calc_rc{0, 0, desc_r - desc_x, 0};
                DrawTextW(g_mem_dc, m.desc.c_str(), -1, &calc_rc,
                          DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
                dh = (std::max)(18, static_cast<int>(calc_rc.bottom - calc_rc.top));
            }
            const int rh = (std::max)(58, desc_pad_top + dh + desc_pad_bot);
            row_heights.push_back(rh);
            total_rows_h += rh;
        }
    }

    const int panel_h = 52 + total_rows_h + 72;
    const int canvas_w = panel_w;
    const int canvas_h = panel_h;

    EnsureCanvas(canvas_w, canvas_h);
    std::memset(g_bmp_bits, 0, static_cast<size_t>(canvas_w) * canvas_h * 4);

    if (!g_pos_inited) {
        g_panel_x = (client_w - canvas_w) / 2;
        g_panel_y = (client_h - canvas_h) / 2;
        g_pos_inited = true;
    }
    const int max_x = (std::max)(0, client_w - canvas_w);
    const int max_y = (std::max)(0, client_h - canvas_h);
    g_panel_x = (std::max)(0, (std::min)(g_panel_x, max_x));
    g_panel_y = (std::max)(0, (std::min)(g_panel_y, max_y));

    const int anchor_x = g_panel_x;
    const int anchor_y = g_panel_y;

    g_row_rects.clear();
    g_open_dir_rect = {0, 0, 0, 0};
    g_btn_rect = {0, 0, 0, 0};
    g_header_rect = {0, 0, 0, 0};
    g_panel_rect = {anchor_x, anchor_y, anchor_x + panel_w, anchor_y + panel_h};

    if (open) {
        const int py = 0;

        // Main panel body
        FillRectAlpha(0, py, panel_w, panel_h, 0xEC0D1420);
        DrawBorderAlpha(0, py, panel_w, panel_h, 0xFF5D7FA8, 1);
        // Draggable header strip
        FillRectAlpha(1, py + 1, panel_w - 2, 46, 0xFF172235);
        FillRectAlpha(1, py + 46, panel_w - 2, 1, 0xFF3E597A);
        g_header_rect = {anchor_x + 1, anchor_y + 1, anchor_x + panel_w - 1, anchor_y + 46};

        DrawTextBox(L"MOD 管理器", {16, py + 2, 220, py + 46}, g_font_title, RGB(255, 220, 125));
        wchar_t cnt_buf[64]{};
        int en_cnt = 0;
        for (const auto& m : mods_copy) if (m.enabled) ++en_cnt;
        swprintf_s(cnt_buf, L"%d / %d 已启用", en_cnt, static_cast<int>(mods_copy.size()));
        DrawTextBox(cnt_buf, {panel_w - 210, py + 2, panel_w - 96, py + 46}, g_font_small,
                    RGB(170, 200, 235), DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

        // Close button inside header strip
        const int cb_x = panel_w - 88, cb_y = py + 10, cb_w = 76, cb_h = 26;
        FillRectAlpha(cb_x, cb_y, cb_w, cb_h, g_hover_btn ? 0xFF3A4E6E : 0xFF22324A);
        DrawBorderAlpha(cb_x, cb_y, cb_w, cb_h, g_hover_btn ? 0xFFFFD86B : 0xFF567399, 1);
        DrawTextBox(L"关闭 [F8]", {cb_x, cb_y, cb_x + cb_w, cb_y + cb_h}, g_font_small,
                    g_hover_btn ? RGB(255, 224, 128) : RGB(220, 235, 255),
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        g_btn_rect = {anchor_x + cb_x, anchor_y + cb_y, anchor_x + cb_x + cb_w, anchor_y + cb_y + cb_h};

        int ry = py + 52;
        if (mods_copy.empty()) {
            DrawTextBox(L"暂未发现可选 Mod（放入 YsX PN Mod\\mods\\<名称>\\）",
                        {16, ry, panel_w - 16, ry + row_h}, g_font_small, RGB(175, 190, 210),
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else {
            for (size_t i = 0; i < mods_copy.size(); ++i) {
                const auto& m = mods_copy[i];
                const int rh = row_heights[i];
                const bool hov = (static_cast<int>(i) == g_hover_row);
                FillRectAlpha(8, ry + 3, panel_w - 16, rh - 6, hov ? 0xFF21314C : 0xFF131C2B);
                DrawBorderAlpha(8, ry + 3, panel_w - 16, rh - 6,
                                hov ? 0xFFFFD86B : (m.enabled ? 0xFF3B6E5C : 0xFF2E3C52), 1);

                // Checkbox
                int cbx = 20, cby = ry + (rh - 20) / 2;
                FillRectAlpha(cbx, cby, 20, 20, m.enabled ? 0xFF2B8A6E : 0xFF1B2433);
                DrawBorderAlpha(cbx, cby, 20, 20, m.enabled ? 0xFF7CE8C4 : 0xFF6B7F99, 1);
                if (m.enabled) {
                    DrawTextBox(L"✓", {cbx, cby - 1, cbx + 20, cby + 20}, g_font_body,
                                RGB(255, 255, 255), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                }

                // Name + Wrapped Desc
                DrawTextBox(m.display_name.c_str(), {desc_x, ry + 6, desc_r, ry + 28},
                            g_font_body, m.enabled ? RGB(240, 246, 255) : RGB(155, 170, 190));
                DrawTextBox(m.desc.c_str(), {desc_x, ry + desc_pad_top, desc_r, ry + rh - desc_pad_bot},
                            g_font_small, RGB(145, 165, 192),
                            DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);

                // Status badge
                DrawTextBox(m.enabled ? L"开启" : L"关闭", {panel_w - 80, ry + 4, panel_w - 18, ry + rh - 4},
                            g_font_small, m.enabled ? RGB(118, 232, 185) : RGB(165, 175, 190),
                            DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

                g_row_rects.push_back({anchor_x + 8, anchor_y + ry + 3, anchor_x + panel_w - 8, anchor_y + ry + rh - 3});
                ry += rh;
            }
        }

        // Footer bar
        const int fy = py + panel_h - 66;
        FillRectAlpha(1, fy, panel_w - 2, 1, 0xFF31445E);

        if (g_confirm_to_title) {
            DrawTextBox(L"确定强制返回标题？（未保存进度将丢失）", {16, fy + 6, panel_w - 16, fy + 28},
                        g_font_small, RGB(255, 168, 120));
            const int yes_x = 16, yes_y = fy + 32, yes_w = 136, yes_h = 26;
            FillRectAlpha(yes_x, yes_y, yes_w, yes_h, g_hover_confirm_yes ? 0xFF8C2D2D : 0xFF632020);
            DrawBorderAlpha(yes_x, yes_y, yes_w, yes_h, g_hover_confirm_yes ? 0xFFFFB070 : 0xFFC75B5B, 1);
            DrawTextBox(L"确认返回标题", {yes_x, yes_y, yes_x + yes_w, yes_y + yes_h}, g_font_small,
                        RGB(255, 235, 225), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            g_confirm_yes_rect = {anchor_x + yes_x, anchor_y + yes_y, anchor_x + yes_x + yes_w, anchor_y + yes_y + yes_h};

            const int no_x = yes_x + yes_w + 12, no_y = fy + 32, no_w = 96, no_h = 26;
            FillRectAlpha(no_x, no_y, no_w, no_h, g_hover_confirm_no ? 0xFF2B4163 : 0xFF1A2840);
            DrawBorderAlpha(no_x, no_y, no_w, no_h, g_hover_confirm_no ? 0xFFFFD86B : 0xFF567399, 1);
            DrawTextBox(L"取消", {no_x, no_y, no_x + no_w, no_y + no_h}, g_font_small,
                        RGB(220, 235, 255), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            g_confirm_no_rect = {anchor_x + no_x, anchor_y + no_y, anchor_x + no_x + no_w, anchor_y + no_y + no_h};
        } else {
            const wchar_t* note = g_needs_restart_note.load()
                ? L"已保存设置！部分资源 Mod 需重启游戏生效。"
                : L"按住标题栏拖动 · 点击条目切换 · 按 F8 收起";
            DrawTextBox(note, {16, fy + 6, panel_w - 16, fy + 28}, g_font_small,
                        g_needs_restart_note.load() ? RGB(255, 212, 102) : RGB(155, 175, 200));

            // "打开 mods 目录" button
            int od_x = 16, od_y = fy + 32, od_w = 136, od_h = 26;
            FillRectAlpha(od_x, od_y, od_w, od_h, g_hover_open_dir ? 0xFF2B4163 : 0xFF1A2840);
            DrawBorderAlpha(od_x, od_y, od_w, od_h, g_hover_open_dir ? 0xFFFFD86B : 0xFF567399, 1);
            DrawTextBox(L"打开 mods 目录", {od_x, od_y, od_x + od_w, od_y + od_h}, g_font_small,
                        RGB(220, 235, 255), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            g_open_dir_rect = {anchor_x + od_x, anchor_y + od_y, anchor_x + od_x + od_w, anchor_y + od_y + od_h};

            // "回标题界面" button (two-step confirm)
            const bool title_ready = g_ret_title_ready.load();
            int tt_w = 128, tt_h = 26, tt_x = panel_w - 16 - tt_w, tt_y = fy + 32;
            uint32_t tt_bg = !title_ready ? 0xFF1A1F28 : (g_hover_to_title ? 0xFF5C2828 : 0xFF3A1E24);
            uint32_t tt_bd = !title_ready ? 0xFF3A4454 : (g_hover_to_title ? 0xFFFFB070 : 0xFF9E4B4B);
            FillRectAlpha(tt_x, tt_y, tt_w, tt_h, tt_bg);
            DrawBorderAlpha(tt_x, tt_y, tt_w, tt_h, tt_bd, 1);
            DrawTextBox(title_ready ? L"回标题界面" : L"回标题（未就绪）",
                        {tt_x, tt_y, tt_x + tt_w, tt_y + tt_h}, g_font_small,
                        title_ready ? RGB(255, 210, 200) : RGB(120, 130, 145),
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            g_to_title_rect = title_ready
                ? RECT{anchor_x + tt_x, anchor_y + tt_y, anchor_x + tt_x + tt_w, anchor_y + tt_y + tt_h}
                : RECT{0, 0, 0, 0};
        }

        // Ensure readable alpha across solid panel (preserve GDI text alpha)
        ForceRegionOpaqueText(0, py, panel_w, panel_h, 0xE6);
    }

    D3D11_MAPPED_SUBRESOURCE ms{};
    if (SUCCEEDED(g_ctx->Map(g_tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        const auto* src = static_cast<const uint8_t*>(g_bmp_bits);
        auto* dst = static_cast<uint8_t*>(ms.pData);
        const UINT row_bytes = static_cast<UINT>(canvas_w) * 4;
        for (int y = 0; y < canvas_h; ++y) {
            std::memcpy(dst + y * ms.RowPitch, src + y * row_bytes, row_bytes);
        }
        g_ctx->Unmap(g_tex, 0);
    }
    g_overlay_dirty.store(false);
}

bool PtInRectSimple(const RECT& r, int x, int y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

using GetRawInputBuffer_Fn = UINT(WINAPI*)(PRAWINPUT, PUINT, UINT);
using Qpc_Fn = BOOL(WINAPI*)(LARGE_INTEGER*);

GetRawInputBuffer_Fn g_orig_GetRawInputBuffer = nullptr;
Qpc_Fn g_orig_QPC = nullptr;
std::atomic<int64_t> g_pause_start_real_qpc{0};
std::atomic<int64_t> g_paused_qpc_total{0};
std::atomic<uint32_t> g_qpc_calls_this_frame{0};

UINT WINAPI Hook_GetRawInputBuffer(PRAWINPUT pData, PUINT pcbSize, UINT cbSizeHeader) {
    if (g_panel_open.load(std::memory_order_relaxed)) {
        if (g_orig_GetRawInputBuffer && pData && pcbSize && *pcbSize > 0) {
            // Drain queued raw input so clicks/deltas don't burst when F8 closes.
            g_orig_GetRawInputBuffer(pData, pcbSize, cbSizeHeader);
        }
        if (pcbSize) *pcbSize = 0;
        return 0;
    }
    return g_orig_GetRawInputBuffer ? g_orig_GetRawInputBuffer(pData, pcbSize, cbSizeHeader) : 0;
}

BOOL WINAPI Hook_QueryPerformanceCounter(LARGE_INTEGER* lpPerformanceCount) {
    if (!g_orig_QPC) return QueryPerformanceCounter(lpPerformanceCount);
    LARGE_INTEGER real_now{};
    if (!g_orig_QPC(&real_now)) return FALSE;
    if (!lpPerformanceCount) return TRUE;

    const int64_t paused_total = g_paused_qpc_total.load(std::memory_order_relaxed);
    if (g_panel_open.load(std::memory_order_relaxed)) {
        // Deadlock guard: if something spin-waits on QPC in the same Present frame, let real time pass.
        const uint32_t n = g_qpc_calls_this_frame.fetch_add(1, std::memory_order_relaxed);
        if (n < 200) {
            const int64_t start = g_pause_start_real_qpc.load(std::memory_order_relaxed);
            if (start > 0) {
                lpPerformanceCount->QuadPart = start - paused_total;
                return TRUE;
            }
        }
    }
    lpPerformanceCount->QuadPart = real_now.QuadPart - paused_total;
    return TRUE;
}

bool InstallIatHook(const char* dll_name, const char* func_name, void* hook_fn, void** out_orig) {
    HMODULE base = GetModuleHandleW(nullptr);
    if (!base) return false;
    auto* dos = reinterpret_cast<PIMAGE_DOS_HEADER>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt = reinterpret_cast<PIMAGE_NT_HEADERS>(reinterpret_cast<uint8_t*>(base) + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return false;

    auto* imp = reinterpret_cast<PIMAGE_IMPORT_DESCRIPTOR>(reinterpret_cast<uint8_t*>(base) + dir.VirtualAddress);
    for (; imp->Name; ++imp) {
        const char* mod_name = reinterpret_cast<const char*>(reinterpret_cast<uint8_t*>(base) + imp->Name);
        if (_stricmp(mod_name, dll_name) != 0) continue;
        auto* orig_thunk = reinterpret_cast<PIMAGE_THUNK_DATA>(reinterpret_cast<uint8_t*>(base) + imp->OriginalFirstThunk);
        auto* iat_thunk  = reinterpret_cast<PIMAGE_THUNK_DATA>(reinterpret_cast<uint8_t*>(base) + imp->FirstThunk);
        if (!imp->OriginalFirstThunk) continue;
        for (; orig_thunk->u1.AddressOfData; ++orig_thunk, ++iat_thunk) {
            if (IMAGE_SNAP_BY_ORDINAL(orig_thunk->u1.Ordinal)) continue;
            auto* ibn = reinterpret_cast<PIMAGE_IMPORT_BY_NAME>(
                reinterpret_cast<uint8_t*>(base) + orig_thunk->u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<const char*>(ibn->Name), func_name) != 0) continue;
            DWORD old_prot = 0;
            if (!VirtualProtect(&iat_thunk->u1.Function, sizeof(void*), PAGE_READWRITE, &old_prot)) return false;
            if (out_orig) *out_orig = reinterpret_cast<void*>(iat_thunk->u1.Function);
            iat_thunk->u1.Function = reinterpret_cast<ULONG_PTR>(hook_fn);
            DWORD dummy = 0;
            VirtualProtect(&iat_thunk->u1.Function, sizeof(void*), old_prot, &dummy);
            return true;
        }
    }
    return false;
}

int g_cursor_show_delta = 0;

void SetPanelOpen(bool open) {
    const bool prev = g_panel_open.exchange(open);
    if (open == prev) return;

    if (open) {
        if (g_orig_QPC) {
            LARGE_INTEGER now{};
            if (g_orig_QPC(&now)) {
                g_pause_start_real_qpc.store(now.QuadPart, std::memory_order_release);
            }
        }
        g_qpc_calls_this_frame.store(0, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lk(g_mods_mtx);
            ScanModsLocked();
        }
        g_confirm_to_title = false;
        ClipCursor(nullptr);
        while (ShowCursor(TRUE) < 0) {
            ++g_cursor_show_delta;
            if (g_cursor_show_delta > 16) break;
        }
        SetCursor(LoadCursor(nullptr, IDC_ARROW));
    } else {
        if (g_dragging) {
            g_dragging = false;
            ReleaseCapture();
        }
        g_confirm_to_title = false;
        g_hover_btn = false;
        g_hover_open_dir = false;
        g_hover_to_title = false;
        g_hover_confirm_yes = false;
        g_hover_confirm_no = false;
        g_hover_row = -1;
        g_btn_rect = {0, 0, 0, 0};
        g_header_rect = {0, 0, 0, 0};
        g_panel_rect = {0, 0, 0, 0};
        g_open_dir_rect = {0, 0, 0, 0};
        g_to_title_rect = {0, 0, 0, 0};
        g_confirm_yes_rect = {0, 0, 0, 0};
        g_confirm_no_rect = {0, 0, 0, 0};
        g_row_rects.clear();
        while (g_cursor_show_delta > 0) {
            ShowCursor(FALSE);
            --g_cursor_show_delta;
        }
        if (g_orig_QPC) {
            LARGE_INTEGER now{};
            if (g_orig_QPC(&now)) {
                const int64_t start = g_pause_start_real_qpc.exchange(0, std::memory_order_acq_rel);
                if (start > 0) {
                    g_paused_qpc_total.fetch_add(now.QuadPart - start, std::memory_order_relaxed);
                }
            }
        }
    }
    g_overlay_dirty.store(true);
}

LRESULT CALLBACK Hook_WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_KEYDOWN && wParam == VK_F8 && (lParam & (1 << 30)) == 0) {
        SetPanelOpen(!g_panel_open.load());
        return 0;
    }

    if (g_panel_open.load()) {
        if (msg == WM_SETCURSOR) {
            SetCursor(LoadCursor(nullptr, IDC_ARROW));
            return TRUE;
        }
        if (msg == WM_MOUSEMOVE) {
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            if (g_dragging) {
                RECT cr{};
                GetClientRect(hWnd, &cr);
                const int cw = cr.right - cr.left;
                const int ch = cr.bottom - cr.top;
                const int max_x = (std::max)(0, cw - g_tex_w);
                const int max_y = (std::max)(0, ch - g_tex_h);
                g_panel_x = (std::max)(0, (std::min)(x - g_drag_off_x, max_x));
                g_panel_y = (std::max)(0, (std::min)(y - g_drag_off_y, max_y));
                g_overlay_dirty.store(true);
                return 0;
            }
            bool hb = PtInRectSimple(g_btn_rect, x, y);
            bool ho = !g_confirm_to_title && PtInRectSimple(g_open_dir_rect, x, y);
            bool ht = !g_confirm_to_title && PtInRectSimple(g_to_title_rect, x, y);
            bool hy = g_confirm_to_title && PtInRectSimple(g_confirm_yes_rect, x, y);
            bool hn = g_confirm_to_title && PtInRectSimple(g_confirm_no_rect, x, y);
            int hr = -1;
            for (size_t i = 0; i < g_row_rects.size(); ++i) {
                if (PtInRectSimple(g_row_rects[i], x, y)) { hr = static_cast<int>(i); break; }
            }
            if (hb != g_hover_btn || ho != g_hover_open_dir || ht != g_hover_to_title ||
                hy != g_hover_confirm_yes || hn != g_hover_confirm_no || hr != g_hover_row) {
                g_hover_btn = hb;
                g_hover_open_dir = ho;
                g_hover_to_title = ht;
                g_hover_confirm_yes = hy;
                g_hover_confirm_no = hn;
                g_hover_row = hr;
                g_overlay_dirty.store(true);
            }
        } else if (msg == WM_LBUTTONDOWN) {
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            if (PtInRectSimple(g_btn_rect, x, y)) {
                SetPanelOpen(false);
                return 0;
            }
            if (g_confirm_to_title) {
                if (PtInRectSimple(g_confirm_yes_rect, x, y)) {
                    g_confirm_to_title = false;
                    SetPanelOpen(false);
                    g_pending_return_to_title.store(true);
                    LogInfo("MODMGR", "RET_TITLE_REQ", "User confirmed force return to title.");
                    return 0;
                }
                if (PtInRectSimple(g_confirm_no_rect, x, y)) {
                    g_confirm_to_title = false;
                    g_overlay_dirty.store(true);
                    return 0;
                }
            } else {
                if (PtInRectSimple(g_open_dir_rect, x, y)) {
                    std::string p = GetExeDir() + "YsX PN Mod\\mods";
                    ShellExecuteA(nullptr, "open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    return 0;
                }
                if (PtInRectSimple(g_to_title_rect, x, y)) {
                    g_confirm_to_title = true;
                    g_overlay_dirty.store(true);
                    return 0;
                }
            }
            for (size_t i = 0; i < g_row_rects.size(); ++i) {
                if (PtInRectSimple(g_row_rects[i], x, y)) {
                    std::lock_guard<std::mutex> lk(g_mods_mtx);
                    if (i < g_mods.size()) {
                        g_mods[i].enabled = !g_mods[i].enabled;
                        SaveModsConfigLocked();
                        const bool live_handled = NotifyPluginToggleLocked(g_mods[i].id, g_mods[i].enabled);
                        if (!live_handled) {
                            g_needs_restart_note.store(true);
                        }
                        LogInfo("MODMGR", "TOGGLE", g_mods[i].id + "=" + (g_mods[i].enabled ? "1" : "0") +
                                (live_handled ? " [live]" : " [restart]"));
                    }
                    g_overlay_dirty.store(true);
                    return 0;
                }
            }
            if (PtInRectSimple(g_header_rect, x, y)) {
                g_dragging = true;
                g_drag_off_x = x - g_panel_x;
                g_drag_off_y = y - g_panel_y;
                SetCapture(hWnd);
                return 0;
            }
            if (PtInRectSimple(g_panel_rect, x, y)) {
                return 0; // consume clicks inside panel
            }
        } else if (msg == WM_LBUTTONUP) {
            if (g_dragging) {
                g_dragging = false;
                ReleaseCapture();
            }
            return 0;
        } else if (msg == WM_INPUT) {
            // Drain raw mouse/keyboard packet via DefWindowProcW so it never reaches the game.
            return DefWindowProcW(hWnd, msg, wParam, lParam);
        }

        // Block ALL mouse movement, button clicks, double-clicks, and wheel events from reaching the game.
        switch (msg) {
            case WM_MOUSEMOVE:
            case WM_LBUTTONDOWN:
            case WM_LBUTTONUP:
            case WM_LBUTTONDBLCLK:
            case WM_RBUTTONDOWN:
            case WM_RBUTTONUP:
            case WM_RBUTTONDBLCLK:
            case WM_MBUTTONDOWN:
            case WM_MBUTTONUP:
            case WM_MBUTTONDBLCLK:
            case WM_XBUTTONDOWN:
            case WM_XBUTTONUP:
            case WM_XBUTTONDBLCLK:
            case WM_MOUSEWHEEL:
            case WM_MOUSEHWHEEL:
                return 0;
            default:
                break;
        }
    }

    return g_orig_WndProc ? CallWindowProcW(g_orig_WndProc, hWnd, msg, wParam, lParam)
                          : DefWindowProcW(hWnd, msg, wParam, lParam);
}

void DrawOverlayOnBackBuffer(ID3D11Texture2D* back, int cw, int ch) {
    if (!back || !g_dev || !g_ctx || !g_srv) return;
    ID3D11RenderTargetView* rtv = nullptr;
    if (FAILED(g_dev->CreateRenderTargetView(back, nullptr, &rtv)) || !rtv) return;

    const float x0_px = static_cast<float>(g_panel_x);
    const float y0_px = static_cast<float>(g_panel_y);
    const float x1_px = x0_px + static_cast<float>(g_tex_w);
    const float y1_px = y0_px + static_cast<float>(g_tex_h);

    const float l = (x0_px / cw) * 2.0f - 1.0f;
    const float r = (x1_px / cw) * 2.0f - 1.0f;
    const float t = 1.0f - (y0_px / ch) * 2.0f;
    const float b = 1.0f - (y1_px / ch) * 2.0f;

    OverlayVert verts[6] = {
        {l, t, 0.0f, 0.0f}, {r, t, 1.0f, 0.0f}, {r, b, 1.0f, 1.0f},
        {l, t, 0.0f, 0.0f}, {r, b, 1.0f, 1.0f}, {l, b, 0.0f, 1.0f},
    };
    D3D11_MAPPED_SUBRESOURCE vms{};
    if (SUCCEEDED(g_ctx->Map(g_vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &vms))) {
        std::memcpy(vms.pData, verts, sizeof(verts));
        g_ctx->Unmap(g_vb, 0);
    }

    D3D11_VIEWPORT vp{0, 0, static_cast<float>(cw), static_cast<float>(ch), 0.0f, 1.0f};
    g_ctx->RSSetViewports(1, &vp);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    float blend_factor[4] = {0, 0, 0, 0};
    g_ctx->OMSetBlendState(g_blend, blend_factor, 0xFFFFFFFF);
    g_ctx->OMSetDepthStencilState(g_ds, 0);
    g_ctx->RSSetState(g_rast);
    UINT stride = sizeof(OverlayVert), offset = 0;
    g_ctx->IASetInputLayout(g_il);
    g_ctx->IASetVertexBuffers(0, 1, &g_vb, &stride, &offset);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(g_vs, nullptr, 0);
    g_ctx->PSSetShader(g_ps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &g_srv);
    g_ctx->PSSetSamplers(0, 1, &g_samp);
    g_ctx->Draw(6, 0);

    rtv->Release();
}

HRESULT WINAPI Hook_Present(IDXGISwapChain* sc, UINT sync, UINT flags) {
    g_qpc_calls_this_frame.store(0, std::memory_order_relaxed);
    if (g_pending_return_to_title.exchange(false)) {
        ExecuteReturnToTitle();
    }
    if (EnsureD3DResources(sc) && g_hwnd) {
        if (!g_orig_WndProc) {
            g_orig_WndProc = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&Hook_WndProc)));
        }

        if (!g_panel_open.load()) {
            if (g_present_cb_count.load(std::memory_order_acquire) > 0 && g_dev && g_ctx) {
                DXGI_SWAP_CHAIN_DESC sd{};
                int w = 0, h = 0;
                if (SUCCEEDED(sc->GetDesc(&sd))) {
                    w = static_cast<int>(sd.BufferDesc.Width);
                    h = static_cast<int>(sd.BufferDesc.Height);
                }
                std::vector<YsXMod_Present_Fn> cbs;
                {
                    std::lock_guard<std::mutex> lock(g_present_cb_mtx);
                    cbs.reserve(g_present_cbs.size());
                    for (const auto& kv : g_present_cbs) {
                        if (kv.second) cbs.push_back(kv.second);
                    }
                }
                for (auto fn : cbs) {
                    fn(sc, g_dev, g_ctx, w, h);
                }
            }
            return g_orig_Present(sc, sync, flags);
        }

        // True pause loop: hold the game main/render thread inside Present while pumping
        // Windows messages and re-presenting the frozen game frame with the F8 overlay on top.
        ID3D11RenderTargetView* old_rtv = nullptr;
        ID3D11DepthStencilView* old_dsv = nullptr;
        g_ctx->OMGetRenderTargets(1, &old_rtv, &old_dsv);
        D3D11_VIEWPORT old_vp{};
        UINT num_vp = 1;
        g_ctx->RSGetViewports(&num_vp, &old_vp);

        ID3D11Texture2D* frozen_back = nullptr;
        D3D11_TEXTURE2D_DESC frozen_desc{};
        {
            ID3D11Texture2D* snap = nullptr;
            if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&snap))) && snap) {
                snap->GetDesc(&frozen_desc);
                D3D11_TEXTURE2D_DESC td = frozen_desc;
                td.Usage = D3D11_USAGE_DEFAULT;
                td.BindFlags = 0;
                td.CPUAccessFlags = 0;
                td.MiscFlags = 0;
                if (SUCCEEDED(g_dev->CreateTexture2D(&td, nullptr, &frozen_back)) && frozen_back) {
                    g_ctx->CopyResource(frozen_back, snap);
                }
                snap->Release();
            }
        }

        HRESULT last_hr = S_OK;
        bool quit_seen = false;
        int quit_code = 0;
        LogInfo("MODMGR", "PAUSE_ENTER", "Entered F8 frozen-frame pause loop.");

        while (g_panel_open.load()) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    quit_seen = true;
                    quit_code = static_cast<int>(msg.wParam);
                    SetPanelOpen(false);
                    break;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (!g_panel_open.load()) break;

            RECT rc{};
            GetClientRect(g_hwnd, &rc);
            const int cw = rc.right - rc.left;
            const int ch = rc.bottom - rc.top;
            if (cw <= 100 || ch <= 100) {
                Sleep(16);
                continue;
            }

            if (g_overlay_dirty.load() || !g_tex) {
                PaintOverlay(cw, ch);
            }

            ID3D11Texture2D* back = nullptr;
            if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) && back) {
                if (frozen_back) {
                    D3D11_TEXTURE2D_DESC bd{};
                    back->GetDesc(&bd);
                    if (bd.Width == frozen_desc.Width && bd.Height == frozen_desc.Height && bd.Format == frozen_desc.Format) {
                        g_ctx->CopyResource(back, frozen_back);
                    }
                }
                DrawOverlayOnBackBuffer(back, cw, ch);
                back->Release();
            }

            last_hr = g_orig_Present(sc, 1, flags);
            g_qpc_calls_this_frame.store(0, std::memory_order_relaxed);
        }

        if (frozen_back) frozen_back->Release();
        g_ctx->OMSetRenderTargets(1, &old_rtv, old_dsv);
        if (num_vp > 0) g_ctx->RSSetViewports(1, &old_vp);
        if (old_rtv) old_rtv->Release();
        if (old_dsv) old_dsv->Release();

        LogInfo("MODMGR", "PAUSE_EXIT", "Exited F8 frozen-frame pause loop.");
        if (quit_seen) {
            PostQuitMessage(quit_code);
        } else if (g_pending_return_to_title.exchange(false)) {
            ExecuteReturnToTitle();
        }
        return last_hr;
    }
    return g_orig_Present(sc, sync, flags);
}

bool InstallPresentHook() {
    WNDCLASSA wc{};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "ChsModDummyD3D11";
    RegisterClassA(&wc);
    HWND dummy = CreateWindowA(wc.lpszClassName, "", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!dummy) return false;

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = dummy;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;

    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                                               nullptr, 0, D3D11_SDK_VERSION, &sd, &sc, &dev, &fl, &ctx);
    bool ok = false;
    if (SUCCEEDED(hr) && sc) {
        void** vtbl = *reinterpret_cast<void***>(sc);
        g_present_slot = &vtbl[8];
        DWORD old_prot = 0;
        if (VirtualProtect(g_present_slot, sizeof(void*), PAGE_READWRITE, &old_prot)) {
            g_orig_Present = reinterpret_cast<Present_Fn>(*g_present_slot);
            *g_present_slot = reinterpret_cast<void*>(&Hook_Present);
            DWORD dummy_prot = 0;
            VirtualProtect(g_present_slot, sizeof(void*), old_prot, &dummy_prot);
            ok = true;
            LogInfo("MODMGR", "PRESENT_HOOK", "DX11 IDXGISwapChain::Present hooked for MOD Manager overlay (F8).");
        }
        sc->Release();
        if (ctx) ctx->Release();
        if (dev) dev->Release();
    } else {
        LogWarn("MODMGR", "DUMMY_D3D_FAIL", "Could not create dummy D3D11 swapchain.");
    }
    DestroyWindow(dummy);
    UnregisterClassA(wc.lpszClassName, wc.hInstance);
    return ok;
}

DWORD WINAPI OverlayInitThread(LPVOID) {
    Sleep(1500);
    InstallPresentHook();
    return 0;
}

} // namespace

void InitModManager() {
    if (g_mods_inited.exchange(true)) return;
    std::lock_guard<std::mutex> lk(g_mods_mtx);
    ScanModsLocked();
    ResolveReturnToTitle();
    const bool raw_ok = InstallIatHook("USER32.dll", "GetRawInputBuffer",
                                       reinterpret_cast<void*>(&Hook_GetRawInputBuffer),
                                       reinterpret_cast<void**>(&g_orig_GetRawInputBuffer));
    const bool qpc_ok = InstallIatHook("KERNEL32.dll", "QueryPerformanceCounter",
                                       reinterpret_cast<void*>(&Hook_QueryPerformanceCounter),
                                       reinterpret_cast<void**>(&g_orig_QPC));
    char iat_msg[128]{};
    std::snprintf(iat_msg, sizeof(iat_msg), "GetRawInputBuffer=%d QueryPerformanceCounter=%d",
                  raw_ok ? 1 : 0, qpc_ok ? 1 : 0);
    LogInfo("MODMGR", "IAT_HOOK", iat_msg);
    char msg[160]{};
    std::snprintf(msg, sizeof(msg), "Discovered %zu mod(s), loaded %zu plugin(s) from YsX PN Mod\\mods\\",
                  g_mods.size(), g_plugins.size());
    LogInfo("MODMGR", "INIT", msg);
}

bool IsModEnabled(const char* mod_id) {
    if (!mod_id || !*mod_id) return false;
    std::lock_guard<std::mutex> lk(g_mods_mtx);
    for (const auto& m : g_mods) {
        if (_stricmp(m.id.c_str(), mod_id) == 0) {
            return m.enabled;
        }
    }
    return false;
}

bool ResolveChsAssetPath(const char* exe_dir, const char* rel_subpath, char* out_rel_path, size_t out_cap) {
    if (!exe_dir || !rel_subpath || !*rel_subpath || !out_rel_path || out_cap == 0) return false;

    bool has_zh_mod = false;
    bool zh_enabled = false;
    {
        std::lock_guard<std::mutex> lk(g_mods_mtx);
        for (const auto& m : g_mods) {
            if (_stricmp(m.id.c_str(), "zh_cn") == 0) {
                has_zh_mod = true;
                zh_enabled = m.enabled;
                break;
            }
        }
    }

    if (has_zh_mod) {
        if (!zh_enabled) return false;
        char cand[MAX_PATH]{};
        std::snprintf(cand, sizeof(cand), "%sYsX PN Mod\\mods\\zh_cn\\%s", exe_dir, rel_subpath);
        DWORD attr = GetFileAttributesA(cand);
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            std::snprintf(out_rel_path, out_cap, "YsX PN Mod\\mods\\zh_cn\\%s", rel_subpath);
            return true;
        }
        // 兼容迁移期：zh_cn 目录内尚无该文件时回退检查旧路径 chs_mod\<rel_subpath>
        std::snprintf(cand, sizeof(cand), "%sYsX PN Mod\\%s", exe_dir, rel_subpath);
        attr = GetFileAttributesA(cand);
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            std::snprintf(out_rel_path, out_cap, "YsX PN Mod\\%s", rel_subpath);
            return true;
        }
        return false;
    }

    // 未抽出 zh_cn MOD 时走旧路径
    char cand[MAX_PATH]{};
    std::snprintf(cand, sizeof(cand), "%sYsX PN Mod\\%s", exe_dir, rel_subpath);
    DWORD attr = GetFileAttributesA(cand);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        std::snprintf(out_rel_path, out_cap, "YsX PN Mod\\%s", rel_subpath);
        return true;
    }
    return false;
}

bool ResolveModOverridePath(const char* exe_dir, const char* norm_rel_path, char* out_rel_path, size_t out_cap) {
    if (!exe_dir || !norm_rel_path || !out_rel_path || out_cap == 0) return false;
    std::lock_guard<std::mutex> lk(g_mods_mtx);
    for (const auto& m : g_mods) {
        if (!m.enabled) continue;
        char cand[MAX_PATH]{};
        std::snprintf(cand, sizeof(cand), "%sYsX PN Mod\\mods\\%s\\override\\%s", exe_dir, m.id.c_str(), norm_rel_path);
        DWORD attr = GetFileAttributesA(cand);
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            std::snprintf(out_rel_path, out_cap, "YsX PN Mod\\mods\\%s\\override\\%s", m.id.c_str(), norm_rel_path);
            return true;
        }
    }
    return false;
}

void StartModOverlay() {
    HANDLE th = CreateThread(nullptr, 0, OverlayInitThread, nullptr, 0, nullptr);
    if (th) CloseHandle(th);
}

} // namespace chs_mod
