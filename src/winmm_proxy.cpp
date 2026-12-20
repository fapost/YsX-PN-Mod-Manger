#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ysx_core_abi.h"

#include <windows.h>
#include <mmsystem.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

namespace {

enum class BootstrapState : int {
    Waiting      = 0,
    LoadingCore  = 1,
    Initializing = 2,
    Ready        = 3,
    Failed       = 4,
    TimedOut     = 5
};

HMODULE g_real_winmm = nullptr;
HMODULE g_core_mgr_module = nullptr; // Resident for process lifetime; never FreeLibrary while game is running

using GetStartupInfoW_Fn = VOID(WINAPI*)(LPSTARTUPINFOW);
GetStartupInfoW_Fn g_orig_GetStartupInfoW = nullptr;
std::once_flag g_bootstrap_once;
std::atomic<int> g_boot_state{static_cast<int>(BootstrapState::Waiting)};
std::atomic<bool> g_iat_installed{false};

HMODULE EnsureRealWinmm() {
    if (g_real_winmm) {
        return g_real_winmm;
    }
    wchar_t sys_dir[MAX_PATH]{};
    UINT len = GetSystemDirectoryW(sys_dir, MAX_PATH);
    if (len == 0 || len >= MAX_PATH - 16) {
        return nullptr;
    }
    std::wstring path = std::wstring(sys_dir) + L"\\winmm.dll";
    g_real_winmm = LoadLibraryW(path.c_str());
    return g_real_winmm;
}

FARPROC ResolveWinmm(const char* name) {
    HMODULE mod = EnsureRealWinmm();
    return mod ? GetProcAddress(mod, name) : nullptr;
}

std::wstring GetExeDirWide() {
    wchar_t buf[MAX_PATH * 2]{};
    DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])));
    if (n == 0) return L"";
    std::wstring path(buf, n);
    size_t slash = path.find_last_of(L"\\/");
    return (slash != std::wstring::npos) ? path.substr(0, slash + 1) : L"";
}

std::mutex g_boot_log_mtx;
std::once_flag g_boot_log_trunc_once;

void AppendBootstrapLog(const char* level, const char* code, const char* msg) {
    const std::wstring dir = GetExeDirWide();
    if (dir.empty()) return;
    CreateDirectoryW((dir + L"YsX PN Mod").c_str(), nullptr);
    CreateDirectoryW((dir + L"YsX PN Mod\\logs").c_str(), nullptr);
    const std::wstring log_path = dir + L"YsX PN Mod\\logs\\bootstrap.log";

    std::lock_guard<std::mutex> lk(g_boot_log_mtx);
    bool first_open = false;
    std::call_once(g_boot_log_trunc_once, [&]() { first_open = true; });
    FILE* f = nullptr;
    if (_wfopen_s(&f, log_path.c_str(), first_open ? L"wb" : L"ab") != 0 || !f) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    std::fprintf(f, "[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%s] [WINMM_BOOT] [%s] %s\r\n",
                 st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                 level ? level : "INFO", code ? code : "INFO", msg ? msg : "");
    std::fclose(f);
}

bool PatchExeIatEntry(HMODULE mod, const char* target_dll, const char* func_name,
                      void* hook_fn, void** out_orig) {
    if (!mod || !target_dll || !func_name || !hook_fn) return false;
    auto* base = reinterpret_cast<uint8_t*>(mod);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return false;

    auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
    for (; imp->Name; ++imp) {
        const char* dll = reinterpret_cast<const char*>(base + imp->Name);
        if (_stricmp(dll, target_dll) != 0) continue;
        auto* orig_thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(
            base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        auto* iat_thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
        for (; orig_thunk->u1.AddressOfData; ++orig_thunk, ++iat_thunk) {
            if (IMAGE_SNAP_BY_ORDINAL(orig_thunk->u1.Ordinal)) continue;
            auto* ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + orig_thunk->u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<const char*>(ibn->Name), func_name) != 0) continue;
            DWORD old_prot = 0;
            if (!VirtualProtect(&iat_thunk->u1.Function, sizeof(void*), PAGE_READWRITE, &old_prot)) {
                return false;
            }
            if (out_orig) *out_orig = reinterpret_cast<void*>(iat_thunk->u1.Function);
            iat_thunk->u1.Function = reinterpret_cast<ULONG_PTR>(hook_fn);
            DWORD dummy = 0;
            VirtualProtect(&iat_thunk->u1.Function, sizeof(void*), old_prot, &dummy);
            return true;
        }
    }
    return false;
}

void LoadCoreModManagerOnce(bool from_main_thread) {
    std::call_once(g_bootstrap_once, [from_main_thread]() {
        g_boot_state.store(static_cast<int>(BootstrapState::LoadingCore), std::memory_order_release);
        char begin_buf[160]{};
        std::snprintf(begin_buf, sizeof(begin_buf),
                      "Session pid=%lu tick=%llu from_main_thread=%d CoreABI=v%u",
                      static_cast<unsigned long>(GetCurrentProcessId()),
                      static_cast<unsigned long long>(GetTickCount64()),
                      from_main_thread ? 1 : 0,
                      YSX_CORE_ABI_VERSION);
        AppendBootstrapLog("INFO", "BOOT_BEGIN", begin_buf);

        const std::wstring dir = GetExeDirWide();
        if (dir.empty()) {
            g_boot_state.store(static_cast<int>(BootstrapState::Failed), std::memory_order_release);
            AppendBootstrapLog("WARN", "CORE_LOAD_FAIL", "Failed to resolve game executable directory.");
            return;
        }

        constexpr const char* kCoreManagerModId = "mod_manager";
        const std::wstring mgr_dll = dir + L"YsX PN Mod\\mods\\mod_manager\\plugin.dll";
        HMODULE hm = LoadLibraryW(mgr_dll.c_str());
        if (!hm) {
            g_boot_state.store(static_cast<int>(BootstrapState::Failed), std::memory_order_release);
            char buf[256]{};
            std::snprintf(buf, sizeof(buf),
                          "Failed to load core MOD Manager: YsX PN Mod\\mods\\mod_manager\\plugin.dll (err=%lu)",
                          GetLastError());
            AppendBootstrapLog("WARN", "CORE_LOAD_FAIL", buf);
            return;
        }

        g_core_mgr_module = hm;
        auto get_abi_fn = reinterpret_cast<YsXCore_GetABIVersion_Fn>(GetProcAddress(hm, "YsXCore_GetABIVersion"));
        auto bootstrap_v1_fn = reinterpret_cast<YsXCore_BootstrapV1_Fn>(GetProcAddress(hm, "YsXCore_BootstrapV1"));
        if (!get_abi_fn || !bootstrap_v1_fn) {
            g_boot_state.store(static_cast<int>(BootstrapState::Failed), std::memory_order_release);
            AppendBootstrapLog("WARN", "CORE_ABI_MISMATCH",
                               "Core MOD Manager is missing YsXCore_GetABIVersion / YsXCore_BootstrapV1 (update mod_manager\\plugin.dll to match winmm.dll v1.6+).");
            return;
        }

        const uint32_t core_abi = get_abi_fn();
        if (core_abi != YSX_CORE_ABI_VERSION) {
            g_boot_state.store(static_cast<int>(BootstrapState::Failed), std::memory_order_release);
            char buf[192]{};
            std::snprintf(buf, sizeof(buf),
                          "Core ABI version mismatch: winmm.dll expects v%u, mod_manager reports v%u.",
                          YSX_CORE_ABI_VERSION, core_abi);
            AppendBootstrapLog("WARN", "CORE_ABI_MISMATCH", buf);
            return;
        }

        char abi_buf[128]{};
        std::snprintf(abi_buf, sizeof(abi_buf), "Version=%u CoreModId=%s", core_abi, kCoreManagerModId);
        AppendBootstrapLog("INFO", "CORE_ABI_OK", abi_buf);

        g_boot_state.store(static_cast<int>(BootstrapState::Initializing), std::memory_order_release);
        YsXCoreBootstrapParams params{};
        params.struct_size = sizeof(YsXCoreBootstrapParams);
        params.core_abi_version = YSX_CORE_ABI_VERSION;
        params.from_main_thread = from_main_thread ? 1 : 0;
        params.reserved = 0;
        params.core_mod_id = kCoreManagerModId;

        const int rc = bootstrap_v1_fn(&params);
        if (rc == YSX_CORE_BOOT_SUCCESS) {
            g_boot_state.store(static_cast<int>(BootstrapState::Ready), std::memory_order_release);
            AppendBootstrapLog("INFO", "CORE_READY", "Result=SUCCESS");
        } else if (rc == YSX_CORE_BOOT_DEGRADED) {
            g_boot_state.store(static_cast<int>(BootstrapState::Ready), std::memory_order_release);
            AppendBootstrapLog("WARN", "CORE_BOOT_DEGRADED",
                               "Core MOD Manager bootstrapped in degraded mode (see chs_mod.log).");
        } else if (rc == YSX_CORE_BOOT_UNSUPPORTED_VERSION) {
            g_boot_state.store(static_cast<int>(BootstrapState::Failed), std::memory_order_release);
            char buf[160]{};
            std::snprintf(buf, sizeof(buf),
                          "Core ABI version mismatch (winmm.dll Core ABI v%u rejected by mod_manager).",
                          YSX_CORE_ABI_VERSION);
            AppendBootstrapLog("WARN", "CORE_ABI_MISMATCH", buf);
        } else {
            g_boot_state.store(static_cast<int>(BootstrapState::Failed), std::memory_order_release);
            char buf[160]{};
            std::snprintf(buf, sizeof(buf),
                          "Core MOD Manager YsXCore_BootstrapV1 failed with code=%d.", rc);
            AppendBootstrapLog("WARN", "CORE_BOOT_FAIL", buf);
        }
    });
}

VOID WINAPI Hook_Bootstrap_GetStartupInfoW(LPSTARTUPINFOW lpStartupInfo) {
    LoadCoreModManagerOnce(true);
    if (g_orig_GetStartupInfoW) {
        g_orig_GetStartupInfoW(lpStartupInfo);
    } else {
        GetStartupInfoW(lpStartupInfo);
    }
}

// Started immediately in DllMain BEFORE GetStartupInfoW / plugin init can run,
// so it can reliably detect both missing entry invocation and stalled initialization.
DWORD WINAPI BootstrapWatchdogThread(LPVOID) {
    if (!g_iat_installed.load(std::memory_order_acquire)) {
        Sleep(50);
        LoadCoreModManagerOnce(false);
        return 0;
    }

    constexpr int kTimeoutMs = 3000;
    constexpr int kStepMs = 50;
    int waited = 0;
    while (waited < kTimeoutMs) {
        const auto st = static_cast<BootstrapState>(g_boot_state.load(std::memory_order_acquire));
        if (st == BootstrapState::Ready || st == BootstrapState::Failed) {
            return 0;
        }
        Sleep(kStepMs);
        waited += kStepMs;
    }

    // Diagnostic-only timeout: never duplicate init or late-load early plugins in an unsafe game phase.
    int cur = g_boot_state.load(std::memory_order_acquire);
    const auto st = static_cast<BootstrapState>(cur);
    if (st != BootstrapState::Ready && st != BootstrapState::Failed &&
        g_boot_state.compare_exchange_strong(cur, static_cast<int>(BootstrapState::TimedOut),
                                             std::memory_order_acq_rel)) {
        const char* phase = (st == BootstrapState::Waiting) ? "Waiting(GetStartupInfoW not invoked)" :
                            (st == BootstrapState::LoadingCore) ? "LoadingCore" : "Initializing";
        char buf[220]{};
        std::snprintf(buf, sizeof(buf),
                      "Core MOD Manager bootstrap timed out after %dms in state=%s (diagnostic only; no unsafe late init).",
                      kTimeoutMs, phase);
        AppendBootstrapLog("WARN", "BOOT_TIMEOUT", buf);
    }
    return 0;
}

} // namespace

// Full forwarding for all 23 unique WINMM.dll imports used by ysx_pn.exe, EOSSDK-Win64-Shipping.dll, and SDL2.dll
extern "C" {

#define FORWARD_WINMM(name, ret_type, params, args)                  \
    ret_type WINAPI Proxy_##name params {                            \
        using Fn = ret_type (WINAPI*) params;                        \
        static Fn fn = reinterpret_cast<Fn>(ResolveWinmm(#name));    \
        return fn ? fn args : static_cast<ret_type>(0);              \
    }

// Timer (ysx_pn.exe, EOSSDK, SDL2)
FORWARD_WINMM(timeGetTime, DWORD, (void), ())
FORWARD_WINMM(timeBeginPeriod, MMRESULT, (UINT uPeriod), (uPeriod))
FORWARD_WINMM(timeEndPeriod, MMRESULT, (UINT uPeriod), (uPeriod))
FORWARD_WINMM(timeGetDevCaps, MMRESULT, (LPTIMECAPS ptc, UINT cbtc), (ptc, cbtc))
FORWARD_WINMM(timeSetEvent, MMRESULT, (UINT uDelay, UINT uResolution, LPTIMECALLBACK fptc, DWORD_PTR dwUser, UINT fuEvent), (uDelay, uResolution, fptc, dwUser, fuEvent))
FORWARD_WINMM(timeKillEvent, MMRESULT, (UINT uTimerID), (uTimerID))

// waveIn (SDL2.dll)
FORWARD_WINMM(waveInGetNumDevs, UINT, (void), ())
FORWARD_WINMM(waveInGetDevCapsW, MMRESULT, (UINT_PTR uDeviceID, LPWAVEINCAPSW pwic, UINT cbwic), (uDeviceID, pwic, cbwic))
FORWARD_WINMM(waveInOpen, MMRESULT, (LPHWAVEIN phwi, UINT uDeviceID, LPCWAVEFORMATEX pwfx, DWORD_PTR dwCallback, DWORD_PTR dwInstance, DWORD fdwOpen), (phwi, uDeviceID, pwfx, dwCallback, dwInstance, fdwOpen))
FORWARD_WINMM(waveInClose, MMRESULT, (HWAVEIN hwi), (hwi))
FORWARD_WINMM(waveInPrepareHeader, MMRESULT, (HWAVEIN hwi, LPWAVEHDR pwh, UINT cbwh), (hwi, pwh, cbwh))
FORWARD_WINMM(waveInUnprepareHeader, MMRESULT, (HWAVEIN hwi, LPWAVEHDR pwh, UINT cbwh), (hwi, pwh, cbwh))
FORWARD_WINMM(waveInAddBuffer, MMRESULT, (HWAVEIN hwi, LPWAVEHDR pwh, UINT cbwh), (hwi, pwh, cbwh))
FORWARD_WINMM(waveInStart, MMRESULT, (HWAVEIN hwi), (hwi))
FORWARD_WINMM(waveInReset, MMRESULT, (HWAVEIN hwi), (hwi))

// waveOut (SDL2.dll)
FORWARD_WINMM(waveOutGetNumDevs, UINT, (void), ())
FORWARD_WINMM(waveOutGetDevCapsW, MMRESULT, (UINT_PTR uDeviceID, LPWAVEOUTCAPSW pwoc, UINT cbwoc), (uDeviceID, pwoc, cbwoc))
FORWARD_WINMM(waveOutGetErrorTextW, MMRESULT, (MMRESULT mmrError, LPWSTR pszText, UINT cchText), (mmrError, pszText, cchText))
FORWARD_WINMM(waveOutOpen, MMRESULT, (LPHWAVEOUT phwo, UINT uDeviceID, LPCWAVEFORMATEX pwfx, DWORD_PTR dwCallback, DWORD_PTR dwInstance, DWORD fdwOpen), (phwo, uDeviceID, pwfx, dwCallback, dwInstance, fdwOpen))
FORWARD_WINMM(waveOutClose, MMRESULT, (HWAVEOUT hwo), (hwo))
FORWARD_WINMM(waveOutPrepareHeader, MMRESULT, (HWAVEOUT hwo, LPWAVEHDR pwh, UINT cbwh), (hwo, pwh, cbwh))
FORWARD_WINMM(waveOutUnprepareHeader, MMRESULT, (HWAVEOUT hwo, LPWAVEHDR pwh, UINT cbwh), (hwo, pwh, cbwh))
FORWARD_WINMM(waveOutWrite, MMRESULT, (HWAVEOUT hwo, LPWAVEHDR pwh, UINT cbwh), (hwo, pwh, cbwh))
FORWARD_WINMM(waveOutReset, MMRESULT, (HWAVEOUT hwo), (hwo))

// Extras (sound/joy)
FORWARD_WINMM(PlaySoundA, BOOL, (LPCSTR pszSound, HMODULE hmod, DWORD fdwSound), (pszSound, hmod, fdwSound))
FORWARD_WINMM(PlaySoundW, BOOL, (LPCWSTR pszSound, HMODULE hmod, DWORD fdwSound), (pszSound, hmod, fdwSound))
FORWARD_WINMM(joyGetNumDevs, UINT, (void), ())
FORWARD_WINMM(joyGetPosEx, MMRESULT, (UINT uJoyID, LPJOYINFOEX pji), (uJoyID, pji))
FORWARD_WINMM(joyGetDevCapsW, MMRESULT, (UINT_PTR uJoyID, LPJOYCAPSW pjc, UINT cbjc), (uJoyID, pjc, cbjc))

} // extern "C"

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpvReserved) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        // Pure thin proxy/bootstrapper: never call LoadLibraryW under Loader Lock.
        // Hook GetStartupInfoW to load YsX PN Mod\mods\mod_manager\plugin.dll on the main thread before WinMain,
        // and immediately start the diagnostic watchdog thread before init can block.
        HMODULE exe = GetModuleHandleW(nullptr);
        const bool iat_ok = PatchExeIatEntry(exe, "KERNEL32.dll", "GetStartupInfoW",
                                             reinterpret_cast<void*>(&Hook_Bootstrap_GetStartupInfoW),
                                             reinterpret_cast<void**>(&g_orig_GetStartupInfoW));
        g_iat_installed.store(iat_ok, std::memory_order_release);
        HANDLE th = CreateThread(nullptr, 0, BootstrapWatchdogThread, nullptr, 0, nullptr);
        if (th) CloseHandle(th);
    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        // Core MOD Manager is intentionally resident for the game process lifetime (hot-unloading
        // hooks/overlay mid-process is unsupported). Never FreeLibrary(g_core_mgr_module) or run
        // third-party plugin shutdown inside DllMain under Loader Lock.
        if (lpvReserved == nullptr && g_real_winmm) {
            FreeLibrary(g_real_winmm);
            g_real_winmm = nullptr;
        }
    }
    return TRUE;
}
