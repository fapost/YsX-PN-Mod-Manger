#include "chs_mod_plugin.h"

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
std::atomic<bool> g_hook_installed{false};
const YsXModHostAPI* g_api = nullptr;

bool InstallOneHitHook(const YsXModHostAPI* api) {
    if (g_hook_installed.load()) return true;
    if (!api || !api->scan_text || !api->alloc_near_exec) return false;

    // CBasicChara::RecvDamage 最终整数伤害 esi -> mov rbx,[r14+0x10]; movd xmm10,esi
    const char* kPat =
        "41 0F 2F F8 76 05 BE 01 00 00 00 45 33 FF EB 0D ? ? ? ? ? ? ? 45 33 FF 41 8B F7 49 8B 5E 10 66 44 0F 6E D6";
    size_t match_count = 0;
    const uintptr_t base_addr = api->scan_text("OneHit999999_RecvDmg", kPat, &match_count);
    if (!base_addr || match_count != 1) {
        if (api->log_warn) {
            api->log_warn("ONEHIT", "AOB_SKIP", "One-hit hook pattern not unique or not found; skipped.");
        }
        return false;
    }

    const uintptr_t hook_addr = base_addr + 29; // points to 49 8B 5E 10 (9 bytes total with 66 44 0F 6E D6)
    const uint8_t expected[9] = {0x49, 0x8B, 0x5E, 0x10, 0x66, 0x44, 0x0F, 0x6E, 0xD6};
    if (std::memcmp(reinterpret_cast<const void*>(hook_addr), expected, sizeof(expected)) != 0) {
        if (api->log_warn) {
            api->log_warn("ONEHIT", "BYTES_MISMATCH", "Unexpected bytes at hook_addr; skipped.");
        }
        return false;
    }

    uint8_t* stub = static_cast<uint8_t*>(api->alloc_near_exec(hook_addr, 4096));
    if (!stub) {
        if (api->log_warn) {
            api->log_warn("ONEHIT", "ALLOC_FAIL", "Could not allocate near RWX trampoline.");
        }
        return false;
    }

    const int64_t rel = static_cast<int64_t>(reinterpret_cast<uintptr_t>(stub)) -
                        static_cast<int64_t>(hook_addr + 5);
    if (rel < INT32_MIN || rel > INT32_MAX) {
        if (api->log_warn) {
            api->log_warn("ONEHIT", "REL_OOB", "Trampoline rel32 out of range.");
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

    std::memcpy(stub, code.data(), code.size());
    FlushInstructionCache(GetCurrentProcess(), stub, code.size());

    DWORD old_prot = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(hook_addr), 9, PAGE_EXECUTE_READWRITE, &old_prot)) {
        if (api->log_warn) {
            api->log_warn("ONEHIT", "VPROT_FAIL", "VirtualProtect failed at hook_addr.");
        }
        return false;
    }

    uint8_t patch[9] = {0xE9, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90};
    const int32_t rel32 = static_cast<int32_t>(rel);
    std::memcpy(patch + 1, &rel32, 4);
    std::memcpy(reinterpret_cast<void*>(hook_addr), patch, sizeof(patch));

    DWORD dummy = 0;
    VirtualProtect(reinterpret_cast<void*>(hook_addr), 9, old_prot, &dummy);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(hook_addr), 9);

    g_hook_installed.store(true);
    if (api->log_info) {
        char msg[160]{};
        std::snprintf(msg, sizeof(msg),
                      "Installed live One-Hit 999999 hook @ 0x%llX -> stub 0x%llX (flag=%u)",
                      static_cast<unsigned long long>(hook_addr),
                      static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(stub)),
                      g_one_hit_flag);
        api->log_info("ONEHIT", "OK", msg);
    }
    return true;
}

} // namespace

extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api) {
    if (!api || api->struct_size < sizeof(YsXModHostAPI) || api->api_version != YSX_MOD_PLUGIN_API_VERSION) {
        return 0;
    }
    g_api = api;
    g_one_hit_flag = api->initial_enabled ? 1u : 0u;
    return InstallOneHitHook(api) ? 1 : 0;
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
