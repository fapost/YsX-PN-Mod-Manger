#include "chs_mod_plugin.h"

#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace {

// Verified RVAs for Ys X: Proud Nordics (NISA Steam, ImageBase 0x140000000)
constexpr uintptr_t RVA_SET_EXP_BAR_RATIO = 0x06F1820;
constexpr uintptr_t RVA_HUD_EXP_RET       = 0x0307593; // right after `call 0x6F1820` at 0x30758E
constexpr uintptr_t RVA_GET_LEVEL_ENTRY   = 0x0382D50;

// Exact 14-byte prologue at 0x06F1820:
//   48 83 EC 08              sub rsp, 8
//   48 8B 01                 mov rax, [rcx]
//   4C 8B 98 C8 00 00 00     mov r11, [rax+0xC8]
constexpr uint8_t kExpectedPrologue[14] = {
    0x48, 0x83, 0xEC, 0x08,
    0x48, 0x8B, 0x01,
    0x4C, 0x8B, 0x98, 0xC8, 0x00, 0x00, 0x00
};

using GetLevelEntryFn = const uint8_t* (*)(uint8_t* out_buf, uint32_t char_id, int32_t level, uint32_t param_0c);
using OnSetExpBarRatioFn = void (*)(void* widget, float ratio, void* status_rsi, uintptr_t ret_addr);

const YsXModHostAPI* g_api = nullptr;
std::string g_mod_dir;
uintptr_t g_base = 0;
uint8_t* g_hook_target = nullptr;
uint8_t* g_trampoline = nullptr;
GetLevelEntryFn g_get_level_entry = nullptr;
bool g_hook_installed = false;

std::atomic<bool> g_enabled{true};

// Configurable layout (normalized to 1920x1080 reference, scaled by client height/1080)
struct HudConfig {
    // Bottom-right EXP_Bar position on 1920x1080
    int bar_right_margin = 230;
    int bar_bottom_margin = 560;
    int bar_width = 160;
    int bar_height = 4;
    int text_offset_x = 0;
    int text_offset_y = -14; // above EXP_Bar
    int font_size = 10;
    int hud_timeout_ms = 140; // hide when player_hpbar stops updating
    int require_widget_flag = 1;
    int show_gain_popup = 1;
    int show_bar_flash = 1;
    int show_level_up = 1;
};
HudConfig g_cfg;

// Shared state updated by game thread in OnSetExpBarRatio, read by Present thread
SRWLOCK g_state_lock = SRWLOCK_INIT;
struct ExpState {
    bool valid = false;
    uint32_t char_id = 0;
    int32_t level = 0;
    int64_t total_exp = 0;
    int64_t cur_in_lv = 0;
    int64_t need_in_lv = 0;
    float ratio = 0.0f;
    float prev_ratio = 0.0f;

    // Animation state (timestamps in GetTickCount64 ms)
    ULONGLONG last_hud_tick_ms = 0;
    ULONGLONG gain_start_ms = 0;
    int64_t gain_amount = 0;
    ULONGLONG flash_start_ms = 0;
    float flash_from_ratio = 0.0f;
    ULONGLONG levelup_start_ms = 0;
    int32_t levelup_new_lv = 0;
    uint32_t w_f68 = 0;
    uint32_t w_f6c = 0;
    uint32_t w_f70 = 0;
    uint32_t w_f74 = 0;
    uint64_t w_ptr20 = 0;
    uint64_t w_ptr38 = 0;
    uint64_t last_widget = 0;
    ULONGLONG ingame_enter_ms = 0;
    float adol_alpha = 0.0f;
    float kargia_alpha = 0.0f;
    float root_alpha = 0.0f;
    bool widget_visible = false;
    int log_count = 0;
    int vis_log_count = 0;
};
ExpState g_state;

void LogInfo(const char* code, const char* msg) {
    if (g_api && g_api->log_info) g_api->log_info("EXP_HUD", code, msg);
}

void LogWarn(const char* code, const char* msg) {
    if (g_api && g_api->log_warn) g_api->log_warn("EXP_HUD", code, msg);
}

void LoadConfig() {
    if (g_mod_dir.empty()) return;
    std::string path = g_mod_dir + "config.ini";
    g_cfg.bar_right_margin  = GetPrivateProfileIntA("Layout", "bar_right_margin",  g_cfg.bar_right_margin,  path.c_str());
    g_cfg.bar_bottom_margin = GetPrivateProfileIntA("Layout", "bar_bottom_margin", g_cfg.bar_bottom_margin, path.c_str());
    g_cfg.bar_width         = GetPrivateProfileIntA("Layout", "bar_width",         g_cfg.bar_width,         path.c_str());
    g_cfg.bar_height        = GetPrivateProfileIntA("Layout", "bar_height",        g_cfg.bar_height,        path.c_str());
    g_cfg.text_offset_x     = GetPrivateProfileIntA("Layout", "text_offset_x",     g_cfg.text_offset_x,     path.c_str());
    g_cfg.text_offset_y     = GetPrivateProfileIntA("Layout", "text_offset_y",     g_cfg.text_offset_y,     path.c_str());
    g_cfg.font_size         = GetPrivateProfileIntA("Layout", "font_size",         g_cfg.font_size,         path.c_str());
    g_cfg.hud_timeout_ms      = GetPrivateProfileIntA("Sync",   "hud_timeout_ms",      g_cfg.hud_timeout_ms,      path.c_str());
    g_cfg.require_widget_flag = GetPrivateProfileIntA("Sync",   "require_widget_flag", g_cfg.require_widget_flag, path.c_str());
    g_cfg.show_gain_popup     = GetPrivateProfileIntA("Anim",   "show_gain_popup",     g_cfg.show_gain_popup,     path.c_str());
    g_cfg.show_bar_flash    = GetPrivateProfileIntA("Anim",   "show_bar_flash",    g_cfg.show_bar_flash,    path.c_str());
    g_cfg.show_level_up     = GetPrivateProfileIntA("Anim",   "show_level_up",     g_cfg.show_level_up,     path.c_str());
}

// Pure-C SEH wrapper (safe under /EHsc)
static bool SafeReadExpInfo(void* rsi_ptr, GetLevelEntryFn fn,
                            uint32_t* out_char, int32_t* out_lv,
                            int64_t* out_total, uint32_t* out_prev, uint32_t* out_next) {
    if (!rsi_ptr || !fn) return false;
    __try {
        const uint8_t* p = static_cast<const uint8_t*>(rsi_ptr);
        uint32_t char_id = *reinterpret_cast<const uint32_t*>(p + 0x08);
        uint32_t param0c = *reinterpret_cast<const uint32_t*>(p + 0x0C);
        int32_t lv       = *reinterpret_cast<const int32_t*>(p + 0x10);
        float total_f    = *reinterpret_cast<const float*>(p + 0x3C);

        if (lv <= 0 || lv > 500 || !(total_f >= 0.0f && total_f < 1e12f)) {
            return false;
        }

        uint8_t buf[0x100]{};
        const uint8_t* e_cur = fn(buf, char_id, lv, param0c);
        if (!e_cur) return false;
        uint32_t prev_thr = *reinterpret_cast<const uint32_t*>(e_cur + 0x2C);

        const uint8_t* e_next = fn(buf, char_id, lv + 1, param0c);
        if (!e_next) return false;
        uint32_t next_thr = *reinterpret_cast<const uint32_t*>(e_next + 0x2C);

        *out_char  = char_id;
        *out_lv    = lv;
        *out_total = static_cast<int64_t>(std::llround(static_cast<double>(total_f)));
        *out_prev  = prev_thr;
        *out_next  = next_thr;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool SafeReadWidgetFlags(void* widget, uint64_t* ptr00, uint32_t* f68, uint32_t* f6c, uint32_t* f70, uint32_t* f74, uint64_t* ptr20, uint64_t* ptr38, float* root_alpha) {
    if (!widget) return false;
    __try {
        const uint8_t* w = static_cast<const uint8_t*>(widget);
        *ptr00 = *reinterpret_cast<const uint64_t*>(w + 0x00);
        const uint8_t* root_node = *reinterpret_cast<const uint8_t* const*>(w + 0x08);
        *ptr20 = *reinterpret_cast<const uint64_t*>(w + 0x20);
        *ptr38 = *reinterpret_cast<const uint64_t*>(w + 0x38);
        *f68   = *reinterpret_cast<const uint32_t*>(w + 0x68);
        *f6c   = *reinterpret_cast<const uint32_t*>(w + 0x6C);
        *f70   = *reinterpret_cast<const uint32_t*>(w + 0x70);
        *f74   = *reinterpret_cast<const uint32_t*>(w + 0x74);
        if (root_node) {
            float ra = *reinterpret_cast<const float*>(root_node + 0x68);
            *root_alpha = (ra >= 0.0f && ra <= 1.0f) ? ra : 0.0f;
        } else {
            *root_alpha = 0.0f;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void OnSetExpBarRatio(void* widget, float ratio, void* status_rsi, uintptr_t ret_addr) {
    if (ret_addr != g_base + RVA_HUD_EXP_RET) {
        return; // Ignore reset/init JMP at 0x6F0F4A
    }

    const ULONGLONG now = GetTickCount64();

    if (!g_enabled.load(std::memory_order_relaxed)) {
        AcquireSRWLockExclusive(&g_state_lock);
        g_state.last_hud_tick_ms = now;
        ReleaseSRWLockExclusive(&g_state_lock);
        return;
    }

    uint64_t ptr00 = 0, ptr20 = 0, ptr38 = 0;
    uint32_t f68 = 0, f6c = 0, f70 = 0, f74 = 0;
    float root_alpha = 0.0f;
    bool w_ok = SafeReadWidgetFlags(widget, &ptr00, &f68, &f6c, &f70, &f74, &ptr20, &ptr38, &root_alpha);

    uint32_t char_id = 0, prev_thr = 0, next_thr = 0;
    int32_t lv = 0;
    int64_t total_exp = 0;
    bool ok = SafeReadExpInfo(status_rsi, g_get_level_entry, &char_id, &lv, &total_exp, &prev_thr, &next_thr);

    AcquireSRWLockExclusive(&g_state_lock);
    g_state.last_hud_tick_ms = now;
    g_state.last_widget = reinterpret_cast<uint64_t>(widget);

    const bool prev_vis = g_state.widget_visible;
    const bool not_title = (f6c >= 4); // verified live: title=3, in-game=7/8
    const bool now_vis  = w_ok && (ptr20 != 0) && not_title && (root_alpha > 0.01f);

    if (w_ok) {
        const bool vis_changed = (now_vis != prev_vis || (ptr20 != 0) != (g_state.w_ptr20 != 0));
        g_state.w_f68 = f68;
        g_state.w_f6c = f6c;
        g_state.w_f70 = f70;
        g_state.w_f74 = f74;
        g_state.w_ptr20 = ptr20;
        g_state.w_ptr38 = ptr38;
        g_state.root_alpha = root_alpha;
        g_state.widget_visible = now_vis;
        if (vis_changed && g_state.vis_log_count < 32) {
            char vmsg[192]{};
            std::snprintf(vmsg, sizeof(vmsg),
                          "root_a=%.3f f6c=%u layout=%llX vis=%d",
                          root_alpha, f6c, (unsigned long long)ptr00, now_vis ? 1 : 0);
            LogInfo("VIS_STATE", vmsg);
            g_state.vis_log_count++;
        }
    } else {
        g_state.root_alpha = 0.0f;
        g_state.widget_visible = false;
    }

    if (ok) {
        const float clamped = std::max(0.0f, std::min(1.0f, ratio));
        const int64_t cur_in_lv  = std::max<int64_t>(0, total_exp - static_cast<int64_t>(prev_thr));
        const int64_t need_in_lv = std::max<int64_t>(0, static_cast<int64_t>(next_thr) - static_cast<int64_t>(prev_thr));

        // Only trigger EXP gain / LEVEL UP animations while already stably visible in-game (no fake popup on save load)
        if (g_state.valid && prev_vis && now_vis && g_state.char_id == char_id) {
            if (total_exp > g_state.total_exp) {
                const int64_t delta = total_exp - g_state.total_exp;
                if (now - g_state.gain_start_ms < 1600 && g_state.gain_amount > 0) {
                    g_state.gain_amount += delta;
                } else {
                    g_state.gain_amount = delta;
                }
                g_state.gain_start_ms = now;
                g_state.flash_from_ratio = g_state.ratio;
                g_state.flash_start_ms = now;
            }
            if (lv > g_state.level) {
                g_state.levelup_start_ms = now;
                g_state.levelup_new_lv = lv;
                g_state.flash_from_ratio = 0.0f;
                g_state.flash_start_ms = now;
            }
        }

        if (g_state.log_count < 6 || (g_state.valid && total_exp != g_state.total_exp)) {
            char msg[192]{};
            std::snprintf(msg, sizeof(msg),
                          "char=%u lv=%d total=%lld (%lld/%lld) ratio=%.4f prev=%u next=%u",
                          char_id, lv, (long long)total_exp,
                          (long long)cur_in_lv, (long long)need_in_lv,
                          clamped, prev_thr, next_thr);
            LogInfo("EXP_SAMPLE", msg);
            g_state.log_count++;
        }

        g_state.prev_ratio = g_state.ratio;
        g_state.char_id = char_id;
        g_state.level = lv;
        g_state.total_exp = total_exp;
        g_state.cur_in_lv = cur_in_lv;
        g_state.need_in_lv = need_in_lv;
        g_state.ratio = clamped;
        g_state.valid = true;
    }
    ReleaseSRWLockExclusive(&g_state_lock);
}

// Build x64 trampoline stub that preserves volatile regs + reads rsi & ret_addr
bool InstallHook() {
    g_base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    if (!g_base) return false;

    g_hook_target = reinterpret_cast<uint8_t*>(g_base + RVA_SET_EXP_BAR_RATIO);
    g_get_level_entry = reinterpret_cast<GetLevelEntryFn>(g_base + RVA_GET_LEVEL_ENTRY);

    if (std::memcmp(g_hook_target, kExpectedPrologue, sizeof(kExpectedPrologue)) != 0) {
        LogWarn("HOOK_MISMATCH", "SetExpBarRatio prologue bytes did not match expected 14-byte sequence.");
        return false;
    }

    g_trampoline = static_cast<uint8_t*>(g_api->alloc_near_exec(reinterpret_cast<uintptr_t>(g_hook_target), 256));
    if (!g_trampoline) {
        LogWarn("ALLOC_FAIL", "Failed to allocate trampoline memory.");
        return false;
    }

    uint8_t* p = g_trampoline;
    auto emit = [&](std::initializer_list<uint8_t> bytes) {
        for (uint8_t b : bytes) *p++ = b;
    };
    auto emit_u64 = [&](uint64_t v) {
        std::memcpy(p, &v, 8);
        p += 8;
    };

    // Entry: RSP % 16 == 8
    // Save volatile integer regs (6 pushes = 48 bytes -> RSP % 16 == 8)
    emit({0x51});             // push rcx
    emit({0x52});             // push rdx
    emit({0x41, 0x50});       // push r8
    emit({0x41, 0x51});       // push r9
    emit({0x41, 0x52});       // push r10
    emit({0x41, 0x53});       // push r11

    // Reserve 0x20 shadow + 0x60 xmm0..5 + 0x08 align = 0x88 (RSP % 16 == 0!)
    emit({0x48, 0x81, 0xEC, 0x88, 0x00, 0x00, 0x00}); // sub rsp, 0x88
    emit({0x0F, 0x11, 0x44, 0x24, 0x20}); // movups [rsp+0x20], xmm0
    emit({0x0F, 0x11, 0x4C, 0x24, 0x30}); // movups [rsp+0x30], xmm1
    emit({0x0F, 0x11, 0x54, 0x24, 0x40}); // movups [rsp+0x40], xmm2
    emit({0x0F, 0x11, 0x5C, 0x24, 0x50}); // movups [rsp+0x50], xmm3
    emit({0x0F, 0x11, 0x64, 0x24, 0x60}); // movups [rsp+0x60], xmm4
    emit({0x0F, 0x11, 0x6C, 0x24, 0x70}); // movups [rsp+0x70], xmm5

    // rcx = widget (already set), xmm1 = ratio (already set)
    // r8  = rsi (callee-saved player status struct)
    // r9  = [rsp + 0xB8] (return address: 0x88 + 6*8)
    emit({0x4C, 0x8B, 0xC6});                         // mov r8, rsi
    emit({0x4C, 0x8B, 0x8C, 0x24, 0xB8, 0x00, 0x00, 0x00}); // mov r9, [rsp+0xB8]
    emit({0x48, 0xB8}); emit_u64(reinterpret_cast<uint64_t>(&OnSetExpBarRatio)); // mov rax, fn
    emit({0xFF, 0xD0});                               // call rax

    // Restore xmm0..5
    emit({0x0F, 0x10, 0x44, 0x24, 0x20});
    emit({0x0F, 0x10, 0x4C, 0x24, 0x30});
    emit({0x0F, 0x10, 0x54, 0x24, 0x40});
    emit({0x0F, 0x10, 0x5C, 0x24, 0x50});
    emit({0x0F, 0x10, 0x64, 0x24, 0x60});
    emit({0x0F, 0x10, 0x6C, 0x24, 0x70});
    emit({0x48, 0x81, 0xC4, 0x88, 0x00, 0x00, 0x00}); // add rsp, 0x88

    // Restore volatile integer regs
    emit({0x41, 0x5B}); // pop r11
    emit({0x41, 0x5A}); // pop r10
    emit({0x41, 0x59}); // pop r9
    emit({0x41, 0x58}); // pop r8
    emit({0x5A});       // pop rdx
    emit({0x59});       // pop rcx

    // Execute original 14 stolen bytes
    for (uint8_t b : kExpectedPrologue) *p++ = b;

    // Absolute jump back to target + 14
    emit({0xFF, 0x25, 0x00, 0x00, 0x00, 0x00});
    emit_u64(reinterpret_cast<uint64_t>(g_hook_target + 14));

    FlushInstructionCache(GetCurrentProcess(), g_trampoline, static_cast<SIZE_T>(p - g_trampoline));

    // Patch target with 14-byte absolute jump to trampoline
    DWORD old_prot = 0;
    if (!VirtualProtect(g_hook_target, 14, PAGE_EXECUTE_READWRITE, &old_prot)) {
        LogWarn("VPROT_FAIL", "VirtualProtect failed on SetExpBarRatio.");
        return false;
    }
    uint8_t patch[14]{0xFF, 0x25, 0x00, 0x00, 0x00, 0x00};
    uint64_t dst = reinterpret_cast<uint64_t>(g_trampoline);
    std::memcpy(patch + 6, &dst, 8);
    std::memcpy(g_hook_target, patch, 14);
    VirtualProtect(g_hook_target, 14, old_prot, &old_prot);
    FlushInstructionCache(GetCurrentProcess(), g_hook_target, 14);

    g_hook_installed = true;
    LogInfo("HOOK_OK", "Hooked SetExpBarRatio (0x06F1820) for live EXP & HUD sync.");
    return true;
}

void RemoveHook() {
    if (!g_hook_installed || !g_hook_target) return;
    DWORD old_prot = 0;
    if (VirtualProtect(g_hook_target, 14, PAGE_EXECUTE_READWRITE, &old_prot)) {
        std::memcpy(g_hook_target, kExpectedPrologue, 14);
        VirtualProtect(g_hook_target, 14, old_prot, &old_prot);
        FlushInstructionCache(GetCurrentProcess(), g_hook_target, 14);
    }
    g_hook_installed = false;
}

// ---------- Temporary debug hook: AddExp (RVA 0x00330C30) ----------
constexpr uintptr_t RVA_ADD_EXP = 0x00330C30;
// Exact 18-byte prologue at 0x00330C30:
//   48 8B C4              mov rax, rsp
//   55                    push rbp
//   53                    push rbx
//   41 54                 push r12
//   48 8D 68 C8           lea rbp, [rax-0x38]
//   48 81 EC 20 01 00 00  sub rsp, 0x120
constexpr uint8_t kAddExpPrologue[18] = {
    0x48, 0x8B, 0xC4,
    0x55,
    0x53,
    0x41, 0x54,
    0x48, 0x8D, 0x68, 0xC8,
    0x48, 0x81, 0xEC, 0x20, 0x01, 0x00, 0x00
};

uint8_t* g_addexp_target = nullptr;
uint8_t* g_addexp_tramp = nullptr;
bool g_addexp_hook_installed = false;
std::atomic<int> g_addexp_log_count{0};

static bool SafeReadAddExpPlayer(void* exp_mgr, uint32_t* out_char, int32_t* out_lv, float* out_cur) {
    if (!exp_mgr) return false;
    __try {
        const uint8_t* mgr = static_cast<const uint8_t*>(exp_mgr);
        const uint8_t* st  = *reinterpret_cast<const uint8_t* const*>(mgr + 0x1690);
        if (!st) return false;
        *out_char = *reinterpret_cast<const uint32_t*>(st + 0x08);
        *out_lv   = *reinterpret_cast<const int32_t*>(st + 0x10);
        *out_cur  = *reinterpret_cast<const float*>(st + 0x3C);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void OnAddExp(void* exp_mgr, float base_exp, int32_t enemy_lv, uintptr_t ret_addr, uint64_t ignore_flag) {
    int n = g_addexp_log_count.fetch_add(1, std::memory_order_relaxed);
    if (n >= 200) return;

    uint32_t char_id = 0;
    int32_t p_lv = 0;
    float cur_exp = 0.0f;
    bool ok = SafeReadAddExpPlayer(exp_mgr, &char_id, &p_lv, &cur_exp);
    unsigned long long caller_rva = (g_base && ret_addr >= g_base)
        ? static_cast<unsigned long long>(ret_addr - g_base)
        : 0ULL;

    char msg[224]{};
    if (ok) {
        std::snprintf(msg, sizeof(msg),
                      "caller=0x%llX char=%u p_lv=%d e_lv=%d diff=%d base=%.2f ign=%u cur=%.1f",
                      caller_rva, char_id, p_lv, enemy_lv, p_lv - enemy_lv,
                      base_exp, static_cast<unsigned>(ignore_flag & 1), cur_exp);
    } else {
        std::snprintf(msg, sizeof(msg),
                      "caller=0x%llX p_read=fail e_lv=%d base=%.2f ign=%u",
                      caller_rva, enemy_lv, base_exp, static_cast<unsigned>(ignore_flag & 1));
    }
    LogInfo("ADD_EXP", msg);
}

bool InstallAddExpHook() {
    if (!g_base || !g_api) return false;
    g_addexp_target = reinterpret_cast<uint8_t*>(g_base + RVA_ADD_EXP);
    if (std::memcmp(g_addexp_target, kAddExpPrologue, sizeof(kAddExpPrologue)) != 0) {
        LogWarn("ADDEXP_MISMATCH", "AddExp prologue bytes did not match expected 18-byte sequence.");
        return false;
    }

    g_addexp_tramp = static_cast<uint8_t*>(g_api->alloc_near_exec(reinterpret_cast<uintptr_t>(g_addexp_target), 256));
    if (!g_addexp_tramp) {
        LogWarn("ADDEXP_ALLOC", "Failed to allocate AddExp trampoline memory.");
        return false;
    }

    uint8_t* p = g_addexp_tramp;
    auto emit = [&](std::initializer_list<uint8_t> bytes) {
        for (uint8_t b : bytes) *p++ = b;
    };
    auto emit_u64 = [&](uint64_t v) {
        std::memcpy(p, &v, 8);
        p += 8;
    };

    // Entry: RSP % 16 == 8. Push 6 volatile regs (0x30 bytes) -> RSP % 16 == 8.
    emit({0x51});             // push rcx
    emit({0x52});             // push rdx
    emit({0x41, 0x50});       // push r8
    emit({0x41, 0x51});       // push r9
    emit({0x41, 0x52});       // push r10
    emit({0x41, 0x53});       // push r11

    // Sub 0x98 -> RSP % 16 == 0!
    // [rsp+0x00..0x1F]: shadow space
    // [rsp+0x20]:       5th arg (ignore_flag)
    // [rsp+0x30..0x8F]: saved xmm0..xmm5
    // [rsp+0xC8]:       return address (0x98 + 0x30)
    emit({0x48, 0x81, 0xEC, 0x98, 0x00, 0x00, 0x00});
    emit({0x0F, 0x11, 0x44, 0x24, 0x30}); // movups [rsp+0x30], xmm0
    emit({0x0F, 0x11, 0x4C, 0x24, 0x40}); // movups [rsp+0x40], xmm1
    emit({0x0F, 0x11, 0x54, 0x24, 0x50}); // movups [rsp+0x50], xmm2
    emit({0x0F, 0x11, 0x5C, 0x24, 0x60}); // movups [rsp+0x60], xmm3
    emit({0x0F, 0x11, 0x64, 0x24, 0x70}); // movups [rsp+0x70], xmm4
    emit({0x0F, 0x11, 0xAC, 0x24, 0x80, 0x00, 0x00, 0x00}); // movups [rsp+0x80], xmm5

    emit({0x45, 0x0F, 0xB6, 0xD1});                         // movzx r10d, r9b
    emit({0x4C, 0x89, 0x54, 0x24, 0x20});                   // mov [rsp+0x20], r10
    emit({0x4C, 0x8B, 0x8C, 0x24, 0xC8, 0x00, 0x00, 0x00}); // mov r9, [rsp+0xC8]
    emit({0x48, 0xB8}); emit_u64(reinterpret_cast<uint64_t>(&OnAddExp));
    emit({0xFF, 0xD0});                                     // call OnAddExp

    emit({0x0F, 0x10, 0x44, 0x24, 0x30});
    emit({0x0F, 0x10, 0x4C, 0x24, 0x40});
    emit({0x0F, 0x10, 0x54, 0x24, 0x50});
    emit({0x0F, 0x10, 0x5C, 0x24, 0x60});
    emit({0x0F, 0x10, 0x64, 0x24, 0x70});
    emit({0x0F, 0x10, 0xAC, 0x24, 0x80, 0x00, 0x00, 0x00});
    emit({0x48, 0x81, 0xC4, 0x98, 0x00, 0x00, 0x00});

    emit({0x41, 0x5B}); // pop r11
    emit({0x41, 0x5A}); // pop r10
    emit({0x41, 0x59}); // pop r9
    emit({0x41, 0x58}); // pop r8
    emit({0x5A});       // pop rdx
    emit({0x59});       // pop rcx

    for (uint8_t b : kAddExpPrologue) *p++ = b;

    emit({0xFF, 0x25, 0x00, 0x00, 0x00, 0x00});
    emit_u64(reinterpret_cast<uint64_t>(g_addexp_target + sizeof(kAddExpPrologue)));

    FlushInstructionCache(GetCurrentProcess(), g_addexp_tramp, static_cast<SIZE_T>(p - g_addexp_tramp));

    DWORD old_prot = 0;
    if (!VirtualProtect(g_addexp_target, sizeof(kAddExpPrologue), PAGE_EXECUTE_READWRITE, &old_prot)) {
        LogWarn("ADDEXP_VPROT", "VirtualProtect failed on AddExp.");
        return false;
    }
    uint8_t patch[sizeof(kAddExpPrologue)]{};
    patch[0] = 0xFF; patch[1] = 0x25;
    // patch[2..5] MUST stay 0x00 for `jmp qword ptr [rip+0]` (do NOT memset with 0x90!)
    uint64_t dst = reinterpret_cast<uint64_t>(g_addexp_tramp);
    std::memcpy(patch + 6, &dst, 8);
    std::memset(patch + 14, 0x90, sizeof(patch) - 14); // pad trailing 4 bytes with NOP
    std::memcpy(g_addexp_target, patch, sizeof(patch));
    VirtualProtect(g_addexp_target, sizeof(kAddExpPrologue), old_prot, &old_prot);
    FlushInstructionCache(GetCurrentProcess(), g_addexp_target, sizeof(patch));

    g_addexp_hook_installed = true;
    LogInfo("ADDEXP_HOOK_OK", "Hooked AddExp (0x00330C30) for temporary EXP logging.");
    return true;
}

void RemoveAddExpHook() {
    if (!g_addexp_hook_installed || !g_addexp_target) return;
    DWORD old_prot = 0;
    if (VirtualProtect(g_addexp_target, sizeof(kAddExpPrologue), PAGE_EXECUTE_READWRITE, &old_prot)) {
        std::memcpy(g_addexp_target, kAddExpPrologue, sizeof(kAddExpPrologue));
        VirtualProtect(g_addexp_target, sizeof(kAddExpPrologue), old_prot, &old_prot);
        FlushInstructionCache(GetCurrentProcess(), g_addexp_target, sizeof(kAddExpPrologue));
    }
    g_addexp_hook_installed = false;
}

// ---------- Lightweight D3D11 + GDI ARGB32 HUD Overlay ----------
struct Vertex {
    float x, y, u, v;
};

constexpr char kOverlayHLSL[] = R"(
struct VSIn { float2 pos : POSITION; float2 uv : TEXCOORD0; };
struct PSIn { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
Texture2D tex0 : register(t0);
SamplerState samp0 : register(s0);
PSIn vs_main(VSIn i) {
    PSIn o;
    o.pos = float4(i.pos, 0.0, 1.0);
    o.uv = i.uv;
    return o;
}
float4 ps_main(PSIn i) : SV_TARGET {
    return tex0.Sample(samp0, i.uv);
}
)";

struct RenderRes {
    ID3D11Device* dev = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11InputLayout* il = nullptr;
    ID3D11Buffer* vb = nullptr;
    ID3D11SamplerState* samp = nullptr;
    ID3D11BlendState* blend = nullptr;
    ID3D11DepthStencilState* ds = nullptr;
    ID3D11RasterizerState* rast = nullptr;
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    int tex_w = 0;
    int tex_h = 0;

    HDC mem_dc = nullptr;
    HBITMAP dib = nullptr;
    HGDIOBJ old_bmp = nullptr;
    uint32_t* bits = nullptr;
};
RenderRes g_rr;

void ReleaseRenderRes() {
    if (g_rr.mem_dc) {
        if (g_rr.old_bmp) SelectObject(g_rr.mem_dc, g_rr.old_bmp);
        if (g_rr.dib) DeleteObject(g_rr.dib);
        DeleteDC(g_rr.mem_dc);
    }
    auto rel = [](auto*& p) { if (p) { p->Release(); p = nullptr; } };
    rel(g_rr.srv); rel(g_rr.tex); rel(g_rr.rast); rel(g_rr.ds);
    rel(g_rr.blend); rel(g_rr.samp); rel(g_rr.vb); rel(g_rr.il);
    rel(g_rr.ps); rel(g_rr.vs);
    g_rr = RenderRes{};
}

bool EnsureRenderRes(ID3D11Device* dev, int w, int h) {
    if (g_rr.dev != dev) {
        ReleaseRenderRes();
        g_rr.dev = dev;

        ID3DBlob* vs_blob = nullptr;
        ID3DBlob* ps_blob = nullptr;
        if (FAILED(D3DCompile(kOverlayHLSL, sizeof(kOverlayHLSL) - 1, nullptr, nullptr, nullptr, "vs_main", "vs_4_0", 0, 0, &vs_blob, nullptr)))
            return false;
        if (FAILED(D3DCompile(kOverlayHLSL, sizeof(kOverlayHLSL) - 1, nullptr, nullptr, nullptr, "ps_main", "ps_4_0", 0, 0, &ps_blob, nullptr))) {
            vs_blob->Release();
            return false;
        }
        dev->CreateVertexShader(vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), nullptr, &g_rr.vs);
        dev->CreatePixelShader(ps_blob->GetBufferPointer(), ps_blob->GetBufferSize(), nullptr, &g_rr.ps);
        D3D11_INPUT_ELEMENT_DESC desc[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        dev->CreateInputLayout(desc, 2, vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), &g_rr.il);
        vs_blob->Release();
        ps_blob->Release();

        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = sizeof(Vertex) * 6;
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev->CreateBuffer(&bd, nullptr, &g_rr.vb);

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        dev->CreateSamplerState(&sd, &g_rr.samp);

        // Straight premultiplied alpha blend
        D3D11_BLEND_DESC bld{};
        bld.RenderTarget[0].BlendEnable = TRUE;
        bld.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        bld.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bld.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bld.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bld.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        bld.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bld.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        dev->CreateBlendState(&bld, &g_rr.blend);

        D3D11_DEPTH_STENCIL_DESC dsd{};
        dsd.DepthEnable = FALSE;
        dsd.StencilEnable = FALSE;
        dev->CreateDepthStencilState(&dsd, &g_rr.ds);

        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        dev->CreateRasterizerState(&rd, &g_rr.rast);
    }

    if (g_rr.tex_w != w || g_rr.tex_h != h) {
        if (g_rr.srv) { g_rr.srv->Release(); g_rr.srv = nullptr; }
        if (g_rr.tex) { g_rr.tex->Release(); g_rr.tex = nullptr; }
        if (g_rr.mem_dc) {
            if (g_rr.old_bmp) SelectObject(g_rr.mem_dc, g_rr.old_bmp);
            if (g_rr.dib) DeleteObject(g_rr.dib);
            DeleteDC(g_rr.mem_dc);
            g_rr.mem_dc = nullptr; g_rr.dib = nullptr; g_rr.old_bmp = nullptr; g_rr.bits = nullptr;
        }

        D3D11_TEXTURE2D_DESC td{};
        td.Width = w;
        td.Height = h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DYNAMIC;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &g_rr.tex))) return false;
        if (FAILED(dev->CreateShaderResourceView(g_rr.tex, nullptr, &g_rr.srv))) return false;

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h; // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        g_rr.mem_dc = CreateCompatibleDC(nullptr);
        g_rr.dib = CreateDIBSection(g_rr.mem_dc, &bmi, DIB_RGB_COLORS, reinterpret_cast<void**>(&g_rr.bits), nullptr, 0);
        if (!g_rr.dib || !g_rr.bits) return false;
        g_rr.old_bmp = SelectObject(g_rr.mem_dc, g_rr.dib);

        g_rr.tex_w = w;
        g_rr.tex_h = h;
    }
    return g_rr.vs && g_rr.ps && g_rr.il && g_rr.vb && g_rr.srv && g_rr.bits;
}

// Blend a premultiplied pixel (r,g,b,a in 0..255) over dst (BGRA premul)
inline void BlendPixel(uint32_t& dst, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (a == 0) return;
    if (a == 255) {
        dst = (uint32_t(a) << 24) | (uint32_t(r) << 16) | (uint32_t(g) << 8) | uint32_t(b);
        return;
    }
    uint32_t inv = 255 - a;
    uint32_t dr = (dst >> 16) & 0xFF;
    uint32_t dg = (dst >> 8) & 0xFF;
    uint32_t db = dst & 0xFF;
    uint32_t da = (dst >> 24) & 0xFF;
    uint32_t out_r = std::min<uint32_t>(255, (r * a + dr * inv) / 255);
    uint32_t out_g = std::min<uint32_t>(255, (g * a + dg * inv) / 255);
    uint32_t out_b = std::min<uint32_t>(255, (b * a + db * inv) / 255);
    uint32_t out_a = std::min<uint32_t>(255, a + (da * inv) / 255);
    dst = (out_a << 24) | (out_r << 16) | (out_g << 8) | out_b;
}

void FillRectAlpha(int x, int y, int rw, int rh, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    int x0 = std::max(0, x);
    int y0 = std::max(0, y);
    int x1 = std::min(g_rr.tex_w, x + rw);
    int y1 = std::min(g_rr.tex_h, y + rh);
    for (int py = y0; py < y1; ++py) {
        uint32_t* row = g_rr.bits + py * g_rr.tex_w;
        for (int px = x0; px < x1; ++px) {
            BlendPixel(row[px], r, g, b, a);
        }
    }
}

// Render crisp outlined text using a temporary grayscale mask DIB
void DrawOutlinedText(int x, int y, int font_px, const wchar_t* text,
                      uint8_t fr, uint8_t fg, uint8_t fb, uint8_t fa,
                      bool align_right = false) {
    if (!text || !text[0] || fa == 0) return;

    HDC tmp_dc = CreateCompatibleDC(nullptr);
    HFONT font = CreateFontW(-font_px, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    HGDIOBJ old_font = SelectObject(tmp_dc, font);

    SIZE sz{};
    GetTextExtentPoint32W(tmp_dc, text, static_cast<int>(wcslen(text)), &sz);
    int pad = 3;
    int mw = sz.cx + pad * 2;
    int mh = sz.cy + pad * 2;
    if (mw <= 0 || mh <= 0 || mw > 1024 || mh > 256) {
        SelectObject(tmp_dc, old_font);
        DeleteObject(font);
        DeleteDC(tmp_dc);
        return;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = mw;
    bmi.bmiHeader.biHeight = -mh;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    uint32_t* mbits = nullptr;
    HBITMAP mbmp = CreateDIBSection(tmp_dc, &bmi, DIB_RGB_COLORS, reinterpret_cast<void**>(&mbits), nullptr, 0);
    if (!mbmp || !mbits) {
        SelectObject(tmp_dc, old_font);
        DeleteObject(font);
        DeleteDC(tmp_dc);
        return;
    }
    HGDIOBJ old_mbmp = SelectObject(tmp_dc, mbmp);
    std::memset(mbits, 0, static_cast<size_t>(mw) * mh * 4);
    SetBkMode(tmp_dc, TRANSPARENT);
    SetTextColor(tmp_dc, RGB(255, 255, 255));
    TextOutW(tmp_dc, pad, pad, text, static_cast<int>(wcslen(text)));
    GdiFlush();

    int draw_x = align_right ? (x - sz.cx - pad) : (x - pad);
    int draw_y = y - pad;

    // 1px dark outline pass (8-neighborhood max alpha)
    uint8_t outline_a = static_cast<uint8_t>((int(fa) * 235) / 255);
    for (int my = 0; my < mh; ++my) {
        int dy = draw_y + my;
        if (dy < 0 || dy >= g_rr.tex_h) continue;
        for (int mx = 0; mx < mw; ++mx) {
            int dx = draw_x + mx;
            if (dx < 0 || dx >= g_rr.tex_w) continue;
            uint8_t max_cov = 0;
            for (int oy = -1; oy <= 1; ++oy) {
                int ny = my + oy;
                if (ny < 0 || ny >= mh) continue;
                for (int ox = -1; ox <= 1; ++ox) {
                    int nx = mx + ox;
                    if (nx < 0 || nx >= mw) continue;
                    uint8_t cov = static_cast<uint8_t>((mbits[ny * mw + nx] >> 8) & 0xFF);
                    if (cov > max_cov) max_cov = cov;
                }
            }
            if (max_cov > 24) {
                uint8_t a = static_cast<uint8_t>((int(max_cov) * outline_a) / 255);
                BlendPixel(g_rr.bits[dy * g_rr.tex_w + dx], 12, 12, 16, a);
            }
        }
    }

    // Main foreground pass
    for (int my = 0; my < mh; ++my) {
        int dy = draw_y + my;
        if (dy < 0 || dy >= g_rr.tex_h) continue;
        for (int mx = 0; mx < mw; ++mx) {
            int dx = draw_x + mx;
            if (dx < 0 || dx >= g_rr.tex_w) continue;
            uint8_t cov = static_cast<uint8_t>((mbits[my * mw + mx] >> 8) & 0xFF);
            if (cov > 0) {
                uint8_t a = static_cast<uint8_t>((int(cov) * fa) / 255);
                BlendPixel(g_rr.bits[dy * g_rr.tex_w + dx], fr, fg, fb, a);
            }
        }
    }

    SelectObject(tmp_dc, old_mbmp);
    DeleteObject(mbmp);
    SelectObject(tmp_dc, old_font);
    DeleteObject(font);
    DeleteDC(tmp_dc);
}

void OnPresent(void* swapchain_ptr, void* device_ptr, void* context_ptr, int cw, int ch) {
    if (!g_enabled.load(std::memory_order_relaxed) || !swapchain_ptr || !device_ptr || !context_ptr || cw <= 0 || ch <= 0)
        return;

    ExpState s{};
    AcquireSRWLockShared(&g_state_lock);
    s = g_state;
    ReleaseSRWLockShared(&g_state_lock);

    const ULONGLONG now = GetTickCount64();
    const ULONGLONG timeout_ms = static_cast<ULONGLONG>(std::max(40, g_cfg.hud_timeout_ms));

    // Diagnostic snapshot hotkey (F9): log OnPresent state + widget/root raw bytes + vtable RVAs
    if (GetAsyncKeyState(VK_F9) & 1) {
        auto safe_readable = [](uintptr_t addr, size_t n) -> bool {
            if (!addr) return false;
            MEMORY_BASIC_INFORMATION mbi{};
            if (!VirtualQuery(reinterpret_cast<const void*>(addr), &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT) return false;
            return (addr + n) <= (reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize);
        };
        auto dump_u32 = [&](const char* tag, uintptr_t base_addr, size_t byte_len) {
            if (!safe_readable(base_addr, byte_len)) {
                char msg[128]{};
                std::snprintf(msg, sizeof(msg), "%s unreadable addr=%llX", tag, (unsigned long long)base_addr);
                LogInfo("SNAP", msg);
                return;
            }
            const uint32_t* dw = reinterpret_cast<const uint32_t*>(base_addr);
            size_t count = byte_len / 4;
            for (size_t i = 0; i < count; i += 8) {
                char line[256]{};
                int pos = std::snprintf(line, sizeof(line), "%s+0x%02zX:", tag, i * 4);
                size_t end = std::min(count, i + 8);
                for (size_t j = i; j < end; ++j) {
                    pos += std::snprintf(line + pos, sizeof(line) - pos, " %08X", dw[j]);
                }
                LogInfo("SNAP", line);
            }
        };

        char stline[256]{};
        const long long hud_age = s.last_hud_tick_ms ? static_cast<long long>(now - s.last_hud_tick_ms) : -1LL;
        std::snprintf(stline, sizeof(stline),
                      "STATE en=%d valid=%d hud_age=%lldms timeout=%llu req_flag=%d vis=%d f6c=%u ptr20=%llX widget=%llX base=%llX",
                      g_enabled.load(std::memory_order_relaxed) ? 1 : 0,
                      s.valid ? 1 : 0,
                      hud_age,
                      (unsigned long long)timeout_ms,
                      g_cfg.require_widget_flag,
                      s.widget_visible ? 1 : 0,
                      s.w_f6c,
                      (unsigned long long)s.w_ptr20,
                      (unsigned long long)s.last_widget,
                      (unsigned long long)g_base);
        LogInfo("SNAP", stline);

        if (s.last_widget) {
            const uintptr_t w = static_cast<uintptr_t>(s.last_widget);
            dump_u32("W", w, 0x80);
            if (safe_readable(w, 0x40)) {
                const uint64_t* ptrs = reinterpret_cast<const uint64_t*>(w);
                const int check_idx[] = {1, 2, 4}; // W[0x08]=root, W[0x10]=Adol_HP_Number, W[0x20]=Lv_Number
                for (int idx : check_idx) {
                    uintptr_t obj = static_cast<uintptr_t>(ptrs[idx]);
                    if (!safe_readable(obj, 0x90)) continue;
                    uint64_t vt = *reinterpret_cast<const uint64_t*>(obj);
                    long long vt_rva = (g_base && vt >= g_base) ? static_cast<long long>(vt - g_base) : -1LL;
                    char name[24]{};
                    std::memcpy(name, reinterpret_cast<const uint8_t*>(obj) + 0x78, 16);
                    for (int k = 0; k < 16; ++k) {
                        if (name[k] == 0) break;
                        if (static_cast<unsigned char>(name[k]) < 32 || static_cast<unsigned char>(name[k]) > 126) name[k] = '?';
                    }
                    char vline[192]{};
                    std::snprintf(vline, sizeof(vline), "VT W[0x%02X]=%llX vt=%llX rva=0x%llX name=\"%s\"",
                                  idx * 8, (unsigned long long)obj, (unsigned long long)vt,
                                  (unsigned long long)vt_rva, name);
                    LogInfo("SNAP", vline);
                }
                uintptr_t root_node = static_cast<uintptr_t>(ptrs[1]);
                if (root_node) {
                    dump_u32("ROOTN", root_node, 0x80);
                }
            }
        }
        LogInfo("SNAP", "--- snapshot done ---");
    }

    if (!s.valid) return;

    // Hot-reload config.ini every 500ms so position/font tweaks apply live without restarting.
    static ULONGLONG s_last_reload_ms = 0;
    if (now - s_last_reload_ms >= 500) {
        s_last_reload_ms = now;
        LoadConfig();
    }

    // Native HUD show/hide sync: hide if updater stopped OR player_hpbar "root" node alpha (W[0x08]+0x68) is 0.
    if (s.last_hud_tick_ms == 0 || (now - s.last_hud_tick_ms) > timeout_ms) {
        return;
    }
    const float eff_alpha = g_cfg.require_widget_flag ? std::max(0.0f, std::min(1.0f, s.root_alpha)) : 1.0f;
    if (g_cfg.require_widget_flag && (!s.widget_visible || eff_alpha <= 0.01f)) {
        return;
    }

    auto* sc  = static_cast<IDXGISwapChain*>(swapchain_ptr);
    auto* dev = static_cast<ID3D11Device*>(device_ptr);
    auto* ctx = static_cast<ID3D11DeviceContext*>(context_ptr);

    // Uniform scale anchored to 1920x1080 backbuffer pixels (immune to Windows DPI double-scaling)
    const float scale = std::max(0.5f, std::min(static_cast<float>(cw) / 1920.0f, static_cast<float>(ch) / 1080.0f));
    const int tex_w = std::max(240, static_cast<int>(std::lround(420.0f * scale)));
    const int tex_h = std::max(80,  static_cast<int>(std::lround(112.0f * scale)));

    if (!EnsureRenderRes(dev, tex_w, tex_h)) return;

    std::memset(g_rr.bits, 0, static_cast<size_t>(tex_w) * tex_h * 4);

    const int bar_w = static_cast<int>(std::lround(g_cfg.bar_width * scale));
    const int bar_h = std::max(2, static_cast<int>(std::lround(g_cfg.bar_height * scale)));
    const int bar_x = tex_w - bar_w - static_cast<int>(std::lround(12.0f * scale));
    const int bar_y = tex_h - bar_h - static_cast<int>(std::lround(10.0f * scale));

    // 1. EXP bar flash / catch-up glow on EXP gain
    if (g_cfg.show_bar_flash && s.flash_start_ms > 0) {
        ULONGLONG dt = now - s.flash_start_ms;
        if (dt < 750) {
            float t = static_cast<float>(dt) / 750.0f;
            float inv = 1.0f - t;
            uint8_t a = static_cast<uint8_t>(std::lround(210.0f * inv * inv * eff_alpha));
            int x0 = bar_x + static_cast<int>(std::lround(bar_w * std::min(s.flash_from_ratio, s.ratio)));
            int x1 = bar_x + static_cast<int>(std::lround(bar_w * s.ratio));
            if (x1 <= x0) x1 = std::min(bar_x + bar_w, x0 + static_cast<int>(6 * scale));
            FillRectAlpha(x0, bar_y - 1, x1 - x0, bar_h + 2, 255, 240, 140, a);
        }
    }

    // 2. Current / Next EXP readout right above EXP_Bar
    const int font_px = std::max(9, static_cast<int>(std::lround(g_cfg.font_size * scale)));
    wchar_t exp_buf[96]{};
    if (s.need_in_lv > 0) {
        swprintf_s(exp_buf, L"%lld / %lld", (long long)s.cur_in_lv, (long long)s.need_in_lv);
    } else {
        swprintf_s(exp_buf, L"MAX");
    }
    int tx = bar_x + static_cast<int>(std::lround(g_cfg.text_offset_x * scale));
    int ty = bar_y + static_cast<int>(std::lround(g_cfg.text_offset_y * scale));
    uint8_t base_a = static_cast<uint8_t>(std::lround(255.0f * eff_alpha));
    DrawOutlinedText(tx, ty, font_px, exp_buf, 255, 248, 220, base_a, false);

    // 3. Floating "+N EXP" gain animation (anchored to tx/ty so it always follows the EXP readout)
    if (g_cfg.show_gain_popup && s.gain_start_ms > 0 && s.gain_amount > 0) {
        ULONGLONG dt = now - s.gain_start_ms;
        if (dt < 1450) {
            float t = static_cast<float>(dt) / 1450.0f;
            float rise = (1.0f - (1.0f - t) * (1.0f - t)) * 28.0f * scale;
            float alpha_f = (t < 0.65f) ? 1.0f : (1.0f - (t - 0.65f) / 0.35f);
            uint8_t a = static_cast<uint8_t>(std::lround(255.0f * std::max(0.0f, std::min(1.0f, alpha_f)) * eff_alpha));
            wchar_t gain_buf[64]{};
            swprintf_s(gain_buf, L"+%lld EXP", (long long)s.gain_amount);
            DrawOutlinedText(tx, ty - static_cast<int>(std::lround(rise + 14.0f * scale)),
                             std::max(10, static_cast<int>(std::lround((g_cfg.font_size + 1) * scale))),
                             gain_buf, 255, 214, 72, a, false);
        }
    }

    // 4. "LEVEL UP!" flash banner (anchored to tx/ty so it always follows the EXP readout)
    if (g_cfg.show_level_up && s.levelup_start_ms > 0) {
        ULONGLONG dt = now - s.levelup_start_ms;
        if (dt < 2100) {
            float t = static_cast<float>(dt) / 2100.0f;
            float alpha_f = (t < 0.2f) ? (t / 0.2f) : ((t > 0.72f) ? (1.0f - (t - 0.72f) / 0.28f) : 1.0f);
            uint8_t a = static_cast<uint8_t>(std::lround(255.0f * std::max(0.0f, std::min(1.0f, alpha_f)) * eff_alpha));
            wchar_t lv_buf[64]{};
            swprintf_s(lv_buf, L"LEVEL UP!  Lv.%d", s.levelup_new_lv);
            DrawOutlinedText(tx, ty - static_cast<int>(std::lround(28.0f * scale)),
                             std::max(12, static_cast<int>(std::lround((g_cfg.font_size + 3) * scale))),
                             lv_buf, 255, 224, 96, a, false);
        }
    }

    // Upload ARGB buffer to GPU texture
    D3D11_MAPPED_SUBRESOURCE ms{};
    if (SUCCEEDED(ctx->Map(g_rr.tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        const uint8_t* src = reinterpret_cast<const uint8_t*>(g_rr.bits);
        uint8_t* dst = static_cast<uint8_t*>(ms.pData);
        const size_t row_bytes = static_cast<size_t>(tex_w) * 4;
        for (int y = 0; y < tex_h; ++y) {
            std::memcpy(dst + y * ms.RowPitch, src + y * row_bytes, row_bytes);
        }
        ctx->Unmap(g_rr.tex, 0);
    }

    // Destination quad aligned to bottom-right EXP_Bar
    const int dst_right  = cw - static_cast<int>(std::lround(g_cfg.bar_right_margin * scale)) + static_cast<int>(std::lround(12.0f * scale));
    const int dst_bottom = ch - static_cast<int>(std::lround(g_cfg.bar_bottom_margin * scale)) + static_cast<int>(std::lround(10.0f * scale));
    const float x0 = 2.0f * (static_cast<float>(dst_right - tex_w) / cw) - 1.0f;
    const float x1 = 2.0f * (static_cast<float>(dst_right) / cw) - 1.0f;
    const float y0 = 1.0f - 2.0f * (static_cast<float>(dst_bottom - tex_h) / ch);
    const float y1 = 1.0f - 2.0f * (static_cast<float>(dst_bottom) / ch);

    Vertex verts[6] = {
        {x0, y0, 0.0f, 0.0f}, {x1, y0, 1.0f, 0.0f}, {x0, y1, 0.0f, 1.0f},
        {x1, y0, 1.0f, 0.0f}, {x1, y1, 1.0f, 1.0f}, {x0, y1, 0.0f, 1.0f},
    };
    D3D11_MAPPED_SUBRESOURCE vms{};
    if (SUCCEEDED(ctx->Map(g_rr.vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &vms))) {
        std::memcpy(vms.pData, verts, sizeof(verts));
        ctx->Unmap(g_rr.vb, 0);
    }

    // Save D3D11 pipeline state minimally and draw
    ID3D11RenderTargetView* old_rtv = nullptr;
    ID3D11DepthStencilView* old_dsv = nullptr;
    ctx->OMGetRenderTargets(1, &old_rtv, &old_dsv);
    D3D11_VIEWPORT old_vp{};
    UINT num_vp = 1;
    ctx->RSGetViewports(&num_vp, &old_vp);
    ID3D11BlendState* old_bs = nullptr;
    FLOAT old_bf[4]{};
    UINT old_sm = 0;
    ctx->OMGetBlendState(&old_bs, old_bf, &old_sm);
    ID3D11DepthStencilState* old_ds = nullptr;
    UINT old_sref = 0;
    ctx->OMGetDepthStencilState(&old_ds, &old_sref);
    ID3D11RasterizerState* old_rs = nullptr;
    ctx->RSGetState(&old_rs);

    ID3D11Texture2D* back = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) && back) {
        if (SUCCEEDED(dev->CreateRenderTargetView(back, nullptr, &rtv)) && rtv) {
            D3D11_VIEWPORT vp{0, 0, static_cast<float>(cw), static_cast<float>(ch), 0.0f, 1.0f};
            ctx->RSSetViewports(1, &vp);
            ctx->OMSetRenderTargets(1, &rtv, nullptr);
            FLOAT bf[4]{0, 0, 0, 0};
            ctx->OMSetBlendState(g_rr.blend, bf, 0xFFFFFFFF);
            ctx->OMSetDepthStencilState(g_rr.ds, 0);
            ctx->RSSetState(g_rr.rast);
            UINT stride = sizeof(Vertex), offset = 0;
            ctx->IASetInputLayout(g_rr.il);
            ctx->IASetVertexBuffers(0, 1, &g_rr.vb, &stride, &offset);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader(g_rr.vs, nullptr, 0);
            ctx->PSSetShader(g_rr.ps, nullptr, 0);
            ctx->PSSetShaderResources(0, 1, &g_rr.srv);
            ctx->PSSetSamplers(0, 1, &g_rr.samp);
            ctx->Draw(6, 0);
            rtv->Release();
        }
        back->Release();
    }

    // Restore pipeline state
    ctx->OMSetRenderTargets(1, &old_rtv, old_dsv);
    if (num_vp > 0) ctx->RSSetViewports(1, &old_vp);
    ctx->OMSetBlendState(old_bs, old_bf, old_sm);
    ctx->OMSetDepthStencilState(old_ds, old_sref);
    ctx->RSSetState(old_rs);
    if (old_rtv) old_rtv->Release();
    if (old_dsv) old_dsv->Release();
    if (old_bs) old_bs->Release();
    if (old_ds) old_ds->Release();
    if (old_rs) old_rs->Release();
}

} // namespace

extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api) {
    if (!api) return 0;
    g_api = api;
    g_mod_dir = api->mod_dir ? api->mod_dir : "";
    g_enabled.store(api->initial_enabled != 0, std::memory_order_release);
    LoadConfig();

    if (!InstallHook()) {
        return 0;
    }
    InstallAddExpHook(); // temporary debug logger for enemy EXP verification
    if (api->api_version >= 2 && api->register_present_callback) {
        api->register_present_callback(api->mod_id, &OnPresent);
        LogInfo("PRESENT_OK", "Registered EXP HUD Present overlay callback.");
    } else {
        LogWarn("NO_PRESENT_API", "Host winmm.dll API version < 2; HUD overlay disabled.");
        return 0;
    }
    return 1;
}

extern "C" __declspec(dllexport) void YsXMod_OnToggle(int enabled) {
    g_enabled.store(enabled != 0, std::memory_order_release);
    if (enabled) LoadConfig();
    LogInfo("TOGGLE", enabled ? "EXP HUD enabled." : "EXP HUD disabled.");
}

extern "C" __declspec(dllexport) void YsXMod_Shutdown(void) {
    if (g_api && g_api->api_version >= 2 && g_api->register_present_callback) {
        g_api->register_present_callback(g_api->mod_id, nullptr);
    }
    RemoveAddExpHook();
    RemoveHook();
    ReleaseRenderRes();
    LogInfo("SHUTDOWN", "EXP HUD plugin shut down cleanly.");
}
