#include "chs_mod_core.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

namespace chs_mod {

namespace {

std::mutex g_log_mutex;
std::string g_cached_exe_dir;
std::mutex g_exe_dir_mutex;

void WriteLogLine(const char* level, const char* module, const char* code,
                  const std::string& msg) {
    const std::string exe_dir = GetExeDir();
    const std::string log_dir = exe_dir + "YsX PN Mod\\logs";
    const std::string log_path = exe_dir + kLogPath;

    std::lock_guard<std::mutex> lock(g_log_mutex);
    static bool s_log_initialized = false;
    if (!s_log_initialized) {
        std::error_code ec;
        std::filesystem::create_directories(log_dir, ec);
    }

    const auto open_mode = s_log_initialized
        ? (std::ios::app | std::ios::binary)
        : (std::ios::trunc | std::ios::binary);
    std::ofstream ofs(log_path, open_mode);
    if (!ofs.is_open()) {
        return;
    }
    s_log_initialized = true;

    SYSTEMTIME st{};
    GetLocalTime(&st);

    char header[160]{};
    std::snprintf(header, sizeof(header),
                  "[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%s] [%s] [%s] ",
                  st.wYear, st.wMonth, st.wDay,
                  st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                  level, module, code);
    ofs << header << msg << "\r\n";
}

bool ParseIdaPattern(const char* pattern, std::vector<int>& out_bytes) {
    out_bytes.clear();
    if (!pattern) {
        return false;
    }

    std::istringstream iss(pattern);
    std::string token;
    while (iss >> token) {
        if (token == "?" || token == "??") {
            out_bytes.push_back(-1);
        } else {
            char* end_ptr = nullptr;
            long val = std::strtol(token.c_str(), &end_ptr, 16);
            if (end_ptr == token.c_str() || val < 0 || val > 0xFF) {
                return false;
            }
            out_bytes.push_back(static_cast<int>(val));
        }
    }
    return !out_bytes.empty();
}

bool FindTextSection(HMODULE module, uintptr_t& out_start, size_t& out_size) {
    if (!module) {
        return false;
    }
    auto base = reinterpret_cast<uintptr_t>(module);
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
        return false;
    }
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) {
        return false;
    }

    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        if (std::strncmp(reinterpret_cast<const char*>(sec[i].Name), ".text", 5) == 0) {
            out_start = base + sec[i].VirtualAddress;
            out_size = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
            return true;
        }
    }
    return false;
}

} // namespace

void LogInfo(const char* module, const char* code, const std::string& msg) {
    WriteLogLine("INFO", module, code, msg);
}

void LogWarn(const char* module, const char* code, const std::string& msg) {
    WriteLogLine("WARN", module, code, msg);
}

void LogError(const char* module, const char* code, const std::string& msg, bool popup) {
    WriteLogLine("ERROR", module, code, msg);
    if (popup) {
        std::string text = "[" + std::string(module) + " / " + std::string(code) + "]\n" + msg +
                           "\n\nLog: " + kLogPath;
        MessageBoxA(nullptr, text.c_str(), "Ys X Proud Nordics CHS Mod", MB_OK | MB_ICONWARNING);
    }
}

AobResult ScanTextSection(const char* pattern_name, const char* ida_pattern) {
    AobResult result{};

    std::vector<int> pat;
    if (!ParseIdaPattern(ida_pattern, pat)) {
        LogError("AOB", "E201", std::string("Invalid pattern syntax for ") + pattern_name);
        return result;
    }

    uintptr_t start = 0;
    size_t size = 0;
    if (!FindTextSection(GetModuleHandleW(nullptr), start, size) || size < pat.size()) {
        LogError("AOB", "E202", std::string("Failed to locate .text section for ") + pattern_name);
        return result;
    }

    const auto* data = reinterpret_cast<const uint8_t*>(start);
    const size_t limit = size - pat.size();
    const size_t pat_len = pat.size();

    uintptr_t first_hit = 0;
    size_t hits = 0;

    for (size_t i = 0; i <= limit; ++i) {
        bool matched = true;
        for (size_t j = 0; j < pat_len; ++j) {
            if (pat[j] != -1 && data[i + j] != static_cast<uint8_t>(pat[j])) {
                matched = false;
                break;
            }
        }
        if (matched) {
            if (hits == 0) {
                first_hit = start + i;
            }
            ++hits;
            if (hits > 1) {
                break; // 仅需确认不唯一，提前退出
            }
        }
    }

    result.match_count = hits;
    if (hits == 1) {
        result.address = first_hit;
        char buf[128]{};
        std::snprintf(buf, sizeof(buf), "%s matched uniquely at 0x%llX",
                      pattern_name, static_cast<unsigned long long>(first_hit));
        LogInfo("AOB", "OK", buf);
    } else if (hits == 0) {
        LogWarn("AOB", "E203", std::string(pattern_name) + " matched 0 times; hook skipped.");
    } else {
        LogWarn("AOB", "E204", std::string(pattern_name) + " matched multiple times (>1); hook skipped.");
    }

    return result;
}

std::string GetExeDir() {
    std::lock_guard<std::mutex> lock(g_exe_dir_mutex);
    if (!g_cached_exe_dir.empty()) {
        return g_cached_exe_dir;
    }
    char buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        for (int i = static_cast<int>(n) - 1; i >= 0; --i) {
            if (buf[i] == '\\' || buf[i] == '/') {
                buf[i + 1] = '\0';
                break;
            }
        }
        g_cached_exe_dir = buf;
    }
    return g_cached_exe_dir;
}

bool PatchIatEntry(void* module_handle, const char* target_dll, const char* func_name,
                   void* hook_fn, void** out_orig) {
    if (!module_handle || !target_dll || !func_name || !hook_fn) return false;
    auto base = reinterpret_cast<uintptr_t>(module_handle);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

    const auto& imp_dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!imp_dir.VirtualAddress || !imp_dir.Size) return false;

    auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + imp_dir.VirtualAddress);
    for (; imp->Name; ++imp) {
        const char* dll_name = reinterpret_cast<const char*>(base + imp->Name);
        if (_stricmp(dll_name, target_dll) != 0) continue;

        if (!imp->OriginalFirstThunk) continue;
        auto* orig_thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk);
        auto* iat_thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);

        for (; orig_thunk->u1.AddressOfData; ++orig_thunk, ++iat_thunk) {
            if (IMAGE_SNAP_BY_ORDINAL(orig_thunk->u1.Ordinal)) continue;
            auto* by_name = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + orig_thunk->u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<const char*>(by_name->Name), func_name) != 0) continue;

            DWORD old_prot = 0;
            void** slot = reinterpret_cast<void**>(&iat_thunk->u1.Function);
            if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_prot)) return false;
            if (out_orig) *out_orig = *slot;
            *slot = hook_fn;
            DWORD dummy = 0;
            VirtualProtect(slot, sizeof(void*), old_prot, &dummy);
            return true;
        }
    }
    return false;
}

} // namespace chs_mod
