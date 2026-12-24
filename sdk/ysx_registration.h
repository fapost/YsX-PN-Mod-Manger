#pragma once
#include "ysx_mod_plugin.h"
// Bootstrap-only staging. All borrowed buffers are read synchronously.
// The world publisher is the only writer of the combined ID file.
using YsXStageFile = int(*)(const char* route, const void* data, size_t length, void* context);
using YsXQuarantineVisitor = void(*)(const char* mod_id, const char* stage, const char* reason, void* context);
using YsXRegEntryVisitor = void(*)(const char* category, const char* key, const char* value, const char* owner, void* context);
struct YsXContentStageV1 {
    uint32_t size, version;
    const char* (*assignments)();
    int (*emit)(YsXStageFile, void*);
    int (*matches_owners)();
    uint32_t (*lookup)(const char* owner,const char* symbol); // only for merge-time relocations
    // Optional trailing diagnostics (check size >= offsetof + sizeof before calling).
    int (*is_quarantined)(const char* mod_id);
    void (*visit_quarantined)(YsXQuarantineVisitor visitor, void* context);
    // Synchronous bootstrap only. Filter before tables, bindings and handles are committed.
    int (*finalize)(const char* const* excluded,size_t count);
    void (*finish)(int commit);
    int (*contributes)(const char* owner);
};
// This service never returns a route from an unpublished generation.
struct YsXRegistrationV1 {
    uint32_t size, version;
    int (*map_ready)(const char* owner,const char* map);
    int (*content_ready)(const char* owner);
    // Optional trailing diagnostics (check size >= offsetof + sizeof before calling).
    uint64_t (*generation)();
    void (*visit_entries)(YsXRegEntryVisitor visitor, void* context);
};
