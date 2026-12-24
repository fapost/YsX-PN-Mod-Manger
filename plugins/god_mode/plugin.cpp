#include "ysx_mod_plugin.h"
#include "ysx_patch_transaction.h"
#include "ysx_system_service.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace {

alignas(4) volatile uint32_t g_god_mode_flag = 0;
std::atomic<uint32_t> g_user_enabled{0};
std::atomic<bool> g_addhp_installed{false};
std::atomic<bool> g_recvdmg_installed{false};
std::atomic<bool> g_dot_installed{false};
const YsXModHostAPI* g_api = nullptr;
const YsXSystemV1* g_sys = nullptr;
uint32_t g_sys_handle = 0;

void RefreshEffectiveFlag() {
    const bool user_on = g_user_enabled.load(std::memory_order_acquire) != 0;
    if (!user_on) {
        g_god_mode_flag = 0u;
        return;
    }
    if (g_sys && g_sys_handle &&
        g_sys->size >= offsetof(YsXSystemV1, check_ability) + sizeof(g_sys->check_ability) &&
        g_sys->check_ability) {
        g_god_mode_flag = g_sys->check_ability(g_sys_handle) ? 1u : 0u;
    } else {
        g_god_mode_flag = 1u;
    }
}

void OnPresent(void*, void*, void*, int, int) {
    RefreshEffectiveFlag();
}

bool PatchJump(uintptr_t hook_addr, const uint8_t* expected, size_t len, uint8_t* stub,
               const std::vector<uint8_t>& code) {
    if (len < 5) return false;
    if (g_api && g_api->claim_code_patch &&
        !g_api->claim_code_patch(g_api->mod_id, hook_addr, len, "god_mode.PatchJump")) {
        return false;
    }
    if (std::memcmp(reinterpret_cast<const void*>(hook_addr), expected, len) != 0) return false;

    const int64_t rel = static_cast<int64_t>(reinterpret_cast<uintptr_t>(stub)) -
                        static_cast<int64_t>(hook_addr + 5);
    if (rel < INT32_MIN || rel > INT32_MAX) return false;

    std::memcpy(stub, code.data(), code.size());
    ysx_patch::TightenExecPage(stub, 4096);

    DWORD old_prot = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(hook_addr), len, PAGE_EXECUTE_READWRITE, &old_prot)) {
        return false;
    }

    std::vector<uint8_t> patch(len, 0x90);
    patch[0] = 0xE9;
    const int32_t rel32 = static_cast<int32_t>(rel);
    std::memcpy(patch.data() + 1, &rel32, 4);
    std::memcpy(reinterpret_cast<void*>(hook_addr), patch.data(), len);

    DWORD dummy = 0;
    VirtualProtect(reinterpret_cast<void*>(hook_addr), len, old_prot, &dummy);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(hook_addr), len);
    return true;
}

// 1. 底层总闸: CStatus::AddHp(CStatus* rcx, float delta_xmm1, CBasicChara* owner_r8)
bool InstallAddHpHook(const YsXModHostAPI* api) {
    if (g_addhp_installed.load()) return true;
    const char* kPat =
        "48 89 5C 24 10 57 48 83 EC 60 0F 29 7C 24 40 49 8B D8 44 0F 29 44 24 30 "
        "45 0F 57 C0 0F 28 F9 48 8B F9 4D 85 C0 74 ? 41 80 B8 90 16 00 00 00";
    size_t match_count = 0;
    const uintptr_t hook_addr = api->scan_text("GodMode_AddHp", kPat, &match_count);
    if (!hook_addr || match_count != 1) {
        if (api->log_warn) api->log_warn("GODMODE", "AOB_SKIP_ADDHP", "AddHp pattern not unique.");
        return false;
    }

    uint8_t* stub = static_cast<uint8_t*>(api->alloc_near_exec(hook_addr, 4096));
    if (!stub) return false;

    std::vector<uint8_t> code;
    auto emit = [&](std::initializer_list<uint8_t> b) { code.insert(code.end(), b); };
    auto emit_u64 = [&](uint64_t v) {
        for (int i = 0; i < 8; ++i) code.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    };
    std::vector<size_t> skip_patches;
    auto emit_jcc_skip = [&](uint8_t op) {
        code.push_back(op);
        skip_patches.push_back(code.size());
        code.push_back(0x00);
    };

    emit({0x9C, 0x50}); // pushfq; push rax
    emit({0x48, 0xB8}); emit_u64(reinterpret_cast<uintptr_t>(&g_god_mode_flag));
    emit({0x83, 0x38, 0x00}); emit_jcc_skip(0x74);             // if (flag == 0) skip
    emit({0x4D, 0x85, 0xC0}); emit_jcc_skip(0x74);             // if (r8 == nullptr) skip
    emit({0x41, 0x80, 0xB8, 0x90, 0x16, 0x00, 0x00, 0x00});    // cmp byte ptr [r8+0x1690], 0
    emit_jcc_skip(0x75);                                       // if (team != 0) skip
    emit({0x66, 0x0F, 0x7E, 0xC8});                            // movd eax, xmm1
    emit({0x85, 0xC0}); emit_jcc_skip(0x79);                   // if (delta >= +0.0f) skip (允许回血)
    emit({0x0F, 0x57, 0xC9});                                  // xorps xmm1, xmm1 (扣血归零)

    const size_t skip_pos = code.size();
    for (size_t off : skip_patches) code[off] = static_cast<uint8_t>(skip_pos - (off + 1));

    emit({0x58, 0x9D});                                        // pop rax; popfq
    emit({0x48, 0x89, 0x5C, 0x24, 0x10});                      // orig: mov [rsp+10h], rbx
    emit({0xFF, 0x25, 0x00, 0x00, 0x00, 0x00}); emit_u64(hook_addr + 5);

    const uint8_t expected[5] = {0x48, 0x89, 0x5C, 0x24, 0x10};
    if (!PatchJump(hook_addr, expected, sizeof(expected), stub, code)) return false;

    g_addhp_installed.store(true);
    if (api->log_info) {
        char msg[160]{};
        std::snprintf(msg, sizeof(msg), "Installed GodMode AddHp hook @ 0x%llX (flag=%u)",
                      static_cast<unsigned long long>(hook_addr), g_god_mode_flag);
        api->log_info("GODMODE", "OK_ADDHP", msg);
    }
    return true;
}

// 2. 普攻/技能伤害飘字归零 (紧跟 one_hit_999999 之后 0x14023875D，零冲突)
bool InstallRecvDmgHook(const YsXModHostAPI* api) {
    if (g_recvdmg_installed.load()) return true;
    const char* kPat =
        "45 0F 5B D2 48 85 DB 0F 84 ? ? ? ? 48 8B 03 48 8B CB FF 90 80 02 00 00 "
        "84 C0 0F 84 ? ? ? ? 48 8B 0D ? ? ? ? 8B 93 90 07 00 00";
    size_t match_count = 0;
    const uintptr_t hook_addr = api->scan_text("GodMode_RecvDmg", kPat, &match_count);
    if (!hook_addr || match_count != 1) {
        if (api->log_warn) api->log_warn("GODMODE", "AOB_SKIP_RECV", "RecvDmg pattern not unique.");
        return false;
    }

    uint8_t* stub = static_cast<uint8_t*>(api->alloc_near_exec(hook_addr, 4096));
    if (!stub) return false;

    std::vector<uint8_t> code;
    auto emit = [&](std::initializer_list<uint8_t> b) { code.insert(code.end(), b); };
    auto emit_u64 = [&](uint64_t v) {
        for (int i = 0; i < 8; ++i) code.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    };
    std::vector<size_t> skip_patches;
    auto emit_jcc_skip = [&](uint8_t op) {
        code.push_back(op);
        skip_patches.push_back(code.size());
        code.push_back(0x00);
    };

    emit({0x9C, 0x50}); // pushfq; push rax
    emit({0x48, 0xB8}); emit_u64(reinterpret_cast<uintptr_t>(&g_god_mode_flag));
    emit({0x83, 0x38, 0x00}); emit_jcc_skip(0x74);             // if (flag == 0) skip
    emit({0x48, 0x85, 0xFF}); emit_jcc_skip(0x74);             // if (rdi == nullptr) skip
    emit({0x80, 0xBF, 0x90, 0x16, 0x00, 0x00, 0x00});          // cmp byte ptr [rdi+0x1690], 0
    emit_jcc_skip(0x75);                                       // if (victim->team != 0) skip
    emit({0x31, 0xF6});                                        // xor esi, esi
    emit({0x45, 0x0F, 0x57, 0xD2});                            // xorps xmm10, xmm10

    const size_t skip_pos = code.size();
    for (size_t off : skip_patches) code[off] = static_cast<uint8_t>(skip_pos - (off + 1));

    emit({0x58, 0x9D});                                        // pop rax; popfq
    emit({0x45, 0x0F, 0x5B, 0xD2});                            // orig: cvtdq2ps xmm10, xmm10
    emit({0x48, 0x85, 0xDB});                                  // orig: test rbx, rbx (保留ZF给下一条je)
    emit({0xFF, 0x25, 0x00, 0x00, 0x00, 0x00}); emit_u64(hook_addr + 7);

    const uint8_t expected[7] = {0x45, 0x0F, 0x5B, 0xD2, 0x48, 0x85, 0xDB};
    if (!PatchJump(hook_addr, expected, sizeof(expected), stub, code)) return false;

    g_recvdmg_installed.store(true);
    if (api->log_info) {
        char msg[160]{};
        std::snprintf(msg, sizeof(msg), "Installed GodMode RecvDmg hook @ 0x%llX",
                      static_cast<unsigned long long>(hook_addr));
        api->log_info("GODMODE", "OK_RECV", msg);
    }
    return true;
}

// 3. 毒/燃烧等 DoT 飘字归零 (0x14023907D)
bool InstallDoTHook(const YsXModHostAPI* api) {
    if (g_dot_installed.load()) return true;
    const char* kPat =
        "F3 0F 2C F0 B8 01 00 00 00 C7 45 EF 00 00 80 3F 3B F0 0F 4C F0 80 BB 90 16 00 00 00";
    size_t match_count = 0;
    const uintptr_t base_addr = api->scan_text("GodMode_DoT", kPat, &match_count);
    if (!base_addr || match_count != 1) {
        if (api->log_warn) api->log_warn("GODMODE", "AOB_SKIP_DOT", "DoT pattern not unique.");
        return false;
    }

    const uintptr_t hook_addr = base_addr + 16; // 3B F0 0F 4C F0
    uint8_t* stub = static_cast<uint8_t*>(api->alloc_near_exec(hook_addr, 4096));
    if (!stub) return false;

    std::vector<uint8_t> code;
    auto emit = [&](std::initializer_list<uint8_t> b) { code.insert(code.end(), b); };
    auto emit_u64 = [&](uint64_t v) {
        for (int i = 0; i < 8; ++i) code.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    };
    std::vector<size_t> skip_patches;
    auto emit_jcc_skip = [&](uint8_t op) {
        code.push_back(op);
        skip_patches.push_back(code.size());
        code.push_back(0x00);
    };

    emit({0x3B, 0xF0, 0x0F, 0x4C, 0xF0});                      // orig: cmp esi, eax; cmovl esi, eax
    emit({0x9C, 0x50});                                        // pushfq; push rax
    emit({0x48, 0xB8}); emit_u64(reinterpret_cast<uintptr_t>(&g_god_mode_flag));
    emit({0x83, 0x38, 0x00}); emit_jcc_skip(0x74);             // if (flag == 0) skip
    emit({0x48, 0x85, 0xDB}); emit_jcc_skip(0x74);             // if (rbx == nullptr) skip
    emit({0x80, 0xBB, 0x90, 0x16, 0x00, 0x00, 0x00});          // cmp byte ptr [rbx+0x1690], 0
    emit_jcc_skip(0x75);                                       // if (victim->team != 0) skip
    emit({0x31, 0xF6});                                        // xor esi, esi

    const size_t skip_pos = code.size();
    for (size_t off : skip_patches) code[off] = static_cast<uint8_t>(skip_pos - (off + 1));

    emit({0x58, 0x9D});                                        // pop rax; popfq
    emit({0xFF, 0x25, 0x00, 0x00, 0x00, 0x00}); emit_u64(hook_addr + 5);

    const uint8_t expected[5] = {0x3B, 0xF0, 0x0F, 0x4C, 0xF0};
    if (!PatchJump(hook_addr, expected, sizeof(expected), stub, code)) return false;

    g_dot_installed.store(true);
    if (api->log_info) {
        char msg[160]{};
        std::snprintf(msg, sizeof(msg), "Installed GodMode DoT hook @ 0x%llX",
                      static_cast<unsigned long long>(hook_addr));
        api->log_info("GODMODE", "OK_DOT", msg);
    }
    return true;
}

} // namespace

extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api) {
    if (!api || api->struct_size < offsetof(YsXModHostAPI, register_present_callback) || api->api_version < 1u) {
        return 0;
    }
    g_api = api;
    g_user_enabled.store(api->initial_enabled ? 1u : 0u, std::memory_order_release);
    if (api->api_version >= 9u && api->get_service) {
        auto* svc = static_cast<const YsXSystemV1*>(api->get_service("ysx.system", 1, nullptr));
        if (svc && svc->size >= offsetof(YsXSystemV1, check_ability) + sizeof(svc->check_ability) &&
            svc->define_ability && svc->set_enabled && svc->check_ability) {
            g_sys = svc;
            g_sys_handle = g_sys->define_ability(api->mod_id, "system.god_mode", "assist.combat", nullptr,
                                                 api->initial_enabled ? 1 : 0);
            if (g_sys_handle && api->register_present_callback) {
                api->register_present_callback(api->mod_id, &OnPresent);
                if (api->log_info) api->log_info("GODMODE", "SYS_GATED", "Registered god_mode with ysx.system (assist.combat).");
            }
        }
    }
    RefreshEffectiveFlag();
    auto report_st = [&](int st, const char* reason) {
        if (api->api_version >= 5u &&
            api->struct_size >= offsetof(YsXModHostAPI, report_status) + sizeof(api->report_status) &&
            api->report_status) {
            api->report_status(api->mod_id, st, reason);
        }
    };
    const bool ok1 = InstallAddHpHook(api);
    if (!ok1) {
        if (api->log_warn) {
            api->log_warn("GODMODE", "CORE_FAIL", "Core AddHp hook failed; refusing partial init to avoid zero-popup HP loss.");
        }
        report_st(YSX_MOD_STATUS_FAILED, "核心Hook失败");
        return 0;
    }
    const bool ok2 = InstallRecvDmgHook(api);
    const bool ok3 = InstallDoTHook(api);
    if (!ok2 || !ok3) {
        if (api->log_warn) {
            api->log_warn("GODMODE", "PARTIAL_POPUP", "Core AddHp god mode active, but some damage-popup hooks were skipped.");
        }
        report_st(YSX_MOD_STATUS_DEGRADED, "生命保护正常，部分伤害显示失效");
    }
    return 1;
}

extern "C" __declspec(dllexport) void YsXMod_OnToggle(int enabled) {
    g_user_enabled.store(enabled ? 1u : 0u, std::memory_order_release);
    if (g_sys && g_sys_handle && g_sys->set_enabled) {
        g_sys->set_enabled(g_sys_handle, enabled ? 1 : 0);
    }
    RefreshEffectiveFlag();
    if (g_api && g_api->log_info) {
        g_api->log_info("GODMODE", "TOGGLE", enabled ? "enabled=1 (live)" : "enabled=0 (live)");
    }
}

extern "C" __declspec(dllexport) void YsXMod_Shutdown(void) {
    if (g_api && g_api->register_present_callback) {
        g_api->register_present_callback(g_api->mod_id, nullptr);
    }
    g_user_enabled.store(0u, std::memory_order_release);
    g_god_mode_flag = 0u;
    g_sys = nullptr;
    g_sys_handle = 0;
}
