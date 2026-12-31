#include "plugins/mana_seed_shop/seed_shop_logic.h"

#include <cassert>
#include <iostream>
#include <limits>
#include <unordered_map>
#include <vector>

int main() {
    using namespace mana_seed_shop;

    // 1. Price math: exact 2x Gold sell price (ItemTableData::u[8]) & 2x refine crystal with zero & overflow guards
    static_assert(kGoldItemId == 2051u && kCrystalItemId == 2076u && kDeepCrystalItemId == 2053u);
    static_assert(kShopCurrencyGoldBit == 0x00000001u && kShopCurrencyCrystalBit == 0x00000004u &&
                  kShopCurrencyDeepCrystBit == 0x00000800u);
    static_assert(kUnlockBannerDuration >= 4.0f && kEmptyBannerDuration >= 3.0f);
    assert(ComputeBuyPrice(0u) == 0u);
    assert(ComputeBuyPrice(105u) == 210u);
    assert(ComputeBuyPrice(630u) == 1260u);
    assert(ComputeBuyPrice(750u) == 1500u);
    assert(ComputeBuyPrice(13000u) == 26000u);
    assert(ComputeBuyPrice(20000u) == 40000u);
    assert(ComputeBuyPrice(28500u) == 57000u);
    assert(ComputeBuyPrice(11200u) == 22400u);
    assert(ComputeBuyPrice((std::numeric_limits<uint32_t>::max)()) == (std::numeric_limits<uint32_t>::max)());

    // 2. EX / Awakening unflagged seed bit indexing (all 16 unique bits 0..15)
    uint64_t all_ex_bits = 0;
    for (uint32_t id : kUnflaggedExSeeds) {
        const int bit = ExSeedBitIndex(id);
        assert(bit >= 0 && bit < 16);
        assert(((all_ex_bits >> bit) & 1ULL) == 0ULL);
        all_ex_bits |= (1ULL << bit);
    }
    assert(all_ex_bits == 0xFFFFULL);
    assert(ExSeedBitIndex(6100u) == -1);

    // 3. Catalog sorting & collected-seed filtering (vanilla flags + current inventory + persisted EX mask)
    std::vector<SeedDef> catalog = {
        {6457u, 28500u, 70u, 50394u, kCrystalItemId,     13000u}, // Rainbow+ (Shop 1020 -> 2076 Crystal)
        {6100u,   105u,  1u, 50331u, kCrystalItemId,       100u}, // Standard (Shop 1020 -> 2076 Crystal)
        {6114u, 11200u, 49u,     0u, kDeepCrystalItemId, 20000u}, // Sword Soul EX (Shop 2411 -> 2053 Deep Crystal)
        {6505u, 11200u, 76u,     0u, kDeepCrystalItemId, 30000u}, // Awakening (Shop 2411 -> 2053 Deep Crystal)
        {6200u,   105u, 10u, 50345u, kCrystalItemId,       100u}, // Uncollected standard seed
        {6509u, 11200u, 80u,     0u, kDeepCrystalItemId, 30000u}, // Uncollected Awakening seed
        {6999u,     0u, 99u, 50399u, kCrystalItemId,       100u}, // Zero-price invalid entry ignored
    };
    SortSeedCatalog(catalog);
    assert(catalog[0].item_id == 6100u);
    assert(catalog[1].item_id == 6200u);
    assert(catalog[2].item_id == 6114u);
    assert(catalog[3].item_id == 6457u);
    assert(catalog[4].item_id == 6505u);

    std::unordered_map<uint32_t, int> flags = {
        {50331u, 1}, // 6100 ever collected (currently 0 in bag, decomposed!)
        {50394u, 1}, // 6457 ever collected
        {50345u, 0}, // 6200 never collected
    };
    std::unordered_map<uint32_t, uint32_t> inv = {
        {6114u, 1u}, // Currently owned/equipped EX seed
    };
    const uint64_t seen_ex = UpdateSeenExMask(catalog, 0ULL, [&](uint32_t id) { return inv[id]; });
    assert(seen_ex == (1ULL << ExSeedBitIndex(6114u)));

    // Simulate player decomposing 6114 later (inv drops to 0) AND acquiring 6505 later
    inv[6114u] = 0u;
    inv[6505u] = 1u;
    const uint64_t seen_ex_2 = UpdateSeenExMask(catalog, seen_ex, [&](uint32_t id) { return inv[id]; });
    assert(seen_ex_2 == ((1ULL << ExSeedBitIndex(6114u)) | (1ULL << ExSeedBitIndex(6505u))));

    const auto offers = BuildCollectedOffers(
        catalog, seen_ex_2,
        [&](uint32_t f) { return flags[f]; },
        [&](uint32_t id) { return inv[id]; });
    assert(offers.size() == 4u);
    assert(offers[0].item_id == 6100u && offers[0].buy_price == 210u   && offers[0].crystal_item_id == kCrystalItemId     && offers[0].crystal_price == 200u   && offers[0].recipe_id == kVirtualRecipeBase + 0u);
    assert(offers[1].item_id == 6114u && offers[1].buy_price == 22400u && offers[1].crystal_item_id == kDeepCrystalItemId && offers[1].crystal_price == 40000u && offers[1].recipe_id == kVirtualRecipeBase + 1u);
    assert(offers[2].item_id == 6457u && offers[2].buy_price == 57000u && offers[2].crystal_item_id == kCrystalItemId     && offers[2].crystal_price == 26000u && offers[2].recipe_id == kVirtualRecipeBase + 2u);
    assert(offers[3].item_id == 6505u && offers[3].buy_price == 22400u && offers[3].crystal_item_id == kDeepCrystalItemId && offers[3].crystal_price == 60000u && offers[3].recipe_id == kVirtualRecipeBase + 3u);
    assert(ProductFlagsForOffer(offers[0]) == (kShopCurrencyGoldBit | kShopCurrencyCrystalBit));
    assert(ProductFlagsForOffer(offers[1]) == (kShopCurrencyGoldBit | kShopCurrencyDeepCrystBit));
    assert(ShopCurrencyMaskForOffers(offers) == (kShopCurrencyGoldBit | kShopCurrencyCrystalBit | kShopCurrencyDeepCrystBit));
    assert(ShopCurrencyMaskForOffers({offers[0], offers[2]}) == (kShopCurrencyGoldBit | kShopCurrencyCrystalBit));

    // 4. Language-independent Gila M_SHOP stack detection
    const uint32_t gila_stack[] = {
        EncodeScpInt(1020u), 0xC00F6C5Au, EncodeScpInt(1021u), 0xC00F6C90u,
        EncodeScpInt(1153u), 0xC00F6CB7u, EncodeScpInt(2u), EncodeScpInt(5u)
    };
    const uint32_t other_shop_stack[] = {
        EncodeScpInt(1151u), 0xC00F6C5Au, EncodeScpInt(1152u), 0xC00F6C90u,
        EncodeScpInt(2u), EncodeScpInt(5u)
    };
    assert(IsGilaShopMenuStack(5, 2, gila_stack, std::size(gila_stack)));
    assert(!IsGilaShopMenuStack(5, 0, gila_stack, std::size(gila_stack)));
    assert(!IsGilaShopMenuStack(5, 3, gila_stack, std::size(gila_stack)));
    assert(!IsGilaShopMenuStack(0, 2, gila_stack, std::size(gila_stack)));
    assert(!IsGilaShopMenuStack(5, 2, other_shop_stack, std::size(other_shop_stack)));

    // 5. Unlock gate (flag 3719 / fallback 3720) & once-per-playthrough native banner state machine
    static_assert(kUnlockFlagId == 3719u);
    static_assert(kUnlockFallbackFlagId == 3720u);
    assert(!IsMindEyeIslandUnlocked([](uint32_t) { return 0; }));
    assert( IsMindEyeIslandUnlocked([](uint32_t f) { return f == 3719u ? 1 : 0; }));
    assert( IsMindEyeIslandUnlocked([](uint32_t f) { return f == 3720u ? 1 : 0; }));
    assert(!IsMindEyeIslandUnlocked([](uint32_t f) { return f == 4519u ? 1 : 0; })); // EventTable.id != FlagStorage id
    UnlockAnnounceState st{};
    st.OnSessionChanged(1ULL, false);
    // Locked before Mind's Eye Island main-world landing (flag 3719 == 0)
    assert(!st.ShouldFire(true, true, false, false, false, false, 0.0f, 1000ULL));
    assert(!st.ShouldFire(true, true, false, false, false, false, 0.0f, 5000ULL));
    // Unlocked, but black screen fade or cutscene suppression resets delay
    assert(!st.ShouldFire(true, true, false, true, false, false, 0.5f, 6000ULL));
    assert(!st.ShouldFire(true, true, false, true, true,  false, 0.0f, 7000ULL));
    assert(!st.ShouldFire(true, true, false, true, false, true,  0.0f, 8000ULL));
    // Playable world: starts 1000ms readiness timer, fires after delay
    assert(!st.ShouldFire(true, true, false, true, false, false, 0.0f, 10000ULL));
    assert(!st.ShouldFire(true, true, false, true, false, false, 0.0f, 10999ULL));
    assert( st.ShouldFire(true, true, false, true, false, false, 0.0f, 11000ULL));
    st.MarkAnnounced();
    // Never repeats in same session
    assert(!st.ShouldFire(true, true, false, true, false, false, 0.0f, 20000ULL));
    // Loading another save that hasn't seen the banner resets cleanly; already-announced save stays silent
    st.OnSessionChanged(2ULL, true);
    assert(!st.ShouldFire(true, true, false, true, false, false, 0.0f, 30000ULL));
    st.OnSessionChanged(3ULL, false);
    assert(!st.ShouldFire(false, true, false, true, false, false, 0.0f, 40000ULL)); // mod toggled OFF
    assert(!st.ShouldFire(true,  true, false, true, false, false, 0.0f, 41000ULL));
    assert( st.ShouldFire(true,  true, false, true, false, false, 0.0f, 42000ULL));

    std::cout << "PASS mana_seed_shop pricing, 80-seed tracking, EX persistence, Gila stack detection, Mind's Eye Island unlock banner\n";
    return 0;
}
