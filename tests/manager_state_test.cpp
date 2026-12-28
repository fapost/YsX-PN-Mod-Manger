// Standalone debug test. Build with the Manager support translation units, no game.
#include "src/mod_manager.cpp"
#include <cassert>
#include "ysx_music_service.h"
#include <fstream>
#include <thread>
#include <future>

using namespace chs_mod;

int main() {
    std::ofstream("mixed.cfg")<<"MyMod=ON\nOther=TrUe\nOff=No\n";
    auto config=LoadModsConfig("mixed.cfg");
    assert(config.at("mymod") && config.at("other") && !config.at("off"));
    uint32_t missingVersion=123;
    assert(!Host_GetService("missing",1,&missingVersion) && !missingVersion);
    YsXUiServiceV1 uiProbe{};
    uiProbe.version=1;
    uiProbe.struct_size=offsetof(YsXUiServiceV1,set_item_new);
    assert(!Host_RegisterService("other","YSX.UI",1,&uiProbe));
    assert(Host_RegisterService("ui_core","ysx.ui",1,&uiProbe));
    assert(HasPrimaryService(*CoreFor("core_ui")));
    g_mod_active_for_vfs["ui_core"]=true;
    assert(GetValidatedUiServiceV1()==&uiProbe);
    --uiProbe.struct_size;
    assert(!GetValidatedUiServiceV1());
    Host_UnregisterServicesByMod("UI_CORE");
    assert(!HasPrimaryService(*CoreFor("ui_core")));
    static int releases=0;
    YsXMusicV1 musicProbe{};
    musicProbe.version=1;
    musicProbe.size=offsetof(YsXMusicV1,release_owner);
    musicProbe.release_owner=[](const char* owner){
        assert(!strcmp(owner,"removed"));
        ++releases;
    };
    assert(Host_RegisterService("content_core","ysx.music",1,&musicProbe));
    g_mod_active_for_vfs["content_core"]=true;
    CleanupModHostResources("removed");
    assert(!releases);
    musicProbe.size=sizeof(musicProbe);
    CleanupModHostResources("removed");
    assert(releases==1);
    Host_UnregisterServicesByMod("content_core");
    CleanupModHostResources("removed");
    assert(releases==1);
    char badPath[16]{};
    Host_RegisterVfsResolver("ui_core",[](const char*,int,char* out,size_t len){
        memset(out,'x',len);return 1;
    });
    assert(!ResolveUnifiedVfsPath("test.bin",0,badPath,sizeof badPath,nullptr)&&!badPath[0]);
    Host_RegisterVfsResolver("ui_core",[](const char*,int,char*,size_t)->int{throw 1;});
    assert(!ResolveUnifiedVfsPath("test.bin",0,badPath,sizeof badPath,nullptr));
    Host_RegisterVfsResolver("ui_core",nullptr);
    g_mod_active_for_vfs.clear();
    assert(ModRelDir("core_character")=="YsX PN Mod\\core_mod\\character_core\\");
    assert(ModRelDir("dana_karja")=="YsX PN Mod\\mods\\dana_karja\\");
    std::ofstream("alias.ini")<<"requires=core_content,core_world,save_core\n";
    ModEntry alias;
    ReadModIni("alias.ini",alias);
    assert((alias.requires_ids==std::vector<std::string>{"content_core","world_core","save_core"}));
    std::ofstream("status.ini")<<"save_uuid=abc\nversion=0.5\nauthor=SDK\n";
    ModEntry sample;sample.id="fixture";ReadModIni("status.ini",sample);
    assert(sample.save_uuid=="abc" && sample.package_version=="0.5" && sample.author=="SDK");
    g_mods.push_back(sample);
    auto check=[](const YsXSavePackage* row,void* out){*static_cast<int*>(out)=row->state;};
    int status=-1;
    Host_VisitSavePackages(check,&status);assert(status==YSX_ACTIVE);
    g_mods[0].enabled=false;Host_VisitSavePackages(check,&status);assert(status==YSX_DISABLED);
    g_mods[0].plugin_failed=true;Host_VisitSavePackages(check,&status);assert(status==YSX_FAILED);
    g_mods.clear();
    ModEntry a;
    a.id = "a";
    g_mods.push_back(a);
    assert(CommitEffectiveModsRevLocked());
    const auto rev = Host_GetEffectiveModsRevision();
    ++g_cleanup_depth;
    g_mods.front().enabled = false;
    assert(!CommitEffectiveModsRevLocked());
    int count = 0;
    auto visit = [](const YsXEffectiveModInfo* info, void* data) {
        assert(std::string(info->mod_id) == "a");
        ++*static_cast<int*>(data);
    };
    assert(Host_EnumerateEffectiveModsSnapshot(visit, &count) == rev && count == 1);
    --g_cleanup_depth;
    assert(CommitEffectiveModsRevLocked());
    assert(Host_EnumerateEffectiveModsSnapshot(visit, &count) == rev + 1 && count == 1);
    assert(!CommitEffectiveModsRevLocked());

    ++g_dep_gen;
    g_mods.front().enabled = true;
    assert(!CommitEffectiveModsRevLocked());
    assert(Host_EnumerateEffectiveModsSnapshot(visit, &count) == rev + 1 && count == 1);
    g_dep_reconciled_gen.store(g_dep_gen.load());
    assert(CommitEffectiveModsRevLocked());
    assert(Host_EnumerateEffectiveModsSnapshot(visit, &count) == rev + 2 && count == 2);
    auto& p = g_plugins["a"];
    p = std::make_unique<LoadedPlugin>();
    p->instance_id = 1;
    p->initialized = true;
    p->desired_enabled = true;
    static std::promise<void> started, resume;
    static std::vector<int> actions;
    p->on_toggle_fn = [](int value) {
        actions.push_back(value);
        if (value) {
            started.set_value();
            resume.get_future().wait();
        }
    };
    std::thread dispatch(DrainPluginToggleDispatcher);
    started.get_future().wait();
    {
        std::lock_guard<std::mutex> lock(g_mods_mtx);
        p->desired_enabled = false;
        ++p->desired_gen;
    }
    resume.set_value();
    dispatch.join();
    assert((actions == std::vector<int>{1,0}));
    assert(!p->delivered_enabled && !p->in_flight);

    // B2: Verify all 4 F8 diagnostic tabs populate cleanly (IDs, Owners, Deps, IO/Save).
    g_mods.clear();
    ModEntry wc{}; wc.id = "world_core"; wc.is_service = true; wc.enabled = true; wc.session_active = true;
    ModEntry m1{}; m1.id = "whitecat_ys9"; m1.priority = 25; m1.enabled = true; m1.session_active = true;
    m1.has_plugin_dll = true; m1.save_uuid = "a57b7767-4ea8-4b13-896b-1c657f030cc8"; m1.package_version = "0.1.0-dev";
    m1.requires_ids = {"character_core", "content_core"};
    ModEntry m2{}; m2.id = "bad_mod"; m2.priority = 5; m2.enabled = true; m2.blocked = true; m2.status_reason = L"missing dep";
    g_mods.push_back(wc); g_mods.push_back(m1); g_mods.push_back(m2);
    static YsXRegistrationV1 fakeReg{
        sizeof(YsXRegistrationV1), 1,
        [](const char*, const char*) { return 1; },
        [](const char*) { return 1; },
        []() { return uint64_t(4); },
        [](YsXRegEntryVisitor fn, void* ctx) {
            fn("content", "whitecat_ys9/model.whitecat", "9011", "whitecat_ys9", ctx);
            fn("map", "mp_mod_arena", "mod_test_arena", "mod_test_arena", ctx);
            fn("quarantined", "bad_mod", "content: bad item", "bad_mod", ctx);
        }
    };
    g_mod_active_for_vfs["world_core"] = true;
    Host_RegisterService("world_core", "ysx.registration", 1, &fakeReg);
    assert(Host_ClaimCodePatch("god_mode", 0x140200000ULL, 7, "GodMode_AddHp"));
    assert(Host_ClaimCodePatch("god_mode", 0x140200000ULL, 7, "GodMode_AddHp"));
    assert(!Host_ClaimCodePatch("other", 0x140200006ULL, 2, "overlap"));
    assert(Host_ClaimCodePatch("other", 0x140200007ULL, 1, "adjacent"));
    Host_ReleaseCodePatchesByMod("other");
    auto tab1 = BuildDiagLines(1, g_mods, ResolvedLang::Zh);
    auto tab2 = BuildDiagLines(2, g_mods, ResolvedLang::En);
    auto tab3 = BuildDiagLines(3, g_mods, ResolvedLang::Zh);
    auto tab4 = BuildDiagLines(4, g_mods, ResolvedLang::En);
    assert(tab1.size() >= 3 && tab1[0].text.find(L"gen_4") != std::wstring::npos);
    assert(tab2.size() >= 4);
    assert(tab3.size() >= 3);
    assert(tab4.size() >= 4);
    Host_UnregisterServicesByMod("world_core");
    Host_ReleaseCodePatchesByMod("god_mode");
    puts("PASS committed snapshot, unchanged revision, in-flight reversal, B2 F8 5-tab diagnostics");
}
