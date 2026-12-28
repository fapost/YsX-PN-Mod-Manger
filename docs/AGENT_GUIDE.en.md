**English** | [简体中文](AGENT_GUIDE.md)

# AGENT_GUIDE — *Ys X: Proud Nordics* MOD Manager & Plugin Framework Maintenance Guide

> Audience: AI Agents and developers maintaining, debugging, extending, or packaging the framework.
> Target Game: Steam *Ys X: Proud Nordics* (NIS America edition).
> Maintenance baseline v1.9 · Core ABI v1 · Plugin API v13 · seven core services

## Maintenance entry point

Start with [progress](../PROGRESS.en.md), [audit findings](CODE_AUDIT_1_9.md), [acceptance](JOINT_TEST.md) and the [next steps](SDK_ROADMAP.md). Previous gameplay results apply to earlier builds. Changes since the audit baseline need R1–R5. Exclude arena, White Cat and the temporary F9 entry from runtime releases and live checks.

Some features use pattern scans. VFS still assumes function layout and save_core requires a particular EXE stamp, image size and fixed offsets. Keep the compatibility checks. A unique match alone cannot verify object layout or save safety.

- Start with bootstrap.log, then chs_mod.log. The host lives in mods/mod_manager and seven services live in core_mod.
- Preserve ABI layout. Check the size and pointer before using optional API v13 fields. See sdk/ysx_optional_api.h.
- For [saved items](../sdk/ysx_saved_item.md), separate ownership from read state. Cancel and automatic previews leave NEW intact. Loading a slot must not replay rewards. Cosmetic exemptions never discard map or persistent data requirements.
- F6 or Insert opens photo mode. F7 cycles through 1x, 5x, 10x and 20x. Shift multiplies camera movement by three. Verify input, time and HUD restoration after exiting.
- Use a clean output directory. Preserve player saves, settings and registrations. The source tree excludes localization payloads, translation plugin code and models. The framework packager does not bundle external assets. Both distributions share the same core. Only zh-CN adds the language package and its configuration.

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
4. **Shared Atomic Patch & Memory Safety (`sdk/ysx_patch_transaction.h`)**: `ysx_patch::IsReadable` excludes `PAGE_GUARD | PAGE_NOACCESS`; `ysx_patch::TightenExecPage` drops trampolines to `PAGE_EXECUTE_READ`; `ysx_patch::PatchTransaction` provides atomic commit & rollback.
5. **Dynamic Language Registry (`src/lang_registry.cpp`)**: Allocates custom language enums dynamically from `orig_max + 1` with tombstone revocation (`revoked = true`), patching 0 bytes when no language plugin registers.
6. **Core UI (`plugins/core_ui/plugin.cpp`, `"ysx.ui"` v1)**: Atomic 6-patch native Item Menu `MOD` tab with rollback on service registration failure, strict `mod_id` ownership on updates, refuses registration when degraded, and serialized HUD rendering. The registry lock is released before callbacks. Removal cancels queued layers and waits for an active callback on another thread.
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
