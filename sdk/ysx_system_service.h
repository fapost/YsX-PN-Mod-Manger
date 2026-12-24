#pragma once
#include "ysx_mod_plugin.h"
// All strings are UTF-8. Lists are comma-separated fully qualified symbols.
// A map adapter must close its token on exit/death/title or interruption.
// Never use asset requests as scene-enter signals.
enum YsXPolicy { YSX_INHERIT, YSX_DENY_EXTERNAL, YSX_ALLOW_LIST };
struct YsXSystemRule {
    uint32_t size, policy;
    const char *allow,*deny,*deny_categories,*temporary_grant,*require;
};
// Read-only. Counts are permission checks within this scope, not action starts.
// Automatic zone denials can occur in the player script before a service query.
struct YsXWallSnapshot {
    uint32_t size,ready,unlocked,base_allowed,explicit_scope,explicit_grant;
    uint64_t session,checks,temporary_checks;
};
struct YsXSystemV1 {
    uint32_t size, version;
    uint32_t (*define)(const char* owner,const char* key,const char* category,const char* unlock_key);
    uint64_t (*enter)(const char* owner,const char* map,const YsXSystemRule* rule);
    int (*zone)(uint64_t token,const char* zone,const YsXSystemRule* rule); // null removes the zone
    int (*leave)(uint64_t token);
    int (*allowed)(uint32_t handle);
    // World compiler only. The second predicate checks hard permissions
    // after the script has established eligibility for this one evaluation.
    int (*wall_predicates)(char* owner,size_t owner_cap,char* category,size_t category_cap,
                           uint32_t* normal,uint32_t* eligible);
    int (*wall_snapshot)(YsXWallSnapshot* out);
    // Optional trailing APIs for standalone abilities (e.g. god_mode, one_hit_999999)
    // that do not require a save unlock flag (check size >= offsetof + sizeof).
    uint32_t (*define_ability)(const char* owner,const char* key,const char* category,
                               const char* unlock_key_or_null,int initial_enabled);
    int (*set_enabled)(uint32_t handle,int enabled);
    int (*check_ability)(uint32_t handle);
    // Undo provisional script providers only, before save_core releases the handles.
    void (*rollback_handles)(uint32_t first_handle);
};
