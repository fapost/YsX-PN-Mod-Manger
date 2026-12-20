**English** | [简体中文](AGENT_GUIDE.md)

# AGENT_GUIDE — *Ys X: Proud Nordics* MOD Manager & Plugin Framework Maintenance Guide

> Audience: Developers and AI agents maintaining the host, troubleshooting bugs, adapting to game updates, developing plugins, or packaging releases.
> Target Game: *Ys X: Proud Nordics* (Steam / NIS America edition).
> Last Updated: 2026-12-20 (v1.6 / Core ABI v1 / Plugin SDK API v6)

## 1. Hard Invariants (Never Violate)

Before making any changes, **always follow these rules**:

1. **Zero Overwrite of Vanilla Files**: Never modify `ysx_pn.exe`, `*.p3a`, `movie/`, `movie_jp/`, or `multilanguage/`. All modifications must operate strictly via the sideloaded `winmm.dll` proxy and `YsX PN Mod/`.
2. **Never Edit Stat Growth Tables**: Never place or modify `t_status_base_define.tbl` in any MOD `override/`.
3. **Three-Layer Decoupling**:
   - `winmm.dll` is strictly a thin proxy and core bootstrapper (zero D3D11/DXGI/GDI/Shell/User32 imports), hardcoding and passing the authoritative core ID (`"mod_manager"`).
   - `mod_manager\plugin.dll` is the locked, always-resident core host MOD (Core ABI v1).
   - Gameplay/visual/HUD features follow **1 MOD = 1 optional `plugin.dll`**, compiling against `sdk/` only.

## 2. Architecture Notes

1. **Versioned Core ABI (`sdk/ysx_core_abi.h`)**:
   - `winmm.dll` invokes `YsXCore_GetABIVersion()` and `YsXCore_BootstrapV1(const YsXCoreBootstrapParams*)`, rejects mismatched ABI versions, and truncates/refreshes `YsX PN Mod\logs\bootstrap.log` on every launch (`[BOOT_BEGIN]` → `[CORE_ABI_OK]` → `[CORE_READY]`).
   - v1.6 is the first official Core ABI v1 baseline and intentionally omits the unversioned legacy `YsXCore_Bootstrap` export to prevent mixed-ABI mismatches.
2. **Serialized Plugin Toggle Dispatcher & 4-State Reconcile Scheduler (`src/mod_manager.cpp`)**:
   - All `OnToggle` entry points (F8 click, F8 rescan, startup failure cascade, Overlay capability change, background/Present reconcile) update per-plugin `desired_enabled` and increment `desired_gen`, then drain via `DrainPluginToggleDispatcher()` in topological dependency order (reverse topo for disable, forward topo for enable).
   - Stale notifications whose `generation` was superseded are dropped before invocation; neither `g_mods_mtx` nor the scheduler mutex is ever held during third-party `OnToggle` callbacks. Background reconciliation uses a mutex-guarded 4-state machine (`Idle` / `Scheduled` / `Running` / `RunningPending`).
3. **Multilingual Auto-Detection (`src/mod_manager.cpp`)**:
   - `mod.ini` supports `name_zh`/`name_en`/`name_ja`, `desc_zh`/`desc_en`/`desc_ja` (and `description_*` / `_jp` aliases), plus `provides_lang=zh|en|ja`.
   - When `ui_lang=auto`, resolution order is: active localization MOD `provides_lang` → VFS-detected game language prefix (`table_jp\`/`table_eng\`, etc.) → OS UI language fallback. Users can also cycle language manually from the F8 header button (persisted in `mods.cfg`).
4. **Standalone Plugin SDK (`sdk/ysx_mod_plugin.h`, API v6)**:
   - Plugins share `scan_text` (strict unique AOB matching), `alloc_near_exec` (±2GB RWX trampoline allocation), `register_present_callback`, `register_vfs_resolver`, `report_status`, `get_host_cap_flags`, and unified logging via `YsXModHostAPI`.
   - **Threading Contracts**: `YsXMod_EarlyInit` / `YsXMod_Init` run synchronously on the main thread before `WinMain`; `YsXMod_OnToggle` is serialized by the host dispatcher but may be invoked from UI, Present, or worker threads (must be thread-safe; use atomics/internal locks and never touch the D3D11 immediate context directly inside `OnToggle`); `YsXMod_Present_Fn` runs on the DX11 render thread; `YsXMod_VfsResolve_Fn` may be called concurrently from any game I/O thread.

## 3. Directory & Artifact Layout

### Runtime (Game Root, alongside `ysx_pn.exe`)
- `winmm.dll`: Thin proxy bootstrapper (delete or rename to `winmm.dll.off` to restore 100% vanilla).
- `YsX PN Mod/`:
  - `mods.cfg`: UI language preference (`ui_lang`) and per-MOD enable flags (`1=enabled`, `0=disabled`, atomic write)
  - `mods/mod_manager/`: Core host MOD (`plugin.dll` + minimal multilingual `mod.ini`, always active)
  - `mods/<id>/`: Independent MOD folder (`mod.ini`, `override/`, optional `plugin.dll`)
  - `logs/bootstrap.log`: Dedicated proxy bootstrap/ABI/timeout diagnostic log (refreshed every launch)
  - `logs/chs_mod.log`: Core manager and plugin runtime log

### Repository Layout
- `sdk/`: `ysx_core_abi.h` (Core ABI v1), `ysx_mod_plugin.h` (Plugin SDK v6), `ysx_overlay_quad.h` (D3D11 overlay helper & `D3D11StateGuard`)
- `src/`: `winmm_proxy.cpp`, `winmm.def`, `aob_scanner.cpp`, `chs_mod_core.h`, `vfs_hooks.cpp`, `mod_manager.cpp`
- `plugins/`: `mod_manager` manifest plus `one_hit_999999`, `god_mode`, `dana_karja`, and `exp_hud` example plugins
- `scripts/`: `build.ps1`, `install.ps1`, `package.ps1`, `verify.py` (relative paths only; zero local paths)

## 4. Core Hooks, IAT & Struct Quick Reference

> **Important**: All game code hooks use strict unique AOB scanning (`match_count == 1`) in `.text`; RVAs below are reference anchors only.

### A. Core Host & Control Layer (`src/mod_manager.cpp`, `src/vfs_hooks.cpp`)
| Feature | Entry / Ref RVA | AOB / Import Symbol | Key Behavior |
| :--- | :--- | :--- | :--- |
| **Generic VFS Bypass** | `FileStream::Open` | `vfs_open_call_0x7e05e2` | Arbitrates `override/` and plugin VFS resolvers by `(priority DESC, mod_id ASC)`, with language-prefix fallback, VFS language detection, and cross-language conflict audit |
| **Force Return to Title** | `ReturnToTitle_UI`<br>`0x05AFC16..0x05AFC4B` | `E8 ? ? ? ? 4C 8D 0D ? ? ? ? 48 8B 0D ? ? ? ? 48 81 C1 B8 E3 01 00 E8 ? ? ? ? 48 8B 0D ? ? ? ? 0F 57 C9 48 81 C1 B8 E3 01 00 E8 ? ? ? ?` | Dynamically resolves `prep`, `"ToTitle"`, `app_slot`, `queue`, `flush` (`xmm1=0.0f`), `mgr = app + 0x1E3B8` |
| **Raw Mouse Isolation** | IAT Hook | `USER32.dll!GetRawInputBuffer` | Drains buffer and returns `0` while `F8` is open; paired with `Hook_WndProc` blocking mouse messages and `WM_INPUT` |
| **Pause Clock Compensation** | IAT Hook | `KERNEL32.dll!QueryPerformanceCounter` | Accumulates pause ticks into `g_paused_qpc_total`; spin-guard releases after >200 calls/frame |
| **Freeze-Frame True Pause** | `Hook_Present` | DXGI SwapChain vtable `[8]` | Captures `frozen_back` on `F8` open; pumps messages + `CopyResource` + redraws panel in a 60Hz VSync loop |

### B. Real-Time Attachment Offset (`plugins/dana_karja/plugin.cpp`)
| Hook Point | Ref RVA | AOB / Offset | Notes |
| :--- | :--- | :--- | :--- |
| `AttachChildModel` Dual Probe | `0x074B212` (pre)<br>`0x074B21D` (post) | `49 8B D0 48 8B CD E8 ? ? ? ? 48 8B E8 48 85 ED 0F 84 ? ? ? ? 80 3B 00 4C 8B 76 48` | Pre-hook saves `r8` (`parent_node_name`) to TLS; post-hook identifies skeleton via `FindNode` and records `(parent_node, child_model)` |
| `SyncOneAttachment` Stack Matrix | `0x074B891` (`base+30`, 11B) | `0F 10 41 78 0F 29 45 30 0F 10 89 88 00 00 00 0F 29 4D 40 0F 10 81 98 00 00 00 0F 29 45 50 0F 10 89 A8 00 00 00 0F 29 4D 60 48 85 D2 74` | Executes original 11B then mutates stack copy `[rbp+0x30..0x6F]` only; zero heap writes |

Verified struct offsets:
- **`CBasicChara` Team Offset**: `+0x1690` (`uint8_t team`, `0` = player/ally, non-zero = enemy).
- **`Node` (row-major 4×4)**: `M_local` = `+0x38..+0x77` (`local_pos` = `+0x68/+0x6C/+0x70`); `M_world` = `+0x78..+0xB7` (`world_pos` = `+0xA8/+0xAC/+0xB0`).
- **`Attachment` (`0x20` B)**: `+0x00 child_model`, `+0x08 child_node`, `+0x10 parent_node`, `+0x18 override_mat_ptr`.
- **Skeleton Markers**: Karja/Dana has `Null_BeltD01_Point_Scale` and lacks `Null_Saya_Sword_Anm`; Adol is the opposite.

### C. Combat Damage & Invincibility (`one_hit_999999` & `god_mode`)
| Hook Point | Ref RVA | Byte Range | Notes |
| :--- | :--- | :--- | :--- |
| `OneHit999999_RecvDmg` | `0x0238754` | `0x0238754..0x023875C` (9B) | `victim->team != 0 && attacker->team == 0 && esi > 0` → `esi = 999999` |
| `OneHit999999_DurDmg` | `0x0237B7F` | `0x0237B7F..0x0237B85` (7B) | Armor durability damage `xmm7 = 999999.0f` (`0x497423F0`) |
| `GodMode_AddHp` | `0x03811F0` | `0x03811F0..0x03811F4` (5B) | `CStatus::AddHp` interception (`r8->team == 0 && xmm1 < 0` → `xmm1 = 0`), preserves healing |
| `GodMode_RecvDmg` | `0x023875D` | `0x023875D..0x0238763` (7B) | Immediately after `OneHit999999_RecvDmg` with zero overlap; zeroes direct damage popups |
| `GodMode_DoT` | `0x023907D` | `0x023907D..0x0239081` (5B) | Zeroes poison/burn DoT popups on player |

## 5. Practical Pitfalls

1. **x64 Trampoline Crashes — Enforce 16-Byte Dynamic Stack Alignment**: In naked assembly trampolines calling C helpers, align with `push rbp; mov rbp, rsp; and rsp, -16; sub rsp, 0x20` and save volatile XMM registers.
2. **Never Mutate `RightHand_Point` `local_pos` in `AttachChildModel`**: Skeletal animation overwrites it every frame; hook `SyncOneAttachment` and mutate the stack matrix copy instead.
3. **Never Write Cached `pnode` Raw Pointers from External Threads**: Scene transitions reuse memory pools; `YsXMod_OnToggle` should only flip atomic flags.
4. **Raw Mouse Isolation**: Always pair `Hook_WndProc` with `USER32.dll!GetRawInputBuffer` draining while `F8` is open.
5. **DX11 BackBuffer RTV & Multi-Plugin Hook Coexistence**: Never hold a BackBuffer RTV across frames without hooking `ResizeBuffers`; keep `one_hit_999999` and `god_mode` byte ranges strictly non-overlapping.
6. **PowerShell 5.1 Encoding**: Save `.ps1` scripts as pure ASCII or UTF-8 with BOM.

## 6. Common Runbook

```powershell
# 1. Standalone build (outputs to .\build\)
powershell -ExecutionPolicy Bypass -File ".\scripts\build.ps1"

# 2. Deploy to game directory (close game first)
powershell -ExecutionPolicy Bypass -File ".\scripts\install.ps1" -GameDir "<GAME_ROOT>"

# 3. Run automated verification (core / installed)
python .\scripts\verify.py --game-dir "<GAME_ROOT>" --build-dir ".\build" --mode installed

# 4. Package Release ZIP
powershell -ExecutionPolicy Bypass -File ".\scripts\package.ps1" -Version v1.6
```
