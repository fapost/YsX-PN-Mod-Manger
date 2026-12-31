#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ysx_mod_plugin.h"
#include "ysx_plugin_util.h"
#include "ysx_ui_service.h"
#include "ysx_camera_service.h"
#include "ysx_camera_arbiter.h"
#include "ysx_overlay_quad.h"
#include "ysx_patch_transaction.h"
#include "icon_uv_fix.h"
#include "dxbc_occlusion.h"

#include <windows.h>
#include <Xinput.h>
#pragma comment(lib,"xinput9_1_0.lib")
#include "ysx_item_image.h"
#include "ysx_media_service.h"
#include <map>
#include <filesystem>
#include <fstream>
#include <wincodec.h>
#include <wrl/client.h>
#pragma comment(lib,"windowscodecs.lib")
#pragma comment(lib,"ole32.lib")
#include <d3d11.h>
#include <dxgi.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <memory>
#include <condition_variable>
#include <chrono>
#include <string>
#include <vector>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

struct YsXUiSurface {
    int width = 0;
    int height = 0;
    ID3D11Device* dev = nullptr;
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    HDC mem_dc = nullptr;
    HBITMAP dib = nullptr;
    HGDIOBJ old_bmp = nullptr;
    uint32_t* bits = nullptr;
};

namespace {

const YsXModHostAPI* g_api = nullptr;

void LogInfo(const char* code, const char* msg) {
    if (g_api && g_api->log_info) g_api->log_info("CORE_UI", code, msg);
}

void LogWarn(const char* code, const char* msg) {
    if (g_api && g_api->log_warn) g_api->log_warn("CORE_UI", code, msg);
}

// ============================================================================
// Part 1: Native Item Menu "MOD" Tab Registry
// ============================================================================

constexpr uint32_t kTabIdConsumables = 0x2B2Au;
constexpr uint32_t kTabIdDlc         = 0x2B2Eu;
constexpr uint32_t kTabIdMod         = 0x2B2Fu;
constexpr int32_t  kModTabIndex      = 5;
constexpr uint32_t kModItemIdBase    = 0x90000001u;

struct GameDynArray {
    void*    data;
    uint64_t size;
    uint64_t cap;
};

struct ModItemEntry {
    uint32_t              item_id; // MUST stay at offset 0x00 for Grid::BuildCategorized
    uint32_t              icon_id;
    int32_t               count;
    std::string           mod_id;
    std::string           category;
    std::string           name;
    std::string           subtitle;
    std::string           description;
    YsXMod_ItemConfirm_Fn on_confirm = nullptr;
    void*                 user_data  = nullptr;
    bool                  unread=false;
    bool                  usable=true;
};

std::mutex                g_items_mtx;
std::vector<ModItemEntry> g_mod_items;
uint32_t                  g_next_item_id = kModItemIdBase;
std::atomic<uint64_t>     g_items_revision{0};
std::atomic<bool>         g_item_tab_installed{false};

using SetupTabs_Fn         = void (*)(void* text_tab, GameDynArray* tabs);
using RebuildTab_Fn        = void (*)(void* menu_item, uint8_t instant, uint8_t reset_cursor);
using UpdateDescContent_Fn = void (*)(void* menu_item);
using OnConfirm_Fn         = void (*)(void* menu_item);
using GridDestroy_Fn       = void (*)(void* grid);
using GridBuildCat_Fn      = void (*)(void* grid, GameDynArray* cat_names, GameDynArray* cat_items_2d, GameDynArray* extra);
using GridResetScroll_Fn   = void (*)(void* grid, float x, float y);
using GridScrollToSel_Fn   = void (*)(void* grid, uint8_t dir, float anim);
using GridUpdateCursor_Fn  = void (*)(void* grid, float anim);
using UpdateDesc_Fn        = void (*)(void* menu_item);
using SelectTab_Fn         = void (*)(void* text_tab, int32_t tab_index, float anim_time);
using SetUiText_Fn         = void (*)(void* text_node, const char* utf8_text);
using SetUiNumber_Fn       = void (*)(void* num_node, int32_t value);
using RefreshIcon_Fn       = void (*)(void* icon_node);
using GameAlloc_Fn         = void* (*)(size_t size);

SetupTabs_Fn         g_orig_setup_tabs       = nullptr;
RebuildTab_Fn        g_orig_rebuild_tab      = nullptr;
UpdateDescContent_Fn g_orig_update_desc_text = nullptr;
OnConfirm_Fn         g_orig_on_confirm       = nullptr;
GridDestroy_Fn       g_fn_grid_destroy       = nullptr;
GridBuildCat_Fn      g_fn_grid_build_cat     = nullptr;
GridResetScroll_Fn   g_fn_grid_reset_scroll  = nullptr;
GridScrollToSel_Fn   g_fn_grid_scroll_to_sel = nullptr;
GridUpdateCursor_Fn  g_fn_grid_update_cursor = nullptr;
UpdateDesc_Fn        g_fn_update_desc        = nullptr;
SelectTab_Fn         g_fn_select_tab         = nullptr;
SetUiText_Fn         g_fn_set_ui_text        = nullptr;
SetUiNumber_Fn       g_fn_set_ui_number      = nullptr;
RefreshIcon_Fn       g_fn_refresh_icon       = nullptr;
GameAlloc_Fn         g_fn_game_alloc         = nullptr;
uintptr_t            g_icon_mgr_global_ptr   = 0;

uintptr_t ResolveRel32Target(uintptr_t call_instr_addr) {
    int32_t disp = 0;
    std::memcpy(&disp, reinterpret_cast<const void*>(call_instr_addr + 1), sizeof(disp));
    return static_cast<uintptr_t>(static_cast<int64_t>(call_instr_addr + 5) + disp);
}

uintptr_t ResolveRipMemTarget(uintptr_t instr_addr, size_t disp_offset, size_t instr_len) {
    int32_t disp = 0;
    std::memcpy(&disp, reinterpret_cast<const void*>(instr_addr + disp_offset), sizeof(disp));
    return static_cast<uintptr_t>(static_cast<int64_t>(instr_addr + instr_len) + disp);
}


bool StageNearDetour(ysx_patch::PatchTransaction& tx, const char* name,
                     uintptr_t target, size_t stolen_len, void* hook_fn, void** out_orig) {
    return ysx_util::StageNearDetour(g_api, tx, name, target, stolen_len, hook_fn, out_orig);
}

void SetNodeHidden(void* node, bool hidden) {
    if (!node) return;
    auto* flags = reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(node) + 0xBC);
    if (hidden) *flags |= 1u;
    else *flags &= ~1u;
}

void ApplyItemIconAndCount(void* slot, const ModItemEntry& item) {
    if (!slot) return;
    auto* sp = reinterpret_cast<uint8_t*>(slot);

    void* icon_node = *reinterpret_cast<void**>(sp + 0x18);
    if (icon_node && g_fn_refresh_icon) {
        auto* ip = reinterpret_cast<uint8_t*>(icon_node);
        uint32_t resolved_icon = item.icon_id;
        if (*reinterpret_cast<uint8_t*>(ip + 0x489) != 0 && g_icon_mgr_global_ptr) {
            void* mgr_root = *reinterpret_cast<void**>(g_icon_mgr_global_ptr);
            if (mgr_root) {
                void* icon_mapper = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(mgr_root) + 0x698);
                if (icon_mapper) {
                    using MapIcon_Fn = uint32_t (*)(void*, uint32_t);
                    auto** vtbl = *reinterpret_cast<void***>(icon_mapper);
                    if (vtbl && vtbl[2]) {
                        resolved_icon = reinterpret_cast<MapIcon_Fn>(vtbl[2])(icon_mapper, item.icon_id);
                    }
                }
            }
        }
        *reinterpret_cast<uint32_t*>(ip + 0x470) = resolved_icon;
        g_fn_refresh_icon(icon_node);
    }

    void* unequip_node = *reinterpret_cast<void**>(sp + 0x20);
    void* total_node   = *reinterpret_cast<void**>(sp + 0x28);
    void* slash_node   = *reinterpret_cast<void**>(sp + 0x30);
    void* blackout     = *reinterpret_cast<void**>(sp + 0x40);
    void* equip_mark   = *reinterpret_cast<void**>(sp + 0x48);
    void* new_mark     = *reinterpret_cast<void**>(sp + 0x50);

    SetNodeHidden(unequip_node, true);
    SetNodeHidden(slash_node, true);
    SetNodeHidden(blackout, true);
    SetNodeHidden(equip_mark, true);
    SetNodeHidden(new_mark, !item.unread);

    if (total_node) {
        if (item.count >= 0 && g_fn_set_ui_number) {
            SetNodeHidden(total_node, false);
            g_fn_set_ui_number(total_node, item.count);
            if (unequip_node) {
                auto* src = reinterpret_cast<uint8_t*>(unequip_node);
                auto* dst = reinterpret_cast<uint8_t*>(total_node);
                std::memcpy(dst + 0x10C, src + 0x10C, 12);
                std::memcpy(dst + 0xEC,  src + 0x10C, 12);
                std::memcpy(dst + 0xFC,  src + 0x10C, 12);
                std::memset(dst + 0x11C, 0, 12);
                const float one = 1.0f;
                for (size_t off : {0x174, 0x178, 0x17C, 0x184, 0x188, 0x18C, 0x194, 0x198, 0x19C}) {
                    *reinterpret_cast<float*>(dst + off) = one;
                }
                std::memset(dst + 0x1A4, 0, 12);
            }
        } else {
            SetNodeHidden(total_node, true);
        }
    }
}

void PopulateEntryFromDesc(ModItemEntry& dst, const YsXModItemDesc& desc) {
    dst.mod_id      = desc.mod_id ? desc.mod_id : "";
    dst.icon_id     = desc.icon_id;
    dst.count       = desc.count;
    dst.category    = (desc.category_utf8 && desc.category_utf8[0]) ? desc.category_utf8 : "MOD";
    dst.name        = desc.name_utf8 ? desc.name_utf8 : "";
    dst.subtitle    = desc.subtitle_utf8 ? desc.subtitle_utf8 : "";
    dst.description = desc.description_utf8 ? desc.description_utf8 : "";
    dst.on_confirm  = desc.on_confirm;
    if (!dst.on_confirm) dst.usable = false;
    dst.user_data   = desc.user_data;
}

int Svc_SetItemNew(const char* owner,uint32_t id,int unread) {
    if (!owner || !*owner || id<kModItemIdBase) return 0;
    std::lock_guard<std::mutex> lk(g_items_mtx);
    for (auto& entry:g_mod_items) {
        if (entry.item_id!=id || _stricmp(entry.mod_id.c_str(),owner)) continue;
        if (entry.unread!=(unread!=0)) {
            entry.unread=unread!=0;
            g_items_revision.fetch_add(1,std::memory_order_release);
        }
        return 1;
    }
    return 0;
}

bool AnyNewModItem() {
    std::lock_guard<std::mutex> lk(g_items_mtx);
    return std::any_of(g_mod_items.begin(),g_mod_items.end(),
                       [](const ModItemEntry& entry){return entry.unread;});
}

void UpdateModNewMark(void* tab) {
    if (!tab) return;
    const auto& marks=*reinterpret_cast<const GameDynArray*>(static_cast<uint8_t*>(tab)+0x70);
    if (!marks.data || marks.size!=kModTabIndex+1 || marks.cap<marks.size) return;
    SetNodeHidden(static_cast<void**>(marks.data)[0],!AnyNewModItem());
}

using RefreshItemNew_Fn = void (*)(void*);
RefreshItemNew_Fn g_orig_refresh_item_new = nullptr;

void __fastcall Hook_MenuItem_RefreshNew(void* menu_item) {
    g_orig_refresh_item_new(menu_item);
    // Native refresh just rewrote slots 0..4. SetupTabs stores the templates
    // right-to-left, so appending MOD puts it in slot 0. Leave the pointers
    // in place: SelectTab animates each NewMark with its own parent.
    auto* tab = *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(menu_item) + 0x70);
    if (!tab) return;
    const auto& marks = *reinterpret_cast<const GameDynArray*>(tab + 0x70);
    constexpr size_t n = kModTabIndex + 1;
    if (!marks.data || marks.size != n || marks.cap < n) return;
    auto** nodes = static_cast<uint8_t**>(marks.data);
    for (size_t i = 0; i < n; ++i) {
        if (!nodes[i]) return;
        for (size_t j = 0; j < i; ++j) if (nodes[i] == nodes[j]) return;
    }
    auto flags = [nodes](size_t i) -> uint32_t& {
        return *reinterpret_cast<uint32_t*>(nodes[i] + 0xBC);
    };
    constexpr uint32_t hidden = 1;
    for (size_t i = n - 1; i > 0; --i)
        flags(i) = (flags(i) & ~hidden) | (flags(i - 1) & hidden);
    UpdateModNewMark(tab);
}

void __fastcall Hook_MenuItem_SetupTabs(void* text_tab, GameDynArray* orig_tabs, void* menu_item) {
    if (!orig_tabs || !orig_tabs->data || orig_tabs->size == 0 || orig_tabs->size > 12) {
        g_orig_setup_tabs(text_tab, orig_tabs);
        return;
    }

    const char* ext_ptrs[16]{};
    auto* src = reinterpret_cast<const char**>(orig_tabs->data);
    for (uint64_t i = 0; i < orig_tabs->size; ++i) ext_ptrs[i] = src[i];
    ext_ptrs[orig_tabs->size] = "MOD";

    GameDynArray ext_tabs{ext_ptrs, orig_tabs->size + 1, 16};
    g_orig_setup_tabs(text_tab, &ext_tabs);
    if (orig_tabs->size==kModTabIndex) UpdateModNewMark(text_tab);

    // Leave the native anchor shared by category labels and NEW indicators alone.
    // Re-entering the menu must never accumulate a per-setup translation.
    (void)menu_item;

}

void __fastcall Hook_MenuItem_RebuildTabContent(void* menu_item, uint8_t instant, uint8_t reset_cursor) {
    auto* mp = reinterpret_cast<uint8_t*>(menu_item);
    if (*reinterpret_cast<uint32_t*>(mp + 0x338) != kTabIdMod) {
        g_orig_rebuild_tab(menu_item, instant, reset_cursor);
        return;
    }

    const uint32_t prev_selected_item_id = *reinterpret_cast<uint32_t*>(mp + 0x320);

    void* old_grid = *reinterpret_cast<void**>(mp + 0x330);
    if (old_grid && g_fn_grid_destroy) {
        g_fn_grid_destroy(old_grid);
        *reinterpret_cast<void**>(mp + 0x330) = nullptr;
    }

    std::vector<ModItemEntry> items_copy;
    {
        std::lock_guard<std::mutex> lk(g_items_mtx);
        items_copy = g_mod_items;
    }

    if (items_copy.empty()) {
        *reinterpret_cast<uint32_t*>(mp + 0x320) = 0;
        SetNodeHidden(*reinterpret_cast<void**>(mp + 0x128), false);
        SetNodeHidden(*reinterpret_cast<void**>(mp + 0x100), true);
        SetNodeHidden(*reinterpret_cast<void**>(mp + 0x108), true);
        SetNodeHidden(*reinterpret_cast<void**>(mp + 0x110), true);
        SetNodeHidden(*reinterpret_cast<void**>(mp + 0x118), true);
    } else {
        std::vector<std::string> cat_order;
        std::vector<std::vector<ModItemEntry*>> cat_groups;
        for (auto& it : items_copy) {
            size_t found = cat_order.size();
            for (size_t c = 0; c < cat_order.size(); ++c) {
                if (cat_order[c] == it.category) { found = c; break; }
            }
            if (found == cat_order.size()) {
                cat_order.push_back(it.category);
                cat_groups.emplace_back();
            }
            cat_groups[found].push_back(&it);
        }

        SetNodeHidden(*reinterpret_cast<void**>(mp + 0x100), false);
        SetNodeHidden(*reinterpret_cast<void**>(mp + 0x108), false);
        SetNodeHidden(*reinterpret_cast<void**>(mp + 0x128), true);

        void* grid = g_fn_game_alloc(0x78);
        if (grid) {
            std::memset(grid, 0, 0x78);
            auto* gp = reinterpret_cast<uint8_t*>(grid);
            *reinterpret_cast<int32_t*>(gp + 0x70) = -1;
            *reinterpret_cast<void**>(gp + 0x00) = *reinterpret_cast<void**>(mp + 0xE8);
            *reinterpret_cast<void**>(gp + 0x08) = *reinterpret_cast<void**>(mp + 0xF0);
            *reinterpret_cast<void**>(gp + 0x10) = *reinterpret_cast<void**>(mp + 0xF8);
            *reinterpret_cast<void**>(gp + 0x18) = *reinterpret_cast<void**>(mp + 0x100);
            *reinterpret_cast<void**>(gp + 0x20) = *reinterpret_cast<void**>(mp + 0x108);
            *reinterpret_cast<void**>(gp + 0x28) = *reinterpret_cast<void**>(mp + 0x110);
            *reinterpret_cast<void**>(gp + 0x30) = *reinterpret_cast<void**>(mp + 0x118);
            *reinterpret_cast<void**>(mp + 0x330) = grid;

            std::vector<const char*> cat_name_ptrs;
            cat_name_ptrs.reserve(cat_order.size());
            for (const auto& s : cat_order) cat_name_ptrs.push_back(s.c_str());

            std::vector<GameDynArray> inner_arrays(cat_groups.size());
            for (size_t c = 0; c < cat_groups.size(); ++c) {
                inner_arrays[c] = {cat_groups[c].data(), cat_groups[c].size(), cat_groups[c].size()};
            }

            GameDynArray dyn_cat_names{cat_name_ptrs.data(), cat_name_ptrs.size(), cat_name_ptrs.size()};
            GameDynArray dyn_cat_items{inner_arrays.data(), inner_arrays.size(), inner_arrays.size()};
            g_fn_grid_build_cat(grid, &dyn_cat_names, &dyn_cat_items, nullptr);

            auto* groups_arr = *reinterpret_cast<GameDynArray**>(gp + 0x50);
            const uint64_t group_cnt = *reinterpret_cast<uint64_t*>(gp + 0x58);
            if (groups_arr) {
                for (uint64_t c = 0; c < group_cnt && c < cat_groups.size(); ++c) {
                    auto** slots = reinterpret_cast<void**>(groups_arr[c].data);
                    const uint64_t slot_cnt = groups_arr[c].size;
                    for (uint64_t i = 0; i < slot_cnt && i < cat_groups[c].size(); ++i) {
                        ApplyItemIconAndCount(slots[i], *cat_groups[c][i]);
                    }
                }
            }

            if (reset_cursor) {
                if (g_fn_grid_reset_scroll) g_fn_grid_reset_scroll(grid, 0.0f, 0.0f);
                *reinterpret_cast<uint64_t*>(gp + 0x68) = 0;
                if (g_fn_grid_update_cursor) g_fn_grid_update_cursor(grid, instant ? 0.0f : 0.2f);
            } else {
                int32_t sel_cat = 0, sel_item = 0;
                for (size_t c = 0; c < cat_groups.size(); ++c) {
                    for (size_t i = 0; i < cat_groups[c].size(); ++i) {
                        if (cat_groups[c][i]->item_id == prev_selected_item_id) {
                            sel_cat = static_cast<int32_t>(c);
                            sel_item = static_cast<int32_t>(i);
                            break;
                        }
                    }
                }
                *reinterpret_cast<int32_t*>(gp + 0x68) = sel_cat;
                *reinterpret_cast<int32_t*>(gp + 0x6C) = sel_item;
                if (g_fn_grid_update_cursor) g_fn_grid_update_cursor(grid, instant ? 0.0f : 0.2f);
            }
        }
    }

    if (g_fn_update_desc) g_fn_update_desc(menu_item);
    void* text_tab = *reinterpret_cast<void**>(mp + 0x70);
    if (text_tab && g_fn_select_tab) {
        g_fn_select_tab(text_tab, kModTabIndex, instant ? 0.0f : 0.2f);
        UpdateModNewMark(text_tab);
    }
    *reinterpret_cast<uint8_t*>(mp + 0x328) = 0;
}

void __fastcall Hook_MenuItem_UpdateDescContent(void* menu_item) {
    auto* mp = reinterpret_cast<uint8_t*>(menu_item);
    if (*reinterpret_cast<uint32_t*>(mp + 0x338) != kTabIdMod) {
        g_orig_update_desc_text(menu_item);
        return;
    }

    void* desc = *reinterpret_cast<void**>(mp + 0x58);
    if (!desc || !g_fn_set_ui_text) return;

    const uint32_t item_id = *reinterpret_cast<uint32_t*>(mp + 0x320);
    std::string name, subtitle, body;
    {
        std::lock_guard<std::mutex> lk(g_items_mtx);
        for (const auto& it : g_mod_items) {
            if (it.item_id == item_id) {
                name = it.name;
                subtitle = it.subtitle;
                body = it.description;
                break;
            }
        }
    }

    auto* dp = reinterpret_cast<uint8_t*>(desc);
    if (void* name_plate = *reinterpret_cast<void**>(dp + 0x58)) g_fn_set_ui_text(name_plate, name.c_str());
    if (void* text_1     = *reinterpret_cast<void**>(dp + 0x28)) g_fn_set_ui_text(text_1, subtitle.c_str());
    if (void* text_2     = *reinterpret_cast<void**>(dp + 0x30)) g_fn_set_ui_text(text_2, body.c_str());
}

int Svc_SetItemUsable(const char* owner,uint32_t id,int enabled) {
    if (!owner || !*owner) return 0;
    std::lock_guard<std::mutex> lock(g_items_mtx);
    for (auto& it:g_mod_items) {
        if (it.item_id!=id || _stricmp(owner,it.mod_id.c_str())) continue;
        if (enabled && !it.on_confirm) return 0;
        if (it.usable!=bool(enabled)) {
            it.usable=bool(enabled);
            ++g_items_revision;
        }
        return 1;
    }
    return 0;
}

// Use the native two-choice Menu used by script menu_create / add_item / open.
// The engine owns both the queued menu and its destruction after close.
namespace item_use {
using Byte=uint8_t;
template<typename T> T& at(void* p,size_t off) {
    return *reinterpret_cast<T*>(static_cast<Byte*>(p)+off);
}
struct ScriptHandler {
    const char* module="";
    const char* function="";
    Byte unused[48]{};
    Byte kind=1;
};
static_assert(offsetof(ScriptHandler,kind)==0x40 && sizeof(ScriptHandler)==72);
struct MenuApi {
    Byte** game;
    Byte* (*create)(void*,int,int,int,int,int,int,float,int,int);
    void (*add)(void*,int,ScriptHandler*,int,const char*,const char*,void*);
    void (*open)(void*,int,int,const char*);
    void (*close)(void*,bool,const char*);
} api{};
using Predicate=bool(*)(void*);
Predicate canUse{},noTarget{};
void (*input)(void*,float){};
constexpr int menuId=0x594D;
struct Pending {
    void* page;
    Byte* menu;
    uint32_t id;
    uint64_t revision;
    ULONGLONG start;
} pending{};

bool isMod(void* page){return at<uint32_t>(page,0x338)==kTabIdMod;}
bool actionable(uint32_t id) {
    std::lock_guard<std::mutex> lock(g_items_mtx);
    for(const auto& e:g_mod_items)if(e.item_id==id)return e.usable && e.on_confirm && e.count!=0;
    return false;
}
bool CanUse(void* page) {
    return isMod(page)?actionable(at<uint32_t>(page,0x320)):canUse(page);
}
bool NoTarget(void* page) {
    return isMod(page)||noTarget(page);
}
Byte* manager(){
    return api.game && *api.game ? *api.game+0x1D168 : nullptr;
}
Byte* findMenu(Byte* mgr, int wanted=menuId){
    if(!mgr)return nullptr;
    for(int off:{0,0x18}){
        const auto& list=at<GameDynArray>(mgr,off);
        auto entries=static_cast<Byte**>(list.data);
        if(!entries || list.size>list.cap)continue;
        for(size_t i=0;i<list.size;i++)
            if(entries[i] && at<int>(entries[i],0x2C8)==wanted)return entries[i];
    }
    return nullptr;
}
void begin(void* page){
    auto mgr=manager();
    if(!mgr || pending.page || findMenu(mgr) || !CanUse(page))return;
    const int layout=at<int>(mgr,0x48);
    auto menu=api.create(mgr,menuId,layout,1,0,42,1,0.f,0,5);
    if(!menu)return;
    char provider[64]{};
    if(g_api && g_api->api_version>=11 && g_api->get_active_language_provider)
        g_api->get_active_language_provider(provider,sizeof(provider));
    int lang=g_api && g_api->get_active_game_language?g_api->get_active_game_language():7;
    const bool zh=!_strnicmp(provider,"zh",2)||lang>=7||lang<0;
    ScriptHandler use{},cancel{};
    api.add(menu,0,&use,0,zh?"使用":lang==5?"使う":"Use","",nullptr);
    api.add(menu,1,&cancel,0,zh?"取消":lang==5?"キャンセル":"Cancel","",nullptr);
    auto& flags=at<unsigned>(menu,0x258);
    flags=(flags|1u)&~16u;
    api.open(menu,-1,-1,"");
    pending={page,menu,at<uint32_t>(page,0x320),g_items_revision.load(),GetTickCount64()};
    LogInfo("ITEM_USE_OPEN","Native use/cancel menu requested.");
}
void Input(void* page,float dt){
    if(!pending.page){input(page,dt);return;}
    const auto request=pending;
    auto menu=findMenu(manager());
    if(!menu || menu!=request.menu){pending={};return;}
    const auto state=at<int>(menu,0x210);
    const bool current=page==request.page && isMod(page) && at<uint32_t>(page,0x320)==request.id
        && request.revision==g_items_revision.load();
    if(current && state==2 && GetTickCount64()-request.start<60000)return;
    pending={};
    const bool accepted=current && state==3 && !(at<unsigned>(menu,0x258)&0x100)
        && at<int>(menu,0x3c)==0 && at<uint64_t>(menu,0x28)==2;
    api.close(menu,false,"");
    if(!accepted){LogInfo("ITEM_USE_CANCEL","Choice dismissed.");return;}
    YsXMod_ItemConfirm_Fn cb=nullptr;
    void* user=nullptr;
    {
        std::lock_guard<std::mutex> lock(g_items_mtx);
        if(request.revision!=g_items_revision.load())return;
        for(const auto& e:g_mod_items)if(e.item_id==request.id && e.usable && e.count!=0){
            cb=e.on_confirm;user=e.user_data;break;
        }
    }
    if(!cb)return;
    LogInfo("ITEM_USE","Use confirmed.");
    try { cb(request.id,user); }
    catch (...) { LogWarn("ITEM_CONFIRM_EXCEPTION","Item callback threw."); return; }
    if(g_items_revision.load()!=request.revision)Hook_MenuItem_RebuildTabContent(page,1,0);
}
bool bind(uintptr_t confirm){
    const auto base=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if(confirm!=base+0x59b570)return false;
    auto check=[base](uintptr_t off,std::initializer_list<Byte> expected){
        return !memcmp(reinterpret_cast<void*>(base+off),expected.begin(),expected.size());
    };
    if(!check(0x599e30,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48,0x89,0x7c,0x24,0x20}) ||
       !check(0x59d5c0,{0x40,0x53,0x48,0x83,0xec,0x20,0x81,0xb9,0x38,3,0,0,0x2e,0x2b,0,0}) ||
       !check(0x59b8b0,{0x48,0x83,0xec,0x28,0x81,0xb9,0x38,3,0,0,0x2e,0x2b,0,0}) ||
       !check(0x6da420,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18}) ||
       !check(0x6dd950,{0x44,0x89,0x4c,0x24,0x20,0x55,0x53,0x56,0x57,0x41,0x56}) ||
       !check(0x6dde30,{0x40,0x53,0x56,0x57,0x41,0x56,0x41,0x57,0x48,0x81,0xec,0xb0}) ||
       !check(0x6dec50,{0x41,0x56,0x48,0x83,0xec,0x30,0x48,0x89,0x5c,0x24,0x40}))return false;
    api={reinterpret_cast<Byte**>(base+0xd2a0e8),
         reinterpret_cast<decltype(api.create)>(base+0x6da420),
         reinterpret_cast<decltype(api.add)>(base+0x6dd950),
         reinterpret_cast<decltype(api.open)>(base+0x6dde30),
         reinterpret_cast<decltype(api.close)>(base+0x6dec50)};
    return true;
}
}
void __fastcall Hook_MenuItem_OnConfirm(void* page) {
    if(!item_use::isMod(page)){g_orig_on_confirm(page);return;}
    item_use::begin(page);
}

ysx_patch::PatchTransaction g_item_tab_tx;

// YsX PN 1.0.3 r11. A missing list or zero length takes the null selection
// path, which then reads selection->field_A0. Both existing zero tests leave
// ZF set. Route only their taken edges through the same function's JE cleanup,
// skipping the adjacent release of an unrelated temporary. No price/stock edits.
ysx_patch::PatchTransaction g_empty_shop_tx;
bool InstallEmptyShopGuard() {
    if (!g_api || !g_api->scan_text) return false;
    size_t matches = 0;
    const uintptr_t cleanup_branch = g_api->scan_text("ui_shop_empty_r11",
        "0F 84 A8 03 00 00 49 8B CE E9 9A 03 00 00 8B FE "
        "4D 8B 85 A0 05 00 00 4D 85 C0 74 24 49 8B 40 60 48 85 C0 74 1B "
        "45 8B 88 88 00 00 00 4C 3B C8 73 0F 49 C1 E1 05 49 8B 40 58 "
        "4E 8B 54 08 10 EB 03 4C 8B D6 41 39 B2 A0 00 00 00 0F 84 9B 00 00 00", &matches);
    if (!cleanup_branch || matches != 1) return false;
    const auto* cleanup = reinterpret_cast<const void*>(cleanup_branch + 0x3AE);
    constexpr uint8_t expected[] = {0x48,0x8B,0x4D,0xD7,0x48,0x85,0xC9,0x74,0x05};
    if (!ysx_patch::IsReadable(cleanup, sizeof expected) ||
        std::memcmp(cleanup, expected, sizeof expected)) return false;
    if (!g_empty_shop_tx.Begin()) return false;
    auto redirectZero = [&](const char* name, int offset) {
        auto* branch = reinterpret_cast<const uint8_t*>(cleanup_branch + offset);
        if (branch[0] != 0x74 || offset + 2 + branch[1] != 0x40) return false;
        const uint8_t delta = static_cast<uint8_t>(-offset - 2);
        return g_empty_shop_tx.StageBytes(name, cleanup_branch + offset + 1, &delta, 1);
    };
    return redirectZero("shop_missing_list", 0x1A) &&
           redirectZero("shop_empty_list", 0x23) && g_empty_shop_tx.ApplyAll();
}

// Dynamic resolution-independent UV scaling for inline message/reward icons (GetIconUvRect @ 0x7223C0).
// Vanilla TableB hardcodes 1x cell sizes (e.g. 128x128 for ui_item_icon); 2x HD atlases double the
// computed column count and sample only the top-left quarter unless cell_w/cell_h scale with texture size.
using GetIconUvRect_Fn = float* (__fastcall*)(void* mapper, float* out_rect, uint32_t atlas_id, uint32_t icon_idx);
ysx_patch::PatchTransaction g_icon_uv_tx;
GetIconUvRect_Fn g_orig_get_icon_uv_rect = nullptr;
uintptr_t g_icon_uv_app_slot = 0;
uintptr_t g_icon_uv_dx_slot = 0;

bool SehReadIconAtlasDims(uintptr_t app_slot, uintptr_t dx_slot, uint32_t atlas_id,
                          uint32_t* out_w, uint32_t* out_h) {
    if (!app_slot || !out_w || !out_h) return false;
    __try {
        const auto* app = *reinterpret_cast<const uint8_t* const*>(app_slot);
        if (!app) return false;
        const auto* ui_mgr = *reinterpret_cast<const uint8_t* const*>(app + 0x3F8);
        if (!ui_mgr) return false;
        const auto* head = *reinterpret_cast<const uint8_t* const*>(ui_mgr + 0x688);
        const uint8_t* tex = nullptr;
        if (const uint8_t* node = ysx_util::FindMsvcRbTreeNode(head, atlas_id, 0x20)) {
            tex = *reinterpret_cast<const uint8_t* const*>(node + 0x28);
        }
        if (!tex && dx_slot) {
            const auto* dx_mgr = *reinterpret_cast<const uint8_t* const*>(dx_slot);
            if (dx_mgr) tex = *reinterpret_cast<const uint8_t* const*>(dx_mgr + 0xEA6D8);
        }
        if (!tex) return false;
        *out_w = *reinterpret_cast<const uint32_t*>(tex + 0x1C);
        *out_h = *reinterpret_cast<const uint32_t*>(tex + 0x20);
        return (*out_w > 0u && *out_h > 0u);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

float* __fastcall Hook_GetIconUvRect(void* mapper, float* out_rect, uint32_t atlas_id, uint32_t icon_idx) {
    float* ret = g_orig_get_icon_uv_rect(mapper, out_rect, atlas_id, icon_idx);
    if (ret && atlas_id < 7u && ret[2] > 0.0f && ret[3] > 0.0f) {
        uint32_t tex_w = 0, tex_h = 0;
        if (SehReadIconAtlasDims(g_icon_uv_app_slot, g_icon_uv_dx_slot, atlas_id, &tex_w, &tex_h)) {
            ysx_icon_uv::RescaleIconUvRect(atlas_id, tex_w, tex_h, ret);
        }
    }
    return ret;
}

bool InstallIconUvScaleHook() {
    if (!g_api || !g_api->scan_text || !g_api->alloc_near_exec) return false;
    size_t matches = 0;
    const uintptr_t fn = g_api->scan_text(
        "ui_get_icon_uv_rect",
        "4C 8B DC 49 89 5B 08 49 89 6B 18 49 89 73 20 57 48 81 EC 80 00 00 00 41 8B D9 41 8B",
        &matches);
    if (!fn || matches != 1) return false;
    const auto* p_app = reinterpret_cast<const uint8_t*>(fn + 0x169);
    const auto* p_dx  = reinterpret_cast<const uint8_t*>(fn + 0x1BD);
    if (p_app[0] != 0x48 || p_app[1] != 0x8B || p_app[2] != 0x05 ||
        p_dx[0]  != 0x48 || p_dx[1]  != 0x8B || p_dx[2]  != 0x05) {
        return false;
    }
    g_icon_uv_app_slot = ResolveRipMemTarget(fn + 0x169, 3, 7);
    g_icon_uv_dx_slot  = ResolveRipMemTarget(fn + 0x1BD, 3, 7);
    if (!g_icon_uv_tx.Begin()) return false;
    if (!StageNearDetour(g_icon_uv_tx, "get_icon_uv_rect", fn, 15,
                         reinterpret_cast<void*>(&Hook_GetIconUvRect),
                         reinterpret_cast<void**>(&g_orig_get_icon_uv_rect))) {
        return false;
    }
    return g_icon_uv_tx.ApplyAll();
}

bool InstallModItemTabHooks() {
    if (g_item_tab_installed.load(std::memory_order_acquire)) return true;
    if (!g_api || !g_api->scan_text || !g_api->alloc_near_exec) return false;

    size_t mc = 0;
    const uintptr_t setup_addr = g_api->scan_text(
        "menu_item_setup_tabs_call",
        "48 8D 55 E0 48 8B 4E 70 E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 81 C1 58 45 02 00", &mc);
    const uintptr_t q_wrap_addr = g_api->scan_text(
        "menu_item_tab_wrap_q",
        "8B 87 38 03 00 00 3D 2A 2B 00 00 75 47 C7 87 38 03 00 00 2E 2B 00 00", &mc);
    const uintptr_t e_wrap_addr = g_api->scan_text(
        "menu_item_tab_wrap_e",
        "8B 87 38 03 00 00 3D 2E 2B 00 00 75 0F C7 87 38 03 00 00 2A 2B 00 00", &mc);
    const uintptr_t refresh_new = g_api->scan_text(
        "menu_item_refresh_new",
        "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 48 83 EC 50 48 8B E9 0F 57 C0 0F 11 44 24 20 B9 05 00 00 00", &mc);
    const uintptr_t desc_addr = g_api->scan_text(
        "menu_item_update_desc_text",
        "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 48 83 EC 40 48 8B F1 8B 91 20 03 00 00", &mc);
    const uintptr_t confirm_addr = g_api->scan_text(
        "menu_item_on_confirm",
        "40 55 48 83 EC 60 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 44 24 48 48 8B E9 B9 31 75 00 00", &mc);
    const uintptr_t dlc_slot_addr = g_api->scan_text(
        "menu_item_dlc_slot_icon",
        "48 8B 79 18 8D 82 54 D9 FF FF 89 51 58 8B F2 48 8B D9 83 F8 63 77 1A 80 BF 89 04 00 00 00 C7 87 70 04 00 00 86 01 00 00", &mc);

    if (!refresh_new || !setup_addr || !q_wrap_addr || !e_wrap_addr || !desc_addr || !confirm_addr || !dlc_slot_addr) {
        LogWarn("AOB_FAIL", "One or more MenuItem AOB signatures did not match uniquely; MOD tab disabled.");
        return false;
    }

    // Require the same five-slot visibility loop as the supported game build.
    static constexpr uint8_t visibility_tail[] = {
        0x89,0x82,0xBC,0,0,0, 0xFF,0xC3, 0x83,0xFB,5, 0x72,0xCA
    };
    if (std::memcmp(reinterpret_cast<const void*>(refresh_new + 0x1F9),
                    visibility_tail, sizeof(visibility_tail)) != 0) {
        LogWarn("ITEM_NEW_LAYOUT", "Unexpected NEW visibility loop. Keeping native tabs.");
        return false;
    }
    if (*reinterpret_cast<const uint8_t*>(q_wrap_addr + 0x4A) != 0xE8) return false;
    const uintptr_t rb = ResolveRel32Target(q_wrap_addr + 0x4A);
    static const uint8_t kExpectedRebuildPrologue[15] = {
        0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x70, 0x18, 0x48, 0x89, 0x78, 0x20
    };
    if (std::memcmp(reinterpret_cast<const void*>(rb), kExpectedRebuildPrologue, sizeof(kExpectedRebuildPrologue)) != 0) {
        return false;
    }

    const uintptr_t setup_call_addr = setup_addr + 8;
    g_orig_setup_tabs = reinterpret_cast<SetupTabs_Fn>(ResolveRel32Target(setup_call_addr));

    if (*reinterpret_cast<const uint8_t*>(rb + 0x0062) != 0xE8 ||
        *reinterpret_cast<const uint8_t*>(rb + 0x0220) != 0xE8 ||
        *reinterpret_cast<const uint8_t*>(rb + 0x032C) != 0xE8 ||
        *reinterpret_cast<const uint8_t*>(rb + 0x039B) != 0xE8 ||
        *reinterpret_cast<const uint8_t*>(rb + 0x03A6) != 0xE8 ||
        *reinterpret_cast<const uint8_t*>(rb + 0x0B32) != 0xE8 ||
        *reinterpret_cast<const uint8_t*>(rb + 0x0D00) != 0xE8 ||
        *reinterpret_cast<const uint8_t*>(rb + 0x0D28) != 0xE8) {
        return false;
    }

    g_fn_grid_destroy       = reinterpret_cast<GridDestroy_Fn>(ResolveRel32Target(rb + 0x0062));
    g_fn_game_alloc         = reinterpret_cast<GameAlloc_Fn>(ResolveRel32Target(rb + 0x0220));
    g_fn_grid_reset_scroll  = reinterpret_cast<GridResetScroll_Fn>(ResolveRel32Target(rb + 0x032C));
    g_fn_grid_scroll_to_sel = reinterpret_cast<GridScrollToSel_Fn>(ResolveRel32Target(rb + 0x039B));
    g_fn_grid_update_cursor = reinterpret_cast<GridUpdateCursor_Fn>(ResolveRel32Target(rb + 0x03A6));
    g_fn_grid_build_cat     = reinterpret_cast<GridBuildCat_Fn>(ResolveRel32Target(rb + 0x0B32));
    g_fn_update_desc        = reinterpret_cast<UpdateDesc_Fn>(ResolveRel32Target(rb + 0x0D00));
    g_fn_select_tab         = reinterpret_cast<SelectTab_Fn>(ResolveRel32Target(rb + 0x0D28));

    if (*reinterpret_cast<const uint8_t*>(desc_addr + 0x36) != 0xE8) return false;
    g_fn_set_ui_text = reinterpret_cast<SetUiText_Fn>(ResolveRel32Target(desc_addr + 0x36));

    if (*reinterpret_cast<const uint8_t*>(dlc_slot_addr + 0x49) != 0x48 ||
        *reinterpret_cast<const uint8_t*>(dlc_slot_addr + 0x4A) != 0x8B ||
        *reinterpret_cast<const uint8_t*>(dlc_slot_addr + 0x4B) != 0x05 ||
        *reinterpret_cast<const uint8_t*>(dlc_slot_addr + 0x66) != 0xE8 ||
        *reinterpret_cast<const uint8_t*>(dlc_slot_addr + 0x8F) != 0xE8) {
        return false;
    }
    g_icon_mgr_global_ptr = ResolveRipMemTarget(dlc_slot_addr + 0x49, 3, 7);
    g_fn_refresh_icon     = reinterpret_cast<RefreshIcon_Fn>(ResolveRel32Target(dlc_slot_addr + 0x66));
    g_fn_set_ui_number    = reinterpret_cast<SetUiNumber_Fn>(ResolveRel32Target(dlc_slot_addr + 0x8F));

    uint8_t* setup_stub = reinterpret_cast<uint8_t*>(g_api->alloc_near_exec(setup_call_addr, 32));
    if (!setup_stub) return false;
    setup_stub[0] = 0x4C; setup_stub[1] = 0x8B; setup_stub[2] = 0xC6;
    setup_stub[3] = 0x48; setup_stub[4] = 0xB8;
    const uint64_t hk_setup_addr = reinterpret_cast<uint64_t>(&Hook_MenuItem_SetupTabs);
    std::memcpy(setup_stub + 5, &hk_setup_addr, sizeof(hk_setup_addr));
    setup_stub[13] = 0xFF; setup_stub[14] = 0xE0;
    ysx_patch::TightenExecPage(setup_stub, 32);

    if (!g_item_tab_tx.Begin()) return false;

    const int64_t setup_rel = reinterpret_cast<int64_t>(setup_stub) - static_cast<int64_t>(setup_call_addr + 5);
    if (setup_rel < INT32_MIN || setup_rel > INT32_MAX) return false;
    uint8_t call_patch[5];
    call_patch[0] = 0xE8;
    const int32_t setup_rel32 = static_cast<int32_t>(setup_rel);
    std::memcpy(call_patch + 1, &setup_rel32, sizeof(setup_rel32));

    const uint32_t new_max_tab = kTabIdMod;
    if (!g_item_tab_tx.StageBytes("setup_tabs_call", setup_call_addr, call_patch, 5) ||
        !g_item_tab_tx.StageBytes("q_wrap_max_tab", q_wrap_addr + 19, reinterpret_cast<const uint8_t*>(&new_max_tab), sizeof(new_max_tab)) ||
        !g_item_tab_tx.StageBytes("e_wrap_max_tab", e_wrap_addr + 7,  reinterpret_cast<const uint8_t*>(&new_max_tab), sizeof(new_max_tab)) ||
        !StageNearDetour(g_item_tab_tx, "rebuild_tab", rb, 15, reinterpret_cast<void*>(&Hook_MenuItem_RebuildTabContent),
                         reinterpret_cast<void**>(&g_orig_rebuild_tab)) ||
        !StageNearDetour(g_item_tab_tx, "refresh_item_new", refresh_new, 15,
                         reinterpret_cast<void*>(&Hook_MenuItem_RefreshNew),
                         reinterpret_cast<void**>(&g_orig_refresh_item_new)) ||
        !StageNearDetour(g_item_tab_tx, "update_desc", desc_addr, 15, reinterpret_cast<void*>(&Hook_MenuItem_UpdateDescContent),
                         reinterpret_cast<void**>(&g_orig_update_desc_text)) ||
        !item_use::bind(confirm_addr) ||
        !StageNearDetour(g_item_tab_tx,"item_can_use",confirm_addr+0x2050,6,
                         reinterpret_cast<void*>(&item_use::CanUse),reinterpret_cast<void**>(&item_use::canUse)) ||
        !StageNearDetour(g_item_tab_tx,"item_no_target",confirm_addr+0x340,14,
                         reinterpret_cast<void*>(&item_use::NoTarget),reinterpret_cast<void**>(&item_use::noTarget)) ||
        !StageNearDetour(g_item_tab_tx,"item_use_input",confirm_addr-0x1740,15,
                         reinterpret_cast<void*>(&item_use::Input),reinterpret_cast<void**>(&item_use::input)) ||
        !StageNearDetour(g_item_tab_tx, "on_confirm", confirm_addr, 6, reinterpret_cast<void*>(&Hook_MenuItem_OnConfirm),
                         reinterpret_cast<void**>(&g_orig_on_confirm))) {
        LogWarn("ITEM_TAB_STAGE_FAIL", "Failed to stage MenuItem MOD tab patches (0 bytes modified).");
        return false;
    }

    if (!g_item_tab_tx.ApplyAll()) {
        LogWarn("ITEM_TAB_APPLY_FAIL", g_item_tab_tx.RollbackFailed() ? "Rollback incomplete. Restart required." : "MenuItem transaction rejected or restored.");
        return false;
    }

    g_item_tab_installed.store(true, std::memory_order_release);
    LogInfo("ITEM_TAB_OK", "Installed native Item Menu MOD tab hooks atomically (6 tabs, native TabAnchor, NEW remap).");
    return true;
}

int Svc_IsModItemTabAvailable() {
    return g_item_tab_installed.load(std::memory_order_acquire) ? 1 : 0;
}

uint32_t Svc_RegisterModItem(const YsXModItemDesc* desc) {
    if (!g_item_tab_installed.load(std::memory_order_acquire)) return 0;
    if (!desc || desc->struct_size < sizeof(YsXModItemDesc) || !desc->mod_id || !*desc->mod_id) return 0;
    std::lock_guard<std::mutex> lk(g_items_mtx);
    if (g_next_item_id == 0xFFFFFFFFu) return 0;
    ModItemEntry entry{};
    entry.item_id = g_next_item_id++;
    PopulateEntryFromDesc(entry, *desc);
    g_mod_items.push_back(std::move(entry));
    g_items_revision.fetch_add(1, std::memory_order_release);
    return g_mod_items.back().item_id;
}

int Svc_UpdateModItem(uint32_t item_id, const YsXModItemDesc* desc) {
    if (item_id < kModItemIdBase || !desc || desc->struct_size < sizeof(YsXModItemDesc)) return 0;
    std::lock_guard<std::mutex> lk(g_items_mtx);
    for (auto& it : g_mod_items) {
        if (it.item_id == item_id) {
            if (!desc->mod_id || _stricmp(it.mod_id.c_str(), desc->mod_id)) return 0;
            ModItemEntry next{};
            next.item_id = item_id;
            next.usable = it.usable;
            next.unread = it.unread;
            PopulateEntryFromDesc(next, *desc);
            next.mod_id = it.mod_id;
            it = std::move(next);
            g_items_revision.fetch_add(1, std::memory_order_release);
            return 1;
        }
    }
    return 0;
}

int Svc_UnregisterModItem(uint32_t item_id) {
    if (item_id < kModItemIdBase) return 0;
    std::lock_guard<std::mutex> lk(g_items_mtx);
    const auto old_size = g_mod_items.size();
    g_mod_items.erase(
        std::remove_if(g_mod_items.begin(), g_mod_items.end(),
                       [item_id](const ModItemEntry& e) { return e.item_id == item_id; }),
        g_mod_items.end());
    if (g_mod_items.size() != old_size) {
        g_items_revision.fetch_add(1, std::memory_order_release);
        return 1;
    }
    return 0;
}

void Svc_UnregisterModItemsByMod(const char* mod_id) {
    if (!mod_id || !mod_id[0]) return;
    std::lock_guard<std::mutex> lk(g_items_mtx);
    const auto old_size = g_mod_items.size();
    g_mod_items.erase(
        std::remove_if(g_mod_items.begin(), g_mod_items.end(),
                       [mod_id](const ModItemEntry& e) { return _stricmp(e.mod_id.c_str(), mod_id) == 0; }),
        g_mod_items.end());
    if (g_mod_items.size() != old_size) {
        g_items_revision.fetch_add(1, std::memory_order_release);
    }
}

// ============================================================================
// Part 2: Shared D3D11 2D Overlay Surface & Z-Ordered HUD Layer Manager
// ============================================================================

#include "hud_layers.inc"

struct SharedRenderer {
    ID3D11Device* dev = nullptr;
    ysx_overlay::QuadPipeline quad{};
    ID3D11RenderTargetView* frame_rtv = nullptr;
    HDC tmp_dc = nullptr;
    HBITMAP scratch_dib = nullptr;
    HGDIOBJ scratch_old_bmp = nullptr;
    uint32_t* scratch_bits = nullptr;
    int scratch_w = 0;
    int scratch_h = 0;
    HFONT font_cache[8]{};
    int font_cache_px[8]{};
    int font_cache_next = 0;
};
SharedRenderer g_renderer;

void ReleaseScratchDib() {
    if (g_renderer.tmp_dc && g_renderer.scratch_old_bmp) {
        SelectObject(g_renderer.tmp_dc, g_renderer.scratch_old_bmp);
        g_renderer.scratch_old_bmp = nullptr;
    }
    if (g_renderer.scratch_dib) {
        DeleteObject(g_renderer.scratch_dib);
        g_renderer.scratch_dib = nullptr;
    }
    g_renderer.scratch_bits = nullptr;
    g_renderer.scratch_w = 0;
    g_renderer.scratch_h = 0;
}

bool EnsureScratchDib(int min_w, int min_h) {
    if (!g_renderer.tmp_dc) {
        g_renderer.tmp_dc = CreateCompatibleDC(nullptr);
        if (!g_renderer.tmp_dc) return false;
    }
    if (g_renderer.scratch_dib && g_renderer.scratch_bits && g_renderer.scratch_w >= min_w && g_renderer.scratch_h >= min_h) {
        return true;
    }
    const int nw = std::min(2048, std::max(min_w, std::max(256, g_renderer.scratch_w * 2)));
    const int nh = std::min(512,  std::max(min_h, std::max(64,  g_renderer.scratch_h * 2)));
    ReleaseScratchDib();
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = nw;
    bmi.bmiHeader.biHeight = -nh;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    g_renderer.scratch_dib = CreateDIBSection(g_renderer.tmp_dc, &bmi, DIB_RGB_COLORS,
                                              reinterpret_cast<void**>(&g_renderer.scratch_bits), nullptr, 0);
    if (!g_renderer.scratch_dib || !g_renderer.scratch_bits) {
        ReleaseScratchDib();
        return false;
    }
    g_renderer.scratch_old_bmp = SelectObject(g_renderer.tmp_dc, g_renderer.scratch_dib);
    g_renderer.scratch_w = nw;
    g_renderer.scratch_h = nh;
    return true;
}

void ReleaseSharedRenderer() {
    ReleaseScratchDib();
    if (g_renderer.tmp_dc) { DeleteDC(g_renderer.tmp_dc); g_renderer.tmp_dc = nullptr; }
    for (int i = 0; i < 8; ++i) {
        if (g_renderer.font_cache[i]) { DeleteObject(g_renderer.font_cache[i]); g_renderer.font_cache[i] = nullptr; }
        g_renderer.font_cache_px[i] = 0;
    }
    g_renderer.quad.Release();
    g_renderer.dev = nullptr;
    g_renderer.frame_rtv = nullptr;
}

bool EnsureSharedRenderer(ID3D11Device* dev) {
    if (g_renderer.dev != dev) {
        g_renderer.quad.Release();
        g_renderer.dev = dev;
        if (!g_renderer.quad.Init(dev, D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_BLEND_ONE)) {
            return false;
        }
    }
    return g_renderer.quad.vs && g_renderer.quad.ps && g_renderer.quad.il && g_renderer.quad.vb;
}

HFONT GetCachedFont(int font_px) {
    for (int i = 0; i < 8; ++i) {
        if (g_renderer.font_cache_px[i] == font_px && g_renderer.font_cache[i]) {
            return g_renderer.font_cache[i];
        }
    }
    HFONT font = CreateFontW(-font_px, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    if (!font) return nullptr;
    const int slot = g_renderer.font_cache_next % 8;
    if (g_renderer.font_cache[slot]) DeleteObject(g_renderer.font_cache[slot]);
    g_renderer.font_cache[slot] = font;
    g_renderer.font_cache_px[slot] = font_px;
    g_renderer.font_cache_next = (slot + 1) % 8;
    return font;
}

inline void BlendPixel(uint32_t& dst, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (a == 0) return;
    if (a == 255) {
        dst = (uint32_t(a) << 24) | (uint32_t(r) << 16) | (uint32_t(g) << 8) | uint32_t(b);
        return;
    }
    const uint32_t inv = 255 - a;
    const uint32_t dr = (dst >> 16) & 0xFF;
    const uint32_t dg = (dst >> 8) & 0xFF;
    const uint32_t db = dst & 0xFF;
    const uint32_t da = (dst >> 24) & 0xFF;
    const uint32_t out_r = std::min<uint32_t>(255, (r * a + dr * inv) / 255);
    const uint32_t out_g = std::min<uint32_t>(255, (g * a + dg * inv) / 255);
    const uint32_t out_b = std::min<uint32_t>(255, (b * a + db * inv) / 255);
    const uint32_t out_a = std::min<uint32_t>(255, a + (da * inv) / 255);
    dst = (out_a << 24) | (out_r << 16) | (out_g << 8) | out_b;
}

void ReleaseSurfaceGpu(YsXUiSurface* s) {
    if (!s) return;
    if (s->srv) { s->srv->Release(); s->srv = nullptr; }
    if (s->tex) { s->tex->Release(); s->tex = nullptr; }
    s->dev = nullptr;
}

void ReleaseSurfaceCpu(YsXUiSurface* s) {
    if (!s) return;
    if (s->mem_dc) {
        if (s->old_bmp) SelectObject(s->mem_dc, s->old_bmp);
        if (s->dib) DeleteObject(s->dib);
        DeleteDC(s->mem_dc);
        s->mem_dc = nullptr;
        s->dib = nullptr;
        s->old_bmp = nullptr;
        s->bits = nullptr;
    }
}

bool AllocSurfaceCpu(YsXUiSurface* s, int w, int h) {
    if (!s || w <= 0 || h <= 0 || w > 4096 || h > 4096) return false;
    ReleaseSurfaceCpu(s);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    s->mem_dc = CreateCompatibleDC(nullptr);
    if (!s->mem_dc) return false;
    s->dib = CreateDIBSection(s->mem_dc, &bmi, DIB_RGB_COLORS, reinterpret_cast<void**>(&s->bits), nullptr, 0);
    if (!s->dib || !s->bits) {
        ReleaseSurfaceCpu(s);
        return false;
    }
    s->old_bmp = SelectObject(s->mem_dc, s->dib);
    s->width = w;
    s->height = h;
    std::memset(s->bits, 0, static_cast<size_t>(w) * h * 4);
    return true;
}

YsXUiSurface* Svc_CreateSurface(int width, int height) {
    auto* s = new YsXUiSurface{};
    if (!AllocSurfaceCpu(s, width, height)) {
        delete s;
        return nullptr;
    }
    return s;
}

int Svc_ResizeSurface(YsXUiSurface* surface, int width, int height) {
    if (!surface || width <= 0 || height <= 0) return 0;
    if (surface->width == width && surface->height == height && surface->bits) return 1;
    ReleaseSurfaceGpu(surface);
    return AllocSurfaceCpu(surface, width, height) ? 1 : 0;
}

void Svc_DestroySurface(YsXUiSurface* surface) {
    if (!surface) return;
    ReleaseSurfaceGpu(surface);
    ReleaseSurfaceCpu(surface);
    delete surface;
}

void Svc_SurfaceClear(YsXUiSurface* surface) {
    if (!surface || !surface->bits || surface->width <= 0 || surface->height <= 0) return;
    std::memset(surface->bits, 0, static_cast<size_t>(surface->width) * surface->height * 4);
}

void Svc_SurfaceFillRect(YsXUiSurface* surface, int x, int y, int w, int h,
                         uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (!surface || !surface->bits || w <= 0 || h <= 0 || a == 0) return;
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(surface->width, x + w);
    const int y1 = std::min(surface->height, y + h);
    for (int py = y0; py < y1; ++py) {
        uint32_t* row = surface->bits + py * surface->width;
        for (int px = x0; px < x1; ++px) {
            BlendPixel(row[px], r, g, b, a);
        }
    }
}

void Svc_SurfaceDrawOutlinedText(YsXUiSurface* surface, int x, int y, int font_px,
                                 const wchar_t* text,
                                 uint8_t fr, uint8_t fg, uint8_t fb, uint8_t fa,
                                 int align_right) {
    if (!surface || !surface->bits || !text || !text[0] || fa == 0) return;

    if (!g_renderer.tmp_dc) {
        g_renderer.tmp_dc = CreateCompatibleDC(nullptr);
        if (!g_renderer.tmp_dc) return;
    }
    HDC tmp_dc = g_renderer.tmp_dc;
    HFONT font = GetCachedFont(std::max(6, font_px));
    if (!font) return;
    HGDIOBJ old_font = SelectObject(tmp_dc, font);

    SIZE sz{};
    const int len = static_cast<int>(wcslen(text));
    GetTextExtentPoint32W(tmp_dc, text, len, &sz);
    const int pad = 3;
    const int mw = sz.cx + pad * 2;
    const int mh = sz.cy + pad * 2;
    if (mw <= 0 || mh <= 0 || mw > 2048 || mh > 512 || !EnsureScratchDib(mw, mh)) {
        SelectObject(tmp_dc, old_font);
        return;
    }

    const int stride = g_renderer.scratch_w;
    uint32_t* mbits = g_renderer.scratch_bits;
    for (int row = 0; row < mh; ++row) {
        std::memset(mbits + static_cast<size_t>(row) * stride, 0, static_cast<size_t>(mw) * 4);
    }
    SetBkMode(tmp_dc, TRANSPARENT);
    SetTextColor(tmp_dc, RGB(255, 255, 255));
    TextOutW(tmp_dc, pad, pad, text, len);
    GdiFlush();

    const int draw_x = align_right ? (x - sz.cx - pad) : (x - pad);
    const int draw_y = y - pad;

    const uint8_t outline_a = static_cast<uint8_t>((int(fa) * 235) / 255);
    for (int my = 0; my < mh; ++my) {
        const int dy = draw_y + my;
        if (dy < 0 || dy >= surface->height) continue;
        for (int mx = 0; mx < mw; ++mx) {
            const int dx = draw_x + mx;
            if (dx < 0 || dx >= surface->width) continue;
            uint8_t max_cov = 0;
            for (int oy = -1; oy <= 1; ++oy) {
                const int ny = my + oy;
                if (ny < 0 || ny >= mh) continue;
                for (int ox = -1; ox <= 1; ++ox) {
                    const int nx = mx + ox;
                    if (nx < 0 || nx >= mw) continue;
                    const uint8_t cov = static_cast<uint8_t>((mbits[ny * stride + nx] >> 8) & 0xFF);
                    if (cov > max_cov) max_cov = cov;
                }
            }
            if (max_cov > 24) {
                const uint8_t a = static_cast<uint8_t>((int(max_cov) * outline_a) / 255);
                BlendPixel(surface->bits[dy * surface->width + dx], 12, 12, 16, a);
            }
        }
    }

    for (int my = 0; my < mh; ++my) {
        const int dy = draw_y + my;
        if (dy < 0 || dy >= surface->height) continue;
        for (int mx = 0; mx < mw; ++mx) {
            const int dx = draw_x + mx;
            if (dx < 0 || dx >= surface->width) continue;
            const uint8_t cov = static_cast<uint8_t>((mbits[my * stride + mx] >> 8) & 0xFF);
            if (cov > 0) {
                const uint8_t a = static_cast<uint8_t>((int(cov) * fa) / 255);
                BlendPixel(surface->bits[dy * surface->width + dx], fr, fg, fb, a);
            }
        }
    }

    SelectObject(tmp_dc, old_font);
}

int Svc_SurfacePresent(const YsXUiRenderContext* ctx, YsXUiSurface* surface,
                       float dst_left, float dst_top, float dst_right, float dst_bottom,
                       int upload_dirty) {
    if (!ctx || !surface || !surface->bits || !ctx->d3d11_device || !ctx->d3d11_context || !g_renderer.frame_rtv) {
        return 0;
    }
    auto* dev = static_cast<ID3D11Device*>(ctx->d3d11_device);
    auto* dctx = static_cast<ID3D11DeviceContext*>(ctx->d3d11_context);
    if (!EnsureSharedRenderer(dev)) return 0;

    bool force_upload = false;
    if (surface->dev != dev || !surface->tex || !surface->srv) {
        ReleaseSurfaceGpu(surface);
        if (!ysx_overlay::CreateDynamicBgraTexture(dev, surface->width, surface->height, &surface->tex, &surface->srv)) {
            return 0;
        }
        surface->dev = dev;
        force_upload = true;
    }

    if (upload_dirty || force_upload) {
        ysx_overlay::UploadBgraTexture(dctx, surface->tex, surface->bits, surface->width, surface->height);
    }

    g_renderer.quad.UpdateRectPixels(dctx, dst_left, dst_top, dst_right, dst_bottom,
                                     ctx->screen_width, ctx->screen_height);
    g_renderer.quad.Draw(dctx, g_renderer.frame_rtv, surface->srv, ctx->screen_width, ctx->screen_height);
    return 1;
}

#include "item_image.inc"
#include "save_prompt.inc"
#include "../../src/title_mods.h"
#include "ysx_word_service.h"
#include "title_mods.inc"
#include "ui_queries.inc"
#include "camera_service.inc"
void OnSharedPresent(void* swapchain_ptr, void* device_ptr, void* context_ptr, int cw, int ch) {
    if (!swapchain_ptr || !device_ptr || !context_ptr || cw <= 0 || ch <= 0) return;

    if (g_present_tid.load() == GetCurrentThreadId()) return;
    std::unique_lock<std::mutex> frame(g_frame_lock, std::try_to_lock);
    if (!frame || g_stopping) return;
    save_prompt::pump();
    ui_queries::PumpPendingAnnounces();
    auto layers = HudSnapshot();
    if (layers.empty() && GetTickCount64() >= image::until.load()) return;


    auto* sc  = static_cast<IDXGISwapChain*>(swapchain_ptr);
    auto* dev = static_cast<ID3D11Device*>(device_ptr);
    if (!EnsureSharedRenderer(dev)) {
        return;
    }

    ID3D11Texture2D* back = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) || !back) {
        return;
    }
    if (FAILED(dev->CreateRenderTargetView(back, nullptr, &rtv)) || !rtv) {
        back->Release();
        return;
    }

    int safe_w = cw;
    int safe_h = ch;
    const int w_from_h = static_cast<int>(std::lround(static_cast<double>(ch) * 16.0 / 9.0));
    const int h_from_w = static_cast<int>(std::lround(static_cast<double>(cw) * 9.0 / 16.0));
    if (w_from_h < cw) safe_w = w_from_h;
    if (h_from_w < ch) safe_h = h_from_w;

    YsXUiRenderContext rctx{};
    rctx.struct_size   = sizeof(rctx);
    rctx.screen_width  = cw;
    rctx.screen_height = ch;
    rctx.safe_left     = (cw - safe_w) / 2;
    rctx.safe_top      = (ch - safe_h) / 2;
    rctx.safe_width    = safe_w;
    rctx.safe_height   = safe_h;
    rctx.swapchain     = swapchain_ptr;
    rctx.d3d11_device  = device_ptr;
    rctx.d3d11_context = context_ptr;

    struct ReleaseFrame {
        ID3D11RenderTargetView* view;
        ID3D11Texture2D* buffer;
        ~ReleaseFrame() {
            g_present_tid.store(0, std::memory_order_release);
            g_renderer.frame_rtv = nullptr;
            view->Release();
            buffer->Release();
        }
    } release{rtv, back};
    g_renderer.frame_rtv = rtv;
    g_present_tid.store(GetCurrentThreadId(), std::memory_order_release);
    for (const auto& layer : layers) DispatchHudLayer(layer, &rctx);
    image::overlay(rctx);
}

const YsXUiServiceV1 g_ui_service = {
    sizeof(YsXUiServiceV1),
    YSX_UI_SERVICE_VERSION,
    &Svc_IsModItemTabAvailable,
    &Svc_RegisterModItem,
    &Svc_UpdateModItem,
    &Svc_UnregisterModItem,
    &Svc_UnregisterModItemsByMod,
    &Svc_RegisterHudLayer,
    &Svc_UnregisterHudLayer,
    &Svc_UnregisterHudLayersByMod,
    &Svc_CreateSurface,
    &Svc_ResizeSurface,
    &Svc_DestroySurface,
    &Svc_SurfaceClear,
    &Svc_SurfaceFillRect,
    &Svc_SurfaceDrawOutlinedText,
    &Svc_SurfacePresent,
    &Svc_SetItemNew,
    &Svc_SetItemUsable,
    nullptr, // Retired two-step prompt. Older clients use the host confirmation.
    &save_prompt::confirm,
    &ui_queries::Svc_GetScreenFadeAlpha,
    &ui_queries::Svc_GetSeaChartState,
    &ui_queries::Svc_GetGameTextName,
    &ui_queries::Svc_ShowAnnounce,
    &title_mods::registerListMenuHook,
    &title_mods::unregisterListMenuHook,
    &title_mods::unregisterListMenuHooksByMod,
    &ui_queries::Svc_OpenShopMenu,
    &ui_queries::Svc_IsMainMenuOpen,
};

} // namespace

extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api) {
    g_stopping = false;
    save_prompt::mainThread = GetCurrentThreadId();
    if (!api || api->struct_size < offsetof(YsXModHostAPI, unregister_services_by_mod)
                              + sizeof(api->unregister_services_by_mod)) return 0;
    g_api = api;

    if (api->api_version < 9u ||
        !api->mod_id || !api->unregister_services_by_mod ||
        !api->register_service) {
        LogWarn("OLD_HOST", "Core UI requires Host API >= v9 (Service Registry).");
        return 0;
    }

    if (!api->initial_enabled) {
        LogInfo("INIT_SKIP", "Core UI is disabled in mods.cfg; skipping hook installation.");
        return 1;
    }

    ui_queries::Init(api);

    const bool item_tab_ok = InstallModItemTabHooks();
    if (g_item_tab_tx.RollbackFailed()) return 0;
    if (!item_tab_ok && api->report_status) {
        api->report_status(api->mod_id, YSX_MOD_STATUS_DEGRADED, "道具MOD页签未就绪");
    }

    if (api->register_present_callback) {
        api->register_present_callback(api->mod_id, &OnSharedPresent);
    }

    const bool registered =
        api->register_service(api->mod_id, YSX_UI_SERVICE_NAME, YSX_UI_SERVICE_VERSION, &g_ui_service) &&
        api->register_service(api->mod_id, "ysx.item_image", 1, &image::service);
    const bool shop_ok = registered && InstallEmptyShopGuard();
    if (!registered || (!shop_ok && g_empty_shop_tx.RollbackFailed())) {
        if (registered) LogWarn("ROLLBACK_FAILED", "Shop restore incomplete. Restart required.");
        else LogWarn("SVC_FAIL", "Failed to register UI services.");
        api->unregister_services_by_mod(api->mod_id);
        if (api->register_present_callback) api->register_present_callback(api->mod_id, nullptr);
        if (item_tab_ok) {
            if (!g_item_tab_tx.Rollback()) LogWarn("ROLLBACK_FAILED", "MenuItem restore incomplete. Restart required.");
            g_item_tab_installed.store(false, std::memory_order_release);
        }
        return 0;
    }

    if (item_tab_ok && title_mods::install()) LogInfo("TITLE_READY", "Native title menu registered.");
    else LogWarn("TITLE_DISABLED", "Native title preview unavailable; F8 retained.");
    if (camera_core::Install(api)) {
        char cmsg[96]{};
        std::snprintf(cmsg, sizeof(cmsg), "Shared camera service (ysx.camera v1) active (caps=0x%X).",
                      camera_core::Svc_GetCapabilities());
        LogInfo("CAMERA_READY", cmsg);
    } else {
        LogWarn("CAMERA_SKIP", "Shared camera service unavailable; camera plugins fall back.");
    }
    if (shop_ok) LogInfo("SHOP_EMPTY_OK", "Empty shop selection guard active.");
    else LogWarn("SHOP_EMPTY_SKIP", "Shop guard unavailable. Native shop left unchanged.");
    if (InstallIconUvScaleHook()) LogInfo("ICON_UV_OK", "Resolution-independent HD inline icon UV scaling active.");
    else LogWarn("ICON_UV_SKIP", "Inline icon UV hook unavailable; using native 1x cell sizes.");
    LogInfo("INIT_OK", item_tab_ok
        ? "Core UI service (ysx.ui v1) ready: Item Menu MOD tab + Shared DX11 HUD Renderer."
        : "Core UI service (ysx.ui v1) ready: Shared DX11 HUD Renderer (Item Menu MOD tab unavailable).");
    return 1;
}

extern "C" __declspec(dllexport) void YsXMod_Shutdown(void) {
    if (g_api) {
        if (g_api->register_present_callback) g_api->register_present_callback(g_api->mod_id, nullptr);
        if (g_api->api_version >= 9u && g_api->unregister_services_by_mod) {
            g_api->unregister_services_by_mod(g_api->mod_id);
        }
    }
    std::lock_guard<std::mutex> frame(g_frame_lock);
    g_stopping = true;
    save_prompt::stop();
    if (g_api && g_api->register_vfs_resolver) g_api->register_vfs_resolver(g_api->mod_id, nullptr);
    title_mods::captureWheel(false);
    title_mods::clearListMenuHooks();
    camera_core::Shutdown();
    ui_queries::Shutdown();
    if (!title_mods::transaction.Rollback()) LogWarn("ROLLBACK_FAILED", "Title menu restore failed.");
    {
        std::lock_guard<std::mutex> lock(g_hud_lock);
        g_hud_layers.clear();
    }
    const bool icon_uv_restored = g_icon_uv_tx.Rollback();
    const bool shop_restored = g_empty_shop_tx.Rollback();
    if (!g_item_tab_tx.Rollback() || !shop_restored || !icon_uv_restored) LogWarn("ROLLBACK_FAILED", "UI restore incomplete. Restart required.");
    g_item_tab_installed.store(false, std::memory_order_release);
    image::shutdown();
    ReleaseSharedRenderer();
}
