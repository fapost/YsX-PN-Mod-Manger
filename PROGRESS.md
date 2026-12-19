# 《伊苏X：诺曼荣光》简体中文汉化 & MOD 管理器 进度文档

> 更新时间：2026-12-19 18:45 (JST)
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
- **共享 C ABI 头文件**：`_cn_work\src\chs_mod_plugin.h`（`YSX_MOD_PLUGIN_API_VERSION = 1u`，宿主提供 `scan_text` / `alloc_near_exec` / `log_info` / `log_warn` / `log_error`）。
- **通用加载器**：`_cn_work\src\mod_manager.cpp`（扫描 `YsX PN Mod\mods\<id>\plugin.dll`，生命周期接口：`YsXMod_Init` / `YsXMod_OnToggle` / `YsXMod_Shutdown`）。
- **纯 ASCII 编译部署脚本**：`scripts\build_plugins_and_winmm.ps1`（规避 PowerShell 5.1 无 BOM UTF-8 中文引号解析报错），一键编译部署 `winmm.dll`、`one_hit_999999\plugin.dll`、`dana_karja\plugin.dll`、`exp_hud\plugin.dll`。
- **数据驱动 `ui_rules.tsv` 规则引擎（`src\lang_hooks.cpp`，✅ 实机日志验证）**：
  - 彻底移除硬编码的 `Yes`/`No`/`Retry`/`Load`/`Go to ` 判断，启动时加载 `YsX PN Mod\mods\zh_cn\ui_rules.tsv`。
  - 支持三种规则：`EXACT`（O(1) 精确匹配，不限长度、支持纯 ASCII）、`TEMPLATE`（动态前后缀模板匹配）、`REPLACE`（高优先级子串覆盖，优先级高于 `zh_tokens.bin`）。
  - 实机日志验证：`[UI_RULES_LOADED] Loaded ui_rules.tsv: exact=8, templates=10, replace=11`，`[ZHTK_LOADED] tokens=85454, jp_ui=418`，0 `[ERROR]` / 0 `[WARN]`。
  - 已覆盖：死亡重试 4 项（`Retry`、`Load`、`Weaken Enemies and Retry`、`Return to Title Screen`）、快速传送确认（`<C1>Go to ...?</C>`）、成就弹窗半中半日 + 双引号、技能按键碎片、`All discoverables in area found!`、`<C2>New skill</C> devised!`。

### 2. 已上线插件
- **`one_hit_999999\plugin.dll`**（153,600 B）
  - 独立封装 `OneHit999999_RecvDmg` Hook，支持 `F8` 实时开关，无需重启。
  - 日志验证：`[PLUGIN] [INIT_OK] one_hit_999999\plugin.dll initialized`。
- **`dana_karja\plugin.dll`**（✅ 实机验证完美）
  - 启动校验 9 个丹娜模型/贴图资产（`c0010`–`c0013.mdl`、`dana_p0050/p0052/p0052n/p0053/p0055.dds`）。
  - 静态烤死偏移版 `equ0100.mdl` 已安全移至 `_cn_work\backup\equ0100.mdl`；冗余测试文件（`equ0199.*`、mod 目录下的 `t_costume.tbl`）已清理。
  - 通过 **`AttachChildModel` 双探针 + `SyncOneAttachment` 栈矩阵 Hook** 实现卡嘉/丹娜武器挂点实时偏移（`{0.055f, 0.020f, 0.000f}`）与 `YsXMod_OnToggle(int enabled)` 瞬时开关（零堆内存写入、不会被动画覆写、不误伤亚特鲁、切场景/回标题安全）。
  - 实机日志确认：`[SYNC_HIT] pnode=0000036B16ECFA40 child=0000036B16FC7080 wpos=(-0.1290,6.0016,6.3633)->(-0.1902,5.9819,6.3657)`。
- **`exp_hud\plugin.dll`**（已优化并清理临时调试钩子，待重编实机验证）
  - 挂钩 `SetExpBarRatio`（`RVA 0x06F1820`）实现原生经验条数值/升级/浮动 `+EXP` 叠加层显示，已移除临时 `AddExp` 小怪调试钩子。
  - 已切换复用纯头文件 **`src\overlay_quad.h`**（`QuadPipeline`、`CreateDynamicBgraTexture`、`UploadBgraTexture`、`D3D11StateGuard`），并加入纹理/顶点脏缓存、`HFONT` 与 `tmp_dc` 复用、`config.ini` 时间戳热重载。

### 3. 代码整合（`src\overlay_quad.h` & `src\mod_manager.cpp`，待重编验证）
- **新增纯头文件 `src\overlay_quad.h`**：在不改动 `winmm.dll` 导出 ABI 的前提下，抽出 `QuadPipeline`（着色器/VB/绘制）、动态 `BGRA8` 纹理创建与上传、以及 RAII `D3D11StateGuard`（完整保存/恢复 `RTV`/`DSV`/`VP`/`BS`/`DS`/`RS`/`IL`/`VB`/`Topology`/`VS`/`PS`+`ClassInstance`/`SRV`/`Sampler`），供 `mod_manager.cpp` 与 `exp_hud`（及未来 HUD 插件）复用。
- **整合 `src\mod_manager.cpp`**：
  - 合并 `LoadModsConfig` 与 `ReadModIni` 为统一 `ReadKeyValueFile`（补齐 `mods.cfg` 的 UTF-8 BOM 剥离）。
  - 抽象 `UiButton` 状态结构与 `draw_button` 辅助函数，统一 5 个面板按钮的绘制、悬停与点击判定。
  - 抽取 `FileExists` 辅助函数，简化 `ResolveChsAssetPath` 与 `ResolveModOverridePath`。
  - 在 `Hook_Present` 的 `F8` 冻结帧暂停循环内接入 `D3D11StateGuard`，补齐退出时完整 D3D11 管线状态恢复。
- **修正 `scripts\build_plugins_and_winmm.ps1` 第 5 行提示文案**，补上 `exp_hud`。

### 4. `F8` MOD 管理器界面与输入/暂停控制（✅ 实机验证完美）
- **界面**：默认完全隐藏（无右上角胶囊）；默认居中、标题栏右侧带 `关闭 [F8]`、按住标题栏拖拽并限制在窗口内。
- **鼠标显示**：打开时解除 `ClipCursor` 并强制显示箭头，关闭时精确恢复 `ShowCursor` 计数。
- **双层鼠标输入断流**（阻止点击/滚轮/视角泄漏给游戏）：
  - `Hook_WndProc` 拦截全部 `WM_MOUSEMOVE`、`WM_LBUTTON*`、`WM_RBUTTON*`、`WM_MBUTTON*`、`WM_XBUTTON*`、`WM_MOUSEWHEEL`/`WM_MOUSEHWHEEL`，并用 `DefWindowProcW` 消化 `WM_INPUT`。
  - `USER32.dll!GetRawInputBuffer` IAT Hook：`F8` 打开期间抽空原始输入缓冲区并返回 `0`，防止关闭瞬间积攒的点击/甩视角爆发。
- **真·冻结帧暂停循环**：
  - `Hook_Present` 打开 `F8` 时抓取干净后备缓冲快照 `frozen_back`，在 60Hz VSync 循环内 `PeekMessageW`/`DispatchMessageW` + `CopyResource` 恢复快照 + 重绘 `F8` 面板 + `g_orig_Present(sc, 1, flags)`。
  - 画面/敌人/动作/计时器 100% 静止、拖动面板无拖影；同步搭配 `KERNEL32.dll!QueryPerformanceCounter` IAT Hook（含 200 次/帧防死锁保护）补偿暂停期间经过的时钟 tick，恢复时不跳帧。
- **强行回标题界面（`回标题界面`）**：二段确认（`确认返回标题` / `取消`），退出暂停循环后执行原生 `ToTitle` 序列。

---

## 三、已验证 Hook、AOB 与结构体数据总表

| 模块 / 用途 | 机制 / 参考 RVA | 特征码（AOB） / 关键偏移 | 关键说明 |
| :--- | :--- | :--- | :--- |
| **强制回标题** | `ReturnToTitle_UI`<br>`0x05AFC16..0x05AFC4B` | `E8 ? ? ? ? 4C 8D 0D ? ? ? ? 48 8B 0D ? ? ? ? 48 81 C1 B8 E3 01 00 E8 ? ? ? ? 48 8B 0D ? ? ? ? 0F 57 C9 48 81 C1 B8 E3 01 00 E8 ? ? ? ?` | 动态解析 `prep` (`sub_314A20`), `str="ToTitle"`, `app_slot` (`0x0D2A0E8`), `queue` (`sub_4C6100`), `flush` (`sub_4C6620`, `xmm1=0.0f`), `mgr = app + 0x1E3B8` |
| **挂点解析前/后** | `AttachChildModel` (`0x074B1C0`)<br>`0x074B212` & `0x074B21D` | `49 8B D0 48 8B CD E8 ? ? ? ? 48 8B E8 48 85 ED 0F 84 ? ? ? ? 80 3B 00 4C 8B 76 48` | 前钩子保存 `r8` (`parent_node_name`) 到 TLS；后钩子拿 `rax` (`parent_node`)、`rdi` (`parent_scene`)、`rsi` (`child_model`)；`FindNode` 从 `base+6` 的 `E8 rel32` 动态算出（参考 `0x075DC11`） |
| **挂点矩阵同步** | `SyncOneAttachment` (`0x074B7A0`)<br>Hook 点 `0x074B891` (`+30`, 11B) | `0F 10 41 78 0F 29 45 30 0F 10 89 88 00 00 00 0F 29 4D 40 0F 10 81 98 00 00 00 0F 29 45 50 0F 10 89 A8 00 00 00 0F 29 4D 60 48 85 D2 74` | 执行原 11B 后，`[rbp+0x30..0x6F]` 持有完整 `M_world` 栈副本，`rdi` 为 `Attachment*`；**仅修改栈副本**，零堆写入 |
| **鼠标原始输入拦截** | IAT Hook | `USER32.dll!GetRawInputBuffer` | `F8` 打开时抽空缓冲并返回 `0` |
| **暂停时钟补偿** | IAT Hook | `KERNEL32.dll!QueryPerformanceCounter` | 累加暂停耗时到 `g_paused_qpc_total`；每帧 >200 次自动放行防死锁 |

### 关键结构体布局（已实机验证）
- **`Node` 4×4 矩阵（row-major）**：
  - `M_local`：`+0x38..+0x77`（`local_pos`: `+0x68, +0x6C, +0x70, +0x74`）
  - `M_world`：`+0x78..+0xB7`（`row0/1/2` 旋转基向量 `+0x78..+0xA7`，`world_pos`: `+0xA8, +0xAC, +0xB0, +0xB4`）
- **`Attachment`（`0x20` 字节）**：`[+0x00] child_model`、`[+0x08] child_node`、`[+0x10] parent_node`、`[+0x18] override_mat_ptr`。
- **角色骨架容器（`parent_scene`）**：`[+0x48] root_node`；`[+0x100] attachments.begin`、`[+0x108] attachments.end`、`[+0x110] attachments.cap`。
- **角色骨架区分标志（`FindNode(root_node, ...)`）**：
  - **卡嘉 / 丹娜**：`Null_BeltD01_Point_Scale` 存在 && `Null_Saya_Sword_Anm` 不存在。
  - **亚特鲁**：`Null_Saya_Sword_Anm` 存在 && `Null_BeltD01_Point_Scale` 不存在。

---

## 四、后续可选收尾
- `ui_title.dds` 无缝发光条（16 MB）同步到 `override\asset\dx11\image_eng\` 与 `image\`（如需要）。
- 打包发布：`python _cn_work\scripts\package_release.py`（输出 Release 与 Source 压缩包至 `_cn_work\release\`）。

---

## 五、常用命令与关键路径
- 编译部署全部 DLL（需先关闭游戏）：
  ```powershell
  powershell -ExecutionPolicy Bypass -File "<GAME_ROOT>\_cn_work\scripts\build_plugins_and_winmm.ps1"
  ```
- 打包发布（Build + Source）：
  ```powershell
  python "<GAME_ROOT>\_cn_work\scripts\package_release.py"
  ```
- 运行日志：`<GAME_ROOT>\chs_mod\logs\chs_mod.log`
- 逆向记录：`_cn_work\model_inspect\`（`caller_74b21c.txt`、`findnode_detail.txt`、`return_title_scan.txt`、`to_title_detail.txt`、`weapon_attach_scan.txt`、`weapon_offset_ctrl.txt`）
