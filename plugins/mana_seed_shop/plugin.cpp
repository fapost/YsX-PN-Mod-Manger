#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN

#include "seed_shop_logic.h"
#include "ysx_mod_plugin.h"
#include "ysx_patch_transaction.h"
#include "ysx_plugin_util.h"
#include "ysx_save_service.h"
#include "ysx_ui_service.h"
#include "ysx_word_service.h"

#include <windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace {

using namespace mana_seed_shop;

// Verified S1 table/function RVAs.
constexpr uintptr_t kRvaAppPtrSlot         = 0x00D2A0E8u;
constexpr uintptr_t kOffItemTable          = 0x00020870u;
constexpr uintptr_t kOffRecipeTable        = 0x00021B20u;
constexpr uintptr_t kOffShopTable          = 0x00021B78u;
constexpr uintptr_t kRvaFindShopInfo       = 0x004DFF50u;
constexpr uintptr_t kRvaFindShopProducts   = 0x00501410u;
constexpr uintptr_t kRvaFindRecipe         = 0x004D7A60u;

constexpr const char* kSaveKeyAnnounced = "unlocked_announced";
constexpr const char* kSaveKeySeenEx    = "seen_ex_mask";

struct GameDynArray {
    void*    data;
    uint64_t size;
    uint64_t cap;
};

// In-memory ShopInfo row returned by FindShopInfo (0x1404DFF50):
// At table load, the engine converts the on-disk tag string ("g", "13g", etc.)
// at +0x10 into a 32-bit currency bitmask decoded by 0x14064C230 (bit 0 = Gold 2051).
struct NativeShopInfo {
    uint32_t    id;
    uint32_t    type;
    const char* name;
    uint32_t    currency_mask;
    uint32_t    pad14;
    const char* voice_fn;
};
static_assert(sizeof(NativeShopInfo) == 32);

struct NativeProductInfo {
    uint32_t    recipe_id;
    uint32_t    shop_id;
    int32_t     stock_limit;
    uint32_t    stock_work_id;
    const void* req_flags;
    uint32_t    req_flags_cnt;
    uint32_t    pad1c;
    const void* hide_flags;
    uint32_t    hide_flags_cnt;
    uint32_t    pad2c;
    const void* extra_ids;
    uint32_t    extra_cnt;
    uint32_t    new_flag_id;
    int32_t     override_icon;
    int32_t     sort_order;
    int32_t     override_cat;
    uint32_t    pad4c;
    const char* override_name;
    uint32_t    flags;
    uint32_t    pad5c;
};
static_assert(sizeof(NativeProductInfo) == 96);

struct NativeRecipeData {
    uint32_t id;
    uint32_t category;
    uint32_t output_item_id;
    uint32_t costs[12];
};
static_assert(sizeof(NativeRecipeData) == 60);

using FindShopInfo_Fn     = const NativeShopInfo* (*)(void* shop_table, uint32_t shop_id);
using FindShopProducts_Fn = const GameDynArray* (*)(void* shop_table, uint32_t shop_id);
using FindRecipe_Fn       = const NativeRecipeData* (*)(void* recipe_table, uint32_t recipe_id);

const YsXModHostAPI*    g_api  = nullptr;
const YsXUiServiceV1*   g_ui   = nullptr;
const YsXSaveServiceV1* g_save = nullptr;

uintptr_t g_app_slot = 0;
uint32_t  g_list_hook_id = 0;

std::atomic<bool> g_enabled{true};
std::atomic<bool> g_shop_open{false};

ysx_patch::PatchTransaction g_tx;
FindShopInfo_Fn     g_orig_find_shop_info     = nullptr;
FindShopProducts_Fn g_orig_find_shop_products = nullptr;
FindRecipe_Fn       g_orig_find_recipe        = nullptr;

// Catalog & virtual shop buffers (mutated only on the main game thread while shop is closed).
std::vector<SeedDef>                  g_seed_catalog;
std::vector<NativeProductInfo>        g_products;
std::vector<const NativeProductInfo*> g_product_ptrs;
std::vector<NativeRecipeData>         g_recipes;
GameDynArray                          g_product_array{};
NativeShopInfo                        g_shop_info{};
std::string                           g_shop_name_buf;
std::string                           g_menu_label_buf;
std::string                           g_unlock_banner_buf;
std::string                           g_empty_banner_buf;

// Session, unlock banner, and EX-seed tracking state.
std::mutex          g_state_mtx;
UnlockAnnounceState g_unlock_state{};
uint64_t            g_seen_ex_mask = 0;
bool                g_session_synced = false;
int                 g_last_writable = 0;
ULONGLONG           g_next_tick_ms = 0;

void LogInfo(const char* code, const char* msg) {
    if (g_api && g_api->log_info) g_api->log_info("MANA_SEED_SHOP", code, msg);
}

void LogWarn(const char* code, const char* msg) {
    if (g_api && g_api->log_warn) g_api->log_warn("MANA_SEED_SHOP", code, msg);
}

inline bool IsLikelyUserPtr(uintptr_t p) { return ysx_util::IsAlignedUserPtr(p); }

bool SehScanItemTableForManaSeeds(uintptr_t app_slot, std::vector<SeedDef>& out) {
    out.clear();
    if (!app_slot) return false;
    __try {
        const uintptr_t g_app = *reinterpret_cast<const uintptr_t*>(app_slot);
        if (!IsLikelyUserPtr(g_app)) return false;
        const uintptr_t tbl = g_app + kOffItemTable;
        const uintptr_t holder = *reinterpret_cast<const uintptr_t*>(tbl + 0x08);
        const int32_t sec_idx  = *reinterpret_cast<const int32_t*>(tbl + 0x10);
        const uint32_t row_cnt = *reinterpret_cast<const uint32_t*>(tbl + 0x14);
        if (!IsLikelyUserPtr(holder) || sec_idx < 0 || sec_idx > 64 || row_cnt == 0u || row_cnt > 8192u) {
            return false;
        }
        const uintptr_t buf_base = *reinterpret_cast<const uintptr_t*>(holder + 0x10);
        const uintptr_t sec_arr  = *reinterpret_cast<const uintptr_t*>(holder + 0x20);
        if (!IsLikelyUserPtr(buf_base) || !IsLikelyUserPtr(sec_arr)) return false;

        const uintptr_t sec_hdr = sec_arr + static_cast<uintptr_t>(sec_idx) * 80u;
        const uint32_t data_off = *reinterpret_cast<const uint32_t*>(sec_hdr + 0x44);
        const uint32_t row_len  = *reinterpret_cast<const uint32_t*>(sec_hdr + 0x48);
        if (row_len != 176u) return false;

        const uintptr_t rows_base = buf_base + data_off;
        for (uint32_t i = 0; i < row_cnt; ++i) {
            const auto* u = reinterpret_cast<const uint32_t*>(rows_base + static_cast<uintptr_t>(i) * row_len);
            if (u[14] != kManaSeedCategory) continue;
            if (u[8] == 0u) continue;
            out.push_back({u[0], u[8], u[15], u[21], 0u, 0u});
        }
        return !out.empty();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out.clear();
        return false;
    }
}

void SehPopulateRefineCrystalCosts(uintptr_t app_slot, std::vector<SeedDef>& catalog) {
    if (!app_slot || !g_orig_find_shop_products || !g_orig_find_recipe || catalog.empty()) return;
    __try {
        const uintptr_t g_app = *reinterpret_cast<const uintptr_t*>(app_slot);
        if (!IsLikelyUserPtr(g_app)) return;
        void* shop_tbl   = reinterpret_cast<void*>(g_app + kOffShopTable);
        void* recipe_tbl = reinterpret_cast<void*>(g_app + kOffRecipeTable);

        for (uint32_t refine_shop_id : {kReleaseLineShopId, kSanctuaryRefineShopId}) {
            const GameDynArray* prods = g_orig_find_shop_products(shop_tbl, refine_shop_id);
            if (!prods || !IsLikelyUserPtr(reinterpret_cast<uintptr_t>(prods->data)) ||
                prods->size == 0u || prods->size > 2048u) {
                continue;
            }
            const auto* ptrs = reinterpret_cast<const NativeProductInfo* const*>(prods->data);
            for (uint64_t i = 0; i < prods->size; ++i) {
                const NativeProductInfo* p = ptrs[i];
                if (!IsLikelyUserPtr(reinterpret_cast<uintptr_t>(p))) continue;
                const NativeRecipeData* rec = g_orig_find_recipe(recipe_tbl, p->recipe_id);
                if (!IsLikelyUserPtr(reinterpret_cast<uintptr_t>(rec))) continue;

                uint32_t cryst_id = 0u, cryst_amt = 0u;
                for (int k = 0; k < 6; ++k) {
                    const uint32_t cid = rec->costs[k * 2];
                    const uint32_t amt = rec->costs[k * 2 + 1];
                    if ((cid == kCrystalItemId || cid == kDeepCrystalItemId) && amt > 0u) {
                        cryst_id = cid;
                        cryst_amt = amt;
                        break;
                    }
                }
                if (cryst_id == 0u) continue;
                for (auto& seed : catalog) {
                    if (seed.item_id == rec->output_item_id && seed.refine_crystal == 0u) {
                        seed.crystal_item_id = cryst_id;
                        seed.refine_crystal  = cryst_amt;
                        break;
                    }
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool EnsureSeedCatalogLoaded() {
    if (!g_seed_catalog.empty()) return true;
    std::vector<SeedDef> scanned;
    if (!SehScanItemTableForManaSeeds(g_app_slot, scanned)) return false;
    SehPopulateRefineCrystalCosts(g_app_slot, scanned);
    SortSeedCatalog(scanned);
    size_t with_crystal = 0;
    for (const auto& s : scanned) {
        if (s.refine_crystal > 0u) ++with_crystal;
    }
    g_seed_catalog = std::move(scanned);
    char msg[128]{};
    std::snprintf(msg, sizeof(msg),
                  "Discovered %zu Mana Seeds (%zu with refine crystal cost) from live game tables.",
                  g_seed_catalog.size(), with_crystal);
    LogInfo("CATALOG_OK", msg);
    return true;
}

void ReloadLocalizedStrings() {
    int lang = (g_api && g_api->get_active_game_language) ? g_api->get_active_game_language() : 1;
    char provider[128]{};
    if (g_api && g_api->api_version >= 11u && g_api->get_active_language_provider) {
        g_api->get_active_language_provider(provider, sizeof(provider));
    }

    std::map<std::string, std::string> cat;
    if (g_api && g_api->get_service) {
        const auto* svc = static_cast<const YsXWordV1*>(g_api->get_service("ysx.word", 1u, nullptr));
        if (svc && svc->size >= sizeof(*svc) && svc->catalogue) {
            auto sink = [](const char* k, const char* v, void* user) -> int {
                if (!k || !v || !*v) return 1;
                static_cast<std::map<std::string, std::string>*>(user)->emplace(k, v);
                return 1;
            };
            svc->catalogue(g_api->mod_id, lang, provider, sink, &cat);
        }
    }

    const bool is_zh = (_strnicmp(provider, "zh", 2) == 0);
    const bool is_ja = (!is_zh && lang == 5);
    auto pick = [&](const char* key, const char* zh, const char* ja, const char* en) -> std::string {
        auto it = cat.find(key);
        if (it != cat.end() && !it->second.empty()) return it->second;
        return is_zh ? zh : (is_ja ? ja : en);
    };

    g_menu_label_buf    = pick("menu.entry",
                               "购买玛那种子",
                               "マナシードを購入",
                               "Buy Mana Seeds");
    g_shop_name_buf     = pick("shop.name",
                               "占卜师吉拉·玛那种子 [MOD]",
                               "占い師ギーラ・マナシード [MOD]",
                               "Gila's Mana Seed Shop [MOD]");
    g_unlock_banner_buf = pick("announce.unlock",
                               "[MOD] 桑德拉斯号占卜师吉拉已开放购买已收集的玛那种子！",
                               "[MOD] サンドラス号の占い師ギーラで入手済みマナシードの購入が解放されました！",
                               "[MOD] Gila on the Sandras now sells all collected Mana Seeds!");
    g_empty_banner_buf  = pick("announce.empty",
                               "[MOD] 尚未收集过任何玛那种子。",
                               "[MOD] まだマナシードを入手していません。",
                               "[MOD] No Mana Seeds have been collected yet.");
}

bool IsUnlocked() {
    if (!g_save || !g_save->read_vanilla_flag) return false;
    return IsMindEyeIslandUnlocked([](uint32_t flag_id) { return g_save->read_vanilla_flag(flag_id); });
}

void SyncSessionAndExMaskLocked() {
    if (!g_save || !g_save->session_state) return;
    uint64_t sess = 0;
    int writable = 0, in_load = 0;
    g_save->session_state(&sess, &writable, &in_load);
    if (!g_session_synced || sess != g_unlock_state.session_id || writable != g_last_writable) {
        int64_t ann = 0, ex = 0;
        if (g_save->get) {
            g_save->get(g_api->mod_id, kSaveKeyAnnounced, &ann);
            g_save->get(g_api->mod_id, kSaveKeySeenEx, &ex);
        }
        g_unlock_state.OnSessionChanged(sess, ann != 0);
        g_seen_ex_mask = static_cast<uint64_t>(ex);
        g_last_writable = writable;
        g_session_synced = true;
    }
    if (writable && !in_load && g_save->read_vanilla_item_count && EnsureSeedCatalogLoaded()) {
        const uint64_t updated = UpdateSeenExMask(g_seed_catalog, g_seen_ex_mask, [](uint32_t item_id) {
            return g_save->read_vanilla_item_count(item_id);
        });
        if (updated != g_seen_ex_mask) {
            g_seen_ex_mask = updated;
            if (g_save->set) {
                g_save->set(g_api->mod_id, kSaveKeySeenEx, static_cast<int64_t>(g_seen_ex_mask));
            }
        }
    }
}

bool RebuildVirtualShopInventory() {
    if (!EnsureSeedCatalogLoaded() || !g_save) return false;
    uint64_t seen_ex = 0;
    {
        std::lock_guard<std::mutex> lk(g_state_mtx);
        SyncSessionAndExMaskLocked();
        seen_ex = g_seen_ex_mask;
    }

    const auto offers = BuildCollectedOffers(
        g_seed_catalog, seen_ex,
        [](uint32_t flag_id) { return g_save->read_vanilla_flag(flag_id); },
        [](uint32_t item_id) { return g_save->read_vanilla_item_count(item_id); });

    g_products.clear();
    g_product_ptrs.clear();
    g_recipes.clear();
    g_products.reserve(offers.size());
    g_product_ptrs.reserve(offers.size());
    g_recipes.reserve(offers.size());

    for (const auto& o : offers) {
        NativeRecipeData r{};
        r.id             = o.recipe_id;
        r.category       = 103u;
        r.output_item_id = o.item_id;
        r.costs[0]       = kGoldItemId;
        r.costs[1]       = o.buy_price;
        if (o.crystal_item_id != 0u && o.crystal_price > 0u) {
            r.costs[2] = o.crystal_item_id;
            r.costs[3] = o.crystal_price;
        }
        g_recipes.push_back(r);

        NativeProductInfo p{};
        p.recipe_id     = o.recipe_id;
        p.shop_id       = kVirtualShopId;
        p.stock_limit   = -1;
        p.override_icon = -1;
        p.sort_order    = o.sort_order;
        p.override_cat  = -1;
        p.override_name = "";
        p.flags         = ProductFlagsForOffer(o); // Gold + 2076 Crystal or 2053 Deep Crystal for ShopType 1/2
        g_products.push_back(p);
    }
    for (const auto& p : g_products) {
        g_product_ptrs.push_back(&p);
    }

    g_product_array = {
        g_product_ptrs.empty() ? nullptr : static_cast<void*>(g_product_ptrs.data()),
        static_cast<uint64_t>(g_product_ptrs.size()),
        static_cast<uint64_t>(g_product_ptrs.capacity())
    };

    ReloadLocalizedStrings();
    const uint32_t shop_mask = ShopCurrencyMaskForOffers(offers);
    g_shop_info = {
        kVirtualShopId,
        1u, // ShopInfo.type=1 -> native 2-tab SetGoldRsc shop (Tab 0: Gold Buy, Tab 1: Crystal Exchange)
        g_shop_name_buf.c_str(),
        shop_mask,
        0u,
        ""
    };
    return !g_product_ptrs.empty();
}

// --- Native Table Lookup Detours (Only Intercept Virtual Shop 91153) ---
// Keep virtual rows alive while an already-opened shop is active even if hot-toggled OFF mid-session.
inline bool ShouldServeVirtualShop() {
    return g_enabled.load(std::memory_order_acquire) || g_shop_open.load(std::memory_order_acquire);
}

const NativeShopInfo* __fastcall Hook_FindShopInfo(void* shop_table, uint32_t shop_id) {
    if (shop_id == kVirtualShopId && ShouldServeVirtualShop() && g_shop_info.id == kVirtualShopId) {
        return &g_shop_info;
    }
    return g_orig_find_shop_info(shop_table, shop_id);
}

const GameDynArray* __fastcall Hook_FindShopProducts(void* shop_table, uint32_t shop_id) {
    if (shop_id == kVirtualShopId && ShouldServeVirtualShop() && g_shop_info.id == kVirtualShopId) {
        return &g_product_array;
    }
    return g_orig_find_shop_products(shop_table, shop_id);
}

const NativeRecipeData* __fastcall Hook_FindRecipe(void* recipe_table, uint32_t recipe_id) {
    if (recipe_id >= kVirtualRecipeBase && ShouldServeVirtualShop()) {
        const size_t idx = static_cast<size_t>(recipe_id - kVirtualRecipeBase);
        if (idx < g_recipes.size()) {
            return &g_recipes[idx];
        }
    }
    return g_orig_find_recipe(recipe_table, recipe_id);
}

// --- core_ui ListMenu Hook Callbacks (Sandras Gila Menu) ---

int OnGilaListMenuAdd(int32_t menu_id, int32_t added_item_id,
                      const uint32_t* stack_words, size_t stack_word_count,
                      YsXUiListMenuInjectDesc* out_inject, void*) {
    if (!out_inject || !g_enabled.load(std::memory_order_acquire)) return 0;
    if (!IsGilaShopMenuStack(menu_id, added_item_id, stack_words, stack_word_count)) return 0;
    if (!IsUnlocked()) return 0;
    ReloadLocalizedStrings();
    out_inject->item_id    = kMenuEntryItemId;
    out_inject->label_utf8 = g_menu_label_buf.c_str();
    out_inject->help_utf8  = "";
    LogInfo("GILA_INJECT", "Injected Mana Seed Shop entry into Sandras Gila menu.");
    return 1;
}

int OnGilaListMenuConfirm(int32_t menu_id, int32_t item_id, void*) {
    if (menu_id != kGilaListMenuId || item_id != kMenuEntryItemId) return 0;
    if (!g_enabled.load(std::memory_order_acquire) || !g_ui || !g_ui->open_shop_menu) return 0;

    if (!RebuildVirtualShopInventory()) {
        LogInfo("SHOP_EMPTY", "No collected Mana Seeds available to sell.");
        if (g_ui->show_announce && !g_empty_banner_buf.empty()) {
            g_ui->show_announce(g_empty_banner_buf.c_str(), kEmptyBannerDuration, 0);
        }
        return 0;
    }

    g_shop_open.store(true, std::memory_order_release);
    if (!g_ui->open_shop_menu(kVirtualShopId)) {
        g_shop_open.store(false, std::memory_order_release);
        LogWarn("SHOP_OPEN_FAIL", "Failed to launch native MainMenuShop for Mana Seed Shop.");
        return 0;
    }
    char msg[96]{};
    std::snprintf(msg, sizeof(msg), "Opened Mana Seed Shop with %zu collected seeds.", g_products.size());
    LogInfo("SHOP_OPEN", msg);
    return 1;
}

int OnGilaListMenuWaitTick(int32_t, int32_t, void*) {
    if (!g_ui || !g_ui->is_main_menu_open) {
        g_shop_open.store(false, std::memory_order_release);
        return 0;
    }
    if (g_ui->is_main_menu_open()) return 1;
    g_shop_open.store(false, std::memory_order_release);
    return 0;
}

// --- Main-Thread Present Tick (Session Sync, EX Tracking, Native Unlock Banner) ---

void OnPresentTick(void*, void*, void*, int, int) {
    if (!g_enabled.load(std::memory_order_acquire) || !g_save || !g_ui) return;
    const ULONGLONG now = GetTickCount64();
    if (now < g_next_tick_ms) return;
    g_next_tick_ms = now + 500ULL;

    bool should_fire = false;
    {
        std::lock_guard<std::mutex> lk(g_state_mtx);
        SyncSessionAndExMaskLocked();
        uint64_t sess = 0;
        int writable = 0, in_load = 0;
        if (g_save->session_state) g_save->session_state(&sess, &writable, &in_load);
        const bool unlocked   = IsUnlocked();
        const bool suppressed = g_save->read_vanilla_flag(kAnnounceSuppressFlagId) != 0;
        const bool menu_open  = g_ui->is_main_menu_open ? (g_ui->is_main_menu_open() != 0) : false;
        const float fade      = g_ui->get_screen_fade_alpha ? g_ui->get_screen_fade_alpha() : 0.0f;
        should_fire = g_unlock_state.ShouldFire(
            true, writable != 0, in_load != 0, unlocked, suppressed, menu_open, fade, now);
    }

    if (should_fire && g_ui->show_announce) {
        ReloadLocalizedStrings();
        if (g_ui->show_announce(g_unlock_banner_buf.c_str(), kUnlockBannerDuration, 0)) {
            std::lock_guard<std::mutex> lk(g_state_mtx);
            g_unlock_state.MarkAnnounced();
            if (g_save->set) g_save->set(g_api->mod_id, kSaveKeyAnnounced, 1);
            LogInfo("UNLOCK_BANNER", "Displayed native Mind's Eye Island unlock banner.");
        }
    }
}

bool InstallShopTableHooks(uintptr_t base) {
    static constexpr uint8_t kShopInfoPrologue[10] = {
        0x4C,0x8B,0xD9, 0x44,0x8B,0xD2, 0x44,0x0F,0xB6,0xCA
    };
    static constexpr uint8_t kShopProductsPrologue[7] = {
        0x4C,0x8B,0xD1, 0x44,0x0F,0xB6,0xCA
    };
    static constexpr uint8_t kRecipePrologue[6] = {
        0x4C,0x8B,0xD9, 0x44,0x8B,0xD2
    };

    const uintptr_t fn_info = base + kRvaFindShopInfo;
    const uintptr_t fn_prod = base + kRvaFindShopProducts;
    const uintptr_t fn_rec  = base + kRvaFindRecipe;

    if (!ysx_patch::IsReadable(reinterpret_cast<const void*>(fn_info), sizeof(kShopInfoPrologue)) ||
        std::memcmp(reinterpret_cast<const void*>(fn_info), kShopInfoPrologue, sizeof(kShopInfoPrologue)) != 0 ||
        !ysx_patch::IsReadable(reinterpret_cast<const void*>(fn_prod), sizeof(kShopProductsPrologue)) ||
        std::memcmp(reinterpret_cast<const void*>(fn_prod), kShopProductsPrologue, sizeof(kShopProductsPrologue)) != 0 ||
        !ysx_patch::IsReadable(reinterpret_cast<const void*>(fn_rec), sizeof(kRecipePrologue)) ||
        std::memcmp(reinterpret_cast<const void*>(fn_rec), kRecipePrologue, sizeof(kRecipePrologue)) != 0) {
        return false;
    }

    if (!g_tx.Begin()) return false;
    if (!ysx_util::StageNearDetour(g_api, g_tx, "mana_seed_shop.find_shop_info", fn_info, sizeof(kShopInfoPrologue),
                                   reinterpret_cast<void*>(&Hook_FindShopInfo),
                                   reinterpret_cast<void**>(&g_orig_find_shop_info)) ||
        !ysx_util::StageNearDetour(g_api, g_tx, "mana_seed_shop.find_shop_products", fn_prod, sizeof(kShopProductsPrologue),
                                   reinterpret_cast<void*>(&Hook_FindShopProducts),
                                   reinterpret_cast<void**>(&g_orig_find_shop_products)) ||
        !ysx_util::StageNearDetour(g_api, g_tx, "mana_seed_shop.find_recipe", fn_rec, sizeof(kRecipePrologue),
                                   reinterpret_cast<void*>(&Hook_FindRecipe),
                                   reinterpret_cast<void**>(&g_orig_find_recipe))) {
        return false;
    }
    return g_tx.ApplyAll();
}

} // namespace

extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api) {
    if (!api || api->struct_size < offsetof(YsXModHostAPI, get_service) + sizeof(api->get_service) ||
        !api->mod_id || !api->get_service || !api->alloc_near_exec || !api->register_present_callback) {
        return 0;
    }
    g_api = api;
    g_enabled.store(api->initial_enabled != 0, std::memory_order_release);

    const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!ysx_util::VerifyS1PeImage(base)) {
        ysx_util::ReportStatus(api, YSX_MOD_STATUS_DEGRADED, "不匹配的游戏版本");
        LogWarn("BUILD_MISMATCH", "Unsupported ysx_pn.exe build; mana_seed_shop disabled.");
        return 0;
    }
    g_app_slot = base + kRvaAppPtrSlot;

    uint32_t ui_ver = 0, save_ver = 0;
    g_ui = ysx_util::GetService<YsXUiServiceV1>(api, YSX_UI_SERVICE_NAME, YSX_UI_SERVICE_VERSION, &ui_ver);
    g_save = ysx_util::GetService<YsXSaveServiceV1>(api, "ysx.save", 1u, &save_ver);

    const size_t need_ui_size = offsetof(YsXUiServiceV1, is_main_menu_open) + sizeof(g_ui->is_main_menu_open);
    const size_t need_save_size = offsetof(YsXSaveServiceV1, read_vanilla_item_count) + sizeof(g_save->read_vanilla_item_count);
    if (!g_ui || ui_ver != 1u || g_ui->struct_size < need_ui_size ||
        !g_ui->show_announce || !g_ui->register_list_menu_hook || !g_ui->unregister_list_menu_hooks_by_mod ||
        !g_ui->open_shop_menu || !g_ui->is_main_menu_open) {
        ysx_util::ReportStatus(api, YSX_MOD_STATUS_FAILED, "需要更新 ui_core");
        LogWarn("OLD_UI_CORE", "ysx.ui service missing ListMenu/Shop/Announce extensions.");
        return 0;
    }
    if (!g_save || save_ver != 1u || g_save->size < need_save_size ||
        !g_save->get || !g_save->set || !g_save->session_state ||
        !g_save->read_vanilla_flag || !g_save->read_vanilla_item_count) {
        ysx_util::ReportStatus(api, YSX_MOD_STATUS_FAILED, "缺少 save_core 服务");
        LogWarn("NO_SAVE_CORE", "ysx.save service unavailable or missing vanilla flag/item queries.");
        return 0;
    }

    if (!InstallShopTableHooks(base)) {
        ysx_util::ReportStatus(api, YSX_MOD_STATUS_FAILED, "商店表钩子安装失败");
        LogWarn("PATCH_FAIL", "Failed to install Shop/Recipe lookup detours.");
        return 0;
    }

    YsXUiListMenuHookDesc hdesc{};
    hdesc.struct_size    = sizeof(hdesc);
    hdesc.mod_id         = api->mod_id;
    hdesc.target_menu_id = kGilaListMenuId;
    hdesc.on_add_item    = &OnGilaListMenuAdd;
    hdesc.on_confirm     = &OnGilaListMenuConfirm;
    hdesc.on_wait_tick   = &OnGilaListMenuWaitTick;
    g_list_hook_id = g_ui->register_list_menu_hook(&hdesc);
    if (!g_list_hook_id) {
        g_tx.Rollback();
        ysx_util::ReportStatus(api, YSX_MOD_STATUS_FAILED, "吉拉菜单钩子注册失败");
        LogWarn("LIST_HOOK_FAIL", "core_ui ListMenu hook registration failed.");
        return 0;
    }

    api->register_present_callback(api->mod_id, &OnPresentTick);
    ysx_util::ReportStatus(api, YSX_MOD_STATUS_OK,
                           g_enabled.load(std::memory_order_acquire) ? "已就绪（心像之岛解锁后生效）" : "已关闭");
    LogInfo("INIT_OK", "Mana Seed Shop ready (Gila menu + dynamic 2x sell-price shop + unlock banner).");
    return 1;
}

extern "C" __declspec(dllexport) void YsXMod_OnToggle(int enabled) {
    g_enabled.store(enabled != 0, std::memory_order_release);
    if (!g_api) return;
    ysx_util::ReportStatus(g_api, YSX_MOD_STATUS_OK,
                           enabled ? "已就绪（心像之岛解锁后生效）" : "已关闭");
    LogInfo(enabled ? "ON" : "OFF", enabled ? "Mana Seed Shop enabled." : "Mana Seed Shop disabled.");
}

extern "C" __declspec(dllexport) void YsXMod_Shutdown(void) {
    if (g_api && g_api->register_present_callback) {
        g_api->register_present_callback(g_api->mod_id, nullptr);
    }
    if (g_ui && g_ui->unregister_list_menu_hooks_by_mod && g_api) {
        g_ui->unregister_list_menu_hooks_by_mod(g_api->mod_id);
    }
    g_list_hook_id = 0;
    g_enabled.store(false, std::memory_order_release);
    g_shop_open.store(false, std::memory_order_release);
    if (!g_tx.Rollback()) {
        LogWarn("ROLLBACK_FAIL", "Failed to roll back shop/recipe lookup patches.");
    }
    g_seed_catalog.clear();
    g_products.clear();
    g_product_ptrs.clear();
    g_recipes.clear();
}
