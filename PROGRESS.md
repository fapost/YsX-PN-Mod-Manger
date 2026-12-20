[English](PROGRESS.en.md) | **简体中文**

# YsX PN Mod Manager 开发进度文档

> 更新时间：2026-12-20
> 当前版本：v1.6（Core ABI v1 + Plugin SDK API v6）
> 运行时目录：`<GAME_ROOT>\YsX PN Mod\`

## 一、核心约束（Hard Locks）
- **零覆盖原则**：严禁修改原版 `ysx_pn.exe`、`*.p3a`、`movie*`、`multilanguage\` 或任何原版游戏文件。
- **不改成长曲线**：禁止在任何 MOD `override\` 中修改 `t_status_base_define.tbl`。
- **三层解耦原则**：`winmm.dll` 仅作为纯薄代理引导层（零图形/UI/Shell 导入）；`mod_manager\plugin.dll` 作为强加载不可禁用的核心宿主 MOD；业务功能遵循 **1 MOD = 1 可选 `plugin.dll`**，插件编译仅依赖独立 `sdk/`。

## 二、已完成并实机验证的架构与功能

### 1. v1.6 三层解耦架构（Core ABI v1 + Plugin SDK API v6）
- **独立 Core ABI (`sdk/ysx_core_abi.h`)**：仅导出版本化符号 `YsXCore_GetABIVersion`、`YsXCore_BootstrapV1`、`YsXCore_Shutdown`（移除无版本号旧导出，确立 v1.6 干净基线）；核心模块 ID 由 `winmm.dll` 硬编码并下发，普通 MOD 无法在 `mod.ini` 中伪造 `locked=1` 权限。
- **独立引导日志与看门狗 (`src/winmm_proxy.cpp`)**：每次启动截断并写入 `YsX PN Mod\logs\bootstrap.log`（记录 `[BOOT_BEGIN]` → `[CORE_ABI_OK]` → `[CORE_READY]` 及 3000ms 超时诊断），不会被 `chs_mod.log` 覆盖，也不留旧次运行异常日志；`DllMain` 绝不卸载常驻核心 DLL 或调用第三方插件 `Shutdown`。
- **统一 VFS、跨语言回退冲突审计与依赖图 (`src/mod_manager.cpp`, `src/vfs_hooks.cpp`)**：挂钩 `FileStream::Open`（SEH 安全拷贝），按 `(priority DESC, mod_id ASC)` 统一仲裁 `override/` 与插件 VFS 解析器；支持语言前缀回退（`table_eng\` → `table\` 等）及跨语言回退冲突检测；支持 Kahn 拓扑排序、全量循环依赖检测、原子 Overlay 能力状态。
- **统一串行插件开关分发器与 4 状态同步调度 (`src/mod_manager.cpp`)**：所有 `OnToggle` 入口统一更新 `desired_enabled` + `desired_gen`，由单一串行分发器按依赖拓扑顺序（先反向关闭、后正向开启）派发并丢弃过期代次，调用第三方回调时不持有管理器锁或调度锁；后台重同步使用短锁保护的 4 状态机（`Idle` / `Scheduled` / `Running` / `RunningPending`）。
- **多语言自动识别与三语 `F8` 界面 (`src/mod_manager.cpp`)**：支持 `mod.ini` 的 `_zh`/`_en`/`_ja` 名称与简介及 `provides_lang` 提示，自动按语言包、VFS 游戏语言目录与系统语言切换，标题栏提供 `语言：自动 / 简中 / Eng / 日本語` 切换按钮并写入 `mods.cfg`。
- **独立构建与验证工具 (`scripts/`)**：仓库自带 `build.ps1`、`install.ps1`、`package.ps1`、`verify.py`（全相对路径，自动定位 VS，支持 `--mode core / installed`）。

### 2. 示例插件（4 个）
- **`one_hit_999999\plugin.dll`**（✅ 实机验证）：运行时一刀 999999 + 装甲耐久破甲 999999，支持 `F8` 实时热开关与降级状态回报。
- **`god_mode\plugin.dll`**（✅ 实机验证）：`CStatus::AddHp` + `RecvDamage` + DoT 三点非重叠 Hook 实现玩家无敌，支持 `F8` 实时热开关与降级状态回报。
- **`dana_karja\plugin.dll`**（✅ 实机验证）：外观资源自检 + `AttachChildModel` 双探针 + `SyncOneAttachment` 栈矩阵 Hook 实时武器挂点偏移，含失败回滚与缓存复用。
- **`exp_hud\plugin.dll`**（✅ 实机验证）：`SetExpBarRatio` Hook 与原生经验条实时数值/升级/浮动 `+EXP` 叠加层显示，声明 `requires_overlay=1` 与 `config.ini` 热重载。

### 3. `F8` DX11 MOD 管理器界面与输入/暂停控制（✅ 实机验证）
- 默认隐藏；按 `F8` 居中弹出、支持拖动、解除 `ClipCursor` 并恢复 `ShowCursor` 计数。
- 双层鼠标输入断流（`Hook_WndProc` + `USER32.dll!GetRawInputBuffer` IAT Hook）+ 真·冻结帧暂停循环 + `KERNEL32.dll!QueryPerformanceCounter` IAT Hook + 二段确认「回标题界面」。

## 三、已验证 Hook、AOB 与结构体数据总表

| 模块 / 用途 | 机制 / 参考 RVA | 特征码（AOB） / 关键偏移 | 关键说明 |
| :--- | :--- | :--- | :--- |
| **一刀 999999（HP）** | `OneHit999999_RecvDmg`<br>`0x0238754` (`+29`, 9B) | `41 0F 2F F8 76 05 BE 01 00 00 00 45 33 FF EB 0D ? ? ? ? ? ? ? 45 33 FF 41 8B F7 49 8B 5E 10 66 44 0F 6E D6` | 仅对 `victim->team != 0 && attacker->team == 0 && esi > 0` 写入 `esi = 999999` |
| **一刀 999999（破甲）** | `OneHit999999_DurDmg`<br>`0x0237B7F` (`+36`, 7B) | `44 39 7C 24 44 0F 85 ? ? ? ? 41 0F 2F F8 0F 86 ? ? ? ? F3 0F 10 46 1C 41 0F 2F C0 0F 86 ? ? ? ? 48 8B 06 44 0F 28 CF 44 0F 57 C9` | 已通过 `xmm7 > 0` 与 `[rsi+0x1C] > 0` 检查，写入 `xmm7 = 999999.0f` (`0x497423F0`) |
| **无敌（底层扣血）** | `GodMode_AddHp`<br>`0x03811F0` (5B) | `48 89 5C 24 10 57 48 83 EC 60 0F 29 7C 24 40 49 8B D8 44 0F 29 44 24 30 45 0F 57 C0 0F 28 F9 48 8B F9 4D 85 C0 74 ? 41 80 B8 90 16 00 00 00` | `r8->team == 0` 且 `delta < 0` 时归零 `xmm1`；允许回血 |
| **无敌（直接伤害飘字）** | `GodMode_RecvDmg`<br>`0x023875D` (7B) | `45 0F 5B D2 48 85 DB 0F 84 ? ? ? ? 48 8B 03 48 8B CB FF 90 80 02 00 00 84 C0 0F 84 ? ? ? ? 48 8B 0D ? ? ? ? 8B 93 90 07 00 00` | 紧接 `one_hit_999999` 之后零重叠；`rdi->team == 0` 时归零 `esi` 与 `xmm10` |
| **无敌（DoT 飘字）** | `GodMode_DoT`<br>`0x023907D` (`+16`, 5B) | `F3 0F 2C F0 B8 01 00 00 00 C7 45 EF 00 00 80 3F 3B F0 0F 4C F0 80 BB 90 16 00 00 00` | `rbx->team == 0` 时归零 `esi` |
| **强制回标题** | `ReturnToTitle_UI`<br>`0x05AFC16..0x05AFC4B` | `E8 ? ? ? ? 4C 8D 0D ? ? ? ? 48 8B 0D ? ? ? ? 48 81 C1 B8 E3 01 00 E8 ? ? ? ? 48 8B 0D ? ? ? ? 0F 57 C9 48 81 C1 B8 E3 01 00 E8 ? ? ? ?` | 动态解析 `ToTitle` 序列与 `mgr = app + 0x1E3B8` |
| **挂点解析前/后** | `AttachChildModel` (`0x074B1C0`)<br>`0x074B212` & `0x074B21D` | `49 8B D0 48 8B CD E8 ? ? ? ? 48 8B E8 48 85 ED 0F 84 ? ? ? ? 80 3B 00 4C 8B 76 48` | 前钩子存 `parent_node_name` 到 TLS；后钩子记录 `parent_node` 与骨架归属 |
| **挂点矩阵同步** | `SyncOneAttachment` (`0x074B7A0`)<br>Hook 点 `0x074B891` (`+30`, 11B) | `0F 10 41 78 0F 29 45 30 0F 10 89 88 00 00 00 0F 29 4D 40 0F 10 81 98 00 00 00 0F 29 45 50 0F 10 89 A8 00 00 00 0F 29 4D 60 48 85 D2 74` | 仅修改 `[rbp+0x30..0x6F]` 栈矩阵副本，零堆写入 |
| **鼠标原始输入拦截** | IAT Hook | `USER32.dll!GetRawInputBuffer` | `F8` 打开时抽空缓冲并返回 `0` |
| **暂停时钟补偿** | IAT Hook | `KERNEL32.dll!QueryPerformanceCounter` | 累加暂停耗时到 `g_paused_qpc_total`；每帧 >200 次自动放行防死锁 |

### 关键结构体布局（已实机验证）
- **`CBasicChara` 阵营偏移**：`+0x1690`（`uint8_t team`，`0` = 玩家/友方，非 `0` = 敌方）。
- **`Node` 4×4 矩阵（row-major）**：`M_local` `+0x38..+0x77`；`M_world` `+0x78..+0xB7`（`world_pos`: `+0xA8..+0xB4`）。
- **`Attachment`（`0x20` 字节）**：`[+0x00] child_model`、`[+0x08] child_node`、`[+0x10] parent_node`、`[+0x18] override_mat_ptr`。
- **角色骨架区分标志（`FindNode(root_node, ...)`）**：卡嘉/丹娜含 `Null_BeltD01_Point_Scale`；亚特鲁含 `Null_Saya_Sword_Anm`。

## 四、仓库构建与验证命令
- 独立构建全部 DLL（默认输出至 `.\build\`）：
  ```powershell
  powershell -ExecutionPolicy Bypass -File ".\scripts\build.ps1"
  ```
- 部署到游戏目录（需先关闭游戏）：
  ```powershell
  powershell -ExecutionPolicy Bypass -File ".\scripts\install.ps1" -GameDir "<GAME_ROOT>"
  ```
- 自动验证（支持 `core` 与 `installed` 模式）：
  ```powershell
  python .\scripts\verify.py --game-dir "<GAME_ROOT>" --build-dir ".\build" --mode installed
  ```
- 打包 Release ZIP：
  ```powershell
  powershell -ExecutionPolicy Bypass -File ".\scripts\package.ps1" -Version v1.6
  ```
