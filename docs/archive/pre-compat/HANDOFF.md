# YsX PN Mod Manager 架构交接与演进手册（v1.8）

> 适用对象：接手 `YsX-PN-Mod-Manger` 公共框架维护、外审整改、自动化测试或新服务/内容 MOD 开发的开发者与 AI Agent。
> 当前基线：**Host v1.8 / Core ABI v1 / Plugin SDK API v11**
> 最后更新：2026-12-20

## 1. 当前架构总览

框架已从早期单层 MOD 加载器演进为**四层解耦架构**：

```text
winmm.dll (Thin Proxy, Core ABI v1, 仅导入 kernel32.dll)
  └── mod_manager\plugin.dll (Core Host v1.8, Plugin SDK API v11, 锁定不可禁用)
        ├── VFS 统一优先级仲裁 & 跨语言回退冲突审计
        ├── 依赖拓扑排序 (Kahn) & 串行 OnToggle 分发器 (g_dep_gen 批次中止)
        ├── 通用动态语言注册表 (lang_registry.cpp, tombstone 软撤销)
        ├── 跨插件版本化服务注册表 (register_service / get_service)
        ├── 三语 F8 DX11 管理面板 (自动重建 DX11 设备 / 真冻结帧暂停)
        │
        ├── core_ui\plugin.dll ("ysx.ui" v1, type=service, 锁定不可禁用)
        │     ├── 原生道具菜单第 6 个 MOD 页签 (PatchTransaction 原子提交/回滚)
        │     └── 共享 DX11 2D HUD 画布与描边文字渲染器
        │
        ├── core_world\plugin.dll ("ysx.world" v1, type=service, 锁定不可禁用)
        │     ├── t_event.tbl / t_map_info.tbl / #scp (.scpp) / .scene JSON 合并引擎
        │     ├── 版本号防丢更新 (g_registry_rev / g_built_rev)
        │     ├── 分代事务发布 (cache\core_world\gen_<N>\ + 失败回退上一代)
        │     └── 显式 ID 冲突拒绝 & 语言感知基底解析
        │
        └── 独立业务 MOD (exp_hud / dana_karja / god_mode / one_hit_999999 / 第三方内容 MOD)
```

## 2. 本阶段已全部落地的加固项

1. **核心与基础服务锁定**：`mod_manager`、`core_ui`、`core_world`（所有 `type=service`）在加载期强制 `locked=true`、`enabled=true`，F8 点击拦截 `TOGGLE_LOCKED`，健康时显示青色「基础服务」徽标，异常时正常透出 `DEGRADED`/`FAILED`。
2. **代理与内存安全**：
   - `winmm_proxy.cpp`：`EnsureRealWinmm()` 改为 `INIT_ONCE`，移除 `DllMain(DLL_PROCESS_DETACH)` 中的 `FreeLibrary`。
   - `sdk/ysx_patch_transaction.h`：全仓统一 `IsReadable`（排除 `PAGE_GUARD | PAGE_NOACCESS`）与 `TightenExecPage`（`core_ui`、`exp_hud`、`dana_karja`、`god_mode`、`one_hit_999999` 全部跳板收紧为 RX）。
3. **动态语言注册表 (`src/lang_registry.cpp`)**：`RevokeCustomLanguagesForMod` 改用 tombstone 软撤销，保持 `enum_id` 单调连续；白名单（`InsertVanillaPlusCustomLangs`）、Localizer、下拉菜单全链路过滤 `revoked`。
4. **Core UI (`plugins/core_ui/plugin.cpp`)**：
   - 6 处道具栏补丁接入持久化 `g_item_tab_tx`，服务注册失败时自动回滚；降级状态拒绝注册新物品；`Svc_UpdateModItem` 拒绝空/异主 `mod_id`。
   - `OnSharedPresent` 在共享锁下快照图层后释放锁再渲染；`YsXMod_Shutdown` 先清图层并 `WaitForPresentCallbacksDrain()` 再释放 DX11 渲染器；文字渲染复用自动扩容暂存 DIB。
5. **Core World (`plugins/core_world/plugin.cpp`)**：
   - 接入 `enumerate_effective_mods`（API v11）并按活跃所有者过滤补丁；
   - `g_registry_rev` / `g_built_rev` 消除并发重建丢更新；
   - `gen_<N>` 分代事务缓存发布，任一 `Merge*` 失败保留上一代完整缓存；
   - 显式 `event_id` / `area_id` 重复直接拒绝并记录 `EVENT_ID_CONFLICT` / `AREA_ID_CONFLICT`；
   - 原版语言（`0..6`）自动跳过 `provides_lang` 语言包基底，并规范化全语种路径前缀。
6. **Manager 生命周期 (`src/mod_manager.cpp`)**：
   - `CleanupModHostResources` 先清理 UI/HUD/World 注册项再注销服务；
   - `Host_GetService` 对非核心 ID 严格默认拒绝；
   - `g_dep_gen` 在上游插件运行期失败时立即中止同批次下游启用；
   - `g_reconcile_thread_active` 支持后台线程创建失败后的重试恢复；
   - `EnsureD3DResources` 每帧核对 DX11 设备变化并自动重建管线。

## 3. 正式 Release 前的待办清单（Roadmap）

### A. 仓库提交与自动化验证（高优先）
- [ ] **Git 纳入全部 v1.8 新增文件**：当前 `HEAD` 仍停留在 v1.6，提交前务必纳入 `plugins/core_ui/`、`plugins/core_world/`、`plugins/exp_hud/mod.ini`、`sdk/python/`、`sdk/ysx_patch_transaction.h`、`sdk/ysx_ui_service.h`、`sdk/ysx_world_service.h`、`src/lang_registry.cpp` 及全部更新后的文档。
- [ ] **升级 `scripts/verify.py`**：补齐 `core_ui` / `core_world`、API v11、服务锁定、日志时间戳对比与世界缓存校验。
- [ ] **补跑实机热切换回归**：进游戏按 `F8` 验证 `mod_manager`/`core_ui`/`core_world` 不可关闭、`god_mode`/`one_hit_999999`/`exp_hud` 热开关、`dana_karja` 重启徽标与大灯塔传送门正常触发。

### B. API v11 演进规划（中低优先，可在下个小版本推进）
- [ ] **调用者身份绑定**：在 `LoadPluginUnlocked` 中为每个插件绑定带 `owner` 上下文的 API 包装层，宿主忽略插件自报的 `mod_id`。
- [ ] **通用服务清理广播**：在服务注册接口中增加可选 `on_mod_cleanup(const char* mod_id)`，解除 `mod_manager.cpp` 对具体服务头文件的编译期依赖。
- [ ] **原版语言上限与当前语言提供者查询**：由宿主暴露 `vanilla_lang_count` 与 `get_active_language_owner`，替换 `core_world` 中的 `active_lang <= 6` 硬编码并支持多自定义语言包（如简中/繁中/韩文）同时安装。
- [ ] **原版表已有 ID 扫描**：在 `core_world` 合并 `t_event.tbl` / `t_map_info.tbl` 前扫描原版表已有 ID，阻止 MOD 与原版 ID 冲突；并定期清理不再使用的旧 `gen_<N>` 目录。
- [ ] **Hook 区间登记与 VFS 回退链**：在 SDK 中引入可选 Hook 地址区间登记与重叠告警，并支持 VFS 候选文件缺失时顺延尝试下一个解析器。

## 4. 构建与发布标准流程

```powershell
# 1. 干净构建
powershell -ExecutionPolicy Bypass -File ".\scripts\build.ps1"

# 2. 部署测试
powershell -ExecutionPolicy Bypass -File ".\scripts\install.ps1" -GameDir "<GAME_ROOT>"

# 3. 自动化校验
python .\scripts\verify.py --game-dir "<GAME_ROOT>" --build-dir ".\build" --mode installed

# 4. 打包 Release
powershell -ExecutionPolicy Bypass -File ".\scripts\package.ps1" -Version v1.8
```
