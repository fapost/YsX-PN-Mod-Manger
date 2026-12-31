**English** | [简体中文](README.md)

Project Showcase (video contains third-party showcase content; this repository provides only the generic MOD Manager framework and sample plugin source code):
https://www.bilibili.com/video/BV18MUizWEGW

# YsX PN Mod Manager (v1.0 Official Release · Host v1.9 / Core ABI v1 / Plugin API v13)

A **zero-overwrite sideloading host, 7-core layered service framework, and Python content SDK** for *Ys X: Proud Nordics* (Steam / NIS America edition).

Built on a **four-layer decoupled architecture**: thin `winmm.dll` proxy bootstrapper (imports only `kernel32.dll`) → core host `mod_manager\plugin.dll` (Core ABI v1, Plugin SDK API v13, always-on locked) → **7 layered core service MODs** under `YsX PN Mod\core_mod\` (`ui_core`, `save_core`, `system_core`, `content_core`, `world_core`, `character_core`, `lang_core`, always-on locked) → independent gameplay/visual/story MODs (**1 MOD = 1 optional `plugin.dll`** or declarative `content.ini` / `world_patch.ini` / `character.ini` / `systems.ini`). Without modifying `ysx_pn.exe`, `*.p3a`, or any vanilla game file, it provides unified priority VFS overrides, dynamic multi-language slots & word catalogues, save-embedded mod state with missing-package protection, map/zone ability policies, a native Item Menu `MOD` tab & shared DX11 HUD pipeline, transactional generational world merging with per-package quarantine, the unified `scripts/ysx.py` SDK CLI, and a trilingual (`zh` / `en` / `ja`) 5-tab `F8` DX11 manager & diagnostics overlay.

> **Disclaimer**: This repository contains **only original source code, standalone build scripts, the Python content authoring SDK, and documentation**. It does not include any original game assets, binaries, or third-party localization files.

**EXE compatibility.** The [source candidate](docs/COMPAT_OFFLINE.md) has passed offline checks on one build. Unknown executables disable the save extension. Keep original saves and backups. A new vanilla save can lose mod data. [Plan](docs/SDK_ROADMAP.md) · [Test status](docs/JOINT_TEST.md)

## v1.0 Official Release (Host v1.9 Baseline)

Core ABI v1, plugin API v13, seven core services, nine optional gameplay plugins (`smart_camera`, `fish_tracker`, `free_materials`, `mana_seed_shop`, `photo_mode`, `exp_hud`, `god_mode`, `one_hit_999999`, `dana_karja`), native MOD pages on both the Title Screen and in-game Main Menu (L3 / Middle Click with dynamic device prompts), declarative zero-DLL language-scoped VFS packs (`vfs_when_lang` / `vfs_mount` / `vfs_alias`), and `parent=<mod_id>` tree indentation & linked toggling. [Maintenance guide](docs/AGENT_GUIDE.en.md) · [Progress](PROGRESS.en.md) · [Python SDK](sdk/python/README.md) · [Saved items](sdk/ysx_saved_item.md) · [Title MOD UI](docs/TITLE_PREVIEW.md) · [Save Share](docs/SAVE_SHARE.md)

**v1.0 Binary Release Packages (extract beside `ysx_pn.exe` after closing the game; back up `mods.cfg` before upgrading):**
1. **`YsX_PN_Mod_Manager_v1.0.zip` (Official Main Release, ~3.0 MB)**: Includes `winmm.dll`, `mod_manager`, all 7 core services (with Title/Camp native MOD layouts and MTSDF shaders), `SaveShare` tools, and 8 gameplay plugins (`exp_hud`, `fish_tracker`, `free_materials`, `god_mode`, `mana_seed_shop`, `one_hit_999999`, `photo_mode`, `smart_camera`). Excludes `dana_karja`, `whitecat`, and `mod_test_arena`.
2. **`YsX_PN_HD_JP_v1.0.zip` (Optional Japanese HD Pack, ~428.7 MB)**: Extracts to `YsX PN Mod\mods\hd_jp\` with 8192×4096 MTSDF Japanese fonts and 2×/8K BC7 UI textures (**Note: not yet fully playtested; disabled by default, opt-in download for Japanese players**).

## Repository Layout

```text
YsX-PN-Mod-Manger/
├── sdk/
│   ├── ysx_core_abi.h          # Standalone Core ABI v1 (YsXCore_GetABIVersion / YsXCore_BootstrapV1 / YsXCore_Shutdown)
│   ├── ysx_mod_plugin.h        # Standalone Plugin C ABI (YsXModHostAPI v13: service registry, effective mod enum, lang registry)
│   ├── ysx_ui_service.h        # Shared UI Service C ABI ("ysx.ui" v1: MOD tab + DX11 HUD + sea chart/fade/text queries + native announce/ListMenu/shop hooks)
│   ├── ysx_camera_service.h    # Shared Camera Service C ABI ("ysx.camera" v1: camera arbitration, raycast, GPU occlusion cone)
│   ├── ysx_camera_arbiter.h    # Priority & exclusive camera callback arbiter (Photo Mode + gameplay camera coexistence)
│   ├── ysx_world_service.h     # Shared World Service C ABI ("ysx.world" v2: event/map/script/scene merging with conflict checks)
│   ├── ysx_patch_transaction.h # Header-only atomic patch transaction (PatchTransaction / PAGE_GUARD read check / RX tightening)
│   ├── ysx_plugin_util.h       # Header-only shared plugin helpers (ReportStatus / GetService / ResolveUiLang / UTF-8 / ResolveRip / StageNearDetour / VerifyS1PeImage / FindMsvcRbTreeNode)
│   ├── ysx_overlay_quad.h      # Header-only D3D11 overlay utility (QuadPipeline / dynamic texture / D3D11StateGuard)
│   └── python/                 # Python Content Authoring SDK (ysx_content_sdk: tbl / scp / scene / mod_builder)
├── src/
│   ├── winmm_proxy.cpp         # Thin proxy + 29 WINMM forwards + INIT_ONCE lazy load + bootstrap.log & watchdog
│   ├── winmm.def               # Export definitions
│   ├── aob_scanner.cpp         # Strict unique AOB scanner (with process-wide normalized pattern cache) & wide-char logger
│   ├── chs_mod_core.h          # Internal host interfaces (v1.9, atomic Overlay capability + Language Registry)
│   ├── lang_registry.cpp       # Generic Dynamic Language Registry (auto enum expansion, tombstone revoke, multi-lang coexistence)
│   ├── vfs_hooks.cpp           # Generic FileStream::Open VFS hook (all languages, SEH-safe copy)
│   ├── mod_manager.cpp         # Core host: discovery, parent= display tree, Kahn topo deps, service registry, serialized dispatcher
│   ├── mod_vfs.inc             # Unified VFS index, declarative rules (vfs_when_lang / vfs_mount / vfs_alias), and resolver
│   ├── mod_overlay.inc         # Trilingual 5-tab F8 DX11 overlay (compact core bar + tree-indented child links), title bridge & input hooks
│   ├── title_mods.h            # Private manager / ui_core bridge for the Title Screen MOD menu
│   ├── photo_input.h           # Dedicated Photo Mode keyboard/mouse capture queue
│   └── SaveShare.cs            # Save export / import & item ID remap helper (SaveShare.exe)
├── plugins/
│   ├── mod_manager/            # Core host MOD manifest (zh/en/ja descriptions; identity enforced by winmm.dll)
│   ├── core_ui/                # Core service ui_core ("ysx.ui" / "ysx.camera" / "ysx.item_image" v1): MOD tab, Title & Camp MOD UI (with Title VFX fade/restore), HUD, ListMenu/shop/announce hooks, GPU occlusion, MTSDF shaders, HD icon UV rescale
│   ├── save_core/              # Core service save_core ("ysx.save" v1): embedded save extension, sidecar backup, manifest, vanilla flag/item queries & runtime handles
│   ├── core_system/            # Core service system_core ("ysx.system" v1): ability permissions, map/zone rules & combat-assist gating
│   ├── core_content/           # Core service content_core ("ysx.content" / "ysx.media" / "ysx.music" / "ysx.motion" v1)
│   ├── core_world/             # Core service world_core ("ysx.world" v2 / "ysx.registration" v1): generational world merger & quarantine
│   ├── core_character/         # Core service character_core ("ysx.character" v1): standalone character routing & costume slot ownership
│   ├── core_lang/              # Core service lang_core ("ysx.lang" / "ysx.word" v1): language discovery & unified word catalogues
│   ├── smart_camera/           # Gameplay plugin: corner anti-spin, spring-arm & GPU pixel-level multi-layer occlusion fade via ysx.camera v1
│   ├── fish_tracker/           # Gameplay plugin: sea chart penguin-feeding fish tracker badges & docked info panel via ysx.ui + ysx.save
│   ├── free_materials/         # Gameplay plugin: zero-material crafting/upgrade/ship mods (dual AOB + FNV-1a fingerprints + hot toggle)
│   ├── mana_seed_shop/         # Gameplay plugin: Gila's collected Mana Seed Shop on the Sandras after Mind's Eye Island (2x Gold + 2x Crystal Exchange tabs + native unlock banner)
│   ├── photo_mode/             # Gameplay plugin: free camera via ysx.camera v1 exclusive stage, full time pause/slow-mo (incl. Mana Sense timers & VFX), HUD filter & trilingual HUD
│   ├── exp_hud/                # Gameplay plugin: real-time EXP bar HUD built on ysx.ui v1 with screen-fade sync
│   ├── dana_karja/             # Sample plugin: model override + per-frame stack-matrix attachment offset (hot_toggle=0)
│   ├── god_mode/               # Gameplay plugin: player invulnerability via combat_assist.h & ysx.system (assist.combat)
│   └── one_hit_999999/         # Gameplay plugin: 999999 HP & guard-break damage via combat_assist.h & ysx.system (assist.combat)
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
  - `core_ui` (`"ysx.ui"` v1 / `"ysx.camera"` v1) manages the native 6th Item Menu `MOD` tab, the native 5-tab Title Screen `MOD` panel, a shared DX11 2D HUD renderer, 6 MTSDF UI font pixel shaders, HD icon atlas UV rescaling, and the shared camera arbitration & DXBC GPU pixel-level occlusion cone service (`photo_mode` and `smart_camera` coexist cleanly).
  - `core_world` (`"ysx.world"` v2) dynamically merges `t_event.tbl`, `t_map_info.tbl`, relocatable `#scp` patches (`.scpp`), and `.scene` JSONs using **revision-guarded rebuilds, `gen_<N>` generational transactional publishing, explicit ID conflict rejection, and language-aware base file resolution**.
- **Unified Priority VFS, Declarative Zero-DLL Packs & Parent-Child Hierarchy**
  - Hooks `FileStream::Open` and arbitrates `override/` files, declarative language-scoped rules (`vfs_when_lang` / `vfs_mount` / `vfs_alias` for zero-DLL asset/HD packs), and plugin VFS resolvers by `(priority DESC, mod_id ASC)` with multi-language prefix fallback and cross-language conflict auditing.
  - Supports `parent=<mod_id>` in `mod.ini`: groups child MODs immediately beneath their parent with tree indentation, visual connectors, and linked toggle cascading in both the `F8` panel and the native Title Screen MOD menu without altering VFS priority; `aob_scanner.cpp` caches unique `.text` pattern hits process-wide to avoid duplicate startup scans.
  - Kahn topological load order, cycle detection, `g_dep_gen` mid-batch abort on dependency failure, and a 4-state background reconcile scheduler (`Idle / Scheduled / Running / RunningPending`).
- **Dynamic Language Registry & Trilingual `F8` / Title Screen UI**
  - Generic Dynamic Language Registry (`src/lang_registry.cpp`) allocates custom language enums dynamically from `orig_max + 1` with tombstone revocation support (0 bytes patched when no language plugin registers).
  - In-process 5-tab `F8` panel with auto/manual `zh/en/ja` switching, a compact 1-line healthy core status bar on Tab 0 (expanding red errors only on failure), dragging, true freeze-frame pause, automatic DX11 device-change recovery, `WndProc` + `GetRawInputBuffer` input isolation, `QueryPerformanceCounter` clock compensation, and native `"ToTitle"` return-to-title; the Title Screen MOD menu shares the same toggle and diagnostic backend.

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
