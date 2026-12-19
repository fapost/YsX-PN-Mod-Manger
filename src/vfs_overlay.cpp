#include "chs_mod_core.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_set>

namespace chs_mod {

namespace {

using CreateFileW_Fn = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using CreateFileA_Fn = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using Fopen_Fn       = FILE*(__cdecl*)(const char*, const char*);
using Wfopen_Fn      = FILE*(__cdecl*)(const wchar_t*, const wchar_t*);
using FopenS_Fn      = errno_t(__cdecl*)(FILE**, const char*, const char*);
using Fsopen_Fn      = FILE*(__cdecl*)(const char*, const char*, int);
using Wfsopen_Fn     = FILE*(__cdecl*)(const wchar_t*, const wchar_t*, int);

CreateFileW_Fn g_orig_CreateFileW = nullptr;
CreateFileA_Fn g_orig_CreateFileA = nullptr;
Fopen_Fn       g_orig_fopen       = nullptr;
Wfopen_Fn      g_orig_wfopen      = nullptr;
FopenS_Fn      g_orig_fopen_s     = nullptr;
Fsopen_Fn      g_orig_fsopen      = nullptr;
Wfsopen_Fn     g_orig_wfsopen     = nullptr;

// Separate originals for MSVCP140.dll IAT (catches all std::ifstream / _Fiopen calls)
Fsopen_Fn      g_msvcp_orig_fsopen  = nullptr;
Wfsopen_Fn     g_msvcp_orig_wfsopen = nullptr;

bool g_ok_cfw = false, g_ok_cfa = false;
bool g_ok_fopen = false, g_ok_wfopen = false;
bool g_ok_fopen_s = false, g_ok_wfsopen = false;
bool g_ok_msvcp_fs = false, g_ok_msvcp_wfs = false;
bool g_installed = false;

std::atomic<int> g_sample_count{0};
std::atomic<long> g_cnt_cfw{0}, g_cnt_cfa{0};
std::atomic<long> g_cnt_fopen{0}, g_cnt_wfopen{0};
std::atomic<long> g_cnt_fopen_s{0}, g_cnt_wfsopen{0};
std::atomic<long> g_cnt_msvcp{0};

std::mutex g_seen_mutex;
std::unordered_set<std::string> g_seen_paths;

std::string WideToUtf8(const wchar_t* ws) {
    if (!ws || !*ws) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) return {};
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

constexpr int kMaxVfsSamples = 50;

inline bool NeedMoreSamples() {
    return g_sample_count.load(std::memory_order_relaxed) < kMaxVfsSamples;
}

void RecordCall(const char* api, const std::string& utf8_path) {
    if (!NeedMoreSamples() || utf8_path.empty()) return;
    std::lock_guard<std::mutex> lock(g_seen_mutex);
    if (g_sample_count.load(std::memory_order_relaxed) >= kMaxVfsSamples) return;
    const std::string key = std::string(api) + ":" + utf8_path;
    if (g_seen_paths.insert(key).second) {
        g_sample_count.fetch_add(1, std::memory_order_relaxed);
        LogInfo("VFS", api, utf8_path);
    }
}

HANDLE WINAPI Hook_CreateFileW(LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                               LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition,
                               DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) {
    g_cnt_cfw.fetch_add(1, std::memory_order_relaxed);
    if (lpFileName && NeedMoreSamples()) RecordCall("CFW", WideToUtf8(lpFileName));
    return g_orig_CreateFileW(lpFileName, dwDesiredAccess, dwShareMode, lpSecurityAttributes,
                              dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
}

HANDLE WINAPI Hook_CreateFileA(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                               LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition,
                               DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) {
    g_cnt_cfa.fetch_add(1, std::memory_order_relaxed);
    if (lpFileName && NeedMoreSamples()) RecordCall("CFA", lpFileName);
    return g_orig_CreateFileA(lpFileName, dwDesiredAccess, dwShareMode, lpSecurityAttributes,
                              dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
}

FILE* __cdecl Hook_fopen(const char* filename, const char* mode) {
    g_cnt_fopen.fetch_add(1, std::memory_order_relaxed);
    if (filename && NeedMoreSamples()) RecordCall("FOPEN", filename);
    return g_orig_fopen(filename, mode);
}

FILE* __cdecl Hook_wfopen(const wchar_t* filename, const wchar_t* mode) {
    g_cnt_wfopen.fetch_add(1, std::memory_order_relaxed);
    if (filename && NeedMoreSamples()) RecordCall("WFOPEN", WideToUtf8(filename));
    return g_orig_wfopen(filename, mode);
}

errno_t __cdecl Hook_fopen_s(FILE** stream, const char* filename, const char* mode) {
    g_cnt_fopen_s.fetch_add(1, std::memory_order_relaxed);
    if (filename && NeedMoreSamples()) RecordCall("FOPEN_S", filename);
    return g_orig_fopen_s(stream, filename, mode);
}

FILE* __cdecl Hook_wfsopen(const wchar_t* filename, const wchar_t* mode, int shflag) {
    g_cnt_wfsopen.fetch_add(1, std::memory_order_relaxed);
    if (filename && NeedMoreSamples()) RecordCall("WFSOPEN", WideToUtf8(filename));
    return g_orig_wfsopen(filename, mode, shflag);
}

FILE* __cdecl Hook_Msvcp_fsopen(const char* filename, const char* mode, int shflag) {
    g_cnt_msvcp.fetch_add(1, std::memory_order_relaxed);
    if (filename && NeedMoreSamples()) RecordCall("MSVCP_FSOPEN", filename);
    return g_msvcp_orig_fsopen(filename, mode, shflag);
}

FILE* __cdecl Hook_Msvcp_wfsopen(const wchar_t* filename, const wchar_t* mode, int shflag) {
    g_cnt_msvcp.fetch_add(1, std::memory_order_relaxed);
    if (filename && NeedMoreSamples()) RecordCall("MSVCP_WFSOPEN", WideToUtf8(filename));
    return g_msvcp_orig_wfsopen(filename, mode, shflag);
}

} // namespace

bool InstallVfsLogger() {
    if (g_installed) return true;
    g_installed = true;

    HMODULE exe = GetModuleHandleW(nullptr);
    g_ok_cfw = PatchIatEntry(exe, "KERNEL32.dll", "CreateFileW",
                             reinterpret_cast<void*>(&Hook_CreateFileW),
                             reinterpret_cast<void**>(&g_orig_CreateFileW));
    g_ok_cfa = PatchIatEntry(exe, "KERNEL32.dll", "CreateFileA",
                             reinterpret_cast<void*>(&Hook_CreateFileA),
                             reinterpret_cast<void**>(&g_orig_CreateFileA));

    const char* ucrt = "api-ms-win-crt-stdio-l1-1-0.dll";
    g_ok_fopen = PatchIatEntry(exe, ucrt, "fopen",
                               reinterpret_cast<void*>(&Hook_fopen),
                               reinterpret_cast<void**>(&g_orig_fopen));
    g_ok_wfopen = PatchIatEntry(exe, ucrt, "_wfopen",
                                reinterpret_cast<void*>(&Hook_wfopen),
                                reinterpret_cast<void**>(&g_orig_wfopen));
    g_ok_fopen_s = PatchIatEntry(exe, ucrt, "fopen_s",
                                 reinterpret_cast<void*>(&Hook_fopen_s),
                                 reinterpret_cast<void**>(&g_orig_fopen_s));
    g_ok_wfsopen = PatchIatEntry(exe, ucrt, "_wfsopen",
                                 reinterpret_cast<void*>(&Hook_wfsopen),
                                 reinterpret_cast<void**>(&g_orig_wfsopen));

    // Hook MSVCP140.dll's own stdio IAT to catch every std::ifstream / _Fiopen call in the process
    HMODULE msvcp = GetModuleHandleW(L"MSVCP140.dll");
    if (msvcp) {
        g_ok_msvcp_fs = PatchIatEntry(msvcp, ucrt, "_fsopen",
                                      reinterpret_cast<void*>(&Hook_Msvcp_fsopen),
                                      reinterpret_cast<void**>(&g_msvcp_orig_fsopen));
        g_ok_msvcp_wfs = PatchIatEntry(msvcp, ucrt, "_wfsopen",
                                       reinterpret_cast<void*>(&Hook_Msvcp_wfsopen),
                                       reinterpret_cast<void**>(&g_msvcp_orig_wfsopen));
    }

    return g_ok_cfw || g_ok_cfa || g_ok_fopen || g_ok_wfopen ||
           g_ok_fopen_s || g_ok_wfsopen || g_ok_msvcp_fs || g_ok_msvcp_wfs;
}

void ReportVfsStatus() {
    char buf[256]{};
    std::snprintf(buf, sizeof(buf),
                  "IAT: CFW=%d CFA=%d fopen=%d _wfopen=%d fopen_s=%d _wfsopen=%d msvcp(_fs=%d,_wfs=%d) | calls: %ld,%ld,%ld,%ld,%ld,%ld,msvcp=%ld",
                  g_ok_cfw, g_ok_cfa, g_ok_fopen, g_ok_wfopen, g_ok_fopen_s, g_ok_wfsopen,
                  g_ok_msvcp_fs, g_ok_msvcp_wfs,
                  g_cnt_cfw.load(), g_cnt_cfa.load(), g_cnt_fopen.load(),
                  g_cnt_wfopen.load(), g_cnt_fopen_s.load(), g_cnt_wfsopen.load(),
                  g_cnt_msvcp.load());
    LogInfo("VFS", "STATUS", buf);
}

} // namespace chs_mod
