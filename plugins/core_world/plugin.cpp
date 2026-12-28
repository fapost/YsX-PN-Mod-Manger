#include "ysx_save_service.h"
#include "ysx_system_service.h"
#include "ysx_system_policy.h"
#include <array>
#include <cmath>
#include <stdexcept>
#include "ysx_registration.h"
#include "registry.h"
#include "ysx_content_service.h"
#include "ysx_word_service.h"
#include "ysx_lang_service.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ysx_mod_plugin.h"
#include "ysx_world_service.h"

#include "ysx_asset_index.h"
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

const YsXModHostAPI* g_api = nullptr;
std::string g_exe_dir;
std::string g_cache_rel_root = "YsX PN Mod\\cache\\core_world\\";
std::string g_session_cache_rel; // e.g. "YsX PN Mod\\cache\\core_world\\s_<pid>\\"

constexpr uint32_t kReservedSpecialId0 = 0u;
constexpr uint32_t kReservedSpecialIdFE = 0xFFFFFFFEu;
constexpr uint32_t kReservedSpecialIdFF = 0xFFFFFFFFu;
constexpr ULONGLONG kFailRetryCooldownMs = 5000ULL;

void LogInfo(const char* code, const std::string& msg) {
    if (g_api && g_api->log_info) g_api->log_info("CORE_WORLD", code, msg.c_str());
}

void LogWarn(const char* code, const std::string& msg) {
    if (g_api && g_api->log_warn) g_api->log_warn("CORE_WORLD", code, msg.c_str());
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::wstring ToLowerWide(std::wstring s) {
    for (wchar_t& c : s) {
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    return s;
}

std::string NormalizeRelPath(std::string s) {
    for (char& c : s) {
        if (c == '/') c = '\\';
    }
    while (!s.empty() && (s[0] == '\\' || s[0] == '.')) {
        if (s[0] == '\\') s.erase(0, 1);
        else if (s.size() >= 2 && s[0] == '.' && s[1] == '\\') s.erase(0, 2);
        else break;
    }
    return ToLowerAscii(s);
}

std::string Trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

bool ParseStrictUInt32(const std::string& raw, uint32_t& out) {
    const std::string s = Trim(raw);
    if (s.empty()) {
        out = 0;
        return true;
    }
    if (s[0] == '-' || s[0] == '+') return false;
    char* endp = nullptr;
    errno = 0;
    unsigned long v = std::strtoul(s.c_str(), &endp, 0);
    if (errno != 0 || !endp || *endp != '\0' || v > 0xFFFFFFFFUL) return false;
    out = static_cast<uint32_t>(v);
    return true;
}

bool FileExistsUtf8(const std::string& path) {
    const DWORD attr = GetFileAttributesW(Utf8ToWide(path).c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool EnsureParentDirs(const std::string& file_path) {
    size_t pos = 0;
    while ((pos = file_path.find('\\', pos)) != std::string::npos) {
        std::string sub = file_path.substr(0, pos);
        if (sub.size() > 2 && sub.back() != ':') {
            CreateDirectoryW(Utf8ToWide(sub).c_str(), nullptr);
        }
        ++pos;
    }
    return true;
}

HANDLE g_session_lock_handle = INVALID_HANDLE_VALUE;

std::wstring NormalizeFullPathLower(const std::wstring& path) {
    if (path.empty()) return {};
    DWORD need = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (need == 0) return {};
    std::wstring buf(need, L'\0');
    DWORD len = GetFullPathNameW(path.c_str(), need, buf.data(), nullptr);
    if (len == 0 || len >= need) return {};
    buf.resize(len);
    while (buf.size() > 3 && (buf.back() == L'\\' || buf.back() == L'/')) {
        buf.pop_back();
    }
    return ToLowerWide(buf);
}

bool IsUnderCacheRoot(const std::wstring& path) {
    const std::wstring raw_root = Utf8ToWide(g_exe_dir + g_cache_rel_root);
    const DWORD root_attr = GetFileAttributesW(raw_root.c_str());
    if (root_attr != INVALID_FILE_ATTRIBUTES && (root_attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return false; // Refuse to operate under a symlink/junction cache root (C4.2)
    }
    const std::wstring root = NormalizeFullPathLower(raw_root);
    const std::wstring cand = NormalizeFullPathLower(path);
    if (root.empty() || cand.size() <= root.size() + 1) return false;
    return cand.rfind(root + L"\\", 0) == 0;
}

void AcquireSessionLock(const std::string& session_dir_utf8) {
    if (g_session_lock_handle != INVALID_HANDLE_VALUE) return;
    std::string dir = session_dir_utf8;
    while (!dir.empty() && (dir.back() == '\\' || dir.back() == '/')) dir.pop_back();
    const std::string lock_path_utf8 = dir + "\\session.lock";
    EnsureParentDirs(lock_path_utf8);
    // Exclusive share mode (0) so concurrent game instances can detect live sessions (C4.1).
    g_session_lock_handle = CreateFileW(Utf8ToWide(lock_path_utf8).c_str(), GENERIC_WRITE, 0, nullptr,
                                        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

void DeleteDirectoryRecursiveSafe(const std::wstring& dir_path) {
    if (!IsUnderCacheRoot(dir_path)) return;
    const DWORD attr = GetFileAttributesW(dir_path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return;

    WIN32_FIND_DATAW fd{};
    const std::wstring pattern = dir_path + L"\\*";
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) continue; // Never traverse symlinks/junctions
        const std::wstring child = dir_path + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            DeleteDirectoryRecursiveSafe(child);
        } else {
            DeleteFileW(child.c_str());
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    RemoveDirectoryW(dir_path.c_str());
}

void CleanupHistoricalCachesOnStartup(const std::wstring& current_session_name) {
    const std::wstring root = Utf8ToWide(g_exe_dir + g_cache_rel_root);
    const DWORD root_attr = GetFileAttributesW(root.c_str());
    if (root_attr == INVALID_FILE_ATTRIBUTES || (root_attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return;

    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((root + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) continue;
        const std::wstring name = fd.cFileName;
        if (name == current_session_name) continue;
        // Only our PID[_tick] directories with an existing, unlocked marker
        // are eligible. Never delete a directory still being initialized.
        if (name.rfind(L"s_", 0) != 0 || name.size() < 3 ||
            name.find_first_not_of(L"0123456789_", 2) != std::wstring::npos) continue;
        const auto sep = name.find(L'_', 2);
        if (sep == 2 || sep == name.size() - 1 ||
            (sep != std::wstring::npos && name.find(L'_', sep + 1) != std::wstring::npos)) continue;
        const std::wstring target_dir = root + name;
        const std::wstring lock_path = target_dir + L"\\session.lock";
        const DWORD attrs = GetFileAttributesW(lock_path.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES ||
            (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) continue;
        HANDLE probe = CreateFileW(lock_path.c_str(), GENERIC_READ, 0, nullptr,
                                   OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (probe == INVALID_HANDLE_VALUE) continue;
        CloseHandle(probe);
        DeleteDirectoryRecursiveSafe(target_dir);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

bool ReadAllBytes(const std::string& path, std::vector<uint8_t>& out) {
    HANDLE h = CreateFileW(Utf8ToWide(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0 || sz.QuadPart > 256LL * 1024 * 1024) {
        CloseHandle(h);
        return false;
    }
    out.resize(static_cast<size_t>(sz.QuadPart));
    DWORD total = 0;
    while (total < out.size()) {
        DWORD rd = 0;
        if (!ReadFile(h, out.data() + total, static_cast<DWORD>(out.size() - total), &rd, nullptr) || rd == 0) {
            CloseHandle(h);
            return false;
        }
        total += rd;
    }
    CloseHandle(h);
    return true;
}

bool WriteAllBytes(const std::string& path, const void* data, size_t size) {
    EnsureParentDirs(path);
    const std::string tmp_path = path + ".tmp." + std::to_string(GetCurrentProcessId())+"."+std::to_string(GetCurrentThreadId());
    const std::wstring w_tmp = Utf8ToWide(tmp_path);
    const std::wstring w_dst = Utf8ToWide(path);
    HANDLE h = CreateFileW(w_tmp.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        LogWarn("WRITE_FAIL", "Failed to create temp cache file: " + tmp_path);
        return false;
    }
    DWORD written = 0;
    const BOOL ok = (size == 0) ? TRUE : WriteFile(h, data, static_cast<DWORD>(size), &written, nullptr);
    auto flushed=path.find("registration.ini")==std::string::npos||FlushFileBuffers(h);
    if(!CloseHandle(h))flushed=false;
    if (!ok || !flushed || (size > 0 && written != size)) {
        DeleteFileW(w_tmp.c_str());
        LogWarn("WRITE_FAIL", "Failed to write temp cache file: " + tmp_path);
        return false;
    }
    if (!MoveFileExW(w_tmp.c_str(), w_dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(w_tmp.c_str());
        LogWarn("WRITE_FAIL", "Failed to atomically commit cache file: " + path);
        return false;
    }
    return true;
}

// ============================================================================
// Lightweight Strict Recursive-Descent JSON Syntax Validator (R2)
// ============================================================================

class JsonValidator {
public:
    explicit JsonValidator(const std::string& s) : s_(s) {}

    bool ValidateDocument() {
        SkipWs();
        if (!ParseValue(0)) return false;
        SkipWs();
        return pos_ == s_.size();
    }

private:
    const std::string& s_;
    size_t pos_ = 0;

    void SkipWs() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) ++pos_;
    }

    bool ParseValue(int depth) {
        if (depth > 64 || pos_ >= s_.size()) return false;
        char c = s_[pos_];
        if (c == '{') return ParseObject(depth + 1);
        if (c == '[') return ParseArray(depth + 1);
        if (c == '"') return ParseString();
        if (c == 't') return ConsumeLiteral("true");
        if (c == 'f') return ConsumeLiteral("false");
        if (c == 'n') return ConsumeLiteral("null");
        if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber();
        return false;
    }

    bool ConsumeLiteral(const char* lit) {
        const size_t n = std::strlen(lit);
        if (pos_ + n > s_.size() || s_.compare(pos_, n, lit) != 0) return false;
        pos_ += n;
        return true;
    }

    bool ParseString() {
        if (pos_ >= s_.size() || s_[pos_] != '"') return false;
        ++pos_;
        while (pos_ < s_.size()) {
            unsigned char c = static_cast<unsigned char>(s_[pos_++]);
            if (c == '"') return true;
            if (c < 0x20) return false;
            if (c == '\\') {
                if (pos_ >= s_.size()) return false;
                char esc = s_[pos_++];
                if (esc == '"' || esc == '\\' || esc == '/' || esc == 'b' || esc == 'f' || esc == 'n' || esc == 'r' || esc == 't') {
                    continue;
                }
                if (esc == 'u') {
                    if (pos_ + 4 > s_.size()) return false;
                    for (int i = 0; i < 4; ++i) {
                        if (!std::isxdigit(static_cast<unsigned char>(s_[pos_++]))) return false;
                    }
                    continue;
                }
                return false;
            }
        }
        return false;
    }

    bool ParseNumber() {
        if (pos_ < s_.size() && s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size()) return false;
        if (s_[pos_] == '0') {
            ++pos_;
        } else if (s_[pos_] >= '1' && s_[pos_] <= '9') {
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        } else {
            return false;
        }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') return false;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') return false;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        return true;
    }

    bool ParseArray(int depth) {
        ++pos_; // '['
        SkipWs();
        if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
        for (;;) {
            if (!ParseValue(depth)) return false;
            SkipWs();
            if (pos_ >= s_.size()) return false;
            if (s_[pos_] == ']') { ++pos_; return true; }
            if (s_[pos_] != ',') return false;
            ++pos_;
            SkipWs();
        }
    }

    bool ParseObject(int depth) {
        ++pos_; // '{'
        SkipWs();
        if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
        for (;;) {
            if (!ParseString()) return false;
            SkipWs();
            if (pos_ >= s_.size() || s_[pos_] != ':') return false;
            ++pos_;
            SkipWs();
            if (!ParseValue(depth)) return false;
            SkipWs();
            if (pos_ >= s_.size()) return false;
            if (s_[pos_] == '}') { ++pos_; return true; }
            if (s_[pos_] != ',') return false;
            ++pos_;
            SkipWs();
        }
    }
};

bool ValidateJsonSyntax(const std::string& json) {
    JsonValidator v(json);
    return v.ValidateDocument();
}

// ============================================================================
// Patch Result, Base Scan Result & Immutable Published Snapshot (C1-C3, I1-I3)
// ============================================================================

enum class PatchResult {
    Applied,
    OptionalSkipped,
    MissingBase,
    InvalidInput,
    Conflict,
    WriteFailed
};

enum class BaseScanResult {
    Ready,
    Missing,
    Invalid
};

struct MergeReport {
    uint32_t requested = 0;
    uint32_t applied = 0;
    uint32_t skipped = 0;
    uint32_t failed = 0;
    bool Ok() const { return failed == 0; }
};

struct WorldCacheKey {
    uint64_t registry_rev = 0;
    uint64_t host_rev = 0;
    int32_t language = -999;
    std::string lang_provider;

    bool operator==(const WorldCacheKey& o) const {
        return registry_rev == o.registry_rev && host_rev == o.host_rev &&
               language == o.language && lang_provider == o.lang_provider;
    }
    bool operator!=(const WorldCacheKey& o) const { return !(*this == o); }
};

struct PublishedWorldCache {
    WorldCacheKey key{};
    uint64_t generation = 0;
    int32_t language = -999;
    std::string lang_provider;
    uint64_t revoked_content_rev = 0;
    std::unordered_set<std::string> enabled;
    std::unordered_map<std::string,std::string> content, mapOwners;
    std::unordered_map<std::string, std::string> vfs_map;
    std::unordered_set<std::string> owners;
};

struct FileFingerprint {
    std::string path;
    uint64_t size = 0;
    uint64_t mtime = 0;

    bool operator==(const FileFingerprint& o) const {
        return _stricmp(path.c_str(), o.path.c_str()) == 0 && size == o.size && mtime == o.mtime;
    }
};

struct BaseTableSnapshot {
    std::vector<FileFingerprint> event_sources;
    std::vector<FileFingerprint> area_sources;
    std::unordered_set<uint32_t> event_ids;
    std::unordered_set<uint32_t> area_ids;
    BaseScanResult event_status = BaseScanResult::Missing;
    BaseScanResult area_status = BaseScanResult::Missing;
};

// ============================================================================
// Registered Patch Data Structures (Separated Declarative vs Dynamic)
// ============================================================================

struct EventPatch {
    std::string mod_id;
    std::string stable_key;
    uint32_t event_id = 0;
    uint32_t group_id = 1100;
    uint32_t next_event_id = 0;
    std::string title;
    std::string map_name;
    std::string main_func;
    std::string end_func;
    std::string fallback_base;
    bool is_declarative = false;
};

struct MapPatch {
    std::string mod_id;
    std::string stable_key;
    uint32_t area_id = 0;
    std::string map_name;
    std::string display_name;
    std::string template_map = "mp_m1230";
    std::string minimap_name;
    std::string fallback_base;
    bool is_declarative = false;
};

struct ScpPatch {
    std::string mod_id;
    std::string target_script;
    std::string scpp_abs_path;
    std::string dialogue_path;
    std::string fallback_base;
    bool is_declarative = false;
};

struct ScenePatch {
    std::string mod_id;
    std::string target_scene;
    std::vector<std::string> disable_actors;
    std::string append_actors_abs_path;
    std::string fallback_base;
    bool is_declarative = false;
};

struct IdOwner {
    std::string mod_id;
    bool is_declarative = false;
};

struct WorldIdRegistry {
    BaseTableSnapshot base;
    std::vector<std::string> known_event_fallbacks;
    std::vector<std::string> known_area_fallbacks;
    std::unordered_map<uint32_t, IdOwner> mod_event_ids;
    std::unordered_map<uint32_t, IdOwner> mod_area_ids;
    std::unordered_map<std::string, IdOwner> mod_map_names;
    std::unordered_map<std::string, IdOwner> mod_minimap_names;
    // Stable auto-ID assignments persisted by (mod_id + "/" + section_name) (I2)
    std::map<std::string, uint32_t> stable_event_assignments;
    std::map<std::string, uint32_t> stable_area_assignments;
    bool stable_dirty = false;

    static bool IsReservedSpecialId(uint32_t id) {
        return id == kReservedSpecialId0 || id == kReservedSpecialIdFE || id == kReservedSpecialIdFF;
    }

    bool IsEventIdInBase(uint32_t id) const {
        return IsReservedSpecialId(id) || base.event_ids.count(id) > 0;
    }

    bool IsAreaIdInBase(uint32_t id) const {
        return IsReservedSpecialId(id) || base.area_ids.count(id) > 0;
    }

    bool IsEventIdOccupied(uint32_t id, const std::unordered_set<uint32_t>* extra = nullptr) const {
        return IsEventIdInBase(id) || mod_event_ids.count(id) > 0 || (extra && extra->count(id) > 0);
    }

    bool IsAreaIdOccupied(uint32_t id, const std::unordered_set<uint32_t>* extra = nullptr) const {
        return IsAreaIdInBase(id) || mod_area_ids.count(id) > 0 || (extra && extra->count(id) > 0);
    }

    // Pure auto-allocate helper that NEVER mutates persistent state until caller commits.
    uint32_t PickEventId(const std::string& stable_key,
                         const std::unordered_set<uint32_t>* extra_reserved,
                         bool* out_stable_conflict = nullptr) const {
        if (out_stable_conflict) *out_stable_conflict = false;
        if (!stable_key.empty()) {
            auto it = stable_event_assignments.find(stable_key);
            if (it != stable_event_assignments.end()) {
                if (IsEventIdOccupied(it->second, extra_reserved)) {
                    if (out_stable_conflict) *out_stable_conflict = true;
                    return 0;
                }
                return it->second;
            }
        }
        uint32_t cand = 10000u;
        const auto& saved=stable_event_assignments;
        while (IsEventIdOccupied(cand, extra_reserved) || std::any_of(saved.begin(),saved.end(),
            [cand](const auto& pair){return pair.second==cand;})) ++cand;
        return cand;
    }

    uint32_t PickAreaId(const std::string& stable_key,
                        const std::unordered_set<uint32_t>* extra_reserved,
                        bool* out_stable_conflict = nullptr) const {
        if (out_stable_conflict) *out_stable_conflict = false;
        if (!stable_key.empty()) {
            auto it = stable_area_assignments.find(stable_key);
            if (it != stable_area_assignments.end()) {
                if (IsAreaIdOccupied(it->second, extra_reserved)) {
                    if (out_stable_conflict) *out_stable_conflict = true;
                    return 0;
                }
                return it->second;
            }
        }
        uint32_t cand = 250u;
        const auto& saved=stable_area_assignments;
        while (IsAreaIdOccupied(cand, extra_reserved) || std::any_of(saved.begin(),saved.end(),
            [cand](const auto& pair){return pair.second==cand;})) ++cand;
        return cand;
    }

    void ReleaseByMod(const std::string& mod_id, bool only_declarative) {
        const std::string key = ToLowerAscii(mod_id);
        auto release_map = [&](auto& mp) {
            for (auto it = mp.begin(); it != mp.end();) {
                if (it->second.mod_id == key && (!only_declarative || it->second.is_declarative)) {
                    it = mp.erase(it);
                } else {
                    ++it;
                }
            }
        };
        release_map(mod_event_ids);
        release_map(mod_area_ids);
        release_map(mod_map_names);
        release_map(mod_minimap_names);
    }

    void ReleaseAllDeclarative() {
        auto release_decl = [](auto& mp) {
            for (auto it = mp.begin(); it != mp.end();) {
                if (it->second.is_declarative) it = mp.erase(it);
                else ++it;
            }
        };
        release_decl(mod_event_ids);
        release_decl(mod_area_ids);
        release_decl(mod_map_names);
        release_decl(mod_minimap_names);
    }

    void LoadStableAssignments(const std::string& path) {
        std::vector<uint8_t> raw;
        if (!ReadAllBytes(path, raw)) return;
        std::string txt(raw.begin(), raw.end());
        std::string cur_sec;
        size_t pos = 0;
        while (pos < txt.size()) {
            size_t nl = txt.find('\n', pos);
            std::string line = Trim(txt.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos));
            if (!line.empty() && line[0] != '#' && line[0] != ';') {
                if (line.front() == '[' && line.back() == ']') {
                    cur_sec = ToLowerAscii(Trim(line.substr(1, line.size() - 2)));
                } else {
                    size_t eq = line.find('=');
                    if (eq != std::string::npos) {
                        std::string k = ToLowerAscii(Trim(line.substr(0, eq)));
                        uint32_t v = 0;
                        if (!k.empty() && ParseStrictUInt32(line.substr(eq + 1), v) && !IsReservedSpecialId(v)) {
                            if (cur_sec == "event") stable_event_assignments[k] = v;
                            else if (cur_sec == "area") stable_area_assignments[k] = v;
                        }
                    }
                }
            }
            if (nl == std::string::npos) break;
            pos = nl + 1;
        }
    }

};

struct DeclarativeWorldRegistry {
    std::vector<EventPatch> events;
    std::vector<MapPatch> maps;
    std::vector<ScpPatch> scps;
    std::vector<ScenePatch> scenes;
    std::string content_sig;

    void Clear() {
        events.clear();
        maps.clear();
        scps.clear();
        scenes.clear();
        content_sig.clear();
    }
};

struct DynamicWorldRegistry {
    std::vector<EventPatch> events;
    std::vector<MapPatch> maps;
    std::vector<ScpPatch> scps;
    std::vector<ScenePatch> scenes;
};

// Strict lock order: g_build_mtx -> g_reg_mtx -> g_vfs_lock (NEVER invert)
std::mutex g_build_mtx;
std::mutex g_reg_mtx;
SRWLOCK g_vfs_lock = SRWLOCK_INIT;

WorldIdRegistry g_id_reg;
DeclarativeWorldRegistry g_decl_reg;
DynamicWorldRegistry g_dyn_reg;
std::atomic<uint64_t> g_registry_rev{1};
std::atomic<uint64_t> g_revoked_content_rev{0}; // Bumped on Svc_UnregisterByMod to block stale fallback resurrection (C3.2)
uint64_t g_decl_host_rev = 0; // Protected by g_reg_mtx

std::atomic<uint64_t> g_cache_gen{0};
std::shared_ptr<const PublishedWorldCache> g_published_cache; // Protected by g_vfs_lock
WorldCacheKey g_last_failed_key{}; // Protected by g_build_mtx
ULONGLONG g_last_fail_tick_ms = 0; // Protected by g_build_mtx

std::string GetStableRegistryPath() {
    return g_exe_dir + "YsX PN Mod\\config\\world_id_registry.ini";
}

bool IsValidVarToken(const char* s) {
    if (!s || !s[0]) return false;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) {
        if (*p < 0x20 || *p == '[' || *p == ']' || *p == '=' || *p == '\r' || *p == '\n') {
            return false;
        }
    }
    return true;
}

// ============================================================================
// Host-Authoritative Atomic Snapshot Query & Exact Multi-Language Binding (H1, R1)
// ============================================================================

struct ModScanInfo {
    std::string id;
    std::string dir;
    int priority = 0;
    bool is_service = false;
    bool index_override = true;
    std::string provides_lang;
};

uint64_t QueryEffectiveModsRevision() {
    if (g_api && g_api->api_version >= 11u &&
        g_api->struct_size >= offsetof(YsXModHostAPI, get_effective_mods_revision) + sizeof(g_api->get_effective_mods_revision) &&
        g_api->get_effective_mods_revision) {
        return g_api->get_effective_mods_revision();
    }
    return 0;
}

uint64_t FetchEffectiveModsSnapshot(std::vector<ModScanInfo>& out_mods, bool* out_stable = nullptr) {
    out_mods.clear();
    if (out_stable) *out_stable = false;
    if (!g_api) return 0;
    auto cb = [](const YsXEffectiveModInfo* info, void* ud) {
        if (!info || !info->mod_id || !info->mod_dir) return;
        auto* out = static_cast<std::vector<ModScanInfo>*>(ud);
        ModScanInfo m{};
        m.id             = info->mod_id;
        m.dir            = info->mod_dir;
        m.priority       = info->priority;
        m.is_service     = (info->is_service != 0);
        m.index_override = (info->index_override != 0);
        m.provides_lang  = info->provides_lang ? ToLowerAscii(info->provides_lang) : "";
        out->push_back(std::move(m));
    };

    if (g_api->api_version >= 11u &&
        g_api->struct_size >= offsetof(YsXModHostAPI, enumerate_effective_mods_snapshot) + sizeof(g_api->enumerate_effective_mods_snapshot) &&
        g_api->enumerate_effective_mods_snapshot) {
        if (out_stable) *out_stable = true;
        return g_api->enumerate_effective_mods_snapshot(cb, &out_mods);
    }

    // Fallback for hosts without atomic snapshot API: double-check revision consistency (H1.1).
    if (g_api->api_version >= 10u &&
        g_api->struct_size >= offsetof(YsXModHostAPI, enumerate_effective_mods) + sizeof(g_api->enumerate_effective_mods) &&
        g_api->enumerate_effective_mods) {
        for (int tries = 0; tries < 4; ++tries) {
            out_mods.clear();
            const uint64_t r1 = QueryEffectiveModsRevision();
            g_api->enumerate_effective_mods(cb, &out_mods);
            const uint64_t r2 = QueryEffectiveModsRevision();
            if (r1 == r2) {
                if (out_stable) *out_stable = true;
                return r2;
            }
        }
        out_mods.clear();
        if (out_stable) *out_stable = false;
        return 0;
    }
    return 0;
}

int32_t QueryActiveGameLang() {
    if (g_api && g_api->api_version >= 7u && g_api->get_active_game_language) {
        return g_api->get_active_game_language();
    }
    return -1;
}

std::string QueryActiveLangProviderId() {
    if (g_api && g_api->api_version >= 11u &&
        g_api->struct_size >= offsetof(YsXModHostAPI, get_active_language_provider) + sizeof(g_api->get_active_language_provider) &&
        g_api->get_active_language_provider) {
        char buf[128]{};
        if (g_api->get_active_language_provider(buf, sizeof(buf)) != 0 && buf[0]) {
            return ToLowerAscii(buf);
        }
    }
    return {};
}

std::string CanonicalizeLangVfsPath(const std::string& norm) {
    static const char* const kTablePrefixes[] = {"table_eng\\", "table_jp\\", "table_fre\\", "table_ger\\", "table_spa\\"};
    for (const char* pfx : kTablePrefixes) {
        const size_t n = std::strlen(pfx);
        if (norm.rfind(pfx, 0) == 0) return "table\\" + norm.substr(n);
    }
    static const char* const kScriptPrefixes[] = {"script_eng\\", "script_jp\\", "script_fre\\", "script_ger\\", "script_spa\\"};
    for (const char* pfx : kScriptPrefixes) {
        const size_t n = std::strlen(pfx);
        if (norm.rfind(pfx, 0) == 0) return "script\\" + norm.substr(n);
    }
    return norm;
}

bool DoesModMatchActiveLanguage(const ModScanInfo& m, int32_t active_lang, const std::string& active_provider_id) {
    if (m.provides_lang.empty()) return true;
    // Vanilla language slots (0..6): never pull a custom localization MOD's override table.
    if (active_lang >= 0 && active_lang <= 6) return false;
    // Custom language slot (>= 7): bind strictly to the active language's owning MOD when known (R1).
    if (!active_provider_id.empty()) {
        return ToLowerAscii(m.id) == active_provider_id;
    }
    return false; // Unknown provider: never borrow another language pack.
}

std::string ResolveBaseFile(const std::vector<ModScanInfo>& enabled_mods,
                            const std::string& rel_path,
                            const std::string& fallback_abs,
                            int32_t active_lang,
                            const std::string& active_provider_id) {
    const std::string norm = NormalizeRelPath(rel_path);
    const std::string canon = CanonicalizeLangVfsPath(norm);
    std::vector<std::string> candidates = {norm};
    if (canon != norm) candidates.push_back(canon);

    // Dynamic language providers are deliberately excluded from the generic override index.
    // Resolve their exact locale/fallback file before applying any world edits.
    if(!active_provider_id.empty() && g_api && g_api->api_version>=11 && g_api->get_service){
        auto lang=static_cast<const YsXLangServiceV1*>(g_api->get_service("ysx.lang",1,nullptr));
        if(lang && lang->size>=sizeof(*lang)){
            for(const auto& m:enabled_mods) if(ToLowerAscii(m.id)==active_provider_id){
                char rel[4096]{};
                if(lang->lookup(m.id.c_str(),norm.c_str(),rel,sizeof(rel)) && FileExistsUtf8(g_exe_dir+rel))
                    return g_exe_dir+rel;
            }
        }
    }

    for (const auto& cand : candidates) {
        for (const auto& m : enabled_mods) {
            if (m.is_service || !m.index_override ||
                _stricmp(m.id.c_str(), "core_world") == 0 ||
                _stricmp(m.id.c_str(), "mod_manager") == 0) {
                continue;
            }
            if (!DoesModMatchActiveLanguage(m, active_lang, active_provider_id)) continue;
            const std::string p = m.dir + "override\\" + cand;
            if (FileExistsUtf8(p)) return p;
        }
    }

    if (!fallback_abs.empty() && FileExistsUtf8(fallback_abs)) return fallback_abs;

    const std::string root_p = g_exe_dir + norm;
    if (FileExistsUtf8(root_p)) return root_p;

    return {};
}

// ============================================================================
// Binary Helper: Falcom #TBL (Zero-Pointer-Shift Relocation)
// ============================================================================

struct TblSubHeader {
    std::string name;
    size_t header_pos = 0;
    uint32_t name_hash = 0;
    uint32_t data_off = 0;
    uint32_t entry_size = 0;
    uint32_t entry_cnt = 0;
};

template <typename T>
void PackLE(std::vector<uint8_t>& buf, size_t off, T val) {
    if (off + sizeof(T) <= buf.size()) std::memcpy(buf.data() + off, &val, sizeof(T));
}

template <typename T>
T UnpackLE(const std::vector<uint8_t>& buf, size_t off) {
    T val{};
    if (off + sizeof(T) <= buf.size()) std::memcpy(&val, buf.data() + off, sizeof(T));
    return val;
}

class TblEditor {
public:
    bool Load(const std::string& path) {
        if (!ReadAllBytes(path, buf_) || buf_.size() < 8) return false;
        if (std::memcmp(buf_.data(), "#TBL", 4) != 0) return false;
        uint32_t hdr_cnt = 0;
        std::memcpy(&hdr_cnt, buf_.data() + 4, 4);
        if (8 + static_cast<size_t>(hdr_cnt) * 80 > buf_.size()) return false;

        orig_ = buf_;
        for (uint32_t i = 0; i < hdr_cnt; ++i) {
            TblSubHeader h{};
            h.header_pos = 8 + static_cast<size_t>(i) * 80;
            const char* name_p = reinterpret_cast<const char*>(buf_.data() + h.header_pos);
            h.name.assign(name_p, strnlen(name_p, 64));
            std::memcpy(&h.name_hash,  buf_.data() + h.header_pos + 64, 4);
            std::memcpy(&h.data_off,   buf_.data() + h.header_pos + 68, 4);
            std::memcpy(&h.entry_size, buf_.data() + h.header_pos + 72, 4);
            std::memcpy(&h.entry_cnt,  buf_.data() + h.header_pos + 76, 4);
            if (static_cast<size_t>(h.data_off) + static_cast<size_t>(h.entry_cnt) * h.entry_size > buf_.size()) {
                return false;
            }
            headers_[h.name] = h;
        }
        return true;
    }

    const TblSubHeader* FindHeader(const std::string& name) const {
        auto it = headers_.find(name);
        return it != headers_.end() ? &it->second : nullptr;
    }

    std::string ReadCString(uint64_t off) const {
        if (off >= orig_.size()) return {};
        const char* p = reinterpret_cast<const char*>(orig_.data() + off);
        return std::string(p, strnlen(p, orig_.size() - static_cast<size_t>(off)));
    }

    bool GetEntry(const std::string& table_name, uint32_t idx, std::vector<uint8_t>& out) const {
        const auto* h = FindHeader(table_name);
        if (!h || idx >= h->entry_cnt) return false;
        const size_t start = static_cast<size_t>(h->data_off) + static_cast<size_t>(idx) * h->entry_size;
        if (start + h->entry_size > orig_.size()) return false;
        out.assign(orig_.begin() + start, orig_.begin() + start + h->entry_size);
        return true;
    }

    void Align(size_t alignment = 8) {
        while (buf_.size() % alignment != 0) buf_.push_back(0);
    }

    uint64_t AppendString(const std::string& s) {
        const uint64_t off = buf_.size();
        buf_.insert(buf_.end(), s.begin(), s.end());
        buf_.push_back(0);
        return off;
    }

    bool AppendEntries(const std::string& table_name, const std::vector<std::vector<uint8_t>>& entries) {
        auto it = headers_.find(table_name);
        if (it == headers_.end() || entries.empty()) return false;
        TblSubHeader& h = it->second;
        Align(8);
        const uint32_t new_off = static_cast<uint32_t>(buf_.size());
        const size_t orig_bytes = static_cast<size_t>(h.entry_cnt) * h.entry_size;
        if (static_cast<size_t>(h.data_off) + orig_bytes > orig_.size()) return false;
        buf_.insert(buf_.end(), orig_.begin() + h.data_off, orig_.begin() + h.data_off + orig_bytes);
        for (const auto& e : entries) {
            if (e.size() != h.entry_size) return false;
            buf_.insert(buf_.end(), e.begin(), e.end());
        }
        const uint32_t new_cnt = h.entry_cnt + static_cast<uint32_t>(entries.size());
        std::memcpy(buf_.data() + h.header_pos + 68, &new_off, 4);
        std::memcpy(buf_.data() + h.header_pos + 76, &new_cnt, 4);
        h.data_off = new_off;
        h.entry_cnt = new_cnt;
        return true;
    }

    bool Save(const std::string& path) const {
        return WriteAllBytes(path, buf_.data(), buf_.size());
    }

private:
    std::vector<uint8_t> orig_;
    std::vector<uint8_t> buf_;
    std::unordered_map<std::string, TblSubHeader> headers_;
};

// ============================================================================
// Dynamic Base Table ID Scanner (Union of All Active Variants, I1 + I3)
// ============================================================================

std::vector<std::string> CollectUniquePaths(const std::vector<std::string>& raw) {
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    for (const auto& p : raw) {
        if (p.empty()) continue;
        const std::string k = ToLowerAscii(p);
        if (seen.insert(k).second) out.push_back(p);
    }
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        return _stricmp(a.c_str(), b.c_str()) < 0;
    });
    return out;
}

std::vector<FileFingerprint> BuildFileFingerprints(const std::vector<std::string>& paths) {
    std::vector<FileFingerprint> out;
    out.reserve(paths.size());
    for (const auto& p : paths) {
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (!GetFileAttributesExW(Utf8ToWide(p).c_str(), GetFileExInfoStandard, &fad)) continue;
        FileFingerprint fp{};
        fp.path  = p;
        fp.size  = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | static_cast<uint64_t>(fad.nFileSizeLow);
        fp.mtime = (static_cast<uint64_t>(fad.ftLastWriteTime.dwHighDateTime) << 32) |
                   static_cast<uint64_t>(fad.ftLastWriteTime.dwLowDateTime);
        out.push_back(std::move(fp));
    }
    return out;
}

BaseScanResult RefreshBaseEventIdsLocked(const std::vector<ModScanInfo>& enabled_mods,
                                         const std::vector<std::string>& extra_fallbacks,
                                         int32_t active_lang,
                                         const std::string& active_provider_id) {
    std::vector<std::string> raw_paths;
    std::string first_fb;
    auto add_fb = [&](const std::string& fb) {
        if (!fb.empty() && FileExistsUtf8(fb)) {
            if (first_fb.empty()) first_fb = fb;
            raw_paths.push_back(fb);
        }
    };
    for (const auto& fb : extra_fallbacks) add_fb(fb);
    for (const auto& fb : g_id_reg.known_event_fallbacks) add_fb(fb);
    for (const char* rel : {"table\\t_event.tbl", "table_eng\\t_event.tbl"}) {
        std::string p = ResolveBaseFile(enabled_mods, rel, first_fb, active_lang, active_provider_id);
        if (!p.empty()) raw_paths.push_back(p);
    }
    const std::vector<FileFingerprint> sources = BuildFileFingerprints(CollectUniquePaths(raw_paths));
    if (sources.empty()) {
        g_id_reg.base.event_sources.clear();
        g_id_reg.base.event_ids.clear();
        g_id_reg.base.event_status = BaseScanResult::Missing;
        return BaseScanResult::Missing;
    }
    if (g_id_reg.base.event_status == BaseScanResult::Ready && g_id_reg.base.event_sources == sources) {
        return BaseScanResult::Ready;
    }

    std::unordered_set<uint32_t> union_ids;
    for (const auto& src : sources) {
        TblEditor tbl;
        if (!tbl.Load(src.path)) {
            LogWarn("BASE_IDS_FAIL", "Invalid EventTable base file: " + src.path);
            g_id_reg.base.event_status = BaseScanResult::Invalid;
            return BaseScanResult::Invalid;
        }
        const auto* hdr = tbl.FindHeader("EventTable");
        if (!hdr || hdr->entry_size < 0x60) {
            LogWarn("BASE_IDS_FAIL", "Missing/corrupt EventTable header in " + src.path);
            g_id_reg.base.event_status = BaseScanResult::Invalid;
            return BaseScanResult::Invalid;
        }
        std::vector<uint8_t> row;
        for (uint32_t i = 0; i < hdr->entry_cnt; ++i) {
            if (!tbl.GetEntry("EventTable", i, row)) {
                g_id_reg.base.event_status = BaseScanResult::Invalid;
                return BaseScanResult::Invalid;
            }
            const uint32_t id = UnpackLE<uint32_t>(row, 0x00);
            if (id != 0) union_ids.insert(id);
        }
    }

    g_id_reg.base.event_sources = sources;
    g_id_reg.base.event_ids = std::move(union_ids);
    g_id_reg.base.event_status = BaseScanResult::Ready;
    LogInfo("BASE_IDS", "Scanned EventTable union from " + std::to_string(sources.size()) +
            " source(s): " + std::to_string(g_id_reg.base.event_ids.size()) + " unique base event ID(s).");
    return BaseScanResult::Ready;
}

BaseScanResult RefreshBaseAreaIdsLocked(const std::vector<ModScanInfo>& enabled_mods,
                                        const std::vector<std::string>& extra_fallbacks,
                                        int32_t active_lang,
                                        const std::string& active_provider_id) {
    std::vector<std::string> raw_paths;
    std::string first_fb;
    auto add_fb = [&](const std::string& fb) {
        if (!fb.empty() && FileExistsUtf8(fb)) {
            if (first_fb.empty()) first_fb = fb;
            raw_paths.push_back(fb);
        }
    };
    for (const auto& fb : extra_fallbacks) add_fb(fb);
    for (const auto& fb : g_id_reg.known_area_fallbacks) add_fb(fb);
    for (const char* rel : {"table\\t_map_info.tbl", "table_eng\\t_map_info.tbl"}) {
        std::string p = ResolveBaseFile(enabled_mods, rel, first_fb, active_lang, active_provider_id);
        if (!p.empty()) raw_paths.push_back(p);
    }
    const std::vector<FileFingerprint> sources = BuildFileFingerprints(CollectUniquePaths(raw_paths));
    if (sources.empty()) {
        g_id_reg.base.area_sources.clear();
        g_id_reg.base.area_ids.clear();
        g_id_reg.base.area_status = BaseScanResult::Missing;
        return BaseScanResult::Missing;
    }
    if (g_id_reg.base.area_status == BaseScanResult::Ready && g_id_reg.base.area_sources == sources) {
        return BaseScanResult::Ready;
    }

    std::unordered_set<uint32_t> union_ids;
    for (const auto& src : sources) {
        TblEditor tbl;
        if (!tbl.Load(src.path)) {
            LogWarn("BASE_IDS_FAIL", "Invalid MapAreaTable base file: " + src.path);
            g_id_reg.base.area_status = BaseScanResult::Invalid;
            return BaseScanResult::Invalid;
        }
        const auto* hdr = tbl.FindHeader("MapAreaTable");
        if (!hdr || hdr->entry_size < 0x20) {
            LogWarn("BASE_IDS_FAIL", "Missing/corrupt MapAreaTable header in " + src.path);
            g_id_reg.base.area_status = BaseScanResult::Invalid;
            return BaseScanResult::Invalid;
        }
        std::vector<uint8_t> row;
        for (uint32_t i = 0; i < hdr->entry_cnt; ++i) {
            if (!tbl.GetEntry("MapAreaTable", i, row)) {
                g_id_reg.base.area_status = BaseScanResult::Invalid;
                return BaseScanResult::Invalid;
            }
            // Preserve vanilla duplicate IDs (e.g. 167, 169, 172) and 0xFFFFFFFE as base-occupied.
            union_ids.insert(UnpackLE<uint32_t>(row, 0x00));
        }
    }

    g_id_reg.base.area_sources = sources;
    g_id_reg.base.area_ids = std::move(union_ids);
    g_id_reg.base.area_status = BaseScanResult::Ready;
    LogInfo("BASE_IDS", "Scanned MapAreaTable union from " + std::to_string(sources.size()) +
            " source(s): " + std::to_string(g_id_reg.base.area_ids.size()) + " unique base area ID(s) (vanilla duplicates preserved).");
    return BaseScanResult::Ready;
}

// ============================================================================
// Declarative world_patch.ini Loader (Full Atomic Group Transaction, I2 + I4)
// ============================================================================

std::vector<std::string> SplitCsv(const std::string& csv) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < csv.size()) {
        size_t comma = csv.find(',', pos);
        std::string tok = Trim(csv.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos));
        if (!tok.empty()) out.push_back(tok);
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return out;
}

std::string ResolveModRelPath(const std::string& mod_dir, const std::string& val) {
    if (val.empty()) return {};
    if (val.size() >= 2 && val[1] == ':') return val;
    std::string p = val;
    for (char& c : p) if (c == '/') c = '\\';
    while (!p.empty() && p[0] == '\\') p.erase(0, 1);
    return mod_dir + p;
}

std::map<std::string, std::pair<std::string, std::string>> g_world_quarantined; // mod_id -> (stage, reason)

std::string CanonicalCoreAlias(const std::string& id) {
    const std::string k = ToLowerAscii(Trim(id));
    if (k == "core_ui") return "ui_core";
    if (k == "core_lang") return "lang_core";
    if (k == "core_content") return "content_core";
    if (k == "core_character") return "character_core";
    if (k == "core_world") return "world_core";
    if (k == "core_system") return "system_core";
    return k;
}

std::vector<std::string> ReadModRequires(const std::string& mod_dir) {
    std::vector<std::string> out;
    std::vector<uint8_t> raw;
    if (!ReadAllBytes(mod_dir + "mod.ini", raw)) return out;
    std::string txt(raw.begin(), raw.end());
    if (txt.size() >= 3 && static_cast<uint8_t>(txt[0]) == 0xEF &&
        static_cast<uint8_t>(txt[1]) == 0xBB && static_cast<uint8_t>(txt[2]) == 0xBF) {
        txt.erase(0, 3);
    }
    size_t pos = 0;
    while (pos < txt.size()) {
        size_t nl = txt.find('\n', pos);
        std::string line = Trim(txt.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos));
        if (!line.empty() && line[0] != '#' && line[0] != ';') {
            size_t eq = line.find('=');
            if (eq != std::string::npos && ToLowerAscii(Trim(line.substr(0, eq))) == "requires") {
                for (const auto& dep : SplitCsv(line.substr(eq + 1))) {
                    std::string k = CanonicalCoreAlias(dep);
                    if (!k.empty()) out.push_back(std::move(k));
                }
            }
        }
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return out;
}

const YsXContentStageV1* staging=nullptr;
bool IsStageQuarantined(const std::string& mod_key) {
    if (!staging) return false;
    if (staging->size >= offsetof(YsXContentStageV1, is_quarantined) + sizeof(staging->is_quarantined) &&
        staging->is_quarantined) {
        return staging->is_quarantined(mod_key.c_str()) != 0;
    }
    return false;
}

bool ReloadDeclarativeWorldPatchesLocked(const std::vector<ModScanInfo>& enabled_mods,
                                         int32_t active_lang,
                                         const std::string& active_provider_id,
                                         bool* out_changed) {
    const std::string old_sig = g_decl_reg.content_sig;

    // Collect dependency graph and seed quarantine with any content_core-quarantined mods + their dependents.
    std::unordered_map<std::string, std::vector<std::string>> mod_reqs;
    std::map<std::string, std::pair<std::string, std::string>> quarantined;
    for (const auto& m : enabled_mods) {
        const std::string key = ToLowerAscii(m.id);
        mod_reqs[key] = ReadModRequires(m.dir);
        if (IsStageQuarantined(key)) {
            quarantined.emplace(key, std::make_pair("content", "quarantined by content_core"));
        }
    }
    auto cascade_quarantine = [&](const std::string& culprit, const std::string& stage, const std::string& reason) {
        auto add = [&](const std::string& id, const std::string& st, const std::string& why) {
            if (quarantined.emplace(id, std::make_pair(st, why)).second) {
                LogWarn("MOD_QUARANTINED", "Excluded mod '" + id + "' (" + st + "): " + why);
                if (g_api && g_api->report_status) {
                    g_api->report_status(id.c_str(), YSX_MOD_STATUS_DEGRADED, why.c_str());
                }
            }
        };
        add(culprit, stage, reason);
        bool changed = true;
        while (changed) {
            changed = false;
            for (const auto& kv : mod_reqs) {
                if (quarantined.count(kv.first)) continue;
                for (const auto& dep : kv.second) {
                    if (quarantined.count(dep)) {
                        add(kv.first, "dependency", "requires quarantined mod '" + dep + "'");
                        changed = true;
                        break;
                    }
                }
            }
        }
    };
    if (!quarantined.empty()) {
        std::vector<std::string> seeds;
        for (const auto& kv : quarantined) seeds.push_back(kv.first);
        for (const auto& s : seeds) cascade_quarantine(s, "content", "quarantined by content_core");
    }

    // Collect all fallback bases across declarative MODs first so base table union is complete before allocation.
    std::vector<std::string> all_ev_fbs;
    std::vector<std::string> all_map_fbs;

    struct ParsedModIni {
        ModScanInfo mod;
        std::map<std::string, std::map<std::string, std::string>> sections;
        bool duplicate_section = false;
        std::string raw_text;
    };
    std::vector<ParsedModIni> parsed_mods;

    for (const auto& m : enabled_mods) {
        if (quarantined.count(ToLowerAscii(m.id))) continue;
        const std::string ini_path = m.dir + "world_patch.ini";
        if (!FileExistsUtf8(ini_path)) continue;
        std::vector<uint8_t> raw;
        if (!ReadAllBytes(ini_path, raw)) {
            LogWarn("DECL_READ_FAIL", "Keeping the previous registry; cannot read " + ini_path);
            return false;
        }
        std::string txt(raw.begin(), raw.end());
        if (txt.size() >= 3 && static_cast<uint8_t>(txt[0]) == 0xEF &&
            static_cast<uint8_t>(txt[1]) == 0xBB && static_cast<uint8_t>(txt[2]) == 0xBF) {
            txt.erase(0, 3);
        }

        ParsedModIni pm{};
        pm.mod = m;
        pm.raw_text = txt;
        std::string cur_sec;
        std::unordered_set<std::string> seen_secs;
        size_t pos = 0;
        while (pos < txt.size()) {
            size_t nl = txt.find('\n', pos);
            std::string line = Trim(txt.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos));
            if (!line.empty() && line[0] != '#' && line[0] != ';') {
                if (line.front() == '[' && line.back() == ']') {
                    cur_sec = Trim(line.substr(1, line.size() - 2));
                    if (!seen_secs.insert(ToLowerAscii(cur_sec)).second) {
                        pm.duplicate_section = true;
                    }
                } else if (!cur_sec.empty()) {
                    size_t eq = line.find('=');
                    if (eq != std::string::npos) {
                        std::string k = ToLowerAscii(Trim(line.substr(0, eq)));
                        std::string v = Trim(line.substr(eq + 1));
                        pm.sections[cur_sec][k] = v;
                    }
                }
            }
            if (nl == std::string::npos) break;
            pos = nl + 1;
        }

        for (const auto& kv : pm.sections) {
            const std::string sec_lower = ToLowerAscii(kv.first);
            auto it_fb = kv.second.find("fallback_base");
            if (it_fb != kv.second.end()) {
                const std::string fb = ResolveModRelPath(m.dir, it_fb->second);
                if (sec_lower.rfind("event.", 0) == 0) all_ev_fbs.push_back(fb);
                else if (sec_lower.rfind("map.", 0) == 0) all_map_fbs.push_back(fb);
            }
        }
        parsed_mods.push_back(std::move(pm));
    }

    auto old_ids=g_id_reg;
    auto old_decl=g_decl_reg;

    // Iterative quarantine & clean recalculation over declarative world_patch.ini groups.
    const size_t max_rounds = parsed_mods.size() + 2;
    size_t loaded_mods = 0;
    std::string new_sig;
    for (size_t round = 0; round < max_rounds; ++round) {
        g_id_reg = old_ids;
        g_id_reg.ReleaseAllDeclarative();
        g_decl_reg.Clear();

        std::vector<ModScanInfo> iter_mods;
        iter_mods.reserve(enabled_mods.size());
        for (const auto& em : enabled_mods) {
            if (!quarantined.count(ToLowerAscii(em.id))) iter_mods.push_back(em);
        }
        std::vector<std::string> iter_ev_fbs, iter_map_fbs;
        for (const auto& pm : parsed_mods) {
            if (quarantined.count(ToLowerAscii(pm.mod.id))) continue;
            for (const auto& kv : pm.sections) {
                const std::string sec_lower = ToLowerAscii(kv.first);
                auto it_fb = kv.second.find("fallback_base");
                if (it_fb != kv.second.end()) {
                    const std::string fb = ResolveModRelPath(pm.mod.dir, it_fb->second);
                    if (sec_lower.rfind("event.", 0) == 0) iter_ev_fbs.push_back(fb);
                    else if (sec_lower.rfind("map.", 0) == 0) iter_map_fbs.push_back(fb);
                }
            }
        }
        g_id_reg.known_event_fallbacks = CollectUniquePaths(iter_ev_fbs);
        g_id_reg.known_area_fallbacks = CollectUniquePaths(iter_map_fbs);
        if (!parsed_mods.empty()) {
            RefreshBaseEventIdsLocked(iter_mods, iter_ev_fbs, active_lang, active_provider_id);
            RefreshBaseAreaIdsLocked(iter_mods, iter_map_fbs, active_lang, active_provider_id);
        }

        loaded_mods = 0;
        new_sig.clear();
        bool quarantined_any_this_round = false;

        for (const auto& pm : parsed_mods) {
            const auto& m = pm.mod;
            const std::string mkey = ToLowerAscii(m.id);
            if (quarantined.count(mkey)) continue;
            if (pm.duplicate_section) {
                cascade_quarantine(mkey, "world_patch", "world_patch.ini contains duplicate section headers");
                quarantined_any_this_round = true;
                break;
            }

            std::vector<EventPatch> pending_events;
            std::vector<MapPatch> pending_maps;
            std::vector<ScpPatch> pending_scps;
            std::vector<ScenePatch> pending_scenes;
            std::unordered_set<uint32_t> temp_event_ids;
            std::unordered_set<uint32_t> temp_area_ids;
            std::unordered_set<std::string> temp_map_names;
            std::unordered_set<std::string> temp_minimap_names;
            bool group_failed = false;
            std::string fail_reason;

            // Pass 1: Parse all sections, enforce required fields & numeric validity.
            for (const auto& kv : pm.sections) {
                const std::string sec_lower = ToLowerAscii(kv.first);
                const auto& props = kv.second;
                auto get_p = [&](const char* key) -> std::string {
                    auto it = props.find(key);
                    return it != props.end() ? it->second : "";
                };

                if (sec_lower.rfind("event.", 0) == 0) {
                    EventPatch ep{};
                    ep.mod_id = m.id;
                    ep.stable_key = mkey + "/" + sec_lower;
                    ep.is_declarative = true;
                    if (!get_p("event_id").empty()) {
                        fail_reason = "[" + kv.first + "] manual event_id forbidden";
                        LogWarn("CONFIG_ERROR", "Mod '" + m.id + "' " + fail_reason);
                        group_failed = true;
                        break;
                    }
                    if (!ParseStrictUInt32(get_p("group_id"), ep.group_id) ||
                        !ParseStrictUInt32(get_p("next_event_id"), ep.next_event_id)) {
                        fail_reason = "[" + kv.first + "] invalid numeric field";
                        LogWarn("CONFIG_ERROR", "Mod '" + m.id + "' " + fail_reason);
                        group_failed = true;
                        break;
                    }
                    if (ep.group_id == 0) ep.group_id = 1100;
                    ep.title = get_p("title");
                    ep.map_name = get_p("map_name");
                    ep.main_func = get_p("main_func");
                    ep.end_func = get_p("end_func");
                    ep.fallback_base = ResolveModRelPath(m.dir, get_p("fallback_base"));
                    if (ep.map_name.empty() || ep.main_func.empty()) {
                        fail_reason = "[" + kv.first + "] missing map_name or main_func";
                        LogWarn("CONFIG_ERROR", "Mod '" + m.id + "' " + fail_reason);
                        group_failed = true;
                        break;
                    }
                    if (g_id_reg.base.event_status != BaseScanResult::Ready) {
                        fail_reason = "[" + kv.first + "] base EventTable unavailable";
                        LogWarn("BASE_IDS_MISSING", "Mod '" + m.id + "' " + fail_reason);
                        group_failed = true;
                        break;
                    }
                    pending_events.push_back(std::move(ep));
                } else if (sec_lower.rfind("map.", 0) == 0) {
                    MapPatch mp{};
                    mp.mod_id = m.id;
                    mp.stable_key = mkey + "/" + sec_lower;
                    mp.is_declarative = true;
                    if (!get_p("area_id").empty()) {
                        fail_reason = "[" + kv.first + "] manual area_id forbidden";
                        LogWarn("CONFIG_ERROR", "Mod '" + m.id + "' " + fail_reason);
                        group_failed = true;
                        break;
                    }
                    mp.map_name = get_p("map_name");
                    mp.display_name = get_p("display_name");
                    mp.template_map = get_p("template_map");
                    if (mp.template_map.empty()) mp.template_map = "mp_m1230";
                    mp.minimap_name = get_p("minimap_name");
                    if (mp.minimap_name.empty() && !mp.map_name.empty()) mp.minimap_name = mp.map_name + "_minimap";
                    mp.fallback_base = ResolveModRelPath(m.dir, get_p("fallback_base"));
                    if (mp.map_name.empty()) {
                        fail_reason = "[" + kv.first + "] missing map_name";
                        LogWarn("CONFIG_ERROR", "Mod '" + m.id + "' " + fail_reason);
                        group_failed = true;
                        break;
                    }
                    const std::string mn_key = ToLowerAscii(mp.map_name);
                    const std::string mmn_key = ToLowerAscii(mp.minimap_name);
                    auto it_mn = g_id_reg.mod_map_names.find(mn_key);
                    if (it_mn != g_id_reg.mod_map_names.end() || temp_map_names.count(mn_key) > 0) {
                        const std::string owner = (it_mn != g_id_reg.mod_map_names.end()) ? it_mn->second.mod_id : m.id;
                        fail_reason = "map_name '" + mp.map_name + "' conflicts with '" + owner + "'";
                        LogWarn("MAP_NAME_CONFLICT", "Mod '" + m.id + "' " + fail_reason);
                        group_failed = true;
                        break;
                    }
                    auto it_mmn = g_id_reg.mod_minimap_names.find(mmn_key);
                    if (it_mmn != g_id_reg.mod_minimap_names.end() || temp_minimap_names.count(mmn_key) > 0) {
                        const std::string owner = (it_mmn != g_id_reg.mod_minimap_names.end()) ? it_mmn->second.mod_id : m.id;
                        fail_reason = "minimap_name '" + mp.minimap_name + "' conflicts with '" + owner + "'";
                        LogWarn("MAP_NAME_CONFLICT", "Mod '" + m.id + "' " + fail_reason);
                        group_failed = true;
                        break;
                    }
                    if (g_id_reg.base.area_status != BaseScanResult::Ready) {
                        fail_reason = "[" + kv.first + "] base MapAreaTable unavailable";
                        LogWarn("BASE_IDS_MISSING", "Mod '" + m.id + "' " + fail_reason);
                        group_failed = true;
                        break;
                    }
                    temp_map_names.insert(mn_key);
                    temp_minimap_names.insert(mmn_key);
                    pending_maps.push_back(std::move(mp));
                } else if (sec_lower.rfind("scp_append.", 0) == 0) {
                    ScpPatch sp{};
                    sp.mod_id = m.id;
                    sp.is_declarative = true;
                    sp.target_script = get_p("target_script");
                    sp.dialogue_path = ResolveModRelPath(m.dir, get_p("dialogue"));
                    sp.scpp_abs_path = ResolveModRelPath(m.dir, get_p("patch_scpp"));
                    sp.fallback_base = ResolveModRelPath(m.dir, get_p("fallback_base"));
                    if (sp.target_script.empty() || sp.scpp_abs_path.empty() || !FileExistsUtf8(sp.scpp_abs_path)) {
                        fail_reason = "[" + kv.first + "] missing target_script or patch_scpp file";
                        LogWarn("CONFIG_ERROR", "Mod '" + m.id + "' " + fail_reason);
                        group_failed = true;
                        break;
                    }
                    pending_scps.push_back(std::move(sp));
                } else if (sec_lower.rfind("scene_patch.", 0) == 0) {
                    ScenePatch scp{};
                    scp.mod_id = m.id;
                    scp.is_declarative = true;
                    scp.target_scene = get_p("target_scene");
                    scp.disable_actors = SplitCsv(get_p("disable_actors"));
                    scp.append_actors_abs_path = ResolveModRelPath(m.dir, get_p("append_actors_json"));
                    scp.fallback_base = ResolveModRelPath(m.dir, get_p("fallback_base"));
                    if (scp.target_scene.empty()) {
                        fail_reason = "[" + kv.first + "] missing target_scene";
                        LogWarn("CONFIG_ERROR", "Mod '" + m.id + "' " + fail_reason);
                        group_failed = true;
                        break;
                    }
                    if (!scp.append_actors_abs_path.empty() && !FileExistsUtf8(scp.append_actors_abs_path)) {
                        fail_reason = "[" + kv.first + "] missing append_actors_json file";
                        LogWarn("CONFIG_ERROR", "Mod '" + m.id + "' " + fail_reason);
                        group_failed = true;
                        break;
                    }
                    pending_scenes.push_back(std::move(scp));
                }
            }

            // Pass 2: Allocate AUTO IDs.
            if (!group_failed) {
                for (auto& ep : pending_events) {
                    bool stable_conflict = false;
                    const uint32_t assigned = g_id_reg.PickEventId(ep.stable_key, &temp_event_ids, &stable_conflict);
                    if (assigned == 0) {
                        fail_reason = stable_conflict ? ("stable event_id conflict on " + ep.stable_key) : "event_id exhausted";
                        if (stable_conflict) LogWarn("STABLE_ID_CONFLICT", "Mod '" + m.id + "' " + fail_reason);
                        group_failed = true;
                        break;
                    }
                    ep.event_id = assigned;
                    temp_event_ids.insert(assigned);
                }
            }
            if (!group_failed) {
                for (auto& mp : pending_maps) {
                    bool stable_conflict = false;
                    const uint32_t assigned = g_id_reg.PickAreaId(mp.stable_key, &temp_area_ids, &stable_conflict);
                    if (assigned == 0) {
                        fail_reason = stable_conflict ? ("stable area_id conflict on " + mp.stable_key) : "area_id exhausted";
                        if (stable_conflict) LogWarn("STABLE_ID_CONFLICT", "Mod '" + m.id + "' " + fail_reason);
                        group_failed = true;
                        break;
                    }
                    mp.area_id = assigned;
                    temp_area_ids.insert(assigned);
                }
            }

            if (group_failed) {
                cascade_quarantine(mkey, "world_patch", fail_reason.empty() ? "invalid world_patch.ini" : fail_reason);
                quarantined_any_this_round = true;
                break;
            }

            for (const auto& ep : pending_events) {
                g_id_reg.mod_event_ids[ep.event_id] = IdOwner{mkey, true};
                if (!ep.stable_key.empty()) {
                    auto it = g_id_reg.stable_event_assignments.find(ep.stable_key);
                    if (it == g_id_reg.stable_event_assignments.end() || it->second != ep.event_id) {
                        g_id_reg.stable_event_assignments[ep.stable_key] = ep.event_id;
                        g_id_reg.stable_dirty = true;
                    }
                }
                g_decl_reg.events.push_back(ep);
            }
            for (const auto& mp : pending_maps) {
                g_id_reg.mod_area_ids[mp.area_id] = IdOwner{mkey, true};
                g_id_reg.mod_map_names[ToLowerAscii(mp.map_name)] = IdOwner{mkey, true};
                g_id_reg.mod_minimap_names[ToLowerAscii(mp.minimap_name)] = IdOwner{mkey, true};
                if (!mp.stable_key.empty()) {
                    auto it = g_id_reg.stable_area_assignments.find(mp.stable_key);
                    if (it == g_id_reg.stable_area_assignments.end() || it->second != mp.area_id) {
                        g_id_reg.stable_area_assignments[mp.stable_key] = mp.area_id;
                        g_id_reg.stable_dirty = true;
                    }
                }
                g_decl_reg.maps.push_back(mp);
            }
            for (auto& sp : pending_scps) g_decl_reg.scps.push_back(std::move(sp));
            for (auto& sn : pending_scenes) g_decl_reg.scenes.push_back(std::move(sn));
            new_sig += mkey + ":" + pm.raw_text + "\n---\n";
            ++loaded_mods;
        }

        if (!quarantined_any_this_round) break;
    }

    g_world_quarantined = std::move(quarantined);
    g_decl_reg.content_sig = new_sig;
    if (out_changed) {
        *out_changed = (old_sig != g_decl_reg.content_sig);
    }

    if (loaded_mods > 0 || !g_world_quarantined.empty()) {
        char buf[224]{};
        std::snprintf(buf, sizeof(buf),
                      "Loaded world_patch.ini from %zu mod(s) (quarantined=%zu): events=%zu maps=%zu scp=%zu scene=%zu",
                      loaded_mods, g_world_quarantined.size(), g_decl_reg.events.size(), g_decl_reg.maps.size(),
                      g_decl_reg.scps.size(), g_decl_reg.scenes.size());
        LogInfo("PATCH_SCAN", buf);
    }
    return true;
}

// ============================================================================
// Binary Mergers (Strict Validation + MergeReport)
// ============================================================================

PatchResult MergeEventTbl(const std::vector<ModScanInfo>& enabled_mods,
                          const std::vector<EventPatch>& patches,
                          const std::string& gen_cache_rel,
                          int32_t active_lang,
                          const std::string& active_provider_id,
                          std::unordered_map<std::string, std::string>& out_vfs,
                          MergeReport& report) {
    if (patches.empty()) return PatchResult::OptionalSkipped;
    report.requested += static_cast<uint32_t>(patches.size());
    std::string fb;
    for (const auto& p : patches) if (!p.fallback_base.empty()) { fb = p.fallback_base; break; }

    size_t built_count = 0;
    bool had_error = false;
    std::unordered_map<std::string, std::string> built_by_base;
    for (const char* rel : {"table\\t_event.tbl", "table_eng\\t_event.tbl"}) {
        const std::string base = ResolveBaseFile(enabled_mods, rel, fb, active_lang, active_provider_id);
        if (base.empty()) continue;
        const std::string base_key = ToLowerAscii(base);
        auto reused = built_by_base.find(base_key);
        if (reused != built_by_base.end()) {
            out_vfs[NormalizeRelPath(rel)] = reused->second;
            continue;
        }

        TblEditor tbl;
        if (!tbl.Load(base)) {
            LogWarn("TBL_LOAD_FAIL", "Failed to load base " + base);
            had_error = true;
            continue;
        }
        const auto* ev_hdr = tbl.FindHeader("EventTable");
        std::vector<uint8_t> tmpl;
        if (!ev_hdr || !tbl.GetEntry("EventTable", 0, tmpl)) {
            LogWarn("TBL_SCHEMA_FAIL", "EventTable missing in " + base);
            had_error = true;
            continue;
        }

        // Final base-collision safety check on the actual output table (I1).
        std::unordered_set<uint32_t> actual_base_ids;
        std::vector<uint8_t> tmp_row;
        for (uint32_t i = 0; i < ev_hdr->entry_cnt; ++i) {
            if (tbl.GetEntry("EventTable", i, tmp_row)) {
                actual_base_ids.insert(UnpackLE<uint32_t>(tmp_row, 0x00));
            }
        }
        std::unordered_set<uint32_t> batch_ids;
        for (const auto& ep : patches) {
            if (actual_base_ids.count(ep.event_id) > 0 || !batch_ids.insert(ep.event_id).second) {
                LogWarn("EVENT_ID_CONFLICT", "Final merge collision on event_id=" + std::to_string(ep.event_id) + " in " + base);
                had_error = true;
                break;
            }
        }
        if (had_error) continue;

        tbl.Align(8);
        std::vector<std::vector<uint8_t>> new_rows;
        for (const auto& ep : patches) {
            const uint64_t title_off = tbl.AppendString(ep.title);
            const uint64_t map_off   = tbl.AppendString(ep.map_name);
            const uint64_t main_off  = tbl.AppendString(ep.main_func);
            const uint64_t end_off   = tbl.AppendString(ep.end_func);
            std::vector<uint8_t> row = tmpl;
            PackLE<uint32_t>(row, 0x00, ep.event_id);
            PackLE<uint32_t>(row, 0x04, ep.next_event_id);
            PackLE<uint32_t>(row, 0x08, ep.group_id);
            PackLE<uint64_t>(row, 0x10, title_off);
            PackLE<uint64_t>(row, 0x18, map_off);
            PackLE<uint64_t>(row, 0x50, main_off);
            PackLE<uint64_t>(row, 0x58, end_off);
            new_rows.push_back(std::move(row));
        }

        if (!tbl.AppendEntries("EventTable", new_rows)) { had_error = true; continue; }
        const std::string cache_rel = gen_cache_rel + rel;
        if (!tbl.Save(g_exe_dir + cache_rel)) { had_error = true; continue; }
        out_vfs[NormalizeRelPath(rel)] = cache_rel;
        built_by_base[base_key] = cache_rel;
        ++built_count;
    }

    if (had_error || built_count == 0) {
        report.failed += static_cast<uint32_t>(patches.size());
        return built_count == 0 ? PatchResult::MissingBase : PatchResult::WriteFailed;
    }
    report.applied += static_cast<uint32_t>(patches.size());
    return PatchResult::Applied;
}

PatchResult MergeMapInfoTbl(const std::vector<ModScanInfo>& enabled_mods,
                            const std::vector<MapPatch>& patches,
                            const std::string& gen_cache_rel,
                            int32_t active_lang,
                            const std::string& active_provider_id,
                            std::unordered_map<std::string, std::string>& out_vfs,
                            MergeReport& report) {
    if (patches.empty()) return PatchResult::OptionalSkipped;
    report.requested += static_cast<uint32_t>(patches.size());
    std::string fb;
    for (const auto& p : patches) if (!p.fallback_base.empty()) { fb = p.fallback_base; break; }

    size_t built_count = 0;
    bool had_error = false;
    std::unordered_map<std::string, std::string> built_by_base;
    for (const char* rel : {"table\\t_map_info.tbl", "table_eng\\t_map_info.tbl"}) {
        const std::string base = ResolveBaseFile(enabled_mods, rel, fb, active_lang, active_provider_id);
        if (base.empty()) continue;
        const std::string base_key = ToLowerAscii(base);
        auto reused = built_by_base.find(base_key);
        if (reused != built_by_base.end()) {
            out_vfs[NormalizeRelPath(rel)] = reused->second;
            continue;
        }

        TblEditor tbl;
        if (!tbl.Load(base)) {
            LogWarn("TBL_LOAD_FAIL", "Failed to load base " + base);
            had_error = true;
            continue;
        }
        const auto* ma_hdr = tbl.FindHeader("MapAreaTable");
        const auto* mi_hdr = tbl.FindHeader("MapInfoTable");
        if (!ma_hdr || !mi_hdr) {
            LogWarn("TBL_SCHEMA_FAIL", "MapAreaTable/MapInfoTable missing in " + base);
            had_error = true;
            continue;
        }

        std::unordered_set<uint32_t> actual_base_areas;
        std::vector<uint8_t> tmp_row;
        for (uint32_t i = 0; i < ma_hdr->entry_cnt; ++i) {
            if (tbl.GetEntry("MapAreaTable", i, tmp_row)) {
                actual_base_areas.insert(UnpackLE<uint32_t>(tmp_row, 0x00));
            }
        }
        std::unordered_set<uint32_t> batch_areas;
        for (const auto& mp : patches) {
            if (actual_base_areas.count(mp.area_id) > 0 || !batch_areas.insert(mp.area_id).second) {
                LogWarn("AREA_ID_CONFLICT", "Final merge collision on area_id=" + std::to_string(mp.area_id) + " in " + base);
                had_error = true;
                break;
            }
        }
        if (had_error) continue;

        tbl.Align(8);
        std::vector<std::vector<uint8_t>> new_ma_rows;
        std::vector<std::vector<uint8_t>> new_mi_rows;

        for (const auto& mp : patches) {
            std::vector<uint8_t> tmpl_ma, tmpl_mi;
            uint32_t tmpl_area_id = 0;
            bool found_ma = false;
            for (uint32_t i = 0; i < ma_hdr->entry_cnt; ++i) {
                if (!tbl.GetEntry("MapAreaTable", i, tmpl_ma)) continue;
                const uint64_t str_off = UnpackLE<uint64_t>(tmpl_ma, 0x08);
                if (tbl.ReadCString(str_off) == mp.template_map) {
                    tmpl_area_id = UnpackLE<uint32_t>(tmpl_ma, 0x00);
                    found_ma = true;
                    break;
                }
            }
            if (!found_ma) {
                LogWarn("MAP_TEMPLATE_FAIL", "Missing template area for " + mp.template_map);
                had_error = true;
                continue;
            }

            bool found_mi = false;
            for (uint32_t i = 0; i < mi_hdr->entry_cnt; ++i) {
                if (!tbl.GetEntry("MapInfoTable", i, tmpl_mi)) continue;
                if (UnpackLE<uint32_t>(tmpl_mi, 0x08) == tmpl_area_id) { found_mi = true; break; }
            }
            if (!found_mi) {
                LogWarn("MAP_TEMPLATE_FAIL", "Missing template info for " + mp.template_map);
                had_error = true;
                continue;
            }

            const uint64_t map_off = tbl.AppendString(mp.map_name);
            const uint64_t mm_off  = tbl.AppendString(mp.minimap_name);
            const uint64_t dsp_off = tbl.AppendString(mp.display_name);

            PackLE<uint32_t>(tmpl_ma, 0x00, mp.area_id);
            PackLE<uint64_t>(tmpl_ma, 0x08, map_off);
            PackLE<uint64_t>(tmpl_ma, 0x10, mm_off);
            PackLE<uint64_t>(tmpl_ma, 0x18, dsp_off);
            new_ma_rows.push_back(std::move(tmpl_ma));

            PackLE<uint32_t>(tmpl_mi, 0x08, mp.area_id);
            new_mi_rows.push_back(std::move(tmpl_mi));
        }

        if (new_ma_rows.size() != patches.size() || new_mi_rows.size() != patches.size() ||
            !tbl.AppendEntries("MapAreaTable", new_ma_rows) ||
            !tbl.AppendEntries("MapInfoTable", new_mi_rows)) {
            had_error = true;
            continue;
        }
        const std::string cache_rel = gen_cache_rel + rel;
        if (!tbl.Save(g_exe_dir + cache_rel)) { had_error = true; continue; }
        out_vfs[NormalizeRelPath(rel)] = cache_rel;
        built_by_base[base_key] = cache_rel;
        ++built_count;
    }

    if (had_error || built_count == 0) {
        report.failed += static_cast<uint32_t>(patches.size());
        return built_count == 0 ? PatchResult::MissingBase : PatchResult::WriteFailed;
    }
    report.applied += static_cast<uint32_t>(patches.size());
    return PatchResult::Applied;
}

// Each SCPP owns its catalogue. Locale precedence: provider > vanilla enum > default.
using Dialogue=std::unordered_map<std::string,std::string>;
bool ReadDialogue(const ScpPatch& sp,int32_t lang,const std::string& provider,Dialogue& out){
    if(sp.dialogue_path.empty())return true;
    const auto* svc=g_api&&g_api->get_service?static_cast<const YsXWordV1*>(g_api->get_service("ysx.word",1,nullptr)):nullptr;
    if(!svc||svc->size<sizeof(*svc)||!svc->catalogue)return false;
    return svc->catalogue(sp.mod_id.c_str(),lang,provider.c_str(),[](const char* k,const char* v,void* ctx){
        return int(static_cast<Dialogue*>(ctx)->emplace(k,v).second);
    },&out)&&!out.empty();
}

PatchResult MergeScpScripts(const std::vector<ModScanInfo>& enabled_mods,
                            const std::vector<ScpPatch>& patches,
                            const std::vector<EventPatch>& events,
                            const std::string& gen_cache_rel,
                            int32_t active_lang,
                            const std::string& active_provider_id,
                            std::unordered_map<std::string, std::string>& out_vfs,
                            MergeReport& report) {
    if (patches.empty()) return PatchResult::OptionalSkipped;

    auto content=g_api && g_api->api_version>=11 && g_api->get_service ?
        static_cast<const YsXContentStageV1*>(g_api->get_service("ysx.content.stage",1,nullptr)):nullptr;
    std::unordered_map<std::string, uint32_t> event_id_by_key;
    for (const auto& ep : events) {
        if (!ep.stable_key.empty() && ep.event_id != 0) {
            event_id_by_key[ToLowerAscii(ep.stable_key)] = ep.event_id;
        }
    }

    std::map<std::string, std::vector<ScpPatch>> grouped;
    for (const auto& sp : patches) grouped[ToLowerAscii(sp.target_script)].push_back(sp);

    bool any_group_failed = false;
    for (const auto& kv : grouped) {
        const std::string& script_name = kv.first;
        const auto& list = kv.second;
        report.requested += static_cast<uint32_t>(list.size());
        std::string fb;
        for (const auto& sp : list) if (!sp.fallback_base.empty()) { fb = sp.fallback_base; break; }

        const std::string rel_main = "script\\scena\\" + script_name + ".dat";
        const std::string rel_eng  = "script_eng\\scena\\" + script_name + ".dat";
        std::unordered_map<std::string, std::string> built_by_base;
        size_t built_variants = 0;
        bool group_error = false;

        for (const std::string& rel : {rel_main, rel_eng}) {
            const std::string base = ResolveBaseFile(enabled_mods, rel, fb, active_lang, active_provider_id);
            if (base.empty()) continue;
            const std::string base_key = ToLowerAscii(base);
            auto reused = built_by_base.find(base_key);
            if (reused != built_by_base.end()) {
                out_vfs[NormalizeRelPath(rel)] = reused->second;
                continue;
            }

            std::vector<uint8_t> out;
            if (!ReadAllBytes(base, out) || out.size() < 28 || std::memcmp(out.data(), "#scp", 4) != 0) {
                LogWarn("SCP_LOAD_FAIL", "Invalid base #scp: " + base);
                group_error = true;
                continue;
            }
            uint32_t orig_func_off = 0, orig_func_cnt = 0;
            std::memcpy(&orig_func_off, out.data() + 4, 4);
            std::memcpy(&orig_func_cnt, out.data() + 8, 4);
            if (static_cast<size_t>(orig_func_off) + static_cast<size_t>(orig_func_cnt) * 32 > out.size()) {
                LogWarn("SCP_LOAD_FAIL", "Corrupt #scp function table: " + base);
                group_error = true;
                continue;
            }

            std::vector<uint8_t> combined_funcs(
                out.begin() + orig_func_off,
                out.begin() + orig_func_off + static_cast<size_t>(orig_func_cnt) * 32);
            uint32_t total_func_cnt = orig_func_cnt;
            bool variant_ok = true;
            std::unordered_map<uint32_t, std::string> added_func_owners;

            for (const auto& sp : list) {
                Dialogue dialogue;
                if(!ReadDialogue(sp,active_lang,active_provider_id,dialogue)){
                    LogWarn("DIALOGUE_LOAD",sp.mod_id+" invalid catalogue: "+sp.dialogue_path);
                    variant_ok=false;break;
                }
                std::vector<uint8_t> pbuf;
                if (!ReadAllBytes(sp.scpp_abs_path, pbuf) || pbuf.size() < 24 || std::memcmp(pbuf.data(), "SCPP", 4) != 0) {
                    LogWarn("SCPP_FAIL", "Failed to read .scpp patch: " + sp.scpp_abs_path);
                    variant_ok = false;
                    break;
                }
                const uint32_t ver       = UnpackLE<uint32_t>(pbuf, 4);
                const uint32_t f_cnt     = UnpackLE<uint32_t>(pbuf, 8);
                const uint32_t str_sz    = UnpackLE<uint32_t>(pbuf, 12);
                const uint32_t code_sz   = UnpackLE<uint32_t>(pbuf, 16);
                const uint32_t reloc_cnt = UnpackLE<uint32_t>(pbuf, 20);
                if (ver != 1) { variant_ok = false; break; }

                const size_t funcs_pos  = 24;
                const size_t relocs_pos = funcs_pos + static_cast<size_t>(f_cnt) * 12;
                const size_t str_pos    = relocs_pos + static_cast<size_t>(reloc_cnt) * 8;
                const size_t code_pos   = str_pos + str_sz;
                if (code_pos + code_sz > pbuf.size()) { variant_ok = false; break; }

                while (out.size() % 4 != 0) out.push_back(0);
                const uint32_t new_str_base = static_cast<uint32_t>(out.size());
                out.insert(out.end(), pbuf.begin() + str_pos, pbuf.begin() + str_pos + str_sz);

                while (out.size() % 4 != 0) out.push_back(0);
                const uint32_t new_code_base = static_cast<uint32_t>(out.size());
                out.insert(out.end(), pbuf.begin() + code_pos, pbuf.begin() + code_pos + code_sz);

                for (uint32_t r = 0; r < reloc_cnt; ++r) {
                    const uint32_t roff  = UnpackLE<uint32_t>(pbuf, relocs_pos + r * 8);
                    const uint32_t rkind = UnpackLE<uint32_t>(pbuf, relocs_pos + r * 8 + 4);
                    if (roff + 4 > code_sz) { variant_ok = false; break; }
                    const size_t abs_pos = static_cast<size_t>(new_code_base) + roff;
                    uint32_t val = UnpackLE<uint32_t>(out, abs_pos);
                    if (rkind == 1u) val += new_code_base;
                    else if(rkind==2u){
                        auto idx=val&0x3fffffffu;
                        if(idx>=str_sz){variant_ok=false;break;}
                        const char* src=reinterpret_cast<const char*>(pbuf.data()+str_pos+idx);
                        auto end=static_cast<const char*>(memchr(src,0,str_sz-idx));
                        if(!end){variant_ok=false;break;}
                        std::string str(src,end);
                        if(str.rfind("@action:",0)==0){
                            auto id=content?content->lookup(sp.mod_id.c_str(),str.c_str()+8):0;
                            if(!id){variant_ok=false;break;}
                            auto name="mx"+std::to_string(id);
                            val=0xc0000000u|static_cast<uint32_t>(out.size());
                            out.insert(out.end(),name.begin(),name.end());out.push_back(0);
                        }else if(str.rfind("@dialogue:",0)==0||str.rfind("@text:",0)==0){
                            auto hit=dialogue.find(str.substr(str.find(':')+1));
                            if(hit==dialogue.end() || out.size()+hit->second.size()+1>=0x40000000u){
                                LogWarn("DIALOGUE_KEY",sp.mod_id+" unresolved "+str);variant_ok=false;break;
                            }
                            val=0xc0000000u|static_cast<uint32_t>(out.size());
                            out.insert(out.end(),hit->second.begin(),hit->second.end());out.push_back(0);
                        }else val=0xc0000000u|(new_str_base+idx);
                    }
                    else if (rkind == 3u || rkind == 4u) {
                        // Symbolic Event ID relocation: val is offset into patch string table (e.g. "event.arena_enter").
                        const uint32_t soff = val & 0x3FFFFFFFu;
                        if (soff >= str_sz) { variant_ok = false; break; }
                        const char* raw_key = reinterpret_cast<const char*>(pbuf.data() + str_pos + soff);
                        const size_t max_len = str_sz - soff;
                        size_t klen = 0;
                        while (klen < max_len && raw_key[klen] != '\0') ++klen;
                        std::string key = ToLowerAscii(std::string(raw_key, klen));
                        if (key.find('/') == std::string::npos) {
                            key = ToLowerAscii(sp.mod_id) + "/" + key;
                        }
                        if(klen==max_len){variant_ok=false;break;}
                        if(rkind==4u){
                            auto id=content?content->lookup(sp.mod_id.c_str(),key.c_str()):0;
                            if(!id){LogWarn("CONTENT_REF",key);variant_ok=false;break;}
                            PackLE<uint32_t>(out,abs_pos,0x40000000u|id);
                            continue;
                        }
                        auto eit = event_id_by_key.find(key);
                        if (eit == event_id_by_key.end()) {
                            LogWarn("SCPP_EVENT_REF", "Unresolved symbolic event key '" + key + "' in " + sp.scpp_abs_path);
                            variant_ok = false;
                            break;
                        }
                        val = (val & 0x40000000u) | eit->second; // Preserve typed integer operands.
                    }
                    PackLE<uint32_t>(out, abs_pos, val);
                }
                if (!variant_ok) break;

                uint32_t sample_def = 0, sample_dbg = 0, sample_stack = 0;
                if (orig_func_cnt > 0) {
                    std::memcpy(&sample_def,   out.data() + orig_func_off + 8,  4);
                    std::memcpy(&sample_dbg,   out.data() + orig_func_off + 12, 4);
                    std::memcpy(&sample_stack, out.data() + orig_func_off + 20, 4);
                }
                const std::string sp_mod_key = ToLowerAscii(sp.mod_id);
                for (uint32_t f = 0; f < f_cnt; ++f) {
                    const uint32_t n_off = UnpackLE<uint32_t>(pbuf, funcs_pos + f * 12 + 0);
                    const uint32_t c_off = UnpackLE<uint32_t>(pbuf, funcs_pos + f * 12 + 4);
                    const uint32_t nhash = UnpackLE<uint32_t>(pbuf, funcs_pos + f * 12 + 8);

                    auto oit = added_func_owners.find(nhash);
                    if (oit != added_func_owners.end() && oit->second != sp_mod_key) {
                        std::string fn_name = "<unknown>";
                        if (n_off < str_sz) {
                            const char* raw_fn = reinterpret_cast<const char*>(pbuf.data() + str_pos + n_off);
                            size_t flen = 0;
                            while (flen < (str_sz - n_off) && raw_fn[flen] != '\0') ++flen;
                            if (flen > 0) fn_name.assign(raw_fn, flen);
                        }
                        char hbuf[32]{};
                        std::snprintf(hbuf, sizeof(hbuf), "0x%08X", nhash);
                        LogWarn("SCPP_FUNC_CONFLICT", "Script '" + script_name + "' function '" + fn_name +
                                "' (" + hbuf + ") defined by both mod '" + oit->second + "' and mod '" + sp.mod_id +
                                "'; aborting script merge.");
                        variant_ok = false;
                        break;
                    }
                    added_func_owners[nhash] = sp_mod_key;

                    uint8_t entry[32]{};
                    const uint32_t abs_code = new_code_base + c_off;
                    const uint32_t tagged_name = 0xC0000000u | ((new_str_base + n_off) & 0x3FFFFFFFu);
                    std::memcpy(entry + 0,  &abs_code, 4);
                    std::memcpy(entry + 8,  &sample_def, 4);
                    std::memcpy(entry + 12, &sample_dbg, 4);
                    std::memcpy(entry + 20, &sample_stack, 4);
                    std::memcpy(entry + 24, &nhash, 4);
                    std::memcpy(entry + 28, &tagged_name, 4);

                    bool replaced = false;
                    for (uint32_t ei = 0; ei < total_func_cnt; ++ei) {
                        uint32_t existing_hash = 0;
                        std::memcpy(&existing_hash, combined_funcs.data() + static_cast<size_t>(ei) * 32 + 24, 4);
                        if (existing_hash == nhash) {
                            std::memcpy(combined_funcs.data() + static_cast<size_t>(ei) * 32, entry, 32);
                            replaced = true;
                            break;
                        }
                    }
                    if (!replaced) {
                        combined_funcs.insert(combined_funcs.end(), entry, entry + 32);
                        ++total_func_cnt;
                    }
                }
                if (!variant_ok) break;
            }

            if (!variant_ok) { group_error = true; continue; }

            while (out.size() % 4 != 0) out.push_back(0);
            const uint32_t new_func_off = static_cast<uint32_t>(out.size());
            out.insert(out.end(), combined_funcs.begin(), combined_funcs.end());
            PackLE<uint32_t>(out, 4, new_func_off);
            PackLE<uint32_t>(out, 8, total_func_cnt);

            const std::string cache_rel = gen_cache_rel + rel;
            if (!WriteAllBytes(g_exe_dir + cache_rel, out.data(), out.size())) { group_error = true; continue; }
            out_vfs[NormalizeRelPath(rel)] = cache_rel;
            built_by_base[base_key] = cache_rel;
            ++built_variants;
        }

        if (group_error || built_variants == 0) {
            report.failed += static_cast<uint32_t>(list.size());
            any_group_failed = true;
        } else {
            report.applied += static_cast<uint32_t>(list.size());
        }
    }
    return any_group_failed ? PatchResult::InvalidInput : PatchResult::Applied;
}

// ============================================================================
// Text Merger 3: .scene JSON Actor Patch Merger (Full Syntax Validation, R2)
// ============================================================================

size_t FindMatchingBracket(const std::string& s, size_t open_pos, char open_ch, char close_ch) {
    int depth = 0;
    bool in_str = false;
    for (size_t i = open_pos; i < s.size(); ++i) {
        char c = s[i];
        if (in_str) {
            if (c == '\\' && i + 1 < s.size()) { ++i; continue; }
            if (c == '"') in_str = false;
            continue;
        }
        if (c == '"') { in_str = true; continue; }
        if (c == open_ch) ++depth;
        else if (c == close_ch) {
            --depth;
            if (depth == 0) return i;
        }
    }
    return std::string::npos;
}

void ReplaceJsonObjectField(std::string& obj, const std::string& key, const std::string& new_val) {
    const std::string needle = "\"" + key + "\"";
    size_t kpos = obj.find(needle);
    if (kpos == std::string::npos) return;
    size_t brace_open = obj.find('{', kpos + needle.size());
    if (brace_open == std::string::npos) return;
    size_t brace_close = FindMatchingBracket(obj, brace_open, '{', '}');
    if (brace_close == std::string::npos) return;
    obj.replace(brace_open, brace_close - brace_open + 1, new_val);
}

size_t DisableActorInJson(std::string& json, const std::string& actor_name) {
    size_t matched = 0;
    const std::string needle = "\"" + actor_name + "\"";
    size_t pos = 0;
    while ((pos = json.find(needle, pos)) != std::string::npos) {
        size_t back = pos;
        while (back > 0 && (json[back - 1] == ' ' || json[back - 1] == '\t' || json[back - 1] == '\r' || json[back - 1] == '\n')) --back;
        bool is_name_key = false;
        if (back > 0 && json[back - 1] == ':') {
            --back;
            while (back > 0 && (json[back - 1] == ' ' || json[back - 1] == '\t' || json[back - 1] == '\r' || json[back - 1] == '\n')) --back;
            if (back >= 6 && json.compare(back - 6, 6, "\"name\"") == 0) is_name_key = true;
        }
        if (is_name_key) {
            int depth = 0;
            size_t obj_start = std::string::npos;
            for (size_t i = pos; i > 0; --i) {
                char c = json[i - 1];
                if (c == '}') ++depth;
                else if (c == '{') {
                    if (depth == 0) { obj_start = i - 1; break; }
                    --depth;
                }
            }
            if (obj_start != std::string::npos) {
                size_t obj_end = FindMatchingBracket(json, obj_start, '{', '}');
                if (obj_end != std::string::npos) {
                    std::string obj = json.substr(obj_start, obj_end - obj_start + 1);
                    ReplaceJsonObjectField(obj, "translation", "{\"x\": 0.0, \"y\": -500.0, \"z\": 0.0}");
                    ReplaceJsonObjectField(obj, "scale", "{\"x\": 0.1, \"y\": 0.1, \"z\": 0.1}");
                    json.replace(obj_start, obj_end - obj_start + 1, obj);
                    pos = obj_start + obj.size();
                    ++matched;
                    continue;
                }
            }
        }
        pos += needle.size();
    }
    return matched;
}

// ActorIDs stores the next local index for each engine actor class.
bool ResolveActorTokens(std::string& scene,std::string& frag){
    size_t pos=0;
    while((pos=frag.find("\"@actor:",pos))!=std::string::npos){
        auto end=frag.find('"',pos+8);
        if(end==std::string::npos)return false;
        auto cls=frag.substr(pos+8,end-pos-8);
        uint32_t prefix=cls=="EventBox"?0x22000000u:cls=="LocatorActor"?0x21000000u:cls=="Enemy"?0x2f000000u:0;
        if(!prefix)return false;
        auto at=scene.find("\"ActorIDs\"");
        if(at==std::string::npos)return false;
        auto a=scene.find('[',at);
        if(a==std::string::npos)return false;
        auto z=FindMatchingBracket(scene,a,'[',']');
        auto n=scene.find("\""+cls+"\"",a);
        if(n>=z||z==std::string::npos)return false;
        auto field=scene.find("\"id\"",n);
        if(field>=z||field>scene.find('}',n))return false;
        auto colon=scene.find(':',field);
        if(colon>=z)return false;
        auto start=scene.find_first_not_of(" \t\r\n",colon+1);
        if(start>=z)return false;
        auto stop=scene.find_first_not_of("0123456789",start);
        uint32_t next=0;
        if(stop>=z || !ParseStrictUInt32(scene.substr(start,stop-start),next))return false;
        while(next<0xffffff && (scene.find(std::to_string(prefix+next))!=scene.npos||
              frag.find(std::to_string(prefix+next))!=frag.npos))++next;
        if(next>=0xffffff)return false;
        scene.replace(start,stop-start,std::to_string(next+1));
        frag.replace(pos,end+1-pos,std::to_string(prefix+next));
    }
    return true;
}

std::vector<std::string> ExtractTopLevelActorNames(const std::string& json_arr) {
    std::vector<std::string> names;
    int arr_depth = 0;
    int obj_depth = 0;
    auto parse_str = [&](size_t& idx, std::string& out) -> bool {
        if (idx >= json_arr.size() || json_arr[idx] != '"') return false;
        ++idx;
        out.clear();
        while (idx < json_arr.size()) {
            char c = json_arr[idx++];
            if (c == '\\' && idx < json_arr.size()) {
                out.push_back(json_arr[idx++]);
            } else if (c == '"') {
                return true;
            } else {
                out.push_back(c);
            }
        }
        return false;
    };
    size_t i = 0;
    while (i < json_arr.size()) {
        char c = json_arr[i];
        if (c == '"') {
            std::string tok;
            if (!parse_str(i, tok)) break;
            if (arr_depth == 1 && obj_depth == 1 && tok == "name") {
                size_t j = i;
                while (j < json_arr.size() && (json_arr[j] == ' ' || json_arr[j] == '\t' || json_arr[j] == '\r' || json_arr[j] == '\n')) ++j;
                if (j < json_arr.size() && json_arr[j] == ':') {
                    ++j;
                    while (j < json_arr.size() && (json_arr[j] == ' ' || json_arr[j] == '\t' || json_arr[j] == '\r' || json_arr[j] == '\n')) ++j;
                    std::string val;
                    if (parse_str(j, val)) {
                        if (!val.empty()) names.push_back(val);
                        i = j;
                    }
                }
            }
            continue;
        }
        if (c == '[') ++arr_depth;
        else if (c == ']') --arr_depth;
        else if (c == '{') ++obj_depth;
        else if (c == '}') --obj_depth;
        ++i;
    }
    return names;
}

PatchResult MergeSceneJsons(const std::vector<ModScanInfo>& enabled_mods,
                            const std::vector<ScenePatch>& patches,
                            const std::string& gen_cache_rel,
                            int32_t active_lang,
                            const std::string& active_provider_id,
                            std::unordered_map<std::string, std::string>& out_vfs,
                            MergeReport& report) {
    if (patches.empty()) return PatchResult::OptionalSkipped;

    std::map<std::string, std::vector<ScenePatch>> grouped;
    for (const auto& sp : patches) grouped[ToLowerAscii(sp.target_scene)].push_back(sp);

    bool any_failed = false;
    for (const auto& kv : grouped) {
        const std::string& scene_name = kv.first;
        const auto& list = kv.second;
        report.requested += static_cast<uint32_t>(list.size());
        std::string fb;
        for (const auto& sp : list) if (!sp.fallback_base.empty()) { fb = sp.fallback_base; break; }

        const std::string rel_json = "scene\\" + scene_name + ".json";
        const std::string rel_bin  = "scene\\" + scene_name + ".bin";
        const std::string base = ResolveBaseFile(enabled_mods, rel_json, fb, active_lang, active_provider_id);
        if (base.empty()) {
            LogWarn("SCENE_MISSING_BASE", "No base scene JSON found for '" + scene_name + "'");
            report.failed += static_cast<uint32_t>(list.size());
            any_failed = true;
            continue;
        }

        std::vector<uint8_t> raw;
        if (!ReadAllBytes(base, raw)) {
            LogWarn("SCENE_LOAD_FAIL", "Failed to read base scene JSON: " + base);
            report.failed += static_cast<uint32_t>(list.size());
            any_failed = true;
            continue;
        }
        std::string json(raw.begin(), raw.end());
        bool scene_ok = true;
        std::unordered_map<std::string, std::string> added_actor_owners;
        std::unordered_map<std::string, std::string> disabled_actor_owners;

        for (const auto& sp : list) {
            const std::string sp_mod_key = ToLowerAscii(sp.mod_id);
            for (const auto& actor_name : sp.disable_actors) {
                const std::string akey = ToLowerAscii(actor_name);
                auto dit = disabled_actor_owners.find(akey);
                if (dit != disabled_actor_owners.end() && dit->second != sp_mod_key) {
                    LogWarn("SCENE_DISABLE_CONFLICT", "Scene '" + scene_name + "' actor '" + actor_name +
                            "' disabled by multiple mods ('" + dit->second + "' and '" + sp.mod_id + "').");
                } else {
                    disabled_actor_owners[akey] = sp_mod_key;
                }
                if (DisableActorInJson(json, actor_name) == 0) {
                    LogWarn("SCENE_DISABLE_MISS", "Actor '" + actor_name + "' not found in scene '" + scene_name + "'");
                    scene_ok = false;
                    break;
                }
            }
            if (!scene_ok) break;

            if (!sp.append_actors_abs_path.empty()) {
                std::vector<uint8_t> frag_raw;
                if (!ReadAllBytes(sp.append_actors_abs_path, frag_raw) || frag_raw.empty()) {
                    LogWarn("SCENE_ACTOR_FAIL", "Failed to read actor JSON fragment: " + sp.append_actors_abs_path);
                    scene_ok = false;
                    break;
                }
                std::string frag = Trim(std::string(frag_raw.begin(), frag_raw.end()));
                if (frag.size() >= 2 && frag.front() == '[' && frag.back() == ']') {
                    frag = Trim(frag.substr(1, frag.size() - 2));
                }
                // Validate fragment syntax as a JSON array before inserting (R2).
                if(!ResolveActorTokens(json,frag)){LogWarn("SCENE_IDS",sp.mod_id);scene_ok=false;break;}
                const std::string frag_arr = "[" + frag + "]";
                if (frag.empty() || !ValidateJsonSyntax(frag_arr)) {
                    LogWarn("SCENE_JSON_SYNTAX", "Invalid JSON syntax in actor fragment: " + sp.append_actors_abs_path);
                    scene_ok = false;
                    break;
                }
                for (const auto& aname : ExtractTopLevelActorNames(frag_arr)) {
                    const std::string akey = ToLowerAscii(aname);
                    auto ait = added_actor_owners.find(akey);
                    if (ait != added_actor_owners.end() && ait->second != sp_mod_key) {
                        LogWarn("SCENE_ACTOR_CONFLICT", "Scene '" + scene_name + "' actor name '" + aname +
                                "' appended by both mod '" + ait->second + "' and mod '" + sp.mod_id +
                                "'; aborting scene merge.");
                        scene_ok = false;
                        break;
                    }
                    added_actor_owners[akey] = sp_mod_key;
                }
                if (!scene_ok) break;

                size_t actors_key = json.find("\"Actor\"");
                if (actors_key == std::string::npos) actors_key = json.find("\"actors\"");
                if (actors_key == std::string::npos) { scene_ok = false; break; }
                size_t arr_open = json.find('[', actors_key);
                size_t arr_close = (arr_open != std::string::npos) ? FindMatchingBracket(json, arr_open, '[', ']') : std::string::npos;
                if (arr_open == std::string::npos || arr_close == std::string::npos) { scene_ok = false; break; }
                size_t prev = arr_close;
                while (prev > arr_open + 1 &&
                       (json[prev - 1] == ' ' || json[prev - 1] == '\t' ||
                        json[prev - 1] == '\r' || json[prev - 1] == '\n')) {
                    --prev;
                }
                const bool has_items = (prev > arr_open + 1);
                std::string insertion = has_items ? (",\n    " + frag + "\n  ") : ("\n    " + frag + "\n  ");
                json.insert(arr_close, insertion);
            }
        }

        if (scene_ok && !ValidateJsonSyntax(json)) {
            LogWarn("SCENE_JSON_SYNTAX", "Merged scene JSON failed full syntax validation: " + scene_name);
            scene_ok = false;
        }

        if (!scene_ok) {
            report.failed += static_cast<uint32_t>(list.size());
            any_failed = true;
            continue;
        }

        const std::string cache_json = gen_cache_rel + rel_json;
        const std::string cache_bin  = gen_cache_rel + rel_bin;
        if (!WriteAllBytes(g_exe_dir + cache_json, json.data(), json.size()) ||
            !WriteAllBytes(g_exe_dir + cache_bin, nullptr, 0)) {
            report.failed += static_cast<uint32_t>(list.size());
            any_failed = true;
            continue;
        }
        out_vfs[NormalizeRelPath(rel_json)] = cache_json;
        out_vfs[NormalizeRelPath(rel_bin)] = cache_bin;
        report.applied += static_cast<uint32_t>(list.size());
    }
    return any_failed ? PatchResult::InvalidInput : PatchResult::Applied;
}

// ============================================================================
// Cache Rebuild & Lock-Safe Snapshot Resolver (C1-C4, H1)
// ============================================================================

std::shared_ptr<const PublishedWorldCache> LoadPublishedCache() {
    AcquireSRWLockShared(&g_vfs_lock);
    auto snap = g_published_cache;
    ReleaseSRWLockShared(&g_vfs_lock);
    return snap;
}

void StorePublishedCache(std::shared_ptr<const PublishedWorldCache> snap) {
    AcquireSRWLockExclusive(&g_vfs_lock);
    g_published_cache = std::move(snap);
    ReleaseSRWLockExclusive(&g_vfs_lock);
}

void OnEffectiveModsChanged(uint64_t /*new_host_rev*/) {
    std::vector<ModScanInfo> enabled_mods;
    bool snap_stable = false;
    const uint64_t snap_host_rev = FetchEffectiveModsSnapshot(enabled_mods, &snap_stable);
    if (!snap_stable) {
        LogWarn("SNAPSHOT_UNSTABLE", "Skipped declarative sync because effective MOD snapshot was unstable.");
        return;
    }
    const int32_t active_lang = QueryActiveGameLang();
    const std::string active_provider = QueryActiveLangProviderId();

    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(g_reg_mtx);
        // Never allow an older notification to overwrite a newer declarative snapshot (H1).
        if (snap_host_rev != 0 && snap_host_rev <= g_decl_host_rev) {
            return;
        }
        if (!ReloadDeclarativeWorldPatchesLocked(enabled_mods, active_lang, active_provider, &changed)) return;
        if (snap_host_rev != 0) g_decl_host_rev = snap_host_rev;
        if (changed) {
            g_registry_rev.fetch_add(1, std::memory_order_release);
        }
    }
    if (changed) {
        LogInfo("DECL_SYNC", "Reloaded declarative world_patch.ini entries after host effective MOD set changed.");
    }
}

WorldCacheKey BuildCacheKey(uint64_t reg_rev, uint64_t host_rev, int32_t lang, const std::string& provider) {
    return WorldCacheKey{reg_rev, host_rev, lang, provider};
}

bool CanServeSnapshot(const std::shared_ptr<const PublishedWorldCache>& snap,
                      int32_t cur_lang,
                      const std::string& cur_provider,
                      uint64_t cur_revoked_rev,
                      const std::unordered_set<std::string>* active_mod_keys) {
    // A different host set can change the base provider even if the patch
    // owners survived. Do not fall back across unverified source changes.
    if (!snap || snap->key.host_rev != QueryEffectiveModsRevision()) return false;
    if (snap->language != cur_lang) return false;
    if (snap->lang_provider != cur_provider) return false;
    if (snap->revoked_content_rev != cur_revoked_rev) return false;
    if (active_mod_keys) {
        for (const auto& owner : snap->owners) {
            if (active_mod_keys->count(owner) == 0) return false;
        }
    }
    return true;
}

// The installation-wide ID file has one owner. Readers use a single immutable
// snapshot for content, world routes and map availability.
std::string previousRegistry;
std::string unifiedPath(){return g_exe_dir+"YsX PN Mod\\config\\registration.ini";}
bool prepareRegistry(){
    auto path=unifiedPath();
    if(!FileExistsUtf8(path)){
        if(FileExistsUtf8(GetStableRegistryPath()))g_id_reg.LoadStableAssignments(GetStableRegistryPath());
        return true;
    }
    std::vector<uint8_t> bytes;
    if(!ReadAllBytes(path,bytes))return false;
    previousRegistry.assign(bytes.begin(),bytes.end());
    ysx_ids::Registry prior;
    if(!prior.decode(previousRegistry))return false;
    g_id_reg.stable_event_assignments=std::move(prior.events);
    g_id_reg.stable_area_assignments=std::move(prior.areas);
    return true;
}
std::string combinedIds(){
    ysx_ids::Registry world;
    world.events=g_id_reg.stable_event_assignments;
    world.areas=g_id_reg.stable_area_assignments;
    std::string text=world.encode();
    text.insert(text.find("[event]"),staging->assignments());
    ysx_ids::Registry verify;
    return verify.decode(text)?text:"";
}
bool persistRegistry(std::string& text){
    // An independently started game must never overwrite a newer allocation.
    auto path=unifiedPath();
    EnsureParentDirs(path);
    auto lock=Utf8ToWide(path+".lock");
    HANDLE owner=CreateFileW(lock.c_str(),GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,
        FILE_ATTRIBUTE_TEMPORARY|FILE_FLAG_DELETE_ON_CLOSE,nullptr);
    if(owner==INVALID_HANDLE_VALUE)return false;
    struct Release{HANDLE file;~Release(){CloseHandle(file);}} release{owner};
    std::vector<uint8_t> old;
    if(FileExistsUtf8(path)&&!ReadAllBytes(path,old))return false;
    std::string current(old.begin(),old.end());
    if(current!=text && (current!=previousRegistry||!WriteAllBytes(path,text.data(),text.size())))return false;
    previousRegistry.swap(text);
    g_id_reg.stable_dirty=false;
    return true;
}
#include "wall_policy.inc"
struct StageOutput {
    wall_policy::Plan rules;
    int patched=0;
    explicit StageOutput(std::string folder):dir(std::move(folder)){}
    std::string dir;
    std::unordered_map<std::string,std::string> routes;
    static int add(const char* route,const void* bytes,size_t n,void* ctx){
        auto& out=*static_cast<StageOutput*>(ctx);
        std::string key(route);
        auto slash=key.find('/');
        if(!bytes||!n||!slash||slash==key.npos||key.find("..")!=key.npos||key.find(':')!=key.npos)return 0;
        auto logical=key.substr(slash+1);
        std::string compiled;
        if(!out.rules.scenes.empty()&&(key=="common/script\\ani\\c0000.dat"||key=="common/script_eng\\ani\\c0000.dat")){
            try{
                compiled=wall_policy::compile(out.rules,bytes,n);
                bytes=compiled.data();n=compiled.size();++out.patched;
            }catch(const std::exception& e){LogWarn("POLICY_SCRIPT",e.what());return 0;}
        }
        // Use numbered files to avoid path injection and long generated paths.
        auto dot=logical.rfind('.');
        std::string suffix=dot==logical.npos?".bin":logical.substr(dot);
        if(suffix.find_first_not_of(".abcdefghijklmnopqrstuvwxyz0123456789_")!=suffix.npos)return 0;
        auto dst=out.dir+"content\\"+std::to_string(out.routes.size())+suffix;
        return out.routes.emplace(key,dst).second&&WriteAllBytes(g_exe_dir+dst,bytes,n);
    }
};
const std::string* contentFile(const PublishedWorldCache& snap,const std::string& key){
    auto find=[&](const std::string& k)->const std::string*{
        auto it=snap.content.find(k);return it==snap.content.end()?nullptr:&it->second;
    };
    if(auto p=find("common/"+key))return p;
    auto base=ysx_assets::base(key);
    if(key.find("\\ani\\")!=key.npos)return find("common/"+base);
    if(key.rfind("table",0)!=0)return nullptr;
    auto locale=snap.lang_provider.empty()?key.substr(0,key.find('\\')):ToLowerAscii(snap.lang_provider);
    if(auto p=find(locale+"/"+base))return p;
    return find("table/"+base);
}


int RebuildWorldCacheInternal(bool force) {
    std::lock_guard<std::mutex> build_lk(g_build_mtx);
    for (int attempt = 0; attempt < 2; ++attempt) {
        std::vector<ModScanInfo> enabled_mods;
        bool snap_stable = false;
        const uint64_t snap_host_rev = FetchEffectiveModsSnapshot(enabled_mods, &snap_stable);
        if (!snap_stable) {
            LogWarn("SNAPSHOT_UNSTABLE", "Aborted world cache rebuild attempt because effective MOD snapshot was unstable.");
            continue;
        }
        const int32_t snap_lang = QueryActiveGameLang();
        const std::string snap_provider = QueryActiveLangProviderId();

        std::unordered_set<std::string> active_mod_keys;
        active_mod_keys.reserve(enabled_mods.size());
        for (const auto& m : enabled_mods) active_mod_keys.insert(ToLowerAscii(m.id));

        {
            std::lock_guard<std::mutex> reg_lk(g_reg_mtx);
            if (snap_host_rev < g_decl_host_rev || snap_host_rev != QueryEffectiveModsRevision()) continue;
            if (snap_host_rev > g_decl_host_rev) {
                bool changed = false;
                if (!ReloadDeclarativeWorldPatchesLocked(enabled_mods, snap_lang, snap_provider, &changed))
                    return 0;
                g_decl_host_rev = snap_host_rev;
                if (changed) g_registry_rev.fetch_add(1, std::memory_order_release);
            }
            for (const auto& q : g_world_quarantined) {
                // Bootstrap content is immutable. Never publish a stale table after live exclusion.
                if(staging && staging->contributes && staging->contributes(q.first.c_str())){
                    LogWarn("PLAN_RESTART","A staged content owner was quarantined. Restart to restage.");
                    return 0;
                }
                active_mod_keys.erase(q.first);
            }
        }
        std::vector<ModScanInfo> surviving_mods;
        surviving_mods.reserve(enabled_mods.size());
        for (const auto& m : enabled_mods) {
            if (active_mod_keys.count(ToLowerAscii(m.id))) surviving_mods.push_back(m);
        }

        const uint64_t snap_revoked_rev = g_revoked_content_rev.load(std::memory_order_acquire);
        const WorldCacheKey check_key = BuildCacheKey(
            g_registry_rev.load(std::memory_order_acquire), snap_host_rev, snap_lang, snap_provider);

        auto current_pub = LoadPublishedCache();
        if (!force && current_pub && current_pub->key == check_key &&
            CanServeSnapshot(current_pub, snap_lang, snap_provider, snap_revoked_rev, &active_mod_keys)) {
            return 1;
        }
        if (!force && g_last_fail_tick_ms != 0 && g_last_failed_key == check_key) {
            if (GetTickCount64() - g_last_fail_tick_ms < kFailRetryCooldownMs) {
                if (current_pub && !CanServeSnapshot(current_pub, snap_lang, snap_provider, snap_revoked_rev, &active_mod_keys)) {
                    StorePublishedCache(nullptr);
                    LogWarn("CACHE_INVALIDATED", "Cleared incompatible world cache during failure cooldown (C3.1/C3.2).");
                }
                return 0;
            }
        }

        auto is_owner_active = [&](const std::string& mod_id) -> bool {
            return mod_id.empty() || active_mod_keys.count(ToLowerAscii(mod_id)) > 0;
        };

        std::vector<EventPatch> events_copy;
        std::vector<MapPatch> maps_copy;
        std::vector<ScpPatch> scp_copy;
        std::vector<ScenePatch> scene_copy;
        std::unordered_set<std::string> snap_owners;
        WorldCacheKey snap_key{};
        std::string candidate;
        uint64_t build_revoked_rev = 0;
        {
            std::lock_guard<std::mutex> reg_lk(g_reg_mtx);
            if (snap_host_rev != g_decl_host_rev || snap_host_rev != QueryEffectiveModsRevision()) continue;
            snap_key = BuildCacheKey(g_registry_rev.load(std::memory_order_acquire), snap_host_rev, snap_lang, snap_provider);
            if(!staging || (candidate=combinedIds()).empty()){
                LogWarn("PLAN_REJECTED","Content stage missing or duplicate IDs.");return 0;
            }
            build_revoked_rev = g_revoked_content_rev.load(std::memory_order_acquire);
            auto collect = [&](const auto& src, auto& dst) {
                for (const auto& p : src) {
                    if (is_owner_active(p.mod_id)) {
                        dst.push_back(p);
                        if (!p.mod_id.empty()) snap_owners.insert(ToLowerAscii(p.mod_id));
                    }
                }
            };
            collect(g_decl_reg.events, events_copy);
            collect(g_dyn_reg.events, events_copy);
            collect(g_decl_reg.maps, maps_copy);
            collect(g_dyn_reg.maps, maps_copy);
            collect(g_decl_reg.scps, scp_copy);
            collect(g_dyn_reg.scps, scp_copy);
            collect(g_decl_reg.scenes, scene_copy);
            collect(g_dyn_reg.scenes, scene_copy);
        }

        const uint64_t gen = g_cache_gen.fetch_add(1, std::memory_order_acq_rel) + 1;
        const std::string gen_cache_rel = g_session_cache_rel + "gen_" + std::to_string(gen) + "\\";
        std::unordered_map<std::string, std::string> new_vfs;
        MergeReport report{};

        // Localize only the copies participating in this generation.
        std::unordered_map<std::string,Dialogue> labels;
        for(const auto& sp:scp_copy){
            if(sp.dialogue_path.empty()||labels.count(sp.mod_id))continue;
            if(!ReadDialogue(sp,snap_lang,snap_provider,labels[sp.mod_id])){
                LogWarn("WORLD_LABELS","Invalid catalogue for "+sp.mod_id);return 0;
            }
        }
        auto title=[&](const auto& patch,const char* suffix,std::string& text){
            if(!patch.is_declarative)return;
            auto it=labels.find(patch.mod_id);
            if(it==labels.end())return;
            auto key=patch.stable_key.substr(patch.stable_key.find('/')+1)+suffix;
            auto word=it->second.find(key);
            if(word!=it->second.end())text=word->second;
        };
        for(auto& ep:events_copy)title(ep,".title",ep.title);
        for(auto& mp:maps_copy)title(mp,".display_name",mp.display_name);
        MergeEventTbl(surviving_mods, events_copy, gen_cache_rel, snap_lang, snap_provider, new_vfs, report);
        MergeMapInfoTbl(surviving_mods, maps_copy, gen_cache_rel, snap_lang, snap_provider, new_vfs, report);
        MergeScpScripts(surviving_mods, scp_copy, events_copy, gen_cache_rel, snap_lang, snap_provider, new_vfs, report);
        MergeSceneJsons(surviving_mods, scene_copy, gen_cache_rel, snap_lang, snap_provider, new_vfs, report);

        StageOutput output{gen_cache_rel};
        bool valid=report.Ok()&&report.applied==report.requested&&staging->matches_owners();
        for(const auto& kv:new_vfs)if(!FileExistsUtf8(g_exe_dir+kv.second))valid=false;
        if(valid)try{
            output.rules=wall_policy::prepare(surviving_mods,maps_copy);
            valid=staging->emit(StageOutput::add,&output)!=0;
            if(valid&&!output.rules.scenes.empty()){
                valid=output.patched==2;
                if(!valid)LogWarn("POLICY_SCRIPT","Both player scripts are required.");
            }
        }catch(const std::exception& e){
            LogWarn("POLICY_REJECTED",e.what());
            valid=false;
        }
        if(valid)for(const auto& kv:output.routes)
            if(kv.first.rfind("common/",0)==0 && new_vfs.count(kv.first.substr(7)))valid=false;
        if (!valid) {
            g_last_failed_key = snap_key;
            g_last_fail_tick_ms = GetTickCount64();
            DeleteDirectoryRecursiveSafe(Utf8ToWide(g_exe_dir + gen_cache_rel));

            const uint64_t cur_revoked = g_revoked_content_rev.load(std::memory_order_acquire);
            if (current_pub && !CanServeSnapshot(current_pub, snap_lang, snap_provider, cur_revoked, &active_mod_keys)) {
                StorePublishedCache(nullptr);
                LogWarn("CACHE_INVALIDATED", "Cleared incompatible previous world cache after rebuild failure (revoked owner/content or language change).");
            } else {
                char msg[224]{};
                std::snprintf(msg, sizeof(msg),
                              "World cache gen_%llu failed (lang=%d, req=%u, applied=%u, failed=%u); keeping compatible previous generation.",
                              static_cast<unsigned long long>(gen), snap_lang,
                              report.requested, report.applied, report.failed);
                LogWarn("CACHE_ROLLBACK", msg);
            }
            return 0;
        }

        auto next_pub = std::make_shared<PublishedWorldCache>();
        next_pub->key = snap_key;
        next_pub->generation = gen;
        next_pub->language = snap_lang;
        next_pub->lang_provider = snap_provider;
        next_pub->revoked_content_rev = build_revoked_rev;
        next_pub->enabled=active_mod_keys;
        next_pub->content=std::move(output.routes);
        for(const auto& map:maps_copy)next_pub->mapOwners.emplace(ToLowerAscii(map.map_name),ToLowerAscii(map.mod_id));
        next_pub->vfs_map = std::move(new_vfs);
        next_pub->owners = std::move(snap_owners);
        const size_t merged_cnt = next_pub->vfs_map.size();

        // Atomic verify + commit under g_reg_mtx -> g_vfs_lock (C2): zero gap between check and publish.
        bool stale = false;
        {
            std::lock_guard<std::mutex> reg_lk(g_reg_mtx);
            const WorldCacheKey now_key = BuildCacheKey(
                g_registry_rev.load(std::memory_order_acquire),
                QueryEffectiveModsRevision(),
                QueryActiveGameLang(),
                QueryActiveLangProviderId());
            if (now_key != snap_key || g_revoked_content_rev.load(std::memory_order_acquire) != build_revoked_rev) {
                stale = true;
            } else {
                if(!persistRegistry(candidate)){
                    LogWarn("PLAN_IO","Cannot commit IDs. Previous generation retained.");
                    g_last_failed_key=snap_key;g_last_fail_tick_ms=GetTickCount64();
                    DeleteDirectoryRecursiveSafe(Utf8ToWide(g_exe_dir+gen_cache_rel));
                    return 0;
                }
                StorePublishedCache(next_pub);
            }
        }

        if(!stale&&output.patched)LogInfo("POLICY_READY","maps="+std::to_string(output.rules.scenes.size())+
            " scripts="+std::to_string(output.patched)+" generation="+std::to_string(gen));
        if(!stale)LogInfo("PLAN_COMMIT","generation="+std::to_string(gen)+" content="+std::to_string(next_pub->content.size())+" world="+std::to_string(merged_cnt));
        if (stale) {
            LogWarn("BUILD_STALE", "Discarded stale world cache gen_" + std::to_string(gen) +
                    " because registry/host/language changed during build.");
            DeleteDirectoryRecursiveSafe(Utf8ToWide(g_exe_dir + gen_cache_rel));
            continue;
        }

        g_last_fail_tick_ms = 0;
        char msg[240]{};
        std::snprintf(msg, sizeof(msg),
                      "Published runtime world cache gen_%llu (lang=%d, rev=%llu, host_rev=%llu): %zu merged VFS file(s) ready (applied=%u/%u).",
                      static_cast<unsigned long long>(gen), snap_lang,
                      static_cast<unsigned long long>(snap_key.registry_rev),
                      static_cast<unsigned long long>(snap_key.host_rev),
                      merged_cnt, report.applied, report.requested);
        LogInfo("CACHE_OK", msg);
        return 1;
    }

    // Stale retry exhaustion guard (C2.1): never leave an incompatible snapshot published.
    auto leftover = LoadPublishedCache();
    if (leftover) {
        std::vector<ModScanInfo> live_mods;
        bool live_stable = false;
        FetchEffectiveModsSnapshot(live_mods, &live_stable);
        const int32_t live_lang = QueryActiveGameLang();
        const std::string live_provider = QueryActiveLangProviderId();
        const uint64_t live_revoked = g_revoked_content_rev.load(std::memory_order_acquire);
        std::unordered_set<std::string> live_keys;
        if (live_stable) {
            live_keys.reserve(live_mods.size());
            for (const auto& m : live_mods) live_keys.insert(ToLowerAscii(m.id));
        }
        if (!live_stable || !CanServeSnapshot(leftover, live_lang, live_provider, live_revoked, &live_keys)) {
            StorePublishedCache(nullptr);
            LogWarn("CACHE_INVALIDATED", "Cleared incompatible world cache after stale rebuild retries exhausted.");
        }
    }
    return 0;
}

int RebuildWorldCache() {
    return RebuildWorldCacheInternal(true);
}

int WorldVfsResolve(const char* local_path, int mode, char* out_rel_path, size_t out_cap) {
    if (!local_path || !out_rel_path || out_cap == 0) return 0;

    const WorldCacheKey target = BuildCacheKey(
        g_registry_rev.load(std::memory_order_acquire),
        QueryEffectiveModsRevision(),
        QueryActiveGameLang(),
        QueryActiveLangProviderId());

    auto snap = LoadPublishedCache();
    if (!snap || snap->key != target) {
        RebuildWorldCacheInternal(false);
        snap = LoadPublishedCache();
    }
    if (!snap) return 0;

    // Re-read after a potentially blocking rebuild. The initial target may
    // predate both a language switch and the generation we just loaded.
    const auto lang = QueryActiveGameLang();
    const auto provider = QueryActiveLangProviderId();
    if (!CanServeSnapshot(snap, lang, provider,
                          g_revoked_content_rev.load(std::memory_order_acquire), nullptr)) return 0;

    const std::string key = NormalizeRelPath(local_path);
    if(mode!=1)if(auto p=contentFile(*snap,key)){
        if(snap->key.host_rev!=QueryEffectiveModsRevision()||lang!=QueryActiveGameLang()||
           provider!=QueryActiveLangProviderId()||snap->revoked_content_rev!=g_revoked_content_rev.load())return 0;
        return ysx_assets::copy(*p,out_rel_path,out_cap);
    }
    const std::string canon = CanonicalizeLangVfsPath(key);
    auto it = snap->vfs_map.find(key);
    if (it == snap->vfs_map.end() && canon != key) {
        it = snap->vfs_map.find(canon);
    }
    if (it != snap->vfs_map.end() && it->second.size() + 1 <= out_cap) {
        if (snap->key.host_rev != QueryEffectiveModsRevision() ||
            snap->revoked_content_rev != g_revoked_content_rev.load(std::memory_order_acquire) ||
            lang != QueryActiveGameLang()) return 0;
        std::memcpy(out_rel_path, it->second.c_str(), it->second.size() + 1);
        return 1;
    }
    return 0;
}

// ============================================================================
// C ABI Service Implementation ("ysx.world" v1)
// ============================================================================

uint32_t Svc_RegisterEvent(const YsXWorldEventDesc* desc) {
    if (!desc || desc->struct_size < sizeof(YsXWorldEventDesc) || !desc->map_name_utf8 || !desc->main_func_utf8) return 0;
    std::vector<ModScanInfo> enabled_mods;
    bool stable = false;
    const uint64_t host_rev = FetchEffectiveModsSnapshot(enabled_mods, &stable);
    if (!stable) return 0;
    const int32_t active_lang = QueryActiveGameLang();
    const std::string active_provider = QueryActiveLangProviderId();

    uint32_t assigned = 0;
    bool base_unready = false;
    {
        std::lock_guard<std::mutex> lk(g_reg_mtx);
        if (host_rev != QueryEffectiveModsRevision() || host_rev < g_decl_host_rev ||
            active_lang != QueryActiveGameLang() || active_provider != QueryActiveLangProviderId()) return 0;
        if (RefreshBaseEventIdsLocked(enabled_mods, {}, active_lang, active_provider) != BaseScanResult::Ready) {
            base_unready = true;
        } else {
            assigned = g_id_reg.PickEventId("", nullptr);
            if (assigned != 0) {
                g_id_reg.mod_event_ids[assigned] = IdOwner{ToLowerAscii(desc->mod_id ? desc->mod_id : ""), false};
                EventPatch ep{};
                ep.mod_id         = desc->mod_id ? desc->mod_id : "";
                ep.event_id       = assigned;
                ep.group_id       = desc->group_id ? desc->group_id : 1100;
                ep.next_event_id  = desc->next_event_id;
                ep.title          = desc->title_utf8 ? desc->title_utf8 : "";
                ep.map_name       = desc->map_name_utf8;
                ep.main_func      = desc->main_func_utf8;
                ep.end_func       = desc->end_func_utf8 ? desc->end_func_utf8 : "";
                ep.is_declarative = false;
                g_dyn_reg.events.push_back(std::move(ep));
                g_registry_rev.fetch_add(1, std::memory_order_release);
            }
        }
    }
    if (base_unready) {
        LogWarn("BASE_IDS_MISSING", "Rejected dynamic event registration: base EventTable could not be scanned.");
    }
    return assigned;
}

uint32_t Svc_RegisterMap(const YsXWorldMapDesc* desc) {
    if (!desc || desc->struct_size < sizeof(YsXWorldMapDesc) || !desc->map_name_utf8 || !desc->map_name_utf8[0]) return 0;
    std::vector<ModScanInfo> enabled_mods;
    bool stable = false;
    const uint64_t host_rev = FetchEffectiveModsSnapshot(enabled_mods, &stable);
    if (!stable) return 0;
    const int32_t active_lang = QueryActiveGameLang();
    const std::string active_provider = QueryActiveLangProviderId();

    const std::string req_mod = desc->mod_id ? desc->mod_id : "";
    const std::string req_mod_key = ToLowerAscii(req_mod);
    const std::string req_map_name = desc->map_name_utf8;
    const std::string req_minimap = (desc->minimap_name_utf8 && desc->minimap_name_utf8[0]) ? desc->minimap_name_utf8 : (req_map_name + "_minimap");
    const std::string mn_key = ToLowerAscii(req_map_name);
    const std::string mmn_key = ToLowerAscii(req_minimap);

    uint32_t assigned = 0;
    bool base_unready = false;
    std::string conflict_msg;
    {
        std::lock_guard<std::mutex> lk(g_reg_mtx);
        if (host_rev != QueryEffectiveModsRevision() || host_rev < g_decl_host_rev ||
            active_lang != QueryActiveGameLang() || active_provider != QueryActiveLangProviderId()) return 0;
        auto it_mn = g_id_reg.mod_map_names.find(mn_key);
        auto it_mmn = g_id_reg.mod_minimap_names.find(mmn_key);
        if (it_mn != g_id_reg.mod_map_names.end()) {
            conflict_msg = "Rejected dynamic map registration from mod '" + req_mod + "': map_name '" + req_map_name +
                           "' is already claimed by mod '" + it_mn->second.mod_id + "'.";
        } else if (it_mmn != g_id_reg.mod_minimap_names.end()) {
            conflict_msg = "Rejected dynamic map registration from mod '" + req_mod + "': minimap_name '" + req_minimap +
                           "' is already claimed by mod '" + it_mmn->second.mod_id + "'.";
        } else if (RefreshBaseAreaIdsLocked(enabled_mods, {}, active_lang, active_provider) != BaseScanResult::Ready) {
            base_unready = true;
        } else {
            assigned = g_id_reg.PickAreaId("", nullptr);
            if (assigned != 0) {
                g_id_reg.mod_area_ids[assigned] = IdOwner{req_mod_key, false};
                g_id_reg.mod_map_names[mn_key] = IdOwner{req_mod_key, false};
                g_id_reg.mod_minimap_names[mmn_key] = IdOwner{req_mod_key, false};
                MapPatch mp{};
                mp.mod_id         = req_mod;
                mp.area_id        = assigned;
                mp.map_name       = req_map_name;
                mp.display_name   = desc->display_name_utf8 ? desc->display_name_utf8 : mp.map_name;
                mp.template_map   = (desc->template_map_utf8 && desc->template_map_utf8[0]) ? desc->template_map_utf8 : "mp_m1230";
                mp.minimap_name   = req_minimap;
                mp.is_declarative = false;
                g_dyn_reg.maps.push_back(std::move(mp));
                g_registry_rev.fetch_add(1, std::memory_order_release);
            }
        }
    }
    if (!conflict_msg.empty()) {
        LogWarn("MAP_NAME_CONFLICT", conflict_msg);
    } else if (base_unready) {
        LogWarn("BASE_IDS_MISSING", "Rejected dynamic map registration: base MapAreaTable could not be scanned.");
    }
    return assigned;
}

int Svc_RegisterScpPatch(const YsXWorldScpPatchDesc* desc) {
    if (!desc || desc->struct_size < sizeof(YsXWorldScpPatchDesc) ||
        !desc->target_script_utf8 || !desc->scpp_abs_path_utf8) return 0;
    std::lock_guard<std::mutex> lk(g_reg_mtx);
    ScpPatch sp{};
    sp.mod_id         = desc->mod_id ? desc->mod_id : "";
    sp.target_script  = desc->target_script_utf8;
    sp.scpp_abs_path  = desc->scpp_abs_path_utf8;
    sp.is_declarative = false;
    g_dyn_reg.scps.push_back(std::move(sp));
    g_registry_rev.fetch_add(1, std::memory_order_release);
    return 1;
}

int Svc_RegisterScenePatch(const YsXWorldScenePatchDesc* desc) {
    if (!desc || desc->struct_size < sizeof(YsXWorldScenePatchDesc) || !desc->target_scene_utf8) return 0;
    std::lock_guard<std::mutex> lk(g_reg_mtx);
    ScenePatch scp{};
    scp.mod_id                 = desc->mod_id ? desc->mod_id : "";
    scp.target_scene           = desc->target_scene_utf8;
    scp.disable_actors         = desc->disable_actors_csv_utf8 ? SplitCsv(desc->disable_actors_csv_utf8) : std::vector<std::string>{};
    scp.append_actors_abs_path = desc->append_actors_abs_utf8 ? desc->append_actors_abs_utf8 : "";
    scp.is_declarative         = false;
    g_dyn_reg.scenes.push_back(std::move(scp));
    g_registry_rev.fetch_add(1, std::memory_order_release);
    return 1;
}

void Svc_UnregisterByMod(const char* mod_id) {
    if (!mod_id || !mod_id[0]) return;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(g_reg_mtx);
        auto erase_mod = [&](auto& vec) {
            const size_t before = vec.size();
            vec.erase(std::remove_if(vec.begin(), vec.end(),
                                     [mod_id](const auto& item) { return _stricmp(item.mod_id.c_str(), mod_id) == 0; }),
                      vec.end());
            if (vec.size() != before) changed = true;
        };
        erase_mod(g_decl_reg.events);
        erase_mod(g_decl_reg.maps);
        erase_mod(g_decl_reg.scps);
        erase_mod(g_decl_reg.scenes);
        erase_mod(g_dyn_reg.events);
        erase_mod(g_dyn_reg.maps);
        erase_mod(g_dyn_reg.scps);
        erase_mod(g_dyn_reg.scenes);
        g_id_reg.ReleaseByMod(mod_id, false);
        if (changed) {
            g_revoked_content_rev.fetch_add(1, std::memory_order_release);
            g_registry_rev.fetch_add(1, std::memory_order_release);
        }
    }
}

const YsXSaveServiceV1* saveService(){
    if(!g_api||!g_api->get_service)return nullptr;
    auto svc=static_cast<const YsXSaveServiceV1*>(g_api->get_service("ysx.save",1,nullptr));
    return svc&&svc->size>=offsetof(YsXSaveServiceV1,set)+sizeof(svc->set)&&svc->get&&svc->set?svc:nullptr;
}
int Svc_GetModFlag(const char* owner,const char* key,int* value){
    if(!value)return 0;
    *value=0;auto svc=saveService();int64_t v=0;
    if(!svc||!IsValidVarToken(key)||!svc->get(owner,("flag."+std::string(key)).c_str(),&v))return 0;
    *value=v!=0;return 1;
}
int Svc_SetModFlag(const char* owner,const char* key,int value){
    auto svc=saveService();
    return svc&&IsValidVarToken(key)&&svc->set(owner,("flag."+std::string(key)).c_str(),value!=0);
}
int Svc_GetModVar(const char* owner,const char* key,int64_t* value){
    if(!value)return 0;
    *value=0;auto svc=saveService();
    return svc&&IsValidVarToken(key)&&svc->get(owner,("var."+std::string(key)).c_str(),value);
}
int Svc_SetModVar(const char* owner,const char* key,int64_t value){
    auto svc=saveService();
    return svc&&IsValidVarToken(key)&&svc->set(owner,("var."+std::string(key)).c_str(),value);
}

std::shared_ptr<const PublishedWorldCache> currentRegistration(){
    auto snap=LoadPublishedCache();
    if(!CanServeSnapshot(snap,QueryActiveGameLang(),QueryActiveLangProviderId(),g_revoked_content_rev.load(),nullptr)){
        if(!RebuildWorldCacheInternal(false))return {};
        snap=LoadPublishedCache();
    }
    return CanServeSnapshot(snap,QueryActiveGameLang(),QueryActiveLangProviderId(),g_revoked_content_rev.load(),nullptr)?snap:nullptr;
}
int mapReady(const char* owner,const char* map){
    if(!map||!owner)return 0;
    auto snap=currentRegistration();if(!snap)return 0;
    auto it=snap->mapOwners.find(ToLowerAscii(map));
    return it!=snap->mapOwners.end()&&it->second==ToLowerAscii(owner);
}
int contentReady(const char* owner){
    auto snap=currentRegistration();
    return owner&&snap&&snap->enabled.count(ToLowerAscii(owner))?1:0;
}
uint64_t regGeneration(){
    auto snap=LoadPublishedCache();
    return snap?snap->generation:0;
}
void visitRegEntries(YsXRegEntryVisitor visitor,void* ctx){
    if(!visitor)return;
    std::lock_guard<std::mutex> lk(g_reg_mtx);
    ysx_ids::Registry reg;
    if(staging&&staging->assignments){
        std::string txt="[content]\n";
        txt+=staging->assignments();
        txt+="[event]\n[area]\n# end\n";
        reg.decode("# ysx registry v1\n"+txt);
    }
    for(const auto& kv:reg.content){
        auto slash=kv.first.find('/');
        std::string owner=slash!=std::string::npos?kv.first.substr(0,slash):"";
        auto val=std::to_string(kv.second);
        visitor("content",kv.first.c_str(),val.c_str(),owner.c_str(),ctx);
    }
    for(const auto& kv:g_id_reg.stable_event_assignments){
        auto slash=kv.first.find('/');
        std::string owner=slash!=std::string::npos?kv.first.substr(0,slash):"";
        auto val=std::to_string(kv.second);
        visitor("event",kv.first.c_str(),val.c_str(),owner.c_str(),ctx);
    }
    for(const auto& kv:g_id_reg.stable_area_assignments){
        auto slash=kv.first.find('/');
        std::string owner=slash!=std::string::npos?kv.first.substr(0,slash):"";
        auto val=std::to_string(kv.second);
        visitor("area",kv.first.c_str(),val.c_str(),owner.c_str(),ctx);
    }
    for(const auto& kv:g_id_reg.mod_map_names){
        visitor("map",kv.first.c_str(),kv.second.mod_id.c_str(),kv.second.mod_id.c_str(),ctx);
    }
    std::set<std::string> emittedQ;
    if(staging&&staging->size>=offsetof(YsXContentStageV1,visit_quarantined)+sizeof(staging->visit_quarantined)&&staging->visit_quarantined){
        struct Ctx{YsXRegEntryVisitor fn;void* user;std::set<std::string>* seen;} qctx{visitor,ctx,&emittedQ};
        staging->visit_quarantined([](const char* mod,const char* st,const char* reason,void* p){
            auto& c=*static_cast<Ctx*>(p);
            if(!mod)return;
            std::string k=ToLowerAscii(mod);
            if(!c.seen->insert(k).second)return;
            std::string val=std::string(st?st:"content")+": "+(reason?reason:"");
            c.fn("quarantined",mod,val.c_str(),mod,c.user);
        },&qctx);
    }
    for(const auto& kv:g_world_quarantined){
        if(!emittedQ.insert(kv.first).second)continue;
        std::string val=kv.second.first+": "+kv.second.second;
        visitor("quarantined",kv.first.c_str(),val.c_str(),kv.first.c_str(),ctx);
    }
}
const YsXRegistrationV1 registration{sizeof(registration),1,mapReady,contentReady,regGeneration,visitRegEntries};
const YsXWorldServiceV1 g_world_service = {
    sizeof(YsXWorldServiceV1),
    YSX_WORLD_SERVICE_VERSION,
    &Svc_RegisterEvent,
    &Svc_RegisterMap,
    &Svc_RegisterScpPatch,
    &Svc_RegisterScenePatch,
    &RebuildWorldCache,
    &Svc_UnregisterByMod,
    &Svc_GetModFlag,
    &Svc_SetModFlag,
    &Svc_GetModVar,
    &Svc_SetModVar,
};

} // namespace

extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api) {
    if (!api || api->struct_size < offsetof(YsXModHostAPI, enumerate_effective_mods)
                                   + sizeof(api->enumerate_effective_mods)) return 0;
    g_api = api;
    g_exe_dir = api->exe_dir ? api->exe_dir : "";

    if (api->api_version < 10u ||
        (api->api_version >= 11u && !YsXHasDiscoveryHost(api)) ||
        !api->register_service || !api->register_vfs_resolver || !api->enumerate_effective_mods) {
        LogWarn("OLD_HOST", "Core World requires Host API >= v10 (Service Registry + Effective Mod Enumeration).");
        return 0;
    }

    staging=api->get_service?static_cast<const YsXContentStageV1*>(api->get_service("ysx.content.stage",1,nullptr)):nullptr;
    if(!staging||staging->size<offsetof(YsXContentStageV1,contributes)+sizeof(staging->contributes)||!staging->contributes||!staging->finalize||!staging->finish||!staging->lookup||!staging->assignments||!staging->emit||!staging->matches_owners){
        LogWarn("PLAN_STAGE","Missing content_core stage.");return 0;
    }
    const uint32_t caps = (api->api_version >= 6u && api->get_host_cap_flags) ? api->get_host_cap_flags() : api->host_cap_flags;
    if ((caps & YSX_HOST_CAP_VFS) == 0u) {
        LogWarn("NO_VFS", "Core World requires host VFS hook capability; reporting FAILED.");
        if (api->report_status) api->report_status(api->mod_id, YSX_MOD_STATUS_FAILED, "VFS hook unavailable");
        return 0;
    }

    if (!api->initial_enabled) {
        LogInfo("INIT_SKIP", "Core World is disabled in mods.cfg; skipping initialization.");
        return 1;
    }

    // Per-session cache namespace with exclusive session.lock + startup cleanup of stale prior sessions (C4).
    const std::string session_dir_name = "s_" + std::to_string(GetCurrentProcessId()) +
                                         "_" + std::to_string(GetTickCount64());
    g_session_cache_rel = g_cache_rel_root + session_dir_name + "\\";
    AcquireSessionLock(g_exe_dir + g_session_cache_rel);
    if (g_session_lock_handle == INVALID_HANDLE_VALUE) {
        LogWarn("SESSION_LOCK_FAIL", "Cannot secure a private world cache directory.");
        return 0;
    }
    CleanupHistoricalCachesOnStartup(Utf8ToWide(session_dir_name));

    std::vector<ModScanInfo> enabled_mods;
    bool snap_stable = false;
    const uint64_t snap_host_rev = FetchEffectiveModsSnapshot(enabled_mods, &snap_stable);
    if (!snap_stable) {
        CloseHandle(g_session_lock_handle);
        g_session_lock_handle = INVALID_HANDLE_VALUE;
        LogWarn("SNAPSHOT_UNSTABLE", "Cannot initialize from an inconsistent host snapshot.");
        return 0;
    }
    const int32_t active_lang = QueryActiveGameLang();
    const std::string active_provider = QueryActiveLangProviderId();

    {
        std::lock_guard<std::mutex> lk(g_reg_mtx);
        if(!prepareRegistry()){
            LogWarn("PLAN_READ","Cannot verify registration.ini");
            CloseHandle(g_session_lock_handle);g_session_lock_handle=INVALID_HANDLE_VALUE;
            return 0;
        }
        bool dummy = false;
        if (!ReloadDeclarativeWorldPatchesLocked(enabled_mods, active_lang, active_provider, &dummy)) {
            CloseHandle(g_session_lock_handle);
            g_session_lock_handle = INVALID_HANDLE_VALUE;
            return 0;
        }
        if (snap_stable) g_decl_host_rev = snap_host_rev;
    }


    // Resolve world exclusions before emitting any content tables or routes.
    std::vector<const char*> excluded;
    for(const auto& q:g_world_quarantined)excluded.push_back(q.first.c_str());
    if(!staging->finalize(excluded.data(),excluded.size())){
        CloseHandle(g_session_lock_handle);g_session_lock_handle=INVALID_HANDLE_VALUE;return 0;
    }
    struct FinishStage {
        bool commit=false;
        ~FinishStage(){staging->finish(commit?1:0);}
    } transaction;
    {
        std::lock_guard<std::mutex> lk(g_reg_mtx);
        bool changed=false;
        if(snap_host_rev!=QueryEffectiveModsRevision() ||
           !ReloadDeclarativeWorldPatchesLocked(enabled_mods,active_lang,active_provider,&changed)){
            CloseHandle(g_session_lock_handle);g_session_lock_handle=INVALID_HANDLE_VALUE;return 0;
        }
    }

    if (!api->register_service(api->mod_id, YSX_WORLD_SERVICE_NAME, YSX_WORLD_SERVICE_VERSION, &g_world_service)) {
        CloseHandle(g_session_lock_handle);
        g_session_lock_handle = INVALID_HANDLE_VALUE;
        LogWarn("SVC_FAIL", "Failed to register ysx.world v2 service.");
        return 0;
    }

    if (api->api_version >= 11u &&
        api->struct_size >= offsetof(YsXModHostAPI, register_effective_mods_changed_callback) + sizeof(api->register_effective_mods_changed_callback) &&
        api->register_effective_mods_changed_callback) {
        api->register_effective_mods_changed_callback(api->mod_id, &OnEffectiveModsChanged);
    }

    if(!api->register_service(api->mod_id,"ysx.registration",1,&registration)){
        api->unregister_services_by_mod(api->mod_id);
        if(api->register_effective_mods_changed_callback)api->register_effective_mods_changed_callback(api->mod_id,nullptr);
        CloseHandle(g_session_lock_handle);g_session_lock_handle=INVALID_HANDLE_VALUE;return 0;
    }
    api->register_vfs_resolver(api->mod_id, &WorldVfsResolve);
    transaction.commit=true;
    LogInfo("INIT_OK", "Core World service (ysx.world v2, unified publication) active: auto-ID + namespace checks + MOD-scoped var store.");
    return 1;
}

extern "C" __declspec(dllexport) void YsXMod_Shutdown(void) {
    if (g_api) {
        if (g_api->api_version >= 11u &&
            g_api->struct_size >= offsetof(YsXModHostAPI, register_effective_mods_changed_callback) + sizeof(g_api->register_effective_mods_changed_callback) &&
            g_api->register_effective_mods_changed_callback) {
            g_api->register_effective_mods_changed_callback(g_api->mod_id, nullptr);
        }
        if (g_api->register_vfs_resolver) g_api->register_vfs_resolver(g_api->mod_id, nullptr);
        if (g_api->api_version >= 9u && g_api->unregister_services_by_mod) {
            g_api->unregister_services_by_mod(g_api->mod_id);
        }
    }
    if (g_session_lock_handle != INVALID_HANDLE_VALUE) {
        CloseHandle(g_session_lock_handle);
        g_session_lock_handle = INVALID_HANDLE_VALUE;
    }
}
