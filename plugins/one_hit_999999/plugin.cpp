#include "ysx_mod_plugin.h"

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

alignas(4) volatile uint32_t g_one_hit_flag = 0;
std::atomic<bool> g_hp_hook_installed{false};
std::atomic<bool> g_dur_hook_installed{false};
const YsXModHostAPI* g_api = nullptr;

bool PatchJump(uintptr_t hook_addr, const uint8_t* expected, size_t len, uint8_t* stub,
               const std::vector<uint8_t>& code) {
    if (len < 5) return false;
    if (std::memcmp(reinterpret_cast<const void*>(hook_addr), expected, len) != 0) return false;

    const int64_t rel = static_cast<int64_t>(reinterpret_cast<uintptr_t>(stub)) -
                        static_cast<int64_t>(hook_addr + 5);
    if (rel < INT32_MIN || rel > INT32_MAX) return false;

    std::memcpy(stub, code.data(), code.size());
    FlushInstructionCache(GetCurrentProcess(), stub, code.size());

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

bool InstallHpDamageHook(const YsXModHostAPI* api) {
    if (g_hp_hook_installed.load()) return true;
    if (!api || !api->scan_text || !api->alloc_near_exec) return false;

    // CBasicChara::RecvDamage 本体 HP 最终整数伤害 esi -> mov rbx,[r14+0x10]; movd xmm10,esi
    const char* kPat =
        "41 0F 2F F8 76 05 BE 01 00 00 00 45 33 FF EB 0D ? ? ? ? ? ? ? 45 33 FF 41 8B F7 49 8B 5E 10 66 44 0F 6E D6";
    size_t match_count = 0;
    const uintptr_t base_addr = api->scan_text("OneHit999999_RecvDmg", kPat, &match_count);
    if (!base_addr || match_count != 1) {
        if (api->log_warn) {
            api->log_warn("ONEHIT", "AOB_SKIP", "HP damage hook pattern not unique or not found; skipped.");
        }
        return false;
    }

    const uintptr_t hook_addr = base_addr + 29; // points to 49 8B 5E 10 (9 bytes total with 66 44 0F 6E D6)
    uint8_t* stub = static_cast<uint8_t*>(api->alloc_near_exec(hook_addr, 4096));
    if (!stub) {
        if (api->log_warn) {
            api->log_warn("ONEHIT", "ALLOC_FAIL", "Could not allocate near RWX trampoline for HP hook.");
        }
        return false;
    }

    std::vector<uint8_t> code;
    auto emit = [&](std::initializer_list<uint8_t> bytes) { code.insert(code.end(), bytes); };
    auto emit_u64 = [&](uint64_t v) {
        for (int i = 0; i < 8; ++i) code.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    };

    // Original instruction 1: mov rbx, [r14+0x10]
    emit({0x49, 0x8B, 0x5E, 0x10});
    // Save flags & rax
    emit({0x9C, 0x50});
    // mov rax, &g_one_hit_flag
    emit({0x48, 0xB8});
    emit_u64(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&g_one_hit_flag)));

    std::vector<size_t> skip_patches;
    auto emit_jcc_skip = [&](uint8_t op) {
        code.push_back(op);
        skip_patches.push_back(code.size());
        code.push_back(0x00);
    };

    // if (g_one_hit_flag == 0) goto skip
    emit({0x83, 0x38, 0x00});
    emit_jcc_skip(0x74);
    // if (esi <= 0) goto skip (protect cutscene-invincible targets)
    emit({0x85, 0xF6});
    emit_jcc_skip(0x7E);
    // if (rdi == nullptr) goto skip
    emit({0x48, 0x85, 0xFF});
    emit_jcc_skip(0x74);
    // if (victim->team == 0) goto skip (protect player/allies)
    emit({0x80, 0xBF, 0x90, 0x16, 0x00, 0x00, 0x00});
    emit_jcc_skip(0x74);
    // if (rbx == nullptr) goto skip
    emit({0x48, 0x85, 0xDB});
    emit_jcc_skip(0x74);
    // if (attacker->team != 0) goto skip (only player/ally attacks trigger 999999)
    emit({0x80, 0xBB, 0x90, 0x16, 0x00, 0x00, 0x00});
    emit_jcc_skip(0x75);

    // mov esi, 999999 (0x000F423F)
    emit({0xBE, 0x3F, 0x42, 0x0F, 0x00});

    // skip:
    const size_t skip_pos = code.size();
    for (size_t off : skip_patches) {
        code[off] = static_cast<uint8_t>(skip_pos - (off + 1));
    }

    // Restore rax & flags
    emit({0x58, 0x9D});
    // Original instruction 2: movd xmm10, esi
    emit({0x66, 0x44, 0x0F, 0x6E, 0xD6});
    // jmp qword ptr [rip+0] -> hook_addr + 9
    emit({0xFF, 0x25, 0x00, 0x00, 0x00, 0x00});
    emit_u64(static_cast<uint64_t>(hook_addr + 9));

    const uint8_t expected[9] = {0x49, 0x8B, 0x5E, 0x10, 0x66, 0x44, 0x0F, 0x6E, 0xD6};
    if (!PatchJump(hook_addr, expected, sizeof(expected), stub, code)) {
        if (api->log_warn) {
            api->log_warn("ONEHIT", "PATCH_FAIL", "PatchJump failed at HP hook_addr.");
        }
        return false;
    }

    g_hp_hook_installed.store(true);
    if (api->log_info) {
        char msg[160]{};
        std::snprintf(msg, sizeof(msg),
                      "Installed HP 999999 hook @ 0x%llX -> stub 0x%llX (flag=%u)",
                      static_cast<unsigned long long>(hook_addr),
                      static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(stub)),
                      g_one_hit_flag);
        api->log_info("ONEHIT", "OK_HP", msg);
    }
    return true;
}

bool InstallDurabilityDamageHook(const YsXModHostAPI* api) {
    if (g_dur_hook_installed.load()) return true;
    if (!api || !api->scan_text || !api->alloc_near_exec) return false;

    // CBasicChara::RecvDamage 装甲(Durability)伤害 xmm7:
    // 已通过 xmm7 > 0.0f 且 [rsi+0x1C] > 0.0f 检查，即将执行 mov rax,[rsi]; movaps xmm9,xmm7; xorps xmm9,xmm1
    const char* kPat =
        "44 39 7C 24 44 0F 85 ? ? ? ? 41 0F 2F F8 0F 86 ? ? ? ? F3 0F 10 46 1C 41 0F 2F C0 0F 86 ? ? ? ? 48 8B 06 44 0F 28 CF 44 0F 57 C9";
    size_t match_count = 0;
    const uintptr_t base_addr = api->scan_text("OneHit999999_DurDmg", kPat, &match_count);
    if (!base_addr || match_count != 1) {
        if (api->log_warn) {
            api->log_warn("ONEHIT", "AOB_SKIP_DUR", "Armor durability hook pattern not unique or not found; skipped.");
        }
        return false;
    }

    const uintptr_t hook_addr = base_addr + 36; // points to 48 8B 06 44 0F 28 CF (7 bytes total)
    uint8_t* stub = static_cast<uint8_t*>(api->alloc_near_exec(hook_addr, 4096));
    if (!stub) {
        if (api->log_warn) {
            api->log_warn("ONEHIT", "ALLOC_FAIL_DUR", "Could not allocate near RWX trampoline for armor hook.");
        }
        return false;
    }

    std::vector<uint8_t> code;
    auto emit = [&](std::initializer_list<uint8_t> bytes) { code.insert(code.end(), bytes); };
    auto emit_u64 = [&](uint64_t v) {
        for (int i = 0; i < 8; ++i) code.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    };

    // Save flags, rax, rdx
    emit({0x9C, 0x50, 0x52});
    // mov rax, &g_one_hit_flag
    emit({0x48, 0xB8});
    emit_u64(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&g_one_hit_flag)));

    std::vector<size_t> skip_patches;
    auto emit_jcc_skip = [&](uint8_t op) {
        code.push_back(op);
        skip_patches.push_back(code.size());
        code.push_back(0x00);
    };

    // if (g_one_hit_flag == 0) goto skip
    emit({0x83, 0x38, 0x00});
    emit_jcc_skip(0x74);
    // if (rdi == nullptr) goto skip
    emit({0x48, 0x85, 0xFF});
    emit_jcc_skip(0x74);
    // if (victim->team == 0) goto skip (protect player/allies)
    emit({0x80, 0xBF, 0x90, 0x16, 0x00, 0x00, 0x00});
    emit_jcc_skip(0x74);
    // if (r14 == nullptr) goto skip
    emit({0x4D, 0x85, 0xF6});
    emit_jcc_skip(0x74);
    // mov rdx, [r14+0x10] (attacker)
    emit({0x49, 0x8B, 0x56, 0x10});
    // if (rdx == nullptr) goto skip
    emit({0x48, 0x85, 0xD2});
    emit_jcc_skip(0x74);
    // if (attacker->team != 0) goto skip (only player/ally attacks trigger 999999)
    emit({0x80, 0xBA, 0x90, 0x16, 0x00, 0x00, 0x00});
    emit_jcc_skip(0x75);

    // mov eax, 0x497423F0 (999999.0f exact IEEE-754)
    emit({0xB8, 0xF0, 0x23, 0x74, 0x49});
    // movd xmm7, eax
    emit({0x66, 0x0F, 0x6E, 0xF8});

    // skip:
    const size_t skip_pos = code.size();
    for (size_t off : skip_patches) {
        code[off] = static_cast<uint8_t>(skip_pos - (off + 1));
    }

    // Restore rdx, rax, flags
    emit({0x5A, 0x58, 0x9D});
    // Original instructions: mov rax, [rsi]; movaps xmm9, xmm7
    emit({0x48, 0x8B, 0x06, 0x44, 0x0F, 0x28, 0xCF});
    // jmp qword ptr [rip+0] -> hook_addr + 7
    emit({0xFF, 0x25, 0x00, 0x00, 0x00, 0x00});
    emit_u64(static_cast<uint64_t>(hook_addr + 7));

    const uint8_t expected[7] = {0x48, 0x8B, 0x06, 0x44, 0x0F, 0x28, 0xCF};
    if (!PatchJump(hook_addr, expected, sizeof(expected), stub, code)) {
        if (api->log_warn) {
            api->log_warn("ONEHIT", "PATCH_FAIL_DUR", "PatchJump failed at armor hook_addr.");
        }
        return false;
    }

    g_dur_hook_installed.store(true);
    if (api->log_info) {
        char msg[160]{};
        std::snprintf(msg, sizeof(msg),
                      "Installed Armor Durability 999999 hook @ 0x%llX -> stub 0x%llX (flag=%u)",
                      static_cast<unsigned long long>(hook_addr),
                      static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(stub)),
                      g_one_hit_flag);
        api->log_info("ONEHIT", "OK_DUR", msg);
    }
    return true;
}

} // namespace

extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api) {
    if (!api || api->struct_size < offsetof(YsXModHostAPI, register_present_callback) || api->api_version < 1u) {
        return 0;
    }
    g_api = api;
    g_one_hit_flag = api->initial_enabled ? 1u : 0u;
    auto report_st = [&](int st, const char* reason) {
        if (api->api_version >= 5u &&
            api->struct_size >= offsetof(YsXModHostAPI, report_status) + sizeof(api->report_status) &&
            api->report_status) {
            api->report_status(api->mod_id, st, reason);
        }
    };
    const bool ok_hp = InstallHpDamageHook(api);
    if (!ok_hp) {
        if (api->log_warn) {
            api->log_warn("ONEHIT", "CORE_FAIL", "Core HP damage hook failed; refusing partial init.");
        }
        report_st(YSX_MOD_STATUS_FAILED, "核心Hook失败");
        return 0;
    }
    const bool ok_dur = InstallDurabilityDamageHook(api);
    if (!ok_dur) {
        if (api->log_warn) {
            api->log_warn("ONEHIT", "PARTIAL_DUR", "Core HP 999999 active, but armor durability hook was skipped.");
        }
        report_st(YSX_MOD_STATUS_DEGRADED, "破盾Hook失效");
    }
    return 1;
}

extern "C" __declspec(dllexport) void YsXMod_OnToggle(int enabled) {
    g_one_hit_flag = enabled ? 1u : 0u;
    if (g_api && g_api->log_info) {
        g_api->log_info("ONEHIT", "TOGGLE", enabled ? "enabled=1 (live)" : "enabled=0 (live)");
    }
}

extern "C" __declspec(dllexport) void YsXMod_Shutdown(void) {
    g_one_hit_flag = 0u;
}
