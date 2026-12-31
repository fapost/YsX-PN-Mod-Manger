// Standalone debug test. Build with the Manager support translation units, no game.
#include "src/mod_manager.cpp"
#include <cassert>
#include "ysx_music_service.h"
#include <fstream>
#include <thread>
#include <future>

using namespace chs_mod;

int main() {
    assert(ValidTitleFormat(L"%llu %ls %d",L"x %llu y %ls z %d"));
    assert(!ValidTitleFormat(L"%ls",L"%ln"));
    assert(!ValidTitleFormat(L"%d",L"%d %s"));
    assert(!ValidTitleFormat(L"%llu",L"%lld"));
    uint32_t ver{};
    assert(UiGetService("manager.title.settings",2,&ver) && ver==2);
    assert(UiGetService("manager.title.settings",1,&ver) && ver==1);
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
    // Language-suffixed image_* paths fall back to base asset\dx11\image\ when no exact override exists.
    assert(CanonicalizeVfsConflictKey("asset\\dx11\\image_eng\\font_mes.dds") == "asset\\dx11\\image\\font_mes.dds");
    assert(CanonicalizeVfsConflictKey("asset\\dx11\\image_jp\\font.dds") == "asset\\dx11\\image\\font.dds");
    {
        auto snap = std::make_shared<VfsIndexMap>();
        snap->emplace("asset\\dx11\\image\\font_mes.dds",
                      VfsIndexEntry{"YsX PN Mod\\mods\\hd_font_jp\\override\\asset\\dx11\\image\\font_mes.dds", 5, "hd_font_jp"});
        snap->emplace("asset\\dx11\\image\\ui_title.dds",
                      VfsIndexEntry{"YsX PN Mod\\mods\\base_ui\\override\\asset\\dx11\\image\\ui_title.dds", 5, "base_ui"});
        snap->emplace("asset\\dx11\\image_eng\\ui_title.dds",
                      VfsIndexEntry{"YsX PN Mod\\mods\\eng_ui\\override\\asset\\dx11\\image_eng\\ui_title.dds", 5, "eng_ui"});
        {
            std::lock_guard<std::mutex> slock(g_vfs_snap_mtx);
            g_vfs_index_snap = snap;
        }
        g_vfs_index_count.store(snap->size(), std::memory_order_release);
        char resolved[260]{};
        std::string provider;
        assert(ResolveUnifiedVfsPath("asset/dx11/image_eng/font_mes.dds", 0, resolved, sizeof resolved, &provider));
        assert(provider == "hd_font_jp" &&
               std::string(resolved) == "YsX PN Mod\\mods\\hd_font_jp\\override\\asset\\dx11\\image\\font_mes.dds");
        assert(ResolveUnifiedVfsPath("asset/dx11/image_eng/ui_title.dds", 0, resolved, sizeof resolved, &provider));
        assert(provider == "eng_ui" &&
               std::string(resolved) == "YsX PN Mod\\mods\\eng_ui\\override\\asset\\dx11\\image_eng\\ui_title.dds");
        {
            std::lock_guard<std::mutex> slock(g_vfs_snap_mtx);
            g_vfs_index_snap.reset();
        }
        g_vfs_index_count.store(0, std::memory_order_release);
    }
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
    uint32_t wheelVersion=0;
    assert(UiGetService("manager.title.wheel",1,&wheelVersion)==&titleWheel && wheelVersion==1);
    assert(!titleWheel.enabled);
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

    // Declarative language-scoped VFS rules (vfs_when_lang / vfs_mount / vfs_alias): zero-DLL HD pack routing
    {
        std::ofstream("hd_zh.ini")
            << "priority=15\nindex_override=0\n"
            << "vfs_alias=*/font_eng.fnt => font/font_chs.fnt\n"
            << "vfs_alias=../evil.fnt => font/font_chs.fnt\n"
            << "vfs_alias=*/bad.fnt => ../escape.fnt\n";
        std::ofstream("hd_ui_jp.ini")
            << "priority=6\nindex_override=0\nvfs_when_lang=ja\n"
            << "vfs_mount=dds => asset/dx11/image/\n"
            << "vfs_mount=../bad => asset/dx11/image/\n";
        std::ofstream("hd_ui_zh.ini")
            << "priority=14\nindex_override=0\nvfs_when_lang=provider:zh_cn\n"
            << "vfs_mount=dds => asset/dx11/image_eng/, asset/dx11/image/\n";

        ModEntry m_fzh{}; m_fzh.id = "hd_font_zh"; m_fzh.enabled = true; m_fzh.session_active = true;
        ReadModIni("hd_zh.ini", m_fzh);
        assert(m_fzh.vfs_aliases.size() == 1 && m_fzh.vfs_aliases[0].is_suffix &&
               m_fzh.vfs_aliases[0].pattern == "\\font_eng.fnt" && m_fzh.vfs_aliases[0].local_rel == "font\\font_chs.fnt");

        ModEntry m_ujp{}; m_ujp.id = "hd_ui_jp"; m_ujp.enabled = true; m_ujp.session_active = true;
        ReadModIni("hd_ui_jp.ini", m_ujp);
        assert(m_ujp.vfs_lang_conds.size() == 1 && m_ujp.vfs_lang_conds[0].enum_val == 5);
        assert(m_ujp.vfs_mounts.size() == 1 && m_ujp.vfs_mounts[0].local_dir == "dds" &&
               m_ujp.vfs_mounts[0].target_pfxs.size() == 1 && m_ujp.vfs_mounts[0].target_pfxs[0] == "asset\\dx11\\image\\");

        ModEntry m_uzh{}; m_uzh.id = "hd_ui_zh"; m_uzh.enabled = true; m_uzh.session_active = true;
        ReadModIni("hd_ui_zh.ini", m_uzh);
        assert(m_uzh.vfs_lang_conds.size() == 1 &&
               m_uzh.vfs_lang_conds[0].kind == VfsLangCondition::Kind::Provider &&
               m_uzh.vfs_lang_conds[0].provider_id == "zh_cn");
        assert(m_uzh.vfs_mounts.size() == 1 && m_uzh.vfs_mounts[0].target_pfxs.size() == 2);

        CreateDirectoryA("YsX PN Mod", nullptr);
        CreateDirectoryA("YsX PN Mod\\mods", nullptr);
        CreateDirectoryA("YsX PN Mod\\mods\\hd_font_zh", nullptr);
        CreateDirectoryA("YsX PN Mod\\mods\\hd_font_zh\\font", nullptr);
        std::ofstream("YsX PN Mod\\mods\\hd_font_zh\\font\\font_chs.fnt") << "fnt";
        CreateDirectoryA("YsX PN Mod\\mods\\hd_ui_jp", nullptr);
        CreateDirectoryA("YsX PN Mod\\mods\\hd_ui_jp\\dds", nullptr);
        std::ofstream("YsX PN Mod\\mods\\hd_ui_jp\\dds\\ui_menu.dds") << "dds_jp";
        CreateDirectoryA("YsX PN Mod\\mods\\hd_ui_zh", nullptr);
        CreateDirectoryA("YsX PN Mod\\mods\\hd_ui_zh\\dds", nullptr);
        std::ofstream("YsX PN Mod\\mods\\hd_ui_zh\\dds\\ui_menu.dds") << "dds_zh";

        g_mods.clear();
        g_mods.push_back(m_fzh);
        g_mods.push_back(m_ujp);
        g_mods.push_back(m_uzh);
        g_vfs_sniffed_lang.store(0, std::memory_order_release);
        BuildVfsIndexLocked("");

        char res[260]{};
        std::string prov;
        // 1. Suffix alias matches font_eng.fnt regardless of dir, never touches JP font.fnt
        assert(ResolveUnifiedVfsPath("asset/dx11/image_eng/font_eng.fnt", 0, res, sizeof res, &prov));
        assert(prov == "hd_font_zh" && std::string(res) == "YsX PN Mod\\mods\\hd_font_zh\\font\\font_chs.fnt");
        assert(!ResolveUnifiedVfsPath("asset/dx11/image/font.fnt", 0, res, sizeof res, &prov));

        // 2. Language-gated hd_ui_jp stays inactive until JP sniffed, then matches only asset/dx11/image/
        assert(!ResolveUnifiedVfsPath("asset/dx11/image/ui_menu.dds", 0, res, sizeof res, &prov));
        assert(!ResolveUnifiedVfsPath("multilanguage/message_jp.yaml", 0, res, sizeof res, &prov));
        assert(ResolveUnifiedVfsPath("asset/dx11/image/ui_menu.dds", 0, res, sizeof res, &prov));
        assert(prov == "hd_ui_jp" && std::string(res) == "YsX PN Mod\\mods\\hd_ui_jp\\dds\\ui_menu.dds");
        // Switching to image_eng/ resets passive sniffer to non-JP and keeps hd_ui_jp isolated
        assert(!ResolveUnifiedVfsPath("asset/dx11/image_eng/ui_menu.dds", 0, res, sizeof res, &prov));
        assert(!ResolveUnifiedVfsPath("asset/dx11/image/ui_menu.dds", 0, res, sizeof res, &prov));

        g_mods.clear();
        BuildVfsIndexLocked("");
    }
    // Parent-child display tree ordering, TitleRows indentation prefix, cycle safety, and linked toggling
    {
        std::ofstream("child_mod.ini") << "priority=15\nparent=base_pack\n";
        ModEntry child{}; child.id = "child_pack"; child.display_name = L"Child HD"; child.enabled = true; child.session_active = true;
        ReadModIni("child_mod.ini", child);
        assert(child.parent_id == "base_pack");

        ModEntry parent{}; parent.id = "base_pack"; parent.display_name = L"Base Pack"; parent.priority = 10; parent.enabled = true; parent.session_active = true;
        ModEntry other{}; other.id = "other_mod"; other.display_name = L"Other"; other.priority = 20; other.enabled = true; other.session_active = true;
        ModEntry cyc_a{}; cyc_a.id = "cyc_a"; cyc_a.parent_id = "cyc_b"; cyc_a.priority = 5;
        ModEntry cyc_b{}; cyc_b.id = "cyc_b"; cyc_b.parent_id = "cyc_a"; cyc_b.priority = 4;

        g_mods = {other, child, parent, cyc_a, cyc_b};
        const auto tree = BuildModDisplayTree(g_mods);
        assert(tree.size() == 5);
        // other (p=20), base_pack (p=10), child_pack (p=15 grouped under base_pack!), cyc_a, cyc_b
        assert(g_mods[tree[0].index].id == "other_mod" && tree[0].depth == 0);
        assert(g_mods[tree[1].index].id == "base_pack" && tree[1].depth == 0);
        assert(g_mods[tree[2].index].id == "child_pack" && tree[2].depth == 1 && tree[2].is_last_child);

        // TitleRows emits parent followed by indented child with "  └─ "
        std::vector<std::pair<std::string, std::string>> emitted;
        TitleRows(0, [](void* ud, const char* id, const char* label, const char*, bool, bool, bool) {
            static_cast<std::vector<std::pair<std::string, std::string>>*>(ud)->emplace_back(id, label);
        }, &emitted, 0, nullptr);
        assert(emitted.size() == 5);
        assert(emitted[1].first == "base_pack" && emitted[2].first == "child_pack");
        assert(emitted[2].second.rfind("  \xE2\x94\x94\xE2\x94\x80 ", 0) == 0);

        // Linked toggle: turning parent OFF cascades child OFF; turning child ON re-enables parent
        ToggleManagedMod("base_pack");
        assert(!g_mods[2].enabled && !g_mods[1].enabled);
        ToggleManagedMod("child_pack");
        assert(g_mods[1].enabled && g_mods[2].enabled);

        g_mods.clear();
    }
    puts("PASS committed snapshot, unchanged revision, in-flight reversal, B2 F8 5-tab diagnostics, declarative VFS, parent-child tree");
}
