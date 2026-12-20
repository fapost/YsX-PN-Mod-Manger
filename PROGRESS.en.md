**English** | [简体中文](PROGRESS.md)

# YsX PN Mod Manager Development Progress

> Last Updated: 2026-12-20
> Current Version: v1.6 (Core ABI v1 + Plugin SDK API v6)
> Runtime Directory: `<GAME_ROOT>\YsX PN Mod\`

## 1. Hard Locks (Non-Negotiable Invariants)
- **Zero-Overwrite Policy**: Never modify vanilla `ysx_pn.exe`, `*.p3a`, `movie*`, `multilanguage\`, or any original game file.
- **No Stat-Growth Table Edits**: Never place `t_status_base_define.tbl` in any MOD `override\` directory.
- **Three-Layer Decoupling**: `winmm.dll` serves strictly as a thin proxy bootstrapper (zero graphics/UI/Shell imports); `mod_manager\plugin.dll` is the locked core host MOD; gameplay/visual features follow **1 MOD = 1 optional `plugin.dll`**, compiling against `sdk/` only.

## 2. Completed & Live-Verified Architecture & Features

### 1. v1.6 Three-Layer Decoupled Architecture (Core ABI v1 + Plugin SDK API v6)
- **Versioned Core ABI (`sdk/ysx_core_abi.h`)**: Exports only `YsXCore_GetABIVersion`, `YsXCore_BootstrapV1`, and `YsXCore_Shutdown` (unversioned legacy `YsXCore_Bootstrap` removed for a clean v1.6 baseline). Core module ID is hardcoded in `winmm.dll` and passed into the host so non-core MODs cannot forge `locked=1` in `mod.ini`.
- **Dedicated Bootstrap Log & Watchdog (`src/winmm_proxy.cpp`)**: Truncates and writes `YsX PN Mod\logs\bootstrap.log` on every launch (`[BOOT_BEGIN]` → `[CORE_ABI_OK]` → `[CORE_READY]` plus 3000ms timeout diagnostics), preventing stale error carryover or overwrites by `chs_mod.log`. `DllMain` never unloads the resident core DLL or invokes third-party plugin `Shutdown`.
- **Unified VFS, Cross-Language Conflict Audit & Dependency Graph (`src/mod_manager.cpp`, `src/vfs_hooks.cpp`)**: Hooks `FileStream::Open` (SEH-safe copy), arbitrates `override/` and plugin VFS resolvers by `(priority DESC, mod_id ASC)`, supports language-prefix fallback (`table_eng\` → `table\`, etc.) and cross-language fallback conflict detection, plus Kahn topological ordering, full-graph cycle detection, and atomic Overlay capability tracking.
- **Serialized Plugin Toggle Dispatcher & 4-State Reconcile Scheduler (`src/mod_manager.cpp`)**: All `OnToggle` entry points update `desired_enabled` + `desired_gen` and funnel through a single serialized dispatcher (reverse topo for disable, forward topo for enable), dropping stale generations and never holding manager or scheduler locks across third-party callbacks. Background reconciliation uses a mutex-guarded 4-state machine (`Idle` / `Scheduled` / `Running` / `RunningPending`).
- **Multilingual Auto-Detection & Trilingual `F8` UI (`src/mod_manager.cpp`)**: Supports `_zh`/`_en`/`_ja` names and descriptions plus `provides_lang` hints in `mod.ini`, auto-detects language via active localization MOD, game VFS language prefixes, or OS locale, and provides a header toggle button (`Lang: Auto / 简中 / Eng / 日本語`) persisted in `mods.cfg`.
- **Standalone Build & Verification Scripts (`scripts/`)**: Relative-path `build.ps1`, `install.ps1`, `package.ps1`, and `verify.py` (auto-locates VS, supports `--mode core / installed`).

### 2. Example Plugins (4)
- **`one_hit_999999\plugin.dll`** (✅ live-verified): Runtime 999,999 HP & armor-break damage with `F8` hot-toggle and degraded status reporting.
- **`god_mode\plugin.dll`** (✅ live-verified): Three non-overlapping hooks (`CStatus::AddHp`, `RecvDamage`, DoT) for player invincibility with `F8` hot-toggle and degraded status reporting.
- **`dana_karja\plugin.dll`** (✅ live-verified): Asset self-check + `AttachChildModel` dual probe + `SyncOneAttachment` stack-matrix weapon attachment offset tuning with rollback and caching.
- **`exp_hud\plugin.dll`** (✅ live-verified): `SetExpBarRatio` hook with real-time EXP numbers, level-up flash, floating `+EXP` popups, `requires_overlay=1`, and `config.ini` hot-reload.

### 3. `F8` DX11 MOD Manager Overlay & Input/Pause Isolation (✅ live-verified)
- Hidden by default; `F8` opens centered, supports dragging, releases `ClipCursor`, and restores `ShowCursor` count.
- Dual-layer mouse isolation (`Hook_WndProc` + `USER32.dll!GetRawInputBuffer` IAT hook) + true freeze-frame pause loop + `KERNEL32.dll!QueryPerformanceCounter` IAT hook + two-step confirmed "Return to Title".

## 3. Verified Hooks, AOBs & Struct Offsets

| Module / Purpose | Hook / Ref RVA | AOB Pattern / Key Offset | Notes |
| :--- | :--- | :--- | :--- |
| **One-Hit 999999 (HP)** | `OneHit999999_RecvDmg`<br>`0x0238754` (`+29`, 9B) | `41 0F 2F F8 76 05 BE 01 00 00 00 45 33 FF EB 0D ? ? ? ? ? ? ? 45 33 FF 41 8B F7 49 8B 5E 10 66 44 0F 6E D6` | Writes `esi = 999999` only when `victim->team != 0 && attacker->team == 0 && esi > 0` |
| **One-Hit 999999 (Break)** | `OneHit999999_DurDmg`<br>`0x0237B7F` (`+36`, 7B) | `44 39 7C 24 44 0F 85 ? ? ? ? 41 0F 2F F8 0F 86 ? ? ? ? F3 0F 10 46 1C 41 0F 2F C0 0F 86 ? ? ? ? 48 8B 06 44 0F 28 CF 44 0F 57 C9` | After `xmm7 > 0` and `[rsi+0x1C] > 0`, writes `xmm7 = 999999.0f` (`0x497423F0`) |
| **God Mode (Core HP)** | `GodMode_AddHp`<br>`0x03811F0` (5B) | `48 89 5C 24 10 57 48 83 EC 60 0F 29 7C 24 40 49 8B D8 44 0F 29 44 24 30 45 0F 57 C0 0F 28 F9 48 8B F9 4D 85 C0 74 ? 41 80 B8 90 16 00 00 00` | Zeroes `xmm1` when `r8->team == 0 && delta < 0`; preserves healing |
| **God Mode (Direct Popup)** | `GodMode_RecvDmg`<br>`0x023875D` (7B) | `45 0F 5B D2 48 85 DB 0F 84 ? ? ? ? 48 8B 03 48 8B CB FF 90 80 02 00 00 84 C0 0F 84 ? ? ? ? 48 8B 0D ? ? ? ? 8B 93 90 07 00 00` | Immediately follows `one_hit_999999` with zero overlap; zeroes `esi` and `xmm10` when `rdi->team == 0` |
| **God Mode (DoT Popup)** | `GodMode_DoT`<br>`0x023907D` (`+16`, 5B) | `F3 0F 2C F0 B8 01 00 00 00 C7 45 EF 00 00 80 3F 3B F0 0F 4C F0 80 BB 90 16 00 00 00` | Zeroes `esi` when `rbx->team == 0` |
| **Force Return to Title** | `ReturnToTitle_UI`<br>`0x05AFC16..0x05AFC4B` | `E8 ? ? ? ? 4C 8D 0D ? ? ? ? 48 8B 0D ? ? ? ? 48 81 C1 B8 E3 01 00 E8 ? ? ? ? 48 8B 0D ? ? ? ? 0F 57 C9 48 81 C1 B8 E3 01 00 E8 ? ? ? ?` | Dynamically resolves `"ToTitle"` sequence & `mgr = app + 0x1E3B8` |
| **Attachment Pre/Post** | `AttachChildModel` (`0x074B1C0`)<br>`0x074B212` & `0x074B21D` | `49 8B D0 48 8B CD E8 ? ? ? ? 48 8B E8 48 85 ED 0F 84 ? ? ? ? 80 3B 00 4C 8B 76 48` | Pre-hook stores `parent_node_name` in TLS; post-hook records `parent_node` and skeleton ownership |
| **Attachment Matrix Sync** | `SyncOneAttachment` (`0x074B7A0`)<br>Hook `0x074B891` (`+30`, 11B) | `0F 10 41 78 0F 29 45 30 0F 10 89 88 00 00 00 0F 29 4D 40 0F 10 81 98 00 00 00 0F 29 45 50 0F 10 89 A8 00 00 00 0F 29 4D 60 48 85 D2 74` | Mutates stack copy `[rbp+0x30..0x6F]` only; zero heap writes |
| **Raw Mouse Isolation** | IAT Hook | `USER32.dll!GetRawInputBuffer` | Drains raw input buffer and returns `0` while `F8` is open |
| **Pause Clock Compensation** | IAT Hook | `KERNEL32.dll!QueryPerformanceCounter` | Accumulates pause ticks into `g_paused_qpc_total`; spin-guard releases after >200 calls/frame |

### Verified Struct Layouts
- **`CBasicChara` Team Offset**: `+0x1690` (`uint8_t team`, `0` = player/ally, non-zero = enemy).
- **`Node` 4×4 Matrix (row-major)**: `M_local` `+0x38..+0x77`; `M_world` `+0x78..+0xB7` (`world_pos`: `+0xA8..+0xB4`).
- **`Attachment` (`0x20` bytes)**: `[+0x00] child_model`, `[+0x08] child_node`, `[+0x10] parent_node`, `[+0x18] override_mat_ptr`.
- **Skeleton Markers (`FindNode(root_node, ...)`)**: Karja/Dana contains `Null_BeltD01_Point_Scale`; Adol contains `Null_Saya_Sword_Anm`.

## 4. Build & Verification Commands
- Build all DLLs (outputs to `.\build\`):
  ```powershell
  powershell -ExecutionPolicy Bypass -File ".\scripts\build.ps1"
  ```
- Deploy to game directory (close game first):
  ```powershell
  powershell -ExecutionPolicy Bypass -File ".\scripts\install.ps1" -GameDir "<GAME_ROOT>"
  ```
- Run automated verification (`core` or `installed` mode):
  ```powershell
  python .\scripts\verify.py --game-dir "<GAME_ROOT>" --build-dir ".\build" --mode installed
  ```
- Package Release ZIP:
  ```powershell
  powershell -ExecutionPolicy Bypass -File ".\scripts\package.ps1" -Version v1.6
  ```
