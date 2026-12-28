#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "chs_mod_core.h"
#include "photo_input.h"
#include "compat_preflight.h"
#include "ysx_core_abi.h"
#include "ysx_mod_plugin.h"
#include "ysx_ui_service.h"
#include "ysx_music_service.h"
#include "ysx_system_service.h"
#include "ysx_world_service.h"
#include "ysx_registration.h"
#include "ysx_overlay_quad.h"

#include <windows.h>
#include <shellapi.h>
#include <d3d11.h>
#include <dxgi.h>
#include <dxgi1_2.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace chs_mod {

namespace {

// Authoritative core MOD ID hardcoded in winmm.dll and passed via YsXCoreBootstrapParams.
std::string g_core_mod_id = "mod_manager";

bool IsCoreModId(const std::string& id) {
    return !g_core_mod_id.empty() && _stricmp(id.c_str(), g_core_mod_id.c_str()) == 0;
}

enum class UiLangPref : int {
    Auto = 0,
    Zh   = 1,
    En   = 2,
    Ja   = 3
};

enum class ResolvedLang : int {
    Zh = 0,
    En = 1,
    Ja = 2
};

struct ModEntry {
    std::string id;           // folder name under YsX PN Mod/mods (UTF-8)
    std::wstring display_name;
    std::wstring display_name_zh;
    std::wstring display_name_en;
    std::wstring display_name_ja;
    std::wstring desc;
    std::wstring desc_zh;
    std::wstring desc_en;
    std::wstring desc_ja;
    bool has_custom_desc = false;
    std::string provides_lang; // optional mod.ini hint: zh / en / ja
    bool enabled = true;
    int priority = 0;
    bool hot_toggle = true;
    bool index_override = true;
    bool early_init = false;
    bool requires_vfs = false;
    bool requires_overlay = false;
    bool is_core = false;
    bool is_service = false;
    bool locked = false;
    std::string save_uuid,package_version,author;
    std::string min_host_version;
    std::vector<std::string> requires_ids;
    bool has_plugin_dll = false;
    bool plugin_unloaded = false;
    bool compat_failed = false;
    bool plugin_failed = false;
    bool plugin_degraded = false;
    bool removed_pending_restart = false;
    bool blocked = false;
    bool session_active = false;
    std::wstring status_reason;
    int conflict_count = 0;
};

struct CoreSpec { const char *id, *legacy, *service; };
constexpr CoreSpec kCores[] = {
    {"character_core","core_character","ysx.character"},
    {"content_core","core_content","ysx.content"},
    {"world_core","core_world","ysx.world"},
    {"lang_core","core_lang","ysx.lang"},
    {"ui_core","core_ui","ysx.ui"},
    {"save_core","save_core","ysx.save"},
    {"system_core","core_system","ysx.system"}
};
const CoreSpec* CoreFor(const std::string& id) {
    for (const auto& c : kCores)
        if (!_stricmp(id.c_str(), c.id) || !_stricmp(id.c_str(), c.legacy)) return &c;
    return nullptr;
}
std::string ModRelDir(const std::string& id) {
    if (auto c = CoreFor(id)) return std::string("YsX PN Mod\\core_mod\\") + c->id + "\\";
    return "YsX PN Mod\\mods\\" + id + "\\";
}

bool IsModSessionEffective(const ModEntry& m) {
    if (m.is_core) return true;
    if (m.plugin_failed || m.blocked || m.removed_pending_restart) return false;
    if (m.has_plugin_dll && m.plugin_unloaded) return false;
    return m.hot_toggle ? m.enabled : m.session_active;
}

struct VfsIndexEntry {
    std::string rel_path;
    int priority = 0;
    std::string mod_id;
};

struct VfsResolverEntry {
    std::string mod_id;
    int priority = 0;
    bool active = true;
    YsXMod_VfsResolve_Fn cb = nullptr;
};

using VfsIndexMap = std::unordered_map<std::string, VfsIndexEntry>;
using VfsResolverVec = std::vector<VfsResolverEntry>;

std::mutex g_mods_mtx;
std::vector<ModEntry> g_mods;
HostCapabilities g_host_caps{};
std::mutex g_vfs_snap_mtx;
std::shared_ptr<const VfsIndexMap> g_vfs_index_snap;
std::atomic<int> g_vfs_index_count{0};
bool g_session_locked_inited = false;
std::atomic<bool> g_startup_plugins_loaded{false};
std::unordered_map<std::string, bool> g_session_restart_only_enabled;
std::atomic<bool> g_mods_inited{false};
std::atomic<int> g_last_boot_result{YSX_CORE_BOOT_SUCCESS};
std::once_flag g_early_plugins_once;
HANDLE g_early_done_evt = nullptr;
std::atomic<bool> g_panel_open{false};
PhotoInput g_photo_input;
std::atomic<bool> g_overlay_dirty{true};
std::atomic<bool> g_needs_restart_note{false};
std::atomic<bool> g_bootstrap_failed{false};
std::atomic<int> g_ui_lang_pref{static_cast<int>(UiLangPref::Auto)};
std::atomic<int> g_detected_vfs_lang{-1}; // -1=unknown, 0=Zh, 1=En, 2=Ja
bool g_removed_restart_mod_active = false;

// ---------- Plugin Host (manages plugin loading & serialized toggle dispatch) ----------
struct LoadedPlugin {
    HMODULE module = nullptr;
    YsXMod_EarlyInit_Fn early_init_fn = nullptr;
    YsXMod_Init_Fn init_fn = nullptr;
    YsXMod_OnToggle_Fn on_toggle_fn = nullptr;
    YsXModHostAPI api{};
    std::string id;
    std::string mod_dir;
    std::string mod_rel_dir;
    std::string exe_dir;
    bool initialized = false;
    bool desired_enabled = false;
    bool delivered_enabled = false;
    bool in_flight = false;
    bool in_flight_enabled = false;
    uint64_t instance_id = 0;
    uint64_t desired_gen = 0;
    uint64_t delivered_gen = 0;
};

std::atomic<uint64_t> g_next_plugin_instance_id{1};

struct ModRuntimeRecord {
    bool initialized = false;
    bool degraded = false;
    bool load_failed = false;
    bool init_failed = false;
    bool missing_export = false;
    bool removed_pending_restart = false;
    DWORD last_error = 0;
    std::wstring fail_reason;
};

struct PresentCallbackEntry {
    std::string mod_id;
    bool active = true;
    YsXMod_Present_Fn cb = nullptr;
};

std::unordered_map<std::string, std::unique_ptr<LoadedPlugin>> g_plugins;
std::unordered_map<std::string, ModRuntimeRecord> g_mod_runtime;
std::mutex g_present_cb_mtx;
std::vector<PresentCallbackEntry> g_present_cbs;
std::atomic<int> g_present_cb_count{0};

std::mutex g_vfs_cb_mtx;
std::unordered_map<std::string, int> g_mod_priorities;
std::unordered_map<std::string, bool> g_mod_active_for_vfs;
VfsResolverVec g_vfs_cbs;
std::shared_ptr<const VfsResolverVec> g_vfs_cbs_snap;
std::atomic<int> g_vfs_cb_count{0};

std::string ToLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

uintptr_t Host_ScanText(const char* pattern_name, const char* ida_pattern, size_t* out_match_count) {
    AobResult res = ScanTextSection(pattern_name ? pattern_name : "", ida_pattern ? ida_pattern : "");
    if (out_match_count) *out_match_count = res.match_count;
    return res.address;
}

void* Host_AllocNearExec(uintptr_t anchor, size_t size) {
    return AllocNearModuleExec(anchor, size);
}

void Host_LogInfo(const char* module, const char* code, const char* msg) {
    LogInfo(module ? module : "PLUGIN", code ? code : "INFO", msg ? msg : "");
}

void Host_LogWarn(const char* module, const char* code, const char* msg) {
    LogWarn(module ? module : "PLUGIN", code ? code : "WARN", msg ? msg : "");
}

void Host_LogError(const char* module, const char* code, const char* msg, int popup) {
    LogError(module ? module : "PLUGIN", code ? code : "ERR", msg ? msg : "", popup != 0);
}

void Host_RegisterPresentCallback(const char* mod_id, YsXMod_Present_Fn cb) {
    if (!mod_id || !mod_id[0]) return;
    const std::string key = ToLowerAscii(mod_id);
    std::lock_guard<std::mutex> vlock(g_vfs_cb_mtx);
    auto ait = g_mod_active_for_vfs.find(key);
    const bool active = ait != g_mod_active_for_vfs.end() && ait->second;
    std::lock_guard<std::mutex> lock(g_present_cb_mtx);
    for (auto it = g_present_cbs.begin(); it != g_present_cbs.end(); ) {
        if (it->mod_id == key) it = g_present_cbs.erase(it);
        else ++it;
    }
    if (cb) {
        g_present_cbs.push_back(PresentCallbackEntry{key, active, cb});
    }
    g_present_cb_count.store(static_cast<int>(g_present_cbs.size()), std::memory_order_release);
}

void Host_RegisterVfsResolver(const char* mod_id, YsXMod_VfsResolve_Fn cb) {
    if (!mod_id || !mod_id[0]) return;
    const std::string key = ToLowerAscii(mod_id);
    std::lock_guard<std::mutex> lock(g_vfs_cb_mtx);
    for (auto it = g_vfs_cbs.begin(); it != g_vfs_cbs.end(); ) {
        if (ToLowerAscii(it->mod_id) == key) it = g_vfs_cbs.erase(it);
        else ++it;
    }
    if (cb) {
        int prio = 0;
        auto pit = g_mod_priorities.find(key);
        if (pit != g_mod_priorities.end()) prio = pit->second;
        bool active = false;
        auto ait = g_mod_active_for_vfs.find(key);
        if (ait != g_mod_active_for_vfs.end()) active = ait->second;
        g_vfs_cbs.push_back(VfsResolverEntry{std::string(mod_id), prio, active, cb});
        std::sort(g_vfs_cbs.begin(), g_vfs_cbs.end(), [](const VfsResolverEntry& a, const VfsResolverEntry& b) {
            if (a.priority != b.priority) return a.priority > b.priority;
            return _stricmp(a.mod_id.c_str(), b.mod_id.c_str()) < 0;
        });
    }
    g_vfs_cbs_snap = std::make_shared<const VfsResolverVec>(g_vfs_cbs);
    g_vfs_cb_count.store(static_cast<int>(g_vfs_cbs.size()), std::memory_order_release);
}

const void* Host_GetService(const char* service_name, uint32_t min_version, uint32_t* out_version);
const YsXUiServiceV1* GetValidatedUiServiceV1();

uint32_t BuildHostCapFlags() {
    uint32_t flags = 0;
    if (g_host_caps.vfs_available) flags |= YSX_HOST_CAP_VFS;
    const OverlayCapState ov_st = g_host_caps.GetOverlayState();
    if (ov_st == OverlayCapState::Available) {
        flags |= YSX_HOST_CAP_PRESENT;
    } else if (ov_st == OverlayCapState::Pending) {
        flags |= YSX_HOST_CAP_OVERLAY_PENDING;
    } else if (ov_st == OverlayCapState::Failed) {
        flags |= YSX_HOST_CAP_OVERLAY_FAILED;
    }
    if (g_host_caps.return_to_title_available) flags |= YSX_HOST_CAP_RETURN_TO_TITLE;
    if (g_host_caps.qpc_hook_available) flags |= YSX_HOST_CAP_QPC_HOOK;
    if (g_host_caps.raw_input_hook_available) flags |= YSX_HOST_CAP_RAWINPUT_HOOK;
    if (g_host_caps.lang_registry_available) flags |= YSX_HOST_CAP_LANG_REGISTRY;
    flags |= YSX_HOST_CAP_SERVICE_REGISTRY;
    if (const auto* ui = GetValidatedUiServiceV1()) {
        if (ui->is_mod_item_tab_available && ui->is_mod_item_tab_available()) {
            flags |= YSX_HOST_CAP_MOD_ITEM_TAB;
        }
    }
    return flags;
}

struct RegisteredService {
    std::string mod_id;
    std::string name;
    uint32_t version = 0;
    const void* iface_ptr = nullptr;
};

std::mutex g_services_mtx;
std::vector<RegisteredService> g_services;

bool HasPrimaryService(const CoreSpec& core) {
    std::lock_guard<std::mutex> lock(g_services_mtx);
    for (const auto& svc : g_services)
        if (!_stricmp(svc.name.c_str(), core.service) && CoreFor(svc.mod_id) == &core &&
            svc.iface_ptr && svc.version >= (!_stricmp(core.service, YSX_WORLD_SERVICE_NAME) ? YSX_WORLD_SERVICE_VERSION : 1u)) return true;
    return false;
}

int Host_RegisterService(const char* mod_id, const char* service_name, uint32_t version, const void* iface_ptr) {
    if (!mod_id || !mod_id[0] || !service_name || !service_name[0] || version == 0 || !iface_ptr) {
        return 0;
    }
    for (const auto& core : kCores) {
        if (_stricmp(core.service, service_name) || CoreFor(mod_id) == &core) continue;
        // Older installations use save_core as the system service fallback.
        if (_stricmp(service_name, "ysx.system") || _stricmp(mod_id, "save_core")) return 0;
        std::lock_guard<std::mutex> lock(g_vfs_cb_mtx);
        for (auto id : {core.id, core.legacy}) {
            auto it = g_mod_active_for_vfs.find(id);
            if (it != g_mod_active_for_vfs.end() && it->second) return 0;
        }
    }
    std::string conflict_owner;
    {
        std::lock_guard<std::mutex> lk(g_services_mtx);
        for (auto& svc : g_services) {
            if (_stricmp(svc.name.c_str(), service_name) == 0) {
                if (_stricmp(svc.mod_id.c_str(), mod_id) != 0) {
                    conflict_owner = svc.mod_id;
                    break;
                }
                svc.version = version;
                svc.iface_ptr = iface_ptr;
                return 1;
            }
        }
        if (conflict_owner.empty()) {
            g_services.push_back(RegisteredService{mod_id, service_name, version, iface_ptr});
            return 1;
        }
    }
    LogWarn("MODMGR", "SVC_CONFLICT",
            std::string("Rejected service '") + service_name + "' registration by '" + mod_id +
            "': already owned by '" + conflict_owner + "'");
    return 0;
}

struct ClaimedCodePatch {
    std::string mod_id;
    std::string tag;
    uintptr_t start = 0;
    uintptr_t end = 0;
};

std::mutex g_code_patches_mtx;
std::vector<ClaimedCodePatch> g_code_patches;

int Host_ClaimCodePatch(const char* mod_id, uintptr_t address, size_t length, const char* tag) {
    if (!mod_id || !mod_id[0] || address == 0 || length == 0) return 0;
    const uintptr_t end = address + length;
    if (end <= address) return 0;
    std::string conflict_owner;
    std::string conflict_tag;
    uintptr_t conflict_start = 0;
    uintptr_t conflict_end = 0;
    {
        std::lock_guard<std::mutex> lk(g_code_patches_mtx);
        for (const auto& cp : g_code_patches) {
            const bool overlaps = (address < cp.end && end > cp.start);
            if (!overlaps) continue;
            if (_stricmp(cp.mod_id.c_str(), mod_id) == 0) {
                if (cp.start == address && cp.end == end) return 1;
                continue;
            }
            conflict_owner = cp.mod_id;
            conflict_tag = cp.tag;
            conflict_start = cp.start;
            conflict_end = cp.end;
            break;
        }
        if (conflict_owner.empty()) {
            g_code_patches.push_back(ClaimedCodePatch{mod_id, tag ? tag : "", address, end});
            return 1;
        }
    }
    char buf[256]{};
    std::snprintf(buf, sizeof(buf),
                  "Rejected code patch [0x%llX..0x%llX) (%s) by '%s': overlaps [0x%llX..0x%llX) (%s) owned by '%s'.",
                  static_cast<unsigned long long>(address), static_cast<unsigned long long>(end),
                  tag ? tag : "unnamed", mod_id,
                  static_cast<unsigned long long>(conflict_start), static_cast<unsigned long long>(conflict_end),
                  conflict_tag.c_str(), conflict_owner.c_str());
    LogWarn("MODMGR", "PATCH_CONFLICT", buf);
    return 0;
}

void Host_ReleaseCodePatchesByMod(const char* mod_id) {
    if (!mod_id || !mod_id[0]) return;
    std::lock_guard<std::mutex> lk(g_code_patches_mtx);
    g_code_patches.erase(
        std::remove_if(g_code_patches.begin(), g_code_patches.end(),
                       [mod_id](const ClaimedCodePatch& cp) {
                           if (_stricmp(cp.mod_id.c_str(),mod_id)) return false;
                           if (_stricmp(mod_id,"save_core") || !ysx_compat::published.load(std::memory_order_acquire))
                               return true;
                           return ysx_compat::CanReleaseSaveRange(
                               reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)),0xf06000,cp.start);
                       }),
        g_code_patches.end());
}

struct RegisteredHotkey {
    uint32_t id = 0;
    std::string mod_id;
    uint32_t vk_code = 0;
    uint32_t modifiers = 0;
    YsXMod_Hotkey_Fn callback = nullptr;
    void* user_data = nullptr;
};

std::mutex g_hotkeys_mtx;
std::vector<RegisteredHotkey> g_hotkeys;
uint32_t g_next_hotkey_id = 1;

uint32_t Host_RegisterHotkey(const char* mod_id, uint32_t vk_code, uint32_t modifiers,
                             YsXMod_Hotkey_Fn callback, void* user_data) {
    if (!mod_id || !mod_id[0] || vk_code == 0 || !callback) return 0;
    const uint32_t norm_mods = modifiers & (YSX_MOD_KEY_CTRL | YSX_MOD_KEY_ALT | YSX_MOD_KEY_SHIFT);
    if (vk_code == VK_F8 && norm_mods == YSX_MOD_KEY_NONE) {
        LogWarn("MODMGR", "HOTKEY_CONFLICT",
                std::string("Rejected hotkey VK_F8 registration by '") + mod_id + "': reserved by Core MOD Manager.");
        return 0;
    }
    std::string conflict_owner;
    uint32_t assigned = 0;
    {
        std::lock_guard<std::mutex> lk(g_hotkeys_mtx);
        for (const auto& hk : g_hotkeys) {
            if (hk.vk_code == vk_code && hk.modifiers == norm_mods) {
                conflict_owner = hk.mod_id;
                break;
            }
        }
        if (conflict_owner.empty()) {
            assigned = g_next_hotkey_id++;
            g_hotkeys.push_back(RegisteredHotkey{assigned, mod_id, vk_code, norm_mods, callback, user_data});
            return assigned;
        }
    }
    char buf[192]{};
    std::snprintf(buf, sizeof(buf),
                  "Rejected hotkey vk=0x%X mods=0x%X registration by '%s': already owned by '%s'.",
                  vk_code, norm_mods, mod_id, conflict_owner.c_str());
    LogWarn("MODMGR", "HOTKEY_CONFLICT", buf);
    return 0;
}

int Host_UnregisterHotkey(uint32_t hotkey_id) {
    if (hotkey_id == 0) return 0;
    std::lock_guard<std::mutex> lk(g_hotkeys_mtx);
    const auto old_sz = g_hotkeys.size();
    g_hotkeys.erase(
        std::remove_if(g_hotkeys.begin(), g_hotkeys.end(),
                       [hotkey_id](const RegisteredHotkey& hk) { return hk.id == hotkey_id; }),
        g_hotkeys.end());
    return (g_hotkeys.size() != old_sz) ? 1 : 0;
}

void Host_UnregisterHotkeysByMod(const char* mod_id) {
    if (!mod_id || !mod_id[0]) return;
    std::lock_guard<std::mutex> lk(g_hotkeys_mtx);
    g_hotkeys.erase(
        std::remove_if(g_hotkeys.begin(), g_hotkeys.end(),
                       [mod_id](const RegisteredHotkey& hk) { return _stricmp(hk.mod_id.c_str(), mod_id) == 0; }),
        g_hotkeys.end());
}

bool DispatchRegisteredHotkey(uint32_t vk_code) {
    uint32_t mods = YSX_MOD_KEY_NONE;
    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= YSX_MOD_KEY_CTRL;
    if (GetKeyState(VK_MENU) & 0x8000)    mods |= YSX_MOD_KEY_ALT;
    if (GetKeyState(VK_SHIFT) & 0x8000)   mods |= YSX_MOD_KEY_SHIFT;
    std::string owner;
    YsXMod_Hotkey_Fn cb = nullptr;
    void* ud = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_hotkeys_mtx);
        for (const auto& hk : g_hotkeys) {
            if (hk.vk_code == vk_code && hk.modifiers == mods) {
                owner = ToLowerAscii(hk.mod_id);
                cb = hk.callback;
                ud = hk.user_data;
                break;
            }
        }
    }
    if (!cb) return false;
    {
        std::lock_guard<std::mutex> lock(g_vfs_cb_mtx);
        auto it = g_mod_active_for_vfs.find(owner);
        if (it == g_mod_active_for_vfs.end() || !it->second) return false;
    }
    try { cb(vk_code, mods, ud); }
    catch (...) { LogWarn("PLUGIN", "HOTKEY_EXCEPTION", "Hotkey callback threw"); return false; }
    return true;
}

const void* Host_GetService(const char* service_name, uint32_t min_version, uint32_t* out_version) {
    if (out_version) *out_version = 0;
    if (!service_name || !service_name[0]) return nullptr;
    std::string owner_key;
    const void* ptr = nullptr;
    uint32_t ver = 0;
    {
        std::lock_guard<std::mutex> lk(g_services_mtx);
        for (const auto& svc : g_services) {
            if (_stricmp(svc.name.c_str(), service_name) == 0 && svc.version >= min_version) {
                owner_key = ToLowerAscii(svc.mod_id);
                ptr = svc.iface_ptr;
                ver = svc.version;
                break;
            }
        }
    }
    if (!ptr) return nullptr;
    if (!IsCoreModId(owner_key)) {
        std::lock_guard<std::mutex> vlock(g_vfs_cb_mtx);
        auto ait = g_mod_active_for_vfs.find(owner_key);
        if (ait == g_mod_active_for_vfs.end() || !ait->second) {
            return nullptr;
        }
    }
    if (out_version) *out_version = ver;
    return ptr;
}

void Host_UnregisterServicesByMod(const char* mod_id) {
    if (!mod_id || !mod_id[0]) return;
    std::lock_guard<std::mutex> lk(g_services_mtx);
    g_services.erase(
        std::remove_if(g_services.begin(), g_services.end(),
                       [mod_id](const RegisteredService& s) { return _stricmp(s.mod_id.c_str(), mod_id) == 0; }),
        g_services.end());
}

uint64_t Host_GetEffectiveModsRevision();

// Only committed rows may be enumerated. g_mods can already contain the next
// state while revocation callbacks run outside g_mods_mtx.
struct EffectiveModRow {
    std::string id;
    std::string dir;
    int32_t priority;
    int is_service;
    int index_override;
    std::string provides_lang;
};
std::vector<EffectiveModRow> g_committed_effective_mods;
unsigned g_cleanup_depth = 0; // guarded by g_mods_mtx
bool g_pending_effective_bump = false;

void CaptureEffectiveModsLocked() {
    const std::string exe_root = GetExeDir();
    std::vector<EffectiveModRow> items;
    items.reserve(g_mods.size());
    for (const auto& m : g_mods) {
        if (!IsModSessionEffective(m)) continue;
        items.push_back(EffectiveModRow{
            m.id,
            exe_root + ModRelDir(m.id),
            static_cast<int32_t>(m.priority),
            m.is_service ? 1 : 0,
            m.index_override ? 1 : 0,
            m.provides_lang
        });
    }
    std::sort(items.begin(), items.end(), [](const EffectiveModRow& a, const EffectiveModRow& b) {
        if (a.priority != b.priority) return a.priority > b.priority;
        return _stricmp(a.id.c_str(), b.id.c_str()) < 0;
    });
    g_committed_effective_mods.swap(items);
}

void Host_VisitSavePackages(YsXPackageVisitor visitor,void* user) {
    if (!visitor) return;
    std::vector<ModEntry> mods;
    {
        std::lock_guard<std::mutex> lk(g_mods_mtx);
        mods=g_mods;
    }
    for(const auto& m:mods) {
        if(m.is_core || m.removed_pending_restart) continue;
        auto label=WideToUtf8(m.display_name);
        auto dir=GetExeDir()+ModRelDir(m.id);
        int state=m.plugin_failed?YSX_FAILED:IsModSessionEffective(m)?YSX_ACTIVE:
            !m.enabled?YSX_DISABLED:m.blocked?YSX_BLOCKED:YSX_RESTART;
        YsXSavePackage row{m.id.c_str(),m.save_uuid.c_str(),label.c_str(),m.package_version.c_str(),
            m.author.c_str(),dir.c_str(),state};
        visitor(&row,user);
    }
}
ResolvedLang ResolveUiLang(const std::vector<ModEntry>& mods_copy);
int Host_ConfirmSaveLoad(const char* report,int blocked) {
    std::vector<ModEntry> mods_copy;
    {
        std::lock_guard<std::mutex> lk(g_mods_mtx);
        mods_copy = g_mods;
    }
    const ResolvedLang lang = ResolveUiLang(mods_copy);
    auto text=Utf8ToWide(report);
    if (lang == ResolvedLang::En) {
        text += blocked ? L"\nCannot load this save. Restore the required content and try again."
                        : L"\nContinuing will preserve missing-package data in this save. Continue?";
        text += L"\nPress Ctrl+C to copy this report.";
    } else if (lang == ResolvedLang::Ja) {
        text += blocked ? L"\nこのセーブを読み込めません。必要なMODを復元してから再試行してください。"
                        : L"\n続行すると不足MODのデータは保持されたまま読み込まれます。続行しますか？";
        text += L"\nCtrl+C でメッセージをコピーできます。";
    } else {
        text += blocked ? L"\n无法读取此存档。请恢复所需内容后再试。"
                        : L"\n继续读取将保留缺失包的数据。是否继续？";
        text += L"\n按 Ctrl+C 可复制提示。";
    }
    const wchar_t* title = (lang == ResolvedLang::En) ? L"MOD Manager · Save Check"
                         : (lang == ResolvedLang::Ja) ? L"MODマネージャー · セーブ確認"
                         : L"MOD 管理器 · 存档检查";
    const auto result=MessageBoxW(GetActiveWindow(),text.c_str(),title,
        MB_SETFOREGROUND | (blocked?MB_OK|MB_ICONERROR:MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2));
    return !blocked && result==IDYES;
}

uint64_t Host_EnumerateEffectiveModsSnapshot(YsXMod_EnumMod_Fn cb, void* user_data) {
    std::vector<EffectiveModRow> items;
    uint64_t snap_rev;
    {
        std::lock_guard<std::mutex> lk(g_mods_mtx);
        snap_rev = Host_GetEffectiveModsRevision();
        items = g_committed_effective_mods;
    }
    if (cb) {
        for (const auto& it : items) {
            YsXEffectiveModInfo info{};
            info.struct_size = sizeof(YsXEffectiveModInfo);
            info.mod_id = it.id.c_str();
            info.mod_dir = it.dir.c_str();
            info.priority = it.priority;
            info.is_service = it.is_service;
            info.index_override = it.index_override;
            info.provides_lang = it.provides_lang.c_str();
            cb(&info, user_data);
        }
    }
    return snap_rev;
}

int Host_EnumerateEffectiveMods(YsXMod_EnumMod_Fn cb, void* user_data) {
    if (!cb) return 0;
    int count = 0;
    struct Wrap { YsXMod_EnumMod_Fn cb; void* ud; int* cnt; } w{cb, user_data, &count};
    Host_EnumerateEffectiveModsSnapshot([](const YsXEffectiveModInfo* info, void* ud) {
        auto* p = static_cast<Wrap*>(ud);
        ++(*p->cnt);
        p->cb(info, p->ud);
    }, &w);
    return count;
}

uint32_t Host_GetCapFlags() {
    return BuildHostCapFlags();
}

int32_t Host_RegisterCustomLanguage(const YsXCustomLanguageDesc* desc) {
    if (ysx_compat::Failed("language")) return -1;
    return RegisterCustomLanguage(desc);
}

int32_t Host_GetActiveGameLanguage() {
    return GetActiveGameLanguage();
}

int Host_GetActiveLanguageProvider(char* out_mod_id, size_t out_cap) {
    return GetActiveGameLanguageProvider(out_mod_id, out_cap);
}

// Validated service ABI helpers (check struct_size, version, and required entry points).
const YsXUiServiceV1* GetValidatedUiServiceV1() {
    uint32_t ver = 0;
    const auto* ui = static_cast<const YsXUiServiceV1*>(Host_GetService(YSX_UI_SERVICE_NAME, 1u, &ver));
    if (!ui || ver < 1u || ui->struct_size < offsetof(YsXUiServiceV1, set_item_new) || ui->version != 1u) {
        return nullptr;
    }
    return ui;
}

const YsXWorldServiceV1* GetValidatedWorldServiceV1() {
    uint32_t ver = 0;
    const auto* world = static_cast<const YsXWorldServiceV1*>(Host_GetService(YSX_WORLD_SERVICE_NAME, 1u, &ver));
    if (!world || ver < 1u || world->struct_size < sizeof(YsXWorldServiceV1) || world->version < 1u) {
        return nullptr;
    }
    return world;
}

// API v11: effective MOD set revision and lock-free-dispatch change callbacks.
struct EffectiveModsChangedEntry {
    std::string mod_id;
    YsXEffectiveModsChangedFn fn = nullptr;
};

std::atomic<uint64_t> g_effective_mods_rev{1};
std::mutex g_eff_mods_cb_mtx;
std::vector<EffectiveModsChangedEntry> g_eff_mods_cbs;

uint64_t Host_GetEffectiveModsRevision() {
    return g_effective_mods_rev.load(std::memory_order_acquire);
}

void Host_RegisterEffectiveModsChangedCallback(const char* mod_id, YsXEffectiveModsChangedFn cb) {
    if (!mod_id || !mod_id[0]) return;
    const std::string key = ToLowerAscii(mod_id);
    std::lock_guard<std::mutex> lk(g_eff_mods_cb_mtx);
    g_eff_mods_cbs.erase(
        std::remove_if(g_eff_mods_cbs.begin(), g_eff_mods_cbs.end(),
                       [&key](const EffectiveModsChangedEntry& e) { return e.mod_id == key; }),
        g_eff_mods_cbs.end());
    if (cb) {
        g_eff_mods_cbs.push_back(EffectiveModsChangedEntry{key, cb});
    }
}

void NotifyEffectiveModsChanged() {
    const uint64_t rev = g_effective_mods_rev.load(std::memory_order_acquire);
    std::vector<YsXEffectiveModsChangedFn> fns;
    {
        std::lock_guard<std::mutex> lk(g_eff_mods_cb_mtx);
        fns.reserve(g_eff_mods_cbs.size());
        for (const auto& e : g_eff_mods_cbs) {
            if (e.fn) fns.push_back(e.fn);
        }
    }
    for (auto fn : fns) {
        try { fn(rev); }
        catch (...) { LogWarn("PLUGIN", "REVISION_EXCEPTION", "Change callback threw"); }
    }
}

// API v8 forwarding wrappers: transparently delegate to core_ui ("ysx.ui" v1) when loaded.
uint32_t Host_RegisterModItem(const YsXModItemDesc* desc) {
    const auto* ui = GetValidatedUiServiceV1();
    return (ui && ui->register_mod_item) ? ui->register_mod_item(desc) : 0u;
}

int Host_UpdateModItem(uint32_t item_id, const YsXModItemDesc* desc) {
    const auto* ui = GetValidatedUiServiceV1();
    return (ui && ui->update_mod_item) ? ui->update_mod_item(item_id, desc) : 0;
}

int Host_UnregisterModItem(uint32_t item_id) {
    const auto* ui = GetValidatedUiServiceV1();
    return (ui && ui->unregister_mod_item) ? ui->unregister_mod_item(item_id) : 0;
}

void Host_UnregisterModItemsByMod(const char* mod_id) {
    const auto* ui = GetValidatedUiServiceV1();
    if (ui && ui->unregister_mod_items_by_mod) ui->unregister_mod_items_by_mod(mod_id);
}

void CleanupModHostResources(const char* mod_id) {
    if (!mod_id || !mod_id[0]) return;
    Host_RegisterPresentCallback(mod_id, nullptr);
    Host_RegisterVfsResolver(mod_id, nullptr);
    Host_RegisterEffectiveModsChangedCallback(mod_id, nullptr);
    // Clean up UI / World registrations BEFORE unregistering services owned by mod_id
    // so self-cleanup of core_ui or core_world can still resolve its own service interface.
    if (const auto* ui = GetValidatedUiServiceV1()) {
        if (ui->unregister_mod_items_by_mod) ui->unregister_mod_items_by_mod(mod_id);
        if (ui->unregister_hud_layers_by_mod) ui->unregister_hud_layers_by_mod(mod_id);
    }
    if (const auto* world = GetValidatedWorldServiceV1()) {
        if (world->unregister_by_mod) {
            world->unregister_by_mod(mod_id);
        }
    }
    const auto* music = static_cast<const YsXMusicV1*>(Host_GetService("ysx.music", 1, nullptr));
    if (music && music->size >= offsetof(YsXMusicV1, release_owner) + sizeof(music->release_owner) &&
        music->version == 1 && music->release_owner) {
        music->release_owner(mod_id);
    }
    Host_UnregisterServicesByMod(mod_id);
    Host_UnregisterHotkeysByMod(mod_id);
    Host_ReleaseCodePatchesByMod(mod_id);
}

void ReconcileRuntimeStateIfNeeded();

enum class ReconcileState : int {
    Idle = 0,
    Scheduled = 1,
    Running = 2,
    RunningPending = 3
};

std::mutex g_reconcile_sched_mtx;
ReconcileState g_reconcile_state = ReconcileState::Idle;
bool g_reconcile_thread_active = false;
std::atomic<uint64_t> g_dep_gen{1};
std::atomic<uint64_t> g_dep_reconciled_gen{1};

DWORD WINAPI ReconcileFallbackThread(LPVOID) {
    Sleep(50);
    {
        std::lock_guard<std::mutex> lk(g_reconcile_sched_mtx);
        g_reconcile_thread_active = false;
    }
    ReconcileRuntimeStateIfNeeded();
    return 0;
}

void RequestRuntimeReconcile(bool spawn_fallback_thread) {
    bool need_spawn = false;
    {
        std::lock_guard<std::mutex> lk(g_reconcile_sched_mtx);
        if (g_reconcile_state == ReconcileState::Idle) {
            g_reconcile_state = ReconcileState::Scheduled;
            if (spawn_fallback_thread && !g_reconcile_thread_active) {
                g_reconcile_thread_active = true;
                need_spawn = true;
            }
        } else if (g_reconcile_state == ReconcileState::Scheduled) {
            if (spawn_fallback_thread && !g_reconcile_thread_active) {
                g_reconcile_thread_active = true;
                need_spawn = true;
            }
        } else if (g_reconcile_state == ReconcileState::Running) {
            g_reconcile_state = ReconcileState::RunningPending;
        }
    }
    if (need_spawn) {
        HANDLE th = CreateThread(nullptr, 0, ReconcileFallbackThread, nullptr, 0, nullptr);
        if (th) {
            CloseHandle(th);
        } else {
            {
                std::lock_guard<std::mutex> lk(g_reconcile_sched_mtx);
                g_reconcile_thread_active = false;
            }
            // Keep ReconcileState::Scheduled so Present thread or the next request can retry spawning.
            char buf[128]{};
            std::snprintf(buf, sizeof(buf),
                          "Failed to spawn fallback reconcile thread (err=%lu); reconcile remains scheduled.",
                          GetLastError());
            LogWarn("MODMGR", "RECONCILE_THREAD_FAIL", buf);
        }
    }
}

void Host_ReportStatus(const char* mod_id, int status, const char* reason_utf8) {
    if (!mod_id || !mod_id[0]) return;
    const std::string key = ToLowerAscii(mod_id);
    const std::wstring w_reason = (reason_utf8 && reason_utf8[0]) ? Utf8ToWide(reason_utf8) : L"";
    bool revoke_cbs = false;
    {
        std::lock_guard<std::mutex> lk(g_mods_mtx);
        auto& rt = g_mod_runtime[key];
        if (status == YSX_MOD_STATUS_DEGRADED) {
            rt.degraded = true;
            rt.fail_reason = !w_reason.empty() ? w_reason : L"降级运行";
            for (auto& entry : g_mods) {
                if (_stricmp(entry.id.c_str(), mod_id) == 0) {
                    entry.plugin_degraded = true;
                    if (!entry.blocked && !entry.plugin_failed) entry.status_reason = rt.fail_reason;
                    break;
                }
            }
            LogWarn("PLUGIN", "DEGRADED",
                    std::string(mod_id) + " reported degraded status: " + (reason_utf8 ? reason_utf8 : ""));
        } else if (status == YSX_MOD_STATUS_FAILED) {
            rt.initialized = false;
            rt.init_failed = true;
            rt.degraded = false;
            rt.fail_reason = !w_reason.empty() ? w_reason : L"初始化失败";
            auto pit = g_plugins.find(key);
            if (pit != g_plugins.end() && pit->second) {
                pit->second->initialized = false;
                pit->second->desired_enabled = false;
                pit->second->delivered_enabled = false;
                ++pit->second->desired_gen;
                pit->second->delivered_gen = pit->second->desired_gen;
            }
            g_session_restart_only_enabled[key] = false;
            for (auto& entry : g_mods) {
                if (_stricmp(entry.id.c_str(), mod_id) == 0) {
                    entry.plugin_failed = true;
                    entry.plugin_degraded = false;
                    entry.session_active = false;
                    if (!entry.blocked) entry.status_reason = rt.fail_reason;
                    break;
                }
            }
            revoke_cbs = true;
            g_dep_gen.fetch_add(1, std::memory_order_release);
            LogWarn("PLUGIN", "STATUS_FAILED",
                    std::string(mod_id) + " reported failed status: " + (reason_utf8 ? reason_utf8 : ""));
        } else if (status == YSX_MOD_STATUS_OK) {
            rt.degraded = false;
            if (!rt.load_failed && !rt.init_failed && !rt.missing_export) {
                rt.fail_reason.clear();
            }
            for (auto& entry : g_mods) {
                if (_stricmp(entry.id.c_str(), mod_id) == 0) {
                    entry.plugin_degraded = false;
                    if (!entry.blocked && !entry.plugin_failed) entry.status_reason.clear();
                    break;
                }
            }
        }
    }
    if (revoke_cbs) {
        CleanupModHostResources(mod_id);
        if (g_startup_plugins_loaded.load(std::memory_order_acquire)) {
            RequestRuntimeReconcile(true);
        }
    }
    g_overlay_dirty.store(true);
}

std::string g_last_effective_mods_sig;

std::string BuildEffectiveModsSigLocked() {
    std::vector<std::string> eff_rows;
    eff_rows.reserve(g_mods.size());
    for (const auto& m : g_mods) {
        if (!IsModSessionEffective(m)) continue;
        eff_rows.push_back(ToLowerAscii(m.id) + "|" + std::to_string(m.priority) + "|" +
                           (m.is_service ? "1" : "0") + "|" + (m.index_override ? "1" : "0") + "|" +
                           ToLowerAscii(m.provides_lang));
    }
    std::sort(eff_rows.begin(), eff_rows.end());
    std::string sig;
    for (const auto& r : eff_rows) {
        sig += r;
        sig.push_back('\n');
    }
    return sig;
}

bool CommitEffectiveModsRevLocked(bool force_bump = false) {
    // A panel rescan, live toggle and fallback reconciliation can overlap.
    g_pending_effective_bump |= force_bump;
    if (g_cleanup_depth != 0 ||
        g_dep_gen.load(std::memory_order_acquire) != g_dep_reconciled_gen.load(std::memory_order_acquire)) {
        return false;
    }
    force_bump = g_pending_effective_bump;
    g_pending_effective_bump = false;
    std::string sig = BuildEffectiveModsSigLocked();
    if (force_bump || sig != g_last_effective_mods_sig) {
        CaptureEffectiveModsLocked();
        g_last_effective_mods_sig = std::move(sig);
        g_effective_mods_rev.fetch_add(1, std::memory_order_release);
        return true;
    }
    return false;
}

void SyncVfsResolverStatesLocked() {

    {
        std::lock_guard<std::mutex> vlock(g_vfs_cb_mtx);
        g_mod_priorities.clear();
        g_mod_active_for_vfs.clear();
        for (const auto& m : g_mods) {
            const std::string key = ToLowerAscii(m.id);
            g_mod_priorities[key] = m.priority;
            g_mod_active_for_vfs[key] = IsModSessionEffective(m);
        }
        {
            std::lock_guard<std::mutex> plock(g_present_cb_mtx);
            for (auto& pcb : g_present_cbs) {
                auto ait = g_mod_active_for_vfs.find(pcb.mod_id);
                pcb.active = (ait != g_mod_active_for_vfs.end()) ? ait->second : false;
            }
        }
    }
    std::lock_guard<std::mutex> vlock(g_vfs_cb_mtx);
    for (auto& cb : g_vfs_cbs) {
        const std::string key = ToLowerAscii(cb.mod_id);
        auto pit = g_mod_priorities.find(key);
        if (pit != g_mod_priorities.end()) cb.priority = pit->second;
        auto ait = g_mod_active_for_vfs.find(key);
        cb.active = (ait != g_mod_active_for_vfs.end() && ait->second);
    }
    std::sort(g_vfs_cbs.begin(), g_vfs_cbs.end(), [](const VfsResolverEntry& a, const VfsResolverEntry& b) {
        if (a.priority != b.priority) return a.priority > b.priority;
        return _stricmp(a.mod_id.c_str(), b.mod_id.c_str()) < 0;
    });
    g_vfs_cbs_snap = std::make_shared<const VfsResolverVec>(g_vfs_cbs);
    g_vfs_cb_count.store(static_cast<int>(g_vfs_cbs.size()), std::memory_order_release);

}

void UpdateRestartNoteLocked() {
    bool need_restart = g_removed_restart_mod_active;
    for (const auto& m : g_mods) {
        if (need_restart) break;
        if (!m.hot_toggle) {
            if ((m.enabled && !m.blocked && !m.plugin_failed) != m.session_active) {
                need_restart = true;
                break;
            }
        } else if (m.has_plugin_dll) {
            if (m.plugin_unloaded && m.enabled && !m.blocked) {
                need_restart = true;
                break;
            }
            auto pit = g_plugins.find(ToLowerAscii(m.id));
            if (pit != g_plugins.end() && pit->second && pit->second->initialized &&
                !pit->second->on_toggle_fn &&
                pit->second->delivered_enabled != IsModSessionEffective(m)) {
                need_restart = true;
                break;
            }
        }
    }
    g_needs_restart_note.store(need_restart, std::memory_order_release);
}

bool FileExistsUtf8(const std::string& path) {
    const std::wstring wp = Utf8ToWide(path);
    if (wp.empty()) return false;
    DWORD attr = GetFileAttributesW(wp.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool LoadPluginUnlocked(const std::string& mod_id, const std::string& exe_dir, bool early_phase) {
    if (IsCoreModId(mod_id)) return false;
    const std::string key = ToLowerAscii(mod_id);
    const std::string mod_rel_dir = ModRelDir(mod_id);
    const std::string mod_dir = exe_dir + mod_rel_dir;
    const std::string dll_path = mod_dir + "plugin.dll";

    bool mod_enabled = false;
    bool mod_blocked = false;
    bool mod_hot_toggle = false;
    {
        std::lock_guard<std::mutex> lk(g_mods_mtx);
        if (g_plugins.find(key) != g_plugins.end()) return false;
        ModEntry* mp = nullptr;
        for (auto& entry : g_mods) {
            if (_stricmp(entry.id.c_str(), mod_id.c_str()) == 0) {
                mp = &entry;
                break;
            }
        }
        if (!mp) return false;
        mp->has_plugin_dll = FileExistsUtf8(dll_path);
        if (!mp->has_plugin_dll) return false;
        if (mp->blocked) {
            mp->plugin_unloaded = true;
            return false;
        }
        if (early_phase != mp->early_init) {
            return false;
        }
        if (!mp->enabled && !mp->hot_toggle) {
            mp->plugin_unloaded = true;
            LogInfo("PLUGIN", "SKIP_UNLOADED",
                    mp->id + "\\plugin.dll skipped (disabled with hot_toggle=0; physical isolation).");
            return false;
        }
        mod_enabled = mp->enabled;
        mod_blocked = mp->blocked;
        mod_hot_toggle = mp->hot_toggle;
    }

    auto commit_failure = [&](bool is_load_fail, bool is_missing_export, DWORD err_code, const wchar_t* reason) {
        std::lock_guard<std::mutex> lk(g_mods_mtx);
        auto& rt = g_mod_runtime[key];
        const bool keep_plugin_reason = (!is_load_fail && !is_missing_export && rt.init_failed && !rt.fail_reason.empty());
        rt.initialized = false;
        rt.degraded = false;
        rt.load_failed = is_load_fail;
        rt.missing_export = is_missing_export;
        rt.init_failed = (!is_load_fail && !is_missing_export);
        rt.last_error = err_code;
        if (!keep_plugin_reason) {
            rt.fail_reason = reason ? reason : L"初始化失败";
        }

        for (auto& entry : g_mods) {
            if (_stricmp(entry.id.c_str(), mod_id.c_str()) == 0) {
                entry.plugin_failed = true;
                entry.plugin_degraded = false;
                entry.plugin_unloaded = false;
                entry.session_active = false;
                if (!entry.blocked) entry.status_reason = rt.fail_reason;
                break;
            }
        }
        if (!mod_hot_toggle) {
            g_session_restart_only_enabled[key] = false;
        }
        // State only. Failed initializers are revoked outside g_mods_mtx.
    };

    const std::wstring w_dll = Utf8ToWide(dll_path);
    HMODULE hm = LoadLibraryW(w_dll.c_str());
    if (!hm) {
        const DWORD load_err = GetLastError();
        commit_failure(true, false, load_err, L"加载失败");
        char buf[192]{};
        std::snprintf(buf, sizeof(buf), "LoadLibraryW failed for %s\\plugin.dll (err=%lu)", mod_id.c_str(), load_err);
        LogWarn("PLUGIN", "LOAD_FAIL", buf);
        return true;
    }

    auto p = std::make_unique<LoadedPlugin>();
    p->instance_id = g_next_plugin_instance_id.fetch_add(1, std::memory_order_relaxed);
    p->module = hm;
    p->id = mod_id;
    p->mod_dir = mod_dir;
    p->mod_rel_dir = mod_rel_dir;
    p->exe_dir = exe_dir;
    p->early_init_fn = reinterpret_cast<YsXMod_EarlyInit_Fn>(GetProcAddress(hm, "YsXMod_EarlyInit"));
    p->init_fn = reinterpret_cast<YsXMod_Init_Fn>(GetProcAddress(hm, "YsXMod_Init"));
    p->on_toggle_fn = reinterpret_cast<YsXMod_OnToggle_Fn>(GetProcAddress(hm, "YsXMod_OnToggle"));

    p->api.struct_size = sizeof(YsXModHostAPI);
    p->api.api_version = YSX_MOD_PLUGIN_API_VERSION;
    p->api.mod_id = p->id.c_str();
    p->api.mod_dir = p->mod_dir.c_str();
    p->api.exe_dir = p->exe_dir.c_str();
    p->api.initial_enabled = mod_enabled ? 1 : 0;
    p->api.scan_text = &Host_ScanText;
    p->api.query_compat = &ysx_compat::Query;
    p->api.alloc_near_exec = &Host_AllocNearExec;
    p->api.log_info = &Host_LogInfo;
    p->api.log_warn = &Host_LogWarn;
    p->api.log_error = &Host_LogError;
    p->api.register_present_callback = &Host_RegisterPresentCallback;
    p->api.register_vfs_resolver = &Host_RegisterVfsResolver;
    p->api.host_version_major = static_cast<uint32_t>(kHostVersionMajor);
    p->api.host_version_minor = static_cast<uint32_t>(kHostVersionMinor);
    p->api.mod_rel_dir = p->mod_rel_dir.c_str();
    p->api.host_cap_flags = BuildHostCapFlags();
    p->api.report_status = &Host_ReportStatus;
    p->api.get_host_cap_flags = &Host_GetCapFlags;
    p->api.register_custom_language = &Host_RegisterCustomLanguage;
    p->api.get_active_game_language = &Host_GetActiveGameLanguage;
    p->api.register_mod_item = &Host_RegisterModItem;
    p->api.update_mod_item = &Host_UpdateModItem;
    p->api.unregister_mod_item = &Host_UnregisterModItem;
    p->api.unregister_mod_items_by_mod = &Host_UnregisterModItemsByMod;
    p->api.register_service = &Host_RegisterService;
    p->api.get_service = &Host_GetService;
    p->api.unregister_services_by_mod = &Host_UnregisterServicesByMod;
    p->api.enumerate_effective_mods = &Host_EnumerateEffectiveMods;
    p->api.get_effective_mods_revision = &Host_GetEffectiveModsRevision;
    p->api.register_effective_mods_changed_callback = &Host_RegisterEffectiveModsChangedCallback;
    p->api.enumerate_effective_mods_snapshot = &Host_EnumerateEffectiveModsSnapshot;
    p->api.get_active_language_provider = &Host_GetActiveLanguageProvider;
    p->api.claim_code_patch = &Host_ClaimCodePatch;
    p->api.release_code_patches_by_mod = &Host_ReleaseCodePatchesByMod;
    p->api.register_hotkey = &Host_RegisterHotkey;
    p->api.unregister_hotkey = &Host_UnregisterHotkey;
    p->api.unregister_hotkeys_by_mod = &Host_UnregisterHotkeysByMod;
    p->api.visit_save_packages = &Host_VisitSavePackages;
    p->api.confirm_save_load = &Host_ConfirmSaveLoad;
    if (key == "photo_mode") {
        p->api.set_photo_capture = [](int on){ g_photo_input.set(on != 0); };
        p->api.take_photo_command = []() -> uint32_t { return g_photo_input.take(); };
        p->api.photo_panel_open = []() -> int { return g_panel_open.load(); };
    }

    bool failed = false;
    auto entry_fn = (early_phase && p->early_init_fn) ? p->early_init_fn : p->init_fn;
    if (entry_fn) {
        // Call third-party plugin init WITHOUT holding g_mods_mtx to prevent any reentrant deadlock.
        bool ret_ok = false;
        try { ret_ok = entry_fn(&p->api) != 0; }
        catch (...) { LogWarn("PLUGIN", "INIT_EXCEPTION", mod_id); }
        if (const auto* core = CoreFor(key); ret_ok && core && !HasPrimaryService(*core)) {
            LogWarn("PLUGIN", "MISSING_SERVICE", core->service);
            ret_ok = false;
        }
        bool self_reported_failed = false;
        {
            std::lock_guard<std::mutex> lk(g_mods_mtx);
            auto rtit = g_mod_runtime.find(key);
            if (rtit != g_mod_runtime.end() && rtit->second.init_failed) {
                self_reported_failed = true;
            }
        }
        p->initialized = ret_ok && !self_reported_failed;
        const bool init_active = mod_enabled && !mod_blocked;
        p->desired_enabled = init_active;
        p->delivered_enabled = init_active;
        p->desired_gen = 1;
        p->delivered_gen = 1;
        if (!p->initialized) {
            RevokeCustomLanguagesForMod(mod_id);
            CleanupModHostResources(mod_id.c_str());
            commit_failure(false, false, 0, L"初始化失败");
            failed = true;
        }
        LogInfo("PLUGIN", p->initialized ? (early_phase ? "EARLY_INIT_OK" : "INIT_OK") : "INIT_FAIL",
                mod_id + "\\plugin.dll " + (p->initialized ? "initialized" : "init failed (callbacks, services & VFS revoked)"));
    } else {
        commit_failure(false, true, 0, L"插件格式错误");
        failed = true;
        LogWarn("PLUGIN", "NO_INIT", mod_id + "\\plugin.dll missing YsXMod_Init/EarlyInit export");
    }

    {
        std::lock_guard<std::mutex> lk(g_mods_mtx);
        if (!failed) {
            auto& rt = g_mod_runtime[key];
            rt.initialized = true;
            rt.load_failed = false;
            rt.init_failed = false;
            rt.missing_export = false;
            rt.last_error = 0;
            if (!rt.degraded) {
                rt.fail_reason.clear();
            }
            for (auto& entry : g_mods) {
                if (_stricmp(entry.id.c_str(), mod_id.c_str()) == 0) {
                    entry.plugin_unloaded = false;
                    entry.plugin_failed = false;
                    entry.plugin_degraded = rt.degraded;
                    if (rt.degraded && !entry.blocked && !rt.fail_reason.empty()) {
                        entry.status_reason = rt.fail_reason;
                    }
                    break;
                }
            }
        }
        g_plugins.emplace(key, std::move(p));
    }
    return failed;
}

struct PendingToggleItem {
    std::string key;
    bool enabled = false;
    uint64_t generation = 0;
    uint64_t instance_id = 0;
};

std::mutex g_toggle_dispatch_mtx;

// Updates desired_enabled + generation under g_mods_mtx for all live hot-toggle plugins.
void SyncPluginDesiredToggleStatesLocked() {
    for (const auto& m : g_mods) {
        if (!m.hot_toggle) continue;
        const std::string key = ToLowerAscii(m.id);
        auto it = g_plugins.find(key);
        if (it == g_plugins.end() || !it->second || !it->second->initialized || !it->second->on_toggle_fn) continue;
        const bool want_active = IsModSessionEffective(m);
        if (it->second->desired_enabled != want_active) {
            it->second->desired_enabled = want_active;
            ++it->second->desired_gen;
        }
    }
}

// Single serialized dispatcher: drains all pending plugin OnToggle transitions in dependency order
// (reverse topo for disable, forward topo for enable), dropping stale generations and NEVER holding
// g_mods_mtx or g_reconcile_sched_mtx while invoking third-party callbacks.
void DrainPluginToggleDispatcher() {
    std::lock_guard<std::mutex> dispatch_lk(g_toggle_dispatch_mtx);
    for (;;) {
        std::vector<PendingToggleItem> batch;
        {
            std::lock_guard<std::mutex> lk(g_mods_mtx);
            const size_t n = g_mods.size();
            std::unordered_map<std::string, size_t> key_to_idx;
            key_to_idx.reserve(n);
            for (size_t i = 0; i < n; ++i) {
                key_to_idx[ToLowerAscii(g_mods[i].id)] = i;
            }

            // Build deterministic Kahn topological order across all mods (dependencies before dependents)
            std::vector<int> indeg(n, 0);
            std::vector<std::vector<size_t>> adj(n);
            for (size_t u = 0; u < n; ++u) {
                for (const auto& dep_id : g_mods[u].requires_ids) {
                    auto it = key_to_idx.find(ToLowerAscii(dep_id));
                    if (it != key_to_idx.end() && it->second != u) {
                        adj[it->second].push_back(u);
                        ++indeg[u];
                    }
                }
            }

            std::vector<size_t> ready;
            ready.reserve(n);
            for (size_t u = 0; u < n; ++u) {
                if (indeg[u] == 0) ready.push_back(u);
            }
            auto ready_cmp = [&](size_t a, size_t b) {
                if (g_mods[a].priority != g_mods[b].priority) return g_mods[a].priority > g_mods[b].priority;
                return _stricmp(g_mods[a].id.c_str(), g_mods[b].id.c_str()) < 0;
            };

            std::vector<size_t> topo;
            topo.reserve(n);
            std::vector<bool> visited(n, false);
            while (!ready.empty()) {
                std::sort(ready.begin(), ready.end(), ready_cmp);
                const size_t u = ready.front();
                ready.erase(ready.begin());
                topo.push_back(u);
                visited[u] = true;
                for (size_t v : adj[u]) {
                    if (--indeg[v] == 0) ready.push_back(v);
                }
            }
            for (size_t u = 0; u < n; ++u) {
                if (!visited[u]) topo.push_back(u);
            }

            // Phase 0: disable plugins whose MOD folder was removed during session
            for (const auto& kv : g_plugins) {
                const auto& p = kv.second;
                if (!p || !p->initialized || !p->on_toggle_fn) continue;
                if (key_to_idx.find(kv.first) != key_to_idx.end()) continue;
                if (!p->desired_enabled && p->delivered_enabled) {
                    batch.push_back(PendingToggleItem{kv.first, false, p->desired_gen, p->instance_id});
                }
            }

            // Phase 1: disable (0) in REVERSE topological order (dependents off before their dependencies)
            for (auto rit = topo.rbegin(); rit != topo.rend(); ++rit) {
                const std::string key = ToLowerAscii(g_mods[*rit].id);
                auto it = g_plugins.find(key);
                if (it == g_plugins.end() || !it->second || !it->second->initialized || !it->second->on_toggle_fn) continue;
                const auto& p = it->second;
                if (!p->desired_enabled && p->delivered_enabled) {
                    batch.push_back(PendingToggleItem{key, false, p->desired_gen, p->instance_id});
                }
            }

            // Phase 2: enable (1) in FORWARD topological order (dependencies on before their dependents)
            for (size_t idx : topo) {
                const std::string key = ToLowerAscii(g_mods[idx].id);
                auto it = g_plugins.find(key);
                if (it == g_plugins.end() || !it->second || !it->second->initialized || !it->second->on_toggle_fn) continue;
                const auto& p = it->second;
                if (p->desired_enabled && !p->delivered_enabled) {
                    batch.push_back(PendingToggleItem{key, true, p->desired_gen, p->instance_id});
                }
            }
        }

        if (batch.empty()) break;
        const uint64_t batch_dep_gen = g_dep_gen.load(std::memory_order_acquire);
        if (g_dep_reconciled_gen.load(std::memory_order_acquire) < batch_dep_gen) {
            // Dependency state changed after failure; stop dispatching enables until reconcile completes.
            return;
        }

        for (const auto& item : batch) {
            if (item.enabled && g_dep_gen.load(std::memory_order_acquire) != batch_dep_gen) {
                // A dependency failed or changed mid-batch; exit dispatcher completely so reconcile recomputes.
                return;
            }
            YsXMod_OnToggle_Fn fn_to_call = nullptr;
            {
                std::lock_guard<std::mutex> lk(g_mods_mtx);
                if (item.enabled &&
                    (g_cleanup_depth != 0 || g_dep_gen.load(std::memory_order_acquire) != batch_dep_gen ||
                     g_dep_reconciled_gen.load(std::memory_order_acquire) < batch_dep_gen)) {
                    // Re-verified under g_mods_mtx so a concurrent Host_ReportStatus(FAILED)
                    // cannot race past the unlocked check above.
                    return;
                }
                auto it = g_plugins.find(item.key);
                if (it == g_plugins.end() || !it->second || !it->second->initialized ||
                    !it->second->on_toggle_fn || it->second->instance_id != item.instance_id) {
                    continue;
                }
                auto& p = it->second;
                // Drop stale notifications whose generation was superseded by a newer state change.
                if (p->desired_gen != item.generation || p->desired_enabled != item.enabled || p->delivered_enabled == item.enabled) {
                    continue;
                }
                p->in_flight = true;
                p->in_flight_enabled = item.enabled;
                fn_to_call = p->on_toggle_fn;
            }

            if (fn_to_call) {
                try { fn_to_call(item.enabled ? 1 : 0); }
                catch (...) { Host_ReportStatus(item.key.c_str(), YSX_MOD_STATUS_FAILED, "Toggle callback threw"); }
            }

            {
                std::lock_guard<std::mutex> lk(g_mods_mtx);
                auto it = g_plugins.find(item.key);
                if (it != g_plugins.end() && it->second && it->second->instance_id == item.instance_id) {
                    it->second->in_flight = false;
                    // Record what was actually executed if the plugin did not report FAILED during callback.
                    // If desired_enabled flipped mid-callback, the next outer-loop iteration sees
                    // desired_enabled != delivered_enabled and dispatches the compensating toggle.
                    if (it->second->initialized) {
                        it->second->delivered_enabled = item.enabled;
                        it->second->delivered_gen = item.generation;
                    }
                }
            }
        }
    }
}

// Overlay geometry in client pixels
struct UiButton {
    RECT rect{0, 0, 0, 0};
    bool hover = false;
    void Reset() {
        rect = {0, 0, 0, 0};
        hover = false;
    }
};

enum BtnId {
    BTN_CLOSE = 0,
    BTN_LANG,
    BTN_OPEN_DIR,
    BTN_TO_TITLE,
    BTN_CONFIRM_YES,
    BTN_CONFIRM_NO,
    BTN_TAB_MODS,
    BTN_TAB_IDS,
    BTN_TAB_OWNERS,
    BTN_TAB_DEPS,
    BTN_TAB_IOSAVE,
    BTN_COUNT
};

struct RowHitbox {
    RECT rect{0, 0, 0, 0};
    std::string mod_id;
};

UiButton g_buttons[BTN_COUNT]{};
RECT g_header_rect{0, 0, 0, 0};
RECT g_panel_rect{0, 0, 0, 0};
std::vector<RowHitbox> g_row_rects;
int g_hover_row = -1;
int g_active_tab = 0; // 0=MODs, 1=IDs, 2=Owners, 3=Deps, 4=IO&Save
int g_diag_scroll = 0;
int g_diag_total_lines = 0;
int g_mod_scroll = 0;
int g_mod_max_scroll = 0;
bool g_confirm_to_title = false;
bool g_pos_inited = false;
int g_panel_x = 0;
int g_panel_y = 0;
bool g_dragging = false;
int g_drag_off_x = 0;
int g_drag_off_y = 0;

// Dynamic Return-to-Title resolver (verified from pause menu "ToTitle" sequence)
using RetTitlePrep_Fn   = void (*)();
using RetTitleQueue_Fn  = void (*)(void*, uint64_t, uint64_t, const char*);
using RetTitleFlush_Fn  = void (*)(void*, float);

RetTitlePrep_Fn  g_fn_ret_prep  = nullptr;
RetTitleQueue_Fn g_fn_ret_queue = nullptr;
RetTitleFlush_Fn g_fn_ret_flush = nullptr;
void**           g_app_ptr_slot = nullptr;
const char*      g_str_to_title = nullptr;
std::atomic<bool> g_ret_title_ready{false};
std::atomic<bool> g_pending_return_to_title{false};

uintptr_t ResolveRipTarget(uintptr_t ins_addr, int disp_off, int ins_len) {
    int32_t disp = 0;
    std::memcpy(&disp, reinterpret_cast<const void*>(ins_addr + disp_off), 4);
    return static_cast<uintptr_t>(static_cast<int64_t>(ins_addr + ins_len) + disp);
}

void ResolveReturnToTitle() {
    const char* kPat =
        "E8 ? ? ? ? 4C 8D 0D ? ? ? ? 48 8B 0D ? ? ? ? 48 81 C1 B8 E3 01 00 E8 ? ? ? ? 48 8B 0D ? ? ? ? 0F 57 C9 48 81 C1 B8 E3 01 00 E8 ? ? ? ?";
    AobResult res = ScanTextSection("ReturnToTitle_UI", kPat);
    if (!res.address || res.match_count != 1) {
        LogWarn("MODMGR", "RET_TITLE_AOB", "Return-to-title pattern not unique or not found.");
        return;
    }
    const uintptr_t base = res.address;
    g_fn_ret_prep  = reinterpret_cast<RetTitlePrep_Fn>(ResolveRipTarget(base, 1, 5));
    g_str_to_title = reinterpret_cast<const char*>(ResolveRipTarget(base + 5, 3, 7));
    g_app_ptr_slot = reinterpret_cast<void**>(ResolveRipTarget(base + 12, 3, 7));
    g_fn_ret_queue = reinterpret_cast<RetTitleQueue_Fn>(ResolveRipTarget(base + 26, 1, 5));
    g_fn_ret_flush = reinterpret_cast<RetTitleFlush_Fn>(ResolveRipTarget(base + 48, 1, 5));

    if (!g_fn_ret_prep || !g_str_to_title || !g_app_ptr_slot || !g_fn_ret_queue || !g_fn_ret_flush) {
        LogWarn("MODMGR", "RET_TITLE_PTR", "One or more Return-to-title pointers resolved null.");
        return;
    }
    g_ret_title_ready.store(true);
    char msg[192]{};
    std::snprintf(msg, sizeof(msg),
                  "Resolved ReturnToTitle: prep=%p queue=%p flush=%p app_slot=%p cmd='%s'",
                  reinterpret_cast<void*>(g_fn_ret_prep),
                  reinterpret_cast<void*>(g_fn_ret_queue),
                  reinterpret_cast<void*>(g_fn_ret_flush),
                  reinterpret_cast<void*>(g_app_ptr_slot),
                  g_str_to_title);
    LogInfo("MODMGR", "RET_TITLE_OK", msg);
}

bool SafeReadByte(const void* ptr, uint8_t* out_val) {
    if (!ptr || !out_val) return false;
    __try {
        *out_val = *reinterpret_cast<const uint8_t*>(ptr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool IsSceneLoadingNow() {
    if (!g_app_ptr_slot) return false;
    uint8_t* app = static_cast<uint8_t*>(*g_app_ptr_slot);
    if (!app) return false;
    uint8_t flag_c1 = 0;
    return SafeReadByte(app + 0xC1, &flag_c1) && flag_c1 != 0;
}

int g_ret_title_idle_frames = 0;
bool g_ret_title_deferred_logged = false;

void ExecuteReturnToTitle() {
    if (!g_ret_title_ready.load() || !g_app_ptr_slot) return;
    uint8_t* app = static_cast<uint8_t*>(*g_app_ptr_slot);
    if (!app) {
        LogWarn("MODMGR", "RET_TITLE_NOAPP", "g_App is null; cannot return to title.");
        return;
    }
    if (IsSceneLoadingNow()) {
        LogWarn("MODMGR", "RET_TITLE_BUSY", "Scene load active (app+0xC1!=0); aborted unsafe immediate ToTitle.");
        return;
    }
    void* mgr = app + 0x1E3B8;
    LogInfo("MODMGR", "RET_TITLE_EXEC", "Executing verified ToTitle sequence.");
    g_fn_ret_prep();
    g_fn_ret_queue(mgr, 0, 0, g_str_to_title);
    g_fn_ret_flush(mgr, 0.0f);
}

void TryRunPendingReturnToTitle() {
    if (!g_pending_return_to_title.load(std::memory_order_acquire)) return;
    if (IsSceneLoadingNow()) {
        g_ret_title_idle_frames = 0;
        if (!g_ret_title_deferred_logged) {
            g_ret_title_deferred_logged = true;
            LogInfo("MODMGR", "RET_TITLE_WAIT",
                    "Scene load in progress (app+0xC1!=0); deferring ToTitle until load finishes.");
        }
        return;
    }
    if (g_ret_title_deferred_logged) {
        ++g_ret_title_idle_frames;
        if (g_ret_title_idle_frames < 12) {
            return;
        }
    }
    g_pending_return_to_title.store(false, std::memory_order_release);
    g_ret_title_idle_frames = 0;
    g_ret_title_deferred_logged = false;
    ExecuteReturnToTitle();
}

std::string Utf8ToStrTrim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

template <typename Fn>
void ReadKeyValueFile(const std::string& path, Fn&& on_entry) {
    const std::wstring wp = Utf8ToWide(path);
    if (wp.empty()) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, wp.c_str(), L"rb") != 0 || !f) return;
    char line[1024]{};
    bool first_line = true;
    while (std::fgets(line, sizeof(line), f)) {
        std::string s = line;
        if (first_line) {
            first_line = false;
            if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF &&
                static_cast<unsigned char>(s[1]) == 0xBB && static_cast<unsigned char>(s[2]) == 0xBF) {
                s = s.substr(3);
            }
        }
        s = Utf8ToStrTrim(s);
        if (s.empty() || s[0] == '#' || s[0] == ';') continue;
        size_t eq = s.find('=');
        if (eq == std::string::npos) continue;
        std::string k = Utf8ToStrTrim(s.substr(0, eq));
        std::string v = Utf8ToStrTrim(s.substr(eq + 1));
        if (!k.empty()) on_entry(k, v);
    }
    std::fclose(f);
}

const char* UiLangPrefToString(UiLangPref pref) {
    switch (pref) {
        case UiLangPref::Zh: return "zh";
        case UiLangPref::En: return "en";
        case UiLangPref::Ja: return "ja";
        default: return "auto";
    }
}

UiLangPref ParseUiLangPref(const std::string& v) {
    if (_stricmp(v.c_str(), "zh") == 0 || _stricmp(v.c_str(), "cn") == 0) return UiLangPref::Zh;
    if (_stricmp(v.c_str(), "en") == 0) return UiLangPref::En;
    if (_stricmp(v.c_str(), "ja") == 0 || _stricmp(v.c_str(), "jp") == 0) return UiLangPref::Ja;
    return UiLangPref::Auto;
}

ResolvedLang DetectSystemFallbackLang() {
    const LANGID lid = GetUserDefaultUILanguage();
    const WORD primary = PRIMARYLANGID(lid);
    if (primary == LANG_CHINESE) return ResolvedLang::Zh;
    if (primary == LANG_JAPANESE) return ResolvedLang::Ja;
    return ResolvedLang::En;
}

ResolvedLang ResolveUiLang(const std::vector<ModEntry>& mods_snapshot) {
    const auto pref = static_cast<UiLangPref>(g_ui_lang_pref.load(std::memory_order_acquire));
    if (pref == UiLangPref::Zh) return ResolvedLang::Zh;
    if (pref == UiLangPref::En) return ResolvedLang::En;
    if (pref == UiLangPref::Ja) return ResolvedLang::Ja;

    // Auto mode: 1) active localization mod hint (provides_lang=zh/en/ja)
    for (const auto& m : mods_snapshot) {
        if (m.provides_lang.empty() || !IsModSessionEffective(m)) continue;
        if (_stricmp(m.provides_lang.c_str(), "zh") == 0) return ResolvedLang::Zh;
        if (_stricmp(m.provides_lang.c_str(), "ja") == 0 || _stricmp(m.provides_lang.c_str(), "jp") == 0) return ResolvedLang::Ja;
        if (_stricmp(m.provides_lang.c_str(), "en") == 0) return ResolvedLang::En;
    }
    // 2) detected game VFS language prefix (table_jp\ / table_eng\ etc.)
    const int vfs_lang = g_detected_vfs_lang.load(std::memory_order_acquire);
    if (vfs_lang >= 0 && vfs_lang <= 2) {
        return static_cast<ResolvedLang>(vfs_lang);
    }
    // 3) OS user UI language fallback
    return DetectSystemFallbackLang();
}

const wchar_t* GetModLocalizedName(const ModEntry& m, ResolvedLang lang) {
    if (lang == ResolvedLang::Zh && !m.display_name_zh.empty()) return m.display_name_zh.c_str();
    if (lang == ResolvedLang::En && !m.display_name_en.empty()) return m.display_name_en.c_str();
    if (lang == ResolvedLang::Ja) {
        if (!m.display_name_ja.empty()) return m.display_name_ja.c_str();
        if (!m.display_name_en.empty()) return m.display_name_en.c_str();
    }
    return m.display_name.c_str();
}

const wchar_t* GetModLocalizedDesc(const ModEntry& m, ResolvedLang lang) {
    if (lang == ResolvedLang::Zh && !m.desc_zh.empty()) return m.desc_zh.c_str();
    if (lang == ResolvedLang::En && !m.desc_en.empty()) return m.desc_en.c_str();
    if (lang == ResolvedLang::Ja) {
        if (!m.desc_ja.empty()) return m.desc_ja.c_str();
        if (!m.desc_en.empty()) return m.desc_en.c_str();
    }
    if (!m.has_custom_desc) {
        if (lang == ResolvedLang::En) return L"Custom override MOD";
        if (lang == ResolvedLang::Ja) return L"カスタム上書きMOD";
        return L"自定义覆写 Mod";
    }
    return m.desc.c_str();
}

std::unordered_map<std::string, bool> LoadModsConfig(const std::string& cfg_path) {
    std::unordered_map<std::string, bool> cfg;
    ReadKeyValueFile(cfg_path, [&](const std::string& k, const std::string& v) {
        if (_stricmp(k.c_str(), "ui_lang") == 0) {
            g_ui_lang_pref.store(static_cast<int>(ParseUiLangPref(v)), std::memory_order_release);
            return;
        }
        const auto value = ToLowerAscii(v);
        cfg[ToLowerAscii(k)] = (value == "1" || value == "true" || value == "on" || value == "yes");
    });
    return cfg;
}

void SaveModsConfigLocked() {
    const std::string dir = GetExeDir();
    const std::string cfg_path = dir + "YsX PN Mod\\mods.cfg";
    const std::string tmp_path = cfg_path + ".tmp";

    const auto lang_pref = static_cast<UiLangPref>(g_ui_lang_pref.load(std::memory_order_acquire));
    std::string content = "# Ys X Proud Nordics MOD Manager config (1=enabled, 0=disabled)\r\n";
    content += std::string("ui_lang=") + UiLangPrefToString(lang_pref) + "\r\n";
    for (const auto& m : g_mods) {
        content += m.id + "=" + ((m.locked || m.enabled) ? "1" : "0") + "\r\n";
    }

    const std::wstring w_tmp = Utf8ToWide(tmp_path);
    const std::wstring w_cfg = Utf8ToWide(cfg_path);
    HANDLE h = CreateFileW(w_tmp.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        LogWarn("MODMGR", "CFG_SAVE_FAIL", "Failed to open temp config " + tmp_path);
        return;
    }
    DWORD written = 0;
    const BOOL ok_w = WriteFile(h, content.data(), static_cast<DWORD>(content.size()), &written, nullptr);
    FlushFileBuffers(h);
    CloseHandle(h);

    if (!ok_w || written != content.size()) {
        DeleteFileW(w_tmp.c_str());
        LogWarn("MODMGR", "CFG_SAVE_FAIL", "Incomplete write to " + tmp_path);
        return;
    }
    if (!MoveFileExW(w_tmp.c_str(), w_cfg.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(w_tmp.c_str());
        LogWarn("MODMGR", "CFG_SAVE_FAIL", "Atomic rename failed for " + cfg_path);
    }
}

bool ParseMajorMinor(const std::string& ver, int& maj, int& min) {
    maj = 0; min = 0;
    if (ver.empty()) return false;
    int parsed = sscanf_s(ver.c_str(), "%d.%d", &maj, &min);
    return parsed >= 1;
}

void ReadModIni(const std::string& ini_path, ModEntry& e) {
    ReadKeyValueFile(ini_path, [&](const std::string& k, const std::string& v) {
        if (!_stricmp(k.c_str(),"save_uuid")) e.save_uuid=v;
        else if (!_stricmp(k.c_str(),"version")) e.package_version=v;
        else if (!_stricmp(k.c_str(),"author")) e.author=v;
        else if (_stricmp(k.c_str(), "name") == 0 && !v.empty()) {
            e.display_name = Utf8ToWide(v);
        } else if (_stricmp(k.c_str(), "name_zh") == 0 && !v.empty()) {
            e.display_name_zh = Utf8ToWide(v);
        } else if (_stricmp(k.c_str(), "name_en") == 0 && !v.empty()) {
            e.display_name_en = Utf8ToWide(v);
        } else if ((_stricmp(k.c_str(), "name_ja") == 0 || _stricmp(k.c_str(), "name_jp") == 0) && !v.empty()) {
            e.display_name_ja = Utf8ToWide(v);
        } else if ((_stricmp(k.c_str(), "desc") == 0 || _stricmp(k.c_str(), "description") == 0) && !v.empty()) {
            e.desc = Utf8ToWide(v);
            e.has_custom_desc = true;
        } else if ((_stricmp(k.c_str(), "desc_zh") == 0 || _stricmp(k.c_str(), "description_zh") == 0) && !v.empty()) {
            e.desc_zh = Utf8ToWide(v);
            e.has_custom_desc = true;
        } else if ((_stricmp(k.c_str(), "desc_en") == 0 || _stricmp(k.c_str(), "description_en") == 0) && !v.empty()) {
            e.desc_en = Utf8ToWide(v);
            e.has_custom_desc = true;
        } else if ((_stricmp(k.c_str(), "desc_ja") == 0 || _stricmp(k.c_str(), "description_ja") == 0 ||
                    _stricmp(k.c_str(), "desc_jp") == 0 || _stricmp(k.c_str(), "description_jp") == 0) && !v.empty()) {
            e.desc_ja = Utf8ToWide(v);
            e.has_custom_desc = true;
        } else if (_stricmp(k.c_str(), "provides_lang") == 0 && !v.empty()) {
            e.provides_lang = v;
        } else if (_stricmp(k.c_str(), "default_enabled") == 0 && !v.empty()) {
            e.enabled = (v == "1" || _stricmp(v.c_str(), "true") == 0 || _stricmp(v.c_str(), "on") == 0);
        } else if (_stricmp(k.c_str(), "priority") == 0 && !v.empty()) {
            e.priority = std::atoi(v.c_str());
        } else if (_stricmp(k.c_str(), "hot_toggle") == 0 && !v.empty()) {
            e.hot_toggle = (v == "1" || _stricmp(v.c_str(), "true") == 0 || _stricmp(v.c_str(), "on") == 0);
        } else if (_stricmp(k.c_str(), "index_override") == 0 && !v.empty()) {
            e.index_override = (v == "1" || _stricmp(v.c_str(), "true") == 0 || _stricmp(v.c_str(), "on") == 0);
        } else if (_stricmp(k.c_str(), "early_init") == 0 && !v.empty()) {
            e.early_init = (v == "1" || _stricmp(v.c_str(), "true") == 0 || _stricmp(v.c_str(), "on") == 0);
        } else if (_stricmp(k.c_str(), "requires_vfs") == 0 && !v.empty()) {
            e.requires_vfs = (v == "1" || _stricmp(v.c_str(), "true") == 0 || _stricmp(v.c_str(), "on") == 0);
        } else if (_stricmp(k.c_str(), "requires_overlay") == 0 && !v.empty()) {
            e.requires_overlay = (v == "1" || _stricmp(v.c_str(), "true") == 0 || _stricmp(v.c_str(), "on") == 0);
        } else if (_stricmp(k.c_str(), "locked") == 0 && !v.empty()) {
            e.locked = (v == "1" || _stricmp(v.c_str(), "true") == 0 || _stricmp(v.c_str(), "on") == 0);
        } else if ((_stricmp(k.c_str(), "type") == 0 || _stricmp(k.c_str(), "role") == 0) && !v.empty()) {
            e.is_service = (_stricmp(v.c_str(), "service") == 0);
        } else if (_stricmp(k.c_str(), "min_host_version") == 0 && !v.empty()) {
            e.min_host_version = v;
        } else if (_stricmp(k.c_str(), "requires") == 0 && !v.empty()) {
            e.requires_ids.clear();
            size_t pos = 0;
            while (pos < v.size()) {
                size_t comma = v.find(',', pos);
                std::string tok = Utf8ToStrTrim(v.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos));
                if (!tok.empty()) e.requires_ids.push_back(CoreFor(tok) ? CoreFor(tok)->id : tok);
                if (comma == std::string::npos) break;
                pos = comma + 1;
            }
        }
    });
}

void ValidateModsLocked() {
    // Pass 1: check min_host_version & required host capabilities (VFS / Overlay)
    for (auto& m : g_mods) {
        m.blocked = false;
        m.status_reason.clear();
        if (m.is_core) continue;
        const auto* core = CoreFor(m.id);
        m.compat_failed = ysx_compat::Failed(core ? core->id : m.id.c_str()) ||
            (core && !strcmp(core->id,"lang_core") && ysx_compat::Failed("language"));
        if (m.compat_failed) {
            m.blocked = true;
            m.status_reason = L"EXE preflight";
            continue;
        }
        if (!m.min_host_version.empty()) {
            int req_maj = 0, req_min = 0;
            if (ParseMajorMinor(m.min_host_version, req_maj, req_min)) {
                if (kHostVersionMajor < req_maj ||
                    (kHostVersionMajor == req_maj && kHostVersionMinor < req_min)) {
                    m.blocked = true;
                    m.status_reason = L"版本过低";
                    char msg[192]{};
                    std::snprintf(msg, sizeof(msg), "Mod '%s' requires host >= %d.%d (current %d.%d); blocked.",
                                  m.id.c_str(), req_maj, req_min, kHostVersionMajor, kHostVersionMinor);
                    LogWarn("MODMGR", "VER_MISMATCH", msg);
                }
            }
        }
        if (!m.blocked && m.requires_vfs && !g_host_caps.vfs_available) {
            m.blocked = true;
            m.status_reason = L"VFS不可用";
            LogWarn("MODMGR", "VFS_UNAVAILABLE",
                    "Mod '" + m.id + "' requires generic VFS capability, which is unavailable; blocked.");
        }
        if (!m.blocked && m.requires_overlay && g_host_caps.GetOverlayState() == OverlayCapState::Failed) {
            m.blocked = true;
            m.status_reason = L"Overlay不可用";
            LogWarn("MODMGR", "OVERLAY_UNAVAILABLE",
                    "Mod '" + m.id + "' requires DX11 Overlay capability, which failed to initialize; blocked.");
        }
    }

    std::unordered_map<std::string, size_t> id_to_idx;
    id_to_idx.reserve(g_mods.size());
    for (size_t i = 0; i < g_mods.size(); ++i) {
        id_to_idx[ToLowerAscii(g_mods[i].id)] = i;
    }

    auto propagate_missing = [&]() {
        bool changed = true;
        while (changed) {
            changed = false;
            for (auto& m : g_mods) {
                if (m.is_core || m.blocked || m.requires_ids.empty()) continue;
                const bool m_needs_check = m.hot_toggle ? m.enabled
                                                        : (g_session_locked_inited ? m.session_active : m.enabled);
                if (!m_needs_check) continue;
                for (const auto& dep_id : m.requires_ids) {
                    auto it = id_to_idx.find(ToLowerAscii(dep_id));
                    const ModEntry* dep = (it != id_to_idx.end()) ? &g_mods[it->second] : nullptr;
                    if (dep && m.early_init && !dep->early_init) {
                        m.blocked = true;
                        m.status_reason = L"启动时机冲突";
                        LogWarn("MODMGR", "EARLY_DEP_ORDER",
                                "Early-init mod '" + m.id + "' cannot depend on non-early mod '" + dep_id + "'; blocked.");
                        changed = true;
                        break;
                    }
                    bool dep_ok = false;
                    bool dep_needs_restart = false;
                    if (dep) {
                        if (dep->removed_pending_restart || (dep->has_plugin_dll && dep->plugin_unloaded)) {
                            dep_ok = false;
                            dep_needs_restart = true;
                        } else if (!dep->hot_toggle && g_session_locked_inited) {
                            // Restart-only dependency: bind to current-session state so unchecking it for next
                            // launch does not prematurely kill active dependents during the current session.
                            dep_ok = (!dep->blocked && !dep->plugin_failed && dep->session_active);
                            dep_needs_restart = (!dep->blocked && !dep->plugin_failed && !dep->session_active);
                        } else {
                            dep_ok = (dep->enabled && !dep->blocked && !dep->plugin_failed);
                        }
                    }
                    if (!dep_ok) {
                        m.blocked = true;
                        m.status_reason = (dep && dep->plugin_failed) ? L"前置失败" :
                                          dep_needs_restart ? L"前置需重启" : L"缺少依赖";
                        LogWarn("MODMGR", "DEP_MISSING",
                                "Mod '" + m.id + "' requires active mod '" + dep_id + "'; blocked.");
                        changed = true;
                        break;
                    }
                }
            }
        }
    };

    // Pass 2: fixed-point missing dependency propagation
    propagate_missing();

    // Pass 3: dependency cycle detection across all discovered non-core mods (aligned with topological sort)
    std::vector<int> color(g_mods.size(), 0); // 0=unvisited, 1=visiting, 2=done
    std::vector<size_t> stack_nodes;
    bool found_cycle = false;
    auto dfs = [&](auto&& self, size_t u) -> void {
        color[u] = 1;
        stack_nodes.push_back(u);
        for (const auto& dep_id : g_mods[u].requires_ids) {
            auto it = id_to_idx.find(ToLowerAscii(dep_id));
            if (it == id_to_idx.end()) continue;
            const size_t v = it->second;
            if (g_mods[v].is_core) continue;
            if (color[v] == 1) {
                found_cycle = true;
                for (auto rit = stack_nodes.rbegin(); rit != stack_nodes.rend(); ++rit) {
                    if (!g_mods[*rit].blocked) {
                        g_mods[*rit].blocked = true;
                        g_mods[*rit].status_reason = L"循环依赖";
                        LogWarn("MODMGR", "DEP_CYCLE", "Mod '" + g_mods[*rit].id + "' is in a dependency cycle; blocked.");
                    }
                    if (*rit == v) break;
                }
            } else if (color[v] == 0) {
                self(self, v);
            }
        }
        stack_nodes.pop_back();
        color[u] = 2;
    };
    for (size_t i = 0; i < g_mods.size(); ++i) {
        if (color[i] == 0 && !g_mods[i].is_core && !g_mods[i].requires_ids.empty()) {
            dfs(dfs, i);
        }
    }
    if (found_cycle) {
        propagate_missing();
    }
}

// Deterministic Kahn topological sort for plugin load order within a phase (early_init vs normal).
// Dependencies always load before dependents; ready nodes tie-break by (priority DESC, id ASC).
std::vector<std::string> BuildPluginLoadOrderLocked(bool early_phase) {
    std::vector<size_t> phase_indices;
    phase_indices.reserve(g_mods.size());
    std::unordered_map<std::string, size_t> key_to_local;
    for (size_t i = 0; i < g_mods.size(); ++i) {
        if (g_mods[i].early_init != early_phase) continue;
        key_to_local[ToLowerAscii(g_mods[i].id)] = phase_indices.size();
        phase_indices.push_back(i);
    }
    const size_t n = phase_indices.size();
    std::vector<int> indeg(n, 0);
    std::vector<std::vector<size_t>> adj(n);
    for (size_t u = 0; u < n; ++u) {
        const auto& m = g_mods[phase_indices[u]];
        for (const auto& dep_id : m.requires_ids) {
            auto it = key_to_local.find(ToLowerAscii(dep_id));
            if (it != key_to_local.end() && it->second != u) {
                adj[it->second].push_back(u);
                ++indeg[u];
            }
        }
    }

    std::vector<size_t> ready;
    ready.reserve(n);
    for (size_t u = 0; u < n; ++u) {
        if (indeg[u] == 0) ready.push_back(u);
    }

    auto ready_cmp = [&](size_t a, size_t b) {
        const auto& ma = g_mods[phase_indices[a]];
        const auto& mb = g_mods[phase_indices[b]];
        if (ma.priority != mb.priority) return ma.priority > mb.priority;
        return _stricmp(ma.id.c_str(), mb.id.c_str()) < 0;
    };

    std::vector<std::string> ordered;
    ordered.reserve(n);
    while (!ready.empty()) {
        std::sort(ready.begin(), ready.end(), ready_cmp);
        const size_t u = ready.front();
        ready.erase(ready.begin());
        ordered.push_back(g_mods[phase_indices[u]].id);
        for (size_t v : adj[u]) {
            if (--indeg[v] == 0) {
                ready.push_back(v);
            }
        }
    }
    return ordered;
}

std::string CanonicalizeVfsConflictKey(const std::string& lower_key) {
    static const char* const kLangPrefixes[] = {
        "table_eng\\", "table_jp\\", "table_fre\\", "table_ger\\", "table_spa\\",
        "script_eng\\", "script_jp\\", "script_fre\\", "script_ger\\", "script_spa\\",
        "ui_eng\\", "ui_jp\\", "ui_fre\\", "ui_ger\\", "ui_spa\\"
    };
    static const char* const kBasePrefixes[] = {
        "table\\", "table\\", "table\\", "table\\", "table\\",
        "script\\", "script\\", "script\\", "script\\", "script\\",
        "ui\\", "ui\\", "ui\\", "ui\\", "ui\\"
    };
    for (size_t i = 0; i < sizeof(kLangPrefixes) / sizeof(kLangPrefixes[0]); ++i) {
        const char* lp = kLangPrefixes[i];
        const size_t lplen = std::strlen(lp);
        if (lower_key.size() > lplen && std::memcmp(lower_key.data(), lp, lplen) == 0) {
            return std::string(kBasePrefixes[i]) + lower_key.substr(lplen);
        }
    }
    return lower_key;
}

void IndexOverrideDirRecursive(const std::wstring& abs_dir, const std::string& rel_prefix,
                               const std::string& mod_rel_base, size_t mod_idx,
                               VfsIndexMap& out_idx,
                               std::unordered_map<std::string, size_t>& key_owner_idx,
                               std::unordered_map<std::string, size_t>& canon_owner_idx,
                               int& total_conflicts) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((abs_dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (std::wcscmp(fd.cFileName, L".") == 0 || std::wcscmp(fd.cFileName, L"..") == 0) continue;
        const std::string name_u8 = WideToUtf8(fd.cFileName);
        const std::string sub_rel = rel_prefix.empty() ? name_u8 : (rel_prefix + "\\" + name_u8);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            IndexOverrideDirRecursive(abs_dir + L"\\" + fd.cFileName, sub_rel, mod_rel_base, mod_idx,
                                      out_idx, key_owner_idx, canon_owner_idx, total_conflicts);
        } else {
            const std::string key = ToLowerAscii(sub_rel);
            const std::string canon = CanonicalizeVfsConflictKey(key);
            const std::string target_rel = mod_rel_base + sub_rel;
            auto it = key_owner_idx.find(key);
            if (it == key_owner_idx.end()) {
                key_owner_idx.emplace(key, mod_idx);
                out_idx.emplace(key, VfsIndexEntry{target_rel, g_mods[mod_idx].priority, g_mods[mod_idx].id});
                auto cit = canon_owner_idx.find(canon);
                if (cit == canon_owner_idx.end()) {
                    canon_owner_idx.emplace(canon, mod_idx);
                } else if (cit->second != mod_idx) {
                    const size_t win_idx = cit->second;
                    ++g_mods[win_idx].conflict_count;
                    ++g_mods[mod_idx].conflict_count;
                    ++total_conflicts;
                    char cmsg[384]{};
                    std::snprintf(cmsg, sizeof(cmsg),
                                  "Language-fallback VFS conflict on '%s' (canonical '%s'): '%s' (prio=%d) overlaps '%s' (prio=%d)",
                                  sub_rel.c_str(), canon.c_str(),
                                  g_mods[win_idx].id.c_str(), g_mods[win_idx].priority,
                                  g_mods[mod_idx].id.c_str(), g_mods[mod_idx].priority);
                    LogWarn("VFS", "CONFLICT_LANG", cmsg);
                }
            } else {
                const size_t win_idx = it->second;
                if (win_idx != mod_idx) {
                    ++g_mods[win_idx].conflict_count;
                    ++g_mods[mod_idx].conflict_count;
                    ++total_conflicts;
                    char cmsg[384]{};
                    std::snprintf(cmsg, sizeof(cmsg),
                                  "Override conflict on '%s': winner='%s' (prio=%d) overrides '%s' (prio=%d)",
                                  sub_rel.c_str(),
                                  g_mods[win_idx].id.c_str(), g_mods[win_idx].priority,
                                  g_mods[mod_idx].id.c_str(), g_mods[mod_idx].priority);
                    LogWarn("VFS", "CONFLICT", cmsg);
                }
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void AuditCustomOverrideDirRecursive(const std::wstring& abs_dir, const std::string& rel_prefix,
                                     size_t mod_idx,
                                     const std::unordered_map<std::string, size_t>& key_owner_idx,
                                     const std::unordered_map<std::string, size_t>& canon_owner_idx,
                                     int& total_conflicts) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((abs_dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (std::wcscmp(fd.cFileName, L".") == 0 || std::wcscmp(fd.cFileName, L"..") == 0) continue;
        const std::string name_u8 = WideToUtf8(fd.cFileName);
        const std::string sub_rel = rel_prefix.empty() ? name_u8 : (rel_prefix + "\\" + name_u8);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            AuditCustomOverrideDirRecursive(abs_dir + L"\\" + fd.cFileName, sub_rel, mod_idx,
                                            key_owner_idx, canon_owner_idx, total_conflicts);
        } else {
            const std::string key = ToLowerAscii(sub_rel);
            const std::string canon = CanonicalizeVfsConflictKey(key);
            auto it = key_owner_idx.find(key);
            size_t idx_owner = static_cast<size_t>(-1);
            if (it != key_owner_idx.end() && it->second != mod_idx) {
                idx_owner = it->second;
            } else {
                auto cit = canon_owner_idx.find(canon);
                if (cit != canon_owner_idx.end() && cit->second != mod_idx) {
                    idx_owner = cit->second;
                }
            }
            if (idx_owner != static_cast<size_t>(-1)) {
                ++g_mods[idx_owner].conflict_count;
                ++g_mods[mod_idx].conflict_count;
                ++total_conflicts;
                char cmsg[384]{};
                std::snprintf(cmsg, sizeof(cmsg),
                              "Cross-mode VFS conflict on '%s': custom-resolver mod '%s' (prio=%d) overlaps indexed mod '%s' (prio=%d)",
                              sub_rel.c_str(),
                              g_mods[mod_idx].id.c_str(), g_mods[mod_idx].priority,
                              g_mods[idx_owner].id.c_str(), g_mods[idx_owner].priority);
                LogWarn("VFS", "CONFLICT_AUDIT", cmsg);
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void BuildVfsIndexLocked(const std::string& exe_dir) {
    auto next_idx = std::make_shared<VfsIndexMap>();
    for (auto& m : g_mods) m.conflict_count = 0;

    // Order effectively active mods with index_override=1 by priority DESC, then id ASC.
    std::vector<size_t> order;
    order.reserve(g_mods.size());
    for (size_t i = 0; i < g_mods.size(); ++i) {
        if (!g_mods[i].index_override || !IsModSessionEffective(g_mods[i])) continue;
        order.push_back(i);
    }
    std::sort(order.begin(), order.end(), [](size_t a, size_t b) {
        if (g_mods[a].priority != g_mods[b].priority) {
            return g_mods[a].priority > g_mods[b].priority;
        }
        return _stricmp(g_mods[a].id.c_str(), g_mods[b].id.c_str()) < 0;
    });

    std::unordered_map<std::string, size_t> key_owner_idx;
    std::unordered_map<std::string, size_t> canon_owner_idx;
    int total_conflicts = 0;
    for (size_t idx : order) {
        const std::string mod_rel_base = ModRelDir(g_mods[idx].id) + "override\\";
        const std::wstring w_ovr = Utf8ToWide(exe_dir + mod_rel_base);
        DWORD attr = GetFileAttributesW(w_ovr.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            IndexOverrideDirRecursive(w_ovr, "", mod_rel_base, idx, *next_idx, key_owner_idx, canon_owner_idx, total_conflicts);
        }
    }

    // Read-only cross-MOD conflict audit for active custom-resolver mods (index_override=0)
    // that also carry an override/ directory; logs conflicts without inserting them into generic VFS index.
    if (!key_owner_idx.empty()) {
        for (size_t i = 0; i < g_mods.size(); ++i) {
            if (g_mods[i].index_override || !IsModSessionEffective(g_mods[i])) continue;
            const std::string mod_rel_base = ModRelDir(g_mods[i].id) + "override\\";
            const std::wstring w_ovr = Utf8ToWide(exe_dir + mod_rel_base);
            DWORD attr = GetFileAttributesW(w_ovr.c_str());
            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                AuditCustomOverrideDirRecursive(w_ovr, "", i, key_owner_idx, canon_owner_idx, total_conflicts);
            }
        }
    }

    const size_t indexed_cnt = next_idx->size();
    {
        std::lock_guard<std::mutex> slock(g_vfs_snap_mtx);
        g_vfs_index_snap = std::move(next_idx);
    }
    g_vfs_index_count.store(static_cast<int>(indexed_cnt), std::memory_order_release);

    char imsg[192]{};
    std::snprintf(imsg, sizeof(imsg), "Indexed %zu override file(s) across %zu enabled mod(s), %d conflict(s).",
                  indexed_cnt, order.size(), total_conflicts);
    LogInfo("VFS", "INDEX_OK", imsg);
}

// Called under g_mods_mtx. Overlapping writers leave publication to the
// last cleanup/reconcile pass, including for the ordinary VFS index.
bool PublishEffectiveStateLocked(bool force_bump = false) {
    if (g_cleanup_depth || g_dep_gen.load() != g_dep_reconciled_gen.load()) {
        g_pending_effective_bump |= force_bump;
        return false;
    }
    SyncVfsResolverStatesLocked();
    BuildVfsIndexLocked(GetExeDir());
    return CommitEffectiveModsRevLocked(force_bump);
}

void ScanModsLocked(bool sync_live_toggles = false,
                    std::vector<std::string>* out_removed_ids = nullptr) {
    struct PrevModSnapshot {
        std::string id;
        bool hot_toggle = true;
        bool session_active = false;
        bool is_core = false;
    };
    std::vector<PrevModSnapshot> prev_mods;
    prev_mods.reserve(g_mods.size());
    for (const auto& pm : g_mods) {
        prev_mods.push_back(PrevModSnapshot{pm.id, pm.hot_toggle, pm.session_active, pm.is_core});
    }

    g_mods.clear();
    const std::string dir = GetExeDir();
    const std::string mods_root = dir + "YsX PN Mod\\mods";
    const std::wstring w_mods_root = Utf8ToWide(mods_root);
    CreateDirectoryW(w_mods_root.c_str(), nullptr);

    auto cfg = LoadModsConfig(dir + "YsX PN Mod\\mods.cfg");

    auto discover = [&](const std::string& id, bool builtin) {
            ModEntry e;
            e.id = id;
            e.display_name = Utf8ToWide(e.id);
            e.desc = L"自定义覆写 Mod";
            const auto ini = dir + ModRelDir(e.id) + "mod.ini";
            if (builtin && !FileExistsUtf8(ini)) {
                LogWarn("MODMGR", "CORE_MISSING_INI", e.id);
                return;
            }
            ReadModIni(ini, e);
            if (builtin) {
                e.is_service = true;
                e.hot_toggle = false;
                if (!FileExistsUtf8(dir + ModRelDir(e.id) + "plugin.dll")) {
                    LogWarn("MODMGR", "CORE_MISSING", e.id);
                    return;
                }
            }
            const bool is_core = IsCoreModId(e.id);
            const bool is_locked_service = e.is_service;
            if (!is_core && !is_locked_service && e.locked) {
                LogWarn("MODMGR", "LOCKED_IGNORED",
                        "Non-core mod '" + e.id + "' declared locked=1; ignoring core lock privilege.");
            }
            e.is_core = is_core;
            e.locked = (is_core || is_locked_service);
            if (is_core) {
                e.hot_toggle = false;
                e.early_init = true;
                e.index_override = false;
            }
            auto it = cfg.find(ToLowerAscii(e.id));
            if (it != cfg.end()) e.enabled = it->second;
            if (e.is_core || e.locked) {
                e.enabled = true; // Core MOD Manager & core service MODs (core_ui, core_world) cannot be disabled
            }
            e.has_plugin_dll = FileExistsUtf8(dir + ModRelDir(e.id) + "plugin.dll");
            g_mods.push_back(std::move(e));
    };
    for (const auto& c : kCores) discover(c.id, true);
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((w_mods_root + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
            if (std::wcscmp(fd.cFileName, L".") == 0 || std::wcscmp(fd.cFileName, L"..") == 0) continue;
            auto id = WideToUtf8(fd.cFileName);
            if (CoreFor(id)) {
                LogWarn("MODMGR", "LEGACY_CORE_IGNORED", id);
                continue;
            }
            discover(id, false);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }

    // Detect MOD folders that were removed or renamed since the previous scan
    if (!prev_mods.empty()) {
        std::unordered_map<std::string, bool> cur_keys;
        cur_keys.reserve(g_mods.size());
        for (const auto& m : g_mods) cur_keys[ToLowerAscii(m.id)] = true;

        for (const auto& pm : prev_mods) {
            if (pm.is_core || IsCoreModId(pm.id)) continue;
            const std::string key = ToLowerAscii(pm.id);
            if (cur_keys.find(key) != cur_keys.end()) continue;

            if (out_removed_ids) {
                out_removed_ids->push_back(pm.id);
            }

            auto pit = g_plugins.find(key);
            const bool had_loaded_plugin = (pit != g_plugins.end() && pit->second != nullptr);
            if (had_loaded_plugin || pm.session_active) {
                g_mod_runtime[key].removed_pending_restart = true;
                g_removed_restart_mod_active = true;
            }

            if (pm.hot_toggle) {
                if (had_loaded_plugin && pit->second->initialized && pit->second->desired_enabled) {
                    pit->second->desired_enabled = false;
                    ++pit->second->desired_gen;
                }
                LogWarn("MODMGR", "MOD_REMOVED_HOT",
                        "Hot-toggle mod folder removed/renamed during session: '" + pm.id + "' (callbacks revoked & disabled; restart required if restored).");
            } else if (pm.session_active || had_loaded_plugin) {
                g_session_restart_only_enabled[key] = false;
                LogWarn("MODMGR", "MOD_REMOVED_PENDING_RESTART",
                        "Restart-only active mod folder removed/renamed during session: '" + pm.id + "' (restart required for full cleanup).");
            }
        }
    }

    std::sort(g_mods.begin(), g_mods.end(), [](const ModEntry& a, const ModEntry& b) {
        if (a.priority != b.priority) return a.priority > b.priority;
        return _stricmp(a.id.c_str(), b.id.c_str()) < 0;
    });

    // 1. Restore persisted plugin runtime states BEFORE ValidateModsLocked & BuildVfsIndexLocked
    //    so F8 rescans never reset plugin_failed / session_active or leak failed plugins into VFS.
    for (auto& m : g_mods) {
        const std::string key = ToLowerAscii(m.id);
        if (m.is_core) {
            auto& rt = g_mod_runtime[key];
            rt.initialized = true;
            rt.load_failed = false;
            rt.init_failed = false;
            rt.missing_export = false;
            rt.removed_pending_restart = false;
            m.plugin_failed = false;
            m.plugin_degraded = false;
            m.plugin_unloaded = false;
            m.removed_pending_restart = false;
            m.session_active = true;
            continue;
        }
        auto rtit = g_mod_runtime.find(key);
        if (rtit != g_mod_runtime.end()) {
            const auto& rt = rtit->second;
            m.plugin_failed = (rt.load_failed || rt.init_failed || rt.missing_export);
            m.plugin_degraded = (!m.plugin_failed && rt.degraded);
            m.removed_pending_restart = rt.removed_pending_restart;
            m.plugin_unloaded = (g_startup_plugins_loaded && m.has_plugin_dll &&
                                 g_plugins.find(key) == g_plugins.end() && !m.plugin_failed);
            if ((m.plugin_failed || m.plugin_degraded) && !rt.fail_reason.empty()) {
                m.status_reason = rt.fail_reason;
            }
        } else {
            auto pit = g_plugins.find(key);
            if (pit != g_plugins.end() && pit->second) {
                m.plugin_failed = !pit->second->initialized;
                m.plugin_unloaded = false;
            } else if (m.has_plugin_dll && g_startup_plugins_loaded) {
                m.plugin_unloaded = true;
            }
        }
        if (!m.hot_toggle && g_session_locked_inited) {
            auto sit = g_session_restart_only_enabled.find(key);
            m.session_active = (sit != g_session_restart_only_enabled.end() && sit->second &&
                                !m.plugin_failed && !m.removed_pending_restart);
        }
    }

    // 2. Validate host version, runtime-aware dependencies, and cycles
    ValidateModsLocked();

    // Re-attach plugin failure/degraded reason for UI display if not overridden by a dependency/version block
    for (auto& m : g_mods) {
        if (!m.blocked && (m.plugin_failed || m.plugin_degraded) && m.status_reason.empty()) {
            auto rtit = g_mod_runtime.find(ToLowerAscii(m.id));
            if (rtit != g_mod_runtime.end() && !rtit->second.fail_reason.empty()) {
                m.status_reason = rtit->second.fail_reason;
            }
        }
    }

    // 3. Lock initial startup session state for restart-only mods, then compute final session_active
    if (!g_session_locked_inited) {
        g_session_locked_inited = true;
        g_session_restart_only_enabled.clear();
        for (const auto& m : g_mods) {
            if (!m.hot_toggle) {
                g_session_restart_only_enabled[ToLowerAscii(m.id)] =
                    (m.is_core || (m.enabled && !m.blocked && !m.plugin_failed && !m.removed_pending_restart));
            }
        }
    }
    for (auto& m : g_mods) {
        if (m.is_core) {
            m.session_active = true;
        } else if (!m.hot_toggle) {
            auto sit = g_session_restart_only_enabled.find(ToLowerAscii(m.id));
            m.session_active = (sit != g_session_restart_only_enabled.end() && sit->second &&
                                !m.blocked && !m.plugin_failed && !m.removed_pending_restart);
        } else {
            m.session_active = IsModSessionEffective(m);
        }
    }

    // 4. Rebuild VFS resolver states & override index using fully restored runtime states
    PublishEffectiveStateLocked();

    if (sync_live_toggles) {
        SyncPluginDesiredToggleStatesLocked();
    }
    UpdateRestartNoteLocked();
    g_overlay_dirty.store(true);
}

void ReconcileRuntimeStateIfNeeded() {
    {
        std::lock_guard<std::mutex> lk(g_reconcile_sched_mtx);
        if (g_reconcile_state != ReconcileState::Scheduled) {
            return;
        }
        g_reconcile_state = ReconcileState::Running;
    }

    for (;;) {
        std::vector<std::string> revoke_ids;
        uint64_t recon_gen = 0;
        {
            std::lock_guard<std::mutex> lk(g_mods_mtx);
            recon_gen = g_dep_gen.load(std::memory_order_acquire);
            ValidateModsLocked();
            for (auto& m : g_mods) {
                if (!m.hot_toggle) {
                    if (m.blocked || m.plugin_failed) {
                        m.session_active = false;
                        g_session_restart_only_enabled[ToLowerAscii(m.id)] = false;
                    }
                } else {
                    m.session_active = IsModSessionEffective(m);
                }
                if (!m.blocked && (m.plugin_failed || m.plugin_degraded) && m.status_reason.empty()) {
                    auto rtit = g_mod_runtime.find(ToLowerAscii(m.id));
                    if (rtit != g_mod_runtime.end() && !rtit->second.fail_reason.empty()) {
                        m.status_reason = rtit->second.fail_reason;
                    }
                }
                if (m.blocked || m.plugin_failed) {
                    revoke_ids.push_back(m.id);
                }
            }
            // Defer revision commit until CleanupModHostResources finishes revoking resources
            // so core_world cannot observe the new revision before unregister_by_mod completes.
            ++g_cleanup_depth;
            SyncPluginDesiredToggleStatesLocked();
            UpdateRestartNoteLocked();
        }
        for (const auto& id : revoke_ids) {
            CleanupModHostResources(id.c_str());
        }
        bool committed_rev = false;
        {
            std::lock_guard<std::mutex> lk(g_mods_mtx);
            --g_cleanup_depth;
            g_dep_reconciled_gen.store(recon_gen, std::memory_order_release);
            committed_rev = PublishEffectiveStateLocked(!revoke_ids.empty());
        }
        if (committed_rev) {
            NotifyEffectiveModsChanged();
        }
        // Serialized toggle dispatch runs WITHOUT holding g_mods_mtx or g_reconcile_sched_mtx.
        DrainPluginToggleDispatcher();
        g_overlay_dirty.store(true);
        LogInfo("MODMGR", "RECONCILE_OK", "Reconciled MOD dependencies, VFS index, and live plugin states.");

        std::lock_guard<std::mutex> lk(g_reconcile_sched_mtx);
        if (g_reconcile_state == ReconcileState::RunningPending) {
            g_reconcile_state = ReconcileState::Running;
            continue;
        }
        g_reconcile_state = ReconcileState::Idle;
        break;
    }
}

// ---------- DX11 + GDI Overlay ----------

using Present_Fn = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT);
Present_Fn g_orig_Present = nullptr;
void** g_present_slot = nullptr;

HWND g_hwnd = nullptr;
WNDPROC g_orig_WndProc = nullptr;
ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
ID3D11Texture2D* g_tex = nullptr;
ID3D11ShaderResourceView* g_srv = nullptr;
ysx_overlay::QuadPipeline g_quad{};

int g_tex_w = 0;
int g_tex_h = 0;
HDC g_mem_dc = nullptr;
HBITMAP g_mem_bmp = nullptr;
HGDIOBJ g_old_bmp = nullptr;
void* g_bmp_bits = nullptr;
HFONT g_font_title = nullptr;
HFONT g_font_body = nullptr;
HFONT g_font_small = nullptr;

bool EnsureD3DResources(IDXGISwapChain* sc) {
    ID3D11Device* cur_dev = nullptr;
    if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&cur_dev))) || !cur_dev) {
        return false;
    }
    if (g_dev != cur_dev) {
        if (g_srv) { g_srv->Release(); g_srv = nullptr; }
        if (g_tex) { g_tex->Release(); g_tex = nullptr; }
        g_quad.Release();
        if (g_ctx) { g_ctx->Release(); g_ctx = nullptr; }
        if (g_dev) { g_dev->Release(); g_dev = nullptr; }
        g_tex_w = 0;
        g_tex_h = 0;
        g_dev = cur_dev;
        g_dev->GetImmediateContext(&g_ctx);
        DXGI_SWAP_CHAIN_DESC sd{};
        sc->GetDesc(&sd);
        g_hwnd = sd.OutputWindow;
    } else {
        cur_dev->Release();
    }

    if (!g_quad.vs) {
        if (!g_quad.Init(g_dev, D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_BLEND_SRC_ALPHA)) {
            return false;
        }

        g_font_title = CreateFontW(-19, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
        g_font_body = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
        g_font_small = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    }
    return true;
}

bool EnsureCanvas(int w, int h) {
    if (!g_dev || w <= 0 || h <= 0 || w > 16384 || h > 16384) return false;
    if (w == g_tex_w && h == g_tex_h && g_tex && g_srv && g_mem_dc && g_bmp_bits) return true;
    g_bmp_bits = nullptr;
    if (g_srv) { g_srv->Release(); g_srv = nullptr; }
    if (g_tex) { g_tex->Release(); g_tex = nullptr; }
    if (g_mem_dc && g_old_bmp) { SelectObject(g_mem_dc, g_old_bmp); g_old_bmp = nullptr; }
    if (g_mem_bmp) { DeleteObject(g_mem_bmp); g_mem_bmp = nullptr; }
    if (g_mem_dc) { DeleteDC(g_mem_dc); g_mem_dc = nullptr; }

    g_tex_w = w;
    g_tex_h = h;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    g_mem_dc = CreateCompatibleDC(nullptr);
    if (!g_mem_dc) return false;
    g_mem_bmp = CreateDIBSection(g_mem_dc, &bi, DIB_RGB_COLORS, &g_bmp_bits, nullptr, 0);
    if (!g_mem_bmp || !g_bmp_bits) return false;
    g_old_bmp = SelectObject(g_mem_dc, g_mem_bmp);
    if (!g_old_bmp) return false;

    if (!ysx_overlay::CreateDynamicBgraTexture(g_dev, w, h, &g_tex, &g_srv)) return false;
    g_overlay_dirty.store(true);
    return true;
}

void FillRectAlpha(int x, int y, int w, int h, uint32_t bgra) {
    if (!g_bmp_bits) return;
    auto* px = static_cast<uint32_t*>(g_bmp_bits);
    int x0 = (std::max)(0, x), y0 = (std::max)(0, y);
    int x1 = (std::min)(g_tex_w, x + w), y1 = (std::min)(g_tex_h, y + h);
    for (int py = y0; py < y1; ++py) {
        uint32_t* row = px + py * g_tex_w;
        for (int pxx = x0; pxx < x1; ++pxx) row[pxx] = bgra;
    }
}

void DrawBorderAlpha(int x, int y, int w, int h, uint32_t bgra, int t = 1) {
    FillRectAlpha(x, y, w, t, bgra);
    FillRectAlpha(x, y + h - t, w, t, bgra);
    FillRectAlpha(x, y, t, h, bgra);
    FillRectAlpha(x + w - t, y, t, h, bgra);
}

void ForceRegionOpaqueText(int x, int y, int w, int h, uint32_t min_alpha = 0xE8) {
    if (!g_bmp_bits) return;
    auto* px = static_cast<uint32_t*>(g_bmp_bits);
    int x0 = (std::max)(0, x), y0 = (std::max)(0, y);
    int x1 = (std::min)(g_tex_w, x + w), y1 = (std::min)(g_tex_h, y + h);
    for (int py = y0; py < y1; ++py) {
        uint32_t* row = px + py * g_tex_w;
        for (int pxx = x0; pxx < x1; ++pxx) {
            uint32_t c = row[pxx];
            uint32_t a = (c >> 24) & 0xFF;
            if (a < min_alpha) row[pxx] = (c & 0x00FFFFFF) | (min_alpha << 24);
        }
    }
}

void FixGdiTextAlpha(int x, int y, int w, int h) {
    // GDI DrawText writes RGB and leaves alpha=0; convert any changed pixel back to full alpha!
    if (!g_bmp_bits) return;
    auto* px = static_cast<uint32_t*>(g_bmp_bits);
    int x0 = (std::max)(0, x), y0 = (std::max)(0, y);
    int x1 = (std::min)(g_tex_w, x + w), y1 = (std::min)(g_tex_h, y + h);
    for (int py = y0; py < y1; ++py) {
        uint32_t* row = px + py * g_tex_w;
        for (int pxx = x0; pxx < x1; ++pxx) {
            uint32_t c = row[pxx];
            if ((c >> 24) == 0 && (c & 0x00FFFFFF) != 0) {
                row[pxx] = c | 0xFF000000;
            }
        }
    }
}

void DrawTextBox(const wchar_t* text, RECT rc, HFONT font, COLORREF color, UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE) {
    SetBkMode(g_mem_dc, TRANSPARENT);
    SetTextColor(g_mem_dc, color);
    SelectObject(g_mem_dc, font);
    DrawTextW(g_mem_dc, text, -1, &rc, flags);
    FixGdiTextAlpha(rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top);
}

struct UiStrings {
    const wchar_t* title;
    const wchar_t* cnt_ok_fmt;
    const wchar_t* cnt_err_fmt;
    const wchar_t* btn_close;
    const wchar_t* empty_mods;
    const wchar_t* badge_off;
    const wchar_t* badge_core;
    const wchar_t* badge_init_fail;
    const wchar_t* badge_removed;
    const wchar_t* badge_degraded;
    const wchar_t* badge_restart_on;
    const wchar_t* badge_restart_off;
    const wchar_t* badge_unloaded_restart;
    const wchar_t* badge_on_conflict;
    const wchar_t* badge_service;
    const wchar_t* badge_on;
    const wchar_t* badge_unloaded;
    const wchar_t* confirm_title;
    const wchar_t* btn_confirm_yes;
    const wchar_t* btn_confirm_no;
    const wchar_t* note_boot_fail;
    const wchar_t* note_restart;
    const wchar_t* note_help;
    const wchar_t* btn_open_dir;
    const wchar_t* btn_to_title;
    const wchar_t* btn_to_title_wait;
    const wchar_t* tab_labels[5];
    const wchar_t* diag_scroll_fmt;
};

const UiStrings& GetUiStrings(ResolvedLang lang) {
    static const UiStrings kZh{
        L"MOD 管理器", L"%d/%d 生效", L"%d/%d 生效 · %d 异常", L"关闭 [F8]",
        L"暂未发现可选 Mod（放入 YsX PN Mod\\mods\\<名称>\\）",
        L"关闭", L"核心·常驻", L"初始化失败", L"已移除·需重启", L"降级运行",
        L"重启后开启", L"重启后关闭", L"未加载·需重启", L"开启·冲突", L"基础服务", L"开启", L"未加载",
        L"确定强制返回标题？（未保存进度将丢失）", L"确认返回标题", L"取消",
        L"警告：主线程引导异常，部分插件可能未加载（见日志）",
        L"已保存设置！部分资源 Mod 需重启游戏生效。",
        L"按住标题栏拖动 · 点击条目切换 · 滚轮翻页 · 按 F8 收起",
        L"打开 mods 目录", L"回标题界面", L"回标题（未就绪）",
        {L"MOD", L"编号", L"归属", L"依赖", L"读取·存档"},
        L"第 %d-%d / %d 条（滚轮翻页）"
    };
    static const UiStrings kEn{
        L"MOD Manager", L"%d/%d Active", L"%d/%d Active · %d Issue", L"Close [F8]",
        L"No optional MODs found (put in YsX PN Mod\\mods\\<name>\\)",
        L"Off", L"Core", L"Init Failed", L"Removed·Restart", L"Degraded",
        L"Restart: On", L"Restart: Off", L"Unloaded·Restart", L"On·Conflict", L"Service", L"On", L"Unloaded",
        L"Force return to title screen? (Unsaved progress will be lost)", L"Confirm Title", L"Cancel",
        L"Warning: Main-thread bootstrap anomaly; check logs.",
        L"Saved! Some asset MODs require a game restart.",
        L"Drag header to move · Click to toggle · Wheel scroll · F8 to close",
        L"Open mods folder", L"Return to Title", L"Title (Not Ready)",
        {L"MODs", L"IDs", L"Owners", L"Deps", L"IO·Save"},
        L"Lines %d-%d / %d (Mouse wheel)"
    };
    static const UiStrings kJa{
        L"MODマネージャー", L"%d/%d 有効", L"%d/%d 有効 · %d 異常", L"閉じる [F8]",
        L"MODが見つかりません (YsX PN Mod\\mods\\<名前>\\)",
        L"無効", L"コア·常駐", L"初期化失敗", L"削除済·要再起動", L"縮退動作",
        L"再起動後ON", L"再起動後OFF", L"未読込·要再起動", L"有効·競合", L"サービス", L"有効", L"未読込",
        L"タイトル画面へ強制復帰しますか？（未保存データは失われます）", L"タイトルへ戻る", L"キャンセル",
        L"警告：起動ブート異常。一部プラグイン未読込（ログ参照）",
        L"設定を保存しました！一部MODは再起動後に反映されます。",
        L"上部ドラッグで移動 · クリック切替 · ホイールスクロール · F8で閉じる",
        L"modsフォルダを開く", L"タイトル画面へ", L"タイトル(準備中)",
        {L"MOD", L"番号", L"帰属", L"依存", L"読込·セーブ"},
        L"%d-%d / %d 行（ホイールでスクロール）"
    };
    if (lang == ResolvedLang::En) return kEn;
    if (lang == ResolvedLang::Ja) return kJa;
    return kZh;
}

struct DiagLine {
    std::wstring text;
    COLORREF color = RGB(200, 218, 240);
};

std::vector<DiagLine> BuildDiagLines(int tab, const std::vector<ModEntry>& all_mods, ResolvedLang ui_lang) {
    std::vector<DiagLine> out;
    const bool zh = (ui_lang == ResolvedLang::Zh);
    const bool ja = (ui_lang == ResolvedLang::Ja);
    auto tr = [&](const wchar_t* z, const wchar_t* e, const wchar_t* j) -> const wchar_t* {
        return zh ? z : (ja ? j : e);
    };
    const COLORREF col_hdr  = RGB(255, 220, 125);
    const COLORREF col_ok   = RGB(144, 223, 185);
    const COLORREF col_warn = RGB(255, 206, 92);
    const COLORREF col_err  = RGB(255, 125, 115);
    const COLORREF col_dim  = RGB(165, 185, 210);
    const COLORREF col_info = RGB(205, 225, 248);

    auto reg = static_cast<const YsXRegistrationV1*>(Host_GetService("ysx.registration", 1, nullptr));
    const bool has_reg_diag = reg && reg->size >= offsetof(YsXRegistrationV1, visit_entries) + sizeof(reg->visit_entries) &&
                              reg->generation && reg->visit_entries;

    if (tab == 1) {
        if (!has_reg_diag) {
            out.push_back({tr(L"[未验证] ysx.registration 服务尚未就绪或无诊断接口",
                              L"[Unverified] ysx.registration service unavailable",
                              L"[未検証] ysx.registration サービス未準備"), col_warn});
            return out;
        }
        struct Entry { std::string cat, key, val, owner; };
        std::vector<Entry> items;
        reg->visit_entries([](const char* c, const char* k, const char* v, const char* o, void* p) {
            static_cast<std::vector<Entry>*>(p)->push_back({c ? c : "", k ? k : "", v ? v : "", o ? o : ""});
        }, &items);
        uint64_t gen = reg->generation();
        int n_content = 0, n_event = 0, n_area = 0, n_q = 0;
        for (const auto& e : items) {
            if (e.cat == "content") ++n_content;
            else if (e.cat == "event") ++n_event;
            else if (e.cat == "area") ++n_area;
            else if (e.cat == "quarantined") ++n_q;
        }
        wchar_t hdr[160]{};
        swprintf_s(hdr, tr(L"世界缓存代次: gen_%llu  |  内容 %d · 事件 %d · 区域 %d · 隔离 %d",
                           L"Published gen_%llu  |  content %d · event %d · area %d · quarantined %d",
                           L"公開世代: gen_%llu  |  内容 %d · イベント %d · 領域 %d · 隔離 %d"),
                   static_cast<unsigned long long>(gen), n_content, n_event, n_area, n_q);
        out.push_back({hdr, n_q > 0 ? col_warn : col_hdr});
        for (const auto& e : items) {
            if (e.cat != "quarantined") continue;
            out.push_back({L"[ERROR] " + Utf8ToWide(e.key + " -> " + e.val), col_err});
            out.push_back({tr(L"  修复建议: 检查该包声明/依赖或运行 scripts/ysx.py check",
                              L"  Fix: Inspect package manifests or run scripts/ysx.py check",
                              L"  対処: 宣言・依存を確認するか scripts/ysx.py check を実行"), col_warn});
        }
        for (const auto& cat : {"event", "area", "content"}) {
            for (const auto& e : items) {
                if (e.cat != cat) continue;
                out.push_back({L"[" + Utf8ToWide(e.cat) + L"] " + Utf8ToWide(e.key + " = " + e.val), col_info});
            }
        }
        if (items.empty()) {
            out.push_back({tr(L"当前未分配自定义编号。", L"No custom IDs allocated.", L"カスタム番号の割当はありません。"), col_dim});
        }
    } else if (tab == 2) {
        out.push_back({tr(L"── 公共服务注册表 ──", L"-- Service Registry --", L"-- サービス登録 --"), col_hdr});
        {
            std::lock_guard<std::mutex> lk(g_services_mtx);
            for (const auto& s : g_services) {
                out.push_back({Utf8ToWide(s.name + " v" + std::to_string(s.version) + "  <-  " + s.mod_id), col_ok});
            }
        }
        if (has_reg_diag) {
            out.push_back({tr(L"── 地图归属 ──", L"-- Map Ownership --", L"-- マップ帰属 --"), col_hdr});
            struct MapCtx { std::vector<DiagLine>* dst; COLORREF col; bool any; } mc{&out, col_info, false};
            reg->visit_entries([](const char* c, const char* k, const char* v, const char*, void* p) {
                auto* ctx = static_cast<MapCtx*>(p);
                if (c && std::strcmp(c, "map") == 0) {
                    ctx->dst->push_back({Utf8ToWide(std::string(k ? k : "") + "  <-  " + (v ? v : "")), ctx->col});
                    ctx->any = true;
                }
            }, &mc);
            if (!mc.any) out.push_back({tr(L"(无自定义地图)", L"(none)", L"(なし)"), col_dim});
        }
        out.push_back({tr(L"── 代码补丁区间 ──", L"-- Claimed Code Patches --", L"-- コードパッチ占有 --"), col_hdr});
        std::unordered_set<std::string> claimed_mods;
        {
            std::lock_guard<std::mutex> lk(g_code_patches_mtx);
            if (g_code_patches.empty()) {
                out.push_back({tr(L"(无已申报区间)", L"(none)", L"(なし)"), col_dim});
            }
            for (const auto& cp : g_code_patches) {
                claimed_mods.insert(ToLowerAscii(cp.mod_id));
                wchar_t buf[192]{};
                swprintf_s(buf, L"[0x%llX+%zu] %ls  <-  %ls",
                           static_cast<unsigned long long>(cp.start),
                           static_cast<size_t>(cp.end - cp.start),
                           Utf8ToWide(cp.tag).c_str(), Utf8ToWide(cp.mod_id).c_str());
                out.push_back({buf, col_info});
            }
        }
        for (const auto& m : all_mods) {
            if (m.is_core || m.is_service || !m.has_plugin_dll || !IsModSessionEffective(m)) continue;
            if (!claimed_mods.count(ToLowerAscii(m.id))) {
                out.push_back({tr(L"[未验证] 未申报代码区间的原生插件: ",
                                  L"[Unverified] Plugin without patch claims: ",
                                  L"[未検証] パッチ未申告プラグイン: ") + Utf8ToWide(m.id), col_warn});
            }
        }
        out.push_back({tr(L"── 热键注册 ──", L"-- Registered Hotkeys --", L"-- ホットキー登録 --"), col_hdr});
        {
            std::lock_guard<std::mutex> lk(g_hotkeys_mtx);
            out.push_back({L"VK_F8  <-  mod_manager (reserved)", col_dim});
            for (const auto& hk : g_hotkeys) {
                wchar_t buf[128]{};
                swprintf_s(buf, L"VK=0x%02X mods=0x%X  <-  %ls", hk.vk_code, hk.modifiers, Utf8ToWide(hk.mod_id).c_str());
                out.push_back({buf, col_info});
            }
        }
        int conflicts = 0;
        for (const auto& m : all_mods) {
            if (m.conflict_count > 0) {
                if (conflicts++ == 0) out.push_back({tr(L"── VFS 覆盖重叠 ──", L"-- VFS Override Overlaps --", L"-- VFS重複 --"), col_hdr});
                wchar_t buf[192]{};
                swprintf_s(buf, tr(L"[WARN] %ls 与高优先级包重叠 %d 个文件（按 priority 裁决）",
                                   L"[WARN] %ls overlaps %d file(s) with higher-priority mod",
                                   L"[WARN] %ls は上位MODと %d 件重複"),
                           Utf8ToWide(m.id).c_str(), m.conflict_count);
                out.push_back({buf, col_warn});
            }
        }
    } else if (tab == 3) {
        out.push_back({tr(L"── 依赖拓扑与健康状态 ──", L"-- Dependencies & Status --", L"-- 依存関係と状態 --"), col_hdr});
        for (const auto& m : all_mods) {
            std::string reqs;
            for (size_t i = 0; i < m.requires_ids.size(); ++i) {
                if (i) reqs += ",";
                reqs += m.requires_ids[i];
            }
            const wchar_t* st = m.plugin_failed ? L"FAILED" :
                                m.blocked ? L"BLOCKED" :
                                m.plugin_degraded ? L"DEGRADED" :
                                IsModSessionEffective(m) ? L"ACTIVE" :
                                m.enabled ? L"RESTART" : L"OFF";
            COLORREF col = (m.plugin_failed || m.blocked) ? col_err :
                           (m.plugin_degraded ? col_warn : (IsModSessionEffective(m) ? col_ok : col_dim));
            wchar_t buf[256]{};
            swprintf_s(buf, L"[%ls] %ls (p=%d)  req: %ls",
                       st, Utf8ToWide(m.id).c_str(), m.priority,
                       reqs.empty() ? L"-" : Utf8ToWide(reqs).c_str());
            out.push_back({buf, col});
            if (!m.status_reason.empty()) {
                out.push_back({L"  -> " + m.status_reason, col_warn});
            }
        }
    } else if (tab == 4) {
        if (ysx_compat::published.load(std::memory_order_acquire)) {
            const auto& snapshot=ysx_compat::startup;
            out.push_back({tr(L"── 兼容性预检 v1 ──",L"-- Compatibility preflight v1 --",L"-- 互換性チェック v1 --"),col_hdr});
            out.push_back({L"EXE SHA-256  "+Utf8ToWide(snapshot.digest.substr(0,16)),col_info});
            using Source=ysx_compat::Profile::Source;
            out.push_back({snapshot.profile.source==Source::Invalid ?
                tr(L"规则无效，已停止相关功能",L"Invalid rules. Affected features stopped.",L"ルールが無効です") :
                snapshot.profile.source==Source::External ? tr(L"外部规则",L"External rules",L"外部ルール") :
                tr(L"内置规则",L"Built-in rules",L"組み込みルール"),snapshot.profile.source==Source::Invalid?col_err:col_info});
            if (snapshot.digest!=ysx_compat::sample || ysx_compat::Failed("save_core"))
                out.push_back({tr(L"扩展存档已停用。原版另存可能丢失 MOD 数据，请保留原存档。",
                                  L"Save extension off. Keep the original slot. A new save may lose MOD data.",
                                  L"拡張保存は無効です。元のセーブを保持してください。"),col_err});
            for(const char* id:{"vfs","language","manager"}) {
                const bool fail=ysx_compat::Failed(id);
                out.push_back({Utf8ToWide(id)+(fail?tr(L"  直接失败",L"  failed",L"  失敗"):
                    tr(L"  静态匹配",L"  matched",L"  一致")),fail?col_err:col_ok});
            }
            for (const auto& m:all_mods) {
                if(m.is_core)continue;
                const auto* c=CoreFor(m.id);
                int status=snapshot.Query(c?c->id:m.id.c_str());
                auto label=m.compat_failed || m.plugin_failed ? tr(L"直接失败",L"failed",L"失敗") :
                    m.blocked ? tr(L"依赖或能力阻断",L"blocked",L"依存先が無効") :
                    !m.enabled ? tr(L"已禁用",L"disabled",L"無効") :
                    status==YSX_COMPAT_UNLISTED ? tr(L"无直接规则",L"no direct rule",L"直接ルールなし") :
                    tr(L"静态匹配",L"matched",L"一致");
                out.push_back({Utf8ToWide(m.id)+L"  "+label,m.compat_failed||m.plugin_failed?col_err:m.blocked?col_warn:col_info});
            }
        }
        out.push_back({tr(L"── 运行时 VFS 与追踪 ──", L"-- Runtime VFS & Trace --", L"-- VFSとトレース --"), col_hdr});
        const int idx_cnt = g_vfs_index_count.load(std::memory_order_acquire);
        const int rsv_cnt = g_vfs_cb_count.load(std::memory_order_acquire);
        wchar_t buf[192]{};
        swprintf_s(buf, tr(L"VFS 散文件索引: %d  |  活动解析器插件: %d",
                           L"VFS Indexed Overrides: %d  |  Active Resolvers: %d",
                           L"VFSインデックス: %d  |  有効リゾルバ: %d"), idx_cnt, rsv_cnt);
        out.push_back({buf, col_info});
        std::wstring trace_ini = Utf8ToWide(GetExeDir() + "YsX PN Mod\\config\\resource_trace.ini");
        const int trace_on = GetPrivateProfileIntW(L"trace", L"enabled", 0, trace_ini.c_str());
        wchar_t trace_match[64]{};
        GetPrivateProfileStringW(L"trace", L"match", L"", trace_match, 64, trace_ini.c_str());
        if (trace_on == 1 && trace_match[0] != L'\0') {
            out.push_back({tr(L"资源追踪: 已启用（详见 logs\\vfs_trace.log）",
                              L"Resource Trace: ON (see logs\\vfs_trace.log)",
                              L"リソース追跡: ON (logs\\vfs_trace.log)"), col_ok});
        } else {
            out.push_back({tr(L"资源追踪: [未验证] 默认关闭（可在 config\\resource_trace.ini 开启）",
                              L"Resource Trace: [Unverified] OFF (enable in config\\resource_trace.ini)",
                              L"リソース追跡: [未検証] OFF (config\\resource_trace.ini で有効化)"), col_warn});
        }
        {
            std::lock_guard<std::mutex> lk(g_vfs_cb_mtx);
            for (const auto& r : g_vfs_cbs) {
                swprintf_s(buf, L"  resolver: %ls (p=%d, %ls)",
                           Utf8ToWide(r.mod_id).c_str(), r.priority, r.active ? L"ON" : L"OFF");
                out.push_back({buf, r.active ? col_ok : col_dim});
            }
        }
        out.push_back({tr(L"── 存档会话与权限状态 ──", L"-- Save Session & Permissions --", L"-- セーブと権限状態 --"), col_hdr});
        YsXWallSnapshot wall{sizeof(wall)};
        auto sys = static_cast<const YsXSystemV1*>(Host_GetService("ysx.system", 1, nullptr));
        if (sys && sys->size >= offsetof(YsXSystemV1, wall_snapshot) + sizeof(sys->wall_snapshot) && sys->wall_snapshot && sys->wall_snapshot(&wall)) {
            swprintf_s(buf, tr(L"会话 #%llu  |  可写: %ls  |  显式区域: %ls",
                               L"Session #%llu  |  Writable: %ls  |  Explicit Scope: %ls",
                               L"セッション #%llu  |  書込可: %ls  |  明示範囲: %ls"),
                       static_cast<unsigned long long>(wall.session),
                       wall.ready ? L"YES" : L"NO",
                       wall.explicit_scope ? L"YES" : L"NO");
            out.push_back({buf, wall.ready ? col_ok : col_warn});
            swprintf_s(buf, tr(L"爬墙权限: 永久=%ls  基础=%ls  临时通过=%llu / 查询=%llu",
                               L"Wall run: unlock=%ls  base=%ls  temp=%llu / checks=%llu",
                               L"壁走り: 解放=%ls  基本=%ls  一時=%llu / 照会=%llu"),
                       wall.unlocked ? L"ON" : L"OFF",
                       wall.base_allowed ? L"ON" : L"OFF",
                       static_cast<unsigned long long>(wall.temporary_checks),
                       static_cast<unsigned long long>(wall.checks));
            out.push_back({buf, col_info});
        } else {
            out.push_back({tr(L"[未验证] ysx.system 快照不可用",
                              L"[Unverified] ysx.system snapshot unavailable",
                              L"[未検証] ysx.system スナップショット不可"), col_warn});
        }
        out.push_back({tr(L"── 存档跟踪包清单 ──", L"-- Save-Tracked Packages --", L"-- セーブ追跡パッケージ --"), col_hdr});
        int pkg_cnt = 0;
        for (const auto& m : all_mods) {
            if (m.is_core || m.is_service || m.save_uuid.empty()) continue;
            ++pkg_cnt;
            std::string short_uid = m.save_uuid.size() > 8 ? m.save_uuid.substr(0, 8) : m.save_uuid;
            out.push_back({Utf8ToWide(m.id + " v" + (m.package_version.empty() ? "?" : m.package_version) +
                                      " [" + short_uid + "]"), col_info});
        }
        if (pkg_cnt == 0) out.push_back({tr(L"(无带 UUID 的内容包)", L"(none)", L"(なし)"), col_dim});
    }
    return out;
}

const wchar_t* GetLangButtonLabel(UiLangPref pref, ResolvedLang resolved) {
    if (pref == UiLangPref::Auto) {
        if (resolved == ResolvedLang::Ja) return L"言語：自動";
        if (resolved == ResolvedLang::En) return L"Lang: Auto";
        return L"语言：自动";
    }
    if (pref == UiLangPref::Zh) return L"语言：简中";
    if (pref == UiLangPref::En) return L"Lang: Eng";
    return L"言語：日本語";
}

void PaintOverlay(int client_w, int client_h) {
    const int panel_w = 540;
    const int row_h = 54;

    std::vector<ModEntry> all_mods_copy;
    {
        std::lock_guard<std::mutex> lk(g_mods_mtx);
        all_mods_copy = g_mods;
    }
    std::vector<ModEntry> mods_copy = all_mods_copy;

    const auto lang_pref = static_cast<UiLangPref>(g_ui_lang_pref.load(std::memory_order_acquire));
    const ResolvedLang ui_lang = ResolveUiLang(mods_copy);
    const UiStrings& ui = GetUiStrings(ui_lang);
    bool health[sizeof(kCores)/sizeof(kCores[0])]{};
    {
        std::lock_guard<std::mutex> lock(g_services_mtx);
        for (const auto& m : mods_copy) {
            auto c = CoreFor(m.id);
            if (!c || !m.has_plugin_dll || m.plugin_degraded || !IsModSessionEffective(m)) continue;
            for (const auto& service : g_services)
                if (service.mod_id == m.id && service.name == c->service && service.iface_ptr && service.version)
                    health[c-kCores] = true;
        }
    }
    mods_copy.erase(std::remove_if(mods_copy.begin(), mods_copy.end(), [](const ModEntry& m){
        return m.is_core || CoreFor(m.id);
    }),mods_copy.end());

    const bool open = g_panel_open.load();
    const int desc_x = 52;
    const int desc_r = panel_w - 114;
    const int desc_pad_top = 29;
    const int desc_pad_bot = 10;

    if ((!g_mem_dc || !g_old_bmp) && !EnsureCanvas(panel_w, 64)) return;

    const int tab_bar_h = 30;
    std::vector<int> row_heights;
    int total_rows_h = 0;
    std::vector<DiagLine> diag_lines;
    constexpr int kDiagVisibleRows = 16;
    constexpr int kDiagLineH = 22;

    if (g_active_tab == 0) {
        if (mods_copy.empty()) {
            total_rows_h = row_h;
        } else {
            SelectObject(g_mem_dc, g_font_small);
            row_heights.reserve(mods_copy.size());
            for (const auto& m : mods_copy) {
                int dh = 18;
                const wchar_t* loc_desc = GetModLocalizedDesc(m, ui_lang);
                if (loc_desc && loc_desc[0]) {
                    RECT calc_rc{0, 0, desc_r - desc_x, 0};
                    DrawTextW(g_mem_dc, loc_desc, -1, &calc_rc,
                              DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
                    dh = (std::max)(18, static_cast<int>(calc_rc.bottom - calc_rc.top));
                }
                const int rh = (std::max)(58, desc_pad_top + dh + desc_pad_bot);
                row_heights.push_back(rh);
                total_rows_h += rh;
            }
        }
    } else {
        diag_lines = BuildDiagLines(g_active_tab, all_mods_copy, ui_lang);
        g_diag_total_lines = static_cast<int>(diag_lines.size());
        const int max_scroll = (std::max)(0, g_diag_total_lines - kDiagVisibleRows);
        g_diag_scroll = (std::max)(0, (std::min)(g_diag_scroll, max_scroll));
        total_rows_h = kDiagVisibleRows * kDiagLineH + 28;
    }

    YsXWallSnapshot wall{sizeof(wall)};
    auto sys=static_cast<const YsXSystemV1*>(Host_GetService("ysx.system",1,nullptr));
    const bool show_wall=sys&&sys->size>=offsetof(YsXSystemV1,wall_snapshot)+sizeof(sys->wall_snapshot)&&sys->wall_snapshot&&sys->wall_snapshot(&wall);
    const int core_rows = (static_cast<int>(sizeof(kCores)/sizeof(kCores[0])) + 1) / 2;
    const int core_height=(g_active_tab==0)?(core_rows*22+(show_wall?22:0)):0;
    const int chrome_h = 52 + tab_bar_h + core_height + 72;
    int visible_rows_h = total_rows_h;
    int mod_start_idx = 0;
    int mod_end_idx = static_cast<int>(mods_copy.size());
    bool mod_scrolled = false;
    if (g_active_tab == 0 && !mods_copy.empty()) {
        const int max_list_h = (std::max)(180, client_h - 40 - chrome_h);
        if (total_rows_h > max_list_h) {
            mod_scrolled = true;
            const int avail_h = (std::max)(120, max_list_h - 20);
            int max_start = static_cast<int>(mods_copy.size()) - 1;
            int tail_h = 0;
            for (int k = static_cast<int>(mods_copy.size()) - 1; k >= 0; --k) {
                if (tail_h + row_heights[k] > avail_h && k < static_cast<int>(mods_copy.size()) - 1) break;
                tail_h += row_heights[k];
                max_start = k;
            }
            g_mod_max_scroll = (std::max)(0, max_start);
            g_mod_scroll = (std::max)(0, (std::min)(g_mod_scroll, g_mod_max_scroll));
            mod_start_idx = g_mod_scroll;
            int acc_h = 0;
            mod_end_idx = mod_start_idx;
            while (mod_end_idx < static_cast<int>(mods_copy.size())) {
                if (mod_end_idx > mod_start_idx && acc_h + row_heights[mod_end_idx] > avail_h) break;
                acc_h += row_heights[mod_end_idx++];
            }
            visible_rows_h = acc_h + 20;
        } else {
            g_mod_scroll = 0;
            g_mod_max_scroll = 0;
        }
    } else if (g_active_tab == 0) {
        g_mod_scroll = 0;
        g_mod_max_scroll = 0;
    }
    const int panel_h = chrome_h + visible_rows_h;
    const int canvas_w = panel_w;
    const int canvas_h = panel_h;

    if (!EnsureCanvas(canvas_w, canvas_h)) return;
    std::memset(g_bmp_bits, 0, static_cast<size_t>(canvas_w) * canvas_h * 4);

    if (!g_pos_inited) {
        g_panel_x = (client_w - canvas_w) / 2;
        g_panel_y = (client_h - canvas_h) / 2;
        g_pos_inited = true;
    }
    const int max_x = (std::max)(0, client_w - canvas_w);
    const int max_y = (std::max)(0, client_h - canvas_h);
    g_panel_x = (std::max)(0, (std::min)(g_panel_x, max_x));
    g_panel_y = (std::max)(0, (std::min)(g_panel_y, max_y));

    const int anchor_x = g_panel_x;
    const int anchor_y = g_panel_y;

    g_row_rects.clear();
    for (auto& b : g_buttons) b.rect = {0, 0, 0, 0};
    g_header_rect = {0, 0, 0, 0};
    g_panel_rect = {anchor_x, anchor_y, anchor_x + panel_w, anchor_y + panel_h};

    auto draw_button = [&](BtnId id, int bx, int by, int bw, int bh,
                           const wchar_t* label, uint32_t bg, uint32_t border,
                           COLORREF text_col, bool interactive = true) {
        FillRectAlpha(bx, by, bw, bh, bg);
        DrawBorderAlpha(bx, by, bw, bh, border, 1);
        DrawTextBox(label, {bx, by, bx + bw, by + bh}, g_font_small,
                    text_col, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        g_buttons[id].rect = interactive
            ? RECT{anchor_x + bx, anchor_y + by, anchor_x + bx + bw, anchor_y + by + bh}
            : RECT{0, 0, 0, 0};
    };

    if (open) {
        const int py = 0;

        // Main panel body
        FillRectAlpha(0, py, panel_w, panel_h, 0xEC0D1420);
        DrawBorderAlpha(0, py, panel_w, panel_h, 0xFF5D7FA8, 1);
        // Draggable header strip
        FillRectAlpha(1, py + 1, panel_w - 2, 46, 0xFF172235);
        FillRectAlpha(1, py + 46, panel_w - 2, 1, 0xFF3E597A);
        g_header_rect = {anchor_x + 1, anchor_y + 1, anchor_x + panel_w - 1, anchor_y + 46};

        DrawTextBox(ui.title, {16, py + 2, 182, py + 46}, g_font_title, RGB(255, 220, 125));
        wchar_t cnt_buf[80]{};
        int eff_cnt = 0;
        int err_cnt = 0;
        for (const auto& m : mods_copy) {
            if (IsModSessionEffective(m)) ++eff_cnt;
            if (m.blocked || m.plugin_failed || m.plugin_degraded) ++err_cnt;
        }
        if (err_cnt > 0) {
            swprintf_s(cnt_buf, ui.cnt_err_fmt, eff_cnt, static_cast<int>(mods_copy.size()), err_cnt);
        } else {
            swprintf_s(cnt_buf, ui.cnt_ok_fmt, eff_cnt, static_cast<int>(mods_copy.size()));
        }
        DrawTextBox(cnt_buf, {178, py + 2, panel_w - 196, py + 46}, g_font_small,
                    err_cnt > 0 ? RGB(255, 180, 120) : RGB(170, 200, 235),
                    DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

        // Language switch button inside header strip
        const bool hl = g_buttons[BTN_LANG].hover;
        draw_button(BTN_LANG, panel_w - 188, py + 10, 92, 26, GetLangButtonLabel(lang_pref, ui_lang),
                    hl ? 0xFF355070 : 0xFF1D2E46, hl ? 0xFFFFD86B : 0xFF4F6C90,
                    hl ? RGB(255, 224, 128) : RGB(205, 225, 250));

        // Close button inside header strip
        const bool hc = g_buttons[BTN_CLOSE].hover;
        draw_button(BTN_CLOSE, panel_w - 90, py + 10, 78, 26, ui.btn_close,
                    hc ? 0xFF3A4E6E : 0xFF22324A, hc ? 0xFFFFD86B : 0xFF567399,
                    hc ? RGB(255, 224, 128) : RGB(220, 235, 255));

        int ry = py + 50;
        const int tab_pad = 12;
        const int tab_gap = 6;
        const int tab_w = (panel_w - tab_pad * 2 - tab_gap * 4) / 5;
        for (int t = 0; t < 5; ++t) {
            const BtnId bid = static_cast<BtnId>(BTN_TAB_MODS + t);
            const bool active_t = (g_active_tab == t);
            const bool hov_t = g_buttons[bid].hover;
            const int tx = tab_pad + t * (tab_w + tab_gap);
            draw_button(bid, tx, ry, tab_w, 24, ui.tab_labels[t],
                        active_t ? 0xFF284366 : (hov_t ? 0xFF213552 : 0xFF131D2E),
                        active_t ? 0xFFFFD86B : (hov_t ? 0xFF6B8EB8 : 0xFF344866),
                        active_t ? RGB(255, 224, 128) : (hov_t ? RGB(230, 242, 255) : RGB(175, 195, 220)));
        }
        ry += tab_bar_h;

        if (g_active_tab == 0) {
        for (int n = 0; n < static_cast<int>(sizeof(health)/sizeof(health[0])); ++n) {
            const bool ok = health[n];
            const int x = 16 + (n % 2) * (panel_w / 2), y = ry + (n / 2) * 22;
            auto label = Utf8ToWide(kCores[n].id);
            label += ui_lang == ResolvedLang::Zh ? (ok ? L" 正常" : L" 不正常") :
                     ui_lang == ResolvedLang::Ja ? (ok ? L" 正常" : L" 異常") : (ok ? L" OK" : L" Error");
            DrawTextBox(label.c_str(), {x,y,x+panel_w/2-20,y+22}, g_font_small,
                        ok ? RGB(144,223,185) : RGB(255,138,119), DT_LEFT|DT_VCENTER|DT_SINGLELINE);
        }
        if(show_wall){
            wchar_t line[160]{};
            const auto format=ui_lang==ResolvedLang::Zh?L"爬墙  永久 %ls   基础许可 %ls   临时通过 %llu / 查询 %llu":
                ui_lang==ResolvedLang::Ja?L"壁走り  解放 %ls   基本許可 %ls   一時許可 %llu / 照会 %llu":
                L"Wall run  Unlock %ls   Base %ls   Temp %llu / Checks %llu";
            swprintf_s(line,format,wall.ready?(wall.unlocked?L"ON":L"OFF"):L"--",
                       wall.ready?(wall.base_allowed?L"ON":L"OFF"):L"--",wall.temporary_checks,wall.checks);
            DrawTextBox(line,{16,ry+core_rows*22,panel_w-12,ry+core_rows*22+22},g_font_small,RGB(180,210,240),
                        DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
        }
        ry += core_height;
        if (mods_copy.empty()) {
            DrawTextBox(ui.empty_mods,
                        {16, ry, panel_w - 16, ry + row_h}, g_font_small, RGB(175, 190, 210),
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else {
            for (int i = mod_start_idx; i < mod_end_idx; ++i) {
                const auto& m = mods_copy[i];
                const int rh = row_heights[i];
                const int vis_idx = i - mod_start_idx;
                const bool hov = (!m.locked && vis_idx == g_hover_row);
                FillRectAlpha(8, ry + 3, panel_w - 16, rh - 6,
                              m.locked ? 0xFF142136 : (hov ? 0xFF21314C : 0xFF131C2B));
                DrawBorderAlpha(8, ry + 3, panel_w - 16, rh - 6,
                                m.locked ? 0xFF3E6888 : (hov ? 0xFFFFD86B : (m.enabled ? 0xFF3B6E5C : 0xFF2E3C52)), 1);

                // Checkbox
                int cbx = 20, cby = ry + (rh - 20) / 2;
                if (m.locked) {
                    FillRectAlpha(cbx, cby, 20, 20, 0xFF225577);
                    DrawBorderAlpha(cbx, cby, 20, 20, 0xFF70B8E8, 1);
                    DrawTextBox(L"✓", {cbx, cby - 1, cbx + 20, cby + 20}, g_font_body,
                                RGB(215, 240, 255), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                } else {
                    FillRectAlpha(cbx, cby, 20, 20, m.enabled ? 0xFF2B8A6E : 0xFF1B2433);
                    DrawBorderAlpha(cbx, cby, 20, 20, m.enabled ? 0xFF7CE8C4 : 0xFF6B7F99, 1);
                    if (m.enabled) {
                        DrawTextBox(L"✓", {cbx, cby - 1, cbx + 20, cby + 20}, g_font_body,
                                    RGB(255, 255, 255), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    }
                }

                // Localized Name + Wrapped Desc
                const wchar_t* loc_name = GetModLocalizedName(m, ui_lang);
                const wchar_t* loc_desc = GetModLocalizedDesc(m, ui_lang);
                const COLORREF name_col = m.locked ? RGB(180, 228, 255)
                    : (m.is_service && m.enabled ? RGB(190, 238, 255)
                    : (m.enabled ? RGB(240, 246, 255) : RGB(155, 170, 190)));
                DrawTextBox(loc_name, {desc_x, ry + 6, desc_r, ry + 28}, g_font_body, name_col);
                DrawTextBox(loc_desc, {desc_x, ry + desc_pad_top, desc_r, ry + rh - desc_pad_bot},
                            g_font_small, RGB(145, 165, 192),
                            DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);

                // Status badge (locked / blocked / failed / pending restart / unloaded / conflict / service / active)
                const wchar_t* badge = ui.badge_off;
                COLORREF badge_col = RGB(165, 175, 190);
                if (m.is_core) {
                    badge = ui.badge_core;
                    badge_col = RGB(130, 215, 255);
                } else if (m.blocked && !m.status_reason.empty()) {
                    badge = m.status_reason.c_str();
                    badge_col = RGB(255, 115, 115);
                } else if (m.plugin_failed) {
                    badge = !m.status_reason.empty() ? m.status_reason.c_str() : ui.badge_init_fail;
                    badge_col = RGB(255, 115, 115);
                } else if (m.removed_pending_restart) {
                    badge = ui.badge_removed;
                    badge_col = RGB(255, 206, 92);
                } else if (m.plugin_degraded && m.enabled) {
                    badge = !m.status_reason.empty() ? m.status_reason.c_str() : ui.badge_degraded;
                    badge_col = RGB(255, 190, 85);
                } else if (m.is_service) {
                    badge = ui.badge_service;
                    badge_col = RGB(110, 218, 255);
                } else if (m.locked) {
                    badge = ui.badge_core;
                    badge_col = RGB(130, 215, 255);
                } else if (!m.hot_toggle && m.enabled && !m.session_active) {
                    badge = ui.badge_restart_on;
                    badge_col = RGB(255, 206, 92);
                } else if (!m.hot_toggle && !m.enabled && m.session_active) {
                    badge = ui.badge_restart_off;
                    badge_col = RGB(255, 206, 92);
                } else if (m.plugin_unloaded && m.enabled) {
                    badge = ui.badge_unloaded_restart;
                    badge_col = RGB(255, 206, 92);
                } else if (m.enabled && m.conflict_count > 0) {
                    badge = ui.badge_on_conflict;
                    badge_col = RGB(255, 206, 92);
                } else if (m.enabled) {
                    badge = ui.badge_on;
                    badge_col = RGB(118, 232, 185);
                } else if (m.plugin_unloaded) {
                    badge = ui.badge_unloaded;
                    badge_col = RGB(135, 148, 165);
                }
                DrawTextBox(badge, {panel_w - 112, ry + 4, panel_w - 16, ry + rh - 4},
                            g_font_small, badge_col,
                            DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

                g_row_rects.push_back({{anchor_x + 8, anchor_y + ry + 3, anchor_x + panel_w - 8, anchor_y + ry + rh - 3}, m.id});
                ry += rh;
            }
            if (mod_scrolled) {
                wchar_t pg[96]{};
                swprintf_s(pg, ui.diag_scroll_fmt, mod_start_idx + 1, mod_end_idx, static_cast<int>(mods_copy.size()));
                DrawTextBox(pg, {16, ry, panel_w - 16, ry + 20}, g_font_small, RGB(145, 175, 210),
                            DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            }
        }
        } else {
            const int box_x = 12, box_w = panel_w - 24, box_h = kDiagVisibleRows * kDiagLineH + 22;
            FillRectAlpha(box_x, ry + 2, box_w, box_h, 0xFF0E1624);
            DrawBorderAlpha(box_x, ry + 2, box_w, box_h, 0xFF2D4362, 1);
            const int start = g_diag_scroll;
            const int end = (std::min)(static_cast<int>(diag_lines.size()), start + kDiagVisibleRows);
            for (int idx = start; idx < end; ++idx) {
                const int ly = ry + 6 + (idx - start) * kDiagLineH;
                DrawTextBox(diag_lines[idx].text.c_str(), {box_x + 10, ly, box_x + box_w - 10, ly + kDiagLineH},
                            g_font_small, diag_lines[idx].color,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            }
            if (!diag_lines.empty()) {
                wchar_t pg[96]{};
                swprintf_s(pg, ui.diag_scroll_fmt, start + 1, end, static_cast<int>(diag_lines.size()));
                DrawTextBox(pg, {box_x + 10, ry + box_h - 18, box_x + box_w - 10, ry + box_h},
                            g_font_small, RGB(135, 160, 190), DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            }
        }

        // Footer bar
        const int fy = py + panel_h - 66;
        FillRectAlpha(1, fy, panel_w - 2, 1, 0xFF31445E);

        if (g_confirm_to_title) {
            DrawTextBox(ui.confirm_title, {16, fy + 6, panel_w - 16, fy + 28},
                        g_font_small, RGB(255, 168, 120));
            const bool hy = g_buttons[BTN_CONFIRM_YES].hover;
            const bool hn = g_buttons[BTN_CONFIRM_NO].hover;
            draw_button(BTN_CONFIRM_YES, 16, fy + 32, 142, 26, ui.btn_confirm_yes,
                        hy ? 0xFF8C2D2D : 0xFF632020, hy ? 0xFFFFB070 : 0xFFC75B5B,
                        RGB(255, 235, 225));
            draw_button(BTN_CONFIRM_NO, 16 + 142 + 12, fy + 32, 96, 26, ui.btn_confirm_no,
                        hn ? 0xFF2B4163 : 0xFF1A2840, hn ? 0xFFFFD86B : 0xFF567399,
                        RGB(220, 235, 255));
        } else {
            const bool boot_fail = g_bootstrap_failed.load(std::memory_order_acquire);
            const bool need_restart = g_needs_restart_note.load(std::memory_order_acquire);
            const wchar_t* note = boot_fail
                ? ui.note_boot_fail
                : (need_restart ? ui.note_restart : ui.note_help);
            const COLORREF note_col = boot_fail
                ? RGB(255, 115, 115)
                : (need_restart ? RGB(255, 212, 102) : RGB(155, 175, 200));
            DrawTextBox(note, {16, fy + 6, panel_w - 16, fy + 28}, g_font_small, note_col);

            const bool ho = g_buttons[BTN_OPEN_DIR].hover;
            draw_button(BTN_OPEN_DIR, 16, fy + 32, 148, 26, ui.btn_open_dir,
                        ho ? 0xFF2B4163 : 0xFF1A2840, ho ? 0xFFFFD86B : 0xFF567399,
                        RGB(220, 235, 255));

            const bool title_ready = g_ret_title_ready.load();
            const bool ht = g_buttons[BTN_TO_TITLE].hover;
            draw_button(BTN_TO_TITLE, panel_w - 16 - 138, fy + 32, 138, 26,
                        title_ready ? ui.btn_to_title : ui.btn_to_title_wait,
                        !title_ready ? 0xFF1A1F28 : (ht ? 0xFF5C2828 : 0xFF3A1E24),
                        !title_ready ? 0xFF3A4454 : (ht ? 0xFFFFB070 : 0xFF9E4B4B),
                        title_ready ? RGB(255, 210, 200) : RGB(120, 130, 145),
                        title_ready);
        }

        // Ensure readable alpha across solid panel (preserve GDI text alpha)
        ForceRegionOpaqueText(0, py, panel_w, panel_h, 0xE6);
    }

    if (ysx_overlay::UploadBgraTexture(g_ctx, g_tex, g_bmp_bits, canvas_w, canvas_h))
        g_overlay_dirty.store(false);
}

bool PtInRectSimple(const RECT& r, int x, int y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

using GetRawInputBuffer_Fn = UINT(WINAPI*)(PRAWINPUT, PUINT, UINT);
using Qpc_Fn = BOOL(WINAPI*)(LARGE_INTEGER*);

GetRawInputBuffer_Fn g_orig_GetRawInputBuffer = nullptr;
Qpc_Fn g_orig_QPC = nullptr;
std::atomic<int64_t> g_pause_start_real_qpc{0};
std::atomic<int64_t> g_paused_qpc_total{0};
std::atomic<uint32_t> g_qpc_calls_this_frame{0};
std::atomic<int64_t> g_last_returned_qpc{0};

UINT WINAPI Hook_GetRawInputBuffer(PRAWINPUT pData, PUINT pcbSize, UINT cbSizeHeader) {
    if (g_panel_open.load(std::memory_order_relaxed) || g_photo_input.blockingRaw()) {
        // Even a size-only poll must consume queued data, never fill the game buffer.
        if (g_orig_GetRawInputBuffer)
            PhotoInput::drain(g_orig_GetRawInputBuffer,cbSizeHeader);
        if (pcbSize) *pcbSize = 0;
        return 0;
    }
    return g_orig_GetRawInputBuffer ? g_orig_GetRawInputBuffer(pData, pcbSize, cbSizeHeader) : 0;
}

BOOL WINAPI Hook_QueryPerformanceCounter(LARGE_INTEGER* lpPerformanceCount) {
    if (!g_orig_QPC) return QueryPerformanceCounter(lpPerformanceCount);
    LARGE_INTEGER real_now{};
    if (!g_orig_QPC(&real_now)) return FALSE;
    if (!lpPerformanceCount) return TRUE;

    const int64_t paused_total = g_paused_qpc_total.load(std::memory_order_relaxed);
    int64_t out_qpc = real_now.QuadPart - paused_total;
    if (g_panel_open.load(std::memory_order_relaxed)) {
        // Deadlock guard: if something spin-waits on QPC in the same Present frame, let real time pass.
        const uint32_t n = g_qpc_calls_this_frame.fetch_add(1, std::memory_order_relaxed);
        if (n < 200) {
            const int64_t start = g_pause_start_real_qpc.load(std::memory_order_relaxed);
            if (start > 0) {
                out_qpc = start - paused_total;
            }
        }
    }
    // Enforce strict monotonicity so QPC never moves backward across spin-guard transitions.
    int64_t prev = g_last_returned_qpc.load(std::memory_order_relaxed);
    while (true) {
        if (out_qpc < prev) {
            out_qpc = prev;
            break;
        }
        if (g_last_returned_qpc.compare_exchange_weak(prev, out_qpc, std::memory_order_relaxed)) {
            break;
        }
    }
    lpPerformanceCount->QuadPart = out_qpc;
    return TRUE;
}

int g_cursor_show_delta = 0;

void SetPanelOpen(bool open) {
    const bool prev = g_panel_open.exchange(open);
    if (open) g_photo_input.clear();
    if (open == prev) return;

    if (open) {
        if (g_orig_QPC) {
            LARGE_INTEGER now{};
            if (g_orig_QPC(&now)) {
                g_pause_start_real_qpc.store(now.QuadPart, std::memory_order_release);
            }
        }
        g_qpc_calls_this_frame.store(0, std::memory_order_relaxed);
        std::vector<std::string> removed_ids;
        {
            std::lock_guard<std::mutex> lk(g_mods_mtx);
            ++g_cleanup_depth;
            ScanModsLocked(true, &removed_ids);
        }
        for (const auto& rid : removed_ids) {
            CleanupModHostResources(rid.c_str());
        }
        bool committed_rev = false;
        {
            std::lock_guard<std::mutex> lk(g_mods_mtx);
            --g_cleanup_depth;
            committed_rev = PublishEffectiveStateLocked(!removed_ids.empty());
        }
        if (committed_rev) {
            NotifyEffectiveModsChanged();
        }
        DrainPluginToggleDispatcher();
        g_confirm_to_title = false;
        ClipCursor(nullptr);
        int safety = 0;
        while (safety++ < 16) {
            const int cnt = ShowCursor(TRUE);
            ++g_cursor_show_delta;
            if (cnt >= 0) break;
        }
        SetCursor(LoadCursor(nullptr, IDC_ARROW));
    } else {
        if (g_dragging) {
            g_dragging = false;
            ReleaseCapture();
        }
        g_confirm_to_title = false;
        for (auto& b : g_buttons) b.Reset();
        g_hover_row = -1;
        g_header_rect = {0, 0, 0, 0};
        g_panel_rect = {0, 0, 0, 0};
        g_row_rects.clear();
        while (g_cursor_show_delta > 0) {
            ShowCursor(FALSE);
            --g_cursor_show_delta;
        }
        if (g_orig_QPC) {
            LARGE_INTEGER now{};
            if (g_orig_QPC(&now)) {
                const int64_t start = g_pause_start_real_qpc.exchange(0, std::memory_order_acq_rel);
                if (start > 0 && now.QuadPart > start) {
                    const int64_t delta = now.QuadPart - start;
                    const int64_t last_ret = g_last_returned_qpc.load(std::memory_order_acquire);
                    const int64_t cur_total = g_paused_qpc_total.load(std::memory_order_acquire);
                    int64_t target_total = cur_total + delta;
                    // Clamp so (now - target_total) >= last_ret: prevents clock stall if >200 spin-guard fired.
                    const int64_t max_total = now.QuadPart - last_ret;
                    if (last_ret > 0 && target_total > max_total) {
                        target_total = max_total;
                    }
                    if (target_total > cur_total) {
                        g_paused_qpc_total.store(target_total, std::memory_order_release);
                    }
                }
            }
        }
    }
    g_overlay_dirty.store(true);
}

LRESULT CALLBACK Hook_WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_KEYDOWN && wParam == VK_F8 && (lParam & (1 << 30)) == 0) {
        SetPanelOpen(!g_panel_open.load());
        return 0;
    }
    if (!g_panel_open.load()) {
        if (msg == WM_INPUT && g_photo_input.blockingRaw()) return DefWindowProcW(hWnd, msg, wParam, lParam);
        if (g_photo_input.consume(msg, wParam, lParam))
            return 0;
    }
    if (msg == WM_KEYDOWN && !g_panel_open.load() && (lParam & (1 << 30)) == 0) {
        if (DispatchRegisteredHotkey(static_cast<uint32_t>(wParam))) {
            return 0;
        }
    }

    if (g_panel_open.load()) {
        if (msg == WM_SETCURSOR) {
            SetCursor(LoadCursor(nullptr, IDC_ARROW));
            return TRUE;
        }
        if (msg == WM_MOUSEMOVE) {
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            if (g_dragging) {
                RECT cr{};
                GetClientRect(hWnd, &cr);
                const int cw = cr.right - cr.left;
                const int ch = cr.bottom - cr.top;
                const int max_x = (std::max)(0, cw - g_tex_w);
                const int max_y = (std::max)(0, ch - g_tex_h);
                g_panel_x = (std::max)(0, (std::min)(x - g_drag_off_x, max_x));
                g_panel_y = (std::max)(0, (std::min)(y - g_drag_off_y, max_y));
                g_overlay_dirty.store(true);
                return 0;
            }
            bool changed = false;
            const bool active[BTN_COUNT] = {
                true,
                true,
                !g_confirm_to_title,
                !g_confirm_to_title,
                g_confirm_to_title,
                g_confirm_to_title,
                true, true, true, true, true,
            };
            for (int i = 0; i < BTN_COUNT; ++i) {
                const bool h = active[i] && PtInRectSimple(g_buttons[i].rect, x, y);
                if (h != g_buttons[i].hover) {
                    g_buttons[i].hover = h;
                    changed = true;
                }
            }
            int hr = -1;
            for (size_t i = 0; i < g_row_rects.size(); ++i) {
                if (PtInRectSimple(g_row_rects[i].rect, x, y)) { hr = static_cast<int>(i); break; }
            }
            if (hr != g_hover_row) {
                g_hover_row = hr;
                changed = true;
            }
            if (changed) {
                g_overlay_dirty.store(true);
            }
        } else if (msg == WM_LBUTTONDOWN) {
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            if (PtInRectSimple(g_buttons[BTN_CLOSE].rect, x, y)) {
                SetPanelOpen(false);
                return 0;
            }
            for (int t = 0; t < 5; ++t) {
                if (PtInRectSimple(g_buttons[BTN_TAB_MODS + t].rect, x, y)) {
                    if (g_active_tab != t) {
                        g_active_tab = t;
                        g_diag_scroll = 0;
                        g_hover_row = -1;
                        g_overlay_dirty.store(true);
                    }
                    return 0;
                }
            }
            if (PtInRectSimple(g_buttons[BTN_LANG].rect, x, y)) {
                const int cur = g_ui_lang_pref.load(std::memory_order_acquire);
                const int next = (cur + 1) % 4;
                g_ui_lang_pref.store(next, std::memory_order_release);
                {
                    std::lock_guard<std::mutex> lk(g_mods_mtx);
                    SaveModsConfigLocked();
                }
                LogInfo("MODMGR", "UI_LANG", std::string("Switched UI language preference to ") +
                        UiLangPrefToString(static_cast<UiLangPref>(next)));
                g_overlay_dirty.store(true);
                return 0;
            }
            if (g_confirm_to_title) {
                if (PtInRectSimple(g_buttons[BTN_CONFIRM_YES].rect, x, y)) {
                    g_confirm_to_title = false;
                    SetPanelOpen(false);
                    g_pending_return_to_title.store(true);
                    LogInfo("MODMGR", "RET_TITLE_REQ", "User confirmed force return to title.");
                    return 0;
                }
                if (PtInRectSimple(g_buttons[BTN_CONFIRM_NO].rect, x, y)) {
                    g_confirm_to_title = false;
                    g_overlay_dirty.store(true);
                    return 0;
                }
            } else {
                if (PtInRectSimple(g_buttons[BTN_OPEN_DIR].rect, x, y)) {
                    std::wstring wp = Utf8ToWide(GetExeDir() + "YsX PN Mod\\mods");
                    ShellExecuteW(nullptr, L"open", wp.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    return 0;
                }
                if (PtInRectSimple(g_buttons[BTN_TO_TITLE].rect, x, y)) {
                    g_confirm_to_title = true;
                    g_overlay_dirty.store(true);
                    return 0;
                }
            }
            for (size_t i = 0; i < g_row_rects.size(); ++i) {
                if (PtInRectSimple(g_row_rects[i].rect, x, y)) {
                    const std::string clicked_id = g_row_rects[i].mod_id;
                    bool eff_changed = false;
                    {
                        std::lock_guard<std::mutex> lk(g_mods_mtx);
                        ModEntry* target = nullptr;
                        for (auto& m : g_mods) {
                            if (_stricmp(m.id.c_str(), clicked_id.c_str()) == 0) {
                                target = &m;
                                break;
                            }
                        }
                        if (target) {
                            if (target->is_core || target->locked) {
                                LogInfo("MODMGR", "TOGGLE_LOCKED", target->id + " is core/locked and cannot be disabled.");
                                return 0;
                            }
                            target->enabled = !target->enabled;
                            SaveModsConfigLocked();
                            ValidateModsLocked();
                            for (auto& m : g_mods) {
                                if (m.hot_toggle) {
                                    m.session_active = IsModSessionEffective(m);
                                }
                            }

                            bool live_handled = false;
                            if (!target->hot_toggle || target->removed_pending_restart) {
                                // Restart-only or removed-then-restored MOD: its own VFS & plugin state remain
                                // locked for this session while rebuilding VFS index cleanly updates dependents.
                                eff_changed = PublishEffectiveStateLocked();
                                SyncPluginDesiredToggleStatesLocked();
                            } else {
                                eff_changed = PublishEffectiveStateLocked();
                                SyncPluginDesiredToggleStatesLocked();
                                if (!target->blocked && !target->plugin_failed) {
                                    if (!target->has_plugin_dll && target->index_override) {
                                        live_handled = true;
                                    } else {
                                        auto pit = g_plugins.find(ToLowerAscii(target->id));
                                        live_handled = (pit != g_plugins.end() && pit->second &&
                                                        pit->second->initialized && pit->second->on_toggle_fn != nullptr);
                                    }
                                }
                            }
                            UpdateRestartNoteLocked();
                            LogInfo("MODMGR", "TOGGLE", target->id + "=" + (target->enabled ? "1" : "0") +
                                    (live_handled ? " [live]" : " [restart]"));
                        }
                    }
                    if (eff_changed) {
                        NotifyEffectiveModsChanged();
                    }
                    DrainPluginToggleDispatcher();
                    g_overlay_dirty.store(true);
                    return 0;
                }
            }
            if (PtInRectSimple(g_header_rect, x, y)) {
                g_dragging = true;
                g_drag_off_x = x - g_panel_x;
                g_drag_off_y = y - g_panel_y;
                SetCapture(hWnd);
                return 0;
            }
            if (PtInRectSimple(g_panel_rect, x, y)) {
                return 0; // consume clicks inside panel
            }
        } else if (msg == WM_LBUTTONUP) {
            if (g_dragging) {
                g_dragging = false;
                ReleaseCapture();
            }
            return 0;
        } else if (msg == WM_MOUSEWHEEL) {
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            if (g_active_tab == 0) {
                const int step = (delta > 0) ? -1 : 1;
                const int next = (std::max)(0, (std::min)(g_mod_scroll + step, g_mod_max_scroll));
                if (next != g_mod_scroll) {
                    g_mod_scroll = next;
                    g_hover_row = -1;
                    g_overlay_dirty.store(true);
                }
            } else {
                const int step = (delta > 0) ? -3 : 3;
                const int max_scroll = (std::max)(0, g_diag_total_lines - 16);
                const int next = (std::max)(0, (std::min)(g_diag_scroll + step, max_scroll));
                if (next != g_diag_scroll) {
                    g_diag_scroll = next;
                    g_overlay_dirty.store(true);
                }
            }
            return 0;
        } else if (msg == WM_INPUT) {
            // Drain raw mouse/keyboard packet via DefWindowProcW so it never reaches the game.
            return DefWindowProcW(hWnd, msg, wParam, lParam);
        }

        // Block ALL mouse movement, button clicks, double-clicks, and wheel events from reaching the game.
        switch (msg) {
            case WM_MOUSEMOVE:
            case WM_LBUTTONDOWN:
            case WM_LBUTTONUP:
            case WM_LBUTTONDBLCLK:
            case WM_RBUTTONDOWN:
            case WM_RBUTTONUP:
            case WM_RBUTTONDBLCLK:
            case WM_MBUTTONDOWN:
            case WM_MBUTTONUP:
            case WM_MBUTTONDBLCLK:
            case WM_XBUTTONDOWN:
            case WM_XBUTTONUP:
            case WM_XBUTTONDBLCLK:
            case WM_MOUSEWHEEL:
            case WM_MOUSEHWHEEL:
                return 0;
            default:
                break;
        }
    }

    return g_orig_WndProc ? CallWindowProcW(g_orig_WndProc, hWnd, msg, wParam, lParam)
                          : DefWindowProcW(hWnd, msg, wParam, lParam);
}

void DrawOverlayOnBackBuffer(ID3D11Texture2D* back, int cw, int ch) {
    if (!back || !g_dev || !g_ctx || !g_srv) return;
    ID3D11RenderTargetView* rtv = nullptr;
    if (FAILED(g_dev->CreateRenderTargetView(back, nullptr, &rtv)) || !rtv) return;

    const float x0_px = static_cast<float>(g_panel_x);
    const float y0_px = static_cast<float>(g_panel_y);
    const float x1_px = x0_px + static_cast<float>(g_tex_w);
    const float y1_px = y0_px + static_cast<float>(g_tex_h);

    g_quad.UpdateRectPixels(g_ctx, x0_px, y0_px, x1_px, y1_px, cw, ch);
    g_quad.Draw(g_ctx, rtv, g_srv, cw, ch);
    rtv->Release();
}

HRESULT WINAPI Hook_Present(IDXGISwapChain* sc, UINT sync, UINT flags) {
    thread_local bool t_in_present_hook = false;
    if (t_in_present_hook) {
        static std::atomic<bool> s_logged_reentry{false};
        if (!s_logged_reentry.exchange(true, std::memory_order_acq_rel)) {
            LogWarn("MODMGR", "PRESENT_REENTRY",
                    "Detected Present hook re-entrancy (overlay cycle); breaking recursion.");
        }
        return S_OK;
    }
    struct PresentReentryGuard {
        bool& flag;
        PresentReentryGuard(bool& f) : flag(f) { flag = true; }
        ~PresentReentryGuard() { flag = false; }
    } reentry_guard(t_in_present_hook);
    g_photo_input.frame();

    g_qpc_calls_this_frame.store(0, std::memory_order_relaxed);
    ReconcileRuntimeStateIfNeeded();
    TryRunPendingReturnToTitle();
    if (EnsureD3DResources(sc) && g_hwnd) {
        if (!g_orig_WndProc) {
            g_orig_WndProc = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&Hook_WndProc)));
        }

        if (!g_panel_open.load()) {
            if (g_present_cb_count.load(std::memory_order_acquire) > 0 && g_dev && g_ctx) {
                std::vector<PresentCallbackEntry> cbs;
                {
                    std::lock_guard<std::mutex> lock(g_present_cb_mtx);
                    cbs.reserve(g_present_cbs.size());
                    for (const auto& entry : g_present_cbs) {
                        if (entry.active && entry.cb) cbs.push_back(entry);
                    }
                }
                if (!cbs.empty()) {
                    DXGI_SWAP_CHAIN_DESC sd{};
                    int w = 0, h = 0;
                    if (SUCCEEDED(sc->GetDesc(&sd))) {
                        w = static_cast<int>(sd.BufferDesc.Width);
                        h = static_cast<int>(sd.BufferDesc.Height);
                    }
                    for (const auto& entry : cbs) {
                        ysx_overlay::D3D11StateGuard state_guard(g_ctx);
                        try { entry.cb(sc, g_dev, g_ctx, w, h); }
                        catch (...) {
                            Host_RegisterPresentCallback(entry.mod_id.c_str(), nullptr);
                            if (entry.mod_id == "photo_mode") g_photo_input.set(false);
                            LogWarn("PLUGIN", "PRESENT_EXCEPTION", entry.mod_id);
                        }
                    }
                }
            }
            return g_orig_Present(sc, sync, flags);
        }

        // True pause loop: hold the game main/render thread inside Present while pumping
        // Windows messages and re-presenting the frozen game frame with the F8 overlay on top.
        HRESULT last_hr = S_OK;
        bool quit_seen = false;
        int quit_code = 0;
        {
            ysx_overlay::D3D11StateGuard state_guard(g_ctx);

            ID3D11Texture2D* frozen_back = nullptr;
            D3D11_TEXTURE2D_DESC frozen_desc{};
            {
                ID3D11Texture2D* snap = nullptr;
                if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&snap))) && snap) {
                    snap->GetDesc(&frozen_desc);
                    D3D11_TEXTURE2D_DESC td = frozen_desc;
                    td.Usage = D3D11_USAGE_DEFAULT;
                    td.BindFlags = 0;
                    td.CPUAccessFlags = 0;
                    td.MiscFlags = 0;
                    if (SUCCEEDED(g_dev->CreateTexture2D(&td, nullptr, &frozen_back)) && frozen_back) {
                        g_ctx->CopyResource(frozen_back, snap);
                    }
                    snap->Release();
                }
            }

            LogInfo("MODMGR", "PAUSE_ENTER", "Entered F8 frozen-frame pause loop.");

            while (g_panel_open.load()) {
                MSG msg{};
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    if (msg.message == WM_QUIT) {
                        quit_seen = true;
                        quit_code = static_cast<int>(msg.wParam);
                        SetPanelOpen(false);
                        break;
                    }
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                if (!g_panel_open.load()) break;

                RECT rc{};
                GetClientRect(g_hwnd, &rc);
                const int cw = rc.right - rc.left;
                const int ch = rc.bottom - rc.top;
                if (cw <= 100 || ch <= 100) {
                    Sleep(16);
                    continue;
                }

                if (g_overlay_dirty.load() || !g_tex) {
                    PaintOverlay(cw, ch);
                }

                ID3D11Texture2D* back = nullptr;
                if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) && back) {
                    if (frozen_back) {
                        D3D11_TEXTURE2D_DESC bd{};
                        back->GetDesc(&bd);
                        if (bd.Width == frozen_desc.Width && bd.Height == frozen_desc.Height && bd.Format == frozen_desc.Format) {
                            g_ctx->CopyResource(back, frozen_back);
                        }
                    }
                    DrawOverlayOnBackBuffer(back, cw, ch);
                    back->Release();
                }

                last_hr = g_orig_Present(sc, 1, flags);
                g_qpc_calls_this_frame.store(0, std::memory_order_relaxed);
            }

            if (frozen_back) frozen_back->Release();
        }

        LogInfo("MODMGR", "PAUSE_EXIT", "Exited F8 frozen-frame pause loop.");
        if (quit_seen) {
            PostQuitMessage(quit_code);
        } else {
            TryRunPendingReturnToTitle();
        }
        return last_hr;
    }
    return g_orig_Present(sc, sync, flags);
}

std::mutex g_present_hook_mtx;
std::atomic<bool> g_present_hook_installed{false};

using CreateSwapChain_Fn = HRESULT(WINAPI*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using CreateSwapChainForHwnd_Fn = HRESULT(WINAPI*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
                                                   const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);

CreateSwapChain_Fn g_orig_CreateSwapChain = nullptr;
CreateSwapChainForHwnd_Fn g_orig_CreateSwapChainForHwnd = nullptr;

void SuspendPresentHookBeforeCreateSwapChain() {
    std::lock_guard<std::mutex> lk(g_present_hook_mtx);
    if (g_present_slot && g_orig_Present && *g_present_slot == reinterpret_cast<void*>(&Hook_Present)) {
        DWORD old_prot = 0;
        if (VirtualProtect(g_present_slot, sizeof(void*), PAGE_READWRITE, &old_prot)) {
            *g_present_slot = reinterpret_cast<void*>(g_orig_Present);
            DWORD dummy_prot = 0;
            VirtualProtect(g_present_slot, sizeof(void*), old_prot, &dummy_prot);
        }
    }
}

bool AttachPresentHookToSwapChain(IDXGISwapChain* sc, const char* source) {
    if (!sc) return false;
    std::lock_guard<std::mutex> lk(g_present_hook_mtx);
    void** vtbl = *reinterpret_cast<void***>(sc);
    if (!vtbl) return false;
    void** slot = &vtbl[8];
    if (*slot == reinterpret_cast<void*>(&Hook_Present)) {
        g_present_slot = slot;
        g_present_hook_installed.store(true, std::memory_order_release);
        return true;
    }
    DWORD old_prot = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_prot)) {
        return false;
    }
    g_present_slot = slot;
    g_orig_Present = reinterpret_cast<Present_Fn>(*slot);
    *slot = reinterpret_cast<void*>(&Hook_Present);
    DWORD dummy_prot = 0;
    VirtualProtect(slot, sizeof(void*), old_prot, &dummy_prot);
    g_present_hook_installed.store(true, std::memory_order_release);
    g_host_caps.present_available.store(true, std::memory_order_release);
    g_host_caps.SetOverlayState(OverlayCapState::Available);
    g_overlay_dirty.store(true);
    char msg[192]{};
    std::snprintf(msg, sizeof(msg),
                  "DX11 IDXGISwapChain::Present hooked via %s (orig=%p) for MOD Manager overlay (F8).",
                  source ? source : "unknown", reinterpret_cast<void*>(g_orig_Present));
    LogInfo("MODMGR", "PRESENT_HOOK", msg);
    return true;
}

thread_local int t_create_sc_depth = 0;

HRESULT WINAPI Hook_CreateSwapChain(IDXGIFactory* self, IUnknown* pDevice,
                                    DXGI_SWAP_CHAIN_DESC* pDesc, IDXGISwapChain** ppSwapChain) {
    const bool outer = (t_create_sc_depth++ == 0);
    if (outer) SuspendPresentHookBeforeCreateSwapChain();
    HRESULT hr = g_orig_CreateSwapChain ? g_orig_CreateSwapChain(self, pDevice, pDesc, ppSwapChain) : E_FAIL;
    --t_create_sc_depth;
    if (outer && SUCCEEDED(hr) && ppSwapChain && *ppSwapChain) {
        AttachPresentHookToSwapChain(*ppSwapChain, "CreateSwapChain");
    }
    return hr;
}

HRESULT WINAPI Hook_CreateSwapChainForHwnd(IDXGIFactory2* self, IUnknown* pDevice, HWND hWnd,
                                           const DXGI_SWAP_CHAIN_DESC1* pDesc,
                                           const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* pFullscreenDesc,
                                           IDXGIOutput* pRestrictToOutput,
                                           IDXGISwapChain1** ppSwapChain) {
    const bool outer = (t_create_sc_depth++ == 0);
    if (outer) SuspendPresentHookBeforeCreateSwapChain();
    HRESULT hr = g_orig_CreateSwapChainForHwnd
        ? g_orig_CreateSwapChainForHwnd(self, pDevice, hWnd, pDesc, pFullscreenDesc, pRestrictToOutput, ppSwapChain)
        : E_FAIL;
    --t_create_sc_depth;
    if (outer && SUCCEEDED(hr) && ppSwapChain && *ppSwapChain) {
        AttachPresentHookToSwapChain(*ppSwapChain, "CreateSwapChainForHwnd");
    }
    return hr;
}

bool InstallDxgiFactoryHooks() {
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                                   nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx);
    if (FAILED(hr) || !dev) {
        return false;
    }
    bool hooked_any = false;
    IDXGIDevice* dxgi_dev = nullptr;
    if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi_dev))) && dxgi_dev) {
        IDXGIAdapter* adapter = nullptr;
        if (SUCCEEDED(dxgi_dev->GetAdapter(&adapter)) && adapter) {
            IDXGIFactory* factory = nullptr;
            if (SUCCEEDED(adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&factory))) && factory) {
                void** fvtbl = *reinterpret_cast<void***>(factory);
                if (fvtbl) {
                    DWORD old_prot = 0;
                    if (VirtualProtect(&fvtbl[10], sizeof(void*), PAGE_READWRITE, &old_prot)) {
                        if (fvtbl[10] != reinterpret_cast<void*>(&Hook_CreateSwapChain)) {
                            g_orig_CreateSwapChain = reinterpret_cast<CreateSwapChain_Fn>(fvtbl[10]);
                            fvtbl[10] = reinterpret_cast<void*>(&Hook_CreateSwapChain);
                        }
                        DWORD dummy_prot = 0;
                        VirtualProtect(&fvtbl[10], sizeof(void*), old_prot, &dummy_prot);
                        hooked_any = true;
                    }
                }
                IDXGIFactory2* factory2 = nullptr;
                if (SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory2))) && factory2) {
                    void** f2vtbl = *reinterpret_cast<void***>(factory2);
                    if (f2vtbl) {
                        DWORD old_prot = 0;
                        if (VirtualProtect(&f2vtbl[15], sizeof(void*), PAGE_READWRITE, &old_prot)) {
                            if (f2vtbl[15] != reinterpret_cast<void*>(&Hook_CreateSwapChainForHwnd)) {
                                g_orig_CreateSwapChainForHwnd = reinterpret_cast<CreateSwapChainForHwnd_Fn>(f2vtbl[15]);
                                f2vtbl[15] = reinterpret_cast<void*>(&Hook_CreateSwapChainForHwnd);
                            }
                            DWORD dummy_prot = 0;
                            VirtualProtect(&f2vtbl[15], sizeof(void*), old_prot, &dummy_prot);
                            hooked_any = true;
                        }
                    }
                    factory2->Release();
                }
                factory->Release();
            }
            adapter->Release();
        }
        dxgi_dev->Release();
    }
    if (ctx) ctx->Release();
    dev->Release();
    if (hooked_any) {
        LogInfo("MODMGR", "DXGI_FACTORY_HOOK",
                "Hooked IDXGIFactory::CreateSwapChain / CreateSwapChainForHwnd (Steam Overlay cycle-safe).");
    }
    return hooked_any;
}

bool InstallPresentHook() {
    WNDCLASSA wc{};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "ChsModDummyD3D11";
    RegisterClassA(&wc);
    HWND dummy = CreateWindowA(wc.lpszClassName, "", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!dummy) {
        g_host_caps.present_available.store(false, std::memory_order_release);
        g_host_caps.SetOverlayState(OverlayCapState::Failed);
        RequestRuntimeReconcile(true);
        LogWarn("MODMGR", "OVERLAY_CAP_FAILED", "Dummy window creation failed; Overlay capability marked Failed.");
        return false;
    }

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = dummy;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;

    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                                               nullptr, 0, D3D11_SDK_VERSION, &sd, &sc, &dev, &fl, &ctx);
    bool ok = false;
    if (SUCCEEDED(hr) && sc) {
        ok = AttachPresentHookToSwapChain(sc, "DummySwapChain");
        sc->Release();
        if (ctx) ctx->Release();
        if (dev) dev->Release();
    } else {
        LogWarn("MODMGR", "DUMMY_D3D_FAIL", "Could not create dummy D3D11 swapchain.");
    }
    DestroyWindow(dummy);
    UnregisterClassA(wc.lpszClassName, wc.hInstance);
    if (!ok) {
        g_host_caps.present_available.store(false, std::memory_order_release);
        g_host_caps.SetOverlayState(OverlayCapState::Failed);
        RequestRuntimeReconcile(true);
        LogWarn("MODMGR", "OVERLAY_CAP_FAILED", "DX11 Present hook failed; Overlay capability marked Failed.");
    }
    return ok;
}

std::atomic<bool> g_iat_raw_ok{false};
std::atomic<bool> g_iat_qpc_ok{false};
std::atomic<bool> g_iat_si_ok{false};

DWORD WINAPI OverlayInitThread(LPVOID) {
    if (!g_iat_si_ok.load(std::memory_order_acquire)) {
        g_bootstrap_failed.store(true, std::memory_order_release);
        LogWarn("MODMGR", "BOOTSTRAP_NO_HOOK",
                "winmm.dll GetStartupInfoW bootstrap fell back to background thread; skipping late plugin init.");
    } else {
        HANDLE evt = g_early_done_evt;
        if (evt) {
            DWORD wr = WaitForSingleObject(evt, 3000);
            if (wr == WAIT_TIMEOUT) {
                g_bootstrap_failed.store(true, std::memory_order_release);
                LogWarn("MODMGR", "BOOTSTRAP_TIMEOUT",
                        "Main-thread bootstrap did not complete within 3000ms; skipping late plugin init.");
            }
        }
    }
    // Hook IDXGIFactory::CreateSwapChain / CreateSwapChainForHwnd immediately so we attach
    // to the game's real SwapChain AFTER Steam Overlay finishes hooking it, and suspend
    // our vtable hook across any SwapChain recreation (eliminates Steam Overlay recursion).
    const bool factory_ok = InstallDxgiFactoryHooks();
    if (factory_ok) {
        for (int waited_ms = 0; waited_ms < 25000; waited_ms += 100) {
            if (g_present_hook_installed.load(std::memory_order_acquire)) {
                return 0;
            }
            Sleep(100);
        }
    }
    if (!g_present_hook_installed.load(std::memory_order_acquire)) {
        if (!InstallPresentHook()) {
            ReconcileRuntimeStateIfNeeded();
        }
    }
    g_overlay_dirty.store(true);
    return 0;
}

} // namespace

void LoadEarlyPluginsOnce() {
    std::call_once(g_early_plugins_once, []() {
        char ver_msg[160]{};
        std::snprintf(ver_msg, sizeof(ver_msg),
                      "mod_manager\\plugin.dll Core MOD Manager host v%d.%d loaded (bootstrapped by winmm.dll).",
                      kHostVersionMajor, kHostVersionMinor);
        LogInfo("MODMGR", "CORE_INIT", ver_msg);

        ysx_compat::Initialize();
        const bool vfs_ok = !ysx_compat::Failed("vfs") && InstallGenericVfsHook();
        if (!vfs_ok) {
            LogWarn("MODMGR", "E001", "Generic VFS hook was skipped; see log above.");
        }
        g_host_caps.vfs_available = IsGenericVfsAvailable();
        g_host_caps.lang_registry_available = !ysx_compat::Failed("language") && ProbeLanguageRegistry();
        g_host_caps.raw_input_hook_available = g_iat_raw_ok.load(std::memory_order_acquire);
        g_host_caps.qpc_hook_available = g_iat_qpc_ok.load(std::memory_order_acquire);

        char iat_msg[192]{};
        std::snprintf(iat_msg, sizeof(iat_msg),
                      "GetRawInputBuffer=%d QueryPerformanceCounter=%d MainThreadBootstrap=%d",
                      g_host_caps.raw_input_hook_available ? 1 : 0,
                      g_host_caps.qpc_hook_available ? 1 : 0,
                      g_iat_si_ok.load(std::memory_order_acquire) ? 1 : 0);
        LogInfo("MODMGR", "IAT_HOOK", iat_msg);

        const std::string dir = GetExeDir();
        std::vector<std::string> early_ids;
        std::vector<std::string> normal_ids;
        {
            std::lock_guard<std::mutex> lk(g_mods_mtx);
            if (!ysx_compat::Failed("manager")) ResolveReturnToTitle();
            g_host_caps.return_to_title_available = (g_ret_title_ready.load(std::memory_order_acquire));

            char caps_msg[256]{};
            std::snprintf(caps_msg, sizeof(caps_msg),
                          "HostCapabilities: VFS=%d LangRegistry=%d ServiceRegistry=1 ReturnToTitle=%d QPC=%d RawInput=%d",
                          g_host_caps.vfs_available ? 1 : 0,
                          g_host_caps.lang_registry_available ? 1 : 0,
                          g_host_caps.return_to_title_available ? 1 : 0,
                          g_host_caps.qpc_hook_available ? 1 : 0,
                          g_host_caps.raw_input_hook_available ? 1 : 0);
            LogInfo("MODMGR", "CAPS", caps_msg);

            ScanModsLocked(false);

            char init_msg[160]{};
            std::snprintf(init_msg, sizeof(init_msg), "Discovered %zu mod(s) from mods and core_mod (host v%d.%d)",
                          g_mods.size(), kHostVersionMajor, kHostVersionMinor);
            LogInfo("MODMGR", "INIT", init_msg);

            // Deterministic Kahn topological order (dependencies always initialize before dependents)
            early_ids = BuildPluginLoadOrderLocked(true);
            normal_ids = BuildPluginLoadOrderLocked(false);
        }

        bool any_failed = false;
        size_t early_child_count = 0;
        for (const auto& id : early_ids) {
            if (IsCoreModId(id)) continue;
            ++early_child_count;
            if (LoadPluginUnlocked(id, dir, true)) {
                any_failed = true;
                std::lock_guard<std::mutex> lk(g_mods_mtx);
                ValidateModsLocked();
            }
        }
        std::vector<std::string> lang_mod_ids;
        if (!FinalizeLanguageRegistry(&lang_mod_ids)) {
            any_failed = true;
            for (const auto& lmid : lang_mod_ids) {
                Host_ReportStatus(lmid.c_str(), YSX_MOD_STATUS_FAILED, "语言注册失败");
            }
            std::lock_guard<std::mutex> lk(g_mods_mtx);
            ValidateModsLocked();
        }

        char early_msg[160]{};
        std::snprintf(early_msg, sizeof(early_msg), "Processed %zu early_init mod(s) on main thread before game main.",
                      early_child_count);
        LogInfo("MODMGR", "EARLY_PLUGINS_DONE", early_msg);

        for (const auto& id : normal_ids) {
            if (IsCoreModId(id)) continue;
            if (LoadPluginUnlocked(id, dir, false)) {
                any_failed = true;
                std::lock_guard<std::mutex> lk(g_mods_mtx);
                ValidateModsLocked();
            }
        }

        size_t discovered_cnt = 0;
        size_t core_cnt = 0;
        size_t initialized_cnt = 0;
        size_t active_cnt = 0;
        size_t disabled_cnt = 0;
        size_t failed_cnt = 0;
        size_t degraded_cnt = 0;
        {
            std::lock_guard<std::mutex> lk(g_mods_mtx);
            g_startup_plugins_loaded = true;
            for (auto& m : g_mods) {
                if (!m.is_core && m.has_plugin_dll) {
                    const std::string key = ToLowerAscii(m.id);
                    if (g_plugins.find(key) == g_plugins.end()) {
                        m.plugin_unloaded = true;
                    }
                }
            }
            if (any_failed) {
                const uint64_t recon_gen = g_dep_gen.load(std::memory_order_acquire);
                ValidateModsLocked();
                for (auto& m : g_mods) {
                    if (!m.hot_toggle) {
                        if (m.blocked || m.plugin_failed) {
                            m.session_active = false;
                            g_session_restart_only_enabled[ToLowerAscii(m.id)] = false;
                        }
                    } else {
                        m.session_active = IsModSessionEffective(m);
                    }
                }
                g_dep_reconciled_gen.store(recon_gen, std::memory_order_release);
                PublishEffectiveStateLocked();
                SyncPluginDesiredToggleStatesLocked();
                LogWarn("MODMGR", "VFS_REVOKED", "Rebuilt VFS index and dependency states after plugin initialization failure.");
            }
            UpdateRestartNoteLocked();
            discovered_cnt = g_mods.size();
            for (const auto& kv : g_plugins) {
                if (kv.second && kv.second->initialized) ++initialized_cnt;
            }
            for (const auto& m : g_mods) {
                if (m.is_core) {
                    ++core_cnt;
                    continue;
                }
                if (m.plugin_failed || m.blocked) {
                    ++failed_cnt;
                } else if (IsModSessionEffective(m)) {
                    ++active_cnt;
                    if (m.plugin_degraded) ++degraded_cnt;
                } else if (!m.enabled && !m.session_active) {
                    ++disabled_cnt;
                }
            }
            int boot_res = YSX_CORE_BOOT_SUCCESS;
            if (!g_host_caps.vfs_available && initialized_cnt == 0 && (any_failed || failed_cnt > 0)) {
                boot_res = YSX_CORE_BOOT_INIT_FAILED;
            } else if (any_failed || failed_cnt > 0 || degraded_cnt > 0 || !g_host_caps.vfs_available) {
                boot_res = YSX_CORE_BOOT_DEGRADED;
            }
            g_last_boot_result.store(boot_res, std::memory_order_release);
        }
        DrainPluginToggleDispatcher();

        char ready_msg[256]{};
        std::snprintf(ready_msg, sizeof(ready_msg),
                      "Summary: Discovered=%zu Core=%zu Initialized=%zu Active=%zu Disabled=%zu Failed=%zu Degraded=%zu",
                      discovered_cnt, core_cnt, initialized_cnt, active_cnt, disabled_cnt, failed_cnt, degraded_cnt);
        // Snapshot under lock, then log outside it. Initialization alone is not service ownership.
        std::vector<RegisteredService> audit;
        {
            std::lock_guard<std::mutex> lock(g_services_mtx);
            audit=g_services;
        }
        for(const auto& core:kCores){
            for(const auto& service:audit){
                if(_stricmp(core.service,service.name.c_str())!=0)continue;
                LogInfo("MODMGR","CORE_SERVICE",service.name+" owner="+service.mod_id+
                        " version="+std::to_string(service.version));
            }
        }
        LogInfo("MODMGR", "PLUGINS_READY", ready_msg);
        g_startup_plugins_loaded.store(true, std::memory_order_release);

        HANDLE evt = g_early_done_evt;
        if (evt) {
            SetEvent(evt);
        }
    });
}

int InitModManager(bool from_main_thread, const char* core_mod_id) {
    if (g_mods_inited.exchange(true)) {
        return g_last_boot_result.load(std::memory_order_acquire);
    }
    if (core_mod_id && core_mod_id[0]) {
        std::lock_guard<std::mutex> lk(g_mods_mtx);
        g_core_mod_id = core_mod_id;
    }
    g_iat_si_ok.store(from_main_thread, std::memory_order_release);
    if (!from_main_thread) {
        g_bootstrap_failed.store(true, std::memory_order_release);
        g_last_boot_result.store(YSX_CORE_BOOT_INVALID_PHASE, std::memory_order_release);
        LogError("MODMGR", "INVALID_PHASE", "InitModManager invoked off main thread; aborting without patching IAT or hooks.");
        return YSX_CORE_BOOT_INVALID_PHASE;
    }
    g_early_done_evt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HMODULE exe = GetModuleHandleW(nullptr);
    g_iat_raw_ok.store(PatchIatEntry(exe, "USER32.dll", "GetRawInputBuffer",
                                     reinterpret_cast<void*>(&Hook_GetRawInputBuffer),
                                     reinterpret_cast<void**>(&g_orig_GetRawInputBuffer)),
                       std::memory_order_release);
    g_iat_qpc_ok.store(PatchIatEntry(exe, "KERNEL32.dll", "QueryPerformanceCounter",
                                     reinterpret_cast<void*>(&Hook_QueryPerformanceCounter),
                                     reinterpret_cast<void**>(&g_orig_QPC)),
                       std::memory_order_release);
    LoadEarlyPluginsOnce();
    StartModOverlay();
    return g_last_boot_result.load(std::memory_order_acquire);
}

void ShutdownModManager() {
    // Minimal safe teardown: detach callbacks, services, and VFS snapshots without invoking
    // third-party plugin shutdown hooks or FreeLibrary during process exit.
    {
        std::lock_guard<std::mutex> lock(g_present_cb_mtx);
        g_present_cbs.clear();
        g_present_cb_count.store(0, std::memory_order_release);
    }
    {
        std::lock_guard<std::mutex> lock(g_vfs_cb_mtx);
        g_vfs_cbs.clear();
        g_vfs_cbs_snap.reset();
        g_vfs_cb_count.store(0, std::memory_order_release);
    }
    {
        std::lock_guard<std::mutex> slock(g_vfs_snap_mtx);
        g_vfs_index_snap.reset();
        g_vfs_index_count.store(0, std::memory_order_release);
    }
    {
        std::lock_guard<std::mutex> svlk(g_services_mtx);
        g_services.clear();
    }
    HANDLE evt = g_early_done_evt;
    g_early_done_evt = nullptr;
    if (evt) {
        SetEvent(evt);
        CloseHandle(evt);
    }
}

void DetectGameLangFromVfsPath(const char* local_path) {
    if (g_detected_vfs_lang.load(std::memory_order_relaxed) >= 0 || !local_path) return;
    while (*local_path == '/' || *local_path == '\\') ++local_path;
    if (_strnicmp(local_path, "table_jp", 8) == 0 || _strnicmp(local_path, "script_jp", 9) == 0 ||
        _strnicmp(local_path, "ui_jp", 5) == 0) {
        g_detected_vfs_lang.store(static_cast<int>(ResolvedLang::Ja), std::memory_order_release);
        g_overlay_dirty.store(true, std::memory_order_relaxed);
    } else if (_strnicmp(local_path, "table_eng", 9) == 0 || _strnicmp(local_path, "script_eng", 10) == 0 ||
               _strnicmp(local_path, "ui_eng", 6) == 0 || _strnicmp(local_path, "table_fre", 9) == 0 ||
               _strnicmp(local_path, "table_ger", 9) == 0 || _strnicmp(local_path, "table_spa", 9) == 0) {
        g_detected_vfs_lang.store(static_cast<int>(ResolvedLang::En), std::memory_order_release);
        g_overlay_dirty.store(true, std::memory_order_relaxed);
    }
}

bool ResolveUnifiedVfsPath(const char* local_path, int mode, char* out_rel_path, size_t out_cap, std::string* provider) {
    if (!local_path || !local_path[0] || !out_rel_path || out_cap == 0) {
        return false;
    }
    DetectGameLangFromVfsPath(local_path);

    // 1. Lookup best generic override candidate via immutable snapshot (never locks g_mods_mtx)
    bool has_ovr = false;
    VfsIndexEntry ovr_cand{};
    if (mode != 1 && g_vfs_index_count.load(std::memory_order_acquire) > 0 &&
        std::strstr(local_path, "..") == nullptr && std::strchr(local_path, ':') == nullptr) {
        std::shared_ptr<const VfsIndexMap> idx_snap;
        {
            std::lock_guard<std::mutex> slock(g_vfs_snap_mtx);
            idx_snap = g_vfs_index_snap;
        }
        if (idx_snap && !idx_snap->empty()) {
            std::string norm;
            norm.reserve(std::strlen(local_path));
            for (const char* p = local_path; *p; ++p) {
                char c = (*p == '/') ? '\\' : *p;
                if (norm.empty() && c == '\\') continue;
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                norm.push_back(c);
            }
            if (!norm.empty()) {
                auto it = idx_snap->find(norm);
                if (it != idx_snap->end()) {
                    ovr_cand = it->second;
                    has_ovr = true;
                } else {
                    static const char* const kLangPrefixes[] = {
                        "table_eng\\", "table_jp\\", "table_fre\\", "table_ger\\", "table_spa\\",
                        "script_eng\\", "script_jp\\", "script_fre\\", "script_ger\\", "script_spa\\",
                        "ui_eng\\", "ui_jp\\", "ui_fre\\", "ui_ger\\", "ui_spa\\"
                    };
                    static const char* const kBasePrefixes[] = {
                        "table\\", "table\\", "table\\", "table\\", "table\\",
                        "script\\", "script\\", "script\\", "script\\", "script\\",
                        "ui\\", "ui\\", "ui\\", "ui\\", "ui\\"
                    };
                    for (size_t pi = 0; pi < sizeof(kLangPrefixes) / sizeof(kLangPrefixes[0]); ++pi) {
                        const char* lp = kLangPrefixes[pi];
                        const size_t lplen = std::strlen(lp);
                        if (norm.size() > lplen && std::memcmp(norm.data(), lp, lplen) == 0) {
                            std::string fb = std::string(kBasePrefixes[pi]) + norm.substr(lplen);
                            auto fit = idx_snap->find(fb);
                            if (fit != idx_snap->end()) {
                                ovr_cand = fit->second;
                                has_ovr = true;
                            }
                            break;
                        }
                    }
                }
            }
        }
    }

    if (has_ovr && ovr_cand.rel_path.size() >= out_cap) has_ovr = false;
    // 2. Arbitrate active plugin VFS resolvers via immutable snapshot (zero per-call heap alloc)
    if (g_vfs_cb_count.load(std::memory_order_acquire) > 0) {
        std::shared_ptr<const VfsResolverVec> cbs_snap;
        {
            std::lock_guard<std::mutex> lock(g_vfs_cb_mtx);
            cbs_snap = g_vfs_cbs_snap;
        }
        if (cbs_snap) {
            for (const auto& r : *cbs_snap) {
                if (!r.cb || !r.active) continue;
                if (has_ovr) {
                    const bool ovr_beats_resolver =
                        (ovr_cand.priority > r.priority) ||
                        (ovr_cand.priority == r.priority && _stricmp(ovr_cand.mod_id.c_str(), r.mod_id.c_str()) < 0);
                    if (ovr_beats_resolver) {
                        if (provider) *provider = ovr_cand.mod_id;
                        std::snprintf(out_rel_path, out_cap, "%s", ovr_cand.rel_path.c_str());
                        return true;
                    }
                }
                out_rel_path[0] = '\0';
                int resolved = 0;
                try { resolved = r.cb(local_path, mode, out_rel_path, out_cap); }
                catch (...) { LogWarn("PLUGIN", "VFS_EXCEPTION", r.mod_id); }
                if (!resolved || !out_rel_path[0] || !std::memchr(out_rel_path, 0, out_cap)) {
                    out_rel_path[0] = '\0';
                    continue;
                }
                if (provider) *provider = r.mod_id;
                return true;
            }
        }
    }

    if (has_ovr) {
        if (provider) *provider = ovr_cand.mod_id;
        std::snprintf(out_rel_path, out_cap, "%s", ovr_cand.rel_path.c_str());
        return true;
    }
    return false;
}

void StartModOverlay() {
    HANDLE th = CreateThread(nullptr, 0, OverlayInitThread, nullptr, 0, nullptr);
    if (th) CloseHandle(th);
}

} // namespace chs_mod

extern "C" __declspec(dllexport) uint32_t YsXCore_GetABIVersion() {
    return YSX_CORE_ABI_VERSION;
}

extern "C" __declspec(dllexport) int YsXCore_BootstrapV1(const YsXCoreBootstrapParams* params) {
    if (!params || params->struct_size < sizeof(YsXCoreBootstrapParams)) {
        return YSX_CORE_BOOT_UNSUPPORTED_VERSION;
    }
    if (params->core_abi_version != YSX_CORE_ABI_VERSION) {
        return YSX_CORE_BOOT_UNSUPPORTED_VERSION;
    }
    if (!params->core_mod_id || !params->core_mod_id[0]) {
        return YSX_CORE_BOOT_UNSUPPORTED_VERSION;
    }
    return chs_mod::InitModManager(params->from_main_thread != 0, params->core_mod_id);
}

// v1.6+ Core ABI v1 baseline: unversioned legacy YsXCore_Bootstrap is intentionally not exported
// so pre-release proxies fail safely instead of invoking a mismatched signature.

extern "C" __declspec(dllexport) void YsXCore_Shutdown() {
    chs_mod::ShutdownModManager();
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID /*lpvReserved*/) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
    }
    return TRUE;
}
