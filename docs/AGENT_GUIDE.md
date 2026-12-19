# AGENT_GUIDE — *Ys X: Proud Nordics* 简体中文零覆盖汉化补丁与 MOD 插件框架维护手册

> 适用对象：后续接手维护、排查 Bug、适配游戏更新、开发新 MOD 插件或重新打包的 AI Agent / 开发者。  
> 游戏目标：Steam 版 *Ys X: Proud Nordics*（NIS America 版）。  
> 最后更新：2026-12-20

---

## 1. 不可违反的核心约束（Hard Invariants）

在执行任何修改前，**必须遵守以下规则**：

1. **零覆盖原版文件**：严禁修改游戏根目录下的 `ysx_pn.exe`、`*.p3a`、`movie/`、`movie_jp/`、`multilanguage/`。所有改动仅通过旁路代理 `winmm.dll` 与 `YsX PN Mod/` 目录生效。
2. **不改成长曲线**：禁止修改 `t_status_base_define.tbl`。
3. **插件架构红线**：`winmm.dll` 仅作为宿主/加载器；**1 MOD = 1 可选 `plugin.dll`**。绝不要把特定玩法/角色/武器功能硬编码进 `winmm.dll`。
4. **监控归属**：节点/资源监控保留在 `monitor_startup.ps1`，不要塞进 `F8` 面板 UI。
5. **独立语言枚举**：使用独立枚举 **`enum = 7`（`"Chinese"`）**，不要劫持日文（`5`）、意大利文（`4`）或英文。
6. **仅简体中文**：不要混入繁体中文或日文汉字。
7. **字库与贴图规范**：
   - 统一使用单通道纹理字库 `YsX PN Mod/mods/zh_cn/font/font_chs.fnt` + `font_chs.dds`（11,438 字形）。唯一已批准特例：`ui_shop.dds` 中的 `售罄` 使用 `C:\Windows\Fonts\msyhbd.ttc`。
   - 所有导出的 DDS 贴图必须保持 **`BC7_UNORM -m 1 DX10 dxgi=98`**，并先与 NIS 原版核对 UV/alpha。
8. **不要挂载 CLE `ed.webm`**：`Ys X -Proud NORDICS-\movie_sc\webm\ed.webm` 实为**日文字幕**，严禁挂载。

---

## 2. 为什么要做 `plugin.dll` 插件架构？（设计意义）

本项目刻意将 **`winmm.dll`（宿主）** 与 **各个 MOD 的 `plugin.dll`（插件）** 解耦，原因如下：

1. **职责纯净与稳定性隔离**：`winmm.dll` 只负责汉化核心 Hook、VFS 旁路、DX11 `F8` MOD 管理器 UI、输入/暂停控制及插件生命周期管理。某个玩法 MOD 的 AOB 失效或出错，不会拖垮汉化本体和其他 MOD。
2. **零重编译分发与自由组合**：玩家增删/分享单个 MOD 只需拷入 `YsX PN Mod\mods\<id>\`（含可选的 `mod.ini`、`override\`、`plugin.dll`），无需重新编译或替换核心 `winmm.dll`。
3. **真正的实时开关（免重启）**：插件导出 `YsXMod_OnToggle(int enabled)` 后，`F8` 面板点击即可当场切换生效/还原（如 `one_hit_999999`、`god_mode`、`dana_karja` 斧头挂点实时偏移），解决游戏内存缓存静态 `.mdl`/`.tbl` 导致“关掉 MOD 回标题也不还原”的痛点。
4. **统一的宿主服务（C ABI `chs_mod_plugin.h`）**：插件通过 `YsXModHostAPI` 直接复用宿主的 `scan_text`（唯一 AOB 扫描）、`alloc_near_exec`（±2GB 近距 RWX 跳板分配）、`register_present_callback`（宿主层统一管理 `D3D11StateGuard`）与统一日志（`YsX PN Mod\logs\chs_mod.log`），开发新插件只需一个几百行的 `plugin.cpp`。

---

## 3. 目录与产物结构

### 运行时（游戏根目录，与 `ysx_pn.exe` 同级）
- `winmm.dll`：宿主旁路代理 DLL（删掉或改名为 `winmm.dll.off` 即还原纯原版）。
- `YsX PN Mod/`：
  - `mods.cfg`：各 MOD 开关配置（`1=启用`，`0=关闭`，优先于 `mod.ini` 的 `default_enabled`）
  - `mods/<id>/`：独立 MOD 目录（`mod.ini`、`override/`、可选 `plugin.dll`）；`mod.ini` 支持 `name=`、`desc=`/`description=`、`default_enabled=`
  - `logs/chs_mod.log`：统一运行时日志（每次游戏启动自动截断重写，高频 VFS 命中日志已静默）

### 源码与工作区（`_cn_work/`）
- `src/`：`winmm.dll` 宿主源码
  - `chs_mod_plugin.h`：插件 C ABI 规范（`YSX_MOD_PLUGIN_API_VERSION = 2u`）
  - `overlay_quad.h`：纯头文件 D3D11 叠加层公共工具（`QuadPipeline`、`CreateDynamicBgraTexture`、`UploadBgraTexture`、`D3D11StateGuard`，已精简去掉 `ClassInstance` 冗余查询）
  - `mod_manager.cpp`：MOD 扫描、Loader Lock 外插件延迟加载、`F8` DX11 面板、冻结帧暂停循环、`GetRawInputBuffer`/`QPC` IAT Hook、`ReturnToTitle_UI`，并在 `Hook_Present` 外层为所有 HUD 插件共享一次 `D3D11StateGuard`
  - `lang_hooks.cpp` / `aob_scanner.cpp` / `winmm_proxy.cpp` / `winmm.def` / `chs_mod_core.h`
- `plugins/`：各 MOD 的独立插件源码
  - `one_hit_999999/plugin.cpp`：实时 999999 伤害 + 装甲耐久 999999 破甲开关
  - `god_mode/plugin.cpp`：玩家无敌三点 Hook（`CStatus::AddHp` 底层扣血拦截 + `RecvDamage` 飘字归零 + DoT 飘字归零）
  - `dana_karja/plugin.cpp`：丹娜外观资源自检 + 卡嘉/丹娜斧头挂点每帧实时栈矩阵偏移
  - `exp_hud/plugin.cpp`：`SetExpBarRatio` Hook 与实时经验条 HUD 插件（复用 `overlay_quad.h`，由宿主统一做 `D3D11StateGuard`）
- `scripts/`：构建、同步与发布脚本（`build_plugins_and_winmm.ps1`、`sync_to_github.ps1`、`package_mod_manager_release.py`；注意：**`.ps1` 含中文时必须 UTF-8 BOM 或保持纯 ASCII**）
- `docs/`：本文件及分析文档；`PROGRESS.md` 为最新总进度；`_cn_work/model_inspect/` 为逆向转储文本

---

## 4. 核心 Hook、IAT 与结构体数据速查

> **重要**：所有游戏代码 Hook 均通过 `scan_text` 在 `.text` 段做 **AOB 唯一匹配**（`match_count == 1`），注释里的 RVA 仅作参考锚点。

### A. 汉化与 VFS 核心（`src/lang_hooks.cpp`）
- **语言枚举/白名单/下拉框**：独立 `enum = 7`（`"Chinese"`），仅挂钩文本语言站点，不动 `voice_language`。
- **`Localizer` 扩容**：`[7][914]` → `[8][916]`；语言后缀指针表 `7` → `8`（修复帮助页 `0xC0000005` 崩溃）。
- **VFS 旁路覆盖**：挂钩 `vfs_open` 与 `FileStream::Open`（参考 `0x140831290`），启动时预重定向字库到 `YsX PN Mod/mods/zh_cn/font/font_chs.*`。
- **实时 UI/字幕翻译（数据驱动）**：挂钩 `fdk::ui::Text::SetText`（参考 `0x1407DDA00`），启动时依次加载 `zh_tokens.bin` 与外部纯文本规则表 **`ui_rules.tsv`**（支持 `EXACT` 精确匹配、`TEMPLATE` 动态前后缀模板、`REPLACE` 高优先级子串覆盖）。以后新增/修改短英文按钮、成就弹窗模板或传送确认句，只需编辑 `YsX PN Mod\mods\zh_cn\ui_rules.tsv`，无需重新编译 `winmm.dll`。

### B. MOD 管理器与控制层（`src/mod_manager.cpp`）
| 功能 | 入口 / 参考 RVA | AOB / 导入符号 | 关键行为 |
| :--- | :--- | :--- | :--- |
| **强制回标题** | `ReturnToTitle_UI`<br>`0x05AFC16..0x05AFC4B` | `E8 ? ? ? ? 4C 8D 0D ? ? ? ? 48 8B 0D ? ? ? ? 48 81 C1 B8 E3 01 00 E8 ? ? ? ? 48 8B 0D ? ? ? ? 0F 57 C9 48 81 C1 B8 E3 01 00 E8 ? ? ? ?` | 动态解析 `prep`, `"ToTitle"`, `app_slot`, `queue`, `flush` (`xmm1=0.0f`), `mgr = app + 0x1E3B8` |
| **鼠标原始输入断流** | IAT Hook | `USER32.dll!GetRawInputBuffer` | `F8` 打开期间抽空缓冲并返回 `0`，配合 `Hook_WndProc` 拦截全部鼠标消息与 `WM_INPUT` |
| **暂停时钟补偿** | IAT Hook | `KERNEL32.dll!QueryPerformanceCounter` | 累加暂停 tick 至 `g_paused_qpc_total`，每帧 >200 次自动放行防死锁 |
| **冻结帧真暂停** | `Hook_Present` | DXGI SwapChain vtable `[8]` | `F8` 打开时拷贝 `frozen_back`，在 60Hz VSync 循环内处理消息 + `CopyResource` + 重绘面板，游戏逻辑 100% 静止、拖动无拖影 |

### C. 卡嘉/丹娜斧头实时偏移（`plugins/dana_karja/plugin.cpp`）
| Hook 点 | 参考 RVA | AOB / 偏移 | 说明 |
| :--- | :--- | :--- | :--- |
| `AttachChildModel` 双探针 | `0x074B212`（前）<br>`0x074B21D`（后） | `49 8B D0 48 8B CD E8 ? ? ? ? 48 8B E8 48 85 ED 0F 84 ? ? ? ? 80 3B 00 4C 8B 76 48` | 前钩子保存 `r8` (`parent_node_name`) 到 TLS；后钩子调用动态解析的 `FindNode`（`base+6` 的 `E8 rel32`）区分角色，只记录 `(parent_node, child_model)` 二元组 |
| `SyncOneAttachment` 栈矩阵 | `0x074B891`（`base+30`, 11B） | `0F 10 41 78 0F 29 45 30 0F 10 89 88 00 00 00 0F 29 4D 40 0F 10 81 98 00 00 00 0F 29 45 50 0F 10 89 A8 00 00 00 0F 29 4D 60 48 85 D2 74` | 执行原 11B 后，`rdi=Attachment*`，`[rbp+0x30..0x6F]` 为 `M_world` 栈副本；**仅修改栈副本**，零堆写入 |

已验证结构体偏移：
- **`CBasicChara` 阵营偏移**：`+0x1690`（`uint8_t team`，`0` = 玩家/友方，非 `0` = 敌方）。
- **`Node`（row-major 4×4）**：`M_local` = `+0x38..+0x77`（`local_pos` = `+0x68/+0x6C/+0x70`）；`M_world` = `+0x78..+0xB7`（`world_pos` = `+0xA8/+0xAC/+0xB0`）。
- **`Attachment`（`0x20` B）**：`+0x00 child_model`、`+0x08 child_node`、`+0x10 parent_node`、`+0x18 override_mat_ptr`。
- **`parent_scene`**：`+0x48 root_node`、`+0x100/+0x108/+0x110` 为 `attachments` 动态数组。
- **角色骨架区分标志**：**卡嘉/丹娜**有 `Null_BeltD01_Point_Scale` 且无 `Null_Saya_Sword_Anm`；**亚特鲁**反之。

### D. 战斗伤害与玩家无敌（`one_hit_999999` & `god_mode`）
| Hook 点 | 参考 RVA | 字节区间 | 说明 |
| :--- | :--- | :--- | :--- |
| `OneHit999999_RecvDmg` | `0x0238754` | `0x0238754..0x023875C` (9B) | `victim->team != 0 && attacker->team == 0 && esi > 0` → `esi = 999999` |
| `OneHit999999_DurDmg` | `0x0237B7F` | `0x0237B7F..0x0237B85` (7B) | 装甲耐久伤害 `xmm7 = 999999.0f` (`0x497423F0`) |
| `GodMode_AddHp` | `0x03811F0` | `0x03811F0..0x03811F4` (5B) | `CStatus::AddHp` 底层扣血拦截（`r8->team == 0 && xmm1 < 0` → `xmm1 = 0`），放行回血 |
| `GodMode_RecvDmg` | `0x023875D` | `0x023875D..0x0238763` (7B) | 紧跟 `OneHit999999_RecvDmg` 之后零重叠，归零玩家普攻/技能飘字 |
| `GodMode_DoT` | `0x023907D` | `0x023907D..0x0239081` (5B) | 归零玩家中毒/燃烧等 DoT 飘字 |

---

## 5. 实战踩坑记录（必读！不要再踩一遍）

1. **x64 跳板崩溃：必须做 16 字节动态栈对齐**：
   - 在 `AttachChildModel` 里直接用固定 `sub rsp, 0x28` 会导致首次挂接时 `0xC0000005` 崩溃（SSE/CRT 要求 `RSP` 16 字节对齐）。
   - **正确做法**：`push rbp; mov rbp, rsp; and rsp, -16; sub rsp, 0x20`（或用 `r12` 保存原 `rsp`），调用完 C 函数后 `mov rsp, rbp` 还原；`SyncOneAttachment` 还必须额外保存 `xmm0`/`xmm1`。
2. **不要在 `AttachChildModel` 里一次性改 `RightHand_Point` 的 `local_pos`**：
   - 实机验证证明，骨骼动画每帧都会把 `RightHand_Point` 的 `local_pos`（`+0x68/+0x6C/+0x70`）覆写回 `(0, 0, 0)`。
   - **正确做法**：钩在每帧执行的 `SyncOneAttachment`（`0x074B891`），只修改刚加载到**栈上**的 `M_world` 副本。
3. **绝对不要缓存 `pnode` 裸指针并在以后（如 `YsXMod_OnToggle` 或后台线程）写入**：
   - 切场景/回标题后旧的 `pnode` 会被内存池释放并重用给无关对象（日志中曾出现 `cur_lpos=(-0.0286, 0.9993, 1950.2667)`），盲写会直接写坏堆内存。
   - **正确做法**：`YsXMod_OnToggle` 只翻转原子开关 `std::atomic<uint32_t>`，由每帧同步 Hook 实时判定生效。
4. **静态替换 `equ0100.mdl` 无法热关闭，还会和实时 Hook 双重叠加**：
   - 引擎回标题不会卸载已缓存的 `equ0100.mdl`。切换到实时栈矩阵 Hook 后，必须把静态 `equ0100.mdl` 从 `override\` 移走（已备份到 `_cn_work\backup\equ0100.mdl`）。
5. **只拦截 `WndProc` 鼠标消息不够**：
   - 游戏不调用 `GetRawInputData`/`GetAsyncKeyState`/`GetKeyState`，而是用 **`GetRawInputBuffer`** 读原始鼠标输入。必须同时挂钩 `USER32.dll!GetRawInputBuffer` 并在 `F8` 打开时抽空缓冲返回 `0`。
6. **单靠冻结 `QueryPerformanceCounter` 无法暂停游戏**：
   - 实机确认 `QPC` IAT Hook 生效后游戏仍在动（模拟按帧数/固定 `dt` 推演）。
   - **正确做法**：在 `Hook_Present` 里做 `frozen_back` 快照 + `PeekMessageW` 消息泵 + `CopyResource` 恢复 + `g_orig_Present(sc, 1, flags)` 冻结帧循环。
7. **PowerShell 5.1 编码坑**：
   - 无 BOM UTF-8 的 `.ps1` 文件若包含中文引号或中文字符，PowerShell 5.1 会按 GBK 解析并报语法错误。构建脚本统一保持纯 ASCII（或 UTF-8 with BOM）。
   - Python 输出日文/特殊符号（如 `®`）到 PowerShell stdout 会触发 `UnicodeEncodeError: 'gbk'`，请在 Python 内直接以 `encoding="utf-8"` 写文件。
8. **不要用 `memset(patch, 0x90, sizeof(patch))` 覆写 `FF 25` 跳转指令的 `disp32`**：
   - 在 `exp_hud` 的 `InstallAddExpHook()` 中，整块填 `0x90` 会把 `FF 25 00 00 00 00` 里的 `patch[2..5]` 改成 `0x90909090`，导致跳转到错误地址触发 `0xC0000005`。
   - **正确做法**：先清零初始化 `patch`，保持 `patch[2..5] = 0x00`，仅对 `patch + 14` 之后的尾部填充 `0x90`。
9. **不要覆盖已有结论的假残留**：
   - `t_help.tbl` 307 条假名为孤立堆字符串；`system.dat` 8 条排名文本在官方 CLE 里同样是日文；`movie_sc/webm/ed.webm` 是日文字幕不挂载；`ui_menu_common_1.dds` / `ui_ship_etc.dds` / `ui_item_get.dds` 因 UV 差异已撤下。
10. **DX11 BackBuffer RTV 与多插件 Hook 共存红线**：
    - 在未 Hook `IDXGISwapChain::ResizeBuffers` 的前提下，**绝不要**跨帧长期持有指向 BackBuffer 的 `ID3D11RenderTargetView*`（否则切分辨率/全屏会导致 `ResizeBuffers` 返回 `DXGI_ERROR_INVALID_CALL` 黑屏崩溃）；保持每帧按需创建并立即 `Release()`。
    - `one_hit_999999`（`0x0238754..75C`）与 `god_mode`（`0x023875D..763`）共享同一函数相邻指令，修改任一特征码或长度时务必保证零字节重叠。

---

## 6. 常用操作 Runbook

### 编译全部 DLL（宿主 + 所有插件）
先关闭游戏，然后执行：
```powershell
powershell -ExecutionPolicy Bypass -File "<GAME_ROOT>\_cn_work\scripts\build_plugins_and_winmm.ps1"
```

### 同步纯源码至 GitHub 仓库
```powershell
powershell -ExecutionPolicy Bypass -File "<GAME_ROOT>\_cn_work\scripts\sync_to_github.ps1"
```

### 打包无汉化版 MOD 管理器 Release
```powershell
python "<GAME_ROOT>\_cn_work\scripts\package_mod_manager_release.py"
```
产物输出至 `_cn_work\release\YsX_PN_Mod_Manager_v1.0.zip`（自动排除 `zh_cn/`、日志与本地 `mods.cfg`，默认禁用全部示例插件）。
