#pragma once
#include <cstddef>
#include "ysx_mod_plugin.h"
namespace photo_keys {
enum : unsigned { F6=1, Insert=2, Both=3, Poll=4 };
inline unsigned bind(const YsXModHostAPI* api, YsXMod_Hotkey_Fn fn){
    if(api->api_version<12u)return Poll|Both;
    if(api->struct_size<offsetof(YsXModHostAPI,register_hotkey)+sizeof(api->register_hotkey)
       || !api->register_hotkey)return 0;
    unsigned keys=0;
    if(api->register_hotkey(api->mod_id,VK_F6,YSX_MOD_KEY_NONE,fn,nullptr))keys|=F6;
    if(api->register_hotkey(api->mod_id,VK_INSERT,YSX_MOD_KEY_NONE,fn,nullptr))keys|=Insert;
    return keys;
}
inline const wchar_t* label(unsigned keys){
    switch(keys & Both){
        case Both:return L"F6/Ins";
        case F6:return L"F6";
        case Insert:return L"Ins";
        default:return L"-";
    }
}
}
