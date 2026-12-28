[English](README.en.md) | **简体中文**

项目效果演示（视频含第三方展示内容，本仓库仅提供纯通用 MOD 管理器框架与示例插件源码）：
https://www.bilibili.com/video/BV18MUizWEGW

# YsX PN Mod Manager (v1.9)

面向 *Ys X: Proud Nordics*（Steam / NIS America 版）的**零覆盖侧载宿主 + 分层核心服务 MOD 框架与内容 SDK**。

采用**四层解耦架构**：轻量 `winmm.dll` 代理引导层（仅导入 `kernel32.dll`）→ 核心宿主 `mod_manager\plugin.dll`（Core ABI v1，Plugin SDK API v13，强制常驻不可禁用）→ **7 个分层基础服务 MOD**（位于 `YsX PN Mod\core_mod\`：`ui_core`、`save_core`、`system_core`、`content_core`、`world_core`、`character_core`、`lang_core`，强制常驻不可禁用）→ 独立玩法/外观/地图剧情 MOD（遵循 **1 MOD = 1 可选 `plugin.dll`** 或纯声明式 `content.ini` / `world_patch.ini` / `character.ini` / `systems.ini`）。在不修改 `ysx_pn.exe`、`*.p3a` 或任何原版游戏文件的前提下，提供统一优先级 VFS 散文件覆盖、动态多语言槽与词条目录、存档内嵌扩展与缺包保护、地图能力权限隔离、原生道具栏 MOD 页签与共享 DX11 HUD 渲染管线、事务分代世界数据动态合并与失败包隔离重算、统一 Python SDK CLI（`scripts/ysx.py`），以及支持中/英/日三语自动识别的 `F8` 五页签 DX11 管理与诊断面板。

> **声明**：本仓库**仅包含纯源码、独立构建脚本、内容制作 Python SDK 与技术文档**，不包含任何游戏原始资产、二进制文件或第三方本地化资源。

**游戏更新兼容性**　[当前源码候选](docs/COMPAT_OFFLINE.md)仅完成单版本离线检查。未知 EXE 不安装存档扩展。原版另存可能丢失 MOD 数据，请保留原始存档和备份。[推进计划](docs/SDK_ROADMAP.md) · [验收状态](docs/JOINT_TEST.md)

## v1.9 架构更新

当前使用 Core ABI v1 和插件 API v13，含七个核心服务与五个可选插件。[维护指南](docs/AGENT_GUIDE.md) · [开发进度](PROGRESS.md) · [Python SDK](sdk/python/README.md) · [道具 SDK](sdk/ysx_saved_item.md)

源码可独立构建，丹娜资源和游戏汉化包单独提供。使用预编译版时先关闭游戏，备份已有 mods.cfg，选择一份运行包解压到 ysx_pn.exe 所在目录，按 F8 打开管理器。Standard 不附带汉化，覆盖安装不会删除先前安装的语言包。两版均不安装竞技场和白猫。

## 目录结构

```text
YsX-PN-Mod-Manger/
├── sdk/
│   ├── ysx_core_abi.h          # 独立 Core ABI v1（YsXCore_GetABIVersion / YsXCore_BootstrapV1 / YsXCore_Shutdown）
│   ├── ysx_mod_plugin.h        # 独立插件 C ABI 头文件（YsXModHostAPI v13，含服务注册表、有效 MOD 枚举/变更通知与语言注册表）
│   ├── ysx_ui_service.h        # 共享 UI 服务 C ABI（"ysx.ui" v1：原生道具 MOD 页签 + 共享 DX11 2D HUD 画布）
│   ├── ysx_world_service.h     # 共享世界服务 C ABI（"ysx.world" v2：事件/地图/脚本/场景注册与合并）
│   ├── ysx_patch_transaction.h # 纯头文件原子内存补丁事务（PatchTransaction / PAGE_GUARD 可读检查 / RX 跳板权限收紧）
│   ├── ysx_overlay_quad.h      # 纯头文件 D3D11 叠加层工具（QuadPipeline / 动态纹理 / D3D11StateGuard）
│   └── python/                 # 内容制作 Python SDK（ysx_content_sdk：tbl / scp / scene / mod_builder）
├── src/
│   ├── winmm_proxy.cpp         # 轻量代理 + 29 个 WINMM 转发 + INIT_ONCE 延迟加载 + bootstrap.log 引导日志与看门狗
│   ├── winmm.def               # 导出符号定义
│   ├── aob_scanner.cpp         # 严格唯一特征码扫描（仅命中 1 次时生效）与宽字符日志
│   ├── chs_mod_core.h          # 核心宿主内部接口（v1.9，原子 Overlay 能力状态 + 动态语言注册表）
│   ├── lang_registry.cpp       # 通用动态语言注册表（自动扩容语言枚举/Localizer/设置菜单，支持撤销与多语言共存）
│   ├── vfs_hooks.cpp           # 通用 FileStream::Open VFS 挂钩（全语言生效、SEH 安全拷贝）
│   └── mod_manager.cpp         # 核心宿主：发现、依赖拓扑与批次回退、服务注册表、VFS 冲突审计、串行分发器、三语 F8 面板
├── plugins/
│   ├── mod_manager/            # 核心宿主 MOD 清单（中/英/日简介；身份由 winmm.dll 硬编码下发）
│   ├── core_ui/                # 核心服务 ui_core（"ysx.ui" / "ysx.item_image" v1）：道具栏 MOD 页签 + 共享 DX11 HUD + 图标预览
│   ├── save_core/              # 核心服务 save_core（"ysx.save" v1）：存档内嵌扩展、独立备份、缺包清单与运行期句柄桥接
│   ├── core_system/            # 核心服务 system_core（"ysx.system" v1）：能力权限、地图/区域策略与玩法辅助裁决
│   ├── core_content/           # 核心服务 content_core（"ysx.content" / "ysx.media" / "ysx.music" / "ysx.motion" v1）：统一编号与媒体
│   ├── core_world/             # 核心服务 world_core（"ysx.world" v2 / "ysx.registration" v1）：事件/地图/#scp/.scene 事务分代合并
│   ├── core_character/         # 核心服务 character_core（"ysx.character" v1）：独立角色路由与服装槽位归属
│   ├── core_lang/              # 核心服务 lang_core（"ysx.lang" / "ysx.word" v1）：多语言包发现与统一词条目录
│   ├── exp_hud/                # 示例插件：基于 ysx.ui v1 共享画布的实时经验条 HUD
│   ├── dana_karja/             # 示例插件：模型替换 + 每帧栈矩阵挂点微调（hot_toggle=0）
│   ├── god_mode/               # 示例插件：玩家无敌（接入 ysx.system assist.combat 权限约束）
│   ├── one_hit_999999/         # 示例插件：一刀 999999 与破甲 999999（接入 ysx.system assist.combat 权限约束）
│   └── photo_mode/             # 示例插件：自由相机、慢放/暂停与三语 HUD
├── scripts/
│   ├── build.ps1               # 仓库独立构建脚本（相对路径，自动定位 VS，自动发现 plugins/）
│   ├── install.ps1             # 部署脚本（通过 -GameDir 指定游戏目录，支持 -CoreOnly）
│   ├── package.ps1             # Release ZIP 打包脚本（默认 v1.9，暂存 7 个核心服务）
│   ├── verify.py               # 自动验证脚本（支持 --mode core / installed）
│   └── ysx.py                  # 统一 SDK CLI（build / check / explain / pack / test）
├── docs/
│   ├── AGENT_GUIDE.md          # 维护手册（中文）：架构、Hook/AOB/结构体偏移与避坑指南
│   ├── AGENT_GUIDE.en.md       # Maintenance Guide (English)

├── PROGRESS.md                 # 开发进度记录（中文）
├── PROGRESS.en.md              # Development Progress (English)
├── README.md                   # 项目说明（中文）
└── README.en.md                # Project README (English)
```

运行时的游戏目录布局：

```text
<游戏根目录>/
├── winmm.dll                   # 轻量代理引导层（升级 Manager 或插件无需重新编译代理）
└── YsX PN Mod/
    ├── cache/
    │   └── core_world/<session>/gen_<N>/ # core_world 分代事务合并缓存目录（零覆盖原版与源 MOD）
    ├── logs/
    │   ├── bootstrap.log       # 代理层每次启动刷新的独立引导/ABI/超时诊断日志
    │   └── chs_mod.log         # 核心宿主与全部插件运行日志
    ├── mods.cfg                # 界面语言偏好（ui_lang）与各 MOD 开关配置（1=启用，0=关闭；原子落盘写入）
    ├── core_mod/               # 七个服务，各自包含 mod.ini 和 plugin.dll
    │   ├── ui_core/
    │   ├── save_core/
    │   ├── system_core/
    │   ├── lang_core/
    │   ├── content_core/
    │   ├── world_core/
    │   └── character_core/
    └── mods/
        ├── mod_manager/        # 核心宿主 MOD（强制常驻，不可禁用）
        └── <mod_id>/
            ├── mod.ini         # name/desc（支持 _zh/_en/_ja）、type=service、provides_lang、priority、hot_toggle、requires 等
            ├── world_patch.ini # 可选：声明式世界补丁清单（由 core_world 自动合并，按规则检查冲突）
            ├── plugin.dll      # 可选：动态 Hook 插件（编译仅依赖 sdk/）
            └── override/       # 可选：按游戏相对路径组织的覆盖资源
```

## 核心特性

- **四层解耦架构 + 独立 Core ABI v1（v1.9 基线）**
  - `winmm.dll` 零图形/UI/Shell 依赖（仅导入 `kernel32.dll`），使用 `INIT_ONCE` 无竞态延迟加载系统 `winmm.dll`，完整转发 29 个符号，在主线程 `GetStartupInfoW` 同步引导 `mod_manager\plugin.dll`，每次启动刷新 `bootstrap.log`。
  - 核心宿主（`mod_manager`）及所有基础服务 MOD（`type=service`，如 `ui_core`、`world_core`）默认锁定常驻不可禁用，普通 MOD 无法在 `mod.ini` 中伪造 `locked=1` 权限。
- **插件服务注册表与 Plugin SDK API v13**
  - 宿主提供通用服务注册表（`register_service` / `get_service` / `unregister_services_by_mod`）与有效 MOD 权威枚举接口（`enumerate_effective_mods`），支持跨插件按接口版本解耦调用并校验提供方活跃状态与防异主覆盖。
  - `core_ui`（`"ysx.ui"` v1）接管原生道具栏第 6 个 `MOD` 页签（原子事务补丁 + 失败全回滚 + 归属权校验）与共享 DX11 2D HUD 渲染管线（按帧串行绘制，注销时取消待回调图层），让 `exp_hud` 等插件彻底摆脱 DX11 样板代码。
  - `core_world`（`"ysx.world"` v2）提供 `t_event.tbl`、`t_map_info.tbl`、可重定位 `#scp` 脚本（`.scpp`）与 `.scene` JSON 的运行时多 MOD 动态合并引擎，采用 **版本号防丢更新 + `gen_<N>` 分代事务发布 + 显式 ID 冲突拒绝 + 语言感知基底解析**，检测并拒绝无法合并的冲突。
- **统一优先级 VFS、依赖拓扑与串行状态调度**
  - 挂钩 `FileStream::Open`，按 `(priority DESC, mod_id ASC)` 统一仲裁所有 `override/` 与插件 VFS 解析器；支持多语言前缀回退（`table_eng/jp/fre/ger/spa`、`script_*`、`ui_*`）与跨语言冲突审计。
  - Kahn 拓扑排序加载、全量循环依赖检测、带 `g_dep_gen` 批次中止的串行 `OnToggle` 分发器与 4 状态后台重算调度（`Idle / Scheduled / Running / RunningPending`）。
- **通用动态语言注册表与三语 `F8` DX11 面板**
  - 动态语言注册表（`src/lang_registry.cpp`）按 `orig_max + 1` 自动分配语言枚举，支持软撤销（tombstone）与多语言包无冲突共存；未安装语言包时 0 字节修改。
  - 进程内 `F8` 悬浮管理面板支持中/英/日自动识别与手动切换、拖动、真冻结帧暂停、DX11 设备变更自动重建、`WndProc` + `GetRawInputBuffer` 输入隔离、`QueryPerformanceCounter` 时钟补偿与原生 `"ToTitle"` 安全回标题。

<img width="2560" height="1440" alt="20261219144137_1" src="https://github.com/user-attachments/assets/e6f80e00-4076-4086-a339-8156952ee52b" />
<img width="2560" height="1440" alt="20261219144119_1" src="https://github.com/user-attachments/assets/128727ec-6c5e-49d8-bb3c-e41fcfd2edcc" />
<img width="2560" height="1440" alt="20261219144206_1" src="https://github.com/user-attachments/assets/a4767b7d-0934-4d1c-bb8c-6a60c4325b64" />
<img width="2560" height="1440" alt="20261219144232_1" src="https://github.com/user-attachments/assets/560e1479-8913-4f7c-a8cc-2d5f72107694" />
<img width="2560" height="1440" alt="20261219144247_1" src="https://github.com/user-attachments/assets/b86b02b9-3090-4fcb-ac6d-ebf40810b4dd" />

## 独立构建、部署与验证

1. 安装 Visual Studio（MSVC x64 C++ 生成工具）。
2. 在仓库根目录执行独立构建（默认输出至 `.\build\`，不依赖任何本地路径）：
   ```powershell
   powershell -ExecutionPolicy Bypass -File ".\scripts\build.ps1"
   ```
3. 关闭游戏后部署到你的游戏目录（可选 `-CoreOnly` 安装代理、管理器与七核心）：
   ```powershell
   powershell -ExecutionPolicy Bypass -File ".\scripts\install.ps1" -GameDir "<你的游戏根目录>"
   ```
4. 运行自动验证脚本（支持 `--mode core` 或 `--mode installed`）：
   ```powershell
   python .\scripts\verify.py --game-dir "<你的游戏根目录>" --build-dir ".\build" --mode installed
   ```
5. 打包 Release ZIP：
   ```powershell
   powershell -ExecutionPolicy Bypass -File ".\scripts\package.ps1" -Version v1.9
   ```

> [当前推进计划](docs/SDK_ROADMAP.md) 列出 EXE 兼容性任务与验收条件。发布资源需单独组装，`package.ps1` 默认只打包框架及插件。



## 开源协议

本项目基于 GNU General Public License v3.0 开源，详见 [`LICENSE`](LICENSE)。
