#pragma once
#include "ysx_mod_plugin.h"
// Values are persisted by mod_id/key, never by the temporary script handle.
// The service is scoped to the current playthrough, including unsaved changes.
using YsXSaveHandleQueryFn = int(*)(uint32_t handle, int from_script, void* user);
using YsXSaveSessionResetFn = void(*)(uint64_t new_session, int writable, void* user);
struct YsXSaveServiceV1 {
    uint32_t size,version;
    uint32_t (*bind)(const char* mod_id,const char* key);
    int (*get)(const char* mod_id,const char* key,int64_t* value);
    int (*set)(const char* mod_id,const char* key,int64_t value);
    uint64_t (*revision)();
    // Nonpersistent serial of the last rising script edge. Zero after load or clear.
    uint64_t (*script_grant)(const char* owner,const char* key);
    // Optional bridge for standalone system_core (check size before calling).
    uint32_t (*alloc_runtime_handle)(YsXSaveHandleQueryFn query_fn, void* user);
    int (*session_state)(uint64_t* out_session, int* out_writable, int* out_in_load);
    void (*set_session_observer)(YsXSaveSessionResetFn fn, void* user);
    // Serialized bootstrap transaction. Check both fields before use.
    uint32_t (*begin_handles)();
    void (*finish_handles)(int commit);
    // Optional v1 tail: thread-safe read-only vanilla playthrough FlagStorage & InventoryMap queries.
    // Check size >= offsetof(YsXSaveServiceV1, read_vanilla_item_count) + sizeof(read_vanilla_item_count).
    int (*read_vanilla_flag)(uint32_t flag_id);
    uint32_t (*read_vanilla_item_count)(uint32_t item_id);
};
