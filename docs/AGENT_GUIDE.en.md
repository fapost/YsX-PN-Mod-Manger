**English** | [简体中文](AGENT_GUIDE.md)

# AGENT_GUIDE — *Ys X: Proud Nordics* MOD Manager & Plugin Framework Maintenance Guide

> Audience: AI Agents and developers maintaining, debugging, extending, or packaging the framework.
> Target Game: Steam *Ys X: Proud Nordics* (NIS America edition).
> Maintenance baseline v1.9 · Core ABI v1 · Plugin API v13 · seven core services

## Maintenance entry point

Start with [progress](../PROGRESS.en.md), [audit findings](CODE_AUDIT_1_9.md), [acceptance](JOINT_TEST.md) and the [next steps](SDK_ROADMAP.md). Previous gameplay results apply to earlier builds. Changes since the audit baseline need R1–R5. Exclude arena, White Cat and the temporary F9 entry from runtime releases and live checks.

Some features use pattern scans. VFS still assumes function layout and save_core requires a particular EXE stamp, image size and fixed offsets. Keep the compatibility checks. A unique match alone cannot verify object layout or save safety.

- Start with `bootstrap.log`, then `chs_mod.log`. The host lives in `mods/mod_manager` (split across `mod_manager.cpp`, `mod_vfs.inc`, `mod_overlay.inc`) and seven services live in `core_mod`. `aob_scanner.cpp` caches unique `.text` pattern hits process-wide.
- Preserve ABI layout. Check the size and pointer before using optional API v13 fields (`sdk/ysx_optional_api.h`), and reuse shared helpers in `sdk/ysx_plugin_util.h`. Declarative zero-DLL packs support `vfs_when_lang` / `vfs_mount` / `vfs_alias` and `parent=<mod_id>` tree indentation with linked parent-child toggles.
- For [saved items](../sdk/ysx_saved_item.md), separate ownership from read state. Cancel and automatic previews leave NEW intact. Loading a slot must not replay rewards. Cosmetic exemptions never discard map or persistent data requirements. `ysx.save` also provides read-only vanilla flag/inventory queries (`read_vanilla_flag` / `read_vanilla_item_count`).
- Camera arbitration lives in `plugins/core_ui/camera_service.inc` (`ysx.camera` v1) + `dxbc_occlusion.h` (GPU pixel-level occlusion cone). `photo_mode` attaches exclusively to `ysx.camera` (F6/Insert to enter, Esc to exit, F7 cycles 1/5/10/20x speed, Shift ×3), and `smart_camera` yields automatically while Photo Mode is active.
- Use a clean output directory. Preserve player saves, settings and registrations. The source tree excludes external localization payloads, translation plugin code and models. The framework packager does not bundle external assets.

### Independent SDK check

Run from the repository root in an x64 Visual Studio Developer Command Prompt with Python 3.10 or later. The full CLI integration suite needs local game data and development fixtures.

```bat
python scripts/package_cpp_sdk.py release/YsX-Common-CPP-SDK.zip
cl /nologo /std:c++17 /EHsc /utf-8 /Isdk tests/saved_item_state_test.cpp
saved_item_state_test.exe
```

### Offline verification before deployment

Run from an x64 Visual Studio developer shell in the repository root. Use a fresh staging directory for every run. Core staging checks do not exercise the game.

```powershell
.\scripts\build.ps1
.\tests\run_state_tests.cmd
$stage = Join-Path $env:TEMP ("ysx-check-" + [guid]::NewGuid())
.\scripts\stage.ps1 -StageDir $stage -SrcBuild "$PWD\build"
python .\scripts\verify.py --game-dir $stage --build-dir .\build --mode core
```

## 1. Hard Invariants

1. **Zero Vanilla Overwrites**: Never modify `ysx_pn.exe`, `*.p3a`, `movie/`, `movie_jp/`, or `multilanguage/`. All changes operate strictly through `winmm.dll` and `YsX PN Mod/`.
2. **Preserve Growth Curves**: Never modify `t_status_base_define.tbl`.
3. **Four-Layer Decoupling**:
   - `winmm.dll` stays a pure thin proxy (`kernel32.dll` only) enforcing `"mod_manager"` as the sole core host ID.
   - `mod_manager\plugin.dll` is the locked core host (Core ABI v1, Plugin SDK API v13).
   - 7 core service MODs live under `YsX PN Mod\core_mod\` (`ui_core`, `save_core`, `system_core`, `content_core`, `world_core`, `character_core`, `lang_core`, `type=service` locked always-enabled).
   - Gameplay/content MODs follow **1 MOD = 1 optional `plugin.dll`** or declarative `world_patch.ini`, compiling against `sdk/` only.

## 2. Architecture Overview (v1.9)

1. **Versioned Core ABI (`sdk/ysx_core_abi.h`) & Race-Free Proxy (`src/winmm_proxy.cpp`)**: Uses `INIT_ONCE` for real `winmm.dll` loading, removes `FreeLibrary` from `DllMain(DLL_PROCESS_DETACH)`, calls `YsXCore_GetABIVersion()` + `YsXCore_BootstrapV1()`, and writes a fresh `YsX PN Mod\logs\bootstrap.log` on every launch.
2. **Service Registry & Authoritative Mod Enumeration (`sdk/ysx_mod_plugin.h` API v13, `src/mod_manager.cpp`)**: Rejects cross-MOD service overwrites, verifies active provider state in `get_service`, runs `CleanupModHostResources` in strict order (UI/HUD/World cleanup before service unregistration), and locks both `is_core` and `is_service` MODs always-enabled.
3. **Serialized Toggle Dispatcher & Dependency Abort (`src/mod_manager.cpp`)**: Dispatches `OnToggle` off-lock in topological order (disable reverse, enable forward), aborts remaining enables in a batch when `g_dep_gen` bumps on an upstream `FAILED` report, and recovers `ReconcileFallbackThread` via `g_reconcile_thread_active`. `EnsureD3DResources` tracks DX11 device recreation per frame.
4. **Shared Atomic Patch, AOB Cache & Plugin Helpers (`sdk/ysx_patch_transaction.h`, `sdk/ysx_plugin_util.h`, `src/aob_scanner.cpp`)**: `ysx_patch::IsReadable` excludes `PAGE_GUARD | PAGE_NOACCESS`; `TightenExecPage` drops trampolines to `PAGE_EXECUTE_READ`; `ysx_plugin_util.h` centralizes `ReportStatus`, `GetService`, `ResolveUiLang`, UTF-8 conversions, `ResolveRip`, `PatchRelJump`, `StageNearDetour` (with `claim_code_patch` + optional RIP relocation), `VerifyS1PeImage`, `FindMsvcRbTreeNode`, and `IsAlignedUserPtr`; `aob_scanner.cpp` caches unique `.text` pattern hits process-wide.
5. **Dynamic Language Registry & Declarative VFS (`src/lang_registry.cpp`, `src/mod_vfs.inc`)**: Allocates custom language enums dynamically from `orig_max + 1` with tombstone revocation (`revoked = true`), patching 0 bytes when no language plugin registers. Supports `vfs_when_lang` / `vfs_mount` / `vfs_alias` for zero-DLL language-scoped packs and `parent=<mod_id>` for tree indentation & linked parent-child toggles in F8 and the Title Screen MOD menu.
6. **Core UI (`plugins/core_ui/`, `"ysx.ui"` v1 / `"ysx.camera"` v1)**: Atomic 6-patch native Item Menu `MOD` tab, 5-tab native Title Screen & in-game Camp Main Menu (L3 / Middle Click) `MOD` panels (`title_mods.inc`, with Title VFX fade-out/restore), read-only sea chart/fade/text queries + native announce / ListMenu / shop hooks (`ui_queries.inc`), 6 MTSDF UI pixel shaders + HD icon atlas UV rescaling (`icon_uv_fix.h`), shared DX11 HUD rendering, and shared camera arbitration + raycast + DXBC GPU pixel-level occlusion (`camera_service.inc` / `dxbc_occlusion.h`).
7. **Core World (`plugins/core_world/plugin.cpp`, `"ysx.world"` v2)**: Runtime multi-MOD merger for `t_event.tbl`, `t_map_info.tbl`, relocatable `#scp` (`.scpp`), and `.scene` JSONs. Uses `g_registry_rev` / `g_built_rev`, generational `cache\core_world\<session>\gen_<N>\` transactional publishing (`CACHE_ROLLBACK` preserves previous generation on failure), explicit ID conflict rejection, active-owner filtering via `enumerate_effective_mods`, and language-aware base resolution.

## 3. Runbook

```powershell
# 1. Build all DLLs -> .\build\
powershell -ExecutionPolicy Bypass -File ".\scripts\build.ps1"

# 2. Deploy to game folder (close game first)
powershell -ExecutionPolicy Bypass -File ".\scripts\install.ps1" -GameDir "<GAME_ROOT>"

# 3. Automated verification
python .\scripts\verify.py --game-dir "<GAME_ROOT>" --build-dir ".\build" --mode installed

# 4. Package Release ZIP
powershell -ExecutionPolicy Bypass -File ".\scripts\package.ps1" -Version v1.9
```
