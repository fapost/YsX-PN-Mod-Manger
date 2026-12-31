#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "chs_mod_core.h"
#include "photo_input.h"
#include "title_mods.h"
#include "compat_preflight.h"
#include "ysx_core_abi.h"
#include "ysx_mod_plugin.h"
#include "ysx_ui_service.h"
#include "ysx_camera_service.h"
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

struct VfsLangCondition {
    enum class Kind : uint8_t { VanillaEnum = 0, Provider = 1 };
    Kind kind = Kind::VanillaEnum;
    int32_t enum_val = 0;    // 1=EN, 2=FR, 3=DE, 4=IT, 5=JA, 6=ES
    std::string provider_id; // e.g. "zh_cn"
};

struct VfsMountSpec {
    std::string local_dir;                // relative to mod dir, '\' separated, no leading/trailing '\'
    std::vector<std::string> target_pfxs; // lowercase '\' separated, empty or ending with '\'
};

struct VfsAliasSpec {
    std::string pattern;   // lowercase '\' separated; if is_suffix, starts with '\' (e.g. "\font_eng.fnt")
    std::string local_rel; // relative to mod dir, '\' separated
    bool is_suffix = false;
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
    std::string parent_id; // optional mod.ini parent=<mod_id> for UI tree indentation & linked toggle
    std::vector<std::string> requires_ids;
    std::vector<VfsLangCondition> vfs_lang_conds;
    std::vector<VfsMountSpec> vfs_mounts;
    std::vector<VfsAliasSpec> vfs_aliases;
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

struct ScopedVfsRule {
    std::string mod_id;
    int priority = 0;
    std::vector<VfsLangCondition> lang_conds;
    std::unordered_map<std::string, std::string> exact_files;
    std::vector<std::pair<std::string, std::string>> suffix_aliases;
};

using VfsIndexMap = std::unordered_map<std::string, VfsIndexEntry>;
using ScopedVfsRuleVec = std::vector<ScopedVfsRule>;
using VfsResolverVec = std::vector<VfsResolverEntry>;

std::mutex g_mods_mtx;
std::vector<ModEntry> g_mods;
HostCapabilities g_host_caps{};
std::mutex g_vfs_snap_mtx;
std::shared_ptr<const VfsIndexMap> g_vfs_index_snap;
std::atomic<int> g_vfs_index_count{0};
std::shared_ptr<const ScopedVfsRuleVec> g_vfs_scoped_snap;
std::atomic<int> g_vfs_scoped_count{0};
std::atomic<int> g_vfs_sniffed_lang{0}; // 0=unknown, 1=ja, 2=non_ja (Auto/unhooked fallback)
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
    const auto* cam = static_cast<const YsXCameraServiceV1*>(
        Host_GetService(YSX_CAMERA_SERVICE_NAME, YSX_CAMERA_SERVICE_VERSION, nullptr));
    if (cam && cam->struct_size >= offsetof(YsXCameraServiceV1, unregister_by_mod) + sizeof(cam->unregister_by_mod) &&
        cam->version == YSX_CAMERA_SERVICE_VERSION && cam->unregister_by_mod) {
        cam->unregister_by_mod(mod_id);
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

void ToggleManagedMod(const char*);
bool ListTitleMods(int tab, TitleModsV1::Emit, void*);
void LocalizedTitleMods(int, int, TitleModsV2::Lookup, TitleModsV1::Emit, void*);
TitleWheelV1 titleWheel;
const void* UiGetService(const char* name, uint32_t version, uint32_t* actual) {
    if (name && !std::strcmp(name,"manager.title.wheel") && version==1) {
        if (actual) *actual=1;
        return &titleWheel;
    }
    if (name && !std::strcmp(name, "manager.title.settings") && version == 2) {
        static const TitleModsV2 bridge{LocalizedTitleMods, ToggleManagedMod};
        if (actual) *actual = 2;
        return &bridge;
    }
    if (name && !std::strcmp(name, "manager.title.settings") && version <= 1) {
        static const TitleModsV1 bridge{ListTitleMods, ToggleManagedMod};
        if (actual) *actual = 1;
        return &bridge;
    }
    return Host_GetService(name, version, actual);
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
    p->api.get_service = key == "ui_core" ? &UiGetService : &Host_GetService;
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

bool ParseSafeRelSubpath(const std::string& raw, bool to_lower, std::string& out) {
    out.clear();
    std::string s = Utf8ToStrTrim(raw);
    if (s.empty() || s.find(':') != std::string::npos) return false;
    for (char& c : s) {
        if (c == '/') c = '\\';
        if (to_lower && c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    while (!s.empty() && s.front() == '\\') s.erase(s.begin());
    while (!s.empty() && s.back() == '\\') s.pop_back();
    if (s.empty()) return false;
    size_t pos = 0;
    while (pos <= s.size()) {
        size_t sep = s.find('\\', pos);
        const std::string seg = s.substr(pos, sep == std::string::npos ? std::string::npos : sep - pos);
        if (seg.empty() || seg == "." || seg == "..") return false;
        if (sep == std::string::npos) break;
        pos = sep + 1;
    }
    out = std::move(s);
    return true;
}

bool SplitArrowPair(const std::string& v, std::string& lhs, std::string& rhs) {
    size_t pos = v.find("=>");
    if (pos == std::string::npos) pos = v.find("->");
    if (pos == std::string::npos) return false;
    lhs = Utf8ToStrTrim(v.substr(0, pos));
    rhs = Utf8ToStrTrim(v.substr(pos + 2));
    return !lhs.empty() && !rhs.empty();
}

void ParseVfsWhenLang(const std::string& v, std::vector<VfsLangCondition>& out) {
    size_t pos = 0;
    while (pos < v.size()) {
        size_t comma = v.find(',', pos);
        std::string tok = Utf8ToStrTrim(v.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos));
        if (!tok.empty()) {
            const std::string lo = ToLowerAscii(tok);
            if (lo.rfind("provider:", 0) == 0 && lo.size() > 9) {
                std::string pid = Utf8ToStrTrim(tok.substr(9));
                if (!pid.empty()) out.push_back(VfsLangCondition{VfsLangCondition::Kind::Provider, 0, pid});
            } else if (lo == "en" || lo == "eng" || lo == "english") {
                out.push_back(VfsLangCondition{VfsLangCondition::Kind::VanillaEnum, 1, {}});
            } else if (lo == "fr" || lo == "fre" || lo == "french") {
                out.push_back(VfsLangCondition{VfsLangCondition::Kind::VanillaEnum, 2, {}});
            } else if (lo == "de" || lo == "ger" || lo == "german") {
                out.push_back(VfsLangCondition{VfsLangCondition::Kind::VanillaEnum, 3, {}});
            } else if (lo == "it" || lo == "ita" || lo == "italian") {
                out.push_back(VfsLangCondition{VfsLangCondition::Kind::VanillaEnum, 4, {}});
            } else if (lo == "ja" || lo == "jp" || lo == "japanese") {
                out.push_back(VfsLangCondition{VfsLangCondition::Kind::VanillaEnum, 5, {}});
            } else if (lo == "es" || lo == "spa" || lo == "spanish") {
                out.push_back(VfsLangCondition{VfsLangCondition::Kind::VanillaEnum, 6, {}});
            }
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
}

void ParseVfsMountLine(const std::string& v, std::vector<VfsMountSpec>& out) {
    std::string lhs, rhs;
    if (!SplitArrowPair(v, lhs, rhs)) return;
    std::string local_dir;
    if (!ParseSafeRelSubpath(lhs, false, local_dir)) return;
    VfsMountSpec spec{};
    spec.local_dir = std::move(local_dir);
    size_t pos = 0;
    while (pos < rhs.size()) {
        size_t comma = rhs.find(',', pos);
        std::string tok = Utf8ToStrTrim(rhs.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos));
        if (tok == "." || tok == "/" || tok == "\\") {
            spec.target_pfxs.push_back("");
        } else if (!tok.empty()) {
            std::string norm_pfx;
            if (ParseSafeRelSubpath(tok, true, norm_pfx)) {
                spec.target_pfxs.push_back(norm_pfx + "\\");
            }
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    if (!spec.target_pfxs.empty()) out.push_back(std::move(spec));
}

void ParseVfsAliasLine(const std::string& v, std::vector<VfsAliasSpec>& out) {
    std::string lhs, rhs;
    if (!SplitArrowPair(v, lhs, rhs)) return;
    std::string local_rel;
    if (!ParseSafeRelSubpath(rhs, false, local_rel)) return;
    std::string pat = ToLowerAscii(lhs);
    for (char& c : pat) { if (c == '/') c = '\\'; }
    if (pat.rfind("*\\", 0) == 0) {
        std::string rest;
        if (!ParseSafeRelSubpath(pat.substr(2), true, rest) || rest.find('*') != std::string::npos) return;
        out.push_back(VfsAliasSpec{"\\" + rest, std::move(local_rel), true});
    } else if (pat.find('*') == std::string::npos) {
        std::string exact;
        if (!ParseSafeRelSubpath(pat, true, exact)) return;
        out.push_back(VfsAliasSpec{std::move(exact), std::move(local_rel), false});
    }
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
        } else if (_stricmp(k.c_str(), "parent") == 0 && !v.empty()) {
            const std::string pid = Utf8ToStrTrim(v);
            if (!pid.empty()) e.parent_id = CoreFor(pid) ? CoreFor(pid)->id : pid;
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
        } else if (_stricmp(k.c_str(), "vfs_when_lang") == 0 && !v.empty()) {
            ParseVfsWhenLang(v, e.vfs_lang_conds);
        } else if (_stricmp(k.c_str(), "vfs_mount") == 0 && !v.empty()) {
            ParseVfsMountLine(v, e.vfs_mounts);
        } else if (_stricmp(k.c_str(), "vfs_alias") == 0 && !v.empty()) {
            ParseVfsAliasLine(v, e.vfs_aliases);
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

// Falcom's P3AStream::Open falls back language-suffixed folders (including asset/dx11/image_*) to their base folder.
#include "mod_vfs.inc"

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

struct DisplayModItem {
    size_t  index = 0;
    int     depth = 0;
    bool    is_last_child = false;
    uint8_t ancestor_has_next = 0;
};

// Groups child MODs (parent=<id>) immediately underneath their parent in existing priority order.
// Safe against missing parents, self-references, and cycles; preserves VFS priority untouched.
std::vector<DisplayModItem> BuildModDisplayTree(const std::vector<ModEntry>& mods) {
    const size_t n = mods.size();
    std::vector<DisplayModItem> out;
    out.reserve(n);
    if (n == 0) return out;

    std::unordered_map<std::string, size_t> id_map;
    id_map.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        id_map[ToLowerAscii(mods[i].id)] = i;
    }

    std::vector<int> parent_of(n, -1);
    for (size_t i = 0; i < n; ++i) {
        if (mods[i].parent_id.empty()) continue;
        auto it = id_map.find(ToLowerAscii(mods[i].parent_id));
        if (it == id_map.end() || it->second == i) continue;
        parent_of[i] = static_cast<int>(it->second);
    }
    // Break any parent cycle by detaching the back-edge node to root.
    for (size_t i = 0; i < n; ++i) {
        int cur = parent_of[i];
        int steps = 0;
        while (cur >= 0 && steps <= static_cast<int>(n)) {
            if (cur == static_cast<int>(i)) {
                parent_of[i] = -1;
                break;
            }
            cur = parent_of[static_cast<size_t>(cur)];
            ++steps;
        }
    }

    std::vector<std::vector<size_t>> children(n);
    std::vector<size_t> roots;
    roots.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        if (parent_of[i] < 0) roots.push_back(i);
        else children[static_cast<size_t>(parent_of[i])].push_back(i);
    }

    auto emit = [&](auto&& self, size_t idx, int depth, bool is_last, uint8_t anc_mask) -> void {
        out.push_back({idx, depth, is_last, anc_mask});
        const auto& kids = children[idx];
        for (size_t k = 0; k < kids.size(); ++k) {
            const bool kid_last = (k + 1 == kids.size());
            uint8_t next_mask = anc_mask;
            if (depth > 0 && depth <= 7 && !is_last) {
                next_mask |= static_cast<uint8_t>(1u << (depth - 1));
            }
            self(self, kids[k], depth < 3 ? depth + 1 : 3, kid_last, next_mask);
        }
    };
    for (size_t r : roots) {
        emit(emit, r, 0, true, 0u);
    }
    return out;
}

std::string FormatTreePrefixUtf8(const DisplayModItem& item) {
    if (item.depth <= 0) return {};
    std::string pfx = "  ";
    for (int d = 0; d < item.depth - 1; ++d) {
        pfx += (item.ancestor_has_next & (1u << d)) ? "\xE2\x94\x82  " : "   ";
    }
    pfx += item.is_last_child ? "\xE2\x94\x94\xE2\x94\x80 " : "\xE2\x94\x9C\xE2\x94\x80 ";
    return pfx;
}

#include "mod_overlay.inc"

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
        g_vfs_scoped_snap.reset();
        g_vfs_index_count.store(0, std::memory_order_release);
        g_vfs_scoped_count.store(0, std::memory_order_release);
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
