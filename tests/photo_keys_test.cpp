#include <windows.h>
#include <cassert>
#include <cwchar>
#include "ysx_optional_api.h"
#include "plugins/photo_mode/hotkeys.h"
static unsigned mask=0, calls=0;
int main(){
    YsXModHostAPI api{};
    api.struct_size=sizeof(api);
    api.api_version=11;
    assert(photo_keys::bind(&api,nullptr)==(photo_keys::Poll|photo_keys::Both));
    api.api_version=12;
    assert(!photo_keys::bind(&api,nullptr) && !YsXCanClaimPatch(&api));
    api.claim_code_patch=[](const char*,uintptr_t,size_t,const char*){return 1;};
    api.register_hotkey=[](const char*,uint32_t k,uint32_t,YsXMod_Hotkey_Fn,void*)->uint32_t{
        ++calls;
        return mask & (k==VK_F6 ? 1u:2u);
    };
    api.struct_size=offsetof(YsXModHostAPI,claim_code_patch);
    assert(!YsXCanClaimPatch(&api) && !photo_keys::bind(&api,nullptr) && !calls);
    api.struct_size=offsetof(YsXModHostAPI,register_hotkey);
    assert(YsXCanClaimPatch(&api) && !photo_keys::bind(&api,nullptr) && !calls);
    api.struct_size=sizeof(api);
    const wchar_t* labels[]={L"-",L"F6",L"Ins",L"F6/Ins"};
    for(mask=0;mask<4;++mask){
        auto keys=photo_keys::bind(&api,nullptr);
        assert(keys==mask && !(keys & photo_keys::Poll));
        assert(!wcscmp(labels[mask],photo_keys::label(keys)));
    }
    assert(calls==8);
}
