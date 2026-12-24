#pragma once
#include "ysx_mod_plugin.h"
// key: kind.local_key or owner/kind.local_key. Zero means unresolved.
struct YsXContentServiceV1 {
    uint32_t size,version;
    uint32_t (*lookup)(const char* owner,const char* key);
};
