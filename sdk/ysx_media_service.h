#pragma once
#include "ysx_mod_plugin.h"
// content_core owns the registry. Output is an absolute UTF-8 filename.
// The result is a typed MOD ID, never an engine audio or atlas index.
// Zero means unavailable, unpublished, invalid or insufficient space.
struct YsXMediaV1 {
    uint32_t size,version;
    uint32_t (*resolve)(const char* owner,const char* symbol,char* path,size_t capacity);
    // item.foo -> icon.foo in the same owning package. Zero keeps the stock icon.
    uint32_t (*item_icon)(uint32_t item,char* path,size_t capacity);
};
