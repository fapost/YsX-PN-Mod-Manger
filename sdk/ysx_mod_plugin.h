#pragma once
#include <cstddef>
#include <cstdint>

#define YSX_MOD_PLUGIN_API_VERSION 6u

#ifdef __cplusplus
extern "C" {
#endif

// Optional per-frame overlay callback invoked inside Hook_Present during normal gameplay
// (skipped while the F8 mod manager panel is open).
// Threading: Always called on the DX11 render thread.
using YsXMod_Present_Fn = void (*)(void* swapchain, void* d3d11_device, void* d3d11_context, int width, int height);

// API v3+: Optional VFS resolver callback invoked inside FileStream::Open,
// arbitrated together with generic override/ indices by (priority DESC, mod_id ASC).
// Return 1 if resolved (writing a game-root-relative UTF-8 path into out_rel_path), else 0.
// Threading: May be called concurrently from any game I/O thread; must be lock-free or thread-safe.
using YsXMod_VfsResolve_Fn = int (*)(const char* local_path, int mode, char* out_rel_path, size_t out_cap);

// API v5+: Plugin runtime health status reported to host.
enum YsXModPluginStatus : int {
    YSX_MOD_STATUS_OK       = 0,
    YSX_MOD_STATUS_DEGRADED = 1,
    YSX_MOD_STATUS_FAILED   = 2
};

// API v5+: Host capability bitmask exposed via YsXModHostAPI::host_cap_flags / get_host_cap_flags().
enum YsXModHostCapFlags : uint32_t {
    YSX_HOST_CAP_VFS             = 1u << 0,
    YSX_HOST_CAP_PRESENT         = 1u << 1,
    YSX_HOST_CAP_RETURN_TO_TITLE = 1u << 2,
    YSX_HOST_CAP_QPC_HOOK        = 1u << 3,
    YSX_HOST_CAP_RAWINPUT_HOOK   = 1u << 4,
    YSX_HOST_CAP_OVERLAY_PENDING = 1u << 5,
    YSX_HOST_CAP_OVERLAY_FAILED  = 1u << 6
};

// Host API provided by the Core MOD Manager to each YsX PN Mod\mods\<id>\plugin.dll
struct YsXModHostAPI {
    uint32_t struct_size;
    uint32_t api_version;
    const char* mod_id;          // e.g. "one_hit_999999"
    const char* mod_dir;         // UTF-8 absolute path with trailing backslash
    const char* exe_dir;         // UTF-8 game root directory with trailing backslash
    int initial_enabled;         // 1 if enabled in mods.cfg at load time, else 0

    // Scan game .text section; returns match address only if match_count == 1 (else 0).
    uintptr_t (*scan_text)(const char* pattern_name, const char* ida_pattern, size_t* out_match_count);
    // Allocate executable RWX memory within +/-2GB of anchor for rel32 trampolines.
    void* (*alloc_near_exec)(uintptr_t anchor, size_t size);
    // Unified logging into YsX PN Mod\logs\chs_mod.log (thread-safe).
    void (*log_info)(const char* module, const char* code, const char* msg);
    void (*log_warn)(const char* module, const char* code, const char* msg);
    void (*log_error)(const char* module, const char* code, const char* msg, int popup);

    // API v2: register/unregister a per-frame D3D11 overlay callback (pass cb=nullptr to unregister).
    void (*register_present_callback)(const char* mod_id, YsXMod_Present_Fn cb);

    // API v3: register/unregister a VFS resolver callback + host semantic version.
    void (*register_vfs_resolver)(const char* mod_id, YsXMod_VfsResolve_Fn cb);
    uint32_t host_version_major;
    uint32_t host_version_minor;

    // API v4: game-root-relative UTF-8 mod folder with trailing backslash, e.g. "YsX PN Mod\mods\my_mod\".
    const char* mod_rel_dir;

    // API v5: host capability bitmask snapshot (YsXModHostCapFlags) + runtime status reporting (OK / DEGRADED / FAILED).
    uint32_t host_cap_flags;
    void (*report_status)(const char* mod_id, int status, const char* reason_utf8);

    // API v6: live dynamic query for current host capability bitmask (thread-safe; reflects late Present/Overlay readiness).
    uint32_t (*get_host_cap_flags)(void);
};

// Plugin entry points (export as C symbols)
// Threading & Lifecycle Contract:
//   - YsXMod_EarlyInit: Called synchronously on main thread before WinMain when mod.ini sets early_init=1.
//   - YsXMod_Init:      Called synchronously on main thread before WinMain for normal plugins.
//   - YsXMod_OnToggle:  May be called from the UI/WndProc thread, DX11 Present thread, or a host background
//                       reconciliation thread (e.g. when a dependency fails while Overlay is unavailable).
//                       Implementations MUST be thread-safe (use atomic flags / internal mutex) and must NOT
//                       touch D3D11 device contexts directly inside OnToggle (defer GPU work to Present_Fn).
//   - YsXMod_Shutdown:  Reserved for future controlled teardown; core host does not invoke it inside DllMain.
using YsXMod_EarlyInit_Fn = int (*)(const YsXModHostAPI* api);
using YsXMod_Init_Fn      = int (*)(const YsXModHostAPI* api);
using YsXMod_OnToggle_Fn  = void (*)(int enabled);
using YsXMod_Shutdown_Fn  = void (*)(void);

#ifdef __cplusplus
} // extern "C"
#endif
