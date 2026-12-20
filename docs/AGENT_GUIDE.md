[English](AGENT_GUIDE.en.md) | **简体中文**

# AGENT_GUIDE — *Ys X: Proud Nordics* MOD 管理器与插件框架维护手册

> 适用对象：后续接手维护、排查 Bug、适配游戏更新、开发新 MOD 插件或重新打包的 AI Agent / 开发者。
> 游戏目标：Steam 版 *Ys X: Proud Nordics*（NIS America 版）。
> 最后更新：2026-12-20（v1.6 / Core ABI v1 / Plugin SDK API v6）

## 1. 不可违反的核心约束（Hard Invariants）

在执行任何修改前，**必须遵守以下规则**：

1. **零覆盖原版文件**：严禁修改游戏根目录下的 `ysx_pn.exe`、`*.p3a`、`movie/`、`movie_jp/`、`multilanguage/`。所有改动仅通过旁路代理 `winmm.dll` 与 `YsX PN Mod/` 目录生效。
2. **不改成长曲线**：禁止修改 `t_status_base_define.tbl`。
3. **三层解耦红线**：
   - `winmm.dll` 仅作为轻量代理与核心引导器（零 D3D11/DXGI/GDI/Shell/User32 导入），硬编码并下发唯一权威核心 ID（`"mod_manager"`）。
   - `mod_manager\plugin.dll` 作为强加载不可禁用的核心宿主 MOD（Core ABI v1）。
   - 具体玩法/外观/HUD 功能遵循 **1 MOD = 1 可选 `plugin.dll`**，插件编译仅依赖独立 `sdk/`。

## 2. 架构设计说明

1. **版本化 Core ABI (`sdk/ysx_core_abi.h`)**：
   - `winmm.dll` 调用 `YsXCore_GetABIVersion()` 与 `YsXCore_BootstrapV1(const YsXCoreBootstrapParams*)` 引导核心管理器，拒绝不兼容版本，并在每次启动时截断刷新独立 `YsX PN Mod\logs\bootstrap.log`（记录 `[BOOT_BEGIN]` → `[CORE_ABI_OK]` → `[CORE_READY]`）。
   - v1.6 作为首个正式 Core ABI v1 基线，不再导出无版本号的旧版 `YsXCore_Bootstrap`，防止新旧 DLL 混装误调用。
2. **统一串行插件开关分发器与 4 状态同步调度 (`src/mod_manager.cpp`)**：
   - 所有 `OnToggle` 触发入口（F8 点击、F8 重扫、启动失败级联、Overlay 能力变更、后台/Present 状态同步）统一更新每个插件的 `desired_enabled` 与递增 `desired_gen`，由单一串行分发器 `DrainPluginToggleDispatcher()` 按依赖顺序（先反向关闭、再正向开启）派发。
   - 派发前校验代次并丢弃过期通知，调用第三方 `OnToggle` 时**绝不持有 `g_mods_mtx` 或调度锁**；后台同步采用短锁保护的 4 状态机（`Idle` / `Scheduled` / `Running` / `RunningPending`）。
3. **多语言自动识别 (`src/mod_manager.cpp`)**：
   - `mod.ini` 支持 `name_zh`/`name_en`/`name_ja`、`desc_zh`/`desc_en`/`desc_ja`（兼容 `description_*` 和 `_jp`）及 `provides_lang=zh|en|ja`。
   - `ui_lang=auto` 按“已生效语言包 MOD 的 `provides_lang` → VFS 检测到的游戏语言前缀（`table_jp\`/`table_eng\` 等）→ 系统 UI 语言”顺序自动解析，用户也可在 F8 标题栏手动切换并持久化至 `mods.cfg`。
4. **独立插件 SDK (`sdk/ysx_mod_plugin.h`, API v6)**：
   - 插件通过 `YsXModHostAPI` 复用宿主的 `scan_text`（严格唯一 AOB 扫描）、`alloc_near_exec`（±2GB 近距 RWX 跳板分配）、`register_present_callback`、`register_vfs_resolver`、`report_status`、`get_host_cap_flags` 与统一日志。
   - **线程约束**：`YsXMod_EarlyInit` / `YsXMod_Init` 在主线程 `WinMain` 前同步执行；`YsXMod_OnToggle` 由单一串行分发器在不同触发线程调用，插件实现必须线程安全（使用原子标志/内部锁，勿在 `OnToggle` 内直接操作 D3D11 Context）；`YsXMod_Present_Fn` 在 DX11 渲染线程执行；`YsXMod_VfsResolve_Fn` 可在任意游戏 I/O 线程并发调用。

## 3. 目录与产物结构

### 运行时（游戏根目录，与 `ysx_pn.exe` 同级）
- `winmm.dll`：轻量代理与核心引导器（删掉或改名为 `winmm.dll.off` 即还原纯原版）。
- `YsX PN Mod/`：
  - `mods.cfg`：界面语言偏好（`ui_lang`）与各 MOD 开关配置（`1=启用`，`0=关闭`，原子落盘写入）
  - `mods/mod_manager/`：核心宿主 MOD（`plugin.dll` + 精简多语言 `mod.ini`，强制常驻不可禁用）
  - `mods/<id>/`：独立 MOD 目录（`mod.ini`、`override/`、可选 `plugin.dll`）
  - `logs/bootstrap.log`：代理层每次启动刷新的独立引导/ABI/超时诊断日志
  - `logs/chs_mod.log`：核心管理器与插件运行日志

### 仓库源码布局
- `sdk/`：`ysx_core_abi.h`（Core ABI v1）、`ysx_mod_plugin.h`（Plugin SDK v6）、`ysx_overlay_quad.h`（D3D11 叠加层工具与 `D3D11StateGuard`）
- `src/`：`winmm_proxy.cpp`、`winmm.def`、`aob_scanner.cpp`、`chs_mod_core.h`、`vfs_hooks.cpp`、`mod_manager.cpp`
- `plugins/`：`mod_manager` 清单及 `one_hit_999999`、`god_mode`、`dana_karja`、`exp_hud` 四个示例插件源码
- `scripts/`：`build.ps1`、`install.ps1`、`package.ps1`、`verify.py`（全相对路径，零本地目录硬编码）

## 4. 核心 Hook、IAT 与结构体数据速查

> **重要**：所有游戏代码 Hook 均通过 `scan_text` 在 `.text` 段做 **AOB 唯一匹配**（`match_count == 1`），注释里的 RVA 仅作参考锚点。

### A. 核心宿主与控制层（`src/mod_manager.cpp`, `src/vfs_hooks.cpp`）
| 功能 | 入口 / 参考 RVA | AOB / 导入符号 | 关键行为 |
| :--- | :--- | :--- | :--- |
| **通用 VFS 旁路** | `FileStream::Open` | `vfs_open_call_0x7e05e2` | 统一按 `(priority DESC, mod_id ASC)` 仲裁 `override/` 与插件 VFS 解析器，支持语言前缀回退、游戏语言探测与跨语言回退冲突审计 |
| **强制回标题** | `ReturnToTitle_UI`<br>`0x05AFC16..0x05AFC4B` | `E8 ? ? ? ? 4C 8D 0D ? ? ? ? 48 8B 0D ? ? ? ? 48 81 C1 B8 E3 01 00 E8 ? ? ? ? 48 8B 0D ? ? ? ? 0F 57 C9 48 81 C1 B8 E3 01 00 E8 ? ? ? ?` | 动态解析 `prep`, `"ToTitle"`, `app_slot`, `queue`, `flush` (`xmm1=0.0f`), `mgr = app + 0x1E3B8` |
| **鼠标原始输入断流** | IAT Hook | `USER32.dll!GetRawInputBuffer` | `F8` 打开期间抽空缓冲并返回 `0`，配合 `Hook_WndProc` 拦截全部鼠标消息与 `WM_INPUT` |
| **暂停时钟补偿** | IAT Hook | `KERNEL32.dll!QueryPerformanceCounter` | 累加暂停 tick 至 `g_paused_qpc_total`，每帧 >200 次自动放行防死锁 |
| **冻结帧真暂停** | `Hook_Present` | DXGI SwapChain vtable `[8]` | `F8` 打开时拷贝 `frozen_back`，在 60Hz VSync 循环内处理消息 + `CopyResource` + 重绘面板 |

### B. 角色挂点实时偏移（`plugins/dana_karja/plugin.cpp`）
| Hook 点 | 参考 RVA | AOB / 偏移 | 说明 |
| :--- | :--- | :--- | :--- |
| `AttachChildModel` 双探针 | `0x074B212`（前）<br>`0x074B21D`（后） | `49 8B D0 48 8B CD E8 ? ? ? ? 48 8B E8 48 85 ED 0F 84 ? ? ? ? 80 3B 00 4C 8B 76 48` | 前钩子保存 `r8` (`parent_node_name`) 到 TLS；后钩子调用动态解析的 `FindNode` 区分角色，记录 `(parent_node, child_model)` |
| `SyncOneAttachment` 栈矩阵 | `0x074B891`（`base+30`, 11B） | `0F 10 41 78 0F 29 45 30 0F 10 89 88 00 00 00 0F 29 4D 40 0F 10 81 98 00 00 00 0F 29 45 50 0F 10 89 A8 00 00 00 0F 29 4D 60 48 85 D2 74` | 执行原 11B 后仅修改 `[rbp+0x30..0x6F]` 栈矩阵副本，零堆写入 |

已验证结构体偏移：
- **`CBasicChara` 阵营偏移**：`+0x1690`（`uint8_t team`，`0` = 玩家/友方，非 `0` = 敌方）。
- **`Node`（row-major 4×4）**：`M_local` = `+0x38..+0x77`（`local_pos` = `+0x68/+0x6C/+0x70`）；`M_world` = `+0x78..+0xB7`（`world_pos` = `+0xA8/+0xAC/+0xB0`）。
- **`Attachment`（`0x20` B）**：`+0x00 child_model`、`+0x08 child_node`、`+0x10 parent_node`、`+0x18 override_mat_ptr`。
- **角色骨架区分标志**：卡嘉/丹娜含 `Null_BeltD01_Point_Scale` 且无 `Null_Saya_Sword_Anm`；亚特鲁反之。

### C. 战斗伤害与玩家无敌（`one_hit_999999` & `god_mode`）
| Hook 点 | 参考 RVA | 字节区间 | 说明 |
| :--- | :--- | :--- | :--- |
| `OneHit999999_RecvDmg` | `0x0238754` | `0x0238754..0x023875C` (9B) | `victim->team != 0 && attacker->team == 0 && esi > 0` → `esi = 999999` |
| `OneHit999999_DurDmg` | `0x0237B7F` | `0x0237B7F..0x0237B85` (7B) | 装甲耐久伤害 `xmm7 = 999999.0f` (`0x497423F0`) |
| `GodMode_AddHp` | `0x03811F0` | `0x03811F0..0x03811F4` (5B) | `CStatus::AddHp` 底层扣血拦截（`r8->team == 0 && xmm1 < 0` → `xmm1 = 0`），放行回血 |
| `GodMode_RecvDmg` | `0x023875D` | `0x023875D..0x0238763` (7B) | 紧跟 `OneHit999999_RecvDmg` 之后零重叠，归零玩家普攻/技能飘字 |
| `GodMode_DoT` | `0x023907D` | `0x023907D..0x0239081` (5B) | 归零玩家中毒/燃烧等 DoT 飘字 |

## 5. 实战避坑记录

1. **x64 跳板崩溃：必须做 16 字节动态栈对齐**：在调用 C 函数的裸汇编跳板中用 `push rbp; mov rbp, rsp; and rsp, -16; sub rsp, 0x20` 对齐栈并保存易失 XMM 寄存器。
2. **不要在 `AttachChildModel` 里修改 `RightHand_Point` 的 `local_pos`**：骨骼动画每帧都会覆写，应钩在每帧执行的 `SyncOneAttachment` 修改栈上矩阵副本。
3. **不要缓存 `pnode` 裸指针在外部线程写入**：切场景后内存池会复用到其它对象；`YsXMod_OnToggle` 只翻转原子开关。
4. **鼠标原始输入拦截**：必须同时挂钩 `USER32.dll!GetRawInputBuffer` 并在 `F8` 打开时抽空缓冲返回 `0`。
5. **DX11 BackBuffer RTV 与多插件 Hook 共存红线**：未 Hook `ResizeBuffers` 时绝不跨帧持有 BackBuffer RTV；`one_hit_999999` 与 `god_mode` 相邻字节区间必须保持零重叠。
6. **PowerShell 5.1 编码**：`.ps1` 脚本统一使用纯 ASCII 或 UTF-8 with BOM。

## 6. 常用操作 Runbook

```powershell
# 1. 仓库独立构建（输出至 .\build\）
powershell -ExecutionPolicy Bypass -File ".\scripts\build.ps1"

# 2. 部署到游戏目录（需先关闭游戏）
powershell -ExecutionPolicy Bypass -File ".\scripts\install.ps1" -GameDir "<GAME_ROOT>"

# 3. 自动验证（支持 core / installed 模式）
python .\scripts\verify.py --game-dir "<GAME_ROOT>" --build-dir ".\build" --mode installed

# 4. 打包 Release ZIP
powershell -ExecutionPolicy Bypass -File ".\scripts\package.ps1" -Version v1.6
```
