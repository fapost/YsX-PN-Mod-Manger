#include "ysx_saved_item.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <atomic>
#include <cmath>
#include <mutex>
#include "ysx_patch_transaction.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <vector>
#include <string>
#include <cstdio>
#include "ysx_ui_service.h"
#include "ysx_item_image.h"
#include "ysx_music_service.h"
#include "ysx_content_service.h"
#include "ysx_word_service.h"
namespace {
const YsXModHostAPI* host{};
const YsXUiServiceV1* ui{};

const YsXSaveServiceV1* saves{};
const YsXWordV1* words{};
uint64_t seen=0;
uint32_t item=0;
int32_t appliedLang=-2;
std::string appliedProvider;
std::atomic<int> climbed{0};
int resolve(const char* p,int,char*,size_t) {
    if (p && (!_stricmp(p,"vfx/battle/wc_wall_step3.vfx") || !_stricmp(p,"vfx\\battle\\wc_wall_step3.vfx"))) climbed=4;
    if (p && (!_stricmp(p,"vfx/battle/wc_wall_step12.vfx") || !_stricmp(p,"vfx\\battle\\wc_wall_step12.vfx"))) climbed=13;
    if (p && (!_stricmp(p,"vfx/battle/wc_wall_dash.vfx") || !_stricmp(p,"vfx\\battle\\wc_wall_dash.vfx"))) climbed=1;
    return 0;
}
const YsXItemImageV1* images{};
const YsXMusicV1* music{};
uint32_t contentId=0;
ysx::GrantCursor grants;
uint64_t track=0,deadline=0;
void preview(uint32_t,void*){
    if(images)images->show(contentId,2600);
}
ysx::SavedItem bell(){
    return {saves,ui,host->mod_id,"flag.bell","item.bell.read"};
}
void inspectBell(uint32_t id,void*){
    bell().confirm(id);
    preview(id,nullptr);
}
void finish(){
    if(track&&music)music->stop(track,450);
    track=0;
    if(images)images->hide(contentId);
}
struct BellText {
    std::string category{u8"剧情道具"};
    std::string name{u8"白猫的银铃"};
    std::string subtitle{u8"大灯塔的切磋纪念"};
    std::string description{u8"白猫赠予的银铃。贴着墙起跳，持续朝墙移动即可沿墙奔跑。"};
};
void currentLocale(int32_t& lang,std::string& provider){
    lang=(host&&host->get_active_game_language)?host->get_active_game_language():-1;
    provider.clear();
    if(host&&host->api_version>=11&&host->get_active_language_provider){
        char buf[128]{};
        if(host->get_active_language_provider(buf,sizeof(buf)))provider=buf;
    }
}
BellText resolveText(int32_t lang,const std::string& provider){
    BellText out;
    if(!words||!words->catalogue||!host||!host->mod_id)return out;
    std::map<std::string,std::string> dict;
    if(!words->catalogue(host->mod_id,lang,provider.c_str(),[](const char* k,const char* v,void* ctx){
        if(!k||!v)return 1;
        if(std::strncmp(k,"item.bell.",10)==0)static_cast<std::map<std::string,std::string>*>(ctx)->emplace(k,v);
        return 1;
    },&dict))return out;
    auto pick=[&](const char* key,std::string& field){
        auto it=dict.find(key);
        if(it!=dict.end()&&!it->second.empty())field=it->second;
    };
    pick("item.bell.type",out.category);
    pick("item.bell.name",out.name);
    pick("item.bell.subtitle",out.subtitle);
    pick("item.bell.description",out.description);
    return out;
}
YsXModItemDesc makeDesc(const BellText& t){
    return YsXModItemDesc{sizeof(YsXModItemDesc),host->mod_id,0x15B,1,
        t.category.c_str(),t.name.c_str(),t.subtitle.c_str(),t.description.c_str(),
        inspectBell,nullptr};
}
bool grant() {
    if (item) return true;
    int32_t lang=-1;std::string provider;
    currentLocale(lang,provider);
    BellText text=resolveText(lang,provider);
    YsXModItemDesc d=makeDesc(text);
    item=ui->register_mod_item(&d);
    if (item) {
        if(ui->struct_size>=offsetof(YsXUiServiceV1,set_item_usable)+sizeof(ui->set_item_usable)
            && ui->set_item_usable && host->mod_dir){
            auto config=std::filesystem::u8path(host->mod_dir)/L"item_use.ini";
            const bool enable=GetPrivateProfileIntW(L"usable",L"item.bell",1,config.c_str())!=0;
            bell().setUsable(item,enable);
        }
        appliedLang=lang;
        appliedProvider=provider;
        host->log_info("WC_DUEL","ITEM_READY","Silver bell registered on the MOD tab.");
    }
    return item!=0;
}
void syncLocale(){
    if(!item||!words||!ui||!ui->update_mod_item)return;
    int32_t lang=-1;std::string provider;
    currentLocale(lang,provider);
    if(lang==appliedLang&&provider==appliedProvider)return;
    BellText text=resolveText(lang,provider);
    YsXModItemDesc d=makeDesc(text);
    if(ui->update_mod_item(item,&d)){
        appliedLang=lang;
        appliedProvider=provider;
        host->log_info("WC_DUEL","ITEM_LOCALE",provider.empty()?std::to_string(lang).c_str():provider.c_str());
    }
}
// Temporary QA shortcut, local to mod_test_arena. Same scene_load request
// as the cabin door's SYS(0C,0C,2). No changes to quest or reward flags.
struct SceneRequest {
    const char* map;
    const char* reserved;
    const char* entry;
    uint64_t extra[2];
    const float* position;
    const float* secondary;
    const float* facing;
    uint64_t tail[3];
};
static_assert(sizeof(SceneRequest)==0x58);
using ReserveScene=void(*)(void*,const SceneRequest*,bool,bool,bool,bool);
ReserveScene reserveScene{};
uint8_t** gamePtr{};
uint32_t shortcut{};
std::atomic<bool> requested{};
void requestArena(uint32_t key,uint32_t mods,void*){
    if(key==VK_F9 && !mods)requested.store(true);
}
static_assert(offsetof(SceneRequest,position)==0x28 && offsetof(SceneRequest,facing)==0x38);
struct Origin {
    uint64_t session{};
    char map[128]{};
    float xyz[3]{};
    float yaw{};
};
Origin origin{};
std::mutex tripLock;
ysx_patch::PatchTransaction sceneCalls;
const char* currentMap(uint8_t* game){
    auto scene=*reinterpret_cast<uint8_t**>(game);
    if(!scene)return nullptr;
    auto source=*reinterpret_cast<void**>(scene+0x170);
    using SceneName=const char*(*)(void*);
    return source?(*reinterpret_cast<SceneName**>(source))[2](source):reinterpret_cast<const char*>(scene+8);
}
void tracePoint(const char* code,const Origin& point){
    char msg[256]{};
    snprintf(msg,sizeof(msg),"%s xyz=(%.3f %.3f %.3f) yaw=%.3f",point.map,
        point.xyz[0],point.xyz[1],point.xyz[2],point.yaw);
    host->log_info("WC_DUEL",code,msg);
}
// Only scene_load from the mod exit may consume the F9 return point.
// A normal cabin-door entry or another scripted transfer discards it.
void scriptedTravel(void* game,const SceneRequest* req,bool a,bool b,bool c,bool d){
    Origin point{};
    {
        std::lock_guard<std::mutex> guard(tripLock);
        point=origin;
        origin={};
    }
    if(point.session && req && req->map && req->entry && game &&
       !_stricmp(req->map,"mp_s0001") && !_stricmp(req->entry,"entry_mod_return")){
        uint64_t session=0;
        int writable=0,loading=0;
        const char* map=currentMap(static_cast<uint8_t*>(game));
        if(map && !_stricmp(map,"mp_mod_arena") && saves->session_state(&session,&writable,&loading)
           && session==point.session && writable && !loading){
            SceneRequest back{};
            back.map=point.map;
            back.position=point.xyz;
            back.facing=&point.yaw;
            tracePoint("ARENA_RETURN",point);
            reserveScene(game,&back,a,b,c,d);
            return;
        }
        host->log_info("WC_DUEL","ARENA_FALLBACK","Origin no longer belongs to this session.");
    }
    reserveScene(game,req,a,b,c,d);
}
bool bindExit(uintptr_t next){
    if(!host->alloc_near_exec)return false;
    auto stub=static_cast<uint8_t*>(host->alloc_near_exec(next,14));
    if(!stub)return false;
    const uint8_t jump[]={0xff,0x25,0,0,0,0};
    auto callback=&scriptedTravel;
    memcpy(stub,jump,sizeof(jump));
    memcpy(stub+sizeof(jump),&callback,sizeof(callback));
    if(!ysx_patch::TightenExecPage(stub,14))return false;
    sceneCalls.Begin();
    return sceneCalls.StageDisp32("arena_script_exit",next-4,next,reinterpret_cast<uintptr_t>(stub))
        && sceneCalls.ApplyAll();
}
void setupShortcut(){
    if(host->api_version<12 || host->struct_size<offsetof(YsXModHostAPI,unregister_hotkey)+sizeof(host->unregister_hotkey)
        || !host->register_hotkey || !host->unregister_hotkey || !host->scan_text ||
        saves->size<offsetof(YsXSaveServiceV1,session_state)+sizeof(saves->session_state)||!saves->session_state)return;
    size_t matches=0;
    const auto site=host->scan_text("arena_scene_load",
        "48 8B 0D ?? ?? ?? ?? 48 8D 54 24 30 0F 57 C0 88 44 24 28 0F 57 C9 48 89 44 24 48 45 33 C9 88 44 24 50 41 B0 01 88 44 24 20 F3 0F 7F 44 24 58 F3 0F 7F 4C 24 68 F3 0F 7F 44 24 78 E8 ?? ?? ?? ??",&matches);
    if(!site||matches!=1)return;
    auto pc=[](uintptr_t end){int32_t off;memcpy(&off,reinterpret_cast<void*>(end-4),4);return end+off;};
    const auto base=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if(site!=base+0x4C3949 || pc(site+7)!=base+0xD2A0E8 || pc(site+64)!=base+0x2FE860)return;
    gamePtr=reinterpret_cast<uint8_t**>(pc(site+7));
    reserveScene=reinterpret_cast<ReserveScene>(pc(site+64));
    if(!bindExit(site+64)){
        host->log_info("WC_DUEL","ARENA_SKIP","Return route unavailable. F9 disabled.");
        return;
    }
    shortcut=host->register_hotkey(host->mod_id,VK_F9,YSX_MOD_KEY_NONE,requestArena,nullptr);
    if(!shortcut)sceneCalls.Rollback();
    host->log_info("WC_DUEL","ARENA_F9",shortcut?"Temporary arena shortcut ready.":"F9 unavailable.");
}
void processShortcut(){
    if(!requested.exchange(false)||!gamePtr||!reserveScene)return;
    uint64_t session=0; int writable=0,loading=0;
    auto game=*gamePtr;
    // Active map, no outstanding load. Drop blocked presses; never replay later.
    // CGame+18h is only the *pending* scene name. The active scene owns the current name.
    if(!saves->session_state(&session,&writable,&loading)||!session||!writable||loading||
       !game||!*reinterpret_cast<void**>(game)||game[0xC1]){
        host->log_info("WC_DUEL","ARENA_SKIP","No writable session or load in progress.");return;
    }
    if(*reinterpret_cast<int*>(game+0x1B960)==1 ||
       *reinterpret_cast<uint64_t*>(game+0x1D170) || *reinterpret_cast<uint64_t*>(game+0x1D188)){
        host->log_info("WC_DUEL","ARENA_SKIP","Close the current menu first.");return;
    }
    auto map=currentMap(game);
    if(!map||_strnicmp(map,"mp_",3)||
       !_stricmp(map,"mp_mod_arena")){
        host->log_info("WC_DUEL","ARENA_SKIP","Not in another loaded playable map.");return;
    }
    // Copy the same active player transform as the native scene return path.
    auto player=*reinterpret_cast<uint8_t**>(game+0x20140);
    Origin point{};
    if(!player || strnlen(map,sizeof(point.map))>=sizeof(point.map)){
        host->log_info("WC_DUEL","ARENA_SKIP","No valid return point.");return;
    }
    point.session=session;
    strcpy_s(point.map,map);
    memcpy(point.xyz,player+0xF0,sizeof(point.xyz));
    memcpy(&point.yaw,player+0xA64,sizeof(point.yaw));
    if(!std::isfinite(point.yaw)||!std::isfinite(point.xyz[0])||
       !std::isfinite(point.xyz[1])||!std::isfinite(point.xyz[2])){
        host->log_info("WC_DUEL","ARENA_SKIP","Invalid player transform.");return;
    }
    {
        std::lock_guard<std::mutex> guard(tripLock);
        origin=point;
    }
    tracePoint("ARENA_ORIGIN",point);
    SceneRequest req{};
    req.map="mp_mod_arena";
    req.entry="entry_start";
    host->log_info("WC_DUEL","ARENA_LOAD","mp_mod_arena / entry_start");
    reserveScene(game,&req,true,false,false,false);
}
void present(void*,void*,void*,int,int) {
    processShortcut();
    if(int step=climbed.exchange(0)) host->log_info("WC_DUEL","WALL_DASH",step==1?"Wall run started.":step==4?"Climbing, step 4.":"Climbing, step 13.");
    if(track&&GetTickCount64()>=deadline){music->stop(track,700);track=0;}
    const auto rev=saves->revision();
    if(seen==rev){
        syncLocale();
        return;
    }
    const bool value=bell().owned();
    auto current=bell().grantSerial();
    if(!value||(!current&&grants.previous))finish();
    if(value){
        if(!grant())return;
        bell().syncNew(item);
        syncLocale();
        if(grants.consume(current)){
            finish();preview(0,nullptr);
            if(music)track=music->play(host->mod_id,"bgm.bell",0,.65f,200);
            deadline=GetTickCount64()+6000;
        }
    }else if(item){
        if(!ui->unregister_mod_item(item))return;
        item=0;
        appliedLang=-2;
        appliedProvider.clear();
        host->log_info("WC_DUEL","ITEM_OFF","Current save has no bell.");
    }
    if(!value)grants.consume(current);
    seen=rev;
}
}
extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api) {
    if (!api || api->api_version<9 || !api->get_service || !api->register_vfs_resolver || !api->register_present_callback) return 0;
    host=api;
    saves=static_cast<const YsXSaveServiceV1*>(api->get_service("ysx.save",1,nullptr));
    if(!saves||saves->size<offsetof(YsXSaveServiceV1,script_grant)+sizeof(saves->script_grant)||!saves->get||!saves->revision||!saves->script_grant)return 0;
    auto content=static_cast<const YsXContentServiceV1*>(api->get_service("ysx.content",1,nullptr));
    if(!content||!(contentId=content->lookup(host->mod_id,"item.bell"))||!saves->script_grant)return 0;
    grants.previous=bell().grantSerial();
    images=static_cast<const YsXItemImageV1*>(api->get_service("ysx.item_image",1,nullptr));
    if(images&&(images->size<sizeof(*images)||!images->prepare(contentId)))images=nullptr;
    music=static_cast<const YsXMusicV1*>(api->get_service("ysx.music",1,nullptr));
    if(music&&music->size<sizeof(*music))music=nullptr;
    words=static_cast<const YsXWordV1*>(api->get_service("ysx.word",1,nullptr));
    if(words&&(words->size<sizeof(*words)||!words->catalogue))words=nullptr;
    ui=static_cast<const YsXUiServiceV1*>(api->get_service(YSX_UI_SERVICE_NAME,1,nullptr));
    if (!ui || !ui->is_mod_item_tab_available()) return 0;
    api->register_vfs_resolver(api->mod_id,resolve);
    setupShortcut();
    api->register_present_callback(api->mod_id,present);
    api->log_info("WC_DUEL","READY","Save-aware bell listener active.");
    return 1;
}
extern "C" __declspec(dllexport) void YsXMod_Shutdown() {
    if (!host || !ui) return;
    if(shortcut)host->unregister_hotkey(shortcut);
    sceneCalls.Rollback();
    {std::lock_guard<std::mutex> guard(tripLock);origin={};}
    shortcut=0;
    requested.store(false);
    host->register_vfs_resolver(host->mod_id,nullptr);
    host->register_present_callback(host->mod_id,nullptr);
    finish();
    if (item) ui->unregister_mod_item(item);
    item=0;
    appliedLang=-2;
    appliedProvider.clear();
    words=nullptr;
}
