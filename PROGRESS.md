# 《伊苏X：诺曼荣光》简体中文汉化 & MOD 管理器 进度文档

> 更新时间：2026-12-20 01:25 (JST)
> 工作区：`<GAME_ROOT>\_cn_work\`
> 运行时目录：`<GAME_ROOT>\YsX PN Mod\`

## 一、核心约束（Hard Locks）
- **零覆盖原则**：严禁修改原版 `ysx_pn.exe`、`*.p3a`、`movie*`、`multilanguage\` 或《伊苏8》目录文件。
- **不改成长曲线**：禁止修改 `t_status_base_define.tbl`。
- **插件架构原则**：`winmm.dll` 仅作为宿主/加载器；**一个 MOD = 一个可选的 `plugin.dll`**。
- **监控归属**：节点/资源监控保留在 `monitor_startup.ps1`，不塞进 `F8` 面板 UI。
- **汉化锁定**：独立枚举 `enum = 7`（`"Chinese"`）、仅简体中文、`font_chs` 单通道字库（`11,438` 字形；特例 `ui_shop.dds` `售罄` 用 `msyhbd.ttc`）、DDS 格式 `BC7_UNORM -m 1 DX10 dxgi=98`、不挂载 CLE `movie_sc\webm\ed.webm`（日文字幕）。

---

## 二、已完成并实机验证的功能

### 1. 宿主 + 插件 DLL 架构 & 数据驱动 UI 规则引擎
- **共享 C ABI 头文件**：`_cn_work\src\chs_mod_plugin.h`（`YSX_MOD_PLUGIN_API_VERSION = 2u`，宿主提供 `scan_text` / `alloc_near_exec` / `register_present_callback` / `log_info` / `log_warn` / `log_error`）。
- **通用加载器**：`_cn_work\src\mod_manager.cpp`（扫描 `YsX PN Mod\mods\<id>\plugin.dll`，在 Loader Lock 外延迟加载插件，生命周期接口：`YsXMod_Init` / `YsXMod_OnToggle` / `YsXMod_Shutdown`；`ReadModIni` 同时支持 `name` / `desc` / `description` / `default_enabled`，且 `mods.cfg` 优先覆盖）。
- **纯 ASCII 编译部署脚本**：`scripts\build_plugins_and_winmm.ps1` 一键编译部署 `winmm.dll` 与 4 个插件（`one_hit_999999`、`god_mode`、`dana_karja`、`exp_hud`）。
- **数据驱动 `ui_rules.tsv` 规则引擎（`src\lang_hooks.cpp`，✅ 实机验证）**：
  - 彻底移除硬编码的 `Yes`/`No`/`Retry`/`Load`/`Go to ` 判断，启动时加载 `YsX PN Mod\mods\zh_cn\ui_rules.tsv`。
  - 支持三种规则：`EXACT`、`TEMPLATE`、`REPLACE`；高频 `REDIR_OK` / `OVERRIDE_OK` 日志已静默，`chs_mod.log` 每次游戏启动自动清空重写。

### 2. 已上线插件（4 个）
- **`one_hit_999999\plugin.dll`**（✅ 实机验证）
  - 封装 `OneHit999999_RecvDmg`（HP 最终伤害 999999）与 `OneHit999999_DurDmg`（装甲耐久伤害 `xmm7 = 999999.0f`，保护剧情无敌与友方单位），提炼公共 `PatchJump` 辅助函数，支持 `F8` 实时热开关。
- **`god_mode\plugin.dll`**（✅ 实机验证，支持游戏内热载）
  - 三点非重叠 Hook 实现玩家无敌（默认关闭，`default_enabled = 0`）：
    1. `GodMode_AddHp`（`0x1403811F0`，`CStatus::AddHp` 底层总闸）：仅拦截玩家侧（`r8->team == 0`）负值扣血，保留正常回血，防即死与全路径扣血。
    2. `GodMode_RecvDmg`（`0x14023875D`，紧跟 `one_hit_999999` 之后零冲突）：归零玩家受到的普攻/技能伤害飘字。
    3. `GodMode_DoT`（`0x14023907D`）：归零玩家受到的中毒/燃烧等 DoT 伤害飘字。
- **`dana_karja\plugin.dll`**（✅ 实机验证）
  - 启动校验 9 个丹娜模型/贴图资产；通过 `AttachChildModel` 双探针 + `SyncOneAttachment` 栈矩阵 Hook 实现卡嘉/丹娜武器挂点实时偏移（`{0.055f, 0.020f, 0.000f}`）与 `YsXMod_OnToggle` 瞬时开关。
- **`exp_hud\plugin.dll`**（✅ 实机验证）
  - 挂钩 `SetExpBarRatio`（`RVA 0x06F1820`）实现原生经验条数值/升级/浮动 `+EXP` 叠加层显示，API v2 校验提前至 `InstallHook()` 之前，含纹理/顶点脏缓存与 `config.ini` 热重载。

### 3. 全量代码审计与 DX11 渲染管线优化
- **纯头文件 `src\overlay_quad.h`**：提供 `QuadPipeline`、动态 `BGRA8` 纹理上传与 RAII `D3D11StateGuard`（已移除无用的 `ID3D11ClassInstance` 数组查询）。
- **宿主共享状态保护**：`mod_manager.cpp` 的 `Hook_Present` 在 `cb_n > 0` 时统一构造一次 `D3D11StateGuard`，所有 HUD 插件共享一次管线状态保存/恢复，每帧回调零堆分配。
- **稳定性与资源修复**：修复 `EnsureCanvas` 缩放时的 GDI `HBITMAP` 句柄泄漏（保存并恢复 `g_old_bmp`）；修正 `NOMINMAX` 宏顺序；`aob_scanner.cpp` 目录创建仅首次执行；清理死变量、冗余头文件与 UTF-8 BOM。

### 4. `F8` MOD 管理器界面与输入/暂停控制（✅ 实机验证）
- 默认完全隐藏；按 `F8` 居中弹出、支持拖动、解除 `ClipCursor` 并恢复 `ShowCursor` 计数。
- 双层鼠标输入断流（`Hook_WndProc` + `USER32.dll!GetRawInputBuffer` IAT Hook）+ 真·冻结帧暂停循环 + `KERNEL32.dll!QueryPerformanceCounter` IAT Hook（含 200 次/帧防死锁保护）+ 二段确认「回标题界面」。

---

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

---

## 四、常用命令与关键路径
- 编译部署全部 DLL（需先关闭游戏）：
  ```powershell
  powershell -ExecutionPolicy Bypass -File "<GAME_ROOT>\_cn_work\scripts\build_plugins_and_winmm.ps1"
  ```
- 同步纯源码至 GitHub 仓库（自动排除资产与 `zh_cn`）：
  ```powershell
  powershell -ExecutionPolicy Bypass -File "<GAME_ROOT>\_cn_work\scripts\sync_to_github.ps1"
  ```
- 打包无汉化版 MOD 管理器 Release ZIP：
  ```powershell
  python "<GAME_ROOT>\_cn_work\scripts\package_mod_manager_release.py"
  ```
- 运行日志：`<GAME_ROOT>\YsX PN Mod\logs\chs_mod.log`
