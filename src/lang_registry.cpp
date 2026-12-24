#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "chs_mod_core.h"
#include "ysx_mod_plugin.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace chs_mod {
namespace {

constexpr size_t kMaxCustomLanguages = 16;
constexpr uint32_t kLocalizerEntrySize = 32u; // sizeof(std::string) in MSVC x64

struct LangEnumEntry {
    int32_t value;
    int32_t pad;
    const char* name;
};

struct RegisteredLang {
    std::string mod_id;
    std::string lang_name;
    std::string message_yaml_rel;
    std::string fallback_yaml_rel;
    int32_t fallback_suffix_enum = 1;
    int32_t enum_id = -1;
    int32_t mess_opt_id = -1;
    int32_t mess_desc_id = -1;
    bool revoked = false;
};

// Lightweight atomic patch transaction for all language-table edits
struct PatchRecord {
    std::string name;
    uintptr_t address = 0;
    uint8_t orig_bytes[16]{};
    uint8_t new_bytes[16]{};
    size_t len = 0;
    DWORD orig_protect = 0;
    bool has_orig_protect = false;
    bool applied = false;
};

class PatchTransaction {
public:
    void Begin() {
        records_.clear();
        committed_ = false;
    }

    bool StageBytes(const char* name, uintptr_t addr, const void* new_data, size_t len,
                    const void* expected_orig = nullptr) {
        if (!addr || !new_data || len == 0 || len > sizeof(PatchRecord::orig_bytes)) {
            return false;
        }
        PatchRecord rec{};
        rec.name = name ? name : "";
        rec.address = addr;
        rec.len = len;
        std::memcpy(rec.orig_bytes, reinterpret_cast<const void*>(addr), len);
        if (expected_orig && std::memcmp(rec.orig_bytes, expected_orig, len) != 0) {
            return false;
        }
        std::memcpy(rec.new_bytes, new_data, len);
        records_.push_back(rec);
        return true;
    }

    bool StageDisp32(const char* name, uintptr_t disp_addr, uintptr_t next_rip, uintptr_t target) {
        const int64_t rel = static_cast<int64_t>(target) - static_cast<int64_t>(next_rip);
        if (rel < INT32_MIN || rel > INT32_MAX) return false;
        const int32_t disp = static_cast<int32_t>(rel);
        return StageBytes(name, disp_addr, &disp, sizeof(disp));
    }

    bool StageImm32(const char* name, uintptr_t imm_addr, uint32_t expected_old, uint32_t new_val) {
        return StageBytes(name, imm_addr, &new_val, sizeof(new_val), &expected_old);
    }

    bool StageImm8(const char* name, uintptr_t imm_addr, uint8_t expected_old, uint8_t new_val) {
        return StageBytes(name, imm_addr, &new_val, sizeof(new_val), &expected_old);
    }

    size_t StagedCount() const { return records_.size(); }

    bool ApplyAll(std::string* out_failed_name = nullptr) {
        if (committed_) {
            if (out_failed_name) *out_failed_name = "<already_committed>";
            return false;
        }
        for (auto& rec : records_) {
            if (rec.applied) continue;
            DWORD old_prot = 0;
            if (!VirtualProtect(reinterpret_cast<void*>(rec.address), rec.len, PAGE_EXECUTE_READWRITE, &old_prot)) {
                if (out_failed_name) *out_failed_name = rec.name;
                return false;
            }
            if (!rec.has_orig_protect) {
                rec.orig_protect = old_prot;
                rec.has_orig_protect = true;
            }
            std::memcpy(reinterpret_cast<void*>(rec.address), rec.new_bytes, rec.len);
            rec.applied = true;
            DWORD dummy = 0;
            const BOOL prot_ok = VirtualProtect(reinterpret_cast<void*>(rec.address), rec.len, rec.orig_protect, &dummy);
            const BOOL flush_ok = FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(rec.address), rec.len);
            const bool write_ok =
                (std::memcmp(reinterpret_cast<const void*>(rec.address), rec.new_bytes, rec.len) == 0);
            if (!prot_ok || !flush_ok || !write_ok) {
                if (out_failed_name) *out_failed_name = rec.name;
                return false;
            }
        }
        return true;
    }

    void Commit() { committed_ = true; }

    bool RollbackAll(std::string* out_failed_name = nullptr) {
        bool all_ok = true;
        for (auto it = records_.rbegin(); it != records_.rend(); ++it) {
            if (!it->applied) continue;
            DWORD cur_prot = 0;
            if (!VirtualProtect(reinterpret_cast<void*>(it->address), it->len, PAGE_EXECUTE_READWRITE, &cur_prot)) {
                all_ok = false;
                if (out_failed_name && out_failed_name->empty()) *out_failed_name = it->name;
                continue;
            }
            std::memcpy(reinterpret_cast<void*>(it->address), it->orig_bytes, it->len);
            const DWORD restore_prot = it->has_orig_protect ? it->orig_protect : cur_prot;
            DWORD dummy = 0;
            const BOOL prot_ok = VirtualProtect(reinterpret_cast<void*>(it->address), it->len, restore_prot, &dummy);
            const BOOL flush_ok = FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(it->address), it->len);
            const bool verified =
                (std::memcmp(reinterpret_cast<const void*>(it->address), it->orig_bytes, it->len) == 0);
            if (prot_ok && flush_ok && verified) {
                it->applied = false;
            } else {
                all_ok = false;
                if (out_failed_name && out_failed_name->empty()) *out_failed_name = it->name;
            }
        }
        return all_ok;
    }

private:
    std::vector<PatchRecord> records_;
    bool committed_ = false;
};

bool IsReadable(const void* ptr, size_t len) {
    if (!ptr || len == 0) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(ptr, &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    const DWORD prot = mbi.Protect & 0xFF;
    if (prot == PAGE_NOACCESS || prot == PAGE_EXECUTE) return false;
    const auto start = reinterpret_cast<uintptr_t>(ptr);
    const auto region_end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return start + len <= region_end;
}

bool SafeReadInt32(const void* ptr, int32_t* out_val) {
    if (!ptr || !out_val) return false;
    __try {
        *out_val = *reinterpret_cast<const int32_t*>(ptr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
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

bool CheckUniqueTarget(const char* name, const char* pattern, size_t target_offset, uintptr_t& out_addr) {
    out_addr = 0;
    const AobResult res = ScanTextSection(name, pattern);
    if (res.match_count == 1 && res.address != 0) {
        out_addr = res.address + target_offset;
        return true;
    }
    return false;
}

std::string HexBytesU32(uint32_t v) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%02X %02X %02X %02X",
                  static_cast<unsigned>(v & 0xFFu),
                  static_cast<unsigned>((v >> 8) & 0xFFu),
                  static_cast<unsigned>((v >> 16) & 0xFFu),
                  static_cast<unsigned>((v >> 24) & 0xFFu));
    return buf;
}

std::string HexByteU8(uint8_t v) {
    char buf[8]{};
    std::snprintf(buf, sizeof(buf), "%02X", static_cast<unsigned>(v));
    return buf;
}

bool IsValidOriginalLangEnumTable(uintptr_t begin, uintptr_t end, size_t& out_count, int32_t& out_max_enum) {
    out_count = 0;
    out_max_enum = -1;
    if (end <= begin || (end - begin) % sizeof(LangEnumEntry) != 0) return false;
    const size_t count = (end - begin) / sizeof(LangEnumEntry);
    if (count < 2 || count > 32) return false;

    const auto* entries = reinterpret_cast<const LangEnumEntry*>(begin);
    if (!IsReadable(entries, sizeof(LangEnumEntry) * count)) return false;

    int32_t max_val = -1;
    for (size_t i = 0; i < count; ++i) {
        if (entries[i].value != static_cast<int32_t>(i)) return false;
        if (!entries[i].name || !IsReadable(entries[i].name, 2)) return false;
        if (entries[i].name[0] == '\0') return false;
        if (entries[i].value > max_val) max_val = entries[i].value;
    }
    if (std::strcmp(entries[0].name, "Auto") != 0) return false;
    if (std::strcmp(entries[1].name, "English") != 0) return false;

    out_count = count;
    out_max_enum = max_val;
    return true;
}

bool IsValidOriginalMessTable(uintptr_t begin, uintptr_t end, size_t& out_count, int32_t& out_last_id) {
    out_count = 0;
    out_last_id = -1;
    if (end <= begin || (end - begin) % sizeof(LangEnumEntry) != 0) return false;
    const size_t count = (end - begin) / sizeof(LangEnumEntry);
    if (count < 200 || count > 4096) return false;
    const auto* entries = reinterpret_cast<const LangEnumEntry*>(begin);
    if (!IsReadable(entries, sizeof(LangEnumEntry) * count)) return false;
    if (!entries[0].name || !IsReadable(entries[0].name, 10)) return false;
    if (std::strcmp(entries[0].name, "MESS_TEST") != 0) return false;

    bool has_eng_opt = false;
    for (size_t i = 0; i < count; ++i) {
        if (entries[i].name && IsReadable(entries[i].name, 42) &&
            std::strcmp(entries[i].name, "MESS_SETTINGS_OPTION_text_language_English") == 0) {
            has_eng_opt = true;
            break;
        }
    }
    if (!has_eng_opt) return false;

    out_count = count;
    out_last_id = entries[count - 1].value;
    return true;
}

bool FindUniqueLangEnumScan(const char* name, const uint8_t* tail, size_t tail_len,
                            uint8_t second_lea_modrm, uintptr_t& out_addr,
                            uintptr_t& out_tbl_begin, uintptr_t& out_tbl_end,
                            size_t& out_count, int32_t& out_max_enum) {
    out_addr = out_tbl_begin = out_tbl_end = 0;
    out_count = 0;
    out_max_enum = -1;

    uintptr_t text_start = 0;
    size_t text_size = 0;
    if (!GetTextSection(text_start, text_size) || text_size < 14 + tail_len) return false;

    const auto* data = reinterpret_cast<const uint8_t*>(text_start);
    const size_t limit = text_size - (14 + tail_len);
    size_t hits = 0;

    for (size_t i = 0; i <= limit; ++i) {
        if (data[i] != 0x48 || data[i + 1] != 0x8D || data[i + 2] != 0x05) continue;
        if (data[i + 7] != 0x48 || data[i + 8] != 0x8D || data[i + 9] != second_lea_modrm) continue;
        if (std::memcmp(data + i + 14, tail, tail_len) != 0) continue;

        int32_t disp_begin = 0, disp_end = 0;
        std::memcpy(&disp_begin, data + i + 3, 4);
        std::memcpy(&disp_end, data + i + 10, 4);

        const uintptr_t target_begin = text_start + i + 7 + disp_begin;
        const uintptr_t target_end = text_start + i + 14 + disp_end;
        size_t cnt = 0;
        int32_t max_e = -1;
        if (!IsValidOriginalLangEnumTable(target_begin, target_end, cnt, max_e)) continue;

        if (hits == 0) {
            out_addr = text_start + i;
            out_tbl_begin = target_begin;
            out_tbl_end = target_end;
            out_count = cnt;
            out_max_enum = max_e;
        }
        ++hits;
    }

    if (hits != 1) {
        char buf[160]{};
        std::snprintf(buf, sizeof(buf), "%s semantic match count=%zu; unavailable.", name, hits);
        LogWarn("LANG_REG", "PROBE_MISS", buf);
        return false;
    }
    return true;
}

bool FindUniqueMessPair(const char* name, bool end_before_begin, uintptr_t& out_begin_insn,
                        uintptr_t& out_end_insn, uintptr_t& out_tbl_begin, uintptr_t& out_tbl_end,
                        size_t& out_count, int32_t& out_last_id) {
    out_begin_insn = out_end_insn = out_tbl_begin = out_tbl_end = 0;
    out_count = 0;
    out_last_id = -1;

    uintptr_t text_start = 0;
    size_t text_size = 0;
    if (!GetTextSection(text_start, text_size) || text_size < 20) return false;

    const auto* data = reinterpret_cast<const uint8_t*>(text_start);
    size_t hits = 0;

    for (size_t i = 0; i <= text_size - 16; ++i) {
        uintptr_t tb = 0, te = 0, b_insn = 0, e_insn = 0;
        if (!end_before_begin) {
            if (data[i] != 0x48 || data[i + 1] != 0x8D || data[i + 2] != 0x05) continue;
            if (data[i + 7] != 0x48 || data[i + 8] != 0x8D || data[i + 9] != 0x15) continue;
            int32_t db = 0, de = 0;
            std::memcpy(&db, data + i + 3, 4);
            std::memcpy(&de, data + i + 10, 4);
            tb = text_start + i + 7 + db;
            te = text_start + i + 14 + de;
            b_insn = text_start + i;
            e_insn = text_start + i + 7;
        } else {
            if (data[i] != 0x48 || data[i + 1] != 0x8D || data[i + 2] != 0x0D) continue;
            if (data[i + 7] != 0x48 || data[i + 8] != 0x8D || data[i + 9] != 0x05) continue;
            int32_t de = 0, db = 0;
            std::memcpy(&de, data + i + 3, 4);
            std::memcpy(&db, data + i + 10, 4);
            te = text_start + i + 7 + de;
            tb = text_start + i + 14 + db;
            e_insn = text_start + i;
            b_insn = text_start + i + 7;
        }

        size_t cnt = 0;
        int32_t last_id = -1;
        if (!IsValidOriginalMessTable(tb, te, cnt, last_id)) continue;

        if (hits == 0) {
            out_begin_insn = b_insn;
            out_end_insn = e_insn;
            out_tbl_begin = tb;
            out_tbl_end = te;
            out_count = cnt;
            out_last_id = last_id;
        }
        ++hits;
    }

    if (hits != 1) {
        char buf[160]{};
        std::snprintf(buf, sizeof(buf), "%s semantic match count=%zu; unavailable.", name, hits);
        LogWarn("LANG_REG", "PROBE_MISS", buf);
        return false;
    }
    return true;
}

struct LocSiteRef {
    const char* name = nullptr;
    uintptr_t addr = 0;
    size_t imm_offset = 0;
    int kind = 0; // 0=total, 1=stride, 2=count
    bool has_lang_cnt = false;
    size_t lang_cnt_offset = 0;
};

struct ProbedSites {
    bool ok = false;
    uintptr_t orig_lang_begin = 0;
    uintptr_t orig_lang_end = 0;
    size_t orig_lang_count = 0;
    int32_t orig_lang_max = -1;

    uintptr_t enum1_addr = 0;
    uintptr_t enum2_addr = 0;
    uintptr_t enum3_addr = 0;
    uintptr_t from_str_lea_addr = 0; // 7-byte sequence: 48 8D 77 <disp8> 48 3B FE
    uintptr_t loc_outer_cmp_imm = 0;
    uintptr_t setter_call_addr = 0;
    uintptr_t fix_wl_call_addr = 0;

    uintptr_t m1_b = 0, m1_e = 0, m2_b = 0, m2_e = 0, m3_b = 0, m3_e = 0;
    uintptr_t orig_mess_begin = 0;
    uintptr_t orig_mess_end = 0;
    size_t orig_mess_count = 0;
    int32_t orig_mess_last_id = -1;

    LocSiteRef loc_sites[15]{};
    uintptr_t de_load_base = 0;
    uintptr_t ui_add5_call_addr = 0;
    uintptr_t lang_suffix_disp_addr = 0;
    uintptr_t lang_suffix_next_rip = 0;
    const char* const* orig_suffix_tbl = nullptr;
};

std::mutex g_reg_mtx;
ProbedSites g_probed{};
bool g_probed_once = false;
bool g_finalized = false;
std::vector<RegisteredLang> g_pending_langs;

// Immutable after FinalizeLanguageRegistry() commits (read lock-free inside game hooks)
std::vector<RegisteredLang> g_committed_langs;
std::atomic<void*> g_lang_obj{nullptr};

bool IsSafeAsciiIdent(const char* s) {
    if (!s || !s[0]) return false;
    size_t len = 0;
    for (const char* p = s; *p; ++p, ++len) {
        const unsigned char c = static_cast<unsigned char>(*p);
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return len >= 2 && len <= 48;
}

std::string NormalizeYamlPath(const char* path) {
    if (!path) return {};
    std::string out(path);
    for (char& c : out) {
        if (c == '\\') c = '/';
    }
    while (!out.empty() && out.front() == '/') out.erase(out.begin());
    return out;
}

// Runtime hook trampolines (read g_committed_langs lock-free)
using SetterFn = void (*)(void*, int);
void LoggedSetter(void* self, int val, SetterFn target_fn) {
    target_fn(self, val);
    g_lang_obj.store(self, std::memory_order_release);
}

using InsertSetFn = void (*)(void* set, void* out_pair, int* key);
InsertSetFn g_orig_insert_set = nullptr;
void InsertVanillaPlusCustomLangs(void* set, void* out_pair, int* key) {
    g_orig_insert_set(set, out_pair, key);
    for (const auto& lang : g_committed_langs) {
        if (lang.revoked) continue;
        int val = lang.enum_id;
        g_orig_insert_set(set, out_pair, &val);
    }
}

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
LoaderState g_loader{};

void LoadAllCustomLocalizers() {
    if (!g_loader.get_loc || !g_loader.str_ctor || !g_loader.str_dtor || !g_loader.loc_load) return;
    auto load_one = [](int32_t lang_enum, const std::string& path) {
        if (path.empty()) return;
        void* loc = g_loader.get_loc();
        if (!loc) return;
        alignas(16) uint8_t sbuf[32]{};
        g_loader.str_ctor(sbuf, path.c_str(), path.size());
        g_loader.loc_load(loc, lang_enum, sbuf);
        g_loader.str_dtor(sbuf);
    };
    for (const auto& lang : g_committed_langs) {
        if (lang.revoked) continue;
        load_one(lang.enum_id, lang.fallback_yaml_rel);
        load_one(lang.enum_id, lang.message_yaml_rel);
        char msg[256]{};
        std::snprintf(msg, sizeof(msg), "Loaded custom Localizer enum=%d (\"%s\"): %s",
                      lang.enum_id, lang.lang_name.c_str(), lang.message_yaml_rel.c_str());
        LogInfo("LANG_REG", "LOAD_YAML_OK", msg);
    }
}

struct alignas(8) MessVariant {
    uint8_t payload[0x20];
    int8_t tag;
    uint8_t pad[7];
};
using AddOptionFn = void (*)(void* widget, const int32_t* p_enum, const void* p_label, const void* p_desc);
AddOptionFn g_orig_add_option = nullptr;

void AddVanillaPlusCustomOptions(void* widget, const int32_t* p_enum,
                                 const void* p_label, const void* p_desc) {
    g_orig_add_option(widget, p_enum, p_label, p_desc);
    for (const auto& lang : g_committed_langs) {
        if (lang.revoked) continue;
        if (lang.enum_id >= 0 && lang.mess_opt_id >= 0 && lang.mess_desc_id >= 0) {
            MessVariant lbl{}, dsc{};
            std::memcpy(lbl.payload, &lang.mess_opt_id, sizeof(int32_t));
            std::memcpy(dsc.payload, &lang.mess_desc_id, sizeof(int32_t));
            const int32_t eid = lang.enum_id;
            g_orig_add_option(widget, &eid, &lbl, &dsc);
        }
    }
}

uintptr_t DecodeCallTarget(uintptr_t call_addr) {
    int32_t rel = 0;
    std::memcpy(&rel, reinterpret_cast<const void*>(call_addr + 1), 4);
    return call_addr + 5 + rel;
}

LangEnumEntry* BuildExtendedLangEnumTable(uintptr_t anchor, const ProbedSites& ps,
                                          const std::vector<RegisteredLang>& customs) {
    const size_t new_count = ps.orig_lang_count + customs.size();
    const auto* orig_entries = reinterpret_cast<const LangEnumEntry*>(ps.orig_lang_begin);

    size_t str_bytes = 0;
    for (size_t i = 0; i < ps.orig_lang_count; ++i) {
        str_bytes += std::strlen(orig_entries[i].name) + 1;
    }
    for (const auto& c : customs) {
        str_bytes += c.lang_name.size() + 1;
    }
    const size_t total_bytes = sizeof(LangEnumEntry) * new_count + str_bytes;
    uint8_t* page = static_cast<uint8_t*>(AllocNearModuleExec(anchor, total_bytes));
    if (!page) return nullptr;

    auto* table = reinterpret_cast<LangEnumEntry*>(page);
    char* str_cursor = reinterpret_cast<char*>(page + sizeof(LangEnumEntry) * new_count);

    for (size_t i = 0; i < ps.orig_lang_count; ++i) {
        const size_t len = std::strlen(orig_entries[i].name) + 1;
        std::memcpy(str_cursor, orig_entries[i].name, len);
        table[i].value = orig_entries[i].value;
        table[i].pad = 0;
        table[i].name = str_cursor;
        str_cursor += len;
    }
    for (size_t i = 0; i < customs.size(); ++i) {
        const size_t idx = ps.orig_lang_count + i;
        const size_t len = customs[i].lang_name.size() + 1;
        std::memcpy(str_cursor, customs[i].lang_name.c_str(), len);
        table[idx].value = customs[i].enum_id;
        table[idx].pad = 0;
        table[idx].name = str_cursor;
        str_cursor += len;
    }

    DWORD dummy = 0;
    if (!VirtualProtect(page, total_bytes, PAGE_READONLY, &dummy)) return nullptr;
    return table;
}

LangEnumEntry* BuildExtendedMessTable(uintptr_t anchor, const ProbedSites& ps,
                                      std::vector<RegisteredLang>& customs,
                                      size_t& out_new_count) {
    out_new_count = ps.orig_mess_count + customs.size() * 2;
    std::vector<std::string> opt_keys;
    std::vector<std::string> desc_keys;
    opt_keys.reserve(customs.size());
    desc_keys.reserve(customs.size());

    size_t str_bytes = 0;
    for (const auto& c : customs) {
        opt_keys.push_back("MESS_SETTINGS_OPTION_text_language_" + c.lang_name);
        desc_keys.push_back("MESS_SETTINGS_DESCRIPTION_text_language_" + c.lang_name);
        str_bytes += opt_keys.back().size() + 1 + desc_keys.back().size() + 1;
    }

    const size_t total_bytes = sizeof(LangEnumEntry) * out_new_count + str_bytes;
    uint8_t* page = static_cast<uint8_t*>(AllocNearModuleExec(anchor, total_bytes));
    if (!page) return nullptr;

    auto* table = reinterpret_cast<LangEnumEntry*>(page);
    std::memcpy(table, reinterpret_cast<const void*>(ps.orig_mess_begin),
                sizeof(LangEnumEntry) * ps.orig_mess_count);

    char* str_cursor = reinterpret_cast<char*>(page + sizeof(LangEnumEntry) * out_new_count);
    int32_t next_id = ps.orig_mess_last_id + 1;

    for (size_t i = 0; i < customs.size(); ++i) {
        const size_t base_idx = ps.orig_mess_count + i * 2;
        const size_t opt_len = opt_keys[i].size() + 1;
        const size_t desc_len = desc_keys[i].size() + 1;

        std::memcpy(str_cursor, opt_keys[i].c_str(), opt_len);
        table[base_idx].value = next_id;
        table[base_idx].pad = 0;
        table[base_idx].name = str_cursor;
        customs[i].mess_opt_id = next_id;
        str_cursor += opt_len;
        ++next_id;

        std::memcpy(str_cursor, desc_keys[i].c_str(), desc_len);
        table[base_idx + 1].value = next_id;
        table[base_idx + 1].pad = 0;
        table[base_idx + 1].name = str_cursor;
        customs[i].mess_desc_id = next_id;
        str_cursor += desc_len;
        ++next_id;
    }

    DWORD dummy = 0;
    if (!VirtualProtect(page, total_bytes, PAGE_READONLY, &dummy)) return nullptr;
    return table;
}

bool ProbeSitesInternal(ProbedSites& ps) {
    ps = {};

    // 1. Probe lang_enum_names [0..N-1] dynamically (no hardcoded N=7)
    static const uint8_t kScan1Tail[] = {0x39, 0x08, 0x74, 0x5C, 0x48, 0x83, 0xC0, 0x10, 0x48, 0x3B, 0xC2, 0x75, 0xF3};
    static const uint8_t kScan3Tail[] = {0x45, 0x33, 0xC0, 0x66, 0x90, 0x39, 0x10, 0x74, 0x42, 0x48, 0x83, 0xC0, 0x10};

    uintptr_t e1_tb = 0, e1_te = 0, e3_tb = 0, e3_te = 0;
    size_t e1_cnt = 0, e3_cnt = 0;
    int32_t e1_max = -1, e3_max = -1;
    if (!FindUniqueLangEnumScan("lang_enum_scan_1", kScan1Tail, sizeof(kScan1Tail), 0x15,
                                ps.enum1_addr, e1_tb, e1_te, e1_cnt, e1_max) ||
        !FindUniqueLangEnumScan("lang_enum_scan_3", kScan3Tail, sizeof(kScan3Tail), 0x0D,
                                ps.enum3_addr, e3_tb, e3_te, e3_cnt, e3_max) ||
        e1_tb != e3_tb || e1_te != e3_te || e1_cnt != e3_cnt) {
        return false;
    }
    ps.orig_lang_begin = e1_tb;
    ps.orig_lang_end = e1_te;
    ps.orig_lang_count = e1_cnt;
    ps.orig_lang_max = e1_max;

    // 2. Probe MESS_SETTINGS dynamically
    uintptr_t m1_tb = 0, m1_te = 0, m3_tb = 0, m3_te = 0;
    size_t m1_cnt = 0, m3_cnt = 0;
    int32_t m1_last = -1, m3_last = -1;
    if (!FindUniqueMessPair("mess_ref_1", false, ps.m1_b, ps.m1_e, m1_tb, m1_te, m1_cnt, m1_last) ||
        !FindUniqueMessPair("mess_ref_3", true,  ps.m3_b, ps.m3_e, m3_tb, m3_te, m3_cnt, m3_last) ||
        m1_tb != m3_tb || m1_te != m3_te || m1_cnt != m3_cnt) {
        return false;
    }
    ps.orig_mess_begin = m1_tb;
    ps.orig_mess_end = m1_te;
    ps.orig_mess_count = m1_cnt;
    ps.orig_mess_last_id = m1_last;

    const uint32_t old_count  = static_cast<uint32_t>(ps.orig_mess_count);
    const uint32_t old_stride = old_count * kLocalizerEntrySize;
    const uint32_t old_total  = static_cast<uint32_t>(ps.orig_lang_count) * old_stride;
    const uint8_t  old_langs  = static_cast<uint8_t>(ps.orig_lang_count);
    const std::string hx_total  = HexBytesU32(old_total);
    const std::string hx_stride = HexBytesU32(old_stride);
    const std::string hx_count  = HexBytesU32(old_count);
    const std::string hx_langs  = HexByteU8(old_langs);

    // 3. Probe lang_enum_call_2 (dynamically bound to old_total)
    {
        const std::string pat =
            "48 83 EC 38 0F 10 01 4C 8B C2 "
            "48 8D 0D ?? ?? ?? ?? 48 8D 54 24 20 0F 29 44 24 20 E8 ?? ?? ?? ?? 48 83 C4 38 C3 "
            "CC CC CC CC CC CC CC CC CC CC CC 40 53 48 83 EC 20 48 8B 05 ?? ?? ?? ?? 48 85 C0 75 5F B9 " +
            hx_total;
        if (!CheckUniqueTarget("lang_enum_call_2", pat.c_str(), 0x0A, ps.enum2_addr)) return false;
    }

    // 4. Probe lang_enum_from_str_end (matches disp8 = orig_lang_count * 16 when <= 0x70)
    {
        const size_t orig_tbl_bytes = ps.orig_lang_count * sizeof(LangEnumEntry);
        if (orig_tbl_bytes > 0x7Fu) return false;
        const std::string pat =
            "48 8D 44 24 50 48 89 44 24 30 48 8D 77 " + HexByteU8(static_cast<uint8_t>(orig_tbl_bytes)) +
            " 48 3B FE 0F 84 C2 00 00 00";
        if (!CheckUniqueTarget("lang_enum_from_str_end", pat.c_str(), 10, ps.from_str_lea_addr)) return false;
    }

    // 5. Probe localizer_outer_cmp (dynamically matches orig_lang_count)
    {
        const std::string pat = "83 FE " + hx_langs + " 0F 82 C0 FE FF FF";
        if (!CheckUniqueTarget("localizer_outer_cmp", pat.c_str(), 2, ps.loc_outer_cmp_imm)) return false;
    }

    // 6. Probe setter, whitelist, mess_ref_2
    if (!CheckUniqueTarget("text_lang_setter_call",
                           "0F 45 94 24 A0 00 00 00 48 8B 06 4C 8B 00 48 8B CE 41 FF D0 90",
                           8, ps.setter_call_addr)) {
        return false;
    }
    if (!CheckUniqueTarget("fix_lang_whitelist",
                           "C7 45 6F 05 00 00 00 4C 8D 45 6F 48 8D 55 A7 48 8D 4D B7 E8 ?? ?? ?? ?? 48 8D 4D F7",
                           19, ps.fix_wl_call_addr)) {
        return false;
    }
    {
        const std::string pat =
            "45 33 F6 4C 8D 2D ?? ?? ?? ?? 0F 1F 80 00 00 00 00 "
            "49 63 C6 48 69 E8 " + hx_stride + " 49 03 EC 33 DB 48 8B FD";
        if (!CheckUniqueTarget("mess_ref_2", pat.c_str(), 0x03, ps.m2_e)) return false;
        ps.m2_b = ps.m2_e + 0x2E;
        const auto* pb = reinterpret_cast<const uint8_t*>(ps.m2_b);
        if (!IsReadable(pb, 7) || pb[0] != 0x48 || pb[1] != 0x8D || pb[2] != 0x05) return false;
    }

    // 7. Probe all 15 Localizer sites dynamically
    struct PatternSpec {
        const char* name;
        std::string pattern;
        size_t imm_offset;
        int kind;
        bool has_lang_cnt;
        size_t lang_cnt_offset;
    };
    const PatternSpec specs[15] = {
        {"loc_total_1",  "C0 75 5F B9 " + hx_total + " E8",                             4, 0, false, 0},
        {"loc_total_2",  "0C 00 90 BA " + hx_total + " 48 8B CB E8",                    4, 0, false, 0},
        {"loc_total_3",  "48 8B EA BA " + hx_total + " 48 8B 4D 30",                    4, 0, false, 0},
        {"loc_total_4",  "EA FF 90 BA " + hx_total + " 48 8B CB 48",                    4, 0, false, 0},
        {"loc_stride_1", "00 00 00 BA " + hx_stride + " 41 B8 " + hx_langs + " 00",     4, 1, true,  10},
        {"loc_stride_2", "FF FF FF BA " + hx_stride + " 41 B8 " + hx_langs + " 00",     4, 1, true,  10},
        {"loc_stride_3", "C6 48 69 E8 " + hx_stride + " 49 03 EC 33",                   4, 1, false, 0},
        {"loc_stride_4", "44 A4 FF BA " + hx_stride + " 41 B8 " + hx_langs + " 00",     4, 1, true,  10},
        {"loc_stride_5", "60 48 69 C0 " + hx_stride + " 48 03 84 24",                   4, 1, false, 0},
        {"loc_stride_6", "7C 82 FF BA " + hx_stride + " 41 B8 " + hx_langs + " 00",     4, 1, true,  10},
        {"loc_cnt_1",    "00 00 41 B8 " + hx_count + " E8 C9 D5 67",                    4, 2, false, 0},
        {"loc_cnt_2",    "00 00 41 B8 " + hx_count + " E8 80 24 0C",                    4, 2, false, 0},
        {"loc_cnt_3",    "C7 20 81 FB " + hx_count + " 0F 82 ED FE",                    4, 2, false, 0},
        {"loc_cnt_4",    "C5 41 81 FD " + hx_count + " 0F 82 D3 FC",                    4, 2, false, 0},
        {"loc_cnt_5",    "1B 49 69 C0 " + hx_count + " 48 03 C3 48",                    4, 2, false, 0},
    };
    for (size_t i = 0; i < 15; ++i) {
        uintptr_t addr = 0;
        if (!CheckUniqueTarget(specs[i].name, specs[i].pattern.c_str(), 0, addr)) return false;
        ps.loc_sites[i] = {specs[i].name, addr, specs[i].imm_offset, specs[i].kind,
                           specs[i].has_lang_cnt, specs[i].lang_cnt_offset};
    }

    // 8. Probe Localizer::load post-de tail, UI dropdown add5 call, and lang_suffix_table
    if (!CheckUniqueTarget(
            "localizer_de_load_tail",
            "E8 F0 9D 02 00 48 8B D8 0F 57 C0 0F 11 84 24 00 01 00 00 "
            "0F 57 C9 F3 0F 7F 8C 24 10 01 00 00 41 B8 1D 00 00 00 "
            "48 8D 15 ?? ?? ?? ?? 48 8D 8C 24 00 01 00 00 E8 ?? ?? ?? ?? "
            "90 4C 8D 84 24 00 01 00 00 BA 03 00 00 00 48 8B CB E8 ?? ?? ?? ?? "
            "90 48 8D 8C 24 00 01 00 00 E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B D8",
            0, ps.de_load_base)) {
        return false;
    }

    if (!CheckUniqueTarget(
            "ui_text_lang_add5_call",
            "C7 45 14 8D 00 00 00 48 8D 55 14 48 8D 8D 30 40 00 00 E8 ?? ?? ?? ?? "
            "C7 45 18 05 00 00 00 4C 8B CB 4C 8B C0 48 8D 55 18 48 8B CF E8 ?? ?? ?? ??",
            43, ps.ui_add5_call_addr)) {
        return false;
    }

    uintptr_t suffix_base = 0;
    if (!CheckUniqueTarget(
            "lang_suffix_table",
            "48 8B F9 48 63 C2 33 C9 48 8D 1D ?? ?? ?? ?? 0F 57 C0 48 8B 1C C3 0F 11 07 48 89 4F 10 48 89 4F 18 48 8B CB",
            0, suffix_base)) {
        return false;
    }
    ps.lang_suffix_disp_addr = suffix_base + 11;
    ps.lang_suffix_next_rip  = suffix_base + 15;
    int32_t orig_disp = 0;
    std::memcpy(&orig_disp, reinterpret_cast<const void*>(ps.lang_suffix_disp_addr), 4);
    ps.orig_suffix_tbl = reinterpret_cast<const char* const*>(ps.lang_suffix_next_rip + orig_disp);
    if (!IsReadable(ps.orig_suffix_tbl, sizeof(const char*) * ps.orig_lang_count)) return false;

    ps.ok = true;
    return true;
}

} // namespace

bool ProbeLanguageRegistry() {
    std::lock_guard<std::mutex> lk(g_reg_mtx);
    if (g_probed_once) return g_probed.ok;
    g_probed_once = true;
    if (ProbeSitesInternal(g_probed)) {
        char msg[200]{};
        std::snprintf(msg, sizeof(msg),
                      "Dynamic Language Registry ready: vanilla_langs=%zu (max_enum=%d), vanilla_mess=%zu (last_id=%d).",
                      g_probed.orig_lang_count, g_probed.orig_lang_max,
                      g_probed.orig_mess_count, g_probed.orig_mess_last_id);
        LogInfo("LANG_REG", "PROBE_OK", msg);
        return true;
    }
    LogWarn("LANG_REG", "PROBE_FAIL", "Dynamic Language Registry unavailable for this game binary.");
    return false;
}

bool IsLanguageRegistryAvailable() {
    std::lock_guard<std::mutex> lk(g_reg_mtx);
    return g_probed.ok;
}

int32_t RegisterCustomLanguage(const YsXCustomLanguageDesc* desc) {
    if (!desc || desc->struct_size < sizeof(YsXCustomLanguageDesc)) {
        LogWarn("LANG_REG", "REG_INVALID", "RegisterCustomLanguage rejected: null or undersized descriptor.");
        return -1;
    }
    if (!desc->mod_id || !desc->mod_id[0] || !IsSafeAsciiIdent(desc->lang_name) ||
        !desc->message_yaml_rel || !desc->message_yaml_rel[0]) {
        LogWarn("LANG_REG", "REG_INVALID", "RegisterCustomLanguage rejected: invalid mod_id, lang_name, or message_yaml_rel.");
        return -1;
    }

    std::lock_guard<std::mutex> lk(g_reg_mtx);
    if (!g_probed_once) {
        g_probed_once = true;
        ProbeSitesInternal(g_probed);
    }
    if (!g_probed.ok) {
        LogWarn("LANG_REG", "REG_UNAVAIL", "RegisterCustomLanguage rejected: Language Registry probe unavailable.");
        return -1;
    }
    if (g_finalized) {
        LogWarn("LANG_REG", "REG_TOO_LATE",
                std::string("RegisterCustomLanguage rejected for mod=") + desc->mod_id +
                ": must be called during YsXMod_EarlyInit (early_init=1 in mod.ini).");
        return -1;
    }
    if (g_pending_langs.size() >= kMaxCustomLanguages) {
        LogWarn("LANG_REG", "REG_FULL", "RegisterCustomLanguage rejected: maximum custom language slots reached.");
        return -1;
    }

    // Reject duplicate lang_name against vanilla entries and pending custom entries
    const auto* vanilla = reinterpret_cast<const LangEnumEntry*>(g_probed.orig_lang_begin);
    for (size_t i = 0; i < g_probed.orig_lang_count; ++i) {
        if (_stricmp(vanilla[i].name, desc->lang_name) == 0) {
            LogWarn("LANG_REG", "REG_DUP",
                    std::string("RegisterCustomLanguage rejected: lang_name conflicts with vanilla language: ") +
                    desc->lang_name);
            return -1;
        }
    }
    for (const auto& existing : g_pending_langs) {
        if (existing.revoked) continue;
        if (_stricmp(existing.lang_name.c_str(), desc->lang_name) == 0) {
            LogWarn("LANG_REG", "REG_DUP",
                    std::string("RegisterCustomLanguage rejected: duplicate lang_name already registered: ") +
                    desc->lang_name);
            return -1;
        }
    }

    RegisteredLang entry{};
    entry.mod_id = desc->mod_id;
    entry.lang_name = desc->lang_name;
    entry.message_yaml_rel = NormalizeYamlPath(desc->message_yaml_rel);
    entry.fallback_yaml_rel = (desc->fallback_yaml_rel && desc->fallback_yaml_rel[0])
                                  ? NormalizeYamlPath(desc->fallback_yaml_rel)
                                  : "multilanguage/message_en.yaml";
    entry.fallback_suffix_enum =
        (desc->fallback_suffix_enum >= 0 &&
         static_cast<size_t>(desc->fallback_suffix_enum) < g_probed.orig_lang_count)
            ? desc->fallback_suffix_enum
            : 1;
    // Slots are append-only (revoked entries remain as safe tombstones) so enum_id is strictly monotonic.
    entry.enum_id = g_probed.orig_lang_max + 1 + static_cast<int32_t>(g_pending_langs.size());
    g_pending_langs.push_back(entry);

    char msg[256]{};
    std::snprintf(msg, sizeof(msg),
                  "Registered custom language: mod=%s lang=\"%s\" assigned_enum=%d (orig_max=%d) yaml=\"%s\"",
                  entry.mod_id.c_str(), entry.lang_name.c_str(), entry.enum_id,
                  g_probed.orig_lang_max, entry.message_yaml_rel.c_str());
    LogInfo("LANG_REG", "REGISTERED", msg);
    return entry.enum_id;
}

void RevokeCustomLanguagesForMod(const std::string& mod_id) {
    if (mod_id.empty()) return;
    std::lock_guard<std::mutex> lk(g_reg_mtx);
    if (g_finalized) return;
    size_t revoked_cnt = 0;
    for (auto& r : g_pending_langs) {
        if (!r.revoked && _stricmp(r.mod_id.c_str(), mod_id.c_str()) == 0) {
            r.revoked = true;
            r.lang_name = "_revoked_" + std::to_string(r.enum_id);
            ++revoked_cnt;
        }
    }
    if (revoked_cnt > 0) {
        LogWarn("LANG_REG", "REVOKED", "Soft-revoked custom language registration(s) for failed mod: " + mod_id);
    }
}

bool HasRegisteredCustomLanguages() {
    std::lock_guard<std::mutex> lk(g_reg_mtx);
    for (const auto& r : g_pending_langs) if (!r.revoked) return true;
    for (const auto& r : g_committed_langs) if (!r.revoked) return true;
    return false;
}

bool FinalizeLanguageRegistry(std::vector<std::string>* out_registered_mod_ids) {
    std::vector<RegisteredLang> customs;
    ProbedSites ps{};
    {
        std::lock_guard<std::mutex> lk(g_reg_mtx);
        if (g_finalized) return true;
        g_finalized = true;
        bool any_active = false;
        for (const auto& r : g_pending_langs) { if (!r.revoked) { any_active = true; break; } }
        if (!any_active) {
            return true; // Zero active custom languages registered: 0 bytes patched in game memory!
        }
        customs = g_pending_langs;
        ps = g_probed;
    }

    if (out_registered_mod_ids) {
        out_registered_mod_ids->clear();
        for (const auto& c : customs) {
            if (c.revoked) continue;
            if (std::find(out_registered_mod_ids->begin(), out_registered_mod_ids->end(), c.mod_id) ==
                out_registered_mod_ids->end()) {
                out_registered_mod_ids->push_back(c.mod_id);
            }
        }
    }

    if (!ps.ok) {
        LogError("LANG_REG", "FINALIZE_FAIL", "Cannot finalize custom languages: probed sites invalid.");
        return false;
    }

    const size_t K = customs.size();
    const size_t new_lang_count = ps.orig_lang_count + K;
    const size_t new_mess_count = ps.orig_mess_count + K * 2;
    if (new_lang_count > 127) {
        LogError("LANG_REG", "FINALIZE_FAIL", "Total language count exceeds imm8 cmp limit.");
        return false;
    }

    PatchTransaction tx;
    tx.Begin();

    auto fail_stage = [](const std::string& reason) -> bool {
        LogError("LANG_REG", "STAGE_FAIL", reason + " (0 bytes patched in game memory).");
        return false;
    };

    // 1. Extended lang_enum_names table
    LangEnumEntry* near_lang_tbl = BuildExtendedLangEnumTable(ps.enum1_addr, ps, customs);
    if (!near_lang_tbl) return fail_stage("Failed to allocate near-module lang_enum_names table.");
    const auto new_lang_begin = reinterpret_cast<uintptr_t>(near_lang_tbl);
    const auto new_lang_end   = new_lang_begin + sizeof(LangEnumEntry) * new_lang_count;
    if (!tx.StageDisp32("lang_enum_scan_1.begin", ps.enum1_addr + 3,  ps.enum1_addr + 7,  new_lang_begin) ||
        !tx.StageDisp32("lang_enum_scan_1.end",   ps.enum1_addr + 10, ps.enum1_addr + 14, new_lang_end) ||
        !tx.StageDisp32("lang_enum_call_2.begin", ps.enum2_addr + 3,  ps.enum2_addr + 7,  new_lang_begin) ||
        !tx.StageDisp32("lang_enum_scan_3.begin", ps.enum3_addr + 3,  ps.enum3_addr + 7,  new_lang_begin) ||
        !tx.StageDisp32("lang_enum_scan_3.end",   ps.enum3_addr + 10, ps.enum3_addr + 14, new_lang_end)) {
        return fail_stage("Failed to stage lang_enum_names disp32 patches.");
    }

    // 2. lang_enum_from_str_end: disp32 trampoline (eliminates signed int8 overflow for >=8 languages)
    {
        uint8_t* str_end_stub = static_cast<uint8_t*>(AllocNearModuleExec(ps.from_str_lea_addr, 32));
        if (!str_end_stub) return fail_stage("Failed to allocate stub for lang_enum_from_str_end.");

        const uint32_t new_byte_size = static_cast<uint32_t>(new_lang_count * sizeof(LangEnumEntry));
        size_t sp = 0;
        // lea rsi, [rdi + disp32]
        str_end_stub[sp++] = 0x48;
        str_end_stub[sp++] = 0x8D;
        str_end_stub[sp++] = 0xB7;
        std::memcpy(str_end_stub + sp, &new_byte_size, 4);
        sp += 4;
        // cmp rdi, rsi
        str_end_stub[sp++] = 0x48;
        str_end_stub[sp++] = 0x3B;
        str_end_stub[sp++] = 0xFE;
        // jmp rel32 back to ps.from_str_lea_addr + 7 (the je instruction)
        const uintptr_t ret_addr = ps.from_str_lea_addr + 7;
        const int64_t back_rel64 =
            static_cast<int64_t>(ret_addr) - static_cast<int64_t>(reinterpret_cast<uintptr_t>(str_end_stub) + sp + 5);
        if (back_rel64 < INT32_MIN || back_rel64 > INT32_MAX) {
            return fail_stage("lang_enum_from_str_end return jmp out of rel32 range.");
        }
        const int32_t back_rel = static_cast<int32_t>(back_rel64);
        str_end_stub[sp++] = 0xE9;
        std::memcpy(str_end_stub + sp, &back_rel, 4);
        sp += 4;

        DWORD old_p = 0;
        if (!VirtualProtect(str_end_stub, 32, PAGE_EXECUTE_READ, &old_p)) {
            return fail_stage("VirtualProtect failed for lang_enum_from_str_end stub.");
        }
        FlushInstructionCache(GetCurrentProcess(), str_end_stub, 32);

        const int64_t fwd_rel64 =
            static_cast<int64_t>(reinterpret_cast<uintptr_t>(str_end_stub)) -
            static_cast<int64_t>(ps.from_str_lea_addr + 5);
        if (fwd_rel64 < INT32_MIN || fwd_rel64 > INT32_MAX) {
            return fail_stage("lang_enum_from_str_end forward jmp out of rel32 range.");
        }
        const int32_t fwd_rel = static_cast<int32_t>(fwd_rel64);
        uint8_t patch[7]{0xE9, 0, 0, 0, 0, 0x90, 0x90};
        std::memcpy(patch + 1, &fwd_rel, 4);
        if (!tx.StageBytes("lang_enum_from_str_end.tramp", ps.from_str_lea_addr, patch, sizeof(patch))) {
            return fail_stage("Failed to stage lang_enum_from_str_end trampoline.");
        }
    }

    // 3. localizer_outer_cmp (orig_lang_count -> new_lang_count)
    if (!tx.StageImm8("localizer_outer_cmp", ps.loc_outer_cmp_imm,
                      static_cast<uint8_t>(ps.orig_lang_count), static_cast<uint8_t>(new_lang_count))) {
        return fail_stage("Failed to stage localizer_outer_cmp patch.");
    }

    // 4. text_lang_setter_call hook (captures g_lang_obj for GetActiveGameLanguage)
    {
        uint8_t* setter_stub = static_cast<uint8_t*>(AllocNearModuleExec(ps.setter_call_addr, 32));
        if (!setter_stub) return fail_stage("Failed to allocate stub for text_lang_setter_call.");
        const uint64_t fn = reinterpret_cast<uint64_t>(&LoggedSetter);
        size_t sp = 0;
        setter_stub[sp++] = 0x48; setter_stub[sp++] = 0x8B; setter_stub[sp++] = 0x06;
        setter_stub[sp++] = 0x4C; setter_stub[sp++] = 0x8B; setter_stub[sp++] = 0x00;
        setter_stub[sp++] = 0x48; setter_stub[sp++] = 0x8B; setter_stub[sp++] = 0xCE;
        setter_stub[sp++] = 0x48; setter_stub[sp++] = 0xB8;
        std::memcpy(setter_stub + sp, &fn, 8); sp += 8;
        setter_stub[sp++] = 0xFF; setter_stub[sp++] = 0xE0;

        DWORD old_p = 0;
        if (!VirtualProtect(setter_stub, 32, PAGE_EXECUTE_READ, &old_p)) {
            return fail_stage("VirtualProtect failed for text_lang_setter_call stub.");
        }
        FlushInstructionCache(GetCurrentProcess(), setter_stub, 32);

        const int64_t rel64 =
            reinterpret_cast<int64_t>(setter_stub) - static_cast<int64_t>(ps.setter_call_addr + 5);
        if (rel64 < INT32_MIN || rel64 > INT32_MAX) {
            return fail_stage("text_lang_setter_call stub out of rel32 range.");
        }
        uint8_t patch[12]{};
        patch[0] = 0xE8;
        const int32_t rel = static_cast<int32_t>(rel64);
        std::memcpy(patch + 1, &rel, 4);
        for (size_t k = 5; k < sizeof(patch); ++k) patch[k] = 0x90;
        if (!tx.StageBytes("text_lang_setter_call.hook", ps.setter_call_addr, patch, sizeof(patch))) {
            return fail_stage("Failed to stage text_lang_setter_call patch.");
        }
    }

    // 5. fix_lang_whitelist hook (inserts all registered custom enum IDs)
    {
        g_orig_insert_set = reinterpret_cast<InsertSetFn>(DecodeCallTarget(ps.fix_wl_call_addr));
        uint8_t* wl_stub = static_cast<uint8_t*>(AllocNearModuleExec(ps.fix_wl_call_addr, 32));
        if (!wl_stub) return fail_stage("Failed to allocate stub for fix_lang_whitelist.");
        const uint64_t fn = reinterpret_cast<uint64_t>(&InsertVanillaPlusCustomLangs);
        size_t sp = 0;
        wl_stub[sp++] = 0x48; wl_stub[sp++] = 0xB8;
        std::memcpy(wl_stub + sp, &fn, 8); sp += 8;
        wl_stub[sp++] = 0xFF; wl_stub[sp++] = 0xE0;
        DWORD old_p = 0;
        if (!VirtualProtect(wl_stub, 32, PAGE_EXECUTE_READ, &old_p)) {
            return fail_stage("VirtualProtect failed for fix_lang_whitelist stub.");
        }
        FlushInstructionCache(GetCurrentProcess(), wl_stub, 32);
        if (!tx.StageDisp32("fix_lang_whitelist.hook", ps.fix_wl_call_addr + 1,
                            ps.fix_wl_call_addr + 5, reinterpret_cast<uintptr_t>(wl_stub))) {
            return fail_stage("Failed to stage fix_lang_whitelist patch.");
        }
    }

    // 6. Extended MESS_SETTINGS table (+2 entries per custom language)
    {
        size_t built_mess_count = 0;
        LangEnumEntry* near_mess = BuildExtendedMessTable(ps.m1_b, ps, customs, built_mess_count);
        if (!near_mess || built_mess_count != new_mess_count) {
            return fail_stage("BuildExtendedMessTable allocation failed.");
        }
        const auto new_begin = reinterpret_cast<uintptr_t>(near_mess);
        const auto new_end   = new_begin + sizeof(LangEnumEntry) * built_mess_count;
        if (!tx.StageDisp32("mess_ref_1.begin", ps.m1_b + 3, ps.m1_b + 7, new_begin) ||
            !tx.StageDisp32("mess_ref_1.end",   ps.m1_e + 3, ps.m1_e + 7, new_end) ||
            !tx.StageDisp32("mess_ref_3.begin", ps.m3_b + 3, ps.m3_b + 7, new_begin) ||
            !tx.StageDisp32("mess_ref_3.end",   ps.m3_e + 3, ps.m3_e + 7, new_end) ||
            !tx.StageDisp32("mess_ref_2.end",   ps.m2_e + 3, ps.m2_e + 7, new_end) ||
            !tx.StageDisp32("mess_ref_2.begin", ps.m2_b + 3, ps.m2_b + 7, new_begin)) {
            return fail_stage("Failed to stage MESS_SETTINGS disp32 patches.");
        }
    }

    // 7. Atomic Localizer [orig_lang_count][orig_mess_count] -> [new_lang_count][new_mess_count]
    {
        const uint32_t old_count  = static_cast<uint32_t>(ps.orig_mess_count);
        const uint32_t new_count  = static_cast<uint32_t>(new_mess_count);
        const uint32_t old_stride = old_count * kLocalizerEntrySize;
        const uint32_t new_stride = new_count * kLocalizerEntrySize;
        const uint32_t old_total  = static_cast<uint32_t>(ps.orig_lang_count) * old_stride;
        const uint32_t new_total  = static_cast<uint32_t>(new_lang_count) * new_stride;

        for (const auto& s : ps.loc_sites) {
            const uint32_t expected_old = (s.kind == 0) ? old_total : ((s.kind == 1) ? old_stride : old_count);
            const uint32_t target_new   = (s.kind == 0) ? new_total : ((s.kind == 1) ? new_stride : new_count);
            if (!tx.StageImm32(s.name, s.addr + s.imm_offset, expected_old, target_new)) {
                return fail_stage(std::string("Localizer imm32 stage failed at ") + s.name);
            }
            if (s.has_lang_cnt) {
                if (!tx.StageImm8(s.name, s.addr + s.lang_cnt_offset,
                                  static_cast<uint8_t>(ps.orig_lang_count),
                                  static_cast<uint8_t>(new_lang_count))) {
                    return fail_stage(std::string("Localizer lang_cnt imm8 stage failed at ") + s.name);
                }
            }
        }
    }

    // 8. Hook post-de Localizer::load to load every registered custom language's YAML
    {
        const uintptr_t base = ps.de_load_base;
        g_loader.get_loc  = reinterpret_cast<GetLocalizerFn>(DecodeCallTarget(base + 0x00));
        g_loader.str_ctor = reinterpret_cast<StringCtorFn>(DecodeCallTarget(base + 0x34));
        g_loader.loc_load = reinterpret_cast<LocalizerLoadFn>(DecodeCallTarget(base + 0x4A));
        g_loader.str_dtor = reinterpret_cast<StringDtorFn>(DecodeCallTarget(base + 0x58));
        const uintptr_t call_orig = base + 0x5D;
        const uintptr_t orig_post = DecodeCallTarget(call_orig);

        uint8_t* de_stub = static_cast<uint8_t*>(AllocNearModuleExec(call_orig, 64));
        if (!de_stub) return fail_stage("Failed to allocate stub for localizer_de_load_tail.");
        const uint64_t fn_load = reinterpret_cast<uint64_t>(&LoadAllCustomLocalizers);
        const uint64_t fn_orig = static_cast<uint64_t>(orig_post);
        size_t p = 0;
        de_stub[p++] = 0x48; de_stub[p++] = 0x83; de_stub[p++] = 0xEC; de_stub[p++] = 0x28;
        de_stub[p++] = 0x48; de_stub[p++] = 0xB8;
        std::memcpy(de_stub + p, &fn_load, 8); p += 8;
        de_stub[p++] = 0xFF; de_stub[p++] = 0xD0;
        de_stub[p++] = 0x48; de_stub[p++] = 0x83; de_stub[p++] = 0xC4; de_stub[p++] = 0x28;
        de_stub[p++] = 0x48; de_stub[p++] = 0xB8;
        std::memcpy(de_stub + p, &fn_orig, 8); p += 8;
        de_stub[p++] = 0xFF; de_stub[p++] = 0xE0;

        DWORD old_p = 0;
        if (!VirtualProtect(de_stub, 64, PAGE_EXECUTE_READ, &old_p)) {
            return fail_stage("VirtualProtect failed for localizer_de_load_tail stub.");
        }
        FlushInstructionCache(GetCurrentProcess(), de_stub, 64);
        if (!tx.StageDisp32("localizer_de_load_tail.post_call", call_orig + 1, call_orig + 5,
                            reinterpret_cast<uintptr_t>(de_stub))) {
            return fail_stage("Failed to stage localizer_de_load_tail patch.");
        }
    }

    // 9. Hook UI Text Language dropdown option registration
    {
        g_orig_add_option = reinterpret_cast<AddOptionFn>(DecodeCallTarget(ps.ui_add5_call_addr));
        uint8_t* add5_stub = static_cast<uint8_t*>(AllocNearModuleExec(ps.ui_add5_call_addr, 32));
        if (!add5_stub) return fail_stage("Failed to allocate stub for ui_text_lang_add5_call.");
        const uint64_t fn = reinterpret_cast<uint64_t>(&AddVanillaPlusCustomOptions);
        size_t sp = 0;
        add5_stub[sp++] = 0x48; add5_stub[sp++] = 0xB8;
        std::memcpy(add5_stub + sp, &fn, 8); sp += 8;
        add5_stub[sp++] = 0xFF; add5_stub[sp++] = 0xE0;
        DWORD old_p = 0;
        if (!VirtualProtect(add5_stub, 32, PAGE_EXECUTE_READ, &old_p)) {
            return fail_stage("VirtualProtect failed for ui_text_lang_add5_call stub.");
        }
        FlushInstructionCache(GetCurrentProcess(), add5_stub, 32);
        if (!tx.StageDisp32("ui_text_lang_add5_call.hook", ps.ui_add5_call_addr + 1,
                            ps.ui_add5_call_addr + 5, reinterpret_cast<uintptr_t>(add5_stub))) {
            return fail_stage("Failed to stage ui_text_lang_add5_call patch.");
        }
    }

    // 10. Expand language suffix table [orig_lang_count] -> [new_lang_count]
    {
        auto** new_tbl = static_cast<const char**>(AllocNearModuleExec(ps.lang_suffix_next_rip, 4096));
        if (!new_tbl) return fail_stage("Failed to allocate near page for lang_suffix_table.");
        for (size_t i = 0; i < ps.orig_lang_count; ++i) {
            new_tbl[i] = ps.orig_suffix_tbl[i];
        }
        for (size_t i = 0; i < K; ++i) {
            const size_t fb = static_cast<size_t>(customs[i].fallback_suffix_enum);
            const char* ptr = (fb < ps.orig_lang_count && ps.orig_suffix_tbl[fb] && IsReadable(ps.orig_suffix_tbl[fb], 1))
                                  ? ps.orig_suffix_tbl[fb]
                                  : ps.orig_suffix_tbl[0];
            new_tbl[ps.orig_lang_count + i] = ptr;
        }
        DWORD dummy = 0;
        if (!VirtualProtect(new_tbl, 4096, PAGE_READONLY, &dummy)) {
            return fail_stage("VirtualProtect failed for lang_suffix_table.");
        }
        if (!tx.StageDisp32("lang_suffix_table.ptr", ps.lang_suffix_disp_addr,
                            ps.lang_suffix_next_rip, reinterpret_cast<uintptr_t>(new_tbl))) {
            return fail_stage("Failed to stage lang_suffix_table patch.");
        }
    }

    // Publish immutable committed list BEFORE applying hooks so callbacks see valid data immediately
    g_committed_langs = customs;

    std::string failed_patch;
    if (!tx.ApplyAll(&failed_patch)) {
        LogError("LANG_REG", "APPLY_FAIL", "ApplyAll failed at patch: " + failed_patch);
        std::string rb_failed;
        if (tx.RollbackAll(&rb_failed)) {
            LogWarn("LANG_REG", "ROLLBACK_OK", "All applied language registry patches rolled back cleanly.");
        } else {
            LogError("LANG_REG", "ROLLBACK_FAIL", "Rollback failed at patch: " + rb_failed);
        }
        g_committed_langs.clear();
        return false;
    }

    tx.Commit();
    char summary[256]{};
    std::snprintf(summary, sizeof(summary),
                  "Committed %zu atomic patch(es) for %zu custom language(s): enum=%d..%d, Localizer=[%zu][%zu].",
                  tx.StagedCount(), K,
                  customs.front().enum_id, customs.back().enum_id,
                  new_lang_count, new_mess_count);
    LogInfo("LANG_REG", "COMMIT_OK", summary);
    return true;
}

int32_t GetActiveGameLanguage() {
    void* obj = g_lang_obj.load(std::memory_order_acquire);
    if (!obj) return -1;
    int32_t lang = -1;
    if (!SafeReadInt32(static_cast<const uint8_t*>(obj) + 0x0C, &lang)) return -1;
    return lang;
}

int GetActiveGameLanguageProvider(char* out_mod_id, size_t out_cap) {
    if (!out_mod_id || out_cap == 0) return 0;
    out_mod_id[0] = '\0';
    const int32_t active = GetActiveGameLanguage();
    if (active < 0) return 0;
    std::lock_guard<std::mutex> lk(g_reg_mtx);
    for (const auto& entry : g_committed_langs) {
        if (!entry.revoked && entry.enum_id == active) {
            if (entry.mod_id.size() + 1 > out_cap) return 0;
            std::memcpy(out_mod_id, entry.mod_id.c_str(), entry.mod_id.size() + 1);
            return 1;
        }
    }
    return 0;
}

} // namespace chs_mod
