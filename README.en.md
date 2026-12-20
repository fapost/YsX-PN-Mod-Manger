**English** | [简体中文](README.md)

Demo video (includes third-party showcase content; this repository contains only the generic MOD manager framework and example plugin source code):
https://www.bilibili.com/video/BV18MUizWEGW

# YsX PN Mod Manager (v1.6)

A **zero-overwrite sideloaded host and decoupled core MOD manager** for *Ys X: Proud Nordics* (Steam / NIS America edition).

Built on a **three-layer decoupled architecture**: thin `winmm.dll` proxy bootstrapper (imports `kernel32.dll` only) → core `mod_manager\plugin.dll` (Core ABI v1, always loaded and locked) → standalone child plugin DLLs (Plugin SDK API v6, following **1 MOD = 1 optional `plugin.dll`**). Without modifying `ysx_pn.exe`, `*.p3a`, or any vanilla game file, it provides priority-based VFS loose-file overrides, runtime AOB hooks, and an in-game `F8` DX11 overlay panel with automatic Simplified Chinese / English / Japanese language support.

> **Disclaimer**: This repository contains **source code, standalone build scripts, and technical documentation only**. No original game assets, binaries, or third-party localization assets are included.

## Repository Layout

```text
YsX-PN-Mod-Manger/
├── sdk/
│   ├── ysx_core_abi.h        # Versioned Core ABI v1 (YsXCore_GetABIVersion / YsXCore_BootstrapV1 / YsXCore_Shutdown)
│   ├── ysx_mod_plugin.h      # Standalone plugin C ABI header (YsXModHostAPI v6 with callback threading contracts)
│   └── ysx_overlay_quad.h    # Header-only D3D11 overlay utility (QuadPipeline / dynamic texture / D3D11StateGuard)
├── src/
│   ├── winmm_proxy.cpp       # Thin proxy + 29 WINMM forwards + hardcoded core ID + bootstrap.log watchdog
│   ├── winmm.def             # DLL export definitions
│   ├── aob_scanner.cpp       # Strict unique AOB scanner (match_count == 1 only) & wide-char logger
│   ├── chs_mod_core.h        # Core host internal header (v1.6, atomic Overlay capability state)
│   ├── vfs_hooks.cpp         # Generic FileStream::Open VFS hook (all languages, SEH-safe copy)
│   └── mod_manager.cpp       # Core manager: discovery, dependency/cycle validation, VFS conflict audit, serialized toggle dispatcher, multilingual F8 UI & pause isolation
├── plugins/
│   ├── mod_manager/          # Core MOD manifest (with ZH/EN/JA descriptions; core identity & lock enforced by winmm.dll)
│   ├── dana_karja/           # Example plugin: model override + per-frame stack-matrix attachment tuning (hot_toggle=0)
│   ├── exp_hud/              # Example plugin: live EXP HUD overlay (requires_overlay=1 + widescreen 16:9 support)
│   ├── god_mode/             # Example plugin: player invincibility (direct/instant-kill/DoT hooks + degraded status reporting)
│   └── one_hit_999999/       # Example plugin: runtime 999,999 HP & break damage (F8 live hot-toggle)
├── scripts/
│   ├── build.ps1             # Standalone build script (relative paths, auto-detects VS & plugins/)
│   ├── install.ps1           # Deployment script (-GameDir <path>, optional -CoreOnly)
│   ├── package.ps1           # Release ZIP packager
│   └── verify.py             # Automated verification suite (--mode core / installed)
├── docs/
│   ├── AGENT_GUIDE.md        # Maintenance Guide (Chinese)
│   └── AGENT_GUIDE.en.md     # Maintenance Guide (English): hooks, AOBs, struct offsets & pitfalls
├── PROGRESS.md               # Development Progress (Chinese)
├── PROGRESS.en.md            # Development Progress (English)
├── README.md                 # Project README (Chinese)
└── README.en.md              # Project README (English)
```

Runtime game directory layout:

```text
<GAME_ROOT>/
├── winmm.dll                 # Thin proxy bootstrapper (future Manager/plugin updates do not require rebuilding winmm.dll)
└── YsX PN Mod/
    ├── logs/
    │   ├── bootstrap.log     # Independent proxy bootstrap/ABI/timeout diagnostic log (refreshed every launch)
    │   └── chs_mod.log       # Core manager & plugin runtime log
    ├── mods.cfg              # UI language preference (ui_lang) & MOD toggle states (1=enabled, 0=disabled; atomic write)
    └── mods/
        ├── mod_manager/      # Core host MOD (resident, cannot be disabled)
        │   ├── mod.ini
        │   └── plugin.dll
        └── <mod_id>/
            ├── mod.ini       # name/desc (supports _zh/_en/_ja), provides_lang, priority, hot_toggle, requires, etc.
            ├── plugin.dll    # Optional: dynamic Hook plugin (compiles with /I"sdk" only)
            └── override/     # Optional: loose override files organized by game-relative path
```

## Key Features

- **Three-Layer Decoupling + Versioned Core ABI v1 (v1.6 Baseline)**
  - `winmm.dll` has zero graphics/UI/Shell dependencies (imports `kernel32.dll` only), forwards all 29 `WINMM.dll` symbols, synchronously bootstraps `mod_manager\plugin.dll` on the main thread via `GetStartupInfoW`, and refreshes `bootstrap.log` on every launch (`[BOOT_BEGIN]` → `[CORE_ABI_OK]` → `[CORE_READY]`).
  - Core module identity (`"mod_manager"`) is hardcoded in `winmm.dll` and passed through `YsXCore_GetABIVersion` + `YsXCore_BootstrapV1`, preventing third-party MODs from forging `locked=1` in `mod.ini`. Legacy unversioned `YsXCore_Bootstrap` is omitted to prevent mixed-ABI mismatches.
- **Unified Priority VFS & Cross-MOD Conflict Audit**
  - Hooks `FileStream::Open` and arbitrates all `override/` folders and plugin VFS resolvers strictly by `(priority DESC, mod_id ASC)`, with language-prefix fallback (`table_eng\` → `table\`, `script_eng\` → `script\`, `ui_eng\` → `ui\`) and cross-language fallback conflict detection.
- **Topological Dependency Loading, Serialized Toggle Dispatcher & 4-State Reconcile Scheduler**
  - Performs Kahn topological sorting, full-graph cycle detection, host capability gating (`requires_vfs` / `requires_overlay`), and live plugin status reporting (`OK / DEGRADED / FAILED`).
  - All `OnToggle` transitions funnel through a single generation-checked serialized dispatcher (reverse topological order for disables, forward order for enables) without holding manager or scheduler locks during third-party callbacks. Background reconciliation uses a mutex-guarded 4-state machine (`Idle` / `Scheduled` / `Running` / `RunningPending`).
- **Multilingual `F8` DX11 MOD Manager Panel (Simplified Chinese / English / Japanese)**
  - Supports localized `mod.ini` fields (`name_zh`/`name_en`/`name_ja`, `desc_zh`/`desc_en`/`desc_ja`, `provides_lang`), auto-detects language from active localization MOD hints, game VFS language prefixes, or OS locale, and offers a one-click header toggle (`Lang: Auto / 简中 / Eng / 日本語`).
  - Features draggable overlay rendering, true freeze-frame pause (`frozen_back` + 60Hz VSync), dual-layer mouse input isolation (`WndProc` + `GetRawInputBuffer`), `QueryPerformanceCounter` pause-time compensation, and safe native `"ToTitle"` return.
- **Standalone Plugin SDK (`YsXModHostAPI` v6)**
  - Plugins compile with `/I"sdk"` only and access `scan_text`, `alloc_near_exec`, `register_present_callback`, `register_vfs_resolver`, `report_status`, `get_host_cap_flags`, and unified logging.

<img width="2560" height="1440" alt="20261219144137_1" src="https://github.com/user-attachments/assets/e6f80e00-4076-4086-a339-8156952ee52b" />
<img width="2560" height="1440" alt="20261219144119_1" src="https://github.com/user-attachments/assets/128727ec-6c5e-49d8-bb3c-e41fcfd2edcc" />
<img width="2560" height="1440" alt="20261219144206_1" src="https://github.com/user-attachments/assets/a4767b7d-0934-4d1c-bb8c-6a60c4325b64" />
<img width="2560" height="1440" alt="20261219144232_1" src="https://github.com/user-attachments/assets/560e1479-8913-4f7c-a8cc-2d5f72107694" />
<img width="2560" height="1440" alt="20261219144247_1" src="https://github.com/user-attachments/assets/b86b02b9-3090-4fcb-ac6d-ebf40810b4dd" />

## Build, Install & Verify

1. Install Visual Studio (MSVC x64 C++ build tools).
2. Run the standalone build script from the repository root (outputs to `.\build\` with relative paths only):
   ```powershell
   powershell -ExecutionPolicy Bypass -File ".\scripts\build.ps1"
   ```
3. Close the game and deploy to your game folder (use `-CoreOnly` to install only the proxy and core manager):
   ```powershell
   powershell -ExecutionPolicy Bypass -File ".\scripts\install.ps1" -GameDir "<GAME_ROOT>"
   ```
4. Run the automated verification suite (`--mode core` or `--mode installed`):
   ```powershell
   python .\scripts\verify.py --game-dir "<GAME_ROOT>" --build-dir ".\build" --mode installed
   ```

> **Upgrade Note**: v1.6 establishes the official Core ABI v1 baseline (`YsXCore_GetABIVersion` + `YsXCore_BootstrapV1`). Deploy both `winmm.dll` and `YsX PN Mod\mods\mod_manager\plugin.dll` together on initial installation.

## License

Licensed under the GNU General Public License v3.0. See [`LICENSE`](LICENSE) for details.
