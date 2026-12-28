#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstring>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include "ysx_mod_plugin.h"
#include "ysx_registration.h"
#include "ysx_save_service.h"
#include "ysx_system_policy.h"
#include "ysx_system_service.h"

namespace {
using namespace ysx::systems;
using U = uint32_t;

const YsXModHostAPI* g_host = nullptr;
const YsXSaveServiceV1* g_save = nullptr;

std::mutex g_mtx;
Context g_ctx;
Token g_token{};
std::string g_sceneOwner;
uint64_t g_serial = 0;
uint64_t g_scope = 0;
uint64_t g_session = 0;
int g_writable = 0;
Context::Providers g_providers;
std::map<U, std::string> g_abilities;   // handle -> "owner/key"
std::map<std::string, std::string> g_unlocks; // "owner/key" -> "owner/flag.x" (empty if no unlock flag)
uint64_t g_checks = 0;
uint64_t g_temporaryChecks = 0;
U g_eligibility = 0;
U g_wallHandle = 0;
U g_nextStandaloneHandle = 0x12000001u;

std::string part(const char* p) {
    if (!p || !*p) return {};
    std::string s(p);
    if (s.size() > 512) return {};
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c += 32;
        if (static_cast<unsigned char>(c) < 32 || c == '=' || c == '/' || c == '\\') return {};
    }
    return s;
}

std::string fullName(const char* owner, const char* key) {
    auto a = part(owner), b = part(key);
    return (a.empty() || b.empty()) ? "" : (a + "/" + b);
}

void refreshSessionLocked() {
    if (!g_save || g_save->size < offsetof(YsXSaveServiceV1, session_state) + sizeof(g_save->session_state) ||
        !g_save->session_state) {
        return;
    }
    uint64_t sess = 0;
    int writ = 0, inLoad = 0;
    if (g_save->session_state(&sess, &writ, &inLoad)) {
        if (sess != g_session) {
            g_session = sess;
            g_checks = g_temporaryChecks = 0;
            g_ctx.reset();
            g_token = g_ctx.enter(g_session, {});
            g_scope = 0;
            g_sceneOwner.clear();
        }
        g_writable = writ;
    }
}

void onSaveSessionReset(uint64_t new_session, int writable, void*) {
    std::lock_guard<std::mutex> lk(g_mtx);
    if(new_session<g_session)return;
    // A query may already have synchronized this session before the observer ran.
    if(new_session==g_session){refreshSessionLocked();return;}
    g_session = new_session;
    g_writable = writable;
    g_checks = g_temporaryChecks = 0;
    g_ctx.reset();
    g_token = g_ctx.enter(g_session, {});
    g_scope = 0;
    g_sceneOwner.clear();
}

Keys splitList(const char* input) {
    Keys out;
    std::istringstream in(input ? input : "");
    for (std::string s; std::getline(in, s, ',');) {
        if (!s.empty()) out.insert(s);
    }
    return out;
}

Rule parseRule(const std::string& owner, const YsXSystemRule* rule) {
    if (!rule || rule->size < sizeof(*rule) || rule->policy > YSX_ALLOW_LIST)
        throw std::invalid_argument("system policy");
    Rule r;
    r.owner = owner;
    r.policy = Policy(rule->policy);
    r.allow = splitList(rule->allow);
    r.deny = splitList(rule->deny);
    r.deny_categories = splitList(rule->deny_categories);
    r.grants = splitList(rule->temporary_grant);
    r.required = splitList(rule->require);
    return r;
}

bool isUnlockedLocked(const std::string& identity) {
    auto it = g_unlocks.find(identity);
    if (it == g_unlocks.end() || it->second.empty()) return true;
    if (!g_save || !g_save->get) return false;
    auto slash = it->second.find('/');
    if (slash == std::string::npos) return false;
    int64_t v = 0;
    return g_save->get(it->second.substr(0, slash).c_str(), it->second.substr(slash + 1).c_str(), &v) && v != 0;
}

Keys unlockedSetLocked() {
    Keys res;
    for (const auto& kv : g_providers) {
        if (!kv.second.requires_unlock || isUnlockedLocked(kv.first)) res.insert(kv.first);
    }
    return res;
}

int evalHandleLocked(U handle, bool from_script, bool require_save_writable) {
    refreshSessionLocked();
    int inLoad = 0;
    if (g_save && g_save->size >= offsetof(YsXSaveServiceV1, session_state) + sizeof(g_save->session_state) &&
        g_save->session_state) {
        uint64_t s = 0; int w = 0;
        g_save->session_state(&s, &w, &inLoad);
    }
    bool qualified = (g_eligibility && handle == g_eligibility);
    if (qualified) {
        if (!from_script || inLoad) return 0;
        handle = g_wallHandle;
    }
    auto it = g_abilities.find(handle);
    if (it == g_abilities.end()) return 0;
    const auto& ability = g_providers.at(it->second);
    if (require_save_writable && !g_writable) return 0;
    const bool unlocked = ability.requires_unlock ? (g_writable && isUnlockedLocked(it->second)) : true;
    const bool playable = require_save_writable ? (g_writable != 0) : true;
    auto decision = g_ctx.resolve(g_token, ability, qualified || unlocked, playable);
    if (from_script && ability.key == "system.wall_run") {
        ++g_checks;
        if (decision.allowed() && !unlocked && (qualified || decision.temporary)) ++g_temporaryChecks;
    }
    return decision.allowed() ? 1 : 0;
}

int scriptHandleCallback(uint32_t handle, int from_script, void*) {
    std::lock_guard<std::mutex> lk(g_mtx);
    return evalHandleLocked(handle, from_script != 0, true);
}

U allocScriptHandle() {
    if (!g_save || g_save->size < offsetof(YsXSaveServiceV1, alloc_runtime_handle) + sizeof(g_save->alloc_runtime_handle) ||
        !g_save->alloc_runtime_handle) {
        return 0;
    }
    return g_save->alloc_runtime_handle(&scriptHandleCallback, nullptr);
}

U defineAbilityInternal(const char* owner, const char* key, const char* category,
                        const char* unlock_or_null, int initial_enabled, bool needs_script_handle) {
    try {
        auto id = fullName(owner, key);
        auto kind = part(category);
        if (id.empty() || kind.empty() || part(key).rfind("system.", 0) != 0) return 0;
        std::string flag;
        bool reqUnlock = false;
        if (unlock_or_null && unlock_or_null[0]) {
            flag = fullName(owner, unlock_or_null);
            if (flag.empty() || part(unlock_or_null).rfind("flag.", 0) != 0) return 0;
            reqUnlock = true;
        }
        std::lock_guard<std::mutex> lk(g_mtx);
        auto existing = g_providers.find(id);
        if (existing != g_providers.end()) {
            const auto& cur = existing->second;
            const auto& curFlag = g_unlocks[id];
            if (cur.category == kind && cur.requires_unlock == reqUnlock && curFlag == flag) {
                for (const auto& kv : g_abilities) {
                    if (kv.second == id) return kv.first;
                }
            }
            return 0;
        }
        U handle = needs_script_handle ? allocScriptHandle() : g_nextStandaloneHandle++;
        if (!handle) return 0;
        Ability ab{part(owner), part(key), kind, true, initial_enabled != 0, reqUnlock};
        g_providers.emplace(id, std::move(ab));
        g_abilities.emplace(handle, id);
        g_unlocks.emplace(id, flag);
        return handle;
    } catch (...) {
        return 0;
    }
}

U svcDefine(const char* owner, const char* key, const char* category, const char* unlock_key) {
    if (!unlock_key || !unlock_key[0]) return 0;
    return defineAbilityInternal(owner, key, category, unlock_key, 1, true);
}

U svcDefineAbility(const char* owner, const char* key, const char* category,
                   const char* unlock_key_or_null, int initial_enabled) {
    const bool needsScript = (unlock_key_or_null && unlock_key_or_null[0]);
    return defineAbilityInternal(owner, key, category, unlock_key_or_null, initial_enabled, needsScript);
}

int svcSetEnabled(U handle, int enabled) {
    std::lock_guard<std::mutex> lk(g_mtx);
    auto it = g_abilities.find(handle);
    if (it == g_abilities.end()) return 0;
    auto pit = g_providers.find(it->second);
    if (pit == g_providers.end()) return 0;
    pit->second.enabled = (enabled != 0);
    return 1;
}

int svcAllowed(U handle) {
    std::lock_guard<std::mutex> lk(g_mtx);
    return evalHandleLocked(handle, false, true);
}

int svcCheckAbility(U handle) {
    std::lock_guard<std::mutex> lk(g_mtx);
    return evalHandleLocked(handle, false, false);
}

int svcPredicates(char* owner, size_t cap, char* category, size_t n, U* normal, U* eligible) {
    try {
        if (!owner || !category || !normal || !eligible) return 0;
        std::lock_guard<std::mutex> lk(g_mtx);
        U id = 0;
        for (const auto& kv : g_abilities) {
            if (g_providers.at(kv.second).key == "system.wall_run") {
                if (id) return 0;
                id = kv.first;
            }
        }
        if (!id) return 0;
        const auto& a = g_providers.at(g_abilities.at(id));
        if (a.owner.size() >= cap || a.category.size() >= n) return 0;
        if (!g_eligibility) {
            U next = allocScriptHandle();
            if (!next) return 0;
            g_wallHandle = id;
            g_eligibility = next;
        }
        std::memcpy(owner, a.owner.c_str(), a.owner.size() + 1);
        std::memcpy(category, a.category.c_str(), a.category.size() + 1);
        *normal = id;
        *eligible = g_eligibility;
        return 1;
    } catch (...) {
        return 0;
    }
}

uint64_t svcEnter(const char* owner, const char* map, const YsXSystemRule* rule) {
    try {
        if (!owner || !map || !g_host || !g_host->get_service) return 0;
        uint64_t before = 0;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            refreshSessionLocked();
            before = g_session;
        }
        auto reg = static_cast<const YsXRegistrationV1*>(g_host->get_service("ysx.registration", 1, nullptr));
        if (!reg || reg->size < offsetof(YsXRegistrationV1, map_ready) + sizeof(reg->map_ready) ||
            !reg->map_ready || !reg->map_ready(owner, map)) {
            return 0;
        }
        auto next = parseRule(part(owner), rule);
        std::lock_guard<std::mutex> lk(g_mtx);
        refreshSessionLocked();
        int inLoad = 0;
        if (g_save && g_save->size >= offsetof(YsXSaveServiceV1, session_state) + sizeof(g_save->session_state) &&
            g_save->session_state) {
            uint64_t s = 0; int w = 0;
            g_save->session_state(&s, &w, &inLoad);
        }
        if (g_session != before || g_scope || !g_writable || inLoad) return 0;
        auto candidate = g_ctx;
        candidate.reset();
        auto fresh = candidate.enter(g_session, std::move(next));
        if (!candidate.unmet(fresh, g_providers, unlockedSetLocked()).empty()) return 0;
        g_checks = g_temporaryChecks = 0;
        g_sceneOwner = part(owner);
        g_ctx = std::move(candidate);
        g_token = fresh;
        return g_scope = ++g_serial;
    } catch (...) {
        return 0;
    }
}

int svcZone(uint64_t id, const char* key, const YsXSystemRule* rule) {
    try {
        std::lock_guard<std::mutex> lk(g_mtx);
        refreshSessionLocked();
        if (!id || g_scope != id || !key || !*key || !g_writable) return 0;
        auto next = g_ctx;
        Rule r;
        if (rule) r = parseRule(g_sceneOwner, rule);
        if (!next.update(g_token, key, rule ? &r : nullptr)) return 0;
        if (rule && !r.required.empty() && !next.unmet(g_token, g_providers, unlockedSetLocked()).empty()) return 0;
        g_ctx = std::move(next);
        return 1;
    } catch (...) {
        return 0;
    }
}

int svcLeave(uint64_t id) {
    std::lock_guard<std::mutex> lk(g_mtx);
    if (!id || id != g_scope) return 0;
    g_checks = g_temporaryChecks = 0;
    g_ctx.reset();
    g_token = g_ctx.enter(g_session, {});
    g_scope = 0;
    g_sceneOwner.clear();
    return 1;
}

int svcSnapshot(YsXWallSnapshot* out) {
    if (!out || out->size < sizeof(*out)) return 0;
    try {
        std::lock_guard<std::mutex> lk(g_mtx);
        refreshSessionLocked();
        const Ability* a = nullptr;
        for (const auto& pair : g_providers) {
            if (pair.second.key == "system.wall_run") {
                if (a) return 0;
                a = &pair.second;
            }
        }
        if (!a) return 0;
        const bool earned = g_writable && isUnlockedLocked(a->identity());
        auto d = g_ctx.resolve(g_token, *a, earned, g_writable != 0);
        *out = {sizeof(*out), static_cast<uint32_t>(g_writable != 0), earned ? 1u : 0u,
                d.allowed() ? 1u : 0u, g_scope != 0 ? 1u : 0u, d.temporary ? 1u : 0u,
                g_session, g_checks, g_temporaryChecks};
        return 1;
    } catch (...) {
        return 0;
    }
}

void rollbackHandles(U start){
    std::lock_guard lk(g_mtx);
    for(auto it=g_abilities.lower_bound(start);it!=g_abilities.end() && it->first<0x12000000u;){
        g_providers.erase(it->second);
        g_unlocks.erase(it->second);
        it=g_abilities.erase(it);
    }
}
YsXSystemV1 g_service{
    sizeof(g_service), 1,
    svcDefine, svcEnter, svcZone, svcLeave, svcAllowed, svcPredicates, svcSnapshot,
    svcDefineAbility, svcSetEnabled, svcCheckAbility, rollbackHandles
};

} // namespace

extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api) {
    if (!api || api->struct_size < offsetof(YsXModHostAPI, unregister_services_by_mod)
                                 + sizeof(api->unregister_services_by_mod) ||
        !api->mod_id || api->api_version < 11 || !api->get_service || !api->register_service) return 0;
    g_host = api;
    g_save = static_cast<const YsXSaveServiceV1*>(api->get_service("ysx.save", 1, nullptr));
    if (!g_save || g_save->size < offsetof(YsXSaveServiceV1,set_session_observer)+sizeof(g_save->set_session_observer) ||
        !g_save->alloc_runtime_handle || !g_save->session_state || !g_save->set_session_observer) {
        if (api->log_warn) api->log_warn("SYSTEM_CORE", "MISSING_SAVE", "save_core runtime bridge unavailable.");
        return 0;
    }
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_ctx.reset();
        g_token = g_ctx.enter(0, {});
        refreshSessionLocked();
    }
    g_save->set_session_observer(&onSaveSessionReset, nullptr);
    if (!api->register_service(api->mod_id, "ysx.system", 1, &g_service)) {
        g_save->set_session_observer(nullptr, nullptr);
        if (api->log_warn) api->log_warn("SYSTEM_CORE", "SVC_FAIL", "Failed to register ysx.system v1.");
        return 0;
    }
    if (api->log_info) api->log_info("SYSTEM_CORE", "READY", "Standalone system_core (ysx.system v1) active.");
    return 1;
}

extern "C" __declspec(dllexport) void YsXMod_Shutdown(void) {
    if (g_save && g_save->size >= offsetof(YsXSaveServiceV1,set_session_observer)+sizeof(g_save->set_session_observer) && g_save->set_session_observer) {
        g_save->set_session_observer(nullptr, nullptr);
    }
    if (g_host && g_host->unregister_services_by_mod) {
        g_host->unregister_services_by_mod(g_host->mod_id);
    }
}
