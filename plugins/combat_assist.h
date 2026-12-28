#pragma once
#include "ysx_optional_api.h"
#include "ysx_patch_transaction.h"
#include "ysx_system_service.h"
#include <atomic>

namespace {
namespace assist {

// Each plugin DLL owns its flag. Existing native code reads this aligned 32-bit address.
alignas(4) volatile uint32_t flag = 0;
std::atomic<bool> user_enabled{false};
const YsXModHostAPI* g_api = nullptr;
const YsXSystemV1* system_api = nullptr;
uint32_t handle = 0;

bool CanCheck(const YsXSystemV1* svc) {
    return svc && svc->size >= offsetof(YsXSystemV1, check_ability) + sizeof(svc->check_ability) &&
           svc->check_ability;
}

void Refresh() {
    const bool enabled = user_enabled.load(std::memory_order_acquire);
    flag = enabled && (!handle || !CanCheck(system_api) || system_api->check_ability(handle));
}

void OnPresent(void*, void*, void*, int, int) {
    Refresh();
}

void Report(int status, const char* reason) {
    if (g_api->api_version >= 5 &&
        g_api->struct_size >= offsetof(YsXModHostAPI, report_status) + sizeof(g_api->report_status) &&
        g_api->report_status) {
        g_api->report_status(g_api->mod_id, status, reason);
    }
}

bool Begin(const YsXModHostAPI* api) {
    if (!api || api->api_version < 1 || api->struct_size < offsetof(YsXModHostAPI, register_present_callback) ||
        !api->scan_text || !api->alloc_near_exec) return false;
    g_api = api;
    user_enabled.store(api->initial_enabled != 0, std::memory_order_release);
    return true;
}

// Register only after the primary hook succeeds.
void Bind(const char* key, const char* tag, const char* message) {
    const auto* api = g_api;
    const YsXSystemV1* svc = nullptr;
    if (api->api_version >= 9 &&
        api->struct_size >= offsetof(YsXModHostAPI, get_service) + sizeof(api->get_service) && api->get_service) {
        svc = static_cast<const YsXSystemV1*>(api->get_service("ysx.system", 1, nullptr));
    }
    if (CanCheck(svc) && svc->define_ability && svc->set_enabled) {
        system_api = svc;
        handle = svc->define_ability(api->mod_id, key, "assist.combat", nullptr, api->initial_enabled ? 1 : 0);
        if (handle && api->register_present_callback) {
            api->register_present_callback(api->mod_id, &OnPresent);
            if (api->log_info) api->log_info(tag, "SYS_GATED", message);
        }
    }
    Refresh();
}

void Toggle(int enabled, const char* tag) {
    user_enabled.store(enabled != 0, std::memory_order_release);
    if (handle && system_api && system_api->set_enabled) system_api->set_enabled(handle, enabled ? 1 : 0);
    Refresh();
    if (g_api && g_api->log_info) {
        g_api->log_info(tag, "TOGGLE", enabled ? "enabled=1 (live)" : "enabled=0 (live)");
    }
}

void Shutdown() {
    if (g_api && g_api->struct_size >= offsetof(YsXModHostAPI, register_present_callback) +
                                      sizeof(g_api->register_present_callback) && g_api->register_present_callback) {
        g_api->register_present_callback(g_api->mod_id, nullptr);
    }
    user_enabled.store(false, std::memory_order_release);
    flag = 0;
    handle = 0;
    system_api = nullptr;
    g_api = nullptr;
}

bool PatchJump(const char* tag, uintptr_t hook_addr, const uint8_t* expected, size_t len, uint8_t* stub,
               const std::vector<uint8_t>& code) {
    if (len < 5) return false;
    if (YsXCanClaimPatch(g_api) &&
        !g_api->claim_code_patch(g_api->mod_id, hook_addr, len, tag)) {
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

} // namespace assist
} // namespace
