[English](AGENT_GUIDE.en.md) | **简体中文**

# AGENT_GUIDE — *Ys X: Proud Nordics* MOD 管理器与插件框架维护手册

> 适用对象：后续接手维护、排查 Bug、适配游戏更新、开发新 MOD 插件或重新打包的 AI Agent / 开发者。
> 游戏目标：Steam 版 *Ys X: Proud Nordics*（NIS America 版）。
> 维护基线 v1.9 · Core ABI v1 · 插件 API v13 · 七个核心服务

## 本版维护入口

先看[进度](../PROGRESS.md)、[审计记录](CODE_AUDIT_1_9.md)、[验收状态](JOINT_TEST.md)和[下一步计划](SDK_ROADMAP.md)。此前实机结论仅适用于当时构建。审计修复仍需 R1–R5。竞技场、白猫和临时 F9 入口不随运行包发布，不安排相关实机测试。参考代码在 `tests/reference`，构建脚本扫描 `plugins`。

| 任务 | 先查这里 | 核对要点 |
| --- | --- | --- |
| 启动与服务 | `src/winmm_proxy.cpp`、`src/mod_manager.cpp`、`src/mod_vfs.inc`、`src/mod_overlay.inc` | 先查 `bootstrap.log`，再查 `chs_mod.log`。管理器位于 `mods/mod_manager`，七个服务位于 `core_mod`。`aob_scanner.cpp` 已做进程级标准化特征码去重缓存。 |
| 道具与读档 | `sdk/ysx_saved_item.h`、`plugins/save_core/manifest.inc`、`src/SaveShare.cs` | 持有和已读分键。取消不写入，切档重置展示，重复读档不重新发奖。纯替换包无状态时免提醒，地图与持久值保留依赖检查；`ysx.save` 另提供只读原版旗标/背包查询。 |
| 相机与输入 | `plugins/core_ui/camera_service.inc`、`plugins/smart_camera`、`plugins/photo_mode`、`src/photo_input.h` | `ui_core` 独占 `MainCamera::Update` 与 `CFollowCameraActor::UpdateCore` 并托管 DXBC GPU 像素遮挡锥体；`photo_mode` 走 `ysx.camera` 独占阶段（F6/Insert 进入，Esc 退出，F7 切 1/5/10/20 倍移速），`smart_camera` 自动让权。 |
| 插件开发 | `sdk/ysx_mod_plugin.h`、`sdk/ysx_optional_api.h`、`sdk/ysx_plugin_util.h` | 使用 API v13。追加字段前保留旧布局，访问可选尾字段前检查尺寸和函数指针；跨插件公共工具统一复用 `ysx_plugin_util.h`。零 DLL 数据包支持 `vfs_when_lang`/`vfs_mount`/`vfs_alias` 及 `parent=<mod_id>` 树形挂载与联动开关。 |
| 构建与分发 | scripts/build.ps1、stage.ps1、package.ps1 | 使用独立输出目录。保留玩家配置、注册表和存档。发布前检查实际 ZIP 的目录和哈希。 |

### 无游戏资源的 SDK 验证

在仓库根目录打开 x64 Visual Studio 开发者命令提示符，使用 Python 3.10 或更高版本。

```bat
python scripts/package_cpp_sdk.py release/YsX-Common-CPP-SDK.zip
cl /nologo /std:c++17 /EHsc /utf-8 /Isdk tests/saved_item_state_test.cpp
saved_item_state_test.exe
```

[道具示例](../sdk/ysx_saved_item.md) 可独立验证。完整 CLI 集成测试依赖本机的游戏和开发用样本。不要将样本、存档、日志或测试输出加入源码提交。

### 版本与资源边界

源码包含管理器、七核心、九个可选插件的代码和通用语言接口。第三方语言插件源码、译文、字库和模型资源留在仓库外。`package.ps1` 只组装框架与插件文件。制作带资源的发行包时，在干净目录另行加入获准分发的资源。禁止从正在使用的游戏目录整树打包。

### 部署前离线验证

在仓库根目录使用 Visual Studio x64 开发者 PowerShell。暂存目录每次新建。core 检查覆盖暂存产物，实机结果单独记录。

```powershell
.\scripts\build.ps1
.\tests\run_state_tests.cmd
$stage = Join-Path $env:TEMP ("ysx-check-" + [guid]::NewGuid())
.\scripts\stage.ps1 -StageDir $stage -SrcBuild "$PWD\build"
python .\scripts\verify.py --game-dir $stage --build-dir .\build --mode core
```

## 1. 不可违反的核心约束（Hard Invariants）

在执行任何修改前，**必须遵守以下规则**：

1. **零覆盖原版文件**：严禁修改游戏根目录下的 `ysx_pn.exe`、`*.p3a`、`movie/`、`movie_jp/`、`multilanguage/`。所有改动仅通过旁路代理 `winmm.dll` 与 `YsX PN Mod/` 目录生效。
2. **不改成长曲线**：禁止修改 `t_status_base_define.tbl`。
3. **四层解耦红线**：
   - `winmm.dll` 仅作为轻量代理与核心引导器（零 D3D11/DXGI/GDI/Shell/User32 导入），硬编码并下发唯一权威核心 ID（`"mod_manager"`）。
   - `mod_manager\plugin.dll` 作为强加载不可禁用的核心宿主（Core ABI v1，Plugin SDK API v13）。
   - 7 个核心服务位于 `YsX PN Mod\core_mod\`（`ui_core`、`save_core`、`system_core`、`content_core`、`world_core`、`character_core`、`lang_core`，`type=service` 强制常驻不可禁用）。
   - 具体玩法/外观/地图剧情功能遵循 **1 MOD = 1 可选 `plugin.dll`** 或纯声明式 `world_patch.ini`，插件编译仅依赖独立 `sdk/`。

## 2. 架构设计说明（v1.9）

1. **版本化 Core ABI (`sdk/ysx_core_abi.h`) & 线程安全代理 (`src/winmm_proxy.cpp`)**：
   - `winmm.dll` 使用 `INIT_ONCE` 无竞态延迟加载系统 `winmm.dll`，移除 `DllMain(DLL_PROCESS_DETACH)` 中的 `FreeLibrary` 避免 Loader Lock 死锁；调用 `YsXCore_GetABIVersion()` 与 `YsXCore_BootstrapV1()` 引导核心宿主，拒绝不兼容版本并刷新 `YsX PN Mod\logs\bootstrap.log`。
2. **服务注册表与权威有效 MOD 枚举 (`sdk/ysx_mod_plugin.h` API v13, `src/mod_manager.cpp`)**：
   - 宿主提供 `register_service` / `get_service` / `unregister_services_by_mod` 与 `enumerate_effective_mods`：拒绝跨 MOD 覆盖同名服务；`get_service` 校验提供方活跃状态（非核心 ID 必须在活跃表内）；`CleanupModHostResources` 严格按“先清理 UI/HUD/World 注册项 → 再注销服务”执行。
   - 核心宿主（`mod_manager`）与基础服务 MOD（`type=service`）在 `ScanModsLocked` 中自动设为 `locked=true`、`enabled=true`，无法通过 F8 或 `mods.cfg` 关闭。
3. **统一串行插件开关分发器与 4 状态同步调度 (`src/mod_manager.cpp`)**：
   - 所有 `OnToggle` 入口统一更新 `desired_enabled` 与 `desired_gen`，由单一串行分发器按依赖拓扑顺序（先反向关闭、后正向开启）派发并丢弃过期代次；新增 `g_dep_gen` 在上游插件于启用批次中上报 `FAILED` 时立刻中止剩余下游启用；后台重算通过 `g_reconcile_thread_active` 支持线程创建失败后的重试恢复。
   - `EnsureD3DResources` 每帧通过 `sc->GetDevice()` 核对当前 DX11 设备，设备重建时自动释放旧管线并重绑。
4. **共享原子补丁、AOB 去重缓存与跨插件工具 (`sdk/ysx_patch_transaction.h`, `sdk/ysx_plugin_util.h`, `src/aob_scanner.cpp`)**：
   - `ysx_patch` 统一提供 `IsReadable`（排除 `PAGE_GUARD | PAGE_NOACCESS` 并防溢出）、`TightenExecPage`（写完跳板立刻收紧为 `PAGE_EXECUTE_READ` + `FlushInstructionCache`）与 `PatchTransaction`（原子提交与失败全回滚）。
   - `ysx_plugin_util.h` 集中封装 `ReportStatus`、`GetService`、`ResolveUiLang`、`Utf8ToWide`/`WideToUtf8`、`ResolveRip`、`PatchRelJump`、`StageNearDetour`（自动 `claim_code_patch` + 可选 RIP 重定位）、`VerifyS1PeImage`、`FindMsvcRbTreeNode`、`IsAlignedUserPtr` 与 `IsPlausiblePtr`，消除各插件重复样板。
   - `src/aob_scanner.cpp` 按标准化特征码字节对 `.text` 唯一命中结果做进程级缓存，预检与插件重复扫描同一特征码直接命中。
5. **通用动态语言注册表与声明式 VFS (`src/lang_registry.cpp`, `src/mod_vfs.inc`)**：
   - 宿主在 `early_init` 前只读探测原版语言表与 `MESS_SETTINGS`；插件在 `YsXMod_EarlyInit` 调用 `register_custom_language(&desc)` 领取动态枚举 ID；`RevokeCustomLanguagesForMod` 使用 tombstone（`revoked = true`）保持 `enum_id` 单调连续；无有效自定义语言时 0 字节修改。
   - `mod.ini` 支持 `vfs_when_lang`（如 `ja` / `provider:<mod_id>`）、`vfs_mount`、`vfs_alias` 实现零 DLL 按语言自动隔离生效的数据包；支持 `parent=<mod_id>` 在 F8 与标题 MOD 页中展示树形缩进连线并自动联动父子开关（不影响 VFS 优先级）。
6. **核心服务 `core_ui`（`"ysx.ui"` v1 / `"ysx.camera"` v1, `plugins/core_ui/`）**：
   - 接管原生道具栏第 6 个 `MOD` 页签（原子提交/回滚）与标题界面 / 游戏内主菜单（L3 / 鼠标中键）原生 5 页签 `MOD` 页（`title_mods.inc`，含标题 Logo `EffectMgr` 特效淡出/恢复与子 MOD 树形缩进前缀）；通过 `ui_queries.inc` 与 `title_mods.inc` 提供海图/屏幕淡入淡出/游戏文本只读查询以及原生公告（`show_announce`）、ListMenu 钩子（`register_list_menu_hook`）、原生商店启动（`open_shop_menu` / `is_main_menu_open`）；提供 6 份 MTSDF UI 着色器与 `icon_uv_fix.h` 2×/HD 图标图集 UV 修正。
   - `camera_service.inc` + `dxbc_occlusion.h` 统一托管 `MainCamera::Update`、`CFollowCameraActor::UpdateCore`、`Scene::RayCast` 及 DXBC GPU 像素级遮挡锥体（cb13），`photo_mode` 走独占阶段、`smart_camera` 走跟随阶段且无旧版 CPU 模型淡出死代码。
   - `OnSharedPresent` 串行绘制每帧，`hud_layers.inc` 在回调前释放注册表锁；注销取消待执行项，跨线程注销等待执行结束，自注销不自锁。
7. **核心服务 `core_world`（`"ysx.world"` v2, `plugins/core_world/plugin.cpp`）**：
   - 支持 `world_patch.ini` 声明式接入与 C ABI 动态注册，动态合并 `t_event.tbl`、`t_map_info.tbl`、可重定位 `#scp`（`.scpp`）与 `.scene` JSON。
   - **一致性与事务保障**：通过 `g_registry_rev` / `g_built_rev` 消除并发重建丢更新；每次合并输出到独立 `YsX PN Mod\cache\core_world\<session>\gen_<N>\` 目录，全部成功才原子切换 `g_merged_vfs_map`，失败自动 `CACHE_ROLLBACK` 保留上一代完整缓存；显式 `event_id` / `area_id` 冲突直接拒绝并告警；按 `enumerate_effective_mods` 过滤活跃所有者并随游戏语言自动切换基底（原版语言跳过 `provides_lang` 语言包）。
   - **优先级提示**：`world_core` 优先级高于普通内容 MOD，会接管其合并的 8 类世界核心表/脚本/场景路径；普通内容 MOD 应通过 `world_patch.ini` 或 `ysx.world` API 声明增量补丁，而非直接在 `override/` 覆盖整张 `t_event.tbl` / `t_map_info.tbl`。

## 3. 目录与产物结构

### 运行时（游戏根目录，与 `ysx_pn.exe` 同级）
- `winmm.dll`：轻量代理与核心引导器（删除或改名为 `winmm.dll.off` 即还原纯原版）。
- `YsX PN Mod/`：
  - `mods.cfg`：界面语言偏好（`ui_lang`）与各 MOD 开关配置（原子落盘写入）
  - `cache/core_world/<session>/gen_<N>/`：`core_world` 分代事务合并缓存
  - `mods/mod_manager/` 为宿主，`core_mod/<id>/` 存放七个基础服务。
  - `mods/<id>/`：独立 MOD 目录（`mod.ini`、可选 `world_patch.ini`、`override/`、`plugin.dll`）
  - `logs/bootstrap.log` & `logs/chs_mod.log`：代理引导日志与宿主/插件运行日志

### 仓库源码布局
- `sdk/`：`ysx_core_abi.h`、`ysx_mod_plugin.h`（API v13）、`ysx_ui_service.h`、`ysx_camera_service.h`、`ysx_camera_arbiter.h`、`ysx_world_service.h`、`ysx_patch_transaction.h`、`ysx_plugin_util.h`、`ysx_overlay_quad.h`、`python/ysx_content_sdk/`（`tbl.py`、`scp.py`、`scene.py`、`mod_builder.py`）
- `src/`：`winmm_proxy.cpp`、`winmm.def`、`aob_scanner.cpp`、`chs_mod_core.h`、`lang_registry.cpp`、`vfs_hooks.cpp`、`mod_manager.cpp`、`mod_vfs.inc`、`mod_overlay.inc`、`title_mods.h`、`photo_input.h`、`SaveShare.cs`
- `plugins/` 包含管理器清单、七个核心服务和九个可选插件（`smart_camera`、`fish_tracker`、`free_materials`、`mana_seed_shop`、`photo_mode`、`exp_hud`、`dana_karja`、`god_mode`、`one_hit_999999`），源码名与安装 ID 的映射见[文档导航](README.md)。
- `scripts/` 包含 build、stage、install、package、verify 和 ysx 等工具。

## 4. 核心 Hook、IAT 与结构体数据速查

> **适用范围**　以下速查表只描述已核对样本。部分模块使用 AOB，VFS 和回标题仍依赖局部偏移。`save_core` 有明确的版本限制及固定地址。唯一命中不能证明对象布局、调用约定或存档格式兼容。详见[推进计划](SDK_ROADMAP.md)。

### A. 核心宿主与控制层（`src/mod_manager.cpp`, `src/vfs_hooks.cpp`）
| 功能 | 入口 / 参考 RVA | AOB / 导入符号 | 关键行为 |
| :--- | :--- | :--- | :--- |
| **通用 VFS 旁路** | `FileStream::Open` | `vfs_open_call_0x7e05e2` | 统一按 `(priority DESC, mod_id ASC)` 仲裁 `override/` 与插件 VFS 解析器，支持全语种前缀回退与跨语言冲突审计 |
| **强制回标题** | `ReturnToTitle_UI`<br>`0x05AFC16..0x05AFC4B` | `E8 ? ? ? ? 4C 8D 0D ? ? ? ? 48 8B 0D ? ? ? ? 48 81 C1 B8 E3 01 00 E8 ? ? ? ? 48 8B 0D ? ? ? ? 0F 57 C9 48 81 C1 B8 E3 01 00 E8 ? ? ? ?` | 动态解析 `prep`, `"ToTitle"`, `app_slot`, `queue`, `flush` (`xmm1=0.0f`), `mgr = app + 0x1E3B8` |
| **鼠标原始输入断流** | IAT Hook | `USER32.dll!GetRawInputBuffer` | `F8` 打开期间抽空缓冲并返回 `0`，配合 `Hook_WndProc` 拦截全部鼠标消息与 `WM_INPUT` |
| **暂停时钟补偿** | IAT Hook | `KERNEL32.dll!QueryPerformanceCounter` | 累加暂停 tick 至 `g_paused_qpc_total`，每帧 >200 次自动放行防死锁 |
| **冻结帧真暂停** | `Hook_Present` | DXGI SwapChain vtable `[8]` | `F8` 打开时拷贝 `frozen_back`，在 60Hz VSync 循环内处理消息 + `CopyResource` + 重绘面板 |

### B. 角色挂点实时偏移（`plugins/dana_karja/plugin.cpp`）
| Hook 点 | 参考 RVA | AOB / 偏移 | 说明 |
| :--- | :--- | :--- | :--- |
| `AttachChildModel` 尾调用包装 | `0x074B217`（`base+6`） | `49 8B D0 48 8B CD E8 ? ? ? ? 48 8B E8 48 85 ED 0F 84 ? ? ? ? 80 3B 00 4C 8B 76 48` | 包装 `call FindNode` 识别角色骨架并记录 `(parent_node, child_model)` |
| `SyncOneAttachment` 栈矩阵 | `0x074B891`（`base+30`, 11B） | `0F 10 41 78 0F 29 45 30 0F 10 89 88 00 00 00 0F 29 4D 40 0F 10 81 98 00 00 00 0F 29 45 50 0F 10 89 A8 00 00 00 0F 29 4D 60 48 85 D2 74` | 执行原 11B 后仅修改 `[rbp+0x30..0x6F]` 栈矩阵副本，零堆写入 |

### C. 战斗伤害与玩家无敌（`one_hit_999999` & `god_mode`）
| Hook 点 | 参考 RVA | 字节区间 | 说明 |
| :--- | :--- | :--- | :--- |
| `OneHit999999_RecvDmg` | `0x0238754` | `0x0238754..0x023875C` (9B) | `victim->team != 0 && attacker->team == 0 && esi > 0` → `esi = 999999` |
| `OneHit999999_DurDmg` | `0x0237B7F` | `0x0237B7F..0x0237B85` (7B) | 装甲耐久伤害 `xmm7 = 999999.0f` (`0x497423F0`) |
| `GodMode_AddHp` | `0x03811F0` | `0x03811F0..0x03811F4` (5B) | `CStatus::AddHp` 底层扣血拦截（`r8->team == 0 && xmm1 < 0` → `xmm1 = 0`），放行回血 |
| `GodMode_RecvDmg` | `0x023875D` | `0x023875D..0x0238763` (7B) | 紧跟 `OneHit999999_RecvDmg` 之后零重叠，归零玩家普攻/技能飘字 |
| `GodMode_DoT` | `0x023907D` | `0x023907D..0x0239081` (5B) | 归零玩家中毒/燃烧等 DoT 飘字 |

## 5. 实战避坑记录

1. **x64 跳板崩溃：必须做 16 字节动态栈对齐并收紧 RX 权限**：裸汇编跳板中用 `and rsp, -16` 对齐栈并保存易失 XMM 寄存器，写完跳板后务必调用 `ysx_patch::TightenExecPage(stub, size)` 取消写权限。
2. **禁止在 `DllMain(DLL_PROCESS_DETACH)` 调用 `FreeLibrary`**：会导致 Loader Lock 死锁。
3. **回调与锁**　调用第三方代码前释放注册表锁和管理器状态锁。绘制帧仍由帧锁串行保护。HUD 回调不得同步等待正在注销自己的线程。
4. **不要缓存游戏对象裸指针到外部线程写入**：切场景后内存池会复用到其它对象；`YsXMod_OnToggle` 只翻转原子开关。
5. **DX11 BackBuffer RTV 与多插件 Hook 共存红线**：绝不跨帧持有 BackBuffer RTV；`one_hit_999999` 与 `god_mode` 相邻字节区间必须保持零重叠。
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
powershell -ExecutionPolicy Bypass -File ".\scripts\package.ps1" -Version v1.9
```
