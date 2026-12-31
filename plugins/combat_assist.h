#pragma once
#include "ysx_plugin_util.h"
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
    ysx_util::ReportStatus(g_api, status, reason);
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
    const auto* svc = ysx_util::GetService<YsXSystemV1>(api, "ysx.system", 1u);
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
    return ysx_util::PatchRelJump(g_api, tag, hook_addr, expected, len, stub, code);
}

} // namespace assist
} // namespace
