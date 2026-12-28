**English** | [简体中文](PROGRESS.md)

# YsX PN Mod Manager Development Progress

> Baseline `7f5d4a0` plus the local v1.9 audit changes. [Documentation](docs/README.md) · [Audit](docs/CODE_AUDIT_1_9.md)
> Current Baseline: **v1.9 (Core ABI v1 + Plugin SDK API v13 + 7 Core Services under `core_mod/`)**
> Runtime Directory: `<GAME_ROOT>\YsX PN Mod\`
> Detailed Roadmap & Live Acceptance Checklist: [`docs/SDK_ROADMAP.md`](docs/SDK_ROADMAP.md) · [`docs/JOINT_TEST.md`](docs/JOINT_TEST.md)

## 1. Hard Locks
- **Zero Vanilla Overwrites**: Never modify `ysx_pn.exe`, `*.p3a`, `movie*`, `multilanguage\`, or any original game file.
- **Preserve Growth Curves**: Never modify `t_status_base_define.tbl` in any MOD `override\`.
- **Four-Layer Decoupling**: `winmm.dll` stays a pure thin proxy (`kernel32.dll` only); `mod_manager\plugin.dll` is the locked core host; **7 core service MODs** (`ui_core`, `save_core`, `system_core`, `content_core`, `world_core`, `character_core`, `lang_core`) live under `YsX PN Mod\core_mod\` (`type=service`); gameplay/content MODs follow **1 MOD = 1 optional `plugin.dll`** or declarative manifests and compile against `sdk/` only.

## 2. Implemented architecture and modules

### 1. Host & 7 Core Services (Built, Deployed & Offline-Verified)
- **`mod_manager`** (Core ABI v1 / Host API v13): Unified priority VFS arbitration, dynamic multi-language registry, code-patch range reservation, global hotkey registry, save-package enumeration, trilingual 5-tab `F8` diagnostics panel (`MODs / IDs / Owners / Deps / IO·Save`), and trilingual save-dependency confirmation prompts.
- **`ui_core`** (`ysx.ui` v1 / `ysx.item_image` v1): Native 6th Item Menu `MOD` tab (atomic `PatchTransaction` + empty-shop guard), shared DX11 2D HUD renderer, and WIC custom item icon preview.
- **`save_core`** (`ysx.save` v1): Save-embedded `YSXPNM01`/`YSXPNB01` extension + SHA-256 sidecar backup + `@manifest/` dependency tracking + missing-package protection & required-map blocking + trilingual prompts + runtime handle bridge.
- **`system_core`** (`ysx.system` v1): Standalone ability permission service supporting unlock-gated and standalone (`assist.combat`) abilities, map/zone policies (`inherit`/`deny_external`/`allow_list`), deny-wins overlap resolution, temporary grants, and automatic session-reset cleanup.
- **`content_core`** (`ysx.content` / `ysx.media` / `ysx.music` / `ysx.motion` v1): Automatic persistent IDs (characters/models/actions/items/media), generational table synthesis, Media Foundation BGM mixer, and runtime per-package failure quarantine + recalculation.
- **`world_core`** (`ysx.world` v2 / `ysx.registration` v1): Transactional generational publisher for events, maps, relocatable `#scp` (`.scpp`), `.scene` JSONs, and `systems.ini` wall-run rules, with runtime per-package quarantine and F8 diagnostics export.
- **`character_core`** (`ysx.character` v1): Standalone character model routing, costume slot ownership, and missing-asset blocking.
- **`lang_core`** (`ysx.lang` / `ysx.word` v1): Multi-language pack discovery and unified word catalogues with per-key fallback and control-marker validation.

### 2. Sample Plugins (5) & Unified Python SDK CLI
- Sample plugins: `exp_hud`, `dana_karja`, `god_mode` (`assist.combat` gated), `one_hit_999999` (`assist.combat` gated), and `photo_mode` (trilingual HUD + host hotkey registration).
- Python SDK & `scripts/ysx.py`: `build`, `check` (read-only preflight + `--profile` + quarantine), `explain`, `pack`, `test --with-cpp`, FCV font-metrics audit, non-coaxial motion retargeting + FK diagnostics, motion slicing, and P3 combat log reporting.

## Acceptance and packaging

Earlier gameplay and localization checks passed for the tested builds. The local audit changes have passed a clean build, 12 state test executables, standalone system_core and Python registry tests, and 24 staged core checks. The two fixture-dependent publication and quarantine programs were compiled only. Six C6320 warnings remain. In-game checks R1–R5 are pending for these changes. Arena and White Cat remain test references only.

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
