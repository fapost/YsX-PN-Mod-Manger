// Standalone debug test with temporary files and a deterministic fake host.
#include "plugins/core_world/plugin.cpp"
#include <cassert>
#include <filesystem>
namespace fs = std::filesystem;

int main() {
    const auto root = fs::temp_directory_path() /
        ("ysx-world-test-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    assert(fs::create_directory(root));
    g_exe_dir = root.u8string() + "\\";
    const auto cache = root / "YsX PN Mod" / "cache" / "core_world";
    g_session_cache_rel = g_cache_rel_root + "s_1_123\\";
    AcquireSessionLock(g_exe_dir + g_session_cache_rel);
    assert(g_session_lock_handle != INVALID_HANDLE_VALUE);
    fs::create_directories(cache / "s_2_456");
    fs::create_directories(cache / "s_not_a_session");
    CleanupHistoricalCachesOnStartup(L"s_3_789");
    assert(fs::exists(cache / "s_1_123" / "session.lock"));
    assert(fs::exists(cache / "s_2_456") && fs::exists(cache / "s_not_a_session"));

    static uint64_t revision = 1;
    static int32_t lang = 7;
    YsXModHostAPI api{};
    api.api_version = 11;
    api.struct_size = sizeof(api);
    api.get_effective_mods_revision = [] { return revision; };
    api.get_active_game_language = [] { return lang; };
    api.enumerate_effective_mods = [](YsXMod_EnumMod_Fn,void*) { ++revision; return 0; };
    g_api = &api;
    std::vector<ModScanInfo> mods;
    bool stable = true;
    assert(FetchEffectiveModsSnapshot(mods, &stable) == 0 && !stable && mods.empty());
    api.enumerate_effective_mods_snapshot = [](YsXMod_EnumMod_Fn cb,void* data) {
        YsXEffectiveModInfo row{};
        row.mod_id = "arena";
        row.mod_dir = g_exe_dir.c_str();
        cb(&row, data);
        return revision;
    };
    std::vector<uint8_t> table(88 + 0x60);
    memcpy(table.data(), "#TBL", 4);
    PackLE<uint32_t>(table, 4, 1);
    memcpy(table.data()+8, "EventTable", 10);
    PackLE<uint32_t>(table, 76, 88);
    PackLE<uint32_t>(table, 80, 0x60);
    PackLE<uint32_t>(table, 84, 1);
    PackLE<uint32_t>(table, 88, 10000);
    const auto path = g_exe_dir + "base.tbl";
    assert(WriteAllBytes(path, table.data(), table.size()));
    g_id_reg.known_event_fallbacks = {path};
    YsXWorldEventDesc desc{};
    desc.struct_size = sizeof(desc);
    desc.mod_id = "arena";
    desc.map_name_utf8 = "map";
    desc.main_func_utf8 = "enter";
    assert(Svc_RegisterEvent(&desc) == 10001);
    assert(Svc_RegisterEvent(&desc) == 10002);
    Svc_UnregisterByMod("arena");
    assert(Svc_RegisterEvent(&desc) == 10001);
    Svc_UnregisterByMod("arena");

    auto old = std::make_shared<PublishedWorldCache>();
    old->key = BuildCacheKey(g_registry_rev.load(),revision,lang,"");
    old->language = lang;
    old->revoked_content_rev = g_revoked_content_rev.load();
    old->owners.insert("arena");
    old->vfs_map["test"] = "old";
    StorePublishedCache(old);
    char path_out[64]{};
    assert(WorldVfsResolve("test",0,path_out,sizeof(path_out)) == 1);
    assert(!CanServeSnapshot(old,lang,"",old->revoked_content_rev + 1,nullptr));
    ++revision; // Same patch owner, different host inputs.
    assert(!CanServeSnapshot(old,lang,"",old->revoked_content_rev,nullptr));
    g_decl_host_rev = revision;
    g_last_failed_key = BuildCacheKey(g_registry_rev.load(),revision,lang,"");
    g_last_fail_tick_ms = GetTickCount64();
    assert(!WorldVfsResolve("test",0,path_out,sizeof(path_out)));
    assert(!LoadPublishedCache());
    // A transient read failure cannot clear the previously committed declarations.
    g_decl_reg.content_sig = "previous";
    HANDLE busy = CreateFileW((root / "world_patch.ini").c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(busy != INVALID_HANDLE_VALUE);
    assert(FetchEffectiveModsSnapshot(mods, &stable) == revision && stable);
    bool changed = false;
    assert(!ReloadDeclarativeWorldPatchesLocked(mods, lang, "", &changed));
    assert(g_decl_reg.content_sig == "previous");
    CloseHandle(busy);
    fs::remove(root / "world_patch.ini");

    // Force both attempts stale while the old mapping is live.
    g_last_fail_tick_ms = 0;
    api.enumerate_effective_mods_snapshot = [](YsXMod_EnumMod_Fn, void*) {
        return revision++;
    };
    StorePublishedCache(old);
    assert(!WorldVfsResolve("test",0,path_out,sizeof(path_out)));
    assert(!LoadPublishedCache());
    CloseHandle(g_session_lock_handle);
    g_session_lock_handle = INVALID_HANDLE_VALUE;
    CleanupHistoricalCachesOnStartup(L"s_3_789");
    assert(!fs::exists(cache / "s_1_123"));
    fs::remove_all(root);
    puts("PASS session isolation, unstable enumeration, fallback IDs, unregister, cooldown and rollback");
}
