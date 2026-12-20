[English](README.en.md) | **简体中文**

项目效果演示（视频含第三方展示内容，本仓库仅提供纯通用 MOD 管理器框架与示例插件源码）：
https://www.bilibili.com/video/BV18MUizWEGW

# YsX PN Mod Manager (v1.6)

面向 *Ys X: Proud Nordics*（Steam / NIS America 版）的**零覆盖侧载宿主 + 独立核心 MOD 管理器**。

采用**三层解耦架构**：轻量 `winmm.dll` 代理引导层（仅导入 `kernel32.dll`）→ 核心 `mod_manager\plugin.dll`（Core ABI v1，强加载不可禁用）→ 独立子插件 DLL（Plugin SDK API v6，遵循 **1 MOD = 1 可选 `plugin.dll`**），在不修改 `ysx_pn.exe`、`*.p3a` 或任何原版游戏文件的前提下，提供统一优先级 VFS 散文件覆盖、运行时 AOB Hook 以及支持中/英/日三语自动识别的 `F8` DX11 可视化管理面板。

> **声明**：本仓库**仅包含纯源码、独立构建脚本与技术文档**，不包含任何游戏原始资产、二进制文件或第三方本地化资源。

## 目录结构

```text
YsX-PN-Mod-Manger/
├── sdk/
│   ├── ysx_core_abi.h        # 独立 Core ABI v1（YsXCore_GetABIVersion / YsXCore_BootstrapV1 / YsXCore_Shutdown）
│   ├── ysx_mod_plugin.h      # 独立插件 C ABI 头文件（YsXModHostAPI v6，含回调线程约束）
│   └── ysx_overlay_quad.h    # 纯头文件 D3D11 叠加层工具（QuadPipeline / 动态纹理 / D3D11StateGuard）
├── src/
│   ├── winmm_proxy.cpp       # 轻量代理 + 29 个 WINMM 转发 + 核心身份硬编码 + bootstrap.log 引导日志与看门狗
│   ├── winmm.def             # 导出符号定义
│   ├── aob_scanner.cpp       # 严格唯一特征码扫描（仅命中 1 次时生效）与宽字符日志
│   ├── chs_mod_core.h        # 核心宿主内部接口（v1.6，原子 Overlay 能力状态）
│   ├── vfs_hooks.cpp         # 通用 FileStream::Open VFS 挂钩（全语言生效、SEH 安全拷贝）
│   └── mod_manager.cpp       # 核心管理器：发现、依赖/循环校验、VFS 冲突审计、串行插件分发器、三语 F8 面板与暂停隔离
├── plugins/
│   ├── mod_manager/          # 核心 MOD 清单（含中/英/日简介；核心身份与锁定权限由 winmm.dll 硬编码下发）
│   ├── dana_karja/           # 示例插件：模型替换 + 每帧栈矩阵挂点微调（hot_toggle=0）
│   ├── exp_hud/              # 示例插件：实时经验条 HUD（requires_overlay=1 + 宽屏 16:9 适配）
│   ├── god_mode/             # 示例插件：玩家无敌（直接伤害/即死/DoT 三点拦截 + 降级状态回报）
│   └── one_hit_999999/       # 示例插件：运行时一刀999999（含破甲 999999，F8 实时热开关）
├── scripts/
│   ├── build.ps1             # 仓库独立构建脚本（相对路径，自动定位 VS，自动发现 plugins/）
│   ├── install.ps1           # 部署脚本（通过 -GameDir 指定游戏目录，支持 -CoreOnly）
│   ├── package.ps1           # Release ZIP 打包脚本
│   └── verify.py             # 自动验证脚本（支持 --mode core / installed）
├── docs/
│   ├── AGENT_GUIDE.md        # 维护手册（中文）：Hook 地址、AOB、结构体偏移与避坑指南
│   └── AGENT_GUIDE.en.md     # Maintenance Guide (English)
├── PROGRESS.md               # 开发进度记录（中文）
├── PROGRESS.en.md            # Development Progress (English)
├── README.md                 # 项目说明（中文）
└── README.en.md              # Project README (English)
```

运行时的游戏目录布局：

```text
<游戏根目录>/
├── winmm.dll                 # 轻量代理引导层（后续升级 Manager 或插件无需重新编译代理）
└── YsX PN Mod/
    ├── logs/
    │   ├── bootstrap.log     # 代理层每次启动刷新的独立引导/ABI/超时诊断日志
    │   └── chs_mod.log       # 核心管理器与插件运行日志
    ├── mods.cfg              # 界面语言偏好（ui_lang）与各 MOD 开关配置（1=启用，0=关闭；原子落盘写入）
    └── mods/
        ├── mod_manager/      # 核心宿主 MOD（强制常驻，不可禁用）
        │   ├── mod.ini
        │   └── plugin.dll
        └── <mod_id>/
            ├── mod.ini       # name/desc（支持 _zh/_en/_ja 后缀）、provides_lang、priority、hot_toggle、requires 等
            ├── plugin.dll    # 可选：动态 Hook 插件（编译仅依赖 sdk/）
            └── override/     # 可选：按游戏相对路径组织的覆盖资源
```

## 核心特性

- **三层解耦 + 独立 Core ABI v1（v1.6 正式基线）**
  - `winmm.dll` 零图形/UI/Shell 依赖（仅导入 `kernel32.dll`），完整转发 29 个 `WINMM.dll` 符号，在 `GetStartupInfoW` 同步于主线程引导 `mod_manager\plugin.dll`，每次启动刷新独立 `bootstrap.log` 记录 `[BOOT_BEGIN]` → `[CORE_ABI_OK]` → `[CORE_READY]` 链路。
  - 核心模块身份由 `winmm.dll` 硬编码并通过版本化入口 `YsXCore_GetABIVersion` + `YsXCore_BootstrapV1` 下发，普通 MOD 无法在 `mod.ini` 中伪造 `locked=1` 权限；移除无版本号旧导出，彻底杜绝新旧 ABI 混装误调用。
- **统一优先级 VFS 与跨 MOD 冲突审计**
  - 挂钩 `FileStream::Open`，按 `(priority DESC, mod_id ASC)` 统一仲裁所有 `override/` 与插件 VFS 解析器；支持语言前缀回退（`table_eng\` → `table\`、`script_eng\` → `script\`、`ui_eng\` → `ui\`）及跨语言回退路径冲突检测。
- **依赖拓扑排序、串行插件分发器与 4 状态同步调度**
  - 支持 Kahn 拓扑排序加载、全量循环依赖检测、宿主能力声明（`requires_vfs` / `requires_overlay`）与插件运行时状态上报（`OK / DEGRADED / FAILED`）。
  - 所有 `OnToggle` 入口统一经由带代次（`generation`）的单一串行分发器按依赖顺序（先反向关闭、后正向开启）派发，调用第三方回调时不持有管理器锁或调度锁；后台重同步采用短锁保护的 4 状态机（`Idle` / `Scheduled` / `Running` / `RunningPending`）。
- **多语言 `F8` DX11 MOD 管理器面板（简体中文 / English / 日本語）**
  - 支持 `mod.ini` 多语言字段（`name_zh`/`name_en`/`name_ja`、`desc_zh`/`desc_en`/`desc_ja`、`provides_lang`），自动按语言包提示、游戏 VFS 语言目录与系统语言切换，并在面板标题栏提供 `语言：自动 / 简中 / Eng / 日本語` 一键切换按钮。
  - 进程内绘制悬浮面板，支持拖动、真冻结帧暂停（`frozen_back` + 60Hz VSync）、`WndProc` + `GetRawInputBuffer` 输入隔离、`QueryPerformanceCounter` 时钟补偿以及原生 `"ToTitle"` 安全回标题。
- **独立插件 SDK（`YsXModHostAPI` v6）**
  - 插件编译仅需 `/I"sdk"`，提供 `scan_text`、`alloc_near_exec`、`register_present_callback`、`register_vfs_resolver`、`report_status`、`get_host_cap_flags` 与统一日志。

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
3. 关闭游戏后部署到你的游戏目录（可选 `-CoreOnly` 仅安装代理与核心管理器）：
   ```powershell
   powershell -ExecutionPolicy Bypass -File ".\scripts\install.ps1" -GameDir "<你的游戏根目录>"
   ```
4. 运行自动验证脚本（支持 `--mode core` 或 `--mode installed`）：
   ```powershell
   python .\scripts\verify.py --game-dir "<你的游戏根目录>" --build-dir ".\build" --mode installed
   ```

> **升级提示**：v1.6 是首个正式 Core ABI v1 基线版本（使用 `YsXCore_GetABIVersion` + `YsXCore_BootstrapV1`），首次部署请同时放置 `winmm.dll` 与 `YsX PN Mod\mods\mod_manager\plugin.dll`。

## 开源协议

本项目基于 GNU General Public License v3.0 开源，详见 [`LICENSE`](LICENSE)。
