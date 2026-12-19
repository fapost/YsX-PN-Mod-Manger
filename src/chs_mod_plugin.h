#pragma once
#include <cstddef>
#include <cstdint>

#define YSX_MOD_PLUGIN_API_VERSION 1u

#ifdef __cplusplus
extern "C" {
#endif

// Host API provided by winmm.dll to each chs_mod\mods\<id>\plugin.dll
struct YsXModHostAPI {
    uint32_t struct_size;
    uint32_t api_version;
    const char* mod_id;          // e.g. "one_hit_999999"
    const char* mod_dir;         // e.g. "D:\...\chs_mod\mods\one_hit_999999\"
    const char* exe_dir;         // e.g. "D:\...\"
    int initial_enabled;         // 1 if enabled in mods.cfg at load time, else 0

    // Scan game .text section; returns match address only if match_count == 1 (else 0).
    uintptr_t (*scan_text)(const char* pattern_name, const char* ida_pattern, size_t* out_match_count);
    // Allocate executable RWX memory within +/-2GB of anchor for rel32 trampolines.
    void* (*alloc_near_exec)(uintptr_t anchor, size_t size);
    // Unified logging into chs_mod\logs\chs_mod.log
    void (*log_info)(const char* module, const char* code, const char* msg);
    void (*log_warn)(const char* module, const char* code, const char* msg);
    void (*log_error)(const char* module, const char* code, const char* msg, int popup);
};

// Plugin entry points (export as C symbols)
using YsXMod_Init_Fn     = int (*)(const YsXModHostAPI* api);
using YsXMod_OnToggle_Fn = void (*)(int enabled);
using YsXMod_Shutdown_Fn = void (*)(void);

#ifdef __cplusplus
} // extern "C"
#endif
