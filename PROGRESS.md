[English](PROGRESS.en.md) | **简体中文**

[Core 专项 A–G](docs/YSX_CORE_PLAN.md) · [覆盖矩阵](docs/YSX_CORE_COVERAGE.md) · [十项缺口](docs/YSX_CORE_GAPS.md)。A–E 离线交付已记录，静音播放受输出端阻塞，F/G 暂缓扩展。P2-02 与 R1–R5 仍待验。

# YsX PN Mod Manager & SDK 开发进度文档

> 源码基线为 `7f5d4a0` 加本地 v1.9 审计修复。[文档导航](docs/README.md) · [审计记录](docs/CODE_AUDIT_1_9.md)
> 当前架构基线：**Core ABI v1 + Plugin SDK API v13 + 7 核心服务（`core_mod/`）**
> 详细实施路线与验收状态：[`docs/SDK_ROADMAP.md`](docs/SDK_ROADMAP.md) · [`docs/JOINT_TEST.md`](docs/JOINT_TEST.md)

## 一、核心约束（Hard Locks）
- **零覆盖原则**：严禁修改原版 `ysx_pn.exe`、`*.p3a`、`movie*`、`multilanguage\` 或任何原版游戏文件。
- **不改成长曲线**：禁止在任何 MOD `override\` 中修改 `t_status_base_define.tbl`。
- **分层解耦原则**：`winmm.dll` 仅作为纯薄代理引导层（仅导入 `kernel32.dll`）；`mod_manager\plugin.dll` 为强制常驻核心宿主；7 个基础服务（`ui_core`、`save_core`、`system_core`、`content_core`、`world_core`、`character_core`、`lang_core`）位于 `YsX PN Mod\core_mod\`；具体玩法/外观/地图内容 MOD 位于 `YsX PN Mod\mods\`。

## 二、当前架构与已完成模块

### 1. 宿主与七个核心服务
| 模块 | 服务接口 | 核心能力 |
| :--- | :--- | :--- |
| `mod_manager` | Core ABI v1 / Host API v13 | VFS 统一优先级仲裁、动态多语言注册表、代码补丁区间互斥、全局热键注册表、存档包清单枚举、三语 `F8` 五页签诊断面板（MOD / 编号 / 归属 / 依赖 / 读取·存档）、三语存档依赖确认弹窗 |
| `ui_core` | `ysx.ui` v1 / `ysx.item_image` v1 | 原生道具栏第 6 个 `MOD` 页签（原子提交/回滚 + 商店空列表保护）、共享 DX11 2D HUD 画布、WIC 自定义道具图标预览 |
| `save_core` | `ysx.save` v1 | 存档内嵌扩展（`YSXPNM01` / `YSXPNB01`）+ 独立 SHA-256 备份 + `@manifest/` 依赖清单 + 缺包续存保护与必需地图拦截 + 三语依赖提示 + 运行期句柄桥接 |
| `system_core` | `ysx.system` v1 | 独立系统权限核心：能力登记、地图/区域策略（`inherit` / `deny_external` / `allow_list`）、重叠区拒绝优先、临时授权、存档会话重置自动清理、玩法辅助权限裁决（`assist.combat`） |
| `content_core` | `ysx.content` / `ysx.media` / `ysx.music` / `ysx.motion` | 稳定键自动编号（角色/模型/动作/道具/音频/图标）、表模板同代合成、媒体与 Media Foundation 音轨服务、运行期失败包与依赖者自动隔离重算 |
| `world_core` | `ysx.world` v2 / `ysx.registration` v1 | 事件/地图/`#scp`（`.scpp`）/ `.scene` / `systems.ini` 爬墙策略分代事务发布（`PLAN_COMMIT` / `CACHE_ROLLBACK`）、失败包隔离重算、向 F8 暴露代次/编号/归属/隔离诊断 |
| `character_core` | `ysx.character` v1 | 独立角色模型与换装槽位优先级归属、缺失必需资源拦截、资源命中日志 |
| `lang_core` | `ysx.lang` v1 / `ysx.word` v1 | 多语言包自动发现与注册、统一词条目录（主包 + 独立译包按键回退与控制符校验） |

### 2. 示例玩法插件（5 个）
- **`exp_hud`**：基于 `ysx.ui` v1 的实时经验条与升级飘字 HUD。
- **`dana_karja`**：角色槽位替换 + `AttachChildModel`/`SyncOneAttachment` 栈矩阵武器挂点微调。
- **`god_mode`**：`AddHp`/`RecvDamage`/`DoT` 三点拦截，已接入 `ysx.system`（`assist.combat`）受挑战地图策略约束。
- **`one_hit_999999`**：HP 与破甲 999999 实时开关，已接入 `ysx.system`（`assist.combat`）受挑战地图策略约束。
- **`photo_mode`**：自由相机、`GetTimeScale` 慢放/暂停、HUD 隐藏，状态栏已支持中/英/日三语。

### 3. Python SDK 与统一 CLI（`sdk/python/ysx_content_sdk/` & `scripts/ysx.py`）
- **内容制作与资源工具**：`scp.py`、`tbl.py`、`scene.py`、`mod_builder.py`、`words.py`、`font_metrics.py`（FCV 字库缺字与前进量检查）、`motion.py`（同轴 + `--allow-non-coaxial` 世界增量四元数重定向 + 脚底/握点 FK 诊断）、`motion_slice.py`（共有关键帧无损切片）、`combat_report.py`（白猫 P3 只读战斗日志分析）。
- **统一 SDK CLI（`scripts/ysx.py`）**：`build`（单包校验与清单）、`check`（只读预检 + `--profile` + 失败包隔离重算）、`explain`（符号/编号/路径/词条归属追踪）、`pack`（干净作者打包，自动剔除缓存/日志/存档/符号链接）、`test --with-cpp`（全量 Python + C++ 单元与隔离 DLL 集成回归）。

## 三、验收和发布状态

此前实机构建的正式功能与汉化回归已通过。历史 65 项已归档，竞技场和白猫仅保留测试参考。当前审计修复已通过独立构建、12 个状态测试程序、system_core DLL 测试、Python 注册规划测试和 24 项暂存检查。发布及隔离集成样例仅编译，仍有 6 条 C6320 告警，审计后 R1–R5 待统一实机验收。

**单样本离线候选已推进至 P2-02 评审**。见[分阶段结果和待验项](docs/COMPAT_OFFLINE.md)。S1 的 49 条规则及 23 项动态语言探测通过。v13 增加可选只读查询，宿主启动预检，存档额外核对摘要和全部 19 个位置。实机与第二个真实版本待验，暂缓放行。

完整 CLI 集成测试需要外部游戏资源与开发样本。纯源码检查步骤见 [维护指南](docs/AGENT_GUIDE.md)。

## 四、常用命令
```powershell
# 全量构建（winmm.dll + mod_manager + 12 个插件）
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
