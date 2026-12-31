#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace fish_tracker {

// All 39 fish species feedable to the Penguin (verified from system.dat::FishSelectChoise).
// Note: item 7829 (Megalofang) cannot be fed to the penguin and is intentionally omitted.
struct PenguinFishDef {
    uint32_t item_id;
    uint32_t fed_flag;
    const char* fallback_name;
};

constexpr size_t kPenguinFishCount = 39;
constexpr size_t kOnyxTunaIndex = 28; // item 7828, fed_flag 7468 (open sea tuna spots only)
constexpr uint64_t kAllPenguinFishMask = (1ULL << kPenguinFishCount) - 1ULL;

constexpr PenguinFishDef kPenguinFish[kPenguinFishCount] = {
    {7800u, 7440u, "Sadina"},          // [ 0]
    {7801u, 7441u, "Saman"},           // [ 1]
    {7802u, 7442u, "Soldier Crab"},    // [ 2]
    {7803u, 7443u, "Marine Amana"},    // [ 3]
    {7804u, 7444u, "Ryunga"},          // [ 4]
    {7805u, 7445u, "Obelia Herring"},  // [ 5]
    {7806u, 7446u, "Boleh"},           // [ 6]
    {7807u, 7447u, "Robushu"},         // [ 7]
    {7808u, 7448u, "North Tuna"},      // [ 8]
    {7809u, 7449u, "Purch"},           // [ 9]
    {7810u, 7450u, "Jumpi"},           // [10]
    {7811u, 7451u, "Mud Wells"},       // [11]
    {7812u, 7452u, "Rowana"},          // [12]
    {7813u, 7453u, "Blue Saddie"},     // [13]
    {7814u, 7454u, "Glass Corp"},      // [14]
    {7815u, 7455u, "Mercenary Crab"},  // [15]
    {7816u, 7456u, "Sunny Saman"},     // [16]
    {7817u, 7457u, "Hineria"},         // [17]
    {7818u, 7458u, "Queen Boleh"},     // [18]
    {7819u, 7459u, "Ponffer"},         // [19]
    {7820u, 7460u, "Aqua Marina"},     // [20]
    {7821u, 7461u, "Calamitis"},       // [21]
    {7822u, 7462u, "General Crab"},    // [22]
    {7823u, 7463u, "Gold Borsas"},     // [23]
    {7824u, 7464u, "Cobalt Corp"},     // [24]
    {7825u, 7465u, "Empress Saman"},   // [25]
    {7826u, 7466u, "Murgleys"},        // [26]
    {7827u, 7467u, "Wishstar"},        // [27]
    {7828u, 7468u, "Onyx Tuna"},       // [28] (sea-only)
    {7830u, 7477u, "Obelia Shrimp"},   // [29]
    {7831u, 7478u, "Kily"},            // [30]
    {7832u, 7479u, "Hamia"},           // [31]
    {7833u, 7480u, "Varfru"},          // [32]
    {7834u, 7481u, "Squilla"},         // [33]
    {7835u, 7482u, "Nemora Hermia"},   // [34]
    {7836u, 7483u, "Grand Lobster"},   // [35]
    {7837u, 7484u, "Kaleidocorp"},     // [36]
    {7838u, 7485u, "Angeles"},         // [37]
    {7839u, 7486u, "Nautilus"},        // [38]
};

// Story-progression-aware island fishing spot bitmasks (derived from all scene JSONs + FishingSpot + MapInfoTable).
// start_flag != 0 => active only when flag is set; end_flag != 0 => active only while flag is clear.
struct IslandFishRule {
    uint32_t island_id;
    uint32_t start_flag;
    uint32_t end_flag;
    uint64_t fish_mask;
};

constexpr IslandFishRule kIslandFishRules[] = {
    {   23u,    0u,    0u, 0x0000000814ULL}, // Dieback Isle (3)
    {   24u,    0u,    0u, 0x000000000BULL}, // Lecto Island (3)
    {   25u,    0u,    0u, 0x000000001DULL}, // Termina Island (4)
    {   26u,    0u,    0u, 0x000000002AULL}, // Fishscale Island (3)
    {   27u,    0u, 3730u, 0x0000000025ULL}, // Carnac (3, until GF_EV_10_14_03_END)
    {   28u,    0u, 2907u, 0x000000002CULL}, // Balta Island (3, before GF_EV_07_06_00_END)
    {   28u, 2907u,    0u, 0x08208E842CULL}, // Balta Island (11, from GF_EV_07_06_00_END)
    {   29u,    0u,    0u, 0x0000000065ULL}, // Inlet Isle (4)
    {   30u,    0u,    0u, 0x0000000105ULL}, // Great Tidal Reef (3)
    {   31u,    0u,    0u, 0x000000026AULL}, // Anchor Island (5)
    {   32u,    0u,    0u, 0x0000000082ULL}, // Breezy Isle (2)
    {   33u,    0u,    0u, 0x0000000046ULL}, // Krangal Island (3)
    {   34u,    0u,    0u, 0x00C000A955ULL}, // Fuling Island (10)
    {   35u,    0u,    0u, 0x0AA0200000ULL}, // Gigantavis Isle (5)
    {   36u,    0u,    0u, 0x0000001E94ULL}, // Haze Island (7)
    {   36u, 3500u,    0u, 0x0000828400ULL}, // Haze Island (+4 from GF_EV_09_00_00_END)
    {   37u,    0u,    0u, 0x0300E28E04ULL}, // Serenes Island (11)
    {   38u,    0u,    0u, 0x00000021C2ULL}, // Hidden Isle (5)
    {   39u,    0u,    0u, 0x0000018A04ULL}, // Odd Rock Isle (5)
    {   40u,    0u,    0u, 0x0200012100ULL}, // Outcast Isle (4)
    {   41u,    0u,    0u, 0x000000F95CULL}, // Kalon Island (10)
    {   42u,    0u,    0u, 0x0080008C44ULL}, // Moonview Isle (6)
    {   43u,    0u,    0u, 0x00200143F3ULL}, // Falun Island (11)
    {   44u,    0u,    0u, 0x0080010102ULL}, // Raufos Island (4)
    {   45u,    0u,    0u, 0x0600001400ULL}, // Sprout Atoll (4)
    {   46u,    0u,    0u, 0x0880008240ULL}, // Eversummer Isle (5)
    {   47u,    0u,    0u, 0x014006442AULL}, // Orlen Islands (9)
    {   48u,    0u,    0u, 0x028003F482ULL}, // Ruined Capital of Ribe (11)
    {   50u,    0u,    0u, 0x00000A8000ULL}, // Grotto Isle (3)
    {   51u,    0u,    0u, 0x1EE08E5C50ULL}, // Dvergr Coast (17)
    {   52u,    0u,    0u, 0x00C18EB000ULL}, // Grugal Fortress (10)
    {   54u,    0u,    0u, 0x2A07D00000ULL}, // Giant's Hand Island (9)
    {   55u,    0u,    0u, 0x0406300000ULL}, // Crescent Moons Isle (5)
    {   56u,    0u,    0u, 0x4006580000ULL}, // Jötunn Island (6)
    {   57u,    0u,    0u, 0x000015A100ULL}, // Soleil Island (6)
    {   58u,    0u,    0u, 0x0000C08004ULL}, // Redsand Isle (4)
    {   59u,    0u,    0u, 0x7FE3FFFFFFULL}, // Seabed Temple of Ægir (36)
    {   60u,    0u,    0u, 0x7FEFFFFFFEULL}, // Viewpoint Isle (37)
    {   60u,    0u, 3500u, 0x000000000DULL}, // Viewpoint Isle (3, before GF_EV_09_00_00_END)
    {   60u, 3500u,    0u, 0x008001040DULL}, // Viewpoint Isle (6, from GF_EV_09_00_00_END)
    {10000u,    0u,    0u, 0x10E100400FULL}, // Öland Island - East End (10)
    {10001u,    0u,    0u, 0x03C0001000ULL}, // Öland Island - Midland (5)
    {10002u,    0u,    0u, 0x1140004000ULL}, // Öland Island - Woodland (4)
    {10003u,    0u,    0u, 0x3DC1840400ULL}, // Öland Island - West End (11)
    {10004u,    0u,    0u, 0x648A000000ULL}, // Öland Island - Remote Isle (6)
};

inline const char* FallbackIslandName(uint32_t island_id) {
    switch (island_id) {
        case 23u: return "Dieback Isle";
        case 24u: return "Lecto Island";
        case 25u: return "Termina Island";
        case 26u: return "Fishscale Island";
        case 27u: return "Carnac";
        case 28u: return "Balta Island";
        case 29u: return "Inlet Isle";
        case 30u: return "Great Tidal Reef";
        case 31u: return "Anchor Island";
        case 32u: return "Breezy Isle";
        case 33u: return "Krangal Island";
        case 34u: return "Fuling Island";
        case 35u: return "Gigantavis Isle";
        case 36u: return "Haze Island";
        case 37u: return "Serenes Island";
        case 38u: return "Hidden Isle";
        case 39u: return "Odd Rock Isle";
        case 40u: return "Outcast Isle";
        case 41u: return "Kalon Island";
        case 42u: return "Moonview Isle";
        case 43u: return "Falun Island";
        case 44u: return "Raufos Island";
        case 45u: return "Sprout Atoll";
        case 46u: return "Eversummer Isle";
        case 47u: return "Orlen Islands";
        case 48u: return "Ruined Capital of Ribe";
        case 50u: return "Grotto Isle";
        case 51u: return "Dvergr Coast";
        case 52u: return "Grugal Fortress";
        case 54u: return "Giant's Hand Island";
        case 55u: return "Crescent Moons Isle";
        case 56u: return "Jotunn Island";
        case 57u: return "Soleil Island";
        case 58u: return "Redsand Isle";
        case 59u: return "Seabed Temple of Aegir";
        case 60u: return "Viewpoint Isle";
        case 10000u: return "Oland Island - East End";
        case 10001u: return "Oland Island - Midland";
        case 10002u: return "Oland Island - Woodland";
        case 10003u: return "Oland Island - West End";
        case 10004u: return "Oland Island - Remote Isle";
        default: return "";
    }
}

inline int PopCount64(uint64_t v) {
    int c = 0;
    while (v) {
        v &= (v - 1ULL);
        ++c;
    }
    return c;
}

struct FishProgress {
    uint64_t fed_mask = 0;          // Already fed to penguin (flag == 1)
    uint64_t in_bag_unfed_mask = 0; // Not fed yet (flag == 0), currently in inventory (count > 0)
    uint64_t missing_unfed_mask = 0;// Not fed yet (flag == 0), NOT in inventory (count == 0)
    int fed_count = 0;
    int in_bag_unfed_count = 0;
    int missing_unfed_count = 0;
};

template <typename FlagFn, typename CountFn>
inline FishProgress ComputeFishProgress(FlagFn&& is_flag_set, CountFn&& get_item_count) {
    FishProgress p{};
    for (size_t i = 0; i < kPenguinFishCount; ++i) {
        const uint64_t bit = 1ULL << i;
        if (is_flag_set(kPenguinFish[i].fed_flag)) {
            p.fed_mask |= bit;
        } else if (get_item_count(kPenguinFish[i].item_id) > 0u) {
            p.in_bag_unfed_mask |= bit;
        } else {
            p.missing_unfed_mask |= bit;
        }
    }
    p.fed_count = PopCount64(p.fed_mask);
    p.in_bag_unfed_count = PopCount64(p.in_bag_unfed_mask);
    p.missing_unfed_count = PopCount64(p.missing_unfed_mask);
    return p;
}

template <typename FlagFn>
inline uint64_t GetIslandFishMask(uint32_t island_id, bool use_story_filter, FlagFn&& is_flag_set) {
    uint64_t mask = 0;
    for (const auto& r : kIslandFishRules) {
        if (r.island_id != island_id) continue;
        if (use_story_filter) {
            if (r.start_flag != 0u && !is_flag_set(r.start_flag)) continue;
            if (r.end_flag != 0u && is_flag_set(r.end_flag)) continue;
        }
        mask |= r.fish_mask;
    }
    return mask;
}

// Matches engine 0x14075FB20 (row-major View * Proj, row-vector * M, NDC -> top-down pixels).
inline bool ProjectWorldToScreen(const float view[16], const float proj[16],
                                 float wx, float wy, float wz,
                                 int screen_w, int screen_h,
                                 float& out_x, float& out_y) {
    if (screen_w <= 0 || screen_h <= 0) return false;
    float vp[16]{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            vp[r * 4 + c] =
                view[r * 4 + 0] * proj[0 * 4 + c] +
                view[r * 4 + 1] * proj[1 * 4 + c] +
                view[r * 4 + 2] * proj[2 * 4 + c] +
                view[r * 4 + 3] * proj[3 * 4 + c];
        }
    }
    const float cx = wx * vp[0] + wy * vp[4] + wz * vp[8]  + vp[12];
    const float cy = wx * vp[1] + wy * vp[5] + wz * vp[9]  + vp[13];
    const float cw = wx * vp[3] + wy * vp[7] + wz * vp[11] + vp[15];
    if (!std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(cw) || cw <= 1e-4f) {
        return false;
    }
    const float nx = (cx / cw) * 0.5f + 0.5f;
    const float ny = 0.5f - (cy / cw) * 0.5f;
    if (!std::isfinite(nx) || !std::isfinite(ny)) return false;
    out_x = nx * static_cast<float>(screen_w);
    out_y = ny * static_cast<float>(screen_h);
    return true;
}

enum class UiLang { En, Zh, Ja };

// Infers display language purely from live in-game UTF-8 item text (no external locale files required).
inline UiLang DetectUiLangFromUtf8(const char* s) {
    if (!s || !*s) return UiLang::En;
    bool has_cjk = false;
    bool has_kana = false;
    for (const auto* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) {
        if (p[0] == 0xE3 && p[1] >= 0x81 && p[1] <= 0x83 && p[2] >= 0x80) {
            has_kana = true;
        } else if (p[0] >= 0xE4 && p[0] <= 0xE9 && p[1] >= 0x80 && p[2] >= 0x80) {
            has_cjk = true;
        }
    }
    if (has_kana) return UiLang::Ja;
    if (has_cjk) return UiLang::Zh;
    return UiLang::En;
}

// Native mapmenu_window.lay / ui_win02.dds geometry in 1920x1080 virtual safe-frame pixels.
constexpr float kMapWinFrameInsetX     = 11.0f;  // ui_win02 brass outer wall inset from Window quad
constexpr float kMapWinFrameInsetBot   = 18.0f;  // ui_win02 bottom brass trim inset from Window bottom
constexpr float kMapWinDefaultRootX    = 330.0f; // CMapMenuInfoWindow root.pos.x
constexpr float kMapWinDefaultRootY    = 310.0f; // CMapMenuInfoWindow root.pos.y
constexpr float kMapWinDefaultWidth    = 500.0f; // Window widget width
constexpr float kMapWinStandaloneTopY  = 206.0f; // Cleanly below SearchRate oval (centered y=170)
constexpr float kMapWinTextInsetRef    = 59.0f;  // Aligns with native Param Text (-180) and Num (+180)

struct MapWindowBox {
    bool open = false;
    float root_x = kMapWinDefaultRootX;
    float root_y = kMapWinDefaultRootY;
    float win_x = 0.0f;
    float win_y = -96.0f;
    float win_w = kMapWinDefaultWidth;
    float win_h = 320.0f;
};

struct DockedPanelRect {
    float left_ref = 0.0f;
    float top_ref = 0.0f;
    float width_ref = 0.0f;
    bool attached_to_window = false;
};

// Computes 1920x1080 reference placement for the Sea Chart fish panel so it either
// extends the native island info board seamlessly or sits cleanly below SearchRate.
inline DockedPanelRect ComputeDockedPanelRect(const MapWindowBox& win, float panel_h_ref) {
    DockedPanelRect r{};
    const bool valid_box = win.open &&
                           std::isfinite(win.root_x) && std::isfinite(win.root_y) &&
                           std::isfinite(win.win_x)  && std::isfinite(win.win_y) &&
                           std::isfinite(win.win_w)  && std::isfinite(win.win_h) &&
                           win.win_w >= 260.0f && win.win_w <= 960.0f &&
                           win.win_h >= 60.0f  && win.win_h <= 720.0f;
    if (valid_box) {
        r.left_ref = win.root_x + win.win_x - win.win_w * 0.5f + kMapWinFrameInsetX;
        r.width_ref = win.win_w - kMapWinFrameInsetX * 2.0f;
        r.top_ref = win.root_y + win.win_y + win.win_h - kMapWinFrameInsetBot;
        r.attached_to_window = true;
    } else {
        r.left_ref = kMapWinDefaultRootX - kMapWinDefaultWidth * 0.5f + kMapWinFrameInsetX;
        r.width_ref = kMapWinDefaultWidth - kMapWinFrameInsetX * 2.0f;
        r.top_ref = kMapWinStandaloneTopY;
        r.attached_to_window = false;
    }
    if (panel_h_ref > 0.0f && r.top_ref + panel_h_ref > 1068.0f) {
        r.top_ref = 1068.0f - panel_h_ref;
        if (r.top_ref < 16.0f) r.top_ref = 16.0f;
    }
    return r;
}

} // namespace fish_tracker
