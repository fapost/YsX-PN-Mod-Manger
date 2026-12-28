// B3 standalone system_core DLL integration test:
// Tests ysx.system v1 running in core_system/plugin.dll via the ysx.save runtime bridge,
// including wall_run unlock/zone/temp grant AND god_mode / one_hit_999999 assist.combat gating.
#include <windows.h>
#include "ysx_mod_plugin.h"
#include "ysx_registration.h"
#include "ysx_save_service.h"
#include "ysx_system_service.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>

namespace {
uint64_t g_session = 1;
int g_writable = 1;
int g_in_load = 0;
std::map<std::string, int64_t> g_flags;
std::map<uint32_t, std::pair<YsXSaveHandleQueryFn, void*>> g_runtime_handles;
uint32_t g_next_handle = 0x11000010u;
YsXSaveSessionResetFn g_observer = nullptr;
void* g_observer_user = nullptr;
const void* g_reg_svc = nullptr;
const void* g_sys_svc = nullptr;

int mockGet(const char* owner, const char* key, int64_t* val) {
    std::string k = std::string(owner) + "/" + key;
    auto it = g_flags.find(k);
    *val = (it != g_flags.end()) ? it->second : 0;
    return it != g_flags.end();
}
uint32_t mockAlloc(YsXSaveHandleQueryFn fn, void* user) {
    uint32_t h = g_next_handle++;
    g_runtime_handles[h] = {fn, user};
    return h;
}
int mockSession(uint64_t* s, int* w, int* l) {
    if (s) *s = g_session;
    if (w) *w = g_writable;
    if (l) *l = g_in_load;
    return 1;
}
void mockObserver(YsXSaveSessionResetFn fn, void* user) {
    g_observer = fn;
    g_observer_user = user;
}
int scriptQuery(uint32_t h) {
    auto it = g_runtime_handles.find(h);
    assert(it != g_runtime_handles.end() && it->second.first);
    return it->second.first(h, 1, it->second.second);
}

YsXSaveServiceV1 g_save_svc{
    sizeof(YsXSaveServiceV1), 1,
    nullptr, mockGet, nullptr, []() { return uint64_t(1); }, nullptr,
    mockAlloc, mockSession, mockObserver
};
YsXRegistrationV1 g_registration{
    sizeof(YsXRegistrationV1), 1,
    [](const char* owner, const char* map) {
        return (!strcmp(owner, "challenge") && !strcmp(map, "mp_mod_challenge")) ? 1 : 0;
    },
    nullptr, nullptr, nullptr
};
}

int main(int argc, char** argv) {
    assert(argc == 2 || (argc == 3 && !strcmp(argv[2], "--assist-only")));
    g_reg_svc = &g_registration;

    YsXModHostAPI api{};
    api.struct_size = sizeof(api);
    api.api_version = YSX_MOD_PLUGIN_API_VERSION;
    api.mod_id = "system_core";
    api.get_service = [](const char* name, uint32_t, uint32_t*) -> const void* {
        if (!strcmp(name, "ysx.save")) return &g_save_svc;
        if (!strcmp(name, "ysx.registration")) return g_reg_svc;
        if (!strcmp(name, "ysx.system")) return g_sys_svc;
        return nullptr;
    };
    api.register_service = [](const char*, const char* name, uint32_t, const void* ptr) -> int {
        if (!strcmp(name, "ysx.system")) { g_sys_svc = ptr; return 1; }
        return 0;
    };
    api.unregister_services_by_mod = [](const char*) { g_sys_svc = nullptr; };
    api.log_info = api.log_warn = [](const char*, const char*, const char*) {};

    HMODULE mod = LoadLibraryA(argv[1]);
    assert(mod);
    auto init = reinterpret_cast<YsXMod_Init_Fn>(GetProcAddress(mod, "YsXMod_Init"));
    auto shut = reinterpret_cast<YsXMod_Shutdown_Fn>(GetProcAddress(mod, "YsXMod_Shutdown"));
    assert(init && shut && init(&api));

    auto sys = static_cast<const YsXSystemV1*>(g_sys_svc);
    assert(sys && sys->size >= sizeof(YsXSystemV1));

    if (argc == 3) {
        const char* owners[] = {"god_mode", "one_hit_999999"};
        const char* keys[] = {"system.god_mode", "system.one_hit_999999"};
        YsXSystemRule deny{sizeof(YsXSystemRule), YSX_INHERIT, nullptr, nullptr, "assist.combat", nullptr, nullptr};
        for (int order : {0, 1}) {
            uint32_t ids[2]{};
            for (int i : {order, 1-order}) {
                ids[i] = sys->define_ability(owners[i], keys[i], "assist.combat", nullptr, 1);
                assert(ids[i]);
            }
            assert(ids[0] != ids[1]);
            for (int mask = 0; mask < 4; ++mask) {
                for (int i : {0, 1}) assert(sys->set_enabled(ids[i], (mask >> i) & 1));
                assert(sys->enter("challenge", "mp_mod_challenge", &deny));
                assert(!sys->check_ability(ids[0]) && !sys->check_ability(ids[1]));
                assert(g_observer);
                g_observer(++g_session, g_writable, g_observer_user);
                for (int i : {0, 1}) assert(sys->check_ability(ids[i]) == ((mask >> i) & 1));
            }
            shut();
            assert(!g_sys_svc && !g_observer);
            if (!order) {
                assert(init(&api));
                sys = static_cast<const YsXSystemV1*>(g_sys_svc);
                assert(sys && sys->size >= sizeof(YsXSystemV1));
            }
        }
        FreeLibrary(mod);
        puts("PASS combat permissions, both orders, four settings, session reset and observer removal");
        return 0;
    }

    // 1. Wall run ability (requires unlock flag.bell) via runtime handle bridge
    uint32_t wall = sys->define("mod_test_arena", "system.wall_run", "movement.vertical", "flag.bell");
    assert(wall && !scriptQuery(wall));
    auto start=g_next_handle;
    assert(sys->define("broken","system.test","test","flag.a")==start);
    sys->rollback_handles(start);
    assert(sys->define("broken","system.test","new","flag.a")==start+1);
    sys->rollback_handles(start);
    assert(sys->define("mod_test_arena","system.wall_run","movement.vertical","flag.bell")==wall);
    assert(!sys->define("mod_test_arena","system.wall_run","other","flag.bell"));
    char own[64]{}, cat[64]{};
    uint32_t normH = 0, eligH = 0;
    assert(sys->wall_predicates(own, sizeof(own), cat, sizeof(cat), &normH, &eligH));
    assert(normH == wall && eligH != wall && scriptQuery(eligH));

    // 2. Standalone combat assist abilities (god_mode, one_hit_999999) without save unlock flags
    uint32_t god = sys->define_ability("god_mode", "system.god_mode", "assist.combat", nullptr, 1);
    uint32_t ohk = sys->define_ability("one_hit_999999", "system.one_hit_999999", "assist.combat", nullptr, 1);
    assert(god && ohk);
    assert(sys->check_ability(god) == 1 && sys->check_ability(ohk) == 1);

    // User toggles god_mode OFF
    assert(sys->set_enabled(god, 0) && sys->check_ability(god) == 0 && sys->check_ability(ohk) == 1);
    assert(sys->set_enabled(god, 1) && sys->check_ability(god) == 1);

    // 3. Entering challenge map with deny_categories="assist.combat" blocks god_mode & one_hit_999999!
    YsXSystemRule challengeRule{sizeof(YsXSystemRule), YSX_INHERIT, nullptr, nullptr, "assist.combat", nullptr, nullptr};
    uint64_t tok = sys->enter("challenge", "mp_mod_challenge", &challengeRule);
    assert(tok != 0);
    assert(sys->check_ability(god) == 0 && sys->check_ability(ohk) == 0);

    // 4. Leaving challenge map restores god_mode & one_hit_999999!
    assert(sys->leave(tok));
    assert(sys->check_ability(god) == 1 && sys->check_ability(ohk) == 1);

    // 5. Entering puzzle map with deny_external blocks BOTH wall_run (even with bell) AND combat assists!
    g_flags["mod_test_arena/flag.bell"] = 1;
    assert(scriptQuery(wall) == 1);
    YsXSystemRule puzzleRule{sizeof(YsXSystemRule), YSX_DENY_EXTERNAL, nullptr, nullptr, nullptr, nullptr, nullptr};
    tok = sys->enter("challenge", "mp_mod_challenge", &puzzleRule);
    assert(tok != 0);
    assert(scriptQuery(wall) == 0 && sys->check_ability(god) == 0 && sys->check_ability(ohk) == 0);

    // 6. Save session reset clears explicit scope automatically via session observer!
    ++g_session;
    assert(g_observer != nullptr);
    g_observer(g_session, g_writable, g_observer_user);
    assert(scriptQuery(wall) == 1 && sys->check_ability(god) == 1 && sys->check_ability(ohk) == 1);

    YsXWallSnapshot snap{sizeof(snap)};
    assert(sys->wall_snapshot(&snap) && snap.ready && snap.unlocked && snap.base_allowed && !snap.explicit_scope);

    tok=sys->enter("challenge","mp_mod_challenge",&puzzleRule);
    assert(tok && !sys->check_ability(god));
    g_observer(g_session-1,1,g_observer_user);
    g_observer(g_session,1,g_observer_user);
    assert(!sys->check_ability(god) && sys->leave(tok));
    shut();
    assert(g_sys_svc == nullptr);
    FreeLibrary(mod);
    puts("PASS B3 standalone system_core DLL (save bridge, wall_run, god_mode/one_hit challenge gating, session reset)");
    return 0;
}
