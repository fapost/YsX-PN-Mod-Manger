**English** | [简体中文](README.md)

Project Showcase (video contains third-party showcase content; this repository provides only the generic MOD Manager framework and sample plugin source code):
https://www.bilibili.com/video/BV18MUizWEGW

# YsX PN Mod Manager (v1.9)

A **zero-overwrite sideloading host, 7-core layered service framework, and Python content SDK** for *Ys X: Proud Nordics* (Steam / NIS America edition).

Built on a **four-layer decoupled architecture**: thin `winmm.dll` proxy bootstrapper (imports only `kernel32.dll`) → core host `mod_manager\plugin.dll` (Core ABI v1, Plugin SDK API v13, always-on locked) → **7 layered core service MODs** under `YsX PN Mod\core_mod\` (`ui_core`, `save_core`, `system_core`, `content_core`, `world_core`, `character_core`, `lang_core`, always-on locked) → independent gameplay/visual/story MODs (**1 MOD = 1 optional `plugin.dll`** or declarative `content.ini` / `world_patch.ini` / `character.ini` / `systems.ini`). Without modifying `ysx_pn.exe`, `*.p3a`, or any vanilla game file, it provides unified priority VFS overrides, dynamic multi-language slots & word catalogues, save-embedded mod state with missing-package protection, map/zone ability policies, a native Item Menu `MOD` tab & shared DX11 HUD pipeline, transactional generational world merging with per-package quarantine, the unified `scripts/ysx.py` SDK CLI, and a trilingual (`zh` / `en` / `ja`) 5-tab `F8` DX11 manager & diagnostics overlay.

> **Disclaimer**: This repository contains **only original source code, standalone build scripts, the Python content authoring SDK, and documentation**. It does not include any original game assets, binaries, or third-party localization files.

**EXE compatibility.** The [source candidate](docs/COMPAT_OFFLINE.md) has passed offline checks on one build. Unknown executables disable the save extension. Keep original saves and backups. A new vanilla save can lose mod data. [Plan](docs/SDK_ROADMAP.md) · [Test status](docs/JOINT_TEST.md)

## v1.9 architecture update

Core ABI v1, plugin API v13, seven services and five optional plugins. [Maintenance guide](docs/AGENT_GUIDE.en.md) · [Progress](PROGRESS.en.md) · [Python SDK](sdk/python/README.md) · [Saved items](sdk/ysx_saved_item.md)

The source builds without game data. Dana assets and the separate Chinese localization are external. For a binary installation, close the game and extract one runtime ZIP beside ysx_pn.exe. Back up mods.cfg before upgrading. F8 opens the manager. Switching to Standard does not remove an older localization folder. Neither distribution installs the test arena or White Cat.

## Repository Layout

```text
YsX-PN-Mod-Manger/
├── sdk/
│   ├── ysx_core_abi.h          # Standalone Core ABI v1 (YsXCore_GetABIVersion / YsXCore_BootstrapV1 / YsXCore_Shutdown)
│   ├── ysx_mod_plugin.h        # Standalone Plugin C ABI (YsXModHostAPI v13: service registry, effective mod enum, lang registry)
│   ├── ysx_ui_service.h        # Shared UI Service C ABI ("ysx.ui" v1: native Item Menu MOD tab + shared DX11 2D HUD)
│   ├── ysx_world_service.h     # Shared World Service C ABI ("ysx.world" v2: event/map/script/scene merging with conflict checks)
│   ├── ysx_patch_transaction.h # Header-only atomic patch transaction (PatchTransaction / PAGE_GUARD read check / RX tightening)
│   ├── ysx_overlay_quad.h      # Header-only D3D11 overlay utility (QuadPipeline / dynamic texture / D3D11StateGuard)
│   └── python/                 # Python Content Authoring SDK (ysx_content_sdk: tbl / scp / scene / mod_builder)
├── src/
│   ├── winmm_proxy.cpp         # Thin proxy + 29 WINMM forwards + INIT_ONCE lazy load + bootstrap.log & watchdog
│   ├── winmm.def               # Export definitions
│   ├── aob_scanner.cpp         # Strict unique AOB scanner (match_count == 1) & wide-char logger
│   ├── chs_mod_core.h          # Internal host interfaces (v1.9, atomic Overlay capability + Language Registry)
│   ├── lang_registry.cpp       # Generic Dynamic Language Registry (auto enum expansion, tombstone revoke, multi-lang coexistence)
│   ├── vfs_hooks.cpp           # Generic FileStream::Open VFS hook (all languages, SEH-safe copy)
│   └── mod_manager.cpp         # Core host: discovery, Kahn topo deps, service registry, VFS audit, serialized dispatcher, F8 UI
├── plugins/
│   ├── mod_manager/            # Core host MOD manifest (zh/en/ja descriptions; identity enforced by winmm.dll)
│   ├── core_ui/                # Core service ui_core ("ysx.ui" / "ysx.item_image" v1): MOD tab + shared DX11 HUD + icon preview
│   ├── save_core/              # Core service save_core ("ysx.save" v1): embedded save extension, sidecar backup, manifest & runtime handles
│   ├── core_system/            # Core service system_core ("ysx.system" v1): ability permissions, map/zone rules & combat-assist gating
│   ├── core_content/           # Core service content_core ("ysx.content" / "ysx.media" / "ysx.music" / "ysx.motion" v1)
│   ├── core_world/             # Core service world_core ("ysx.world" v2 / "ysx.registration" v1): generational world merger & quarantine
│   ├── core_character/         # Core service character_core ("ysx.character" v1): standalone character routing & costume slot ownership
│   ├── core_lang/              # Core service lang_core ("ysx.lang" / "ysx.word" v1): language discovery & unified word catalogues
│   ├── exp_hud/                # Sample plugin: real-time EXP bar HUD built on ysx.ui v1
│   ├── dana_karja/             # Sample plugin: model override + per-frame stack-matrix attachment offset (hot_toggle=0)
│   ├── god_mode/               # Sample plugin: player invulnerability gated via ysx.system (assist.combat)
│   ├── one_hit_999999/         # Sample plugin: 999999 HP & guard-break damage gated via ysx.system (assist.combat)
│   └── photo_mode/             # Sample plugin: free camera, time-scale pause & trilingual HUD
├── scripts/
│   ├── build.ps1               # Standalone repo build script (relative paths, auto VS discovery, auto plugins/ discovery)
│   ├── install.ps1             # Deployment script (-GameDir, optional -CoreOnly)
│   ├── package.ps1             # Release ZIP packager (default v1.9, packages all 7 core services)
│   ├── verify.py               # Automated verifier (--mode core / installed)
│   └── ysx.py                  # Unified SDK CLI (build / check / explain / pack / test)
├── docs/
│   ├── AGENT_GUIDE.md          # Maintenance Guide (Chinese)
│   ├── AGENT_GUIDE.en.md       # Maintenance Guide (English)

├── PROGRESS.md                 # Development Progress (Chinese)
├── PROGRESS.en.md              # Development Progress (English)
├── README.md                   # Project README (Chinese)
└── README.en.md                # Project README (English)
```

The runtime host lives in `YsX PN Mod/mods/mod_manager/`. The seven services live in `YsX PN Mod/core_mod/<id>/`. For example, `plugins/core_world` builds the service installed as `core_mod/world_core`. Packaging the framework does not assemble both asset distributions.

## Key Features

- **Four-Layer Decoupled Architecture & Core ABI v1 (v1.9 Baseline)**
  - `winmm.dll` has zero graphics/UI/Shell imports (`kernel32.dll` only), uses `INIT_ONCE` for race-free real `winmm.dll` loading, forwards all 29 exports, bootstraps `mod_manager\plugin.dll` synchronously on the main thread during `GetStartupInfoW`, and writes a fresh `bootstrap.log` on every launch.
  - Both the core host (`mod_manager`) and core service MODs (seven services under `core_mod/`) are locked always-enabled and cannot be disabled via `F8` or `mods.cfg`.
- **Service Registry & Plugin SDK API v13**
  - Exposes `register_service`, `get_service`, `unregister_services_by_mod`, and `enumerate_effective_mods` so plugins communicate through versioned C ABI service tables with owner isolation and active-state checks.
  - `core_ui` (`"ysx.ui"` v1) manages the native 6th Item Menu `MOD` tab (atomic `PatchTransaction` + rollback on failure) and a shared DX11 2D HUD renderer (serialized frames and cancellation of unregistered layers).
  - `core_world` (`"ysx.world"` v2) dynamically merges `t_event.tbl`, `t_map_info.tbl`, relocatable `#scp` patches (`.scpp`), and `.scene` JSONs using **revision-guarded rebuilds, `gen_<N>` generational transactional publishing, explicit ID conflict rejection, and language-aware base file resolution**.
- **Unified Priority VFS, Dependency Graph & Serialized Toggle Dispatcher**
  - Hooks `FileStream::Open` and arbitrates `override/` files and plugin VFS resolvers by `(priority DESC, mod_id ASC)` with multi-language prefix fallback (`table_eng/jp/fre/ger/spa`, `script_*`, `ui_*`) and cross-language conflict auditing.
  - Kahn topological load order, cycle detection, `g_dep_gen` mid-batch abort on dependency failure, and a 4-state background reconcile scheduler (`Idle / Scheduled / Running / RunningPending`).
- **Dynamic Language Registry & Trilingual `F8` DX11 Overlay**
  - Generic Dynamic Language Registry (`src/lang_registry.cpp`) allocates custom language enums dynamically from `orig_max + 1` with tombstone revocation support (0 bytes patched when no language plugin registers).
  - In-process `F8` panel with auto/manual `zh/en/ja` switching, dragging, true freeze-frame pause, automatic DX11 device-change recovery, `WndProc` + `GetRawInputBuffer` input isolation, `QueryPerformanceCounter` clock compensation, and native `"ToTitle"` return-to-title.

## Standalone Build, Install & Verify

1. Install Visual Studio (MSVC x64 C++ Build Tools).
2. Build everything from the repository root (outputs to `.\build\`):
   ```powershell
   powershell -ExecutionPolicy Bypass -File ".\scripts\build.ps1"
   ```
3. Close the game and deploy to your game folder (use `-CoreOnly` for the proxy, manager and seven services):
   ```powershell
   powershell -ExecutionPolicy Bypass -File ".\scripts\install.ps1" -GameDir "<YOUR_GAME_ROOT>"
   ```
4. Run automated verification:
   ```powershell
   python .\scripts\verify.py --game-dir "<YOUR_GAME_ROOT>" --build-dir ".\build" --mode installed
   ```
5. Package a Release ZIP:
   ```powershell
   powershell -ExecutionPolicy Bypass -File ".\scripts\package.ps1" -Version v1.9
   ```

## License

Licensed under the GNU General Public License v3.0. See [`LICENSE`](LICENSE) for details.
