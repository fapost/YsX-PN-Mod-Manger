#pragma once
#include <cstddef>
#include "ysx_mod_plugin.h"

inline bool YsXCanClaimPatch(const YsXModHostAPI* api) {
    return api && api->api_version >= 12u &&
        api->struct_size >= offsetof(YsXModHostAPI, claim_code_patch) + sizeof(api->claim_code_patch) &&
        api->claim_code_patch;
}
