#pragma once
#include "ysx_mod_plugin.h"

#include <cstdint>

#define YSX_WORLD_SERVICE_NAME    "ysx.world"
#define YSX_WORLD_SERVICE_VERSION 2u

#ifdef __cplusplus
extern "C" {
#endif

// Descriptor for dynamically registering a custom cutscene event in t_event.tbl.
// Multiple MODs can register events concurrently without colliding on t_event.tbl or event_id.
struct YsXWorldEventDesc {
    uint32_t struct_size;       // Must be sizeof(YsXWorldEventDesc)
    const char* mod_id;         // Owning mod ID
    uint32_t group_id;          // Default 1100 if 0
    uint32_t next_event_id;     // Usually 0
    const char* title_utf8;     // Event title
    const char* map_name_utf8;  // Target map name (e.g. "mp_mod_arena")
    const char* main_func_utf8; // Main cutscene function (e.g. "EV_MOD_ARENA_ENTER")
    const char* end_func_utf8;  // Skip/End callback function (e.g. "EV_MOD_ARENA_ENTER_END")
};

// Descriptor for dynamically registering a standalone map copy in t_map_info.tbl.
// area_id is always auto-allocated (>= 250) by core_world and returned by register_map().
struct YsXWorldMapDesc {
    uint32_t struct_size;          // Must be sizeof(YsXWorldMapDesc)
    const char* mod_id;            // Owning mod ID
    const char* map_name_utf8;     // New map name (e.g. "mp_mod_arena")
    const char* display_name_utf8; // Area banner text (e.g. "MOD TEST MAP")
    const char* template_map_utf8; // Vanilla template map to clone metadata from (nullptr/"" -> "mp_m1230")
    const char* minimap_name_utf8; // Unique minimap key (nullptr/"" -> "<map_name>_minimap")
};

// Descriptor for appending relocatable #scp v2 functions (.scpp patch) onto a shared map script.
struct YsXWorldScpPatchDesc {
    uint32_t struct_size;            // Must be sizeof(YsXWorldScpPatchDesc)
    const char* mod_id;              // Owning mod ID
    const char* target_script_utf8;  // Script base name without .dat (e.g. "mp_s0001")
    const char* scpp_abs_path_utf8;  // Absolute UTF-8 path to the .scpp relocatable patch file
};

// Descriptor for patching a shared scene JSON (disable actors and/or append actor JSON objects).
struct YsXWorldScenePatchDesc {
    uint32_t struct_size;                  // Must be sizeof(YsXWorldScenePatchDesc)
    const char* mod_id;                    // Owning mod ID
    const char* target_scene_utf8;         // Scene base name without .json (e.g. "mp_s0001")
    const char* disable_actors_csv_utf8;   // Optional comma-separated actor names to neutralize (moved underground)
    const char* append_actors_abs_utf8;    // Optional absolute path to JSON fragment of actor objects
};

// C ABI interface registered by core_world under YSX_WORLD_SERVICE_NAME ("ysx.world"), version 2.
struct YsXWorldServiceV1 {
    uint32_t struct_size; // sizeof(YsXWorldServiceV1)
    uint32_t version;     // YSX_WORLD_SERVICE_VERSION (2)

    // Register incremental patches (returns assigned ID or 1 on success, 0 on failure).
    uint32_t (*register_event)(const YsXWorldEventDesc* desc);
    uint32_t (*register_map)(const YsXWorldMapDesc* desc);
    int (*register_scp_patch)(const YsXWorldScpPatchDesc* desc);
    int (*register_scene_patch)(const YsXWorldScenePatchDesc* desc);

    // Rebuild merged cache on demand (automatically invoked lazily on first VFS open if dirty).
    int (*rebuild_world_cache)(void);

    // Revoke all runtime patches registered by mod_id and mark cache dirty.
    void (*unregister_by_mod)(const char* mod_id);

    // v2: MOD-scoped persistent flag/variable store (replaces manual global game flag/work IDs).
    // save_core stores keys by owner in the current playthrough. Disk writes follow game saves.
    // get_* returns 1 if key exists (writing value to *out_value), or 0 if unset/invalid (*out_value = 0).
    // set_* returns 1 on success, 0 on invalid arguments or missing save service.
    int (*get_mod_flag)(const char* mod_id, const char* key_utf8, int* out_value);
    int (*set_mod_flag)(const char* mod_id, const char* key_utf8, int value);
    int (*get_mod_var)(const char* mod_id, const char* key_utf8, int64_t* out_value);
    int (*set_mod_var)(const char* mod_id, const char* key_utf8, int64_t value);
};

#ifdef __cplusplus
} // extern "C"
#endif
