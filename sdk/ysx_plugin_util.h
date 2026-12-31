#pragma once

#include "ysx_mod_plugin.h"
#include "ysx_optional_api.h"
#include "ysx_patch_transaction.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace ysx_util {

inline bool IsPlausiblePtr(const void* ptr) {
    const uintptr_t addr = reinterpret_cast<uintptr_t>(ptr);
    return addr >= 0x10000ULL && addr <= 0x00007FFFFFFFFFFFULL;
}

inline bool IsAlignedUserPtr(uintptr_t p) {
    return p >= 0x10000ULL && p < 0x00007FFFFFFFFFFFULL && (p & 0x3ULL) == 0ULL;
}

constexpr uint32_t kS1TimeDateStamp = 0x6A1FCD81u;
constexpr uint32_t kS1SizeOfImage   = 0x00F06000u;

inline bool VerifyS1PeImage(uintptr_t base) {
    if (!base) return false;
    __try {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
        return nt->FileHeader.TimeDateStamp == kS1TimeDateStamp &&
               nt->OptionalHeader.SizeOfImage == kS1SizeOfImage;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Read-only MSVC std::map<uint32_t, T> RB-tree lookup (pure pointer ops, SEH-safe inside __try).
inline const uint8_t* FindMsvcRbTreeNode(const uint8_t* head, uint32_t key, size_t key_offset = 0x1C) {
    if (!IsAlignedUserPtr(reinterpret_cast<uintptr_t>(head))) return nullptr;
    const uint8_t* best = head;
    const uint8_t* node = *reinterpret_cast<const uint8_t* const*>(head + 0x08);
    for (int step = 0; step < 64; ++step) {
        if (!IsAlignedUserPtr(reinterpret_cast<uintptr_t>(node))) return nullptr;
        if (*reinterpret_cast<const uint8_t*>(node + 0x19) != 0) break;
        const uint32_t nkey = *reinterpret_cast<const uint32_t*>(node + key_offset);
        if (nkey < key) {
            node = *reinterpret_cast<const uint8_t* const*>(node + 0x10);
        } else {
            best = node;
            node = *reinterpret_cast<const uint8_t* const*>(node + 0x00);
        }
    }
    if (best == head || !IsAlignedUserPtr(reinterpret_cast<uintptr_t>(best))) return nullptr;
    if (*reinterpret_cast<const uint8_t*>(best + 0x19) != 0) return nullptr;
    return (*reinterpret_cast<const uint32_t*>(best + key_offset) == key) ? best : nullptr;
}

inline uintptr_t ResolveRip(uintptr_t next_ip) {
    int32_t disp = 0;
    std::memcpy(&disp, reinterpret_cast<const void*>(next_ip - 4), sizeof(disp));
    return static_cast<uintptr_t>(static_cast<intptr_t>(next_ip) + disp);
}

inline void ReportStatus(const YsXModHostAPI* api, int status, const char* reason) {
    if (api && api->api_version >= 5u &&
        api->struct_size >= offsetof(YsXModHostAPI, report_status) + sizeof(api->report_status) &&
        api->report_status && api->mod_id) {
        api->report_status(api->mod_id, status, reason);
    }
}

template <typename T>
inline const T* GetService(const YsXModHostAPI* api, const char* name, uint32_t min_version,
                           uint32_t* out_version = nullptr) {
    if (!api || api->api_version < 9u ||
        api->struct_size < offsetof(YsXModHostAPI, get_service) + sizeof(api->get_service) ||
        !api->get_service) {
        return nullptr;
    }
    uint32_t ver = 0;
    const void* raw = api->get_service(name, min_version, &ver);
    if (out_version) *out_version = ver;
    if (!raw || ver < min_version) return nullptr;
    return static_cast<const T*>(raw);
}

// Resolves active UI language from Host API: 0 = Zh, 1 = En, 2 = Ja.
inline int ResolveUiLang(const YsXModHostAPI* api) {
    if (!api || api->api_version < 7u ||
        api->struct_size < offsetof(YsXModHostAPI, get_active_game_language) +
                               sizeof(api->get_active_game_language) ||
        !api->get_active_game_language) {
        return 0;
    }
    char prov[64]{};
    const bool has_prov =
        api->api_version >= 11u &&
        api->struct_size >= offsetof(YsXModHostAPI, get_active_language_provider) +
                                sizeof(api->get_active_language_provider) &&
        api->get_active_language_provider &&
        api->get_active_language_provider(prov, sizeof(prov)) != 0;
    if (has_prov && _strnicmp(prov, "zh", 2) == 0) return 0;
    const int32_t gl = api->get_active_game_language();
    if (gl == 5) return 2;
    if (gl >= 0 && gl <= 6) return 1;
    return 0;
}

inline std::wstring Utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

inline std::string WideToUtf8(std::wstring_view ws) {
    if (ws.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), out.data(), n, nullptr, nullptr);
    return out;
}

inline bool PatchRelJump(const YsXModHostAPI* api, const char* tag, uintptr_t hook_addr,
                         const uint8_t* expected, size_t len, uint8_t* stub,
                         const std::vector<uint8_t>& code) {
    if (!stub || !expected || len < 5 || code.empty()) return false;
    if (YsXCanClaimPatch(api) &&
        !api->claim_code_patch(api->mod_id, hook_addr, len, tag)) {
        return false;
    }
    if (std::memcmp(reinterpret_cast<const void*>(hook_addr), expected, len) != 0) return false;

    const int64_t rel = static_cast<int64_t>(reinterpret_cast<uintptr_t>(stub)) -
                        static_cast<int64_t>(hook_addr + 5);
    if (rel < INT32_MIN || rel > INT32_MAX) return false;

    std::memcpy(stub, code.data(), code.size());
    if (!ysx_patch::TightenExecPage(stub, 4096)) return false;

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

// Stages a near-trampoline detour into `tx`, claims the code range via Host API when supported,
// and optionally relocates one RIP-relative disp32 inside the stolen prologue (`rip_disp_off >= 0`).
inline bool StageNearDetour(const YsXModHostAPI* api, ysx_patch::PatchTransaction& tx, const char* name,
                            uintptr_t target, size_t stolen_len, void* hook_fn, void** out_orig,
                            int rip_disp_off = -1) {
    if (!api || !api->alloc_near_exec || !target || stolen_len < 5 || stolen_len > 32 || !hook_fn || !out_orig) {
        return false;
    }
    if (YsXCanClaimPatch(api) && !api->claim_code_patch(api->mod_id, target, stolen_len, name)) {
        return false;
    }
    auto* stub = reinterpret_cast<uint8_t*>(api->alloc_near_exec(target, 96));
    if (!stub) return false;

    const int64_t rel = reinterpret_cast<int64_t>(stub) - static_cast<int64_t>(target + 5);
    if (rel < INT32_MIN || rel > INT32_MAX) return false;

    stub[0] = 0xFF; stub[1] = 0x25;
    std::memset(stub + 2, 0, 4);
    const uint64_t hk_addr = reinterpret_cast<uint64_t>(hook_fn);
    std::memcpy(stub + 6, &hk_addr, sizeof(hk_addr));

    uint8_t* orig_tramp = stub + 16;
    std::memcpy(orig_tramp, reinterpret_cast<const void*>(target), stolen_len);
    if (rip_disp_off >= 0 && static_cast<size_t>(rip_disp_off + 4) <= stolen_len) {
        const uintptr_t target_sym = ResolveRip(target + static_cast<size_t>(rip_disp_off) + 4u);
        const uintptr_t tramp_next = reinterpret_cast<uintptr_t>(orig_tramp) +
                                     static_cast<size_t>(rip_disp_off) + 4u;
        const int64_t rel_sym = static_cast<int64_t>(target_sym) - static_cast<int64_t>(tramp_next);
        if (rel_sym < INT32_MIN || rel_sym > INT32_MAX) return false;
        const int32_t rel_sym32 = static_cast<int32_t>(rel_sym);
        std::memcpy(orig_tramp + static_cast<size_t>(rip_disp_off), &rel_sym32, sizeof(rel_sym32));
    }
    orig_tramp[stolen_len + 0] = 0xFF;
    orig_tramp[stolen_len + 1] = 0x25;
    std::memset(orig_tramp + stolen_len + 2, 0, 4);
    const uint64_t resume_addr = static_cast<uint64_t>(target + stolen_len);
    std::memcpy(orig_tramp + stolen_len + 6, &resume_addr, sizeof(resume_addr));

    if (!ysx_patch::TightenExecPage(stub, 96)) return false;

    uint8_t patch[32];
    std::memset(patch, 0x90, stolen_len);
    patch[0] = 0xE9;
    const int32_t rel32 = static_cast<int32_t>(rel);
    std::memcpy(patch + 1, &rel32, sizeof(rel32));

    if (!tx.StageBytes(name, target, patch, stolen_len)) return false;
    *out_orig = orig_tramp;
    return true;
}

} // namespace ysx_util
