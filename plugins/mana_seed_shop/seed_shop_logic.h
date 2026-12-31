#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace mana_seed_shop {

// Verified Ys X Proud Nordics (S1) gameplay constants.
constexpr uint32_t kUnlockFlagId           = 3719u;     // Flag 3719 (EventTable 4519 EV_10_09_00: Sandras lands on Mind's Eye Island)
constexpr uint32_t kUnlockFallbackFlagId   = 3720u;     // Flag 3720 (EventTable 4520 EV_10_10_00: visited Old Man's Cabin on Mind's Eye Island)
constexpr uint32_t kAnnounceSuppressFlagId = 38u;       // Flag 0x26: AnnounceMgr suppresses banners while set
constexpr uint32_t kManaSeedCategory          = 11014u;      // ItemTableData::u[14] (+0x38)
constexpr uint32_t kGoldItemId                = 2051u;       // Currency item ID for Gold (0x803)
constexpr uint32_t kDeepCrystalItemId         = 2053u;       // Currency item ID for Deep Crystal (0x805)
constexpr uint32_t kCrystalItemId             = 2076u;       // Currency item ID for Mana Crystal (0x81C)
constexpr uint32_t kShopCurrencyGoldBit       = 0x00000001u; // ShopInfo+0x10 & ProductInfo+0x58 Gold bit
constexpr uint32_t kShopCurrencyCrystalBit    = 0x00000004u; // bit 2 -> 2076 Crystal (0x14064C230 / 0x1406651D8)
constexpr uint32_t kShopCurrencyDeepCrystBit  = 0x00000800u; // bit 11 -> 2053 Deep Crystal (0x14064C230 / 0x1406651E4)
constexpr uint32_t kReleaseLineShopId         = 1020u;       // Vanilla Mana Seed Refine shop (64 seeds -> 2076)
constexpr uint32_t kDecomposeShopId           = 1021u;
constexpr uint32_t kGilaGachaShopId           = 1153u;
constexpr uint32_t kSanctuaryRefineShopId     = 2411u;       // Proud Nordics Sanctuary Refine shop (16 EX/Star/Awakening -> 2053)
constexpr uint32_t kVirtualShopId             = 91153u;      // Virtual ShopInfo.type=1 (Tab 0: Gold Buy, Tab 1: Crystal Exchange)
constexpr uint32_t kVirtualRecipeBase         = 9115300u;    // Virtual RecipeTableData ID base
constexpr int32_t  kGilaListMenuId            = 5;           // sys_shop.dat::M_SHOP ListMenu ID
constexpr int32_t  kGilaInjectAfterItemId     = 2;           // Insert right after item 2 (1153 Gacha) and before Leave (3)
constexpr int32_t  kMenuEntryItemId           = 99;          // Injected custom ListMenu item ID
constexpr uint32_t kPriceMultiplier           = 2u;          // Buy price = 2x vanilla sell Gold / 2x vanilla refine crystal
constexpr float    kUnlockBannerDuration      = 5.0f;        // Hold duration (sec) for unlock announcement
constexpr float    kEmptyBannerDuration       = 3.5f;        // Hold duration (sec) for empty-shop announcement
constexpr uint64_t kUnlockBannerDelayMs       = 1000ULL;     // Continuous playable delay after cutscene/fade

// 16 vanilla EX / Star / Awakening Mana Seeds whose ItemTableData::u[21] (obtained flag) is 0.
// Tracked via InventoryMap (includes equipped seeds) and persisted across save/load in ysx.save.
constexpr std::array<uint32_t, 16> kUnflaggedExSeeds = {
    6114u, 6115u, // Sword / Axe Soul EX
    6214u, 6215u, // Shield / Armor Soul EX
    6314u, 6315u, // Grail / Harp Soul EX
    6500u, 6501u, 6502u, 6503u, 6504u, // Star seals
    6505u, 6506u, 6507u, 6508u, 6509u, // Awakening seals
};

struct SeedDef {
    uint32_t item_id         = 0;
    uint32_t sell_price      = 0;
    uint32_t sort_id         = 0;
    uint32_t obtained_flag   = 0;
    uint32_t crystal_item_id = 0; // Vanilla refine crystal currency (2076 Crystal or 2053 Deep Crystal)
    uint32_t refine_crystal  = 0; // Vanilla refine crystal cost from Shop 1020 / 2411
};

struct ShopOffer {
    uint32_t item_id         = 0;
    uint32_t recipe_id       = 0;
    uint32_t buy_price       = 0; // 2x vanilla sell Gold
    uint32_t crystal_item_id = 0; // 2076 Crystal or 2053 Deep Crystal
    uint32_t crystal_price   = 0; // 2x vanilla refine crystal cost
    int32_t  sort_order      = 0;
};

inline uint32_t EncodeScpInt(uint32_t v) {
    return 0x40000000u | (v & 0x3FFFFFFFu);
}

inline uint32_t ComputeBuyPrice(uint32_t base_price) {
    if (base_price == 0u) return 0u;
    if (base_price > (std::numeric_limits<uint32_t>::max)() / kPriceMultiplier) {
        return (std::numeric_limits<uint32_t>::max)();
    }
    return base_price * kPriceMultiplier;
}

inline uint32_t ProductFlagsForOffer(const ShopOffer& o) {
    uint32_t flags = kShopCurrencyGoldBit;
    if (o.crystal_price > 0u) {
        if (o.crystal_item_id == kDeepCrystalItemId) flags |= kShopCurrencyDeepCrystBit;
        else if (o.crystal_item_id == kCrystalItemId) flags |= kShopCurrencyCrystalBit;
    }
    return flags;
}

inline uint32_t ShopCurrencyMaskForOffers(const std::vector<ShopOffer>& offers) {
    uint32_t mask = kShopCurrencyGoldBit;
    bool any_crystal = false;
    for (const auto& o : offers) {
        if (o.crystal_price == 0u) continue;
        if (o.crystal_item_id == kCrystalItemId) { mask |= kShopCurrencyCrystalBit; any_crystal = true; }
        else if (o.crystal_item_id == kDeepCrystalItemId) { mask |= kShopCurrencyDeepCrystBit; any_crystal = true; }
    }
    if (!any_crystal) mask |= kShopCurrencyCrystalBit;
    return mask;
}

inline int ExSeedBitIndex(uint32_t item_id) {
    for (size_t i = 0; i < kUnflaggedExSeeds.size(); ++i) {
        if (kUnflaggedExSeeds[i] == item_id) return static_cast<int>(i);
    }
    return -1;
}

inline bool IsSeedCollected(const SeedDef& def, bool vanilla_flag_set, uint32_t inv_count, uint64_t seen_ex_mask) {
    if (inv_count > 0u) return true;
    if (def.obtained_flag != 0u && vanilla_flag_set) return true;
    const int bit = ExSeedBitIndex(def.item_id);
    return (bit >= 0) && (((seen_ex_mask >> bit) & 1ULL) != 0ULL);
}

template <typename ReadCountFn>
inline uint64_t UpdateSeenExMask(const std::vector<SeedDef>& catalog, uint64_t prev_mask, ReadCountFn&& read_count) {
    uint64_t mask = prev_mask;
    for (const auto& seed : catalog) {
        if (seed.obtained_flag != 0u) continue;
        const int bit = ExSeedBitIndex(seed.item_id);
        if (bit < 0 || ((mask >> bit) & 1ULL) != 0ULL) continue;
        if (read_count(seed.item_id) > 0u) {
            mask |= (1ULL << bit);
        }
    }
    return mask;
}

template <typename ReadFlagFn, typename ReadCountFn>
inline std::vector<ShopOffer> BuildCollectedOffers(const std::vector<SeedDef>& catalog,
                                                   uint64_t seen_ex_mask,
                                                   ReadFlagFn&& read_flag,
                                                   ReadCountFn&& read_count) {
    std::vector<ShopOffer> out;
    out.reserve(catalog.size());
    for (const auto& seed : catalog) {
        const uint32_t price = ComputeBuyPrice(seed.sell_price);
        if (price == 0u) continue;
        const bool flag_on = (seed.obtained_flag != 0u) ? (read_flag(seed.obtained_flag) != 0) : false;
        const uint32_t cnt = read_count(seed.item_id);
        if (!IsSeedCollected(seed, flag_on, cnt, seen_ex_mask)) continue;
        const uint32_t idx = static_cast<uint32_t>(out.size());
        const uint32_t cryst_price = ComputeBuyPrice(seed.refine_crystal);
        out.push_back({
            seed.item_id,
            kVirtualRecipeBase + idx,
            price,
            cryst_price > 0u ? seed.crystal_item_id : 0u,
            cryst_price,
            static_cast<int32_t>(idx)
        });
    }
    return out;
}

inline void SortSeedCatalog(std::vector<SeedDef>& catalog) {
    std::sort(catalog.begin(), catalog.end(), [](const SeedDef& a, const SeedDef& b) {
        if (a.sort_id != b.sort_id) return a.sort_id < b.sort_id;
        return a.item_id < b.item_id;
    });
}

template <typename ReadFlagFn>
inline bool IsMindEyeIslandUnlocked(ReadFlagFn&& read_flag) {
    return read_flag(kUnlockFlagId) != 0 || read_flag(kUnlockFallbackFlagId) != 0;
}

// Language-independent identification of Gila's M_SHOP menu on the script VM stack.
// SandrasGila pushes shop IDs 1020, 1021, and 1153 before CALL M_SHOP; M_SHOP adds
// items 0, 1, 2 to ListMenu 5 before adding Leave (3).
inline bool IsGilaShopMenuStack(int32_t menu_id, int32_t added_item_id,
                                const uint32_t* stack_words, size_t stack_word_count) {
    if (menu_id != kGilaListMenuId || added_item_id != kGilaInjectAfterItemId) return false;
    if (!stack_words || stack_word_count < 4u) return false;
    const uint32_t want_gila    = EncodeScpInt(kGilaGachaShopId);
    const uint32_t want_release = EncodeScpInt(kReleaseLineShopId);
    const uint32_t want_decomp  = EncodeScpInt(kDecomposeShopId);
    bool has_gila = false;
    bool has_companion = false;
    for (size_t i = 0; i < stack_word_count; ++i) {
        const uint32_t w = stack_words[i];
        if (w == want_gila) has_gila = true;
        else if (w == want_release || w == want_decomp) has_companion = true;
    }
    return has_gila && has_companion;
}

struct UnlockAnnounceState {
    uint64_t session_id     = 0;
    bool     announced      = false;
    uint64_t ready_since_ms = 0;

    void OnSessionChanged(uint64_t new_session_id, bool persisted_announced) {
        session_id = new_session_id;
        announced = persisted_announced;
        ready_since_ms = 0;
    }

    bool ShouldFire(bool mod_enabled, bool session_writable, bool in_load,
                    bool unlock_flag_set, bool announce_suppressed, bool menu_open,
                    float fade_alpha, uint64_t now_ms) {
        if (!mod_enabled || !session_writable || in_load || !unlock_flag_set || announced) {
            ready_since_ms = 0;
            return false;
        }
        if (announce_suppressed || menu_open || fade_alpha >= 0.05f) {
            ready_since_ms = 0;
            return false;
        }
        if (ready_since_ms == 0) {
            ready_since_ms = now_ms;
            return false;
        }
        return (now_ms >= ready_since_ms) && ((now_ms - ready_since_ms) >= kUnlockBannerDelayMs);
    }

    void MarkAnnounced() {
        announced = true;
        ready_since_ms = 0;
    }
};

} // namespace mana_seed_shop
