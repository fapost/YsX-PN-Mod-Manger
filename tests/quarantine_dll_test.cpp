// B1 runtime quarantine DLL integration test: broken/conflicting mods + their dependents
// are quarantined cleanly while healthy mods publish normally with zero registry pollution.
#include <windows.h>
#include "ysx_registration.h"
#include "ysx_content_service.h"
#include "ysx_world_service.h"
#include "ysx_save_service.h"
#include "ysx_system_service.h"
#include "ysx_lang_service.h"
#include "registry.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>
namespace fs = std::filesystem;

static std::map<std::string, const void*> services;
static std::map<std::string, std::string> mods;
static std::set<std::string> registered, beforeBatch;
static uint64_t rev = 1;
static YsXMod_VfsResolve_Fn resolver = nullptr;
static std::string root;

static std::string readBytes(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    assert(in);
    return {std::istreambuf_iterator<char>{in}, {}};
}

int main(int argc, char** argv) {
    assert(argc == 5 || argc == 6);
    const bool repaired=argc==6;
    auto dir = fs::absolute(argv[1]);
    assert(fs::is_regular_file(dir / "fixture.only") && !fs::exists(dir / "ysx_pn.exe"));
    root = dir.u8string() + "\\";

    // Create 4 synthetic broken/dependent mods inside the isolated fixture.
    auto mk = [&](const std::string& id, const std::string& modIni) {
        auto d = dir / "YsX PN Mod" / "mods" / id;
        fs::create_directories(d);
        std::ofstream(d / "mod.ini", std::ios::binary) << modIni;
        mods[id] = d.u8string() + "\\";
        return d;
    };
    for (auto id : {"whitecat_ys9", "mod_test_arena", "zh_cn"})
        mods[id] = root + "YsX PN Mod\\mods\\" + id + "\\";

    auto badContent = mk("bad_content", "name=BadContent\npriority=5\n");
    std::ofstream(badContent / "content.ini", std::ios::binary) << "item.broken=notanumber|x|y|z\n";

    auto depContent = mk("dep_of_bad_content", "name=DepContent\npriority=4\nrequires=bad_content\n");
    std::ofstream(depContent / "content.ini", std::ios::binary) << "action.never=never\n";

    auto badWorld = mk("bad_world", "name=BadWorld\npriority=5\n");
    std::ofstream(badWorld / "world_patch.ini", std::ios::binary)
        << "[event.manual_bad]\nevent_id=19999\nmap_name=mp_m1230\nmain_func=EV_BAD\n";

    std::ofstream(badWorld / "content.ini") << "item.leaked=347|Leak|test|unpublished\nflag.bad=save\n";
    fs::create_directories(badWorld / "override" / "scene");
    std::ofstream(badWorld / "override/scene/leak.json") << R"({"id":"@id:item.leaked"})";
    std::ofstream(badWorld / "bindings.ini") << "scene/leak.json=item.leaked\n";
    // Also add a mod that passes Pass 1 & Pass 2 (declares valid content) but fails in Pass 3 (corrupt binding script),
    // verifying that a later Pass 3 quarantine retry does NOT falsely quarantine healthy mod_test_arena's system.wall_run!
    auto badBind = mk("bad_bind", "name=BadBind\npriority=3\n");
    std::ofstream(badBind / "content.ini", std::ios::binary) << "action.broken_bind=broken_bind\nflag.broken=save\nsystem.broken=flag.broken|test\n";
    fs::create_directories(badBind / "override" / "script" / "ani");
    std::ofstream(badBind / "override" / "script" / "ani" / "c9999.dat", std::ios::binary) << "NOT_A_SCP_HEADER";
    std::ofstream(badBind / "bindings.ini", std::ios::binary) << "script/ani/c9999.dat=action.broken_bind|broken_bind\n";

    auto depWorld = mk("dep_of_bad_world", "name=DepWorld\npriority=4\nrequires=bad_world\n");
    std::ofstream(depWorld / "world_patch.ini", std::ios::binary)
        << "[map.dep_map]\nmap_name=mp_mod_dep_never\ndisplay_name=Never\n";

    std::ofstream(depWorld / "content.ini") << "action.leaked=never\n";
    auto fail = mk("fail_service", "name=Fail\n");
    std::ofstream(fail / "content.ini") << "flag.a=save\nsystem.a=flag.a|test\nsystem.b=flag.a|test\n";
    for(auto id:{"bad_offset","zero_replace"}){
        auto bad = mk(id, "name=Binding\n");
        fs::create_directories(bad/"override/script");
        std::ofstream(bad/"content.ini")<<"flag.a=save\naction.x=x\n";
        std::ofstream(bad/"override/script/test.dat")<<"#scp........";
        std::ofstream(bad/"bindings.ini")<<"script/test.dat="<<(std::string(id)=="bad_offset"?"flag.a|999":"action.x|unused")<<"\n";
    }
    for(auto id:{"route_a","route_b"}){
        auto d=mk(id,"name=route\n");
        fs::create_directories(d/"override/scene");
        std::ofstream(d/"content.ini")<<"action.x=x\n";
        std::ofstream(d/"override/scene/same.json")<<R"({"id":"@id:action.x"})";
        std::ofstream(d/"bindings.ini")<<"scene/same.json=action.x\n";
    }
    if(repaired){
        std::ofstream(badWorld / "world_patch.ini",std::ios::trunc);
        std::ofstream(depWorld / "world_patch.ini",std::ios::trunc);
    }
    // Strict mock system service: rejects duplicate define unless exact (owner, key, category, unlock) matches.
    struct StrictSys {
        static uint32_t define(const char* owner, const char* key, const char* cat, const char* unlock) {
            static std::map<std::string, std::pair<std::string, uint32_t>> reg;
            std::string id = std::string(owner) + "/" + key;
            if(id=="fail_service/system.b")return 0;
            registered.insert(id);
            std::string sig = std::string(cat) + "|" + unlock;
            auto it = reg.find(id);
            if (it != reg.end()) return it->second.first == sig ? it->second.second : 0u;
            uint32_t h = 0x11000001u + uint32_t(reg.size());
            reg[id] = {sig, h};
            return h;
        }
    };
    YsXSaveServiceV1 save{sizeof(save), 1, [](const char* o, const char* k) { registered.insert(std::string(o)+"/"+k); return 0x11000000u; }};
    save.begin_handles=[](){beforeBatch=registered;return 0x11000000u;};
    save.finish_handles=[](int commit){if(!commit)registered=beforeBatch;};
    services["ysx.save"] = &save;
    YsXSystemV1 sys{sizeof(sys), 1, &StrictSys::define};
    sys.rollback_handles=[](uint32_t){};
    services["ysx.system"] = &sys;
    YsXLangServiceV1 lang{sizeof(lang), 1, nullptr, [](const char* owner, const char* name, char* out, size_t n) -> int {
        if (std::string(owner) != "zh_cn") return 0;
        auto path = std::string("YsX PN Mod\\mods\\zh_cn\\override\\") + name;
        return fs::exists(root + path) && strcpy_s(out, n, path.c_str()) == 0;
    }};
    services["ysx.lang"] = &lang;

    YsXModHostAPI api{};
    api.struct_size = sizeof(api);
    api.api_version = YSX_MOD_PLUGIN_API_VERSION;
    api.initial_enabled = 1;
    api.exe_dir = root.c_str();
    api.host_cap_flags = YSX_HOST_CAP_VFS;
    api.get_effective_mods_revision = []() { return rev; };
    api.get_active_game_language = []() { return int32_t(7); };
    api.get_active_language_provider = [](char* s, size_t n) { return strcpy_s(s, n, "zh_cn") == 0 ? 1 : 0; };
    api.log_warn = api.log_info = [](const char*, const char*, const char*) {};
    api.enumerate_effective_mods_snapshot = [](YsXMod_EnumMod_Fn fn, void* ctx) {
        for (auto& m : mods) {
            YsXEffectiveModInfo row{};
            row.struct_size = sizeof(row);
            row.mod_id = m.first.c_str();
            row.mod_dir = m.second.c_str();
            row.priority = (m.first == "whitecat_ys9") ? 25 : (m.first == "mod_test_arena" ? 20 : 5);
            row.index_override = m.first != "whitecat_ys9";
            row.provides_lang = m.first == "zh_cn" ? "zh" : "";
            fn(&row, ctx);
        }
        return rev;
    };
    api.enumerate_effective_mods = [](YsXMod_EnumMod_Fn, void*) { return 0; };
    api.get_service = [](const char* k, uint32_t, uint32_t*) { return services[k]; };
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
    api.register_vfs_resolver = [](const char*, YsXMod_VfsResolve_Fn fn) { resolver = fn; };

    auto boot = [](const char* path, YsXModHostAPI& a) {
        auto h = LoadLibraryW(fs::absolute(path).c_str());
        assert(h);
        auto start = reinterpret_cast<YsXMod_Init_Fn>(GetProcAddress(h, "YsXMod_Init"));
        assert(start && start(&a));
    };

    auto langApi = api;
    langApi.mod_id = "lang_core";
    langApi.register_vfs_resolver = nullptr;
    boot(argv[4], langApi);
    services["ysx.lang"] = &lang;

    std::string home = root + "YsX PN Mod\\core_mod\\content_core\\";
    api.mod_id = "content_core";
    api.mod_dir = home.c_str();
    boot(argv[2], api);

    auto stage = static_cast<const YsXContentStageV1*>(services.at("ysx.content.stage"));
    assert(stage->is_quarantined("bad_content") == 1);
    assert(stage->is_quarantined("dep_of_bad_content") == 1);
    assert(stage->is_quarantined("bad_bind") == 1);
    assert(stage->is_quarantined("whitecat_ys9") == 0);
    assert(stage->is_quarantined("mod_test_arena") == 0);

    auto worldApi = api;
    worldApi.mod_id = "world_core";
    boot(argv[3], worldApi);

    auto content = static_cast<const YsXContentServiceV1*>(services.at("ysx.content"));
    auto reg = static_cast<const YsXRegistrationV1*>(services.at("ysx.registration"));
    assert(content->lookup("mod_test_arena", "item.bell") == 1800);
    assert(content->lookup("whitecat_ys9", "model.whitecat") == 9011);
    assert(content->lookup("dep_of_bad_content", "action.never") == 0);
    assert(reg->map_ready("mod_test_arena", "mp_mod_arena") == 1);
    assert(reg->content_ready("whitecat_ys9") == 1);
    assert(reg->content_ready("bad_content") == 0);
    assert(reg->content_ready("dep_of_bad_content") == 0);
    if(repaired){
        assert(reg->content_ready("bad_world") && reg->content_ready("dep_of_bad_world"));
        assert(content->lookup("bad_world","item.leaked") && content->lookup("dep_of_bad_world","action.leaked"));
        assert(registered.count("bad_world/flag.bad"));
        int routes=0;
        assert(stage->emit([](const char* route,const void*,size_t,void* n){
            if(std::string(route).find("leak.json")!=std::string::npos)++*static_cast<int*>(n);
            return 1;
        },&routes));
        assert(routes==1);
        std::cout<<"PASS repaired package and dependent restored once after restart\n";
        return 0;
    }
    assert(reg->content_ready("bad_world") == 0);
    assert(stage->is_quarantined("bad_world") && !stage->contributes("bad_world"));
    assert(reg->content_ready("dep_of_bad_world") == 0);
    assert(reg->generation() >= 1);

    std::set<std::string> qMods;
    int contentEntries = 0, eventEntries = 0, areaEntries = 0, mapEntries = 0;
    struct Counters { std::set<std::string>* q; int *c, *e, *a, *m; } cnt{&qMods, &contentEntries, &eventEntries, &areaEntries, &mapEntries};
    reg->visit_entries([](const char* cat, const char* key, const char*, const char*, void* p) {
        auto& c = *static_cast<Counters*>(p);
        std::string s(cat);
        if (s == "quarantined") c.q->insert(key);
        else if (s == "content") ++(*c.c);
        else if (s == "event") ++(*c.e);
        else if (s == "area") ++(*c.a);
        else if (s == "map") ++(*c.m);
    }, &cnt);
    assert(qMods.count("bad_content") && qMods.count("dep_of_bad_content"));
    assert(qMods.count("bad_world") && qMods.count("dep_of_bad_world"));
    assert(contentEntries > 0 && eventEntries >= 2 && areaEntries >= 1 && mapEntries >= 1);

    // Registration file must NOT contain any quarantined mod keys!
    auto regText = readBytes(dir / "YsX PN Mod" / "config" / "registration.ini");
    assert(regText.find("bad_content") == std::string::npos);

    for(auto& key:registered) if(key.find("mod_test_arena/")!=0)std::cerr<<"Unexpected handle "<<key<<std::endl;
    if(regText.find("bad_world")!=std::string::npos)std::cerr<<"World quarantine leaked into registry"<<std::endl;
    assert(!stage->lookup("bad_world","item.leaked") && !stage->lookup("dep_of_bad_world","action.leaked"));
    for(auto& key:registered)assert(key.find("mod_test_arena/")==0 || key.find("whitecat_ys9/")==0);
    assert(registered.count("mod_test_arena/system.wall_run"));
    assert(!qMods.count("route_a") && qMods.count("route_b"));
    assert(qMods.count("bad_offset") && qMods.count("zero_replace") && qMods.count("fail_service"));
    assert(stage->emit([](const char* route,const void* data,size_t size,void*){
        assert(std::string(route).find("leak.json")==std::string::npos);
        assert(std::string(static_cast<const char*>(data),size).find("unpublished")==std::string::npos);
        return 1;
    },nullptr));
    assert(regText.find("dep_of_bad") == std::string::npos);
    assert(regText.find("bad_world") == std::string::npos);
    assert(regText.find("whitecat_ys9/model.whitecat=9011") != std::string::npos);

    auto worldSvc=static_cast<const YsXWorldServiceV1*>(services.at("ysx.world"));
    assert(worldSvc->rebuild_world_cache());
    assert(readBytes(dir / "YsX PN Mod/config/registration.ini")==regText);
    std::cout << "PASS B1 runtime quarantine (content+world cascade exclusion, healthy publication, diagnostics API)\n";
    return 0;
}
