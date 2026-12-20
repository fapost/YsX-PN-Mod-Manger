#pragma once
#include <cstdint>

// Independent Core ABI between winmm.dll (thin proxy/bootstrapper)
// and YsX PN Mod\mods\mod_manager\plugin.dll (core MOD Manager host).
// Maintained separately from YSX_MOD_PLUGIN_API_VERSION (plugin SDK).
//
// Versioned export contract (v1.6+):
//   - YsXCore_GetABIVersion() -> returns YSX_CORE_ABI_VERSION (uint32_t)
//   - YsXCore_BootstrapV1(const YsXCoreBootstrapParams* params) -> returns YsXCoreBootResult
//   - YsXCore_Shutdown() -> minimal safe teardown (not called from DllMain)
// Never change parameter types of an existing export symbol; introduce a new versioned
// export name (e.g. YsXCore_BootstrapV2) for breaking ABI changes.
#define YSX_CORE_ABI_VERSION 1u

#ifdef __cplusplus
extern "C" {
#endif

enum YsXCoreBootResult : int {
    YSX_CORE_BOOT_SUCCESS             = 0,
    YSX_CORE_BOOT_DEGRADED            = 1,
    YSX_CORE_BOOT_UNSUPPORTED_VERSION = 2,
    YSX_CORE_BOOT_INIT_FAILED         = 3,
    YSX_CORE_BOOT_INVALID_PHASE       = 4
};

struct YsXCoreBootstrapParams {
    uint32_t struct_size;
    uint32_t core_abi_version;
    int from_main_thread;
    int reserved;
    const char* core_mod_id; // Authoritative core MOD ID hardcoded by winmm.dll (e.g. "mod_manager")
};

using YsXCore_GetABIVersion_Fn = uint32_t (*)(void);
using YsXCore_BootstrapV1_Fn   = int (*)(const YsXCoreBootstrapParams* params);
using YsXCore_Shutdown_Fn      = void (*)(void);

#ifdef __cplusplus
} // extern "C"
#endif
