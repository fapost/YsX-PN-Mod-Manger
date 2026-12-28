#pragma once
#include <cstddef>
#include <cstdint>

#define YSX_MOD_PLUGIN_API_VERSION 13u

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
    YSX_HOST_CAP_OVERLAY_FAILED  = 1u << 6,
    YSX_HOST_CAP_LANG_REGISTRY    = 1u << 7,
    YSX_HOST_CAP_MOD_ITEM_TAB     = 1u << 8,
    YSX_HOST_CAP_SERVICE_REGISTRY = 1u << 9
};

// API v7+: Descriptor for registering a custom in-game Text Language slot via the Core Host Language Registry.
// Must be called during YsXMod_EarlyInit (mod.ini: early_init=1) before the game enters WinMain.
// Multiple independent localization MODs (e.g. Simplified Chinese, Traditional Chinese, Korean) can coexist
// cleanly without colliding on game binary hooks; enum IDs are dynamically assigned starting from (orig_max + 1).
struct YsXCustomLanguageDesc {
    uint32_t struct_size;             // Must be sizeof(YsXCustomLanguageDesc)
    const char* mod_id;               // Owning mod ID (e.g. "zh_cn", "zh_tw", "ko_kr")
    const char* lang_name;            // ASCII config/enum identifier (e.g. "Chinese", "ChineseTW", "Korean")
    const char* message_yaml_rel;     // Game-root-relative path to message_*.yaml ('/' or '\\')
    const char* fallback_yaml_rel;    // Optional base YAML loaded first (nullptr/"" -> "multilanguage/message_en.yaml")
    int32_t fallback_suffix_enum;     // Base vanilla enum whose asset suffix to reuse (e.g. 1=English, 5=Japanese; <0 -> 1)
};

// API v8+: Optional confirm callback invoked on the game thread when the player presses Confirm on a MOD item.
// Reentrancy: The host releases its internal item registry lock before invoking this callback, so calling
// update_mod_item / unregister_mod_item inside on_confirm is safe and automatically refreshes the open MOD tab.
using YsXMod_ItemConfirm_Fn = void (*)(uint32_t item_id, void* user_data);

// API v8+: Descriptor for registering or updating a custom item in the native Item Menu's "MOD" tab.
struct YsXModItemDesc {
    uint32_t struct_size;             // Must be sizeof(YsXModItemDesc)
    const char* mod_id;               // Owning mod ID (e.g. "my_mod")
    uint32_t icon_id;                 // Native game item icon ID (e.g. 0x177, 0x186)
    int32_t count;                    // >= 0 displays bottom-right count badge; < 0 hides count badge
    const char* category_utf8;        // Category header text (nullptr/"" -> "MOD")
    const char* name_utf8;            // Item title displayed in bottom description nameplate
    const char* subtitle_utf8;        // Subtitle line (text_1) in bottom description panel
    const char* description_utf8;     // Body description (text_2) in bottom description panel
    YsXMod_ItemConfirm_Fn on_confirm; // Optional callback when player confirms this item
    void* user_data;                  // Opaque pointer forwarded to on_confirm
};

// API v10+: Host-authoritative snapshot of a session-effective MOD (respects blocked/failed/session-locked state).
struct YsXEffectiveModInfo {
    uint32_t struct_size;      // sizeof(YsXEffectiveModInfo)
    const char* mod_id;        // MOD folder ID
    const char* mod_dir;       // UTF-8 absolute path with trailing backslash
    int32_t priority;          // MOD priority
    int is_service;            // 1 if type=service
    int index_override;        // 1 if index_override=1
    const char* provides_lang; // Optional language hint (e.g. "zh", "en", "ja", or "")
};
using YsXMod_EnumMod_Fn = void (*)(const YsXEffectiveModInfo* info, void* user_data);

// API v11+: Callback notified (without holding host locks) when the host's session-effective MOD set changes.
using YsXEffectiveModsChangedFn = void (*)(uint64_t new_revision);

// API v12+: Modifier flags and callback for Host-managed conflict-free global hotkeys.
enum YsXModHotkeyModifiers : uint32_t {
    YSX_MOD_KEY_NONE  = 0u,
    YSX_MOD_KEY_CTRL  = 1u << 0,
    YSX_MOD_KEY_ALT   = 1u << 1,
    YSX_MOD_KEY_SHIFT = 1u << 2
};
using YsXMod_Hotkey_Fn = void (*)(uint32_t vk_code, uint32_t modifiers, void* user_data);

// Host API provided by the Core MOD Manager to each YsX PN Mod\mods\<id>\plugin.dll
// v13. Borrowed strings are valid only during the callback.
enum YsXPackageState { YSX_ACTIVE, YSX_DISABLED, YSX_FAILED, YSX_BLOCKED, YSX_RESTART };
struct YsXSavePackage {
    const char *id,*uuid,*name,*version,*author,*directory;
    int state;
};
using YsXPackageVisitor=void(*)(const YsXSavePackage*,void*);
// Static preflight only. A match does not prove service availability or runtime safety.
enum YsXCompatStatus : int {
    YSX_COMPAT_UNKNOWN=0, YSX_COMPAT_MATCH=1, YSX_COMPAT_MISSING=2,
    YSX_COMPAT_AMBIGUOUS=3, YSX_COMPAT_LAYOUT=4, YSX_COMPAT_UNLISTED=5,
    YSX_COMPAT_INVALID_RULE=6, YSX_COMPAT_DENIED=7
};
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

    // API v7: Dynamic Language Registry service (allows multiple independent localization MODs to coexist safely).
    // register_custom_language: Call during YsXMod_EarlyInit. Returns assigned language enum (>= 0), or -1 on failure.
    // get_active_game_language: Thread-safe query for the game's currently selected Text Language enum (-1 if unset).
    int32_t (*register_custom_language)(const YsXCustomLanguageDesc* desc);
    int32_t (*get_active_game_language)(void);

    // API v8: Native Item Menu "MOD" tab registry (inject custom items, categories, icons, counts & confirm callbacks).
    // register_mod_item:           Returns assigned item_id (>= 0x90000001), or 0 on failure.
    // update_mod_item:             Updates an existing registered item in-place. Returns 1 on success, 0 otherwise.
    // unregister_mod_item:         Removes a single registered item by item_id. Returns 1 if removed, 0 if not found.
    // unregister_mod_items_by_mod: Removes all registered items owned by mod_id.
    uint32_t (*register_mod_item)(const YsXModItemDesc* desc);
    int (*update_mod_item)(uint32_t item_id, const YsXModItemDesc* desc);
    int (*unregister_mod_item)(uint32_t item_id);
    void (*unregister_mod_items_by_mod)(const char* mod_id);

    // API v9: Generic cross-plugin Service Registry for layered domain Core MODs (e.g. core_ui, core_world).
    // register_service:           Registers or replaces a named C ABI service interface owned by mod_id. Returns 1 on success.
    // get_service:                Looks up a service with version >= min_version. Returns interface ptr or nullptr.
    // unregister_services_by_mod: Removes all services owned by mod_id.
    int (*register_service)(const char* mod_id, const char* service_name, uint32_t version, const void* iface_ptr);
    const void* (*get_service)(const char* service_name, uint32_t min_version, uint32_t* out_version);
    void (*unregister_services_by_mod)(const char* mod_id);

    // API v10: Enumerate currently session-effective (non-blocked, non-failed) MODs in priority DESC order.
    int (*enumerate_effective_mods)(YsXMod_EnumMod_Fn cb, void* user_data);

    // API v11: Revision counter, atomic snapshot enumeration, change notification, and active language provider query.
    // Pass callback=nullptr to unregister. Callbacks are dispatched with host mutexes released.
    uint64_t (*get_effective_mods_revision)(void);
    void (*register_effective_mods_changed_callback)(const char* mod_id, YsXEffectiveModsChangedFn callback);
    uint64_t (*enumerate_effective_mods_snapshot)(YsXMod_EnumMod_Fn cb, void* user_data);
    int (*get_active_language_provider)(char* out_mod_id, size_t out_cap);

    // API v12: Host-enforced binary patch range reservation (prevents overlapping inline hooks).
    // claim_code_patch: Returns 1 if [address, address+length) is reserved for mod_id, 0 on overlap with another MOD.
    int (*claim_code_patch)(const char* mod_id, uintptr_t address, size_t length, const char* tag);
    void (*release_code_patches_by_mod)(const char* mod_id);

    // API v12: Host-managed global hotkey registry (reserves VK_F8 for MOD Manager, rejects cross-MOD collisions).
    // register_hotkey: Returns non-zero hotkey_id on success, or 0 on conflict.
    uint32_t (*register_hotkey)(const char* mod_id, uint32_t vk_code, uint32_t modifiers,
                                YsXMod_Hotkey_Fn callback, void* user_data);
    int (*unregister_hotkey)(uint32_t hotkey_id);
    void (*unregister_hotkeys_by_mod)(const char* mod_id);
    void (*visit_save_packages)(YsXPackageVisitor visitor,void* user);
    int (*confirm_save_load)(const char* report_utf8,int blocked);
    // Optional tail, available to photo_mode only. Check struct_size before use.
    void (*set_photo_capture)(int active);
    uint32_t (*take_photo_command)(); // one VK per press, 0 if none
    int (*photo_panel_open)();
    // Optional v13 tail. Pass nullptr for the whole module or a literal rule name.
    int (*query_compat)(const char* module, const char* name);
};

inline int YsXQueryCompat(const YsXModHostAPI* api,const char* module,const char* name=nullptr) {
    if(!api || api->api_version<13 ||
       api->struct_size<offsetof(YsXModHostAPI,query_compat)+sizeof(api->query_compat) ||
       !api->query_compat)return YSX_COMPAT_UNKNOWN;
    return api->query_compat(module,name);
}

// Minimum host prefix for cores that discover packs and publish services.
inline bool YsXHasDiscoveryHost(const YsXModHostAPI* api) {
    return api && api->struct_size >= offsetof(YsXModHostAPI, enumerate_effective_mods_snapshot)
                                    + sizeof(api->enumerate_effective_mods_snapshot)
        && api->api_version >= 11 && api->mod_id && *api->mod_id
        && api->register_service && api->unregister_services_by_mod
        && api->enumerate_effective_mods_snapshot && api->log_info && api->log_warn;
}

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
