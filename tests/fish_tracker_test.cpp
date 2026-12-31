#include "../plugins/fish_tracker/fish_logic.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <set>

using namespace fish_tracker;

static void TestPenguinFishDefinitions() {
    assert(kPenguinFishCount == 39);
    std::set<uint32_t> items;
    std::set<uint32_t> flags;
    for (size_t i = 0; i < kPenguinFishCount; ++i) {
        const auto& f = kPenguinFish[i];
        assert(f.item_id != 7829u); // Megalofang cannot be fed to the penguin
        assert(items.insert(f.item_id).second);
        assert(flags.insert(f.fed_flag).second);
        if (i < 29) {
            assert(f.item_id == 7800u + static_cast<uint32_t>(i));
            assert(f.fed_flag == 7440u + static_cast<uint32_t>(i));
        } else {
            assert(f.item_id == 7830u + static_cast<uint32_t>(i - 29));
            assert(f.fed_flag == 7477u + static_cast<uint32_t>(i - 29));
        }
    }
    assert(kPenguinFish[kOnyxTunaIndex].item_id == 7828u);
    assert(kPenguinFish[kOnyxTunaIndex].fed_flag == 7468u);
}

static void TestPenguinFeedCriteriaAndBagExclusion() {
    // Scenario:
    // - 7800 (flag 7440): ALREADY fed, bag=0  -> NOT missing
    // - 7801 (flag 7441): NOT fed, bag=2      -> in_bag_unfed, NOT missing
    // - 7802 (flag 7442): NOT fed, bag=0      -> MISSING (even if journal caught flag 4103 were 1!)
    // - 7803 (flag 7443): NOT fed, bag=0      -> MISSING
    // - All other 35 species: ALREADY fed
    auto flag_fn = [](uint32_t fid) -> bool {
        return !(fid == 7441u || fid == 7442u || fid == 7443u);
    };
    auto count_fn = [](uint32_t iid) -> uint32_t {
        return (iid == 7801u) ? 2u : 0u;
    };

    const FishProgress p = ComputeFishProgress(flag_fn, count_fn);
    assert(p.fed_count == 36);
    assert(p.in_bag_unfed_count == 1);
    assert(p.missing_unfed_count == 2);
    assert((p.missing_unfed_mask & (1ULL << 0)) == 0ULL); // 7800 already fed
    assert((p.missing_unfed_mask & (1ULL << 1)) == 0ULL); // 7801 in inventory
    assert((p.missing_unfed_mask & (1ULL << 2)) != 0ULL); // 7802 unfed & missing
    assert((p.missing_unfed_mask & (1ULL << 3)) != 0ULL); // 7803 unfed & missing

    // Lecto Island (24) has {7800, 7801, 7803} -> only 7803 should count as missing (1)
    const uint64_t lecto = GetIslandFishMask(24u, true, flag_fn);
    assert(PopCount64(lecto) == 3);
    assert(PopCount64(lecto & p.missing_unfed_mask) == 1);

    // Dieback Isle (23) has {7802, 7804, 7811} -> only 7802 should count as missing (1)
    const uint64_t dieback = GetIslandFishMask(23u, true, flag_fn);
    assert(PopCount64(dieback & p.missing_unfed_mask) == 1);
}

static void TestStoryProgressionAndFullCoverage() {
    auto early_flags = [](uint32_t) -> bool { return false; };
    auto ch7_flags   = [](uint32_t f) -> bool { return f == 2907u; };
    auto ch9_flags   = [](uint32_t f) -> bool { return f == 2907u || f == 3500u; };
    auto ch10_flags  = [](uint32_t f) -> bool { return f == 2907u || f == 3500u || f == 3730u; };

    // Balta Island (28): 3 fish before Ch.7 flag 2907, 11 fish after
    assert(PopCount64(GetIslandFishMask(28u, true, early_flags)) == 3);
    assert(PopCount64(GetIslandFishMask(28u, true, ch7_flags)) == 11);

    // Haze Island (36): 7 fish before Ch.9 flag 3500, 10 distinct fish after
    assert(PopCount64(GetIslandFishMask(36u, true, early_flags)) == 7);
    assert(PopCount64(GetIslandFishMask(36u, true, ch9_flags)) == 10);

    // Carnac (27): 3 fish before Ch.10 flag 3730, 0 after
    assert(PopCount64(GetIslandFishMask(27u, true, early_flags)) == 3);
    assert(PopCount64(GetIslandFishMask(27u, true, ch10_flags)) == 0);

    // Union of all landable islands + sea-only Onyx Tuna == all 39 species
    uint64_t all_islands = 0ULL;
    for (const auto& r : kIslandFishRules) {
        all_islands |= r.fish_mask;
    }
    assert(PopCount64(all_islands) == 38);
    assert((all_islands & (1ULL << kOnyxTunaIndex)) == 0ULL);
    assert((all_islands | (1ULL << kOnyxTunaIndex)) == kAllPenguinFishMask);
}

static void TestProjectionAndLanguageDetection() {
    const float id[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1,
    };
    float sx = 0.0f, sy = 0.0f;
    // Origin -> center of 1920x1080
    assert(ProjectWorldToScreen(id, id, 0.0f, 0.0f, 0.0f, 1920, 1080, sx, sy));
    assert(std::fabs(sx - 960.0f) < 0.01f && std::fabs(sy - 540.0f) < 0.01f);

    // NDC (+0.5, +0.5) -> x = 0.75 * 1920 = 1440, y = (0.5 - 0.25) * 1080 = 270 (top-down!)
    assert(ProjectWorldToScreen(id, id, 0.5f, 0.5f, 0.0f, 1920, 1080, sx, sy));
    assert(std::fabs(sx - 1440.0f) < 0.01f && std::fabs(sy - 270.0f) < 0.01f);

    // Negative clip.w rejected
    float neg_w[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, -1,
    };
    assert(!ProjectWorldToScreen(id, neg_w, 0.0f, 0.0f, 0.0f, 1920, 1080, sx, sy));

    // UTF-8 language inference
    assert(DetectUiLangFromUtf8("Sadina") == UiLang::En);
    assert(DetectUiLangFromUtf8("\xE6\xB2\x99\xE4\xB8\x81\xE9\xB1\xBC") == UiLang::Zh); // 沙丁鱼
    assert(DetectUiLangFromUtf8("\xE3\x82\xB5\xE3\x83\xBC\xE3\x83\x87\xE3\x82\xA3\xE3\x83\x8A") == UiLang::Ja); // サーディナ
}

static void TestDockedPanelGeometry() {
    // 1. Open 5-row island info board (root=330,310; Window=0,-96; 500x320)
    MapWindowBox win{};
    win.open = true;
    win.root_x = 330.0f; win.root_y = 310.0f;
    win.win_x = 0.0f;    win.win_y = -96.0f;
    win.win_w = 500.0f;  win.win_h = 320.0f;
    const DockedPanelRect r5 = ComputeDockedPanelRect(win, 110.0f);
    assert(r5.attached_to_window);
    assert(std::fabs(r5.left_ref - 91.0f) < 0.01f);
    assert(std::fabs(r5.width_ref - 478.0f) < 0.01f);
    assert(std::fabs(r5.top_ref - 516.0f) < 0.01f); // 310 - 96 + 320 - 18

    // 2. Open 3-row board shifts bottom up by 100px (220 instead of 320)
    win.win_h = 220.0f;
    const DockedPanelRect r3 = ComputeDockedPanelRect(win, 110.0f);
    assert(r3.attached_to_window);
    assert(std::fabs(r3.top_ref - 416.0f) < 0.01f);

    // 3. Closed board docks cleanly below SearchRate (y=206, zero overlap with y=170)
    win.open = false;
    const DockedPanelRect r_closed = ComputeDockedPanelRect(win, 60.0f);
    assert(!r_closed.attached_to_window);
    assert(std::fabs(r_closed.left_ref - 91.0f) < 0.01f);
    assert(std::fabs(r_closed.width_ref - 478.0f) < 0.01f);
    assert(std::fabs(r_closed.top_ref - 206.0f) < 0.01f);

    // 4. Garbage/corrupt widget dimensions safely fall back to standalone position
    win.open = true;
    win.win_w = 0.0f;
    const DockedPanelRect r_bad = ComputeDockedPanelRect(win, 60.0f);
    assert(!r_bad.attached_to_window);
    assert(std::fabs(r_bad.top_ref - 206.0f) < 0.01f);
}

int main() {
    TestPenguinFishDefinitions();
    TestPenguinFeedCriteriaAndBagExclusion();
    TestStoryProgressionAndFullCoverage();
    TestProjectionAndLanguageDetection();
    TestDockedPanelGeometry();
    std::printf("[PASS] fish_tracker_test: all assertions passed.\n");
    return 0;
}
