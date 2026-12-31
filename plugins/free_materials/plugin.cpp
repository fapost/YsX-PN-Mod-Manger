#define NOMINMAX
#include <windows.h>
#include "ysx_mod_plugin.h"
#include "ysx_plugin_util.h"
#include <array>
#include <cstring>
#include <mutex>
#include <vector>

namespace {
using U = uint32_t;
using Costs = std::array<U, 12>;
struct Change {
    U row, id;
    Costs before, after;
};
struct Table {
    U offset, count, stride, cost;
    uint64_t fingerprint;
    const char* name;
    U* applied = nullptr;
    std::vector<Change> changes;
};
Table recipes{0, 1081, 15, 3, 0x3b12d7aca97f4abcULL, "RecipeTableData"};
Table ships{0, 168, 76, 38, 0x2d403c1412ae06f3ULL, "ShipPowerUpPlan"};
const YsXModHostAPI* host;
uintptr_t root;
std::mutex gate;
bool enabled;
ULONGLONG nextCheck;

bool Upgrade(U i) {
    return (329 <= i && i <= 440) || (466 <= i && i <= 473) || (782 <= i && i <= 803);
}

bool Exchange(U i) {
    return (135 <= i && i <= 198) || (200 <= i && i <= 209) || i == 804 ||
           (828 <= i && i <= 965) || (1052 <= i && i <= 1058) || i == 1072;
}

bool Barter(U i) {
    // BUY_GOLD_RSC only. Some rows share the gold shop, so keep its price.
    static constexpr U spans[][2] = {
        {19,28}, {103,103}, {114,117}, {130,134}, {274,281}, {283,284}, {286,288}, {290,291},
        {293,294}, {296,298}, {300,301}, {303,309}, {311,324}, {327,328}, {441,441}, {443,443},
        {445,445}, {447,447}, {451,465}, {480,486}, {488,488}, {495,495}, {503,503}, {511,512},
        {514,514}, {527,527}, {529,537}, {539,560}, {585,586}, {589,595}, {599,599}, {601,603},
        {605,607}, {805,805}, {1059,1064}, {1066,1068}, {1070,1071}, {1074,1080}
    };
    for (const auto& span : spans)
        if (i >= span[0] && i <= span[1]) return true;
    return false;
}

// Row ranges are applied only after the ID and cost fingerprint matches.
bool Plan(Table& t, U* rows) {
    uint64_t hash = 14695981039346656037ULL;
    t.changes.clear();
    for (U i = 0; i < t.count; ++i) {
        U* r = rows + i * t.stride;
        auto mix = [&](U v) { hash = (hash ^ v) * 1099511628211ULL; };
        mix(r[0]);
        bool ship = t.cost == 38;
        for (U j = ship ? 38 : 1; j < (ship ? 52u : 15u); ++j) mix(r[j]);
        bool gear = !ship && Upgrade(i);
        bool barter = !ship && r[1] == 103 && Barter(i);
        if (!ship && !gear && !Exchange(i) && !barter && r[1] != 104) continue;
        Costs before, after{};
        std::memcpy(before.data(), r + t.cost, sizeof(before));
        size_t dst = 0;
        for (size_t j = 0; j < before.size(); j += 2) {
            U item = before[j];
            if (item == 2051 || item == 2052 || (gear && item >= 5000 && item < 6000)) {
                after[dst++] = item;
                after[dst++] = before[j + 1];
            }
        }
        if (before != after) t.changes.push_back({i, r[0], before, after});
    }
    if (hash == t.fingerprint) return true;
    t.changes.clear();
    return false;
}

bool Writable(U* rows, size_t bytes) {
    MEMORY_BASIC_INFORMATION m{};
    if (!VirtualQuery(rows, &m, sizeof(m)) || m.State != MEM_COMMIT || m.Protect != PAGE_READWRITE) return false;
    return reinterpret_cast<uintptr_t>(rows) - reinterpret_cast<uintptr_t>(m.BaseAddress) + bytes <= m.RegionSize;
}

// The S1 table manager holds a single named section and a separate raw-data pointer.
U* Locate(const Table& t) {
    auto base = *reinterpret_cast<uintptr_t*>(root);
    if (!base) return nullptr;
    auto manager = base + t.offset;
    auto file = *reinterpret_cast<uintptr_t*>(manager + 8);
    if (!file || *reinterpret_cast<U*>(manager + 16) || *reinterpret_cast<U*>(manager + 20) != t.count)
        return nullptr;
    auto header = *reinterpret_cast<U**>(file + 32);
    auto data = *reinterpret_cast<U**>(file + 16);
    if (!header || !data || header[17] != 88 || header[18] != t.stride * 4 || header[19] != t.count ||
        std::memcmp(header, t.name, std::strlen(t.name) + 1)) return nullptr;
    U* rows = data + 22;
    return Writable(rows, t.stride * t.count * 4) ? rows : nullptr;
}

bool Update(Table& t, U* rows, bool on) {
    if (!rows) return false;
    if (t.applied == rows && on) {
        bool unchanged = true;
        bool reloaded = true;
        for (const auto& c : t.changes) {
            U* r = rows + c.row * t.stride;
            if (*r != c.id) return false;
            unchanged &= !std::memcmp(r + t.cost, c.after.data(), sizeof(Costs));
            reloaded &= !std::memcmp(r + t.cost, c.before.data(), sizeof(Costs));
        }
        if (unchanged || !reloaded) return unchanged;
        t.applied = nullptr;
    }
    if (t.applied != rows) {
        t.applied = nullptr;
        if (!on) return true;
        if (!Plan(t, rows)) return false;
    }
    bool clean = true;
    for (const auto& c : t.changes) {
        U* r = rows + c.row * t.stride;
        auto& from = on ? c.before : c.after;
        auto& to = on ? c.after : c.before;
        if (!on && *r == c.id && !std::memcmp(r + t.cost, to.data(), sizeof(Costs))) continue;
        if (*r != c.id || std::memcmp(r + t.cost, from.data(), sizeof(Costs))) {
            clean = false;
            continue;
        }
        std::memcpy(r + t.cost, to.data(), sizeof(Costs));
    }
    t.applied = on ? rows : nullptr;
    return clean;
}

bool Sync(Table& t, bool on) {
    __try {
        if (!on && !t.applied) return true;
        return Update(t, Locate(t), on);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

int lastStatus = -1;
void Refresh(bool on) {
    bool shop = Sync(recipes, on);
    bool ship = Sync(ships, on);
    int status = (shop ? 1 : 0) | (ship ? 2 : 0) | (on ? 4 : 0);
    if (lastStatus == status) return;
    lastStatus = status;
    const char* msg = !shop && !ship ? "商店与船只表未就绪或冲突" :
                      !shop ? "商店表未就绪或冲突" : !ship ? "船只表未就绪或冲突" :
                      on ? "免材料已开启" : "免材料已关闭";
    ysx_util::ReportStatus(host, shop && ship ? YSX_MOD_STATUS_OK : YSX_MOD_STATUS_DEGRADED, msg);
    if (host->log_info) host->log_info("FREE_MATERIALS", on ? "ON" : "OFF", msg);
}

void Present(void*, void*, void*, int, int) {
    std::lock_guard<std::mutex> lock(gate);
    auto now = GetTickCount64();
    if (!enabled || now < nextCheck) return;
    nextCheck = now + 1000;
    Refresh(true);
}

bool ResolveTablesViaAob(const YsXModHostAPI* api) {
    // Recipe lookup: mov rdi, rcx; mov r14, rdx; mov rcx, [rip+root]; add rcx, <recipes.offset>
    size_t rcnt = 0, scnt = 0;
    const uintptr_t rsite = api->scan_text(
        "FreeMat_RecipeTable",
        "48 8B F9 4C 8B F2 48 8B 0D ? ? ? ? 48 81 C1 ? ? ? ? 8B 17 E8 ? ? ? ? "
        "48 8B D8 48 85 C0 0F 84 ? ? ? ? 8B 10 41 89 16 8B 48 08 41 89 4E 04",
        &rcnt);
    // Ship upgrade lookup: mov rdx, [rcx+0x28]; mov rcx, [rip+root]; add rcx, <ships.offset>
    const uintptr_t ssite = api->scan_text(
        "FreeMat_ShipTable",
        "48 8B 51 28 48 8B 0D ? ? ? ? 48 81 C1 ? ? ? ? 8B 12 E8 ? ? ? ? "
        "48 8B F0 48 85 C0 0F 84 ? ? ? ? 0F 57 C0 0F 11 44",
        &scnt);
    if (!rsite || rcnt != 1 || !ssite || scnt != 1) return false;
    const uintptr_t r_root = ysx_util::ResolveRip(rsite + 13);
    const uintptr_t s_root = ysx_util::ResolveRip(ssite + 11);
    if (!r_root || r_root != s_root) return false;
    std::memcpy(&recipes.offset, reinterpret_cast<const void*>(rsite + 16), sizeof(U));
    std::memcpy(&ships.offset, reinterpret_cast<const void*>(ssite + 14), sizeof(U));
    root = r_root;
    return recipes.offset != 0 && ships.offset != 0;
}
}

extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api) {
    if (!api || api->struct_size < offsetof(YsXModHostAPI, register_present_callback) + sizeof(api->register_present_callback) ||
        !api->scan_text || !api->register_present_callback) return 0;
    if (!ResolveTablesViaAob(api)) {
        ysx_util::ReportStatus(api, YSX_MOD_STATUS_FAILED, "未匹配到商店/船只数据表特征");
        return 0;
    }
    host = api;
    enabled = api->initial_enabled != 0;
    api->register_present_callback(api->mod_id, Present);
    return 1;
}

extern "C" __declspec(dllexport) void YsXMod_OnToggle(int on) {
    if (!host) return;
    std::lock_guard<std::mutex> lock(gate);
    enabled = (on != 0);
    nextCheck = 0;
    Refresh(enabled);
}

extern "C" __declspec(dllexport) void YsXMod_Shutdown() {
    if (!host) return;
    host->register_present_callback(host->mod_id, nullptr);
    std::lock_guard<std::mutex> lock(gate);
    enabled = false;
    Refresh(false);
}
