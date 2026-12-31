#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ysx_mod_plugin.h"
#include "ysx_plugin_util.h"
#include "ysx_ui_service.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#pragma comment(lib, "user32.lib")

namespace {

// Single unique AOB for the HUD EXP-bar update call site:
//   +0x00: E8 <rel32>  call GetLevelEntry
//   +0x4F: E8 <rel32>  call SetExpBarRatio
//   +0x54: 48 8B 8F 40 01 02 00  (return address g_hud_exp_ret)
constexpr const char* kExpHudCallSitePattern =
    "E8 ? ? ? ? "
    "66 0F 73 DE 0C 41 0F 28 C8 66 0F 7E F1 0F 10 50 20 "
    "66 0F 73 DA 0C 66 0F 7E D0 41 0F 28 D3 66 0F 6E C1 "
    "0F 5B C0 2B C1 F3 0F 5C F8 66 0F 6E C0 0F 5B C0 "
    "F3 0F 5F CF F3 0F 5E C8 F3 0F 5D D1 EB 04 41 0F 28 D0 "
    "0F 28 CA 49 8B CD "
    "E8 ? ? ? ? "
    "48 8B 8F 40 01 02 00";

// Exact 14-byte prologue of SetExpBarRatio:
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
const YsXUiServiceV1* g_ui = nullptr;
std::string g_mod_dir;
uintptr_t g_base = 0;
uint8_t* g_hook_target = nullptr;
uintptr_t g_hud_exp_ret = 0;
uint8_t* g_trampoline = nullptr;
GetLevelEntryFn g_get_level_entry = nullptr;
bool g_hook_installed = false;

std::atomic<bool> g_enabled{true};

// Configurable layout (normalized to 1920x1080 reference, scaled by 16:9 safe frame)
struct HudConfig {
    // Bottom-right EXP_Bar position on 1920x1080
    int bar_right_margin = 230;
    int bar_bottom_margin = 560;
    int bar_width = 160;
    int bar_height = 4;
    int text_offset_x = 0;
    int text_offset_y = -14; // above EXP_Bar
    int font_size = 10;
    int aspect_safe_16_9 = 1; // 1 = anchor to centered 16:9 HUD safe frame (fixes 21:9 & 16:10 drift)
    float ui_scale = 1.0f;    // optional multiplier on top of resolution scale (0.5 .. 2.0)
    float pos_x_ratio = -1.0f; // optional 0..1 horizontal anchor override (-1 = use bar_right_margin)
    float pos_y_ratio = -1.0f; // optional 0..1 vertical anchor override (-1 = use bar_bottom_margin)
    int hud_timeout_ms = 140;        // hide when player_hpbar stops updating
    int exp_baseline_stale_ms = 2000; // reset EXP gain baseline after HUD gap > this ms (separate from hide timeout)
    int require_widget_flag = 1;
    int show_gain_popup = 1;
    int show_bar_flash = 1;
    int show_level_up = 1;
};
SRWLOCK g_cfg_lock = SRWLOCK_INIT;
HudConfig g_cfg;

HudConfig GetConfigSnapshot() {
    AcquireSRWLockShared(&g_cfg_lock);
    HudConfig copy = g_cfg;
    ReleaseSRWLockShared(&g_cfg_lock);
    return copy;
}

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

    // Animation state (timestamps in GetTickCount64 ms)
    ULONGLONG last_hud_tick_ms = 0;
    ULONGLONG gain_start_ms = 0;
    int64_t gain_amount = 0;
    ULONGLONG flash_start_ms = 0;
    float flash_from_ratio = 0.0f;
    ULONGLONG levelup_start_ms = 0;
    int32_t levelup_new_lv = 0;
    uint32_t w_f6c = 0;
    uint64_t w_ptr20 = 0;
    float root_alpha = 0.0f;
    bool widget_visible = false;
};
ExpState g_state;

using ysx_util::Utf8ToWide;

float ReadIniFloatW(const wchar_t* sec, const wchar_t* key, float def_val, const wchar_t* path) {
    wchar_t buf[64]{};
    DWORD n = GetPrivateProfileStringW(sec, key, L"", buf, static_cast<DWORD>(std::size(buf)), path);
    if (n == 0) return def_val;
    wchar_t* endp = nullptr;
    float v = std::wcstof(buf, &endp);
    return (endp != buf && std::isfinite(v)) ? v : def_val;
}

void LogInfo(const char* code, const char* msg) {
    if (g_api && g_api->log_info) g_api->log_info("EXP_HUD", code, msg);
}

void LogWarn(const char* code, const char* msg) {
    if (g_api && g_api->log_warn) g_api->log_warn("EXP_HUD", code, msg);
}

void LoadConfig() {
    if (g_mod_dir.empty()) return;
    std::wstring wpath = Utf8ToWide(g_mod_dir + "config.ini");
    if (wpath.empty()) return;
    const wchar_t* wp = wpath.c_str();
    HudConfig next{};
    next.bar_right_margin      = GetPrivateProfileIntW(L"Layout", L"bar_right_margin",      next.bar_right_margin,      wp);
    next.bar_bottom_margin     = GetPrivateProfileIntW(L"Layout", L"bar_bottom_margin",     next.bar_bottom_margin,     wp);
    next.bar_width             = GetPrivateProfileIntW(L"Layout", L"bar_width",             next.bar_width,             wp);
    next.bar_height            = GetPrivateProfileIntW(L"Layout", L"bar_height",            next.bar_height,            wp);
    next.text_offset_x         = GetPrivateProfileIntW(L"Layout", L"text_offset_x",         next.text_offset_x,         wp);
    next.text_offset_y         = GetPrivateProfileIntW(L"Layout", L"text_offset_y",         next.text_offset_y,         wp);
    next.font_size             = GetPrivateProfileIntW(L"Layout", L"font_size",             next.font_size,             wp);
    next.aspect_safe_16_9      = GetPrivateProfileIntW(L"Layout", L"aspect_safe_16_9",      next.aspect_safe_16_9,      wp);
    next.ui_scale              = ReadIniFloatW(L"Layout", L"ui_scale",    next.ui_scale,    wp);
    next.pos_x_ratio           = ReadIniFloatW(L"Layout", L"pos_x_ratio", next.pos_x_ratio, wp);
    next.pos_y_ratio           = ReadIniFloatW(L"Layout", L"pos_y_ratio", next.pos_y_ratio, wp);
    next.hud_timeout_ms        = GetPrivateProfileIntW(L"Sync",   L"hud_timeout_ms",        next.hud_timeout_ms,        wp);
    next.exp_baseline_stale_ms = GetPrivateProfileIntW(L"Sync",   L"exp_baseline_stale_ms", next.exp_baseline_stale_ms, wp);
    if (next.exp_baseline_stale_ms < 100) next.exp_baseline_stale_ms = 100;
    if (next.exp_baseline_stale_ms > 60000) next.exp_baseline_stale_ms = 60000;
    next.require_widget_flag   = GetPrivateProfileIntW(L"Sync",   L"require_widget_flag",   next.require_widget_flag,   wp);
    next.show_gain_popup       = GetPrivateProfileIntW(L"Anim",   L"show_gain_popup",       next.show_gain_popup,       wp);
    next.show_bar_flash        = GetPrivateProfileIntW(L"Anim",   L"show_bar_flash",        next.show_bar_flash,        wp);
    next.show_level_up         = GetPrivateProfileIntW(L"Anim",   L"show_level_up",         next.show_level_up,         wp);
    AcquireSRWLockExclusive(&g_cfg_lock);
    g_cfg = next;
    ReleaseSRWLockExclusive(&g_cfg_lock);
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

static bool SafeReadWidgetFlags(void* widget, uint64_t* ptr00, uint32_t* f6c, uint64_t* ptr20,
                                bool* layout_vis, float* hud_alpha) {
    if (!widget) return false;
    __try {
        const uint8_t* w = static_cast<const uint8_t*>(widget);
        const uint8_t* layout    = *reinterpret_cast<const uint8_t* const*>(w + 0x00);
        const uint8_t* root_node = *reinterpret_cast<const uint8_t* const*>(w + 0x08);
        *ptr00 = reinterpret_cast<uint64_t>(layout);
        *ptr20 = *reinterpret_cast<const uint64_t*>(w + 0x20);
        *f6c   = *reinterpret_cast<const uint32_t*>(w + 0x6C);
        const bool lvis = layout && (*reinterpret_cast<const uint8_t*>(layout + 0xD9) != 0);
        *layout_vis = lvis;
        if (!lvis || !root_node) {
            *hud_alpha = 0.0f;
            return true;
        }
        const float r68  = *reinterpret_cast<const float*>(root_node + 0x68);
        const float r230 = *reinterpret_cast<const float*>(root_node + 0x230);
        float alpha = (r68 >= 0.0f && r68 <= 1.0f ? r68 : 0.0f) *
                      (r230 >= 0.0f && r230 <= 1.0f ? r230 : 0.0f);
        // player_hpbar FadeIn/FadeOut animate /root/NullRoot (root's single child) at Node+0x230.
        const uint8_t* const* children = *reinterpret_cast<const uint8_t* const* const*>(root_node + 0x258);
        const uint64_t child_cnt       = *reinterpret_cast<const uint64_t*>(root_node + 0x260);
        if (children && child_cnt >= 1 && child_cnt <= 64 && children[0]) {
            const float na = *reinterpret_cast<const float*>(children[0] + 0x230);
            alpha *= (na >= 0.0f && na <= 1.0f) ? na : 0.0f;
        }
        *hud_alpha = alpha;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

float QueryScreenFadeAlpha() {
    if (g_ui &&
        g_ui->struct_size >= offsetof(YsXUiServiceV1, get_screen_fade_alpha) + sizeof(g_ui->get_screen_fade_alpha) &&
        g_ui->get_screen_fade_alpha) {
        return g_ui->get_screen_fade_alpha();
    }
    return 0.0f;
}

void OnSetExpBarRatio(void* widget, float ratio, void* status_rsi, uintptr_t ret_addr) {
    if (ret_addr != g_hud_exp_ret) {
        return; // Ignore non-HUD reset/init callers
    }

    const ULONGLONG now = GetTickCount64();

    if (!g_enabled.load(std::memory_order_relaxed)) {
        AcquireSRWLockExclusive(&g_state_lock);
        g_state.valid = false;
        g_state.widget_visible = false;
        g_state.gain_amount = 0;
        g_state.gain_start_ms = 0;
        g_state.flash_start_ms = 0;
        g_state.levelup_start_ms = 0;
        ReleaseSRWLockExclusive(&g_state_lock);
        return;
    }

    uint64_t ptr00 = 0, ptr20 = 0;
    uint32_t f6c = 0;
    bool layout_vis = false;
    float root_alpha = 0.0f;
    bool w_ok = SafeReadWidgetFlags(widget, &ptr00, &f6c, &ptr20, &layout_vis, &root_alpha);
    const float screen_fade = QueryScreenFadeAlpha();

    uint32_t char_id = 0, prev_thr = 0, next_thr = 0;
    int32_t lv = 0;
    int64_t total_exp = 0;
    bool ok = SafeReadExpInfo(status_rsi, g_get_level_entry, &char_id, &lv, &total_exp, &prev_thr, &next_thr);

    const HudConfig cfg_snap = GetConfigSnapshot();
    AcquireSRWLockExclusive(&g_state_lock);
    const ULONGLONG prev_tick = g_state.last_hud_tick_ms;
    const bool was_stale = (prev_tick == 0) ||
                           (now - prev_tick > static_cast<ULONGLONG>(cfg_snap.exp_baseline_stale_ms));
    g_state.last_hud_tick_ms = now;

    const bool prev_vis = g_state.widget_visible;
    const bool not_title = (f6c >= 4); // verified live: title=3, in-game=7/8
    const bool now_vis  = w_ok && layout_vis && (ptr20 != 0) && not_title &&
                          (root_alpha > 0.01f) && (screen_fade < 0.99f);

    if (w_ok) {
        g_state.w_f6c = f6c;
        g_state.w_ptr20 = ptr20;
        g_state.root_alpha = root_alpha;
        g_state.widget_visible = now_vis;
    } else {
        g_state.root_alpha = 0.0f;
        g_state.widget_visible = false;
    }

    if (ok) {
        const float clamped = std::max(0.0f, std::min(1.0f, ratio));
        const int64_t cur_in_lv  = std::max<int64_t>(0, total_exp - static_cast<int64_t>(prev_thr));
        const int64_t need_in_lv = std::max<int64_t>(0, static_cast<int64_t>(next_thr) - static_cast<int64_t>(prev_thr));

        const bool char_changed = g_state.valid && (g_state.char_id != char_id);
        if (char_changed || was_stale || !prev_vis) {
            // Clear stale animations on character swap, save load, or HUD re-entry.
            g_state.gain_amount = 0;
            g_state.gain_start_ms = 0;
            g_state.flash_start_ms = 0;
            g_state.levelup_start_ms = 0;
        }

        // Only trigger EXP gain / LEVEL UP animations while already stably visible in-game (no fake popup on save load)
        if (g_state.valid && !was_stale && prev_vis && now_vis && g_state.char_id == char_id) {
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
    if (!g_base || !g_api || !g_api->scan_text || !g_api->alloc_near_exec) return false;

    size_t match_count = 0;
    const uintptr_t call_site = g_api->scan_text("ExpHud_CallSite", kExpHudCallSitePattern, &match_count);
    if (!call_site || match_count != 1) {
        char msg[160]{};
        std::snprintf(msg, sizeof(msg), "ExpHud_CallSite AOB scan failed (matches=%zu).", match_count);
        LogWarn("AOB_FAIL", msg);
        return false;
    }

    g_get_level_entry = reinterpret_cast<GetLevelEntryFn>(ysx_util::ResolveRip(call_site + 5));
    g_hook_target     = reinterpret_cast<uint8_t*>(ysx_util::ResolveRip(call_site + 0x54));
    g_hud_exp_ret     = call_site + 0x54;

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

    ysx_patch::TightenExecPage(g_trampoline, static_cast<SIZE_T>(p - g_trampoline));

    if (YsXCanClaimPatch(g_api) &&
        !g_api->claim_code_patch(g_api->mod_id, reinterpret_cast<uintptr_t>(g_hook_target), 14, "exp_hud.SetExpBarRatio")) {
        LogWarn("PATCH_CONFLICT", "SetExpBarRatio range already claimed by another MOD.");
        return false;
    }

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

    char hmsg[192]{};
    std::snprintf(hmsg, sizeof(hmsg),
                  "Hooked SetExpBarRatio via AOB (set=0x%llX get=0x%llX ret=0x%llX).",
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(g_hook_target) - g_base),
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(g_get_level_entry) - g_base),
                  static_cast<unsigned long long>(g_hud_exp_ret - g_base));
    LogInfo("HOOK_OK", hmsg);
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

// ---------- HUD Rendering Delegated to core_ui (ysx.ui v1) ----------
uint32_t g_hud_layer_id = 0;
YsXUiSurface* g_surface = nullptr;
int g_surf_w = 0;
int g_surf_h = 0;

void OnRenderHudLayer(const YsXUiRenderContext* ctx, void*) {
    if (!g_enabled.load(std::memory_order_relaxed) || !g_ui || !ctx || ctx->screen_width <= 0 || ctx->screen_height <= 0)
        return;

    ExpState s{};
    AcquireSRWLockShared(&g_state_lock);
    s = g_state;
    ReleaseSRWLockShared(&g_state_lock);

    const ULONGLONG now = GetTickCount64();
    if (!s.valid) return;

    // Hot-reload config.ini only when file write time changes (checked every 500ms).
    static ULONGLONG s_last_stat_ms = 0;
    static FILETIME s_last_ini_ft{};
    static bool s_ini_ft_valid = false;
    bool cfg_changed = false;
    if (now - s_last_stat_ms >= 500) {
        s_last_stat_ms = now;
        if (!g_mod_dir.empty()) {
            const std::wstring w_ini = Utf8ToWide(g_mod_dir + "config.ini");
            WIN32_FILE_ATTRIBUTE_DATA fad{};
            if (!w_ini.empty() && GetFileAttributesExW(w_ini.c_str(), GetFileExInfoStandard, &fad)) {
                if (!s_ini_ft_valid ||
                    fad.ftLastWriteTime.dwLowDateTime != s_last_ini_ft.dwLowDateTime ||
                    fad.ftLastWriteTime.dwHighDateTime != s_last_ini_ft.dwHighDateTime) {
                    s_last_ini_ft = fad.ftLastWriteTime;
                    s_ini_ft_valid = true;
                    LoadConfig();
                    cfg_changed = true;
                }
            }
        }
    }

    const HudConfig cfg = GetConfigSnapshot();
    const ULONGLONG timeout_ms = static_cast<ULONGLONG>(std::max(40, cfg.hud_timeout_ms));
    if (s.last_hud_tick_ms == 0 || (now - s.last_hud_tick_ms) > timeout_ms) return;
    const float fade_vis = std::max(0.0f, std::min(1.0f, 1.0f - QueryScreenFadeAlpha()));
    const float eff_alpha = cfg.require_widget_flag
        ? std::max(0.0f, std::min(1.0f, s.root_alpha * fade_vis))
        : 1.0f;
    if (cfg.require_widget_flag && (!s.widget_visible || eff_alpha <= 0.01f)) return;

    const int cw = ctx->screen_width;
    const int ch = ctx->screen_height;
    const float user_scale = std::max(0.5f, std::min(2.0f, cfg.ui_scale));
    const float scale = std::max(0.5f, std::min(static_cast<float>(cw) / 1920.0f, static_cast<float>(ch) / 1080.0f)) * user_scale;
    const int tex_w = std::max(240, static_cast<int>(std::lround(420.0f * scale)));
    const int tex_h = std::max(80,  static_cast<int>(std::lround(112.0f * scale)));

    bool size_changed = false;
    if (!g_surface) {
        g_surface = g_ui->create_surface(tex_w, tex_h);
        if (!g_surface) return;
        g_surf_w = tex_w;
        g_surf_h = tex_h;
        size_changed = true;
    } else if (g_surf_w != tex_w || g_surf_h != tex_h) {
        if (!g_ui->resize_surface(g_surface, tex_w, tex_h)) return;
        g_surf_w = tex_w;
        g_surf_h = tex_h;
        size_changed = true;
    }

    const bool flash_active = (cfg.show_bar_flash && s.flash_start_ms > 0 && (now - s.flash_start_ms) < 750);
    const bool gain_active  = (cfg.show_gain_popup && s.gain_start_ms > 0 && s.gain_amount > 0 && (now - s.gain_start_ms) < 1450);
    const bool lvup_active  = (cfg.show_level_up && s.levelup_start_ms > 0 && (now - s.levelup_start_ms) < 2100);
    const bool any_anim     = flash_active || gain_active || lvup_active;
    const uint8_t base_a    = static_cast<uint8_t>(std::lround(255.0f * eff_alpha));

    struct TexCacheKey {
        bool valid = false;
        int64_t cur_in_lv = -1;
        int64_t need_in_lv = -1;
        uint8_t base_a = 0;
        int tex_w = 0;
        int tex_h = 0;
        int bar_w = 0;
        int bar_h = 0;
        int text_ox = 0;
        int text_oy = 0;
        int font_size = 0;
        bool last_had_anim = false;
    };
    static TexCacheKey s_tex_key{};

    const bool tex_dirty =
        size_changed || cfg_changed || any_anim || s_tex_key.last_had_anim ||
        !s_tex_key.valid ||
        s_tex_key.cur_in_lv  != s.cur_in_lv ||
        s_tex_key.need_in_lv != s.need_in_lv ||
        s_tex_key.base_a     != base_a ||
        s_tex_key.tex_w      != tex_w ||
        s_tex_key.tex_h      != tex_h ||
        s_tex_key.bar_w      != cfg.bar_width ||
        s_tex_key.bar_h      != cfg.bar_height ||
        s_tex_key.text_ox    != cfg.text_offset_x ||
        s_tex_key.text_oy    != cfg.text_offset_y ||
        s_tex_key.font_size  != cfg.font_size;

    if (tex_dirty) {
        g_ui->surface_clear(g_surface);

        const int bar_w = static_cast<int>(std::lround(cfg.bar_width * scale));
        const int bar_h = std::max(2, static_cast<int>(std::lround(cfg.bar_height * scale)));
        const int bar_x = tex_w - bar_w - static_cast<int>(std::lround(12.0f * scale));
        const int bar_y = tex_h - bar_h - static_cast<int>(std::lround(10.0f * scale));

        if (flash_active) {
            const ULONGLONG dt = now - s.flash_start_ms;
            const float t = static_cast<float>(dt) / 750.0f;
            const float inv = 1.0f - t;
            const uint8_t a = static_cast<uint8_t>(std::lround(210.0f * inv * inv * eff_alpha));
            const int x0 = bar_x + static_cast<int>(std::lround(bar_w * std::min(s.flash_from_ratio, s.ratio)));
            int x1 = bar_x + static_cast<int>(std::lround(bar_w * s.ratio));
            if (x1 <= x0) x1 = std::min(bar_x + bar_w, x0 + static_cast<int>(6 * scale));
            g_ui->surface_fill_rect(g_surface, x0, bar_y - 1, x1 - x0, bar_h + 2, 255, 240, 140, a);
        }

        const int font_px = std::max(9, static_cast<int>(std::lround(cfg.font_size * scale)));
        wchar_t exp_buf[96]{};
        if (s.need_in_lv > 0) {
            swprintf_s(exp_buf, L"%lld / %lld", (long long)s.cur_in_lv, (long long)s.need_in_lv);
        } else {
            swprintf_s(exp_buf, L"MAX");
        }
        const int tx = bar_x + static_cast<int>(std::lround(cfg.text_offset_x * scale));
        const int ty = bar_y + static_cast<int>(std::lround(cfg.text_offset_y * scale));
        g_ui->surface_draw_outlined_text(g_surface, tx, ty, font_px, exp_buf, 255, 248, 220, base_a, 0);

        if (gain_active) {
            const ULONGLONG dt = now - s.gain_start_ms;
            const float t = static_cast<float>(dt) / 1450.0f;
            const float rise = (1.0f - (1.0f - t) * (1.0f - t)) * 28.0f * scale;
            const float alpha_f = (t < 0.65f) ? 1.0f : (1.0f - (t - 0.65f) / 0.35f);
            const uint8_t a = static_cast<uint8_t>(std::lround(255.0f * std::max(0.0f, std::min(1.0f, alpha_f)) * eff_alpha));
            wchar_t gain_buf[64]{};
            swprintf_s(gain_buf, L"+%lld EXP", (long long)s.gain_amount);
            g_ui->surface_draw_outlined_text(g_surface, tx, ty - static_cast<int>(std::lround(rise + 14.0f * scale)),
                                             std::max(10, static_cast<int>(std::lround((cfg.font_size + 1) * scale))),
                                             gain_buf, 255, 214, 72, a, 0);
        }

        if (lvup_active) {
            const ULONGLONG dt = now - s.levelup_start_ms;
            const float t = static_cast<float>(dt) / 2100.0f;
            const float alpha_f = (t < 0.2f) ? (t / 0.2f) : ((t > 0.72f) ? (1.0f - (t - 0.72f) / 0.28f) : 1.0f);
            const uint8_t a = static_cast<uint8_t>(std::lround(255.0f * std::max(0.0f, std::min(1.0f, alpha_f)) * eff_alpha));
            wchar_t lv_buf[64]{};
            swprintf_s(lv_buf, L"LEVEL UP!  Lv.%d", s.levelup_new_lv);
            g_ui->surface_draw_outlined_text(g_surface, tx, ty - static_cast<int>(std::lround(28.0f * scale)),
                                             std::max(12, static_cast<int>(std::lround((cfg.font_size + 3) * scale))),
                                             lv_buf, 255, 224, 96, a, 0);
        }

        s_tex_key = {true, s.cur_in_lv, s.need_in_lv, base_a, tex_w, tex_h,
                     cfg.bar_width, cfg.bar_height, cfg.text_offset_x, cfg.text_offset_y,
                     cfg.font_size, any_anim};
    }

    const int safe_left   = cfg.aspect_safe_16_9 ? ctx->safe_left : 0;
    const int safe_top    = cfg.aspect_safe_16_9 ? ctx->safe_top : 0;
    const int safe_w      = cfg.aspect_safe_16_9 ? ctx->safe_width : cw;
    const int safe_h      = cfg.aspect_safe_16_9 ? ctx->safe_height : ch;
    const int safe_right  = safe_left + safe_w;
    const int safe_bottom = safe_top + safe_h;

    int dst_right = 0;
    int dst_bottom = 0;
    if (cfg.pos_x_ratio >= 0.0f && cfg.pos_x_ratio <= 1.0f) {
        dst_right = safe_left + static_cast<int>(std::lround(safe_w * cfg.pos_x_ratio)) + static_cast<int>(std::lround(12.0f * scale));
    } else {
        dst_right = safe_right - static_cast<int>(std::lround(cfg.bar_right_margin * scale)) + static_cast<int>(std::lround(12.0f * scale));
    }
    if (cfg.pos_y_ratio >= 0.0f && cfg.pos_y_ratio <= 1.0f) {
        dst_bottom = safe_top + static_cast<int>(std::lround(safe_h * cfg.pos_y_ratio)) + static_cast<int>(std::lround(10.0f * scale));
    } else {
        dst_bottom = safe_bottom - static_cast<int>(std::lround(cfg.bar_bottom_margin * scale)) + static_cast<int>(std::lround(10.0f * scale));
    }

    g_ui->surface_present(ctx, g_surface,
                          static_cast<float>(dst_right - tex_w),
                          static_cast<float>(dst_bottom - tex_h),
                          static_cast<float>(dst_right),
                          static_cast<float>(dst_bottom),
                          tex_dirty ? 1 : 0);
}

} // namespace

extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api) {
    if (!api) return 0;
    g_api = api;
    g_mod_dir = api->mod_dir ? api->mod_dir : "";
    g_enabled.store(api->initial_enabled != 0, std::memory_order_release);

    g_ui = ysx_util::GetService<YsXUiServiceV1>(api, YSX_UI_SERVICE_NAME, 1u);
    if (!g_ui || !g_ui->register_hud_layer || !g_ui->create_surface || !g_ui->surface_present) {
        LogWarn("NO_CORE_UI", "Required service 'ysx.ui' v1 (core_ui) is not loaded.");
        ysx_util::ReportStatus(api, YSX_MOD_STATUS_FAILED, "缺少 core_ui");
        return 0;
    }

    LoadConfig();
    if (!InstallHook()) {
        ysx_util::ReportStatus(api, YSX_MOD_STATUS_FAILED, "Hook失败");
        return 0;
    }

    YsXUiHudLayerDesc layer{};
    layer.struct_size = sizeof(layer);
    layer.mod_id      = api->mod_id;
    layer.z_order     = 100;
    layer.on_render   = &OnRenderHudLayer;
    layer.user_data   = nullptr;
    g_hud_layer_id = g_ui->register_hud_layer(&layer);
    if (!g_hud_layer_id) {
        RemoveHook();
        LogWarn("LAYER_FAIL", "Failed to register EXP HUD layer with core_ui.");
        return 0;
    }

    LogInfo("UI_SVC_OK", "Registered EXP HUD layer via core_ui (ysx.ui v1).");
    return 1;
}

extern "C" __declspec(dllexport) void YsXMod_OnToggle(int enabled) {
    g_enabled.store(enabled != 0, std::memory_order_release);
    if (enabled) {
        LoadConfig();
    } else {
        AcquireSRWLockExclusive(&g_state_lock);
        g_state.valid = false;
        g_state.last_hud_tick_ms = 0;
        g_state.widget_visible = false;
        g_state.root_alpha = 0.0f;
        g_state.gain_amount = 0;
        g_state.gain_start_ms = 0;
        g_state.flash_start_ms = 0;
        g_state.levelup_start_ms = 0;
        ReleaseSRWLockExclusive(&g_state_lock);
    }
    LogInfo("TOGGLE", enabled ? "EXP HUD enabled." : "EXP HUD disabled.");
}

extern "C" __declspec(dllexport) void YsXMod_Shutdown(void) {
    if (g_ui) {
        if (g_hud_layer_id && g_ui->unregister_hud_layer) {
            g_ui->unregister_hud_layer(g_hud_layer_id);
            g_hud_layer_id = 0;
        }
        if (g_surface && g_ui->destroy_surface) {
            g_ui->destroy_surface(g_surface);
            g_surface = nullptr;
        }
    }
    RemoveHook();
    LogInfo("SHUTDOWN", "EXP HUD plugin shut down cleanly.");
}
