**English** | [简体中文](PROGRESS.md)

# YsX PN Mod Manager Development Progress

> Official Release: **v1.0** (Architecture Baseline: **Host v1.9 + Core ABI v1 + Plugin SDK API v13 + 7 Core Services under `core_mod/`**) · [Documentation](docs/README.md) · [Audit](docs/CODE_AUDIT_1_9.md)
> Runtime Directory: `<GAME_ROOT>\YsX PN Mod\`
> Detailed Roadmap & Live Acceptance Checklist: [`docs/SDK_ROADMAP.md`](docs/SDK_ROADMAP.md) · [`docs/JOINT_TEST.md`](docs/JOINT_TEST.md)

## 1. Hard Locks
- **Zero Vanilla Overwrites**: Never modify `ysx_pn.exe`, `*.p3a`, `movie*`, `multilanguage\`, or any original game file.
- **Preserve Growth Curves**: Never modify `t_status_base_define.tbl` in any MOD `override\`.
- **Four-Layer Decoupling**: `winmm.dll` stays a pure thin proxy (`kernel32.dll` only); `mod_manager\plugin.dll` is the locked core host; **7 core service MODs** (`ui_core`, `save_core`, `system_core`, `content_core`, `world_core`, `character_core`, `lang_core`) live under `YsX PN Mod\core_mod\` (`type=service`); gameplay/content MODs follow **1 MOD = 1 optional `plugin.dll`** or declarative manifests and compile against `sdk/` only.

## 2. Implemented architecture and modules

### 1. Host & 7 Core Services (Built, Deployed & Offline-Verified)
- **`mod_manager`** (Core ABI v1 / Host API v13): Split cleanly into `mod_manager.cpp` + `mod_vfs.inc` + `mod_overlay.inc`; unified priority VFS arbitration with declarative zero-DLL rules (`vfs_when_lang` / `vfs_mount` / `vfs_alias`), `parent=<mod_id>` tree indentation & linked parent-child toggle, process-wide AOB scan caching, dynamic multi-language registry, code-patch range reservation, global hotkey registry, trilingual 5-tab `F8` panel (compact 1-line healthy core bar on Tab 0) + Title Screen MOD bridge, and trilingual save-dependency prompts.
- **`ui_core`** (`ysx.ui` v1 / `ysx.camera` v1 / `ysx.item_image` v1): Native 6th Item Menu `MOD` tab, native 5-tab Title Screen & in-game Main Menu (L3 / Middle Click) `MOD` panels (with Title VFX fade-out/restore and child tree prefixes), shared DX11 2D HUD renderer, WIC icon preview, read-only sea chart / screen-fade / text queries + native announce / ListMenu / shop extensions (`ui_queries.inc` & `title_mods.inc`), 6 MTSDF UI pixel shaders + HD icon atlas UV rescaling (`icon_uv_fix.h`), and shared camera arbitration + raycast + DXBC GPU pixel-level occlusion cone (`camera_service.inc` / `dxbc_occlusion.h`).
- **`save_core`** (`ysx.save` v1): Save-embedded `YSXPNM01`/`YSXPNB01` extension + SHA-256 sidecar backup + `@manifest/` dependency tracking + missing-package protection & required-map blocking + trilingual prompts + read-only vanilla flag/inventory queries (`read_vanilla_flag` / `read_vanilla_item_count`) + `SaveShare.exe` bridge + runtime handle bridge.
- **`system_core`** (`ysx.system` v1): Standalone ability permission service supporting unlock-gated and standalone (`assist.combat`) abilities, map/zone policies (`inherit`/`deny_external`/`allow_list`), deny-wins overlap resolution, temporary grants, and automatic session-reset cleanup.
- **`content_core`** (`ysx.content` / `ysx.media` / `ysx.music` / `ysx.motion` v1): Automatic persistent IDs (characters/models/actions/items/media), generational table synthesis, Media Foundation BGM mixer, and runtime per-package failure quarantine + recalculation.
- **`world_core`** (`ysx.world` v2 / `ysx.registration` v1): Transactional generational publisher for events, maps, relocatable `#scp` (`.scpp`), `.scene` JSONs, and `systems.ini` wall-run rules, with runtime per-package quarantine and F8 diagnostics export.
- **`character_core`** (`ysx.character` v1): Standalone character model routing, costume slot ownership, and missing-asset blocking.
- **`lang_core`** (`ysx.lang` / `ysx.word` v1): Multi-language pack discovery and unified word catalogues with per-key fallback and control-marker validation.

### 2. Optional Gameplay Plugins (9, sharing `sdk/ysx_plugin_util.h`) & Unified Python SDK CLI
- Gameplay plugins: `smart_camera` (corner stabilization, spring-arm & GPU pixel-level multi-layer occlusion via `ysx.camera` v1), `fish_tracker` (sea chart penguin-feeding tracker via `ysx.ui` + `ysx.save`), `free_materials` (dual-AOB hot-toggle zero-material upgrades/exchanges, 131 KB DLL), `mana_seed_shop` (2-tab Gold 2x sell / Crystal Exchange 2x refine shop at Gila on the Sandras after Mind's Eye Island, with native unlock banner and hot-toggle safety), `photo_mode` (`ysx.camera` v1 exclusive stage + full time pause/slow-mo incl. Mana Sense timers/VFX + HUD filter + trilingual HUD + clean `YsXMod_Shutdown`), `exp_hud` (`ysx.ui` v1 with screen-fade sync), `dana_karja`, `god_mode` & `one_hit_999999` (`combat_assist.h` + `ysx.system` `assist.combat`).
- Python SDK & `scripts/ysx.py`: `build`, `check` (read-only preflight + `--profile` + quarantine), `explain`, `pack`, `test --with-cpp`, FCV font-metrics audit, non-coaxial motion retargeting + FK diagnostics, motion slicing, and P3 combat log reporting.

## Acceptance and packaging

Earlier gameplay checks passed for the tested builds. The **v1.0 official release** baseline (including `mana_seed_shop`, in-game Camp MOD entry, Title VFX fade-out/restore, Photo Mode Mana Sense pause/slow-mo, and shared `ysx_plugin_util.h` primitives) passes a 0-warning full build (`winmm.dll` + `mod_manager` + 16 plugins + 6 MTSDF shaders) and all **18 C++ offline test suites** in `tests/run_state_tests.cmd`. The standalone `hd_jp` Japanese HD Pack (`YsX_PN_HD_JP_v1.0.zip`) is marked **not yet fully playtested** and defaults to disabled. Arena and White Cat remain test references only.

**Single-build offline candidate.** See the [phase review](docs/COMPAT_OFFLINE.md). S1 matched 49 rules and 23 dynamic language probes. The host adds startup preflight and an optional API v13 query. The save bridge checks the complete digest and all 19 sites. Release remains blocked pending in-game checks and a second genuine build.

## 3. Build, Deploy & Verify Commands

```powershell
# Build all DLLs -> .\build\
powershell -ExecutionPolicy Bypass -File ".\scripts\build.ps1"

# Deploy to game folder (close game first)
powershell -ExecutionPolicy Bypass -File ".\scripts\install.ps1" -GameDir "<GAME_ROOT>"

# PE/ABI/SHA-256 verification + unified SDK check & full Python/C++ offline regression
python .\scripts\verify.py --game-dir "<GAME_ROOT>" --build-dir ".\build" --mode core
python .\scripts\ysx.py check --game "<GAME_ROOT>" --strict
python .\scripts\ysx.py test --game "<GAME_ROOT>" --with-cpp

# Package Release ZIP
powershell -ExecutionPolicy Bypass -File ".\scripts\package.ps1" -Version v1.9
```
