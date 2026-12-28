// DLL integration fixture. Never use the game folder as the output directory.
#include <windows.h>
#include "ysx_registration.h"
#include "ysx_motion_service.h"
#include "ysx_music_service.h"
#include "ysx_media_service.h"
#include "ysx_content_service.h"
#include "ysx_world_service.h"
#include "ysx_save_service.h"
#include "ysx_system_service.h"
#include "ysx_lang_service.h"
#include "registry.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <vector>
#include <iostream>
namespace fs=std::filesystem;
std::map<std::string,const void*> services;
std::map<std::string,std::string> mods;
uint64_t rev=3;
YsXMod_VfsResolve_Fn resolver;
std::string root;
std::string bytes(fs::path file){
    std::ifstream in(file,std::ios::binary);assert(in);
    return {std::istreambuf_iterator<char>{in},{}};
}
int main(int argc,char** argv){
    assert(argc==5);
    auto dir=fs::absolute(argv[1]);
    assert(fs::is_regular_file(dir/"fixture.only")&&!fs::exists(dir/"ysx_pn.exe"));
    root=dir.u8string()+"\\";
    for(auto id:{"whitecat_ys9","mod_test_arena","zh_cn"})mods[id]=root+"YsX PN Mod\\mods\\"+id+"\\";
    auto cfg=dir/"YsX PN Mod/config";
    auto registration=cfg/"registration.ini";
    auto prior=fs::exists(registration)?bytes(registration):"";
    YsXSaveServiceV1 save{sizeof(save),1,[](const char*,const char*){return 0x11000000u;}};
    save.begin_handles=[](){return 0x11000000u;};
    save.finish_handles=[](int){};
    services["ysx.save"]=&save;
    YsXSystemV1 system{sizeof(system),1,[](const char*,const char*,const char*,const char*){return 0x11000001u;}};
    system.wall_predicates=[](char* who,size_t cap,char* cat,size_t n,uint32_t* a,uint32_t* b){
        strcpy_s(who,cap,"mod_test_arena");strcpy_s(cat,n,"movement.vertical");
        *a=0x11000001;*b=0x11000002;return 1;
    };
    system.rollback_handles=[](uint32_t){};
    services["ysx.system"]=&system;
    YsXLangServiceV1 lang{sizeof(lang),1,nullptr,[](const char* owner,const char* name,char* out,size_t n)->int{
        if(std::string(owner)!="zh_cn")return 0;
        auto path=std::string("YsX PN Mod\\mods\\zh_cn\\override\\")+name;
        return fs::exists(root+path)&&strcpy_s(out,n,path.c_str())==0;
    }};
    services["ysx.lang"]=&lang;
    YsXModHostAPI api{};
    api.struct_size=sizeof(api);api.api_version=YSX_MOD_PLUGIN_API_VERSION;
    api.initial_enabled=1;api.exe_dir=root.c_str();api.host_cap_flags=YSX_HOST_CAP_VFS;
    api.get_effective_mods_revision=[](){return rev;};
    static bool english=false;
    api.get_active_game_language=[](){return english?1:7;};
    api.get_active_language_provider=[](char* s,size_t n){return english?0:(strcpy_s(s,n,"zh_cn")==0?1:0);};
    api.log_warn=api.log_info=[](const char*,const char* key,const char* value){std::cerr<<key<<" "<<value<<std::endl;};
    api.enumerate_effective_mods_snapshot=[](YsXMod_EnumMod_Fn fn,void* ctx){
        for(auto& m:mods){
            YsXEffectiveModInfo row{};
            row.struct_size=sizeof(row);row.mod_dir=m.second.c_str();row.mod_id=m.first.c_str();
            row.index_override=m.first!="whitecat_ys9";row.provides_lang=m.first=="zh_cn"?"zh":"";
            fn(&row,ctx);
        }
        return rev;
    };
    api.enumerate_effective_mods=[](YsXMod_EnumMod_Fn,void*){return 0;};
    api.get_service=[](const char* k,uint32_t,uint32_t*){return services[k];};
    static std::map<std::string,std::string> owners;
    api.register_service=[](const char* owner,const char* k,uint32_t,const void* p){
        owners[k]=owner;services[k]=p;return 1;
    };
    api.unregister_services_by_mod=[](const char* owner){
        for(auto it=owners.begin();it!=owners.end();){
            if(it->second==owner){services.erase(it->first);it=owners.erase(it);}
            else ++it;
        }
    };
    static YsXMod_Present_Fn pump=nullptr;
    api.register_present_callback=[](const char* owner,YsXMod_Present_Fn fn){
        if(!strcmp(owner,"content_core"))pump=fn;
    };
    api.register_vfs_resolver=[](const char*,YsXMod_VfsResolve_Fn fn){resolver=fn;};
    auto boot=[](const char* path,YsXModHostAPI& a){
        auto h=LoadLibraryW(fs::absolute(path).c_str());assert(h);
        auto start=reinterpret_cast<YsXMod_Init_Fn>(GetProcAddress(h,"YsXMod_Init"));assert(start&&start(&a));
    };
    auto language=api;language.mod_id="lang_core";language.register_vfs_resolver=nullptr;
    boot(argv[4],language);
    services["ysx.lang"]=&lang; // Simulate the existing game provider for base tables.
    std::string home=root+"YsX PN Mod\\core_mod\\content_core\\";
    api.mod_id="content_core";api.mod_dir=home.c_str();boot(argv[2],api);
    assert(!resolver);
    auto content=static_cast<const YsXContentServiceV1*>(services.at("ysx.content"));
    assert(!content->lookup("mod_test_arena","item.bell"));
    auto media=static_cast<const YsXMediaV1*>(services.at("ysx.media"));
    char tempName[128]{};
    auto motion=static_cast<const YsXMotionV1*>(services.at("ysx.motion"));
    assert(!motion->lookup("whitecat_ys9","action.parry",tempName,sizeof(tempName)));
    char file[4096]{};
    assert(!media->resolve("whitecat_ys9","sfx.flash",file,sizeof(file))&&!*file);
    auto world=api;world.mod_id="world_core";boot(argv[3],world);
    assert(prior.empty()?!fs::exists(registration):bytes(registration)==prior);
    auto svc=static_cast<const YsXWorldServiceV1*>(services.at("ysx.world"));
    auto reg=static_cast<const YsXRegistrationV1*>(services.at("ysx.registration"));
    // Simulate the reward plugin looking up its item during initialization.
    assert(content->lookup("mod_test_arena","item.bell")==1800);
    assert(motion->lookup("other","whitecat_ys9/action.parry",file,sizeof(file))&&std::string(file)=="parry");
    assert(!motion->lookup("other","action.parry",file,sizeof(file))&&!*file);
    assert(!motion->lookup("mod_test_arena","item.bell",file,sizeof(file))&&!*file);
    assert(!motion->lookup("whitecat_ys9","action.wait",file,2)&&!*file);
    std::cout<<"PASS motion publication, typed lookup, owner and capacity"<<std::endl;
    if(fs::exists(dir/"media.only")){
        if(fs::exists(dir/"audio.only")){
            auto music=static_cast<const YsXMusicV1*>(services.at("ysx.music"));
            assert(pump&&!music->play("whitecat_ys9","sfx.flash",0,0,0));
            auto h=music->play("mod_test_arena","bgm.demo",1,0,0);
            assert(h);
            for(int i=0;i<150&&music->state(h)==1;++i){pump(nullptr,nullptr,nullptr,0,0);Sleep(20);}
            assert(music->state(h)==2);
            assert(music->pause(h,1));pump(nullptr,nullptr,nullptr,0,0);assert(music->state(h)==3);
            assert(music->pause(h,0));pump(nullptr,nullptr,nullptr,0,0);assert(music->state(h)==2);
            music->release_owner("mod_test_arena");pump(nullptr,nullptr,nullptr,0,0);
            assert(!music->state(h));
            std::cout<<"PASS muted DLL music service and owner release"<<std::endl;
        }
        auto flash=media->resolve("whitecat_ys9","sfx.flash",file,sizeof(file));
        assert(flash&&fs::u8path(file).filename()=="flash.wav");
        auto crush=media->resolve("other","whitecat_ys9/sfx.crush",file,sizeof(file));
        assert(crush&&flash!=crush&&fs::u8path(file).filename()=="crush.wav");
        assert(!media->resolve("other","sfx.flash",file,sizeof(file))&&!*file);
        assert(!media->resolve("whitecat_ys9","sfx.flash",file,2)&&!*file);
        assert(!media->resolve("mod_test_arena","item.bell",file,sizeof(file)));
        assert(!media->item_icon(1801,file,sizeof(file)));
        assert(media->item_icon(1800,file,sizeof(file))&&fs::u8path(file).filename()=="bell.png");
        assert(media->resolve("mod_test_arena","bgm.demo",file,sizeof(file)));
        std::cout<<"PASS media ownership, publication, icon binding and fallback\n";
    }
    assert(reg->map_ready("mod_test_arena","mp_mod_arena")&&!reg->map_ready("other","mp_mod_arena"));
    auto text=bytes(registration);
    ysx_ids::Registry ids;
    assert(ids.decode(text)&&!ids.decode(text+"garbage"));
    assert(ids.content.at("whitecat_ys9/model.whitecat")==9011);
    assert(ids.content.at("mod_test_arena/item.bell")==1800);
    assert(ids.areas.at("mod_test_arena/map.mod_arena")==250);
    assert(ids.events.at("mod_test_arena/event.arena_enter")==10000);
    auto route=[](const char* key){
        char out[1024]{};
        if(!resolver(key,0,out,sizeof(out)))std::cerr<<"missing "<<key<<std::endl;
        assert(*out&&fs::file_size(root+out)>0);
        return std::string(out);
    };
    auto old=route("table_eng/t_name.tbl");
    for(auto file:{"table/t_item.tbl","table/t_event.tbl","table/t_map_info.tbl","scene/mp_mod_arena.json",
                   "script/ani/c9011.dat","script/ani/c0000.dat","script/scena/mp_s0001.dat"}){
        auto mapped=route(file);
        assert(mapped.substr(0,mapped.find("gen_")+6)==old.substr(0,old.find("gen_")+6));
    }
    assert(bytes(root+route("scene/mp_mod_arena.json")).find("@id:")==std::string::npos);
    auto script=bytes(root+route("script/ani/c0000.dat"));
    auto count=[](const std::string& data,uint32_t id){
        std::string operand("\0\4",2);operand.append((const char*)&id,4);
        size_t occurrences=0;
        for(size_t i=0;(i=data.find(operand,i))!=std::string::npos;i+=6)++occurrences;
        return occurrences;
    };
    bool policy=fs::exists(dir/"YsX PN Mod/mods/mod_test_arena/systems.ini");
    assert(count(script,0x51000000)==1&&count(script,0x51000001)>=20);
    if(policy){
        for(auto locale:{"script","script_eng"}){
            auto path=std::string(locale)+"/ani/c0000.dat";
            auto data=bytes(root+route(path.c_str()));
            assert(count(data,0x51000002)>=20);
            std::ofstream(dir/(std::string(locale)+".out"),std::ios::binary)<<data;
        }
    }else assert(count(script,0x51000001)==20);
    auto source=bytes(dir/"YsX PN Mod/mods/mod_test_arena/patches/script/ani/c0000.dat");
    auto markers=[](const std::string& data,size_t limit){
        std::vector<size_t> hits;
        for(size_t i=0;(i=data.find(std::string("\0\4\xfe\xff\xff\x7f",6),i))<limit;i+=6)hits.push_back(i);
        return hits;
    };
    constexpr size_t retailSize=2487707;
    auto original=markers(source,retailSize);
    assert(original.size()==10&&markers(script,script.size())==original);
    assert(reg->content_ready("whitecat_ys9")&&!reg->content_ready("absent"));
    if(policy){
        auto ini=dir/"YsX PN Mod/mods/mod_test_arena/systems.ini";
        const auto good=bytes(ini);
        const auto prev=route("script/ani/c0000.dat");
        for(auto invalid:{
            "[map.foreign]\npolicy=inherit",
            "[map.mod_arena]\npolicy=inherit\ndeny_category=movement.typo",
            "[map.mod_arena]\npolicy=inherit\nrequire=mod_test_arena/system.wall_run",
            "[map.mod_arena]\npolicy=inherit\ntemporary_grant=unknown/system.wall_run",
            "[map.mod_arena]\npolicy=inherit\npolicy=allow_list",
            "[map.mod_arena]\npolicy=inherit\n[zone.x]\nmap=mod_arena\nbounds=0,0,0,1,nan,1",
            "[map.mod_arena]\npolicy=inherit\n[zone.x]\nmap=mod_arena\nbounds=0,0,0,1,0,1",
            "[map.mod_arena]\npolicy=allow_list\n[zone.x]\nmap=mod_arena\nbounds=0,0,0,1,1,1\ntemporary_grant=mod_test_arena/system.wall_run"
        }){
            std::ofstream(ini,std::ios::binary)<<invalid;
            assert(!svc->rebuild_world_cache());
            assert(bytes(registration)==text&&route("script/ani/c0000.dat")==prev);
        }
        std::ofstream(ini,std::ios::binary)<<good;
        std::cout<<"PASS 8 invalid policies retained previous scripts and registry\n";
    }
    auto bad=dir/"YsX PN Mod/mods/mod_test_arena/patches/mp_mod_arena.scpp";
    auto inaccessible=CreateFileW(bad.c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,0,nullptr);
    assert(inaccessible!=INVALID_HANDLE_VALUE);
    assert(!svc->rebuild_world_cache());
    assert(bytes(registration)==text&&route("table_eng/t_name.tbl")==old);
    CloseHandle(inaccessible);
    auto lock=CreateFileW((cfg/"registration.ini.lock").c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,0,nullptr);
    assert(lock!=INVALID_HANDLE_VALUE);
    assert(!svc->rebuild_world_cache());
    assert(bytes(registration)==text&&route("table_eng/t_name.tbl")==old);
    CloseHandle(lock);
    assert(svc->rebuild_world_cache()&&bytes(registration)==text);
    assert(route("table_eng/t_name.tbl")!=old);
    if(policy){
        auto ini=dir/"YsX PN Mod/mods/mod_test_arena/systems.ini";
        auto originalRules=bytes(ini);
        for(auto mode:{"training","puzzle"}){
            std::string cfg="[map.mod_arena]\npolicy=allow_list\n";
            if(!strcmp(mode,"training"))cfg+="allow=mod_test_arena/system.wall_run\ntemporary_grant=mod_test_arena/system.wall_run\nrequire=mod_test_arena/system.wall_run\n";
            std::ofstream(ini,std::ios::binary)<<cfg;
            assert(svc->rebuild_world_cache()&&bytes(registration)==text);
            for(auto locale:{"script","script_eng"}){
                auto key=std::string(locale)+"/ani/c0000.dat";
                std::ofstream(dir/(std::string(locale)+"."+mode+".out"),std::ios::binary)<<bytes(root+route(key.c_str()));
            }
        }
        std::ofstream(ini,std::ios::binary)<<originalRules;
        assert(svc->rebuild_world_cache()&&bytes(registration)==text);
        assert(bytes(root+route("script/ani/c0000.dat"))==script);
    }
    if(fs::exists(dir/"YsX PN Mod/mods/whitecat_ys9/dialogue.ini")){
        auto contains=[&](const char* file,const char* value){
            auto data=bytes(root+route(file));
            if(data.find(value)==std::string::npos)std::cerr<<"Missing "<<file<<" "<<value<<std::endl;
            assert(data.find(value)!=std::string::npos);
        };
        auto checkLabels=[&](){
            contains("table_eng/t_name.tbl",english?"White Cat":"白猫");
            contains("table_eng/t_item.tbl",english?"White Cat's Silver Bell":"白猫的银铃");
            contains("table_eng/t_event.tbl",english?"Entering the Test Arena":"进入测试竞技场");
            contains("table_eng/t_map_info.tbl",english?"Test Arena":"测试竞技场");
            assert(bytes(registration)==text);
        };
        checkLabels();
        english=true;
        assert(svc->rebuild_world_cache());
        checkLabels();
        auto before=route("table_eng/t_item.tbl");
        auto labels=dir/"YsX PN Mod/mods/whitecat_ys9/locales/en.ini";
        auto good=bytes(labels);
        std::ofstream(labels,std::ios::binary)<<"character.whitecat.name=bad {control}";
        assert(!svc->rebuild_world_cache());
        assert(route("table_eng/t_item.tbl")==before);
        std::ofstream(labels,std::ios::binary)<<good;
        english=false;
        assert(svc->rebuild_world_cache());
        checkLabels();
        std::cout<<"PASS bilingual labels, rejected catalogue rollback and stable IDs\n";
    }
    std::cout<<"PASS unified DLL publication, ownership, IDs, cross-core routes and lock rollback\n";
}
