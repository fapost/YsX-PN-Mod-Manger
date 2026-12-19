#include "chs_mod_core.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>

#include <atomic>
#include <string>

namespace {

HMODULE g_real_winmm = nullptr;
std::atomic<bool> g_init_started{false};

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

DWORD WINAPI InitThreadProc(LPVOID) {
    Sleep(2000);
    chs_mod::ReportVfsStatus();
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

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        chs_mod::LogInfo("PROXY", "INIT", "winmm.dll sidecar loaded (target enum=7, \"Chinese\").");
        chs_mod::InitModManager();
        chs_mod::InstallVfsLogger(); // 同步挂接 IAT，不漏掉启动最早打开的文件
        chs_mod::ReportVfsStatus();
        // 同步执行 AOB 扩容补丁，确保 Localizer 在主线程初始化前已是 [8][916]
        if (!chs_mod::InstallLanguageHooks()) {
            chs_mod::LogWarn("PROXY", "E001", "One or more language hooks were skipped; see log above.");
        }
        chs_mod::StartModOverlay();
        if (!g_init_started.exchange(true)) {
            HANDLE th = CreateThread(nullptr, 0, InitThreadProc, nullptr, 0, nullptr);
            if (th) {
                CloseHandle(th);
            }
        }
    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        if (g_real_winmm) {
            FreeLibrary(g_real_winmm);
            g_real_winmm = nullptr;
        }
    }
    return TRUE;
}
