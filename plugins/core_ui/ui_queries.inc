// Included by plugins/core_ui/plugin.cpp (inside anonymous namespace).
// Hosts read-only UI/HUD queries on ysx.ui v1 optional tail:
//   - get_screen_fade_alpha() (pure AOB, build-agnostic)
//   - get_sea_chart_state()   (S1-verified read-only CMapMenu & CMapMenuInfoWindow snapshot)
//   - get_game_text_name()    (S1-verified read-only ItemTableData / MapIslandTable lookup)

namespace ui_queries {

constexpr uintptr_t kRvaAppPtrSlot         = 0x00D2A0E8u;

// Verified S1 g_app offsets
constexpr uintptr_t kOffMapMenuMode        = 0x010B0u; // CMapMenu+0x08: 0=local map, 1=Sea Chart
constexpr uintptr_t kOffMapMenuStateArr    = 0x01128u; // CMapMenu+0x80: state stack (12B stride)
constexpr uintptr_t kOffMapMenuStateIdx    = 0x0115Cu; // CMapMenu+0xB4: active state stack index
constexpr uintptr_t kOffMapHoveredIcon     = 0x01238u; // hovered/selected MapIcon*
constexpr uintptr_t kOffMapWinArray        = 0x01350u; // CMapMenu+0x2A8: CMapMenuWindow** array
constexpr uintptr_t kOffMapWinCount        = 0x01358u; // CMapMenu+0x2B0: uint32_t window count
constexpr uintptr_t kRvaMapInfoWinVtable   = 0x00B69B70u;
constexpr uintptr_t kOffMapCamera          = 0x01360u; // Map camera (+0x68=View4x4, +0xA8=Proj4x4)
constexpr uintptr_t kOffMapIconsA_Data     = 0x01800u;
constexpr uintptr_t kOffMapIconsA_Count    = 0x01808u;
constexpr uintptr_t kOffMapIconsB_Data     = 0x01818u;
constexpr uintptr_t kOffMapIconsB_Count    = 0x01820u;
constexpr uintptr_t kOffItemTable          = 0x20870u;
constexpr uintptr_t kOffIslandTable        = 0x20D88u;
constexpr uintptr_t kOffMainMenuMgr        = 0x1B960u;
constexpr uintptr_t kOffMainMenuShopPtr    = 0x1B9A8u;
constexpr uintptr_t kOffTalkWinPrimary     = 0x1CE88u;
constexpr uintptr_t kOffTalkWinSecondary   = 0x1CFC0u;
constexpr uintptr_t kOffTalkWinListA       = 0x1D120u;
constexpr uintptr_t kOffTalkWinListB       = 0x1D138u;
constexpr uintptr_t kOffAnnounceMgr        = 0x1D358u;
constexpr uintptr_t kOffTalkMesActiveByte  = 0x243CDu;
constexpr uintptr_t kOffFlagStorage        = 0x24558u;
constexpr uintptr_t kRvaAddAnnounce        = 0x0050CFD0u;
constexpr uintptr_t kRvaOpenMainMenu       = 0x005A15C0u;
constexpr uint32_t  kDefaultFadeVecOff     = 0x1D1E0u;
constexpr float     kDefaultAnnounceSec    = 4.5f;

struct FdkSmallString {
    const char* data;
    char        sso[4];
    uint32_t    len;
    uint32_t    cap;
    uint32_t    pad;
};
static_assert(sizeof(FdkSmallString) == 0x18);

struct NativeAnnounceEntry {
    FdkSmallString text;
    float          duration;
    uint8_t        unk1c;
    uint8_t        pad1d[3];
    uint32_t       priority;
    uint32_t       pad24;
    FdkSmallString str28;
    FdkSmallString str40;
    GameDynArray   vec58;
};
static_assert(sizeof(NativeAnnounceEntry) == 0x70);

using AddAnnounce_Fn  = void (*)(void* announce_mgr, const NativeAnnounceEntry* entry);
using OpenMainMenu_Fn = void (*)(void* main_menu_mgr, uint32_t menu_type, uint32_t flags, GameDynArray* args);

struct PendingAnnounce {
    std::string text;
    float       duration;
    int32_t     priority;
};

// Unique AOB inside ScpFadeGetAlpha: resolves g_app slot (+0x03 rel32) & FadeManager vector offset (+0x28 disp32).
constexpr const char* kFadeAlphaPattern =
    "4C 8B 05 ? ? ? ? "
    "8B CA 0F 29 74 24 30 0F 57 F6 48 8D 04 49 "
    "49 83 BC C0 ? ? ? ? 00 74 3A 48 8D 04 49 "
    "49 8B 8C C0 ? ? ? ? 48 8B 01 48 85 C0 74 26 48 8B 00 "
    "F3 0F 10 B0 30 02 00 00";

std::atomic<uintptr_t>       g_app_slot{0};
std::atomic<uint32_t>        g_fade_vec_off{0};
std::atomic<uintptr_t>       g_exe_base{0};
std::atomic<bool>            g_s1_verified{false};
std::atomic<AddAnnounce_Fn>  g_fn_add_announce{nullptr};
std::atomic<OpenMainMenu_Fn> g_fn_open_main_menu{nullptr};
std::mutex                   g_announce_mtx;
std::vector<PendingAnnounce> g_pending_announces;

using ysx_util::IsAlignedUserPtr;
inline bool IsLikelyUserPtr(uintptr_t p) { return IsAlignedUserPtr(p); }

static float SehReadScreenFadeAlpha(uintptr_t app_slot, uint32_t fade_vec_off) {
    if (!app_slot || !fade_vec_off) return 0.0f;
    __try {
        const uintptr_t g_app = *reinterpret_cast<const uintptr_t*>(app_slot);
        if (!IsLikelyUserPtr(g_app)) return 0.0f;
        const auto* app = reinterpret_cast<const uint8_t*>(g_app);
        float max_fade = 0.0f;
        for (uint32_t layer = 0; layer < 3u; ++layer) {
            const uint8_t* vec = app + fade_vec_off + static_cast<size_t>(layer) * 24u;
            const auto* data = *reinterpret_cast<const uint8_t* const* const* const*>(vec);
            const size_t count = *reinterpret_cast<const size_t*>(vec + 8);
            if (!IsLikelyUserPtr(reinterpret_cast<uintptr_t>(data)) || count == 0u || count > 32u) continue;
            for (size_t i = 0; i < count; ++i) {
                const uint8_t* const* entry = data[i];
                if (!IsLikelyUserPtr(reinterpret_cast<uintptr_t>(entry))) continue;
                const uint8_t* quad = *entry;
                if (!IsLikelyUserPtr(reinterpret_cast<uintptr_t>(quad))) continue;
                const float a = *reinterpret_cast<const float*>(quad + 0x230);
                if (a > max_fade && a <= 1.0f) max_fade = a;
            }
        }
        if (fade_vec_off >= 0x18u) {
            const float dur = *reinterpret_cast<const float*>(app + fade_vec_off - 0x0Cu);
            const float elp = *reinterpret_cast<const float*>(app + fade_vec_off - 0x08u);
            if (dur > 0.0f && elp >= 0.0f && elp < dur) {
                const float ba = *reinterpret_cast<const float*>(app + fade_vec_off - 0x18u);
                if (ba > max_fade && ba <= 1.0f) max_fade = ba;
            }
        }
        return max_fade;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0.0f;
    }
}

static bool SehCopyCString(const char* src, char* dst, size_t cap) {
    if (!dst || cap == 0 || !IsLikelyUserPtr(reinterpret_cast<uintptr_t>(src) & ~3ULL)) return false;
    __try {
        size_t n = 0;
        while (n + 1 < cap && src[n] != '\0') {
            dst[n] = src[n];
            ++n;
        }
        dst[n] = '\0';
        return n > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        dst[0] = '\0';
        return false;
    }
}

static int SehReadItemNameUtf8(uintptr_t app_slot, uint32_t item_id, char* out, size_t cap) {
    __try {
        const uintptr_t g_app = *reinterpret_cast<const uintptr_t*>(app_slot);
        if (!IsLikelyUserPtr(g_app)) return 0;
        const uintptr_t tbl = g_app + kOffItemTable;
        const auto* head = *reinterpret_cast<const uint8_t* const*>(tbl + 0x18);
        const uint8_t* node = ysx_util::FindMsvcRbTreeNode(head, item_id);
        if (!node) return 0;
        const uint32_t row_idx = *reinterpret_cast<const uint32_t*>(node + 0x20);
        const uint32_t row_cnt = *reinterpret_cast<const uint32_t*>(tbl + 0x14);
        if (row_idx >= row_cnt) return 0;

        const uintptr_t holder = *reinterpret_cast<const uintptr_t*>(tbl + 0x08);
        if (!IsLikelyUserPtr(holder)) return 0;
        const int32_t sec_idx = *reinterpret_cast<const int32_t*>(tbl + 0x10);
        if (sec_idx < 0 || sec_idx > 64) return 0;

        const uintptr_t sec_arr  = *reinterpret_cast<const uintptr_t*>(holder + 0x20);
        const uintptr_t buf_base = *reinterpret_cast<const uintptr_t*>(holder + 0x10);
        if (!IsLikelyUserPtr(sec_arr) || !IsLikelyUserPtr(buf_base)) return 0;

        const uintptr_t sec_hdr = sec_arr + static_cast<uintptr_t>(sec_idx) * 80u;
        const uint32_t data_off = *reinterpret_cast<const uint32_t*>(sec_hdr + 0x44);
        const uint32_t row_len  = *reinterpret_cast<const uint32_t*>(sec_hdr + 0x48);
        if (row_len < 16u || row_len > 1024u) return 0;

        const uintptr_t row = buf_base + data_off + static_cast<uintptr_t>(row_idx) * row_len;
        const char* name_ptr = *reinterpret_cast<const char* const*>(row + 0x08);
        return SehCopyCString(name_ptr, out, cap) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static int SehReadIslandNameUtf8(uintptr_t app_slot, uint32_t island_id, char* out, size_t cap) {
    __try {
        const uintptr_t g_app = *reinterpret_cast<const uintptr_t*>(app_slot);
        if (!IsLikelyUserPtr(g_app)) return 0;
        const uintptr_t umap     = g_app + kOffIslandTable;
        const uintptr_t end_node = *reinterpret_cast<const uintptr_t*>(umap + 0x20);
        const uintptr_t buckets  = *reinterpret_cast<const uintptr_t*>(umap + 0x30);
        const uint64_t mask      = *reinterpret_cast<const uint64_t*>(umap + 0x48);
        if (!IsLikelyUserPtr(end_node) || !IsLikelyUserPtr(buckets) || mask == 0 || mask > 0xFFFFULL) {
            return 0;
        }
        uint64_t h = 0xCBF29CE484222325ULL;
        for (int b = 0; b < 4; ++b) {
            h ^= static_cast<uint64_t>((island_id >> (b * 8)) & 0xFFu);
            h *= 0x100000001B3ULL;
        }
        const uintptr_t bkt = buckets + ((h & mask) << 4);
        const uintptr_t first = *reinterpret_cast<const uintptr_t*>(bkt + 0x00);
        uintptr_t cur = *reinterpret_cast<const uintptr_t*>(bkt + 0x08);
        for (int step = 0; step < 32 && cur != end_node; ++step) {
            if (!IsLikelyUserPtr(cur)) return 0;
            if (*reinterpret_cast<const uint32_t*>(cur + 0x10) == island_id) {
                const uintptr_t row = *reinterpret_cast<const uintptr_t*>(cur + 0x18);
                if (!IsLikelyUserPtr(row)) return 0;
                const char* name_ptr = *reinterpret_cast<const char* const*>(row + 0x08);
                return SehCopyCString(name_ptr, out, cap) ? 1 : 0;
            }
            if (cur == first) break;
            cur = *reinterpret_cast<const uintptr_t*>(cur + 0x08);
        }
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static void SehCollectIconArray(uintptr_t arr_ptr, uint64_t arr_cnt, YsXUiSeaChartState* out) {
    if (!IsLikelyUserPtr(arr_ptr) || arr_cnt == 0 || arr_cnt > 2048) return;
    const auto* ptrs = reinterpret_cast<const uintptr_t*>(arr_ptr);
    for (uint64_t i = 0; i < arr_cnt && out->island_count < 64u; ++i) {
        const uintptr_t icon = ptrs[i];
        if (!IsLikelyUserPtr(icon)) continue;
        if (*reinterpret_cast<const uint8_t*>(icon + 0x170) != 0) continue; // inactive
        if (*reinterpret_cast<const uint32_t*>(icon + 0x08) != 9u) continue; // type 9 = island icon

        const uintptr_t vis_obj = *reinterpret_cast<const uintptr_t*>(icon + 0x150);
        if (!IsLikelyUserPtr(vis_obj) || *reinterpret_cast<const uint8_t*>(vis_obj + 0xD9) == 0) continue;

        const uintptr_t info_obj = *reinterpret_cast<const uintptr_t*>(icon + 0x50);
        const uintptr_t pos_obj  = *reinterpret_cast<const uintptr_t*>(icon + 0x158);
        if (!IsLikelyUserPtr(info_obj) || !IsLikelyUserPtr(pos_obj)) continue;

        const uint32_t island_id = *reinterpret_cast<const uint32_t*>(info_obj + 0x10);
        if (island_id == 0u) continue;

        bool dup = false;
        for (uint32_t k = 0; k < out->island_count; ++k) {
            if (out->islands[k].island_id == island_id) { dup = true; break; }
        }
        if (dup) continue;

        const float wx = *reinterpret_cast<const float*>(pos_obj + 0x10C);
        const float wy = *reinterpret_cast<const float*>(pos_obj + 0x110);
        const float wz = *reinterpret_cast<const float*>(pos_obj + 0x114);
        if (!std::isfinite(wx) || !std::isfinite(wy) || !std::isfinite(wz)) continue;

        out->islands[out->island_count++] = {island_id, wx, wy, wz};
    }
}

static int SehCaptureSeaChart(uintptr_t app_slot, uintptr_t base, uint32_t fade_vec_off, YsXUiSeaChartState* out) {
    if (!app_slot || !base || !out) return 0;
    __try {
        if (SehReadScreenFadeAlpha(app_slot, fade_vec_off) > 0.02f) return 0;

        const uintptr_t g_app = *reinterpret_cast<const uintptr_t*>(app_slot);
        if (!IsLikelyUserPtr(g_app)) return 0;

        if (*reinterpret_cast<const uint32_t*>(g_app + kOffMapMenuMode) != 1u) return 0;
        const int32_t sidx = *reinterpret_cast<const int32_t*>(g_app + kOffMapMenuStateIdx);
        if (sidx < 0 || sidx >= 8) return 0;
        const uint32_t st = *reinterpret_cast<const uint32_t*>(g_app + kOffMapMenuStateArr + static_cast<uintptr_t>(sidx) * 12u);
        if (st < 3u || st > 12u) return 0;

        out->open = 1u;
        out->sub_menu_open = (st == 5u || st == 6u || st == 10u) ? 1u : 0u;
        std::memcpy(out->view, reinterpret_cast<const void*>(g_app + kOffMapCamera + 0x68), sizeof(out->view));
        std::memcpy(out->proj, reinterpret_cast<const void*>(g_app + kOffMapCamera + 0xA8), sizeof(out->proj));

        const uintptr_t hover = *reinterpret_cast<const uintptr_t*>(g_app + kOffMapHoveredIcon);
        if (IsLikelyUserPtr(hover) && *reinterpret_cast<const uint32_t*>(hover + 0x08) == 9u) {
            const uintptr_t info = *reinterpret_cast<const uintptr_t*>(hover + 0x50);
            if (IsLikelyUserPtr(info)) {
                out->hovered_island_id = *reinterpret_cast<const uint32_t*>(info + 0x10);
            }
        }

        const uintptr_t win_arr = *reinterpret_cast<const uintptr_t*>(g_app + kOffMapWinArray);
        const uint32_t  win_cnt = *reinterpret_cast<const uint32_t*>(g_app + kOffMapWinCount);
        if (IsLikelyUserPtr(win_arr) && win_cnt >= 1u && win_cnt <= 8u) {
            const uintptr_t info_win = *reinterpret_cast<const uintptr_t*>(win_arr);
            if (IsLikelyUserPtr(info_win) && *reinterpret_cast<const uintptr_t*>(info_win) == base + kRvaMapInfoWinVtable) {
                const uintptr_t lay  = *reinterpret_cast<const uintptr_t*>(info_win + 0x08);
                const uintptr_t root = *reinterpret_cast<const uintptr_t*>(info_win + 0x10);
                const uintptr_t wwid = *reinterpret_cast<const uintptr_t*>(info_win + 0x18);
                if (IsLikelyUserPtr(lay) && IsLikelyUserPtr(root) && IsLikelyUserPtr(wwid)) {
                    const bool lay_vis = (*reinterpret_cast<const uint8_t*>(lay + 0xD9) != 0u);
                    bool faded_in = false;
                    const uintptr_t anim_mgr = *reinterpret_cast<const uintptr_t*>(lay + 0xC8);
                    if (lay_vis && IsLikelyUserPtr(anim_mgr)) {
                        const uintptr_t clips = *reinterpret_cast<const uintptr_t*>(anim_mgr + 0x00);
                        const uint64_t  ccnt  = *reinterpret_cast<const uint64_t*>(anim_mgr + 0x08);
                        if (IsLikelyUserPtr(clips) && ccnt > 0u && ccnt <= 16u) {
                            const auto* clip_ptrs = reinterpret_cast<const uintptr_t*>(clips);
                            for (uint64_t ci = 0; ci < ccnt; ++ci) {
                                const uintptr_t clip = clip_ptrs[ci];
                                if (!IsLikelyUserPtr(clip)) continue;
                                const char* cname = *reinterpret_cast<const char* const*>(clip);
                                if (IsLikelyUserPtr(reinterpret_cast<uintptr_t>(cname) & ~3ULL) &&
                                    cname[0] == 'F' && cname[1] == 'a' && cname[2] == 'd' &&
                                    cname[3] == 'e' && cname[4] == 'I' && cname[5] == 'n' && cname[6] == '\0') {
                                    const float ctime  = *reinterpret_cast<const float*>(clip + 0x20);
                                    const float cspeed = *reinterpret_cast<const float*>(clip + 0x24);
                                    faded_in = (cspeed > 0.0f) || (ctime >= 0.08f);
                                    break;
                                }
                            }
                        }
                    }
                    out->info_win_open = (lay_vis && faded_in && !out->sub_menu_open) ? 1u : 0u;
                    out->info_root_x = *reinterpret_cast<const float*>(root + 0x10C);
                    out->info_root_y = *reinterpret_cast<const float*>(root + 0x110);
                    out->info_win_x  = *reinterpret_cast<const float*>(wwid + 0x10C);
                    out->info_win_y  = *reinterpret_cast<const float*>(wwid + 0x110);
                    out->info_win_w  = *reinterpret_cast<const float*>(wwid + 0x328);
                    out->info_win_h  = *reinterpret_cast<const float*>(wwid + 0x32C);
                }
            }
        }

        SehCollectIconArray(*reinterpret_cast<const uintptr_t*>(g_app + kOffMapIconsA_Data),
                            *reinterpret_cast<const uint64_t*>(g_app + kOffMapIconsA_Count), out);
        SehCollectIconArray(*reinterpret_cast<const uintptr_t*>(g_app + kOffMapIconsB_Data),
                            *reinterpret_cast<const uint64_t*>(g_app + kOffMapIconsB_Count), out);
        if (out->island_count == 0u && !out->info_win_open) {
            out->open = 0u;
            return 0;
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void Init(const YsXModHostAPI* api) {
    const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    g_exe_base.store(base, std::memory_order_release);
    const bool s1_ok = ysx_util::VerifyS1PeImage(base);
    g_s1_verified.store(s1_ok, std::memory_order_release);

    uintptr_t app_slot = 0;
    uint32_t fade_off = 0;
    if (api && api->scan_text) {
        size_t hits = 0;
        const uintptr_t site = api->scan_text("CoreUi_FadeAlpha", kFadeAlphaPattern, &hits);
        if (site && hits == 1) {
            app_slot = ResolveRipMemTarget(site, 3, 7);
            uint32_t off = 0;
            std::memcpy(&off, reinterpret_cast<const void*>(site + 0x28), sizeof(off));
            if (off >= 0x18u && off < 0x100000u) fade_off = off;
        }
    }
    if (!app_slot && s1_ok) app_slot = base + kRvaAppPtrSlot;
    if (!fade_off && s1_ok) fade_off = kDefaultFadeVecOff;

    g_app_slot.store(app_slot, std::memory_order_release);
    g_fade_vec_off.store(fade_off, std::memory_order_release);

    AddAnnounce_Fn fn_ann = nullptr;
    OpenMainMenu_Fn fn_open = nullptr;
    if (s1_ok) {
        static constexpr uint8_t kAnnPrologue[14] = {
            0x40,0x55,0x41,0x54,0x41,0x57,0x48,0x8D,0xAC,0x24,0xC0,0xFE,0xFF,0xFF
        };
        static constexpr uint8_t kOpenPrologue[15] = {
            0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18
        };
        const auto* ann_p = reinterpret_cast<const void*>(base + kRvaAddAnnounce);
        if (ysx_patch::IsReadable(ann_p, sizeof(kAnnPrologue)) &&
            std::memcmp(ann_p, kAnnPrologue, sizeof(kAnnPrologue)) == 0) {
            fn_ann = reinterpret_cast<AddAnnounce_Fn>(base + kRvaAddAnnounce);
        }
        const auto* open_p = reinterpret_cast<const void*>(base + kRvaOpenMainMenu);
        if (ysx_patch::IsReadable(open_p, sizeof(kOpenPrologue)) &&
            std::memcmp(open_p, kOpenPrologue, sizeof(kOpenPrologue)) == 0) {
            fn_open = reinterpret_cast<OpenMainMenu_Fn>(base + kRvaOpenMainMenu);
        }
    }
    g_fn_add_announce.store(fn_ann, std::memory_order_release);
    g_fn_open_main_menu.store(fn_open, std::memory_order_release);
}

void Shutdown() {
    g_s1_verified.store(false, std::memory_order_release);
    g_fn_add_announce.store(nullptr, std::memory_order_release);
    g_fn_open_main_menu.store(nullptr, std::memory_order_release);
    g_app_slot.store(0, std::memory_order_release);
    g_fade_vec_off.store(0, std::memory_order_release);
    g_exe_base.store(0, std::memory_order_release);
    std::lock_guard<std::mutex> lk(g_announce_mtx);
    g_pending_announces.clear();
}

static int SehPushAnnounce(uintptr_t app_slot, AddAnnounce_Fn fn_add,
                           const char* utf8_text, float duration_sec, int32_t priority) {
    if (!app_slot || !fn_add || !utf8_text || !utf8_text[0]) return 0;
    __try {
        const uintptr_t g_app = *reinterpret_cast<const uintptr_t*>(app_slot);
        if (!IsLikelyUserPtr(g_app)) return 0;
        // AnnounceMgr::AddAnnounce ignores messages when Flag 38 (0x26) is set.
        auto* flag_storage = reinterpret_cast<void*>(g_app + kOffFlagStorage);
        auto** vtbl = *reinterpret_cast<void***>(flag_storage);
        if (IsLikelyUserPtr(reinterpret_cast<uintptr_t>(vtbl)) && vtbl[1]) {
            using ReadFlag_Fn = uint8_t (*)(void*, uint32_t);
            if (reinterpret_cast<ReadFlag_Fn>(vtbl[1])(flag_storage, 38u) != 0) return 0;
        }
        NativeAnnounceEntry entry{};
        const size_t n = std::strlen(utf8_text);
        entry.text.data = utf8_text;
        entry.text.len  = static_cast<uint32_t>(n);
        entry.text.cap  = static_cast<uint32_t>(n + 1);
        entry.duration  = (duration_sec > 0.0f && std::isfinite(duration_sec)) ? duration_sec : kDefaultAnnounceSec;
        entry.unk1c     = 0;
        entry.priority  = priority >= 0 ? static_cast<uint32_t>(priority) : 0u;
        fn_add(reinterpret_cast<void*>(g_app + kOffAnnounceMgr), &entry);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void PumpPendingAnnounces() {
    std::vector<PendingAnnounce> batch;
    {
        std::lock_guard<std::mutex> lk(g_announce_mtx);
        if (g_pending_announces.empty()) return;
        batch.swap(g_pending_announces);
    }
    const uintptr_t app_slot = g_app_slot.load(std::memory_order_acquire);
    const AddAnnounce_Fn fn_add = g_fn_add_announce.load(std::memory_order_acquire);
    if (!app_slot || !fn_add) return;
    for (const auto& item : batch) {
        SehPushAnnounce(app_slot, fn_add, item.text.c_str(), item.duration, item.priority);
    }
}

int Svc_ShowAnnounce(const char* utf8_text, float duration_sec, int32_t priority) {
    if (!utf8_text || !utf8_text[0] || !g_s1_verified.load(std::memory_order_acquire)) return 0;
    const uintptr_t app_slot = g_app_slot.load(std::memory_order_acquire);
    const AddAnnounce_Fn fn_add = g_fn_add_announce.load(std::memory_order_acquire);
    if (!app_slot || !fn_add) return 0;
    if (GetCurrentThreadId() == save_prompt::mainThread) {
        return SehPushAnnounce(app_slot, fn_add, utf8_text, duration_sec, priority);
    }
    std::lock_guard<std::mutex> lk(g_announce_mtx);
    if (g_pending_announces.size() >= 16u) return 0;
    g_pending_announces.push_back({utf8_text, duration_sec, priority});
    return 1;
}

// Mirrors native MesClose(0xFFFF, immediate=0) (S1 @ 0x14049428E..0x140494365)
// so an active NPC greeting box does not linger over a newly opened shop UI.
static void SehCloseTalkWindows(uintptr_t g_app) {
    using CloseTalk_Fn    = void (*)(void*, uint8_t);
    using IsTalkClosed_Fn = uint8_t (*)(void*);

    auto close_one = [](void* obj, bool check_closed) {
        if (!IsLikelyUserPtr(reinterpret_cast<uintptr_t>(obj))) return;
        auto** vt = *reinterpret_cast<void***>(obj);
        if (!IsLikelyUserPtr(reinterpret_cast<uintptr_t>(vt))) return;
        if (check_closed) {
            if (!IsLikelyUserPtr(reinterpret_cast<uintptr_t>(vt[10]))) return;
            if (reinterpret_cast<IsTalkClosed_Fn>(vt[10])(obj) != 0) return;
        }
        if (IsLikelyUserPtr(reinterpret_cast<uintptr_t>(vt[8]))) {
            reinterpret_cast<CloseTalk_Fn>(vt[8])(obj, 1u);
        }
    };

    *reinterpret_cast<uint8_t*>(g_app + kOffTalkMesActiveByte) = 0u;
    for (uintptr_t list_off : {kOffTalkWinListA, kOffTalkWinListB}) {
        const uintptr_t data = *reinterpret_cast<const uintptr_t*>(g_app + list_off);
        const uint64_t  cnt  = *reinterpret_cast<const uint64_t*>(g_app + list_off + 8u);
        if (!IsLikelyUserPtr(data) || cnt == 0u || cnt > 32u) continue;
        auto* ptrs = reinterpret_cast<void* const*>(data);
        for (uint64_t i = 0; i < cnt; ++i) close_one(ptrs[i], false);
    }
    close_one(reinterpret_cast<void*>(g_app + kOffTalkWinSecondary), false);
    close_one(reinterpret_cast<void*>(g_app + kOffTalkWinPrimary), true);
}

static int SehOpenShopMenu(uintptr_t app_slot, OpenMainMenu_Fn fn_open, uint32_t shop_id) {
    if (!app_slot || !fn_open || shop_id == 0u) return 0;
    __try {
        const uintptr_t g_app = *reinterpret_cast<const uintptr_t*>(app_slot);
        if (!IsLikelyUserPtr(g_app)) return 0;
        auto* mgr = reinterpret_cast<uint8_t*>(g_app + kOffMainMenuMgr);
        if (*reinterpret_cast<const uint32_t*>(mgr) != 0u) return 0;
        if (*reinterpret_cast<const uint8_t*>(mgr + 0x114) != 0u) return 0;
        if (!*reinterpret_cast<void* const*>(g_app + kOffMainMenuShopPtr)) return 0;
        uint32_t shop_args[2] = {shop_id, 0u};
        GameDynArray dyn{shop_args, 2u, 2u};
        fn_open(mgr, 8u, 0u, &dyn);
        if (*reinterpret_cast<const uint32_t*>(mgr) == 0u) return 0;
        SehCloseTalkWindows(g_app);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

int Svc_OpenShopMenu(uint32_t shop_id) {
    if (!shop_id || !g_s1_verified.load(std::memory_order_acquire)) return 0;
    return SehOpenShopMenu(g_app_slot.load(std::memory_order_acquire),
                           g_fn_open_main_menu.load(std::memory_order_acquire), shop_id);
}

static int SehIsMainMenuOpen(uintptr_t app_slot) {
    if (!app_slot) return 0;
    __try {
        const uintptr_t g_app = *reinterpret_cast<const uintptr_t*>(app_slot);
        if (!IsLikelyUserPtr(g_app)) return 0;
        return (*reinterpret_cast<const uint32_t*>(g_app + kOffMainMenuMgr) != 0u) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

int Svc_IsMainMenuOpen() {
    if (!g_s1_verified.load(std::memory_order_acquire)) return 0;
    return SehIsMainMenuOpen(g_app_slot.load(std::memory_order_acquire));
}

float Svc_GetScreenFadeAlpha() {
    return SehReadScreenFadeAlpha(g_app_slot.load(std::memory_order_acquire),
                                  g_fade_vec_off.load(std::memory_order_acquire));
}

int Svc_GetSeaChartState(YsXUiSeaChartState* out_state) {
    if (!out_state || out_state->struct_size < sizeof(YsXUiSeaChartState)) return 0;
    const uint32_t sz = out_state->struct_size;
    std::memset(out_state, 0, sizeof(YsXUiSeaChartState));
    out_state->struct_size = sz;
    if (!g_s1_verified.load(std::memory_order_acquire)) return 0;
    return SehCaptureSeaChart(g_app_slot.load(std::memory_order_acquire),
                              g_exe_base.load(std::memory_order_acquire),
                              g_fade_vec_off.load(std::memory_order_acquire),
                              out_state);
}

int Svc_GetGameTextName(uint32_t kind, uint32_t id, char* out_utf8, size_t out_cap) {
    if (!out_utf8 || out_cap == 0) return 0;
    out_utf8[0] = '\0';
    if (!g_s1_verified.load(std::memory_order_acquire)) return 0;
    const uintptr_t app_slot = g_app_slot.load(std::memory_order_acquire);
    if (!app_slot) return 0;
    if (kind == YSX_UI_TEXT_ITEM) return SehReadItemNameUtf8(app_slot, id, out_utf8, out_cap);
    if (kind == YSX_UI_TEXT_ISLAND) return SehReadIslandNameUtf8(app_slot, id, out_utf8, out_cap);
    return 0;
}

} // namespace ui_queries
