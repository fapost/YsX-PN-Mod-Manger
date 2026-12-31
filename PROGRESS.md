[English](PROGRESS.en.md) | **简体中文**

[Core 专项 A–G](docs/YSX_CORE_PLAN.md) · [覆盖矩阵](docs/YSX_CORE_COVERAGE.md) · [十项缺口](docs/YSX_CORE_GAPS.md)。A–E 离线交付已记录，静音播放受输出端阻塞，F/G 暂缓扩展。P2-02 与 R1–R5 仍待验。

# YsX PN Mod Manager & SDK 开发进度文档

> 当前正式版：**v1.0**（架构基线：**Host v1.9 + Core ABI v1 + Plugin SDK API v13 + 7 核心服务 `core_mod/`**） · [文档导航](docs/README.md) · [审计记录](docs/CODE_AUDIT_1_9.md)
> 详细实施路线与验收状态：[`docs/SDK_ROADMAP.md`](docs/SDK_ROADMAP.md) · [`docs/JOINT_TEST.md`](docs/JOINT_TEST.md)

## 一、核心约束（Hard Locks）
- **零覆盖原则**：严禁修改原版 `ysx_pn.exe`、`*.p3a`、`movie*`、`multilanguage\` 或任何原版游戏文件。
- **不改成长曲线**：禁止在任何 MOD `override\` 中修改 `t_status_base_define.tbl`。
- **分层解耦原则**：`winmm.dll` 仅作为纯薄代理引导层（仅导入 `kernel32.dll`）；`mod_manager\plugin.dll` 为强制常驻核心宿主；7 个基础服务（`ui_core`、`save_core`、`system_core`、`content_core`、`world_core`、`character_core`、`lang_core`）位于 `YsX PN Mod\core_mod\`；具体玩法/外观/地图内容 MOD 位于 `YsX PN Mod\mods\`。

## 二、当前架构与已完成模块

### 1. 宿主与七个核心服务
| 模块 | 服务接口 | 核心能力 |
| :--- | :--- | :--- |
| `mod_manager` | Core ABI v1 / Host API v13 | 拆分为 `mod_manager.cpp` + `mod_vfs.inc` + `mod_overlay.inc`；VFS 统一优先级仲裁与声明式零 DLL 规则（`vfs_when_lang` / `vfs_mount` / `vfs_alias`）、`parent=<mod_id>` 树形缩进与联动开关、进程级 AOB 扫描去重缓存、动态多语言注册表、代码补丁区间互斥、全局热键注册表、三语 `F8` 五页签诊断面板（首页核心状态折叠为紧凑单行）与标题 MOD 页桥接、三语存档依赖确认弹窗 |
| `ui_core` | `ysx.ui` v1 / `ysx.camera` v1 / `ysx.item_image` v1 | 原生道具栏第 6 个 `MOD` 页签（原子提交/回滚 + 商店空列表保护）、标题界面与游戏内主菜单（L3 / 鼠标中键动态图标提示）原生 5 页签 `MOD` 页（含标题 Logo 特效淡出/恢复与树形子 MOD 缩进）、共享 DX11 2D HUD 画布、WIC 图标预览、海图/屏幕淡入淡出/游戏文本只读查询与原生公告/ListMenu/商店扩展（`ui_queries.inc` + `title_mods.inc`）、6 份 MTSDF UI 字库着色器与 HD 图标 UV 自动缩放（`icon_uv_fix.h`）、共享相机仲裁 + 射线检测 + DXBC GPU 像素级遮挡锥体（`camera_service.inc` / `dxbc_occlusion.h`） |
| `save_core` | `ysx.save` v1 | 存档内嵌扩展（`YSXPNM01` / `YSXPNB01`）+ 独立 SHA-256 备份 + `@manifest/` 依赖清单 + 缺包续存保护与必需地图拦截 + 三语依赖提示 + 原版只读旗标/背包查询（`read_vanilla_flag` / `read_vanilla_item_count`）+ `SaveShare.exe` 导出导入工具 + 运行期句柄桥接 |
| `system_core` | `ysx.system` v1 | 独立系统权限核心：能力登记、地图/区域策略（`inherit` / `deny_external` / `allow_list`）、重叠区拒绝优先、临时授权、存档会话重置自动清理、玩法辅助权限裁决（`assist.combat`） |
| `content_core` | `ysx.content` / `ysx.media` / `ysx.music` / `ysx.motion` | 稳定键自动编号（角色/模型/动作/道具/音频/图标）、表模板同代合成、媒体与 Media Foundation 音轨服务、运行期失败包与依赖者自动隔离重算 |
| `world_core` | `ysx.world` v2 / `ysx.registration` v1 | 事件/地图/`#scp`（`.scpp`）/ `.scene` / `systems.ini` 爬墙策略分代事务发布（`PLAN_COMMIT` / `CACHE_ROLLBACK`）、失败包隔离重算、向 F8 暴露代次/编号/归属/隔离诊断 |
| `character_core` | `ysx.character` v1 | 独立角色模型与换装槽位优先级归属、缺失必需资源拦截、资源命中日志 |
| `lang_core` | `ysx.lang` v1 / `ysx.word` v1 | 多语言包自动发现与注册、统一词条目录（主包 + 独立译包按键回退与控制符校验） |

### 2. 可选玩法插件（9 个，共用 `sdk/ysx_plugin_util.h`）
- **`smart_camera`**：基于 `ysx.camera` v1，提供角落防乱转、多射线探测、临界阻尼弹簧臂、垂直缓冲带，以及基于 DXBC 像素着色器的多层次透视遮挡虚化（保护角色完整立柱与锁定深度）；已清理旧版 CPU 模型淡出死代码。
- **`fish_tracker`**：基于 `ysx.ui` + `ysx.save` 只读查询，按企鹅喂鱼标准在海图岛屿旁绘制批量徽章，并贴靠海图信息框显示缺口与海域专属鱼提示。
- **`free_materials`**：强化/升级/兑换/以物易物/改船免材料（热切换），采用 `FreeMat_RecipeTable` + `FreeMat_ShipTable` 双 AOB 动态定位与 FNV-1a 表指纹校验，并改用动态 `std::vector` 将 DLL 体积压降至 131 KB。
- **`mana_seed_shop`**：主世界解锁心像之岛后在桑德拉斯号占卜师吉拉处开放已收集玛那种子商店（通过 `ysx.ui` ListMenu/商店/公告服务与 `ysx.save` 接入），内置「金币购买（出售价 2×）」与「晶石兑换（精炼消耗 2×）」双页签、原生解锁提示及热切换安全保护。
- **`photo_mode`**：收敛至 `ysx.camera` v1 独占阶段，进入时先捕获未撞墙前的画面位姿，配合 `GetTimeScale` 与 4 条 `raw_dt` / 逆时间缩放 Hook 同步冻结/慢放眼镜探查时间与全部世界特效，支持 HUD/UI 特效过滤、三语状态栏与完整 `YsXMod_Shutdown` 资源释放。
- **`exp_hud`**：基于 `ysx.ui` v1 的实时经验条与升级飘字 HUD，已接入 `get_screen_fade_alpha` 防止过场黑屏提前显示。
- **`dana_karja`**：角色槽位替换 + `AttachChildModel`/`SyncOneAttachment` 栈矩阵武器挂点微调。
- **`god_mode`** & **`one_hit_999999`**：共用 `plugins/combat_assist.h` 与 `ysx_plugin_util.h`，均已接入 `ysx.system`（`assist.combat`）受挑战地图策略约束。

### 3. Python SDK 与统一 CLI（`sdk/python/ysx_content_sdk/` & `scripts/ysx.py`）
- **内容制作与资源工具**：`scp.py`、`tbl.py`、`scene.py`、`mod_builder.py`、`words.py`、`font_metrics.py`（FCV 字库缺字与前进量检查）、`motion.py`（同轴 + `--allow-non-coaxial` 世界增量四元数重定向 + 脚底/握点 FK 诊断）、`motion_slice.py`（共有关键帧无损切片）、`combat_report.py`（白猫 P3 只读战斗日志分析）。
- **统一 SDK CLI（`scripts/ysx.py`）**：`build`（单包校验与清单）、`check`（只读预检 + `--profile` + 失败包隔离重算）、`explain`（符号/编号/路径/词条归属追踪）、`pack`（干净作者打包，自动剔除缓存/日志/存档/符号链接）、`test --with-cpp`（全量 Python + C++ 单元与隔离 DLL 集成回归）。

## 三、验收和发布状态

此前实机构建的正式功能回归已通过。历史 65 项已归档，竞技场和白猫仅保留测试参考。当前 **v1.0 正式版**基线（含 `mana_seed_shop` 双页签商店、游戏内主菜单 MOD 入口、标题界面 VFX 淡出恢复、拍照模式眼镜探查全链路冻结/慢放与 `ysx_plugin_util.h` 共享原语收敛）已通过独立全量构建（`winmm.dll` + `mod_manager` + 16 个插件 + 6 份 MTSDF 着色器，0 警告 0 错误）以及 `tests/run_state_tests.cmd` 全部 **18 套** C++ 离线回归测试。v1.0 独立发布的日文高清包（`YsX_PN_HD_JP_v1.0.zip` / `hd_jp`）**未经完整实机测试**，已在包内说明中标注并默认关闭。

**单样本离线候选已推进至 P2-02 评审**。见[分阶段结果和待验项](docs/COMPAT_OFFLINE.md)。S1 的 49 条规则及 23 项动态语言探测通过。v13 增加可选只读查询，宿主启动预检，存档额外核对摘要和全部 19 个位置。实机与第二个真实版本待验，暂缓放行。

完整 CLI 集成测试需要外部游戏资源与开发样本。纯源码检查步骤见 [维护指南](docs/AGENT_GUIDE.md)。

## 四、常用命令
```powershell
# 全量构建（winmm.dll + mod_manager + 16 个插件 + 6 份 core_ui MTSDF 着色器）
powershell -ExecutionPolicy Bypass -File ".\scripts\build.ps1"

# 部署到游戏目录（需先关闭游戏）
powershell -ExecutionPolicy Bypass -File ".\scripts\install.ps1" -GameDir "<GAME_ROOT>"

# PE/ABI/SHA-256 核验
python .\scripts\verify.py --game-dir "<GAME_ROOT>" --build-dir ".\build" --mode core

# 统一 SDK 预检与全量 Python + C++ 离线回归
python .\scripts\ysx.py check --game "<GAME_ROOT>" --strict
python .\scripts\ysx.py test --game "<GAME_ROOT>" --with-cpp

# 打包 Release ZIP
powershell -ExecutionPolicy Bypass -File ".\scripts\package.ps1" -Version v1.9
```
