#pragma once
#include "ysx_mod_plugin.h"
struct YsXLangServiceV1 {
    uint32_t size, version;
    int32_t (*register_pack)(const YsXModHostAPI*,const YsXCustomLanguageDesc*);
    int (*lookup)(const char* owner,const char* logical_path,char* out,size_t capacity);
    // Publish a derived file only if its base is still the current provider entry.
    int (*publish)(const YsXModHostAPI*, const char* owner, const char* path,
                   const char* expected_base, const char* patch_relative);
};
