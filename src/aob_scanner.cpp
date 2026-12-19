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

void WriteLogLine(const char* level, const char* module, const char* code,
                  const std::string& msg) {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    std::error_code ec;
    std::filesystem::create_directories("YsX PN Mod\\logs", ec);

    std::ofstream ofs(kLogPath, std::ios::app | std::ios::binary);
    if (!ofs.is_open()) {
        return;
    }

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

} // namespace chs_mod
