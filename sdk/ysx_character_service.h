#pragma once
#include "ysx_mod_plugin.h"
struct YsXCharacterServiceV1 {
    uint32_t size, version;
    int (*owner)(const char* logical_path, char* out, size_t capacity);
};
