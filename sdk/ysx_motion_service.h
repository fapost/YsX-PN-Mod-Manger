#pragma once
#include "ysx_mod_plugin.h"
// Returns the published action ID and declared clip name, not a playback command.
// Zero leaves the buffer empty. Rig compatibility is checked by the SDK converter.
struct YsXMotionV1 {
    uint32_t size,version;
    uint32_t (*lookup)(const char* owner,const char* symbol,char* clip,size_t capacity);
};
