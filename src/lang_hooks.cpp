#include "chs_mod_core.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <intrin.h>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace chs_mod {

namespace {

// 独立扩展后的语言枚举表：原样保留 0..6（含官方预留的 4=Italian 空槽位），新增 7="Chinese"
constexpr LangEnumEntry kExtendedLangEnumTable[] = {
    {0, 0, "Auto"},
    {1, 0, "English"},
    {2, 0, "French"},
    {3, 0, "German"},
    {4, 0, "Italian"},   // 保持空槽位不动，不占用
    {5, 0, "Japanese"},
    {6, 0, "Spanish"},
    {kLangEnumChinese, 0, kLangNameChinese},
};

constexpr size_t kExtendedLangEnumCount =
    sizeof(kExtendedLangEnumTable) / sizeof(kExtendedLangEnumTable[0]);

constexpr const char* kMessChineseOptionKey = "MESS_SETTINGS_OPTION_text_language_Chinese";
constexpr const char* kMessChineseDescKey   = "MESS_SETTINGS_DESCRIPTION_text_language_Chinese";

static void* g_lang_obj = nullptr;
static int32_t g_mess_zh_opt_id = -1;
static int32_t g_mess_zh_desc_id = -1;

// 在目标模块 ±2GB 范围内申请持久内存，供 x64 RIP-relative disp32 直接引用
void* AllocNearModule(uintptr_t anchor, size_t size) {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity;
    const size_t aligned = (size + si.dwPageSize - 1) & ~(static_cast<size_t>(si.dwPageSize) - 1);
    const uintptr_t min_addr = (anchor > 0x70000000ULL) ? (anchor - 0x70000000ULL) : gran;
    const uintptr_t max_addr = anchor + 0x70000000ULL;

    for (uintptr_t addr = (anchor & ~(gran - 1)); addr < max_addr; addr += gran) {
        void* p = VirtualAlloc(reinterpret_cast<void*>(addr), aligned,
                               MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (p) return p;
    }
    for (uintptr_t addr = (anchor & ~(gran - 1)); addr > min_addr; addr -= gran) {
        void* p = VirtualAlloc(reinterpret_cast<void*>(addr), aligned,
                               MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (p) return p;
    }
    return nullptr;
}

bool PatchDisp32(const char* label, uintptr_t disp_addr, uintptr_t next_rip, uintptr_t target) {
    const int64_t rel = static_cast<int64_t>(target) - static_cast<int64_t>(next_rip);
    if (rel < INT32_MIN || rel > INT32_MAX) {
        char buf[160]{};
        std::snprintf(buf, sizeof(buf), "%s rel32 out of range (0x%llX -> 0x%llX)",
                      label, static_cast<unsigned long long>(next_rip),
                      static_cast<unsigned long long>(target));
        LogError("PATCH", "E210", buf);
        return false;
    }

    DWORD old_prot = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(disp_addr), 4, PAGE_EXECUTE_READWRITE, &old_prot)) {
        LogError("PATCH", "E211", std::string("VirtualProtect failed for ") + label);
        return false;
    }

    const int32_t disp = static_cast<int32_t>(rel);
    std::memcpy(reinterpret_cast<void*>(disp_addr), &disp, sizeof(disp));

    DWORD dummy = 0;
    VirtualProtect(reinterpret_cast<void*>(disp_addr), 4, old_prot, &dummy);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(disp_addr), 4);

    char buf[160]{};
    std::snprintf(buf, sizeof(buf), "Patched %s @ 0x%llX -> target 0x%llX (disp32=0x%08X)",
                  label, static_cast<unsigned long long>(disp_addr),
                  static_cast<unsigned long long>(target), static_cast<uint32_t>(disp));
    LogInfo("PATCH", "OK", buf);
    return true;
}

bool PatchImm32(const char* label, uintptr_t imm_addr, uint32_t expected_old, uint32_t new_val) {
    uint32_t current = 0;
    std::memcpy(&current, reinterpret_cast<const void*>(imm_addr), sizeof(current));
    if (current != expected_old) {
        char buf[160]{};
        std::snprintf(buf, sizeof(buf), "%s unexpected imm32=0x%08X (expected 0x%08X); skipped",
                      label, current, expected_old);
        LogError("PATCH", "E220", buf);
        return false;
    }

    DWORD old_prot = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(imm_addr), 4, PAGE_EXECUTE_READWRITE, &old_prot)) {
        LogError("PATCH", "E221", std::string("VirtualProtect failed for ") + label);
        return false;
    }

    std::memcpy(reinterpret_cast<void*>(imm_addr), &new_val, sizeof(new_val));

    DWORD dummy = 0;
    VirtualProtect(reinterpret_cast<void*>(imm_addr), 4, old_prot, &dummy);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(imm_addr), 4);

    char buf[160]{};
    std::snprintf(buf, sizeof(buf), "Patched %s @ 0x%llX: 0x%X -> 0x%X",
                  label, static_cast<unsigned long long>(imm_addr), expected_old, new_val);
    LogInfo("PATCH", "OK", buf);
    return true;
}

bool PatchImm8(const char* label, uintptr_t imm_addr, uint8_t expected_old, uint8_t new_val) {
    const uint8_t current = *reinterpret_cast<const uint8_t*>(imm_addr);
    if (current != expected_old) {
        char buf[160]{};
        std::snprintf(buf, sizeof(buf), "%s unexpected imm8=0x%02X (expected 0x%02X); skipped",
                      label, current, expected_old);
        LogError("PATCH", "E222", buf);
        return false;
    }

    DWORD old_prot = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(imm_addr), 1, PAGE_EXECUTE_READWRITE, &old_prot)) {
        LogError("PATCH", "E223", std::string("VirtualProtect failed for ") + label);
        return false;
    }

    *reinterpret_cast<uint8_t*>(imm_addr) = new_val;

    DWORD dummy = 0;
    VirtualProtect(reinterpret_cast<void*>(imm_addr), 1, old_prot, &dummy);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(imm_addr), 1);

    char buf[160]{};
    std::snprintf(buf, sizeof(buf), "Patched %s @ 0x%llX: %u -> %u",
                  label, static_cast<unsigned long long>(imm_addr), expected_old, new_val);
    LogInfo("PATCH", "OK", buf);
    return true;
}

bool IsReadable(const void* ptr, size_t bytes) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(ptr, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if ((mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE)) == 0) {
        return false;
    }
    const auto start = reinterpret_cast<uintptr_t>(ptr);
    const auto region_end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return start + bytes <= region_end;
}

bool GetTextSection(uintptr_t& text_start, size_t& text_size) {
    HMODULE mod = GetModuleHandleW(nullptr);
    if (!mod) return false;
    const auto base = reinterpret_cast<uintptr_t>(mod);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        if (std::strncmp(reinterpret_cast<const char*>(sec[i].Name), ".text", 5) == 0) {
            text_start = base + sec[i].VirtualAddress;
            text_size = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
            return true;
        }
    }
    return false;
}

bool IsOriginalLangEnumTable(uintptr_t addr) {
    const auto* entries = reinterpret_cast<const LangEnumEntry*>(addr);
    if (!IsReadable(entries, sizeof(LangEnumEntry) * 7)) return false;
    if (entries[0].value != 0 || entries[4].value != 4 || entries[6].value != 6) return false;
    if (!entries[0].name || !entries[4].name || !entries[6].name) return false;
    if (!IsReadable(entries[0].name, 5) || !IsReadable(entries[4].name, 8) || !IsReadable(entries[6].name, 8)) {
        return false;
    }
    return std::strcmp(entries[0].name, "Auto") == 0 &&
           std::strcmp(entries[4].name, "Italian") == 0 &&
           std::strcmp(entries[6].name, "Spanish") == 0;
}

bool IsOriginalMessTable(uintptr_t begin, uintptr_t end) {
    if (end <= begin || (end - begin) % sizeof(LangEnumEntry) != 0) return false;
    const size_t count = (end - begin) / sizeof(LangEnumEntry);
    if (count < 200 || count > 4096) return false;
    const auto* entries = reinterpret_cast<const LangEnumEntry*>(begin);
    if (!IsReadable(entries, sizeof(LangEnumEntry) * count)) return false;
    if (!entries[0].name || !entries[133].name) return false;
    if (!IsReadable(entries[0].name, 10) || !IsReadable(entries[133].name, 44)) return false;
    return std::strcmp(entries[0].name, "MESS_TEST") == 0 &&
           std::strcmp(entries[133].name, "MESS_SETTINGS_OPTION_text_language_English") == 0;
}

bool FindUniqueLangEnumScan(const char* name, const uint8_t* tail, size_t tail_len,
                            uint8_t second_lea_modrm, AobResult& out) {
    out = {};
    uintptr_t text_start = 0;
    size_t text_size = 0;
    if (!GetTextSection(text_start, text_size) || text_size < 14 + tail_len) return false;

    const auto* data = reinterpret_cast<const uint8_t*>(text_start);
    const size_t limit = text_size - (14 + tail_len);

    for (size_t i = 0; i <= limit; ++i) {
        if (data[i] != 0x48 || data[i + 1] != 0x8D || data[i + 2] != 0x05) continue;
        if (data[i + 7] != 0x48 || data[i + 8] != 0x8D || data[i + 9] != second_lea_modrm) continue;
        if (std::memcmp(data + i + 14, tail, tail_len) != 0) continue;

        int32_t disp_begin = 0, disp_end = 0;
        std::memcpy(&disp_begin, data + i + 3, 4);
        std::memcpy(&disp_end, data + i + 10, 4);

        const uintptr_t target_begin = text_start + i + 7 + disp_begin;
        const uintptr_t target_end = text_start + i + 14 + disp_end;
        if (target_end - target_begin != sizeof(LangEnumEntry) * 7) continue;
        if (!IsOriginalLangEnumTable(target_begin)) continue;

        if (out.match_count == 0) out.address = text_start + i;
        ++out.match_count;
    }

    char buf[160]{};
    if (out.match_count == 1) {
        std::snprintf(buf, sizeof(buf), "%s matched uniquely (semantic verified) at 0x%llX",
                      name, static_cast<unsigned long long>(out.address));
        LogInfo("AOB", "OK", buf);
        return true;
    }
    std::snprintf(buf, sizeof(buf), "%s semantic match count=%zu; hook skipped.", name, out.match_count);
    LogWarn("AOB", out.match_count == 0 ? "E203" : "E204", buf);
    return false;
}

bool FindUniqueMessPair(const char* name, bool end_before_begin, uintptr_t& out_begin_insn,
                        uintptr_t& out_end_insn, uintptr_t& out_tbl_begin, uintptr_t& out_tbl_end) {
    out_begin_insn = out_end_insn = out_tbl_begin = out_tbl_end = 0;
    uintptr_t text_start = 0;
    size_t text_size = 0;
    if (!GetTextSection(text_start, text_size) || text_size < 20) return false;

    const auto* data = reinterpret_cast<const uint8_t*>(text_start);
    size_t hits = 0;

    for (size_t i = 0; i <= text_size - 16; ++i) {
        if (!end_before_begin) {
            // mess_ref_1: lea rax, [begin] ; lea rdx, [end]
            if (data[i] != 0x48 || data[i + 1] != 0x8D || data[i + 2] != 0x05) continue;
            if (data[i + 7] != 0x48 || data[i + 8] != 0x8D || data[i + 9] != 0x15) continue;
            int32_t db = 0, de = 0;
            std::memcpy(&db, data + i + 3, 4);
            std::memcpy(&de, data + i + 10, 4);
            const uintptr_t tb = text_start + i + 7 + db;
            const uintptr_t te = text_start + i + 14 + de;
            if (!IsOriginalMessTable(tb, te)) continue;
            if (hits == 0) {
                out_begin_insn = text_start + i;
                out_end_insn = text_start + i + 7;
                out_tbl_begin = tb;
                out_tbl_end = te;
            }
            ++hits;
        } else {
            // mess_ref_3: lea rcx, [end] ; lea rax, [begin]
            if (data[i] != 0x48 || data[i + 1] != 0x8D || data[i + 2] != 0x0D) continue;
            if (data[i + 7] != 0x48 || data[i + 8] != 0x8D || data[i + 9] != 0x05) continue;
            int32_t de = 0, db = 0;
            std::memcpy(&de, data + i + 3, 4);
            std::memcpy(&db, data + i + 10, 4);
            const uintptr_t te = text_start + i + 7 + de;
            const uintptr_t tb = text_start + i + 14 + db;
            if (!IsOriginalMessTable(tb, te)) continue;
            if (hits == 0) {
                out_end_insn = text_start + i;
                out_begin_insn = text_start + i + 7;
                out_tbl_begin = tb;
                out_tbl_end = te;
            }
            ++hits;
        }
    }

    char buf[192]{};
    if (hits == 1) {
        std::snprintf(buf, sizeof(buf), "%s matched uniquely (entries=%zu) begin@0x%llX end@0x%llX",
                      name, (out_tbl_end - out_tbl_begin) / sizeof(LangEnumEntry),
                      static_cast<unsigned long long>(out_begin_insn),
                      static_cast<unsigned long long>(out_end_insn));
        LogInfo("AOB", "OK", buf);
        return true;
    }
    std::snprintf(buf, sizeof(buf), "%s semantic match count=%zu; hook skipped.", name, hits);
    LogWarn("AOB", hits == 0 ? "E203" : "E204", buf);
    return false;
}

bool CheckUniqueTarget(const char* name, const char* pattern, size_t target_offset, AobResult& out) {
    out = ScanTextSection(name, pattern);
    if (out.match_count == 1 && out.address != 0) {
        out.address += target_offset;
        return true;
    }
    return false;
}

LangEnumEntry* BuildNearLangEnumTable(uintptr_t anchor) {
    uint8_t* page = static_cast<uint8_t*>(AllocNearModule(anchor, 4096));
    if (!page) return nullptr;

    auto* table = reinterpret_cast<LangEnumEntry*>(page);
    char* str_cursor = reinterpret_cast<char*>(page + sizeof(LangEnumEntry) * kExtendedLangEnumCount);

    for (size_t i = 0; i < kExtendedLangEnumCount; ++i) {
        const size_t len = std::strlen(kExtendedLangEnumTable[i].name) + 1;
        std::memcpy(str_cursor, kExtendedLangEnumTable[i].name, len);
        table[i].value = kExtendedLangEnumTable[i].value;
        table[i].pad = 0;
        table[i].name = str_cursor;
        str_cursor += len;
    }

    DWORD dummy = 0;
    VirtualProtect(page, 4096, PAGE_READONLY, &dummy);
    return table;
}

LangEnumEntry* BuildNearMessTable(uintptr_t anchor, uintptr_t orig_begin, uintptr_t orig_end,
                                  size_t& out_new_count) {
    const size_t orig_count = (orig_end - orig_begin) / sizeof(LangEnumEntry);
    out_new_count = orig_count + 2;

    const size_t opt_len = std::strlen(kMessChineseOptionKey) + 1;
    const size_t desc_len = std::strlen(kMessChineseDescKey) + 1;
    const size_t total_bytes = sizeof(LangEnumEntry) * out_new_count + opt_len + desc_len;

    uint8_t* page = static_cast<uint8_t*>(AllocNearModule(anchor, total_bytes));
    if (!page) return nullptr;

    auto* table = reinterpret_cast<LangEnumEntry*>(page);
    std::memcpy(table, reinterpret_cast<const void*>(orig_begin), sizeof(LangEnumEntry) * orig_count);

    char* str_opt = reinterpret_cast<char*>(page + sizeof(LangEnumEntry) * out_new_count);
    char* str_desc = str_opt + opt_len;
    std::memcpy(str_opt, kMessChineseOptionKey, opt_len);
    std::memcpy(str_desc, kMessChineseDescKey, desc_len);

    const int32_t next_id = table[orig_count - 1].value + 1;
    table[orig_count].value = next_id;
    table[orig_count].pad = 0;
    table[orig_count].name = str_opt;

    table[orig_count + 1].value = next_id + 1;
    table[orig_count + 1].pad = 0;
    table[orig_count + 1].name = str_desc;

    g_mess_zh_opt_id = next_id;
    g_mess_zh_desc_id = next_id + 1;

    DWORD dummy = 0;
    VirtualProtect(page, total_bytes, PAGE_READONLY, &dummy);
    return table;
}

} // namespace

bool InstallLanguageHooks() {
    char info[224]{};
    std::snprintf(info, sizeof(info),
                  "Extended lang enum table prepared (%zu entries, Chinese enum=%d).",
                  kExtendedLangEnumCount, kLangEnumChinese);
    LogInfo("HOOK", "PREP", info);

    AobResult r_enum1{}, r_enum2{}, r_enum3{}, r_text_lang{};
    AobResult r_pt1_eng{}, r_pt2_eng{}, r_pt2_jp{}, r_pt2_ger{}, r_pt2_spa{}, r_pt2_fre{};

    bool ok_all = true;

    static const uint8_t kScan1Tail[] = {0x39, 0x08, 0x74, 0x5C, 0x48, 0x83, 0xC0, 0x10, 0x48, 0x3B, 0xC2, 0x75, 0xF3};
    static const uint8_t kScan3Tail[] = {0x45, 0x33, 0xC0, 0x66, 0x90, 0x39, 0x10, 0x74, 0x42, 0x48, 0x83, 0xC0, 0x10};
    const bool ok_e1 = FindUniqueLangEnumScan("lang_enum_scan_1", kScan1Tail, sizeof(kScan1Tail), 0x15, r_enum1);
    const bool ok_e2 = CheckUniqueTarget(
        "lang_enum_call_2",
        "48 83 EC 38 0F 10 01 4C 8B C2 "
        "48 8D 0D ?? ?? ?? ?? 48 8D 54 24 20 0F 29 44 24 20 E8 ?? ?? ?? ?? 48 83 C4 38 C3 "
        "CC CC CC CC CC CC CC CC CC CC CC 40 53 48 83 EC 20 48 8B 05 ?? ?? ?? ?? 48 85 C0 75 5F B9 C0 1F 03 00",
        0x0A, r_enum2);
    const bool ok_e3 = FindUniqueLangEnumScan("lang_enum_scan_3", kScan3Tail, sizeof(kScan3Tail), 0x0D, r_enum3);

    ok_all &= ok_e1 && ok_e2 && ok_e3;
    ok_all &= CheckUniqueTarget(
        "text_language_ref",
        "4C 8D 05 ?? ?? ?? ?? 48 8D 94 24 50 04 00 00 48 8B 4C 24 38 4A 8B 0C C9",
        0, r_text_lang);
    ok_all &= CheckUniqueTarget(
        "path_table_1_eng",
        "68 BA 0F 00 01 00 00 00 B9 C0 00 00 00 E8 ?? ?? ?? ?? "
        "48 89 85 E8 02 00 00 33 FF 48 85 C0 74 11 "
        "48 8D 15 ?? ?? ?? ?? 48 8B C8 E8 ?? ?? ?? ?? EB 03 48 8B C7 48 89 86 08 01 00 00",
        0x20, r_pt1_eng);
    ok_all &= CheckUniqueTarget(
        "path_table_2_eng",
        "4C 8D 05 ?? ?? ?? ?? 49 3B C8 72 32 4C 2B C0 48 8D 14 D8 B9 0C 00 00 00",
        0, r_pt2_eng);
    ok_all &= CheckUniqueTarget(
        "path_table_2_jp",
        "4C 8D 05 ?? ?? ?? ?? 49 3B C8 72 27 4C 2B C0 48 8D 14 D8 B9 0C 00 00 00",
        0, r_pt2_jp);
    ok_all &= CheckUniqueTarget(
        "path_table_2_ger",
        "4C 8D 05 ?? ?? ?? ?? 49 3B C8 72 2D 4C 2B C0 48 8D 14 D8 B9 0C 00 00 00 48 2B CB 0F 1F 84 00 00 00 00 00 49 8B 04 10 48 89 02 48 8D 52 08 48 83 E9 01 75 EF E9 1E 02 00 00",
        0, r_pt2_ger);
    ok_all &= CheckUniqueTarget(
        "path_table_2_spa",
        "4C 8D 05 ?? ?? ?? ?? 49 3B C8 72 2D 4C 2B C0 48 8D 14 D8 B9 0C 00 00 00 48 2B CB 0F 1F 84 00 00 00 00 00 49 8B 04 10 48 89 02 48 8D 52 08 48 83 E9 01 75 EF E9 2E 01 00 00",
        0, r_pt2_spa);
    ok_all &= CheckUniqueTarget(
        "path_table_2_fre",
        "4C 8D 05 ?? ?? ?? ?? 49 3B C8 72 2A 4C 2B C0 48 8D 14 D8 B9 0C 00 00 00",
        0, r_pt2_fre);

    // 1. 激活 lang_enum_names 扩展补丁（0..6 原样保留 + 7="Chinese"）
    if (ok_e1 && ok_e2 && ok_e3) {
        LangEnumEntry* near_table = BuildNearLangEnumTable(r_enum1.address);
        if (!near_table) {
            LogError("PATCH", "E205", "Failed to allocate near-module page for extended lang_enum_names.");
            return false;
        }
        const auto new_begin = reinterpret_cast<uintptr_t>(near_table);
        const auto new_end = new_begin + sizeof(LangEnumEntry) * kExtendedLangEnumCount;

        bool p_ok = true;
        p_ok &= PatchDisp32("lang_enum_scan_1.begin", r_enum1.address + 3,  r_enum1.address + 7,  new_begin);
        p_ok &= PatchDisp32("lang_enum_scan_1.end",   r_enum1.address + 10, r_enum1.address + 14, new_end);
        p_ok &= PatchDisp32("lang_enum_call_2.begin", r_enum2.address + 3,  r_enum2.address + 7,  new_begin);
        p_ok &= PatchDisp32("lang_enum_scan_3.begin", r_enum3.address + 3,  r_enum3.address + 7,  new_begin);
        p_ok &= PatchDisp32("lang_enum_scan_3.end",   r_enum3.address + 10, r_enum3.address + 14, new_end);

        // 修复 lang_enum_call_2 被调函数 (0x14086E3F0) 里的硬编码 7*16=0x70 结束偏移 -> 8*16=0x80
        AobResult r_e2_end{};
        if (CheckUniqueTarget(
                "lang_enum_from_str_end",
                "48 8D 44 24 50 48 89 44 24 30 48 8D 77 70 48 3B FE 0F 84 C2 00 00 00",
                13, r_e2_end)) {
            p_ok &= PatchImm8("lang_enum_from_str_end.0x70to0x80", r_e2_end.address, 0x70, 0x80);
        } else {
            LogWarn("HOOK", "E216", "lang_enum_from_str_end (0x70->0x80) not uniquely matched; Chinese string parsing may fail.");
            p_ok = false;
        }

        // 修复 Localizer 外层循环 cmp esi, 7 -> cmp esi, 8 (0x14086EBC7)
        AobResult r_loc_outer7{};
        if (CheckUniqueTarget(
                "localizer_outer_cmp7",
                "83 FE 07 0F 82 C0 FE FF FF",
                2, r_loc_outer7)) {
            p_ok &= PatchImm8("localizer_outer_cmp7.7to8", r_loc_outer7.address, 7, 8);
        }

        // 在 settings.yaml text_language 解析调用点 (0x14084EAB1) 挂轻量诊断日志，实锤入参和返回值
        AobResult r_parse_call{};
        if (CheckUniqueTarget(
                "text_lang_parse_call",
                "48 8D 94 24 A0 00 00 00 48 8D 4C 24 60 E8 ?? ?? ?? ?? 41 8B D4 38 94 24 A4 00 00 00",
                13, r_parse_call)) {
            struct StringView {
                const char* ptr;
                size_t len;
            };
            struct OptInt {
                int32_t val;
                uint8_t has_val;
                uint8_t pad[3];
            };
            using ParseFn = OptInt* (*)(const StringView* sv, OptInt* out);
            static ParseFn g_orig_parse = nullptr;

            int32_t rel = 0;
            std::memcpy(&rel, reinterpret_cast<const void*>(r_parse_call.address + 1), 4);
            g_orig_parse = reinterpret_cast<ParseFn>(r_parse_call.address + 5 + rel);

            static const auto LoggedParse = [](const StringView* sv, OptInt* out) -> OptInt* {
                OptInt* res = g_orig_parse(sv, out);
                char txt[64]{};
                if (sv && IsReadable(sv, sizeof(*sv)) && sv->ptr && sv->len > 0) {
                    const size_t n = (sv->len < sizeof(txt) - 1) ? sv->len : sizeof(txt) - 1;
                    if (IsReadable(sv->ptr, n)) {
                        std::memcpy(txt, sv->ptr, n);
                        txt[n] = '\0';
                    }
                }
                char msg[160]{};
                std::snprintf(msg, sizeof(msg), "text_language parse: in=\"%s\" -> has=%u, val=%d",
                              txt, (out && IsReadable(out, sizeof(*out))) ? out->has_val : 0u,
                              (out && IsReadable(out, sizeof(*out))) ? out->val : -1);
                LogInfo("HOOK", "LANG_PARSE", msg);
                return res;
            };

            uint8_t* stub = static_cast<uint8_t*>(AllocNearModule(r_parse_call.address, 32));
            if (stub) {
                const uint64_t fn = reinterpret_cast<uint64_t>(static_cast<OptInt*(*)(const StringView*, OptInt*)>(LoggedParse));
                size_t sp = 0;
                stub[sp++] = 0x48; stub[sp++] = 0xB8; // mov rax, fn
                std::memcpy(stub + sp, &fn, 8); sp += 8;
                stub[sp++] = 0xFF; stub[sp++] = 0xE0; // jmp rax
                DWORD old_p = 0;
                VirtualProtect(stub, 32, PAGE_EXECUTE_READ, &old_p);
                FlushInstructionCache(GetCurrentProcess(), stub, 32);
                PatchDisp32("text_lang_parse_call.hook", r_parse_call.address + 1,
                            r_parse_call.address + 5, reinterpret_cast<uintptr_t>(stub));
            }
        }

        // 在紧随其后的 vtable setter (0x14084EAC8: mov rax,[rsi]; mov r8,[rax]; mov rcx,rsi; call r8) 抓 fn_rva 和 val
        AobResult r_setter_call{};
        if (CheckUniqueTarget(
                "text_lang_setter_call",
                "0F 45 94 24 A0 00 00 00 48 8B 06 4C 8B 00 48 8B CE 41 FF D0 90",
                8, r_setter_call)) {
            using SetterFn = void (*)(void*, int);
            static volatile LONG g_watch_started = 0;
            static const auto LoggedSetter = [](void* self, int val, SetterFn target_fn) {
                const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
                const auto rva = reinterpret_cast<uintptr_t>(target_fn) - base;
                target_fn(self, val);
                int32_t after = -999;
                if (self && IsReadable(static_cast<uint8_t*>(self) + 0x0C, 4)) {
                    after = *reinterpret_cast<const int32_t*>(static_cast<const uint8_t*>(self) + 0x0C);
                }
                char msg[192]{};
                std::snprintf(msg, sizeof(msg),
                              "text_language setter: this=%p, val=%d, after=%d, fn_rva=0x%llX",
                              self, val, after, static_cast<unsigned long long>(rva));
                LogInfo("HOOK", "LANG_SETTER", msg);

                g_lang_obj = self;
                if (self && InterlockedCompareExchange(&g_watch_started, 1, 0) == 0) {
                    CreateThread(nullptr, 0, [](LPVOID param) -> DWORD {
                        auto* obj = static_cast<uint8_t*>(param);
                        int32_t last = -999;
                        if (IsReadable(obj + 0x0C, 4)) {
                            last = *reinterpret_cast<const volatile int32_t*>(obj + 0x0C);
                        }
                        char buf[128]{};
                        std::snprintf(buf, sizeof(buf), "watch started on %p+0x0C, initial=%d", obj, last);
                        LogInfo("HOOK", "LANG_WATCH", buf);
                        const DWORD t0 = GetTickCount();
                        while (GetTickCount() - t0 < 45000) {
                            if (!IsReadable(obj + 0x0C, 4)) {
                                LogInfo("HOOK", "LANG_WATCH", "watched address no longer readable; stopping.");
                                break;
                            }
                            const int32_t cur = *reinterpret_cast<const volatile int32_t*>(obj + 0x0C);
                            if (cur != last) {
                                std::snprintf(buf, sizeof(buf),
                                              "text_language CHANGED at +%lums: %d -> %d",
                                              static_cast<unsigned long>(GetTickCount() - t0), last, cur);
                                LogInfo("HOOK", "LANG_WATCH", buf);
                                last = cur;
                            }
                            Sleep(1);
                        }
                        return 0;
                    }, self, 0, nullptr);
                }
            };

            uint8_t* stub = static_cast<uint8_t*>(AllocNearModule(r_setter_call.address, 32));
            if (stub) {
                const uint64_t fn = reinterpret_cast<uint64_t>(
                    static_cast<void(*)(void*, int, SetterFn)>(LoggedSetter));
                size_t sp = 0;
                stub[sp++] = 0x48; stub[sp++] = 0x8B; stub[sp++] = 0x06; // mov rax, [rsi]
                stub[sp++] = 0x4C; stub[sp++] = 0x8B; stub[sp++] = 0x00; // mov r8, [rax]
                stub[sp++] = 0x48; stub[sp++] = 0x8B; stub[sp++] = 0xCE; // mov rcx, rsi
                stub[sp++] = 0x48; stub[sp++] = 0xB8;                    // mov rax, fn
                std::memcpy(stub + sp, &fn, 8); sp += 8;
                stub[sp++] = 0xFF; stub[sp++] = 0xE0;                    // jmp rax
                DWORD old_p = 0;
                VirtualProtect(stub, 32, PAGE_EXECUTE_READ, &old_p);
                FlushInstructionCache(GetCurrentProcess(), stub, 32);

                DWORD site_prot = 0;
                if (VirtualProtect(reinterpret_cast<void*>(r_setter_call.address), 12,
                                   PAGE_EXECUTE_READWRITE, &site_prot)) {
                    uint8_t patch[12]{};
                    patch[0] = 0xE8; // call rel32
                    const int32_t rel = static_cast<int32_t>(
                        reinterpret_cast<int64_t>(stub) -
                        static_cast<int64_t>(r_setter_call.address + 5));
                    std::memcpy(patch + 1, &rel, 4);
                    for (size_t k = 5; k < sizeof(patch); ++k) patch[k] = 0x90;
                    std::memcpy(reinterpret_cast<void*>(r_setter_call.address), patch, sizeof(patch));
                    DWORD dummy = 0;
                    VirtualProtect(reinterpret_cast<void*>(r_setter_call.address), 12, site_prot, &dummy);
                    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(r_setter_call.address), 12);
                    LogInfo("PATCH", "OK", "Patched text_lang_setter_call (12B -> tail-stub).");
                }
            }
        }

        // 在 Settings::fixLanguageSettings (0x1408541EE) 插入第 5 个语言 (5=Japanese) 后追加 7=Chinese 到白名单集合！
        AobResult r_fix_wl{};
        if (CheckUniqueTarget(
                "fix_lang_whitelist_zh",
                "C7 45 6F 05 00 00 00 4C 8D 45 6F 48 8D 55 A7 48 8D 4D B7 E8 ?? ?? ?? ?? 48 8D 4D F7",
                19, r_fix_wl)) {
            using InsertSetFn = void (*)(void* set, void* out_pair, int* key);
            static InsertSetFn g_orig_insert_set = nullptr;

            int32_t rel = 0;
            std::memcpy(&rel, reinterpret_cast<const void*>(r_fix_wl.address + 1), 4);
            g_orig_insert_set = reinterpret_cast<InsertSetFn>(r_fix_wl.address + 5 + rel);

            static const auto InsertFivePlusChinese = [](void* set, void* out_pair, int* key) {
                g_orig_insert_set(set, out_pair, key);
                int zh = kLangEnumChinese;
                g_orig_insert_set(set, out_pair, &zh);
                LogInfo("HOOK", "FIX_LANG_ZH", "Inserted enum=7 (\"Chinese\") into valid text_language whitelist!");
            };

            uint8_t* stub = static_cast<uint8_t*>(AllocNearModule(r_fix_wl.address, 32));
            if (stub) {
                const uint64_t fn = reinterpret_cast<uint64_t>(
                    static_cast<void(*)(void*, void*, int*)>(InsertFivePlusChinese));
                size_t sp = 0;
                stub[sp++] = 0x48; stub[sp++] = 0xB8; // mov rax, fn
                std::memcpy(stub + sp, &fn, 8); sp += 8;
                stub[sp++] = 0xFF; stub[sp++] = 0xE0; // jmp rax
                DWORD old_p = 0;
                VirtualProtect(stub, 32, PAGE_EXECUTE_READ, &old_p);
                FlushInstructionCache(GetCurrentProcess(), stub, 32);
                p_ok &= PatchDisp32("fix_lang_whitelist_zh.hook", r_fix_wl.address + 1,
                                    r_fix_wl.address + 5, reinterpret_cast<uintptr_t>(stub));
            }
        } else {
            LogWarn("HOOK", "E217", "fix_lang_whitelist_zh not uniquely matched; enum=7 may be reset to English.");
            p_ok = false;
        }

        // 在通用 Setting<T>::set (0x1407EBD90: mov [rcx+0x0C], edx; ret) 挂 tail-jmp 调用者探针
        // 仅当 this == g_lang_obj 时记录 caller_rva 和 val，精准定位 UI 左右切换函数！
        AobResult r_set_fn{};
        if (CheckUniqueTarget(
                "lang_setter_fn_0x7ebd90",
                "89 51 0C C3 CC CC CC CC CC CC CC CC CC CC CC CC 40 53 48 83 EC 30 48 8B 05",
                0, r_set_fn)) {
            static const auto HookedGenericSet = [](void* self, int val) {
                if (self && self == g_lang_obj) {
                    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
                    const auto caller_rva = reinterpret_cast<uintptr_t>(_ReturnAddress()) - base;
                    char msg[160]{};
                    std::snprintf(msg, sizeof(msg),
                                  "g_lang_obj set: val=%d, caller_rva=0x%llX",
                                  val, static_cast<unsigned long long>(caller_rva));
                    LogInfo("HOOK", "LANG_CALLER", msg);
                }
                *reinterpret_cast<int32_t*>(static_cast<uint8_t*>(self) + 0x0C) = val;
            };

            uint8_t* stub = static_cast<uint8_t*>(AllocNearModule(r_set_fn.address, 32));
            if (stub) {
                const uint64_t fn = reinterpret_cast<uint64_t>(
                    static_cast<void(*)(void*, int)>(HookedGenericSet));
                size_t sp = 0;
                stub[sp++] = 0x48; stub[sp++] = 0xB8; // mov rax, fn
                std::memcpy(stub + sp, &fn, 8); sp += 8;
                stub[sp++] = 0xFF; stub[sp++] = 0xE0; // jmp rax
                DWORD old_p = 0;
                VirtualProtect(stub, 32, PAGE_EXECUTE_READ, &old_p);
                FlushInstructionCache(GetCurrentProcess(), stub, 32);

                DWORD site_prot = 0;
                if (VirtualProtect(reinterpret_cast<void*>(r_set_fn.address), 5,
                                   PAGE_EXECUTE_READWRITE, &site_prot)) {
                    uint8_t jmp[5]{};
                    jmp[0] = 0xE9; // jmp rel32 (tail-call preserves return address!)
                    const int32_t rel = static_cast<int32_t>(
                        reinterpret_cast<int64_t>(stub) -
                        static_cast<int64_t>(r_set_fn.address + 5));
                    std::memcpy(jmp + 1, &rel, 4);
                    std::memcpy(reinterpret_cast<void*>(r_set_fn.address), jmp, 5);
                    DWORD dummy = 0;
                    VirtualProtect(reinterpret_cast<void*>(r_set_fn.address), 5, site_prot, &dummy);
                    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(r_set_fn.address), 5);
                    LogInfo("PATCH", "OK", "Patched lang_setter_fn_0x7ebd90 (jmp -> caller logger).");
                }
            }
        }

        std::snprintf(info, sizeof(info),
                      "lang_enum_names patched to 8 entries (0..6 + 7=\"Chinese\") @ 0x%llX (result=%s).",
                      static_cast<unsigned long long>(new_begin), p_ok ? "OK" : "FAIL");
        LogInfo("HOOK", p_ok ? "ENUM7_ACTIVE" : "E212", info);
        ok_all &= p_ok;
    }

    // 2. 动态扩展 MESS_SETTINGS 表：追加 OPTION/DESCRIPTION_text_language_Chinese（mess_ref_1 & mess_ref_3）
    uintptr_t m1_b = 0, m1_e = 0, m1_tb = 0, m1_te = 0;
    uintptr_t m3_b = 0, m3_e = 0, m3_tb = 0, m3_te = 0;
    const bool ok_m1 = FindUniqueMessPair("mess_ref_1", false, m1_b, m1_e, m1_tb, m1_te);
    const bool ok_m3 = FindUniqueMessPair("mess_ref_3", true,  m3_b, m3_e, m3_tb, m3_te);
    if (ok_m1 && ok_m3 && m1_tb == m3_tb && m1_te == m3_te) {
        size_t new_count = 0;
        LangEnumEntry* near_mess = BuildNearMessTable(m1_b, m1_tb, m1_te, new_count);
        if (near_mess) {
            const auto new_begin = reinterpret_cast<uintptr_t>(near_mess);
            const auto new_end = new_begin + sizeof(LangEnumEntry) * new_count;
            bool m_ok = true;
            m_ok &= PatchDisp32("mess_ref_1.begin", m1_b + 3, m1_b + 7, new_begin);
            m_ok &= PatchDisp32("mess_ref_1.end",   m1_e + 3, m1_e + 7, new_end);
            m_ok &= PatchDisp32("mess_ref_3.begin", m3_b + 3, m3_b + 7, new_begin);
            m_ok &= PatchDisp32("mess_ref_3.end",   m3_e + 3, m3_e + 7, new_end);

            // Also patch mess_ref_2: lea r13, [end] (0x86EA82) and +0x2E lea rax, [begin] (0x86EAB0)
            AobResult r_m2{};
            if (CheckUniqueTarget(
                    "mess_ref_2",
                    "45 33 F6 4C 8D 2D ?? ?? ?? ?? 0F 1F 80 00 00 00 00 "
                    "49 63 C6 48 69 E8 40 72 00 00 49 03 EC 33 DB 48 8B FD",
                    0x03, r_m2)) {
                const uintptr_t m2_e = r_m2.address;
                const uintptr_t m2_b = r_m2.address + 0x2E;
                const auto* pb = reinterpret_cast<const uint8_t*>(m2_b);
                if (pb[0] == 0x48 && pb[1] == 0x8D && pb[2] == 0x05) {
                    m_ok &= PatchDisp32("mess_ref_2.end",   m2_e + 3, m2_e + 7, new_end);
                    m_ok &= PatchDisp32("mess_ref_2.begin", m2_b + 3, m2_b + 7, new_begin);
                } else {
                    LogWarn("PATCH", "E215", "mess_ref_2 begin instruction mismatch; skipped.");
                }
            }

            std::snprintf(info, sizeof(info),
                          "MESS_SETTINGS expanded dynamically (%zu entries, +Chinese option/desc) @ 0x%llX (result=%s).",
                          new_count, static_cast<unsigned long long>(new_begin), m_ok ? "OK" : "FAIL");
            LogInfo("HOOK", m_ok ? "MESS_ZH_ACTIVE" : "E213", info);
            ok_all &= m_ok;
        }
    } else {
        LogWarn("HOOK", "E214", "MESS_SETTINGS pair mismatch; skipped dynamic table expansion.");
    }

    // 3. 原子扩容 Localizer 二维数组：std::string messages[7][914] -> [8][916]
    //    仅当全部 15 处唯一特征码 100% 命中时才写入，绝不留半成品
    constexpr uint32_t kOldTotal  = 0x00031FC0u; // 7 * 914 * 32
    constexpr uint32_t kNewTotal  = 0x00039400u; // 8 * 916 * 32
    constexpr uint32_t kOldStride = 0x00007240u; // 914 * 32
    constexpr uint32_t kNewStride = 0x00007280u; // 916 * 32
    constexpr uint32_t kOldCount  = 914u;        // 0x00000392
    constexpr uint32_t kNewCount  = 916u;        // 0x00000394

    struct Imm32Site {
        const char* name;
        const char* pattern;
        size_t imm_offset;
        uint32_t old_val;
        uint32_t new_val;
        bool has_lang_cnt; // 紧跟 41 B8 07 00 的 mov r8d, 7 -> 8
        size_t lang_cnt_offset;
        AobResult hit;
    };

    Imm32Site loc_sites[] = {
        // TOTAL_7x914x32 (0x31FC0 -> 0x39400)
        {"loc_total_1",  "C0 75 5F B9 C0 1F 03 00 E8",             4, kOldTotal,  kNewTotal,  false, 0, {}},
        {"loc_total_2",  "0C 00 90 BA C0 1F 03 00 48 8B CB E8",    4, kOldTotal,  kNewTotal,  false, 0, {}},
        {"loc_total_3",  "48 8B EA BA C0 1F 03 00 48 8B 4D 30",    4, kOldTotal,  kNewTotal,  false, 0, {}},
        {"loc_total_4",  "EA FF 90 BA C0 1F 03 00 48 8B CB 48",    4, kOldTotal,  kNewTotal,  false, 0, {}},
        // STRIDE_914x32 (0x7240 -> 0x7280) + paired mov r8d, 7 -> 8
        {"loc_stride_1", "00 00 00 BA 40 72 00 00 41 B8 07 00",    4, kOldStride, kNewStride, true, 10, {}},
        {"loc_stride_2", "FF FF FF BA 40 72 00 00 41 B8 07 00",    4, kOldStride, kNewStride, true, 10, {}},
        {"loc_stride_3", "C6 48 69 E8 40 72 00 00 49 03 EC 33",    4, kOldStride, kNewStride, false, 0, {}},
        {"loc_stride_4", "44 A4 FF BA 40 72 00 00 41 B8 07 00",    4, kOldStride, kNewStride, true, 10, {}},
        {"loc_stride_5", "60 48 69 C0 40 72 00 00 48 03 84 24",    4, kOldStride, kNewStride, false, 0, {}},
        {"loc_stride_6", "7C 82 FF BA 40 72 00 00 41 B8 07 00",    4, kOldStride, kNewStride, true, 10, {}},
        // COUNT_914 (0x392 -> 0x394)
        {"loc_cnt_1",    "00 00 41 B8 92 03 00 00 E8 C9 D5 67",    4, kOldCount,  kNewCount,  false, 0, {}},
        {"loc_cnt_2",    "00 00 41 B8 92 03 00 00 E8 80 24 0C",    4, kOldCount,  kNewCount,  false, 0, {}},
        {"loc_cnt_3",    "C7 20 81 FB 92 03 00 00 0F 82 ED FE",    4, kOldCount,  kNewCount,  false, 0, {}},
        {"loc_cnt_4",    "C5 41 81 FD 92 03 00 00 0F 82 D3 FC",    4, kOldCount,  kNewCount,  false, 0, {}},
        {"loc_cnt_5",    "1B 49 69 C0 92 03 00 00 48 03 C3 48",    4, kOldCount,  kNewCount,  false, 0, {}},
    };

    bool loc_scan_ok = true;
    for (auto& s : loc_sites) {
        loc_scan_ok &= CheckUniqueTarget(s.name, s.pattern, 0, s.hit);
    }

    if (loc_scan_ok) {
        bool loc_patch_ok = true;
        for (const auto& s : loc_sites) {
            loc_patch_ok &= PatchImm32(s.name, s.hit.address + s.imm_offset, s.old_val, s.new_val);
            if (s.has_lang_cnt) {
                char cnt_label[64]{};
                std::snprintf(cnt_label, sizeof(cnt_label), "%s.r8d_7to8", s.name);
                loc_patch_ok &= PatchImm8(cnt_label, s.hit.address + s.lang_cnt_offset, 7, 8);
            }
        }
        std::snprintf(info, sizeof(info),
                      "Localizer expanded atomically [7][914] -> [8][916] (stride=0x%X, total=0x%X, result=%s).",
                      kNewStride, kNewTotal, loc_patch_ok ? "OK" : "FAIL");
        LogInfo("HOOK", loc_patch_ok ? "LOCALIZER_8x916_ACTIVE" : "E224", info);
        ok_all &= loc_patch_ok;

        // 4. 在 message_de.yaml 加载完成后挂载 trampoline，使用游戏原生 Localizer::load
        //    加载 enum=7 ("Chinese")：先用 message_en.yaml 打底，再叠加 chs_mod/multilanguage/message_zh.yaml
        if (loc_patch_ok) {
            using GetLocalizerFn  = void* (*)();
            using StringCtorFn    = void* (*)(void* self, const char* s, size_t len);
            using StringDtorFn    = void  (*)(void* self);
            using LocalizerLoadFn = void  (*)(void* loc, int lang_enum, const void* std_str);

            struct LoaderState {
                GetLocalizerFn  get_loc = nullptr;
                StringCtorFn    str_ctor = nullptr;
                StringDtorFn    str_dtor = nullptr;
                LocalizerLoadFn loc_load = nullptr;
            };
            static LoaderState g_loader{};

            auto DecodeCallTarget = [](uintptr_t call_addr) -> uintptr_t {
                int32_t rel = 0;
                std::memcpy(&rel, reinterpret_cast<const void*>(call_addr + 1), 4);
                return call_addr + 5 + rel;
            };

            static const auto LoadChineseEntry = []() {
                if (!g_loader.get_loc || !g_loader.str_ctor || !g_loader.str_dtor || !g_loader.loc_load) {
                    return;
                }
                auto load_one = [](const char* path) {
                    void* loc = g_loader.get_loc();
                    if (!loc) return;
                    alignas(16) uint8_t sbuf[32]{};
                    g_loader.str_ctor(sbuf, path, std::strlen(path));
                    g_loader.loc_load(loc, kLangEnumChinese, sbuf);
                    g_loader.str_dtor(sbuf);
                };
                LogInfo("HOOK", "LOAD_ZH_START", "Loading enum=7 (\"Chinese\") via native Localizer::load...");
                load_one("multilanguage/message_en.yaml");
                char exe_dir[MAX_PATH]{};
                DWORD n = GetModuleFileNameA(nullptr, exe_dir, MAX_PATH);
                if (n > 0 && n < MAX_PATH) {
                    for (int i = static_cast<int>(n) - 1; i >= 0; --i) {
                        if (exe_dir[i] == '\\' || exe_dir[i] == '/') {
                            exe_dir[i + 1] = '\0';
                            break;
                        }
                    }
                }
                char zh_yaml_rel[MAX_PATH]{};
                if (ResolveChsAssetPath(exe_dir, "multilanguage\\message_zh.yaml", zh_yaml_rel, sizeof(zh_yaml_rel))) {
                    for (char* p = zh_yaml_rel; *p; ++p) {
                        if (*p == '\\') *p = '/';
                    }
                    load_one(zh_yaml_rel);
                    LogInfo("HOOK", "LOAD_ZH_DONE", std::string("Loaded ") + zh_yaml_rel);
                } else {
                    LogInfo("HOOK", "LOAD_ZH_SKIP", "zh_cn mod disabled or message_zh.yaml missing; using message_en.yaml.");
                }
            };

            AobResult r_de{};
            const bool ok_de = CheckUniqueTarget(
                "localizer_de_load_tail",
                "E8 F0 9D 02 00 48 8B D8 0F 57 C0 0F 11 84 24 00 01 00 00 "
                "0F 57 C9 F3 0F 7F 8C 24 10 01 00 00 41 B8 1D 00 00 00 "
                "48 8D 15 ?? ?? ?? ?? 48 8D 8C 24 00 01 00 00 E8 ?? ?? ?? ?? "
                "90 4C 8D 84 24 00 01 00 00 BA 03 00 00 00 48 8B CB E8 ?? ?? ?? ?? "
                "90 48 8D 8C 24 00 01 00 00 E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B D8",
                0, r_de);
            if (ok_de) {
                const uintptr_t base = r_de.address;
                const uintptr_t call_get_loc  = base + 0x00;
                const uintptr_t call_str_ctor = base + 0x34;
                const uintptr_t call_loc_load = base + 0x4A;
                const uintptr_t call_str_dtor = base + 0x58;
                const uintptr_t call_orig     = base + 0x5D;

                g_loader.get_loc  = reinterpret_cast<GetLocalizerFn>(DecodeCallTarget(call_get_loc));
                g_loader.str_ctor = reinterpret_cast<StringCtorFn>(DecodeCallTarget(call_str_ctor));
                g_loader.loc_load = reinterpret_cast<LocalizerLoadFn>(DecodeCallTarget(call_loc_load));
                g_loader.str_dtor = reinterpret_cast<StringDtorFn>(DecodeCallTarget(call_str_dtor));
                const uintptr_t orig_post = DecodeCallTarget(call_orig);

                uint8_t* stub = static_cast<uint8_t*>(AllocNearModule(call_orig, 64));
                if (stub) {
                    const uint64_t fn_zh = reinterpret_cast<uint64_t>(static_cast<void(*)()>(LoadChineseEntry));
                    const uint64_t fn_orig = static_cast<uint64_t>(orig_post);
                    // sub rsp, 0x28 ; mov rax, fn_zh ; call rax ; add rsp, 0x28 ; mov rax, fn_orig ; jmp rax
                    size_t p = 0;
                    stub[p++] = 0x48; stub[p++] = 0x83; stub[p++] = 0xEC; stub[p++] = 0x28;
                    stub[p++] = 0x48; stub[p++] = 0xB8;
                    std::memcpy(stub + p, &fn_zh, 8); p += 8;
                    stub[p++] = 0xFF; stub[p++] = 0xD0;
                    stub[p++] = 0x48; stub[p++] = 0x83; stub[p++] = 0xC4; stub[p++] = 0x28;
                    stub[p++] = 0x48; stub[p++] = 0xB8;
                    std::memcpy(stub + p, &fn_orig, 8); p += 8;
                    stub[p++] = 0xFF; stub[p++] = 0xE0;

                    DWORD old_p = 0;
                    VirtualProtect(stub, 64, PAGE_EXECUTE_READ, &old_p);
                    FlushInstructionCache(GetCurrentProcess(), stub, 64);

                    if (PatchDisp32("localizer_de_load_tail.post_call",
                                    call_orig + 1, call_orig + 5,
                                    reinterpret_cast<uintptr_t>(stub))) {
                        LogInfo("HOOK", "LOAD_ZH_HOOK_ACTIVE",
                                "Hooked Localizer post-de load to load enum=7 (message_en + chs_mod/multilanguage/message_zh.yaml).");
                    }
                } else {
                    LogError("PATCH", "E226", "Failed to allocate near-module stub for LoadChineseEntry.");
                }
            } else {
                LogWarn("HOOK", "E227", "localizer_de_load_tail not uniquely matched; message_zh auto-load skipped.");
            }
        }
    } else {
        LogWarn("HOOK", "E225", "Localizer atomic scan incomplete; [7][914] left untouched for safety.");
        ok_all = false;
    }

    // 5. 扩展 Settings -> Text Language 下拉控件：在添加第 5 项 (5=Japanese) 后追加第 6 项 (7=Chinese)
    //    精确挂钩 Site 1 (0x1405C0616) 的 addOption(0x1405DD830)，不影响 voice_language (Site 2)
    AobResult r_ui_add5{};
    if (CheckUniqueTarget(
            "ui_text_lang_add5_call",
            "C7 45 14 8D 00 00 00 48 8D 55 14 48 8D 8D 30 40 00 00 E8 ?? ?? ?? ?? "
            "C7 45 18 05 00 00 00 4C 8B CB 4C 8B C0 48 8D 55 18 48 8B CF E8 ?? ?? ?? ??",
            43, r_ui_add5)) {
        struct alignas(8) MessVariant {
            uint8_t payload[0x20];
            int8_t  tag;
            uint8_t pad[7];
        };
        using AddOptionFn = void (*)(void* widget, const int32_t* p_enum, const void* p_label, const void* p_desc);
        static AddOptionFn g_orig_add_option = nullptr;

        int32_t rel = 0;
        std::memcpy(&rel, reinterpret_cast<const void*>(r_ui_add5.address + 1), 4);
        g_orig_add_option = reinterpret_cast<AddOptionFn>(r_ui_add5.address + 5 + rel);

        static const auto AddJapanesePlusChinese = [](void* widget, const int32_t* p_enum,
                                                      const void* p_label, const void* p_desc) {
            g_orig_add_option(widget, p_enum, p_label, p_desc);
            if (g_mess_zh_opt_id >= 0 && g_mess_zh_desc_id >= 0) {
                MessVariant zh_label{};
                MessVariant zh_desc{};
                std::memcpy(zh_label.payload, &g_mess_zh_opt_id, sizeof(int32_t));
                zh_label.tag = 0;
                std::memcpy(zh_desc.payload, &g_mess_zh_desc_id, sizeof(int32_t));
                zh_desc.tag = 0;
                const int32_t zh_enum = kLangEnumChinese;
                g_orig_add_option(widget, &zh_enum, &zh_label, &zh_desc);

                char msg[160]{};
                std::snprintf(msg, sizeof(msg),
                              "Appended 6th Text Language option: enum=%d, label_id=%d, desc_id=%d",
                              zh_enum, g_mess_zh_opt_id, g_mess_zh_desc_id);
                LogInfo("HOOK", "UI_LANG6_ADDED", msg);
            } else {
                LogWarn("HOOK", "E228", "MESS_SETTINGS Chinese IDs not initialized; 6th option skipped.");
            }
        };

        uint8_t* stub = static_cast<uint8_t*>(AllocNearModule(r_ui_add5.address, 32));
        if (stub) {
            const uint64_t fn = reinterpret_cast<uint64_t>(
                static_cast<void(*)(void*, const int32_t*, const void*, const void*)>(AddJapanesePlusChinese));
            size_t sp = 0;
            stub[sp++] = 0x48; stub[sp++] = 0xB8;
            std::memcpy(stub + sp, &fn, 8); sp += 8;
            stub[sp++] = 0xFF; stub[sp++] = 0xE0;
            DWORD old_p = 0;
            VirtualProtect(stub, 32, PAGE_EXECUTE_READ, &old_p);
            FlushInstructionCache(GetCurrentProcess(), stub, 32);
            if (PatchDisp32("ui_text_lang_add5_call.hook", r_ui_add5.address + 1,
                            r_ui_add5.address + 5, reinterpret_cast<uintptr_t>(stub))) {
                LogInfo("HOOK", "UI_LANG6_HOOK_ACTIVE",
                        "Hooked text_language 5th addOption to append enum=7 (Chinese) as 6th option.");
            }
        } else {
            LogError("PATCH", "E229", "Failed to allocate near-module stub for AddJapanesePlusChinese.");
        }
    } else {
        LogWarn("HOOK", "E230", "ui_text_lang_add5_call not uniquely matched; UI stays 5 options.");
    }

    // 6. 挂钩 fnt/tex 统一打开入口 0x140831290 (经由 0x1407E05E2)：
    //    记录字体与 prompts 路径；在 enum=7 (Chinese) 时优先尝试重定向至 chs_mod/font/* 与 prompts_zh.yaml，
    //    若底层返回失败则安全回退到原路径。
    AobResult r_vfs_open{};
    if (CheckUniqueTarget(
            "vfs_open_call_0x7e05e2",
            "48 8B D5 48 8B CB 4C 8B 48 10 48 8D 05 ?? ?? ?? ?? 4C 3B C8 75 07 E8 ?? ?? ?? ?? EB 03 41 FF D1",
            22, r_vfs_open)) {
        using VfsOpenFn = int (*)(void* stream, const char* path, int mode);
        using VecResizeFn = void (*)(void* vec, uint64_t new_size);
        static VfsOpenFn g_orig_vfs_open = nullptr;
        static VecResizeFn g_vec_resize_fn = nullptr;
        static volatile LONG g_font_log_count = 0;

        int32_t rel = 0;
        std::memcpy(&rel, reinterpret_cast<const void*>(r_vfs_open.address + 1), 4);
        const uintptr_t open_entry_init = r_vfs_open.address + 5 + rel;
        g_orig_vfs_open = reinterpret_cast<VfsOpenFn>(open_entry_init);

        // 在修改入口或切换 trampoline 之前，先缓存 open_entry + 0xC7 处的 vec_resize (0x1407EBE70)
        const uintptr_t resize_call_site = open_entry_init + 0xC7;
        if (IsReadable(reinterpret_cast<const void*>(resize_call_site), 5) &&
            *reinterpret_cast<const uint8_t*>(resize_call_site) == 0xE8) {
            int32_t rrel = 0;
            std::memcpy(&rrel, reinterpret_cast<const void*>(resize_call_site + 1), 4);
            g_vec_resize_fn = reinterpret_cast<VecResizeFn>(resize_call_site + 5 + rrel);
        } else {
            LogWarn("HOOK", "E231", "vec_resize call site at FileStream::Open+0xC7 mismatch; local redir disabled.");
        }

        static const auto HookedVfsOpen = [](void* stream, const char* path, int mode) -> int {
            auto contains_ci = [](const char* hay, const char* needle) -> bool {
                if (!hay || !needle) return false;
                const size_t nlen = std::strlen(needle);
                if (nlen == 0) return true;
                for (const char* p = hay; *p; ++p) {
                    size_t k = 0;
                    while (k < nlen && p[k]) {
                        char a = p[k];
                        char b = needle[k];
                        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
                        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
                        if (a != b) break;
                        ++k;
                    }
                    if (k == nlen) return true;
                }
                return false;
            };
            auto ends_with_ci = [](const char* hay, const char* suffix) -> bool {
                if (!hay || !suffix) return false;
                const size_t hlen = std::strlen(hay);
                const size_t slen = std::strlen(suffix);
                if (hlen < slen) return false;
                const char* p = hay + (hlen - slen);
                for (size_t k = 0; k < slen; ++k) {
                    char a = p[k];
                    char b = suffix[k];
                    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
                    if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
                    if (a != b) return false;
                }
                return true;
            };

            if (path && IsReadable(path, 1)) {
                char local_path[260]{};
                size_t len = 0;
                while (len < sizeof(local_path) - 1 && IsReadable(path + len, 1) && path[len] != '\0') {
                    local_path[len] = path[len];
                    ++len;
                }
                local_path[len] = '\0';

                const bool is_mon_ext =
                    ends_with_ci(local_path, ".dds") ||
                    ends_with_ci(local_path, ".fnt") ||
                    ends_with_ci(local_path, ".lay") ||
                    ends_with_ci(local_path, ".tbl") ||
                    ends_with_ci(local_path, ".dat") ||
                    ends_with_ci(local_path, ".webm") ||
                    ends_with_ci(local_path, ".json") ||
                    ends_with_ci(local_path, ".yaml") ||
                    contains_ci(local_path, "font") ||
                    contains_ci(local_path, "prompts_") ||
                    contains_ci(local_path, "image_");

                if (is_mon_ext) {
                    static SRWLOCK g_vfs_mon_lock = SRWLOCK_INIT;
                    static std::unordered_set<std::string> g_seen_vfs;
                    bool is_new = false;
                    if (g_seen_vfs.size() < 2500) {
                        AcquireSRWLockExclusive(&g_vfs_mon_lock);
                        if (g_seen_vfs.size() < 2500) {
                            is_new = g_seen_vfs.emplace(local_path).second;
                        }
                        ReleaseSRWLockExclusive(&g_vfs_mon_lock);
                    }
                    if (is_new) {
                        char msg[320]{};
                        std::snprintf(msg, sizeof(msg), "mode=%d path=\"%s\"", mode, local_path);
                        LogInfo("VFS", "RES_MON", msg);
                    }
                }

                const bool is_zh = (g_lang_obj &&
                    IsReadable(static_cast<uint8_t*>(g_lang_obj) + 0x0C, 4) &&
                    *reinterpret_cast<const int32_t*>(static_cast<const uint8_t*>(g_lang_obj) + 0x0C) == kLangEnumChinese);

                char exe_dir[MAX_PATH]{};
                DWORD exe_len = 0;
                auto ensure_exe_dir = [&]() -> const char* {
                    if (exe_len == 0) {
                        DWORD n = GetModuleFileNameA(nullptr, exe_dir, MAX_PATH);
                        if (n > 0 && n < MAX_PATH) {
                            for (int i = static_cast<int>(n) - 1; i >= 0; --i) {
                                if (exe_dir[i] == '\\' || exe_dir[i] == '/') {
                                    exe_dir[i + 1] = '\0';
                                    break;
                                }
                            }
                            exe_len = static_cast<DWORD>(std::strlen(exe_dir));
                        }
                    }
                    return exe_dir;
                };

                char rel_buf[MAX_PATH]{};
                const char* rel_redir = nullptr;
                bool is_explicit_redir = false;
                const char* chs_sub = nullptr;
                // 字体图集始终预重定向至包含简体中文字形的 font_chs/font_mes_chs，
                // 避免从英文启动后在设置中热切中文时因不重载 VRAM 字库而出现 '?' 缺字。
                if (contains_ci(local_path, "font_mes") && ends_with_ci(local_path, ".fnt")) {
                    chs_sub = "font\\font_mes_chs.fnt";
                } else if (contains_ci(local_path, "font_mes") && ends_with_ci(local_path, ".dds")) {
                    chs_sub = "font\\font_mes_chs.dds";
                } else if (ends_with_ci(local_path, "/font.fnt") || ends_with_ci(local_path, "/font_eng.fnt") ||
                           ends_with_ci(local_path, "/font_jp.fnt") || ends_with_ci(local_path, "\\font.fnt") ||
                           ends_with_ci(local_path, "\\font_eng.fnt") || ends_with_ci(local_path, "\\font_jp.fnt")) {
                    chs_sub = "font\\font_chs.fnt";
                } else if (ends_with_ci(local_path, "/font.dds") || ends_with_ci(local_path, "/font_eng.dds") ||
                           ends_with_ci(local_path, "/font_jp.dds") || ends_with_ci(local_path, "\\font.dds") ||
                           ends_with_ci(local_path, "\\font_eng.dds") || ends_with_ci(local_path, "\\font_jp.dds")) {
                    chs_sub = "font\\font_chs.dds";
                } else if (is_zh && contains_ci(local_path, "prompts_") && ends_with_ci(local_path, ".yaml")) {
                    chs_sub = "multilanguage\\prompts_zh.yaml";
                }
                if (chs_sub && ResolveChsAssetPath(ensure_exe_dir(), chs_sub, rel_buf, sizeof(rel_buf))) {
                    rel_redir = rel_buf;
                    is_explicit_redir = true;
                }

                // 通用散文件覆盖：当 enum=7 (Chinese) 时，自动查 chs_mod\override\<game_rel_path>
                // （mode==0 与 mode==2 均为只读，mode==1 为写入）
                if (is_zh && mode != 1 && !rel_redir && local_path[0] != '\0' &&
                    !contains_ci(local_path, "..") && !contains_ci(local_path, ":")) {
                    char norm[MAX_PATH]{};
                    size_t ni = 0;
                    for (size_t i = 0; local_path[i] != '\0' && ni < sizeof(norm) - 1; ++i) {
                        const char c = (local_path[i] == '/') ? '\\' : local_path[i];
                        if (ni == 0 && c == '\\') continue;
                        norm[ni++] = c;
                    }
                    norm[ni] = '\0';
                    if (ni > 0) {
                        const char* dir = ensure_exe_dir();
                        char cand[MAX_PATH]{};
                        if (ResolveModOverridePath(dir, norm, rel_buf, sizeof(rel_buf))) {
                            rel_redir = rel_buf;
                        } else {
                            std::snprintf(cand, sizeof(cand), "%sYsX PN Mod\\override\\%s", dir, norm);
                            DWORD attr = GetFileAttributesA(cand);
                            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                                std::snprintf(rel_buf, sizeof(rel_buf), "YsX PN Mod\\override\\%s", norm);
                                rel_redir = rel_buf;
                            } else {
                            // 回退：游戏请求 table_eng\... / script_eng\... / ui_eng\... 时，
                            // 完整汉化表与剧情脚本位于 chs_mod\override\table / script / ui 目录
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
                                bool match = true;
                                for (size_t k = 0; k < lplen; ++k) {
                                    char a = norm[k];
                                    char b = lp[k];
                                    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
                                    if (a != b) { match = false; break; }
                                }
                                if (match) {
                                    char fallback_norm[MAX_PATH]{};
                                    std::snprintf(fallback_norm, sizeof(fallback_norm), "%s%s", kBasePrefixes[pi], norm + lplen);
                                    if (ResolveModOverridePath(dir, fallback_norm, rel_buf, sizeof(rel_buf))) {
                                        rel_redir = rel_buf;
                                    } else {
                                        std::snprintf(cand, sizeof(cand), "%sYsX PN Mod\\override\\%s", dir, fallback_norm);
                                        attr = GetFileAttributesA(cand);
                                        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                                            std::snprintf(rel_buf, sizeof(rel_buf), "YsX PN Mod\\override\\%s", fallback_norm);
                                            rel_redir = rel_buf;
                                        }
                                    }
                                    break;
                                }
                            }
                        }
                        }
                    }
                }

                if (rel_redir) {
                    const char* dir = ensure_exe_dir();
                    char abs_redir[MAX_PATH]{};
                    std::snprintf(abs_redir, sizeof(abs_redir), "%s%s", dir, rel_redir);

                    // 0x140831290 内部显式拒绝含 ":\" 的路径并只查 .p3a；
                    // 这里直接用游戏自身的 std::vector::resize (0x1407EBE70) 把本地散文件读入 stream+0x18！
                    VecResizeFn vec_resize = g_vec_resize_fn;

                    if (vec_resize) {
                        HANDLE h = CreateFileA(abs_redir, GENERIC_READ, FILE_SHARE_READ, nullptr,
                                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                        if (h != INVALID_HANDLE_VALUE) {
                            LARGE_INTEGER li{};
                            if (GetFileSizeEx(h, &li) && li.QuadPart > 0) {
                                const uint64_t fsz = static_cast<uint64_t>(li.QuadPart);
                                auto* sb = static_cast<uint8_t*>(stream);
                                vec_resize(sb + 0x18, fsz);
                                uint8_t* dst = *reinterpret_cast<uint8_t**>(sb + 0x18);
                                if (dst) {
                                    uint64_t total_read = 0;
                                    bool read_ok = true;
                                    while (total_read < fsz) {
                                        const uint64_t rem = fsz - total_read;
                                        const DWORD chunk = (rem > 0x40000000ULL) ? 0x40000000U : static_cast<DWORD>(rem);
                                        DWORD got = 0;
                                        if (!ReadFile(h, dst + total_read, chunk, &got, nullptr) || got == 0) {
                                            read_ok = false;
                                            break;
                                        }
                                        total_read += got;
                                    }
                                    CloseHandle(h);
                                    if (read_ok && total_read == fsz) {
                                        uint8_t* wrapper = *reinterpret_cast<uint8_t**>(sb + 0x08);
                                        if (wrapper && IsReadable(wrapper, 0x18)) {
                                            *reinterpret_cast<uint64_t*>(wrapper + 0x10) = fsz;
                                            *reinterpret_cast<int32_t*>(wrapper + 0x08) = mode;
                                        }
                                        static volatile LONG g_ovr_log_count = 0;
                                        if (is_explicit_redir || InterlockedIncrement(&g_ovr_log_count) <= 200) {
                                            char msg[512]{};
                                            std::snprintf(msg, sizeof(msg), "\"%s\" -> \"%s\" (%llu bytes, OK!)",
                                                          local_path, abs_redir, static_cast<unsigned long long>(fsz));
                                            LogInfo("VFS", is_explicit_redir ? "REDIR_OK" : "OVERRIDE_OK", msg);
                                        }
                                        return 0;
                                    }
                                } else {
                                    CloseHandle(h);
                                }
                            } else {
                                CloseHandle(h);
                            }
                        }
                    }

                    char msg[512]{};
                    std::snprintf(msg, sizeof(msg), "\"%s\" -> \"%s\" (local read failed, fallback)", local_path, abs_redir);
                    LogWarn("VFS", "REDIR_FALLBACK", msg);
                }
            }
            return g_orig_vfs_open(stream, path, mode);
        };

        // 不仅挂钩 0x1407E05E2，同时直接挂钩 0x140831290 (FileStream::Open) 入口！
        // 入口前 5 字节是独立的 mov [rsp+8], rbx (48 89 5C 24 08)，可 100% 捕获全游戏所有调用者
        const uintptr_t open_entry = reinterpret_cast<uintptr_t>(g_orig_vfs_open);
        const auto* orig_bytes = reinterpret_cast<const uint8_t*>(open_entry);
        const bool can_trampoline = IsReadable(orig_bytes, 5) &&
            orig_bytes[0] == 0x48 && orig_bytes[1] == 0x89 && orig_bytes[2] == 0x5C &&
            orig_bytes[3] == 0x24 && orig_bytes[4] == 0x08;

        if (can_trampoline) {
            uint8_t* tramp = static_cast<uint8_t*>(AllocNearModule(open_entry, 64));
            if (tramp) {
                // trampoline: 48 89 5C 24 08 ; jmp abs (open_entry + 5)
                size_t tp = 0;
                std::memcpy(tramp + tp, orig_bytes, 5); tp += 5;
                tramp[tp++] = 0xFF; tramp[tp++] = 0x25;
                tramp[tp++] = 0x00; tramp[tp++] = 0x00; tramp[tp++] = 0x00; tramp[tp++] = 0x00;
                const uint64_t ret_addr = static_cast<uint64_t>(open_entry + 5);
                std::memcpy(tramp + tp, &ret_addr, 8); tp += 8;

                // hook stub at tramp + 32: jmp abs HookedVfsOpen
                uint8_t* hook_stub = tramp + 32;
                const uint64_t fn = reinterpret_cast<uint64_t>(
                    static_cast<int(*)(void*, const char*, int)>(HookedVfsOpen));
                size_t sp = 0;
                hook_stub[sp++] = 0x48; hook_stub[sp++] = 0xB8;
                std::memcpy(hook_stub + sp, &fn, 8); sp += 8;
                hook_stub[sp++] = 0xFF; hook_stub[sp++] = 0xE0;

                DWORD old_p = 0;
                VirtualProtect(tramp, 64, PAGE_EXECUTE_READ, &old_p);
                FlushInstructionCache(GetCurrentProcess(), tramp, 64);

                // 先把 g_orig_vfs_open 切到 trampoline（g_vec_resize_fn 已在上方缓存）
                g_orig_vfs_open = reinterpret_cast<VfsOpenFn>(tramp);

                DWORD entry_prot = 0;
                if (VirtualProtect(reinterpret_cast<void*>(open_entry), 5, PAGE_EXECUTE_READWRITE, &entry_prot)) {
                    uint8_t jmp[5]{};
                    jmp[0] = 0xE9;
                    const int32_t entry_rel = static_cast<int32_t>(
                        reinterpret_cast<int64_t>(hook_stub) - static_cast<int64_t>(open_entry + 5));
                    std::memcpy(jmp + 1, &entry_rel, 4);
                    std::memcpy(reinterpret_cast<void*>(open_entry), jmp, 5);
                    DWORD dummy = 0;
                    VirtualProtect(reinterpret_cast<void*>(open_entry), 5, entry_prot, &dummy);
                    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(open_entry), 5);
                    LogInfo("HOOK", "VFS_ENTRY_HOOK_ACTIVE",
                            "Hooked FileStream::Open (0x140831290) entry trampoline for global enum=7 override.");
                }
            }
        } else {
            uint8_t* stub = static_cast<uint8_t*>(AllocNearModule(r_vfs_open.address, 32));
            if (stub) {
                const uint64_t fn = reinterpret_cast<uint64_t>(
                    static_cast<int(*)(void*, const char*, int)>(HookedVfsOpen));
                size_t sp = 0;
                stub[sp++] = 0x48; stub[sp++] = 0xB8;
                std::memcpy(stub + sp, &fn, 8); sp += 8;
                stub[sp++] = 0xFF; stub[sp++] = 0xE0;
                DWORD old_p = 0;
                VirtualProtect(stub, 32, PAGE_EXECUTE_READ, &old_p);
                FlushInstructionCache(GetCurrentProcess(), stub, 32);
                if (PatchDisp32("vfs_open_call_0x7e05e2.hook", r_vfs_open.address + 1,
                                r_vfs_open.address + 5, reinterpret_cast<uintptr_t>(stub))) {
                    LogInfo("HOOK", "VFS_FONT_HOOK_ACTIVE",
                            "Hooked vfs_open (0x1407E05E2) for font/prompts probing & enum=7 redirection.");
                }
            }
        }
    } else {
        LogWarn("HOOK", "E231", "vfs_open_call_0x7e05e2 not uniquely matched; font redirection skipped.");
    }

    // 7. 挂钩 fdk::ui::Text::SetText (0x1407DDA00) 入口 trampoline：
    //    当 enum=7 (Chinese) 时，从 chs_mod/zh_tokens.bin 将 Y0x...XXX 占位符
    //    与残留日文 UI 文案（如难度说明、退出确认弹窗、成就后缀）实时替换为简体中文。
    AobResult r_ui_settext{};
    if (CheckUniqueTarget(
            "ui_text_set_text_0x7dda00",
            "48 89 74 24 10 48 89 7C 24 18 41 56 48 83 EC 20 4C 8B 89 68 03 00 00 48 8B F2 48 8B F9",
            0, r_ui_settext)) {
        using UiSetTextFn = void (*)(void* self, const char* text);
        static UiSetTextFn g_orig_ui_settext = nullptr;
        struct UiTemplateRule {
            std::string prefix;
            std::string suffix;
            std::string dst_prefix;
            std::string dst_suffix;
        };
        static std::unordered_map<uint64_t, std::string> g_zh_tokens;
        static std::vector<std::pair<std::string, std::string>> g_jp_ui_map;
        static std::unordered_map<std::string, std::string> g_ui_exact;
        static std::vector<UiTemplateRule> g_ui_templates;
        static volatile LONG g_tr_log_count = 0;

        auto pack6 = [](const char* p) -> uint64_t {
            uint64_t k = 0;
            std::memcpy(&k, p, 6);
            return k;
        };

        // 加载 chs_mod/zh_tokens.bin
        {
            char exe_dir[MAX_PATH]{};
            DWORD n = GetModuleFileNameA(nullptr, exe_dir, MAX_PATH);
            if (n > 0 && n < MAX_PATH) {
                for (int i = static_cast<int>(n) - 1; i >= 0; --i) {
                    if (exe_dir[i] == '\\' || exe_dir[i] == '/') {
                        exe_dir[i + 1] = '\0';
                        break;
                    }
                }
                char bin_rel[MAX_PATH]{};
                char bin_path[MAX_PATH]{};
                HANDLE h = INVALID_HANDLE_VALUE;
                if (ResolveChsAssetPath(exe_dir, "zh_tokens.bin", bin_rel, sizeof(bin_rel))) {
                    std::snprintf(bin_path, sizeof(bin_path), "%s%s", exe_dir, bin_rel);
                    h = CreateFileA(bin_path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                } else {
                    LogInfo("HOOK", "TOK_SKIP", "zh_cn mod disabled or zh_tokens.bin missing; token replacement skipped.");
                }
                if (h != INVALID_HANDLE_VALUE) {
                    LARGE_INTEGER li{};
                    if (GetFileSizeEx(h, &li) && li.QuadPart >= 16 && li.QuadPart < 256LL * 1024 * 1024) {
                        std::vector<uint8_t> buf(static_cast<size_t>(li.QuadPart));
                        DWORD got = 0;
                        if (ReadFile(h, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr) && got == buf.size()) {
                            const uint8_t* p = buf.data();
                            const uint8_t* end = p + buf.size();
                            if (std::memcmp(p, "ZHTK", 4) == 0) {
                                uint32_t ver = 0, tok_cnt = 0, jp_cnt = 0;
                                std::memcpy(&ver, p + 4, 4);
                                std::memcpy(&tok_cnt, p + 8, 4);
                                std::memcpy(&jp_cnt, p + 12, 4);
                                p += 16;
                                g_zh_tokens.reserve(static_cast<size_t>(tok_cnt) + 64);
                                for (uint32_t i = 0; i < tok_cnt && p + 8 <= end; ++i) {
                                    uint64_t k = 0;
                                    std::memcpy(&k, p, 6);
                                    uint16_t vlen = 0;
                                    std::memcpy(&vlen, p + 6, 2);
                                    p += 8;
                                    if (p + vlen > end) break;
                                    g_zh_tokens.emplace(k, std::string(reinterpret_cast<const char*>(p), vlen));
                                    p += vlen;
                                }
                                g_jp_ui_map.reserve(jp_cnt);
                                for (uint32_t i = 0; i < jp_cnt && p + 4 <= end; ++i) {
                                    uint16_t slen = 0, dlen = 0;
                                    std::memcpy(&slen, p, 2);
                                    std::memcpy(&dlen, p + 2, 2);
                                    p += 4;
                                    if (p + slen + dlen > end) break;
                                    std::string s(reinterpret_cast<const char*>(p), slen);
                                    p += slen;
                                    std::string d(reinterpret_cast<const char*>(p), dlen);
                                    p += dlen;
                                    if (!s.empty() && !d.empty()) {
                                        g_jp_ui_map.emplace_back(std::move(s), std::move(d));
                                    }
                                }
                                char msg[160]{};
                                std::snprintf(msg, sizeof(msg),
                                              "Loaded zh_tokens.bin: tokens=%zu, jp_ui=%zu",
                                              g_zh_tokens.size(), g_jp_ui_map.size());
                                LogInfo("HOOK", "ZHTK_LOADED", msg);
                            }
                        }
                    }
                    CloseHandle(h);
                } else {
                    LogWarn("HOOK", "E232", "YsX PN Mod\\zh_tokens.bin not found; token replacement skipped.");
                }

                // 加载外部数据驱动规则文件 ui_rules.tsv（EXACT / TEMPLATE / REPLACE）
                char rule_rel[MAX_PATH]{};
                char rule_path[MAX_PATH]{};
                if (ResolveChsAssetPath(exe_dir, "ui_rules.tsv", rule_rel, sizeof(rule_rel))) {
                    std::snprintf(rule_path, sizeof(rule_path), "%s%s", exe_dir, rule_rel);
                    HANDLE hr = CreateFileA(rule_path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (hr != INVALID_HANDLE_VALUE) {
                        LARGE_INTEGER rli{};
                        if (GetFileSizeEx(hr, &rli) && rli.QuadPart > 0 && rli.QuadPart < 16LL * 1024 * 1024) {
                            std::string rbuf(static_cast<size_t>(rli.QuadPart), '\0');
                            DWORD rgot = 0;
                            if (ReadFile(hr, &rbuf[0], static_cast<DWORD>(rbuf.size()), &rgot, nullptr) && rgot == rbuf.size()) {
                                auto unescape_nl = [](std::string s) -> std::string {
                                    size_t p = 0;
                                    while ((p = s.find("\\n", p)) != std::string::npos) {
                                        s.replace(p, 2, "\n");
                                        ++p;
                                    }
                                    return s;
                                };
                                std::vector<std::pair<std::string, std::string>> high_prio_replaces;
                                size_t line_start = 0;
                                // Skip UTF-8 BOM if present
                                if (rbuf.size() >= 3 && static_cast<unsigned char>(rbuf[0]) == 0xEF &&
                                    static_cast<unsigned char>(rbuf[1]) == 0xBB &&
                                    static_cast<unsigned char>(rbuf[2]) == 0xBF) {
                                    line_start = 3;
                                }
                                while (line_start < rbuf.size()) {
                                    size_t line_end = rbuf.find('\n', line_start);
                                    if (line_end == std::string::npos) line_end = rbuf.size();
                                    size_t raw_end = line_end;
                                    if (raw_end > line_start && rbuf[raw_end - 1] == '\r') --raw_end;
                                    std::string line = rbuf.substr(line_start, raw_end - line_start);
                                    line_start = (line_end < rbuf.size()) ? (line_end + 1) : rbuf.size();
                                    if (line.empty() || line[0] == '#') continue;

                                    std::vector<std::string> cols;
                                    size_t cstart = 0;
                                    while (true) {
                                        size_t tab = line.find('\t', cstart);
                                        if (tab == std::string::npos) {
                                            cols.push_back(line.substr(cstart));
                                            break;
                                        }
                                        cols.push_back(line.substr(cstart, tab - cstart));
                                        cstart = tab + 1;
                                    }
                                    if (cols[0] == "EXACT" && cols.size() >= 3 && !cols[1].empty()) {
                                        g_ui_exact[unescape_nl(cols[1])] = unescape_nl(cols[2]);
                                    } else if (cols[0] == "TEMPLATE" && cols.size() >= 5 &&
                                               (!cols[1].empty() || !cols[2].empty())) {
                                        UiTemplateRule tr;
                                        tr.prefix = unescape_nl(cols[1]);
                                        tr.suffix = unescape_nl(cols[2]);
                                        tr.dst_prefix = unescape_nl(cols[3]);
                                        tr.dst_suffix = unescape_nl(cols[4]);
                                        g_ui_templates.push_back(std::move(tr));
                                    } else if (cols[0] == "REPLACE" && cols.size() >= 3 && !cols[1].empty()) {
                                        high_prio_replaces.emplace_back(unescape_nl(cols[1]), unescape_nl(cols[2]));
                                    }
                                }
                                if (!high_prio_replaces.empty()) {
                                    g_jp_ui_map.insert(g_jp_ui_map.begin(),
                                                       high_prio_replaces.begin(),
                                                       high_prio_replaces.end());
                                }
                                char rmsg[180]{};
                                std::snprintf(rmsg, sizeof(rmsg),
                                              "Loaded ui_rules.tsv: exact=%zu, templates=%zu, replace=%zu",
                                              g_ui_exact.size(), g_ui_templates.size(), high_prio_replaces.size());
                                LogInfo("HOOK", "UI_RULES_LOADED", rmsg);
                            }
                        }
                        CloseHandle(hr);
                    }
                }
            }
        }

        static const auto HookedUiTextSetText = [](void* self, const char* text) {
            if (!text || !IsReadable(text, 1)) {
                g_orig_ui_settext(self, text);
                return;
            }

            // 去重监测：记录所有传入 fdk::ui::Text::SetText 的唯一文本（含英文漂浮名牌如 Adol Christin）
            size_t mon_len = 0;
            bool has_alpha_or_cjk = false;
            while (mon_len < 16384 && text[mon_len] != '\0') {
                const unsigned char ch = static_cast<unsigned char>(text[mon_len]);
                if (ch >= 0x80 || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')) {
                    has_alpha_or_cjk = true;
                }
                ++mon_len;
            }
            if (has_alpha_or_cjk && mon_len > 0) {
                static SRWLOCK g_txt_mon_lock = SRWLOCK_INIT;
                static std::unordered_set<std::string> g_seen_txt;
                const size_t key_len = (mon_len < 160) ? mon_len : 160;
                bool is_new = false;
                if (g_seen_txt.size() < 2000) {
                    AcquireSRWLockExclusive(&g_txt_mon_lock);
                    if (g_seen_txt.size() < 2000) {
                        is_new = g_seen_txt.emplace(text, key_len).second;
                    }
                    ReleaseSRWLockExclusive(&g_txt_mon_lock);
                }
                if (is_new) {
                    char safe[280]{};
                    size_t si = 0;
                    for (size_t i = 0; i < mon_len && si < sizeof(safe) - 2; ++i) {
                        const char c = text[i];
                        if (c == '\n') { safe[si++] = '\\'; safe[si++] = 'n'; }
                        else if (c == '\r') { continue; }
                        else { safe[si++] = c; }
                    }
                    safe[si] = '\0';
                    char msg[400]{};
                    std::snprintf(msg, sizeof(msg), "len=%zu raw=\"%s\"", mon_len, safe);
                    LogInfo("UI", "TEXT_MON", msg);
                }
            }

            const bool is_zh = (g_lang_obj &&
                IsReadable(static_cast<uint8_t*>(g_lang_obj) + 0x0C, 4) &&
                *reinterpret_cast<const int32_t*>(static_cast<const uint8_t*>(g_lang_obj) + 0x0C) == kLangEnumChinese);
            if (!is_zh || (g_zh_tokens.empty() && g_jp_ui_map.empty() && g_ui_exact.empty() && g_ui_templates.empty())) {
                g_orig_ui_settext(self, text);
                return;
            }

            size_t len = mon_len;

            // 1. 外部 ui_rules.tsv：EXACT 精确匹配（O(1)，支持任意长度与纯 ASCII）
            if (!g_ui_exact.empty()) {
                thread_local std::string key_buf;
                key_buf.assign(text, len);
                auto eit = g_ui_exact.find(key_buf);
                if (eit != g_ui_exact.end()) {
                    g_orig_ui_settext(self, eit->second.c_str());
                    return;
                }
            }

            // 2. 外部 ui_rules.tsv：TEMPLATE 前后缀动态模板匹配
            if (!g_ui_templates.empty()) {
                for (const auto& tr : g_ui_templates) {
                    const size_t pl = tr.prefix.size();
                    const size_t sl = tr.suffix.size();
                    if (len >= pl + sl &&
                        (pl == 0 || std::memcmp(text, tr.prefix.data(), pl) == 0) &&
                        (sl == 0 || std::memcmp(text + len - sl, tr.suffix.data(), sl) == 0)) {
                        thread_local std::string tpl_out;
                        tpl_out.clear();
                        tpl_out.reserve(tr.dst_prefix.size() + (len - pl - sl) + tr.dst_suffix.size());
                        tpl_out.append(tr.dst_prefix);
                        tpl_out.append(text + pl, len - pl - sl);
                        tpl_out.append(tr.dst_suffix);
                        g_orig_ui_settext(self, tpl_out.c_str());
                        return;
                    }
                }
            }

            auto is_alnum_ascii = [](char c) {
                return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
            };
            auto is_upper_alnum = [](char c) {
                return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z');
            };
            auto match_ytok = [&](const char* s, size_t n, size_t pos, size_t& end_pos) -> bool {
                if (pos + 6 > n || s[pos] != 'Y') return false;
                if (s[pos + 1] < '0' || s[pos + 1] > '9') return false;
                if (!is_upper_alnum(s[pos + 2]) || !is_upper_alnum(s[pos + 3]) ||
                    !is_upper_alnum(s[pos + 4]) || !is_upper_alnum(s[pos + 5])) return false;
                if (pos > 0 && is_alnum_ascii(s[pos - 1])) return false;
                size_t j = pos + 6;
                while (j < n && s[j] == 'X') ++j;
                if (j < n && is_alnum_ascii(s[j])) return false;
                end_pos = j;
                return true;
            };

            // 快速扫描：检查是否含 Y[0-9][0-9A-Z]{4}X* 占位符（含裸 6 位人名令牌如 Y00GH7）或非 ASCII 字节
            bool has_y0 = false;
            bool has_non_ascii = false;
            for (size_t i = 0; i < len; ++i) {
                const unsigned char ch = static_cast<unsigned char>(text[i]);
                if (ch >= 0x80) {
                    has_non_ascii = true;
                } else if (ch == 'Y') {
                    size_t tmp_end = 0;
                    if (match_ytok(text, len, i, tmp_end)) {
                        has_y0 = true;
                    }
                }
            }

            if (!has_y0 && !has_non_ascii && (g_jp_ui_map.empty() || len < 16)) {
                g_orig_ui_settext(self, text);
                return;
            }

            thread_local std::string out;
            bool changed = false;

            if (has_y0 && !g_zh_tokens.empty()) {
                out.clear();
                out.reserve(len + 64);
                size_t i = 0;
                while (i < len) {
                    size_t end_pos = 0;
                    if (text[i] == 'Y' && match_ytok(text, len, i, end_pos)) {
                        uint64_t k = 0;
                        std::memcpy(&k, text + i, 6);
                        auto it = g_zh_tokens.find(k);
                        if (it != g_zh_tokens.end()) {
                            out.append(it->second);
                            i = end_pos;
                            changed = true;
                            continue;
                        }
                    }
                    out.push_back(text[i]);
                    ++i;
                }
            }

            // Also run exact/phrase UI replacements for pure-ASCII English strings (e.g. "Bonus Set 3: Headwear")
            if (!g_jp_ui_map.empty() && len >= 2) {
                std::string cur_tmp;
                const std::string& cur = changed ? out : (cur_tmp.assign(text, len), cur_tmp);
                std::string working;
                bool jp_changed = false;
                for (const auto& kv : g_jp_ui_map) {
                    const std::string& base = jp_changed ? working : cur;
                    size_t pos = base.find(kv.first);
                    if (pos != std::string::npos) {
                        if (!jp_changed) {
                            working = base;
                            jp_changed = true;
                        }
                        while ((pos = working.find(kv.first, pos)) != std::string::npos) {
                            working.replace(pos, kv.first.size(), kv.second);
                            pos += kv.second.size();
                        }
                    }
                }
                if (jp_changed) {
                    out.swap(working);
                    changed = true;
                }
            }

            if (changed) {
                if (InterlockedIncrement(&g_tr_log_count) <= 40) {
                    char msg[260]{};
                    std::snprintf(msg, sizeof(msg), "len=%zu->%zu sample=%.96s", len, out.size(), out.c_str());
                    LogInfo("UI", "TEXT_TR", msg);
                }
                g_orig_ui_settext(self, out.c_str());
            } else {
                g_orig_ui_settext(self, text);
            }
        };

        const uintptr_t set_entry = r_ui_settext.address;
        const auto* orig_b = reinterpret_cast<const uint8_t*>(set_entry);
        if (IsReadable(orig_b, 5) && orig_b[0] == 0x48 && orig_b[1] == 0x89 &&
            orig_b[2] == 0x74 && orig_b[3] == 0x24 && orig_b[4] == 0x10) {
            uint8_t* tramp = static_cast<uint8_t*>(AllocNearModule(set_entry, 64));
            if (tramp) {
                size_t tp = 0;
                std::memcpy(tramp + tp, orig_b, 5); tp += 5;
                tramp[tp++] = 0xFF; tramp[tp++] = 0x25;
                tramp[tp++] = 0x00; tramp[tp++] = 0x00; tramp[tp++] = 0x00; tramp[tp++] = 0x00;
                const uint64_t ret_addr = static_cast<uint64_t>(set_entry + 5);
                std::memcpy(tramp + tp, &ret_addr, 8); tp += 8;

                uint8_t* hook_stub = tramp + 32;
                const uint64_t fn = reinterpret_cast<uint64_t>(
                    static_cast<void(*)(void*, const char*)>(HookedUiTextSetText));
                size_t sp = 0;
                hook_stub[sp++] = 0x48; hook_stub[sp++] = 0xB8;
                std::memcpy(hook_stub + sp, &fn, 8); sp += 8;
                hook_stub[sp++] = 0xFF; hook_stub[sp++] = 0xE0;

                DWORD old_p = 0;
                VirtualProtect(tramp, 64, PAGE_EXECUTE_READ, &old_p);
                FlushInstructionCache(GetCurrentProcess(), tramp, 64);

                g_orig_ui_settext = reinterpret_cast<UiSetTextFn>(tramp);

                DWORD entry_prot = 0;
                if (VirtualProtect(reinterpret_cast<void*>(set_entry), 5, PAGE_EXECUTE_READWRITE, &entry_prot)) {
                    uint8_t jmp[5]{};
                    jmp[0] = 0xE9;
                    const int32_t entry_rel = static_cast<int32_t>(
                        reinterpret_cast<int64_t>(hook_stub) - static_cast<int64_t>(set_entry + 5));
                    std::memcpy(jmp + 1, &entry_rel, 4);
                    std::memcpy(reinterpret_cast<void*>(set_entry), jmp, 5);
                    DWORD dummy = 0;
                    VirtualProtect(reinterpret_cast<void*>(set_entry), 5, entry_prot, &dummy);
                    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(set_entry), 5);
                    LogInfo("HOOK", "UITEXT_TR_ACTIVE",
                            "Hooked fdk::ui::Text::SetText (0x1407DDA00) for ZHTK token & JP UI translation.");
                }
            }
        }
    } else {
        LogWarn("HOOK", "E233", "ui_text_set_text_0x7dda00 not uniquely matched; ZHTK replacement skipped.");
    }

    // 10. 修复 0x86F3E2 处的 7 元素语言代码/后缀指针表 (ysx_pn.exe+0xA9F558) 在 enum=7 时越界读取("__\0\0it")导致 strlen 崩溃
    {
        AobResult r_lang_suffix{};
        if (CheckUniqueTarget(
                "lang_suffix_table_7",
                "48 8B F9 48 63 C2 33 C9 48 8D 1D ?? ?? ?? ?? 0F 57 C0 48 8B 1C C3 0F 11 07 48 89 4F 10 48 89 4F 18 48 8B CB",
                0, r_lang_suffix)) {
            const uintptr_t disp_addr = r_lang_suffix.address + 11;
            const uintptr_t next_rip  = r_lang_suffix.address + 15;
            int32_t orig_disp = 0;
            std::memcpy(&orig_disp, reinterpret_cast<const void*>(disp_addr), 4);
            const uintptr_t orig_tbl_addr = next_rip + orig_disp;
            const auto* orig_tbl = reinterpret_cast<const char* const*>(orig_tbl_addr);
            if (IsReadable(orig_tbl, sizeof(const char*) * 7)) {
                auto** new_tbl = static_cast<const char**>(AllocNearModule(next_rip, 4096));
                if (new_tbl) {
                    for (size_t i = 0; i < 7; ++i) new_tbl[i] = orig_tbl[i];
                    // enum 7 ("Chinese") 复用英文槽位（与 image_eng / table_eng / ui_eng 体系一致）
                    // 若 orig_tbl[1] 可读则用 [1]，否则退回 [0]
                    new_tbl[7] = (orig_tbl[1] && IsReadable(orig_tbl[1], 1)) ? orig_tbl[1] : orig_tbl[0];
                    DWORD dummy = 0;
                    VirtualProtect(new_tbl, 4096, PAGE_READONLY, &dummy);
                    if (PatchDisp32("lang_suffix_table_7.ptr", disp_addr, next_rip,
                                    reinterpret_cast<uintptr_t>(new_tbl))) {
                        char buf[256]{};
                        std::snprintf(buf, sizeof(buf),
                                      "Expanded lang_suffix_table [7]->[8] (orig@0x%llX -> new@0x%llX): [0]=\"%s\" [1]=\"%s\" [7]=\"%s\"",
                                      static_cast<unsigned long long>(orig_tbl_addr),
                                      static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(new_tbl)),
                                      (orig_tbl[0] && IsReadable(orig_tbl[0], 1)) ? orig_tbl[0] : "?",
                                      (orig_tbl[1] && IsReadable(orig_tbl[1], 1)) ? orig_tbl[1] : "?",
                                      (new_tbl[7] && IsReadable(new_tbl[7], 1)) ? new_tbl[7] : "?");
                        LogInfo("HOOK", "LANG_SUFFIX_8_ACTIVE", buf);
                    }
                } else {
                    LogWarn("PATCH", "E234", "Failed to allocate near-module page for lang_suffix_table[8].");
                }
            } else {
                LogWarn("PATCH", "E235", "orig lang_suffix_table[7] is not readable; skipped.");
            }
        } else {
            LogWarn("HOOK", "E236", "lang_suffix_table_7 pattern not uniquely matched; help-page crash fix skipped.");
        }
    }

    return ok_all;
}

} // namespace chs_mod
