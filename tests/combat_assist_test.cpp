#include "plugins/combat_assist.h"
#include <cassert>
#include <cstdio>

int main() {
    static YsXSystemV1 svc{};
    static YsXMod_Present_Fn present = nullptr;
    static int allowed = 0, enabled = 0;
    YsXModHostAPI api{};
    api.api_version = 13;
    api.mod_id = "fixture";
    api.initial_enabled = 1;
    api.scan_text = [](const char*, const char*, size_t*) -> uintptr_t { return 0; };
    api.alloc_near_exec = [](uintptr_t, size_t) -> void* { return nullptr; };
    api.get_service = [](const char*, uint32_t, uint32_t*) -> const void* { return &svc; };
    api.register_present_callback = [](const char*, YsXMod_Present_Fn cb) { present = cb; };
    svc.size = sizeof(svc);
    svc.define_ability = [](const char*, const char*, const char* category, const char*, int on) -> uint32_t {
        assert(on && !strcmp(category, "assist.combat"));
        return 7;
    };
    svc.check_ability = [](uint32_t id) { assert(id == 7); return allowed; };
    svc.set_enabled = [](uint32_t id, int on) { assert(id == 7); enabled = on; return 1; };

    api.struct_size = offsetof(YsXModHostAPI, get_service);
    assert(assist::Begin(&api));
    assist::Bind("fixture", "TEST", "");
    assert(assist::flag && !present);
    assist::Shutdown();

    api.struct_size = sizeof(api);
    assert(assist::Begin(&api));
    assist::Bind("fixture", "TEST", "");
    assert(!assist::flag && present);
    allowed = 1;
    present(nullptr, nullptr, nullptr, 0, 0);
    assert(assist::flag);
    assist::Toggle(0, "TEST");
    assert(!assist::flag && !enabled);
    assist::Toggle(1, "TEST");
    assert(assist::flag && enabled);
    assist::Shutdown();
    assert(!present && !assist::flag && !assist::handle);
    puts("PASS combat assist API prefix, permission, toggle and shutdown");
}
