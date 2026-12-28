// Run with a local candidate build and an older v13 build. No game or assets.
#include "ysx_mod_plugin.h"
#include <windows.h>
#include <filesystem>
#include <cassert>
#include <cstdio>
#include <cstring>

namespace fs=std::filesystem;
static int registrations=0, scans=0;
static bool present=false, conflict=false;
static YsXModHostAPI api{};
static void test(const fs::path& dir,const char* folder,const char* id,bool old=false) {
    const auto dll=fs::absolute(dir/"plugins"/folder/"plugin.dll");
    for(int pass=0; pass<2; ++pass) {
        HMODULE handle=LoadLibraryW(dll.c_str());
        assert(handle);
        auto init=(YsXMod_Init_Fn)GetProcAddress(handle,"YsXMod_Init");
        auto stop=(YsXMod_Shutdown_Fn)GetProcAddress(handle,"YsXMod_Shutdown");
        assert(init);
        api.mod_id=id;
        api.initial_enabled=0;
        api.struct_size=old || pass ? sizeof(api) : offsetof(YsXModHostAPI,query_compat);
        scans=0;
        if(!strcmp(folder,"core_ui")){
            assert(stop);
            assert(init(&api) && !registrations && !scans && !present);
            stop();
            api.initial_enabled=1;
            conflict=true;
            assert(!init(&api) && !registrations && !present);
            conflict=false;
            assert(init(&api) && registrations==2 && present && scans);
            stop();
        } else if(!strcmp(folder,"dana_karja")){
            assert(init(&api) && !scans);
            if(stop)stop();
            api.initial_enabled=1;
            assert(!init(&api)); // character service absent
        } else {
            api.initial_enabled=1;
            assert(!init(&api)); // missing UI or no matching native sites
            if(strcmp(folder,"exp_hud"))assert(scans);
        }
        assert(!registrations && !present);
        assert(FreeLibrary(handle));
    }
}
int wmain(int argc,wchar_t** argv) {
    assert(argc==3);
    api.api_version=13;
    api.mod_dir=api.exe_dir=".\\";
    api.log_info=api.log_warn=[](const char*,const char*,const char*){};
    api.report_status=[](const char*,int,const char*){};
    api.scan_text=[](const char*,const char*,size_t* count)->uintptr_t{++scans;if(count)*count=0;return 0;};
    api.alloc_near_exec=[](uintptr_t,size_t)->void*{assert(false);return nullptr;};
    api.register_service=[](const char*,const char*,uint32_t,const void*){
        if(conflict && registrations)return 0;
        ++registrations;return 1;
    };
    api.get_service=[](const char*,uint32_t,uint32_t*)->const void*{return nullptr;};
    api.register_present_callback=[](const char*,YsXMod_Present_Fn cb){present=cb!=nullptr;};
    api.unregister_services_by_mod=[](const char*){registrations=0;};
    api.query_compat=[](const char*,const char*)->int{return YSX_COMPAT_MISSING;};
    test(argv[2],"core_ui","ui_core",true);
    test(argv[1],"core_ui","ui_core");
    for(auto id:{"photo_mode","exp_hud","dana_karja","god_mode","one_hit_999999"})test(argv[1],id,id);
    puts("PASS v13 legacy UI, candidate UI conflict/restart, 5 optional plugin fallback paths x2");
}
