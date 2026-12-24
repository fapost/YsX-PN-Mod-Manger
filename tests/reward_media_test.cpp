// Run against the arena reward DLL with a simulated host. No game process.
#include <windows.h>
#include "ysx_content_service.h"
#include "ysx_save_service.h"
#include "ysx_music_service.h"
#include "ysx_ui_service.h"
#include "ysx_item_image.h"
#include "ysx_word_service.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <filesystem>
static uint64_t serial=1,edge=0;
static bool owned=false,wasRead=false,newBell=false;
static int previews=0,played=0,stopped=0,updates=0;
static int32_t activeLang=7;
static std::string activeProvider="zh_cn";
static std::string lastCategory,lastName,lastSubtitle,lastDesc;
static bool wordServiceOk=true;
static YsXMod_Present_Fn callback;
static YsXMod_ItemConfirm_Fn confirm;
static YsXContentServiceV1 content{sizeof(content),1,[](const char*,const char*){return 1800u;}};
static YsXSaveServiceV1 save{sizeof(save),1,nullptr,
    [](const char*,const char* k,int64_t* v){*v=!strcmp(k,"flag.bell")?owned:wasRead;return 1;},
    [](const char*,const char* k,int64_t v){assert(!strcmp(k,"item.bell.read"));wasRead=v!=0;++serial;return 1;},[](){return serial;},
    [](const char*,const char*){return edge;}};
static YsXItemImageV1 image{sizeof(image),1,[](uint32_t id){return int(id==1800);},
    [](uint32_t id,uint32_t ms){assert(id==1800&&ms);++previews;return 1;},[](uint32_t){}};
static void captureDesc(const YsXModItemDesc* d){
    lastCategory=d->category_utf8?d->category_utf8:"";
    lastName=d->name_utf8?d->name_utf8:"";
    lastSubtitle=d->subtitle_utf8?d->subtitle_utf8:"";
    lastDesc=d->description_utf8?d->description_utf8:"";
}
static YsXUiServiceV1 ui{sizeof(ui),1,[](){return 1;},
    [](const YsXModItemDesc* d){confirm=d->on_confirm;captureDesc(d);return 0x90000001u;},
    [](uint32_t id,const YsXModItemDesc* d){assert(id==0x90000001u);captureDesc(d);++updates;return 1;},
    [](uint32_t){return 1;}};
static YsXMusicV1 music{sizeof(music),1,
    [](const char*,const char* key,int,float,uint32_t)->uint64_t{assert(!strcmp(key,"bgm.bell"));return ++played;},
    nullptr,nullptr,[](uint64_t,uint32_t){++stopped;return 1;}};
static YsXWordV1 wordSvc{sizeof(wordSvc),1,
    [](const char* owner,int32_t lang,const char* provider,YsXWordSink sink,void* user)->int{
        assert(!strcmp(owner,"mod_test_arena"));
        if(!wordServiceOk)return 0;
        const bool en=(lang==1&&(!provider||!*provider));
        if(en){
            sink("item.bell.type","Key Item",user);
            sink("item.bell.name","White Cat's Silver Bell",user);
            sink("item.bell.subtitle","Memento of the Lighthouse Duel",user);
            sink("item.bell.description","A silver bell from White Cat.",user);
        }else{
            sink("item.bell.type",u8"剧情道具",user);
            sink("item.bell.name",u8"白猫的银铃",user);
            sink("item.bell.subtitle",u8"大灯塔的切磋纪念",user);
            sink("item.bell.description",u8"白猫赠予的银铃。",user);
        }
        return 1;
    }};
int main(int argc,char** argv){
    ui.set_item_new=[](const char* owner,uint32_t id,int unread){
        assert(!strcmp(owner,"mod_test_arena")&&id==0x90000001u);
        newBell=unread!=0;return 1;
    };
    static int configured=-1;
    ui.set_item_usable=[](const char* owner,uint32_t id,int enabled){
        assert(!strcmp(owner,"mod_test_arena")&&id==0x90000001u);
        configured=enabled;return 1;
    };
    assert(argc==2);
    YsXModHostAPI host{};host.api_version=YSX_MOD_PLUGIN_API_VERSION;host.mod_id="mod_test_arena";
    const auto directory=std::filesystem::absolute(argv[1]).parent_path().u8string();
    host.mod_dir=directory.c_str();
    host.get_active_game_language=[](){return activeLang;};
    host.get_active_language_provider=[](char* out,size_t cap)->int{
        if(activeProvider.empty())return 0;
        return strcpy_s(out,cap,activeProvider.c_str())==0?1:0;
    };
    host.get_service=[](const char* key,uint32_t,uint32_t*)->const void*{
        if(!strcmp(key,"ysx.music"))return &music;
        if(!strcmp(key,"ysx.item_image"))return &image;
        if(!strcmp(key,"ysx.ui"))return &ui;
        if(!strcmp(key,"ysx.content"))return &content;
        if(!strcmp(key,"ysx.save"))return &save;
        if(!strcmp(key,"ysx.word"))return &wordSvc;
        return nullptr;
    };
    host.register_vfs_resolver=[](const char*,YsXMod_VfsResolve_Fn){};
    host.register_present_callback=[](const char*,YsXMod_Present_Fn fn){callback=fn;};
    host.log_info=[](const char*,const char*,const char*){};
    auto module=LoadLibraryA(argv[1]);assert(module);
    auto init=reinterpret_cast<YsXMod_Init_Fn>(GetProcAddress(module,"YsXMod_Init"));
    assert(init&&init(&host));
    auto frame=[](){++serial;callback(nullptr,nullptr,nullptr,0,0);};
    auto idleFrame=[](){callback(nullptr,nullptr,nullptr,0,0);};
    frame();owned=true;frame();assert(!previews&&!played&&confirm&&newBell);
    assert(lastName==u8"白猫的银铃"&&lastCategory==u8"剧情道具"&&lastSubtitle==u8"大灯塔的切磋纪念"&&updates==0);
    // Live language switch without save revision change updates the MOD item in place.
    activeLang=1;activeProvider.clear();idleFrame();
    assert(updates==1&&lastName=="White Cat's Silver Bell"&&lastCategory=="Key Item"&&lastSubtitle=="Memento of the Lighthouse Duel");
    idleFrame();assert(updates==1);
    activeLang=7;activeProvider="zh_cn";idleFrame();
    assert(updates==2&&lastName==u8"白猫的银铃"&&lastCategory==u8"剧情道具");
    // Word service failure falls back cleanly to built-in defaults.
    wordServiceOk=false;activeLang=1;activeProvider.clear();idleFrame();
    assert(updates==3&&lastName==u8"白猫的银铃");
    wordServiceOk=true;activeLang=1;activeProvider="";idleFrame();
    assert(updates==3); // Same locale already applied; switch to refresh.
    activeLang=7;activeProvider="zh_cn";idleFrame();
    assert(updates==4&&lastName==u8"白猫的银铃");
    assert(configured==int(GetPrivateProfileIntW(L"usable",L"item.bell",1,
        (std::filesystem::u8path(directory)/L"item_use.ini").c_str())!=0));
    assert(newBell&&!wasRead);
    confirm(0x90000001,nullptr);assert(wasRead&&!newBell);
    frame();assert(!newBell);assert(previews==1&&!played);
    owned=false;frame();wasRead=false;owned=true;edge=25;frame();frame();assert(newBell&&!wasRead);
    assert(previews==2&&played==1&&!stopped);
    edge=0;frame();assert(stopped==1&&previews==2&&played==1);
    reinterpret_cast<YsXMod_Shutdown_Fn>(GetProcAddress(module,"YsXMod_Shutdown"))();
    assert(!callback);FreeLibrary(module);
    puts("PASS reward DLL, bilingual MOD-tab live switch, fallback, confirmation, one-shot grant, reload stops music");
}
