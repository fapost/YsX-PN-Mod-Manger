12/24会大更项目架构
项目效果：含游戏汉化，dana替换序章卡嘉替mod，一刀秒杀，非流程内热切换人物mod演示，本项目不提供汉化文件，请去百度伊苏吧寻找相关资源。 
https://www.bilibili.com/video/BV18MUizWEGW
# YsX PN Mod Manager

面向 *Ys X: Proud Nordics*（Steam / NIS America 版）的**零覆盖侧载宿主 + 模块化 MOD 管理器**。

通过 `winmm.dll` 代理注入与 `YsX PN Mod\mods\<id>\` 目录结构，在不修改 `ysx_pn.exe`、`*.p3a` 或任何原版游戏文件的前提下，提供散文件覆盖、运行时 AOB Hook、`F8` DX11 可视化开关面板以及插件 API（遵循 **1 MOD = 1 可选 `plugin.dll`** 架构）。

> **声明**：本仓库**仅包含纯源码、构建脚本与技术文档**，不包含任何游戏原始资产、二进制文件或汉化包。

---

## 目录结构

```text
YsX-PN-Mod-Manger/
├── src/
│   ├── winmm_proxy.cpp       # winmm.dll 侧载入口与 23 个系统导出转发
│   ├── winmm.def             # 导出符号定义
│   ├── aob_scanner.cpp       # 严格唯一特征码扫描（仅命中 1 次时生效）与日志
│   ├── chs_mod_core.h        # 宿主核心接口（路径统一指向 YsX PN Mod\）
│   ├── chs_mod_plugin.h      # 插件 API 定义（YsXModHostAPI）
│   ├── overlay_quad.h        # 纯头文件 D3D11 叠加层公共工具（QuadPipeline / 动态纹理 / D3D11StateGuard）
│   ├── mod_manager.cpp       # MOD 发现、mods.cfg、F8 DX11 面板、暂停/输入拦截、IAT Hook
│   └── lang_hooks.cpp        # 独立语言槽位（enum=7）、VFS 散文件覆盖与 SetText 实时替换框架
├── plugins/
│   ├── dana_karja/           # 示例插件：模型替换 + 每帧栈矩阵挂点微调
│   ├── exp_hud/              # 示例插件：实时经验条 HUD（SetExpBarRatio Hook + overlay_quad.h）
│   ├── god_mode/             # 示例插件：玩家无敌（直接伤害/即死/DoT 三点拦截，F8 实时热开关）
│   └── one_hit_999999/       # 示例插件：运行时一刀999999（含破甲 999999，F8 实时热开关）
├── scripts/
│   ├── build_plugins_and_winmm.ps1     # 编译并部署宿主与全部插件 DLL
│   └── package_mod_manager_release.py  # 打包无汉化版 MOD 管理器 Release ZIP
├── docs/
│   └── AGENT_GUIDE.md        # Hook 地址、AOB、结构体偏移与避坑指南
└── PROGRESS.md               # 开发进度记录
```

运行时的游戏目录布局：

```text
<游戏根目录>/
├── winmm.dll
└── YsX PN Mod/
    ├── logs/                 # 运行日志（chs_mod.log，每次启动自动清空重写）
    ├── mods.cfg              # 各 MOD 开关配置（1=启用，0=关闭）
    └── mods/
        ├── <mod_id>/
        │   ├── mod.ini       # 名称（name=）、描述（desc=/description=）与默认开关（default_enabled=）
        │   ├── plugin.dll    # 可选：动态 Hook 插件
        │   └── override/     # 可选：按游戏相对路径组织的覆盖资源
        ├── dana_karja/
        ├── exp_hud/
        ├── god_mode/
        └── one_hit_999999/
```

---

## 目前已打通的能力

- **零覆盖侧载宿主 (`winmm.dll`)**
  - 完整转发 `WINMM.dll` 的 23 个导入符号（兼容 `ysx_pn.exe`、`EOSSDK-Win64-Shipping.dll` 与 `SDL2.dll`）。
  - 严格唯一 AOB 扫描：特征码命中数不为 `1` 时自动跳过对应模块并写日志，避免版本变动导致崩溃。
- **VFS 散文件覆盖与资源路由**
  - 挂钩 `FileStream::Open`，按 `mods.cfg` 顺序优先从已启用 MOD 的 `override/` 目录读取本地散文件，并支持语言目录前缀回退（如 `table_eng\` → `table\`、`script_eng\` → `script\`、`ui_eng\` → `ui\`）。
- **独立语言槽位与数据驱动文本 Hook 框架**
  - 运行时扩展游戏语言枚举（新增独立 `enum=7` `"Chinese"`）并扩容 `Localizer`（`[7][914]` → `[8][916]`）。
  - 支持外部字库/YAML 重定向与 `fdk::ui::Text::SetText` 实时词表替换（本仓库不含任何汉化资源文件；运行时若放入 `YsX PN Mod\mods\zh_cn\` 即可作为独立 MOD 启用或关闭）。
  - **外部规则表 `ui_rules.tsv`**：支持 `EXACT`（O(1) 精确匹配，不限长度与纯 ASCII）、`TEMPLATE`（动态前后缀模板）、`REPLACE`（高优先级子串覆盖），增改 UI 提示词条**无需重新编译 `winmm.dll`**。
- **`F8` DX11 MOD 管理器面板**
  - 进程内绘制悬浮面板：支持按住标题栏拖动、描述自动换行与按行动态算高、显示已启用计数与重启提示、一键打开 `mods/` 目录。
  - **真冻结帧暂停**：打开面板时抓取后备缓冲快照（`frozen_back`）并以 60Hz VSync 持续重绘覆盖层，彻底冻结游戏画面。
  - **完整输入与时钟隔离**：通过 `WndProc` + `USER32.dll!GetRawInputBuffer` IAT Hook 拦截鼠标/滚轮/原始输入；通过 `KERNEL32.dll!QueryPerformanceCounter` IAT Hook 补偿暂停期间流逝时间（带自旋防死锁保护）。
  - **安全返回标题**：面板内置「回标题界面」二次确认按钮，通过引擎原生 `"ToTitle"` 流程返回。
- **插件化热插拔 API (`YsXModHostAPI`)**
  - 向每个 `plugin.dll` 提供 `scan_text`、`alloc_near_exec`、`register_present_callback`、统一日志与 `YsXMod_OnToggle(int enabled)` 实时开关回调；所有 HUD 插件在宿主 `Hook_Present` 外层共享一次 `D3D11StateGuard` 状态保存/恢复。
  - **`dana_karja`**：演示跨作模型替换 + `AttachChildModel` 双探测识别骨骼（区分卡嘉/达娜与亚特鲁）+ `SyncOneAttachment` 每帧仅修改**栈上矩阵副本**微调武器挂点，零堆写入、无场景重载指针失效问题。
  - **`exp_hud`**：演示 `SetExpBarRatio` Hook 与原生经验条实时数值/升级/+EXP 叠加层显示（含纹理/顶点脏缓存与 `config.ini` 热重载）。
  - **`god_mode`**：演示玩家无敌插件，三点非重叠 Hook（`CStatus::AddHp` 底层扣血拦截允许回血、`CBasicChara::RecvDamage` 普攻/技能飘字归零、DoT 毒/燃烧飘字归零），支持 `F8` 实时热开关。
  - **`one_hit_999999`**：演示不改任何游戏数值表的纯运行时一刀 999999（含装甲耐久破甲 999999），支持 `F8` 内实时热开关。
- **热路径低开销**
  - `QueryPerformanceCounter` Hook 与挂点追踪全部采用无锁 `std::atomic`，每帧回调零堆分配，启动期以外几乎无额外系统调用开销。

---
<img width="2560" height="1440" alt="20261219144137_1" src="https://github.com/user-attachments/assets/e6f80e00-4076-4086-a339-8156952ee52b" />
<img width="2560" height="1440" alt="20261219144119_1" src="https://github.com/user-attachments/assets/128727ec-6c5e-49d8-bb3c-e41fcfd2edcc" />
<img width="2560" height="1440" alt="20261219144206_1" src="https://github.com/user-attachments/assets/a4767b7d-0934-4d1c-bb8c-6a60c4325b64" />
<img width="2560" height="1440" alt="20261219144232_1" src="https://github.com/user-attachments/assets/560e1479-8913-4f7c-a8cc-2d5f72107694" />
<img width="2560" height="1440" alt="20261219144247_1" src="https://github.com/user-attachments/assets/b86b02b9-3090-4fcb-ac6d-ebf40810b4dd" />

## 还能做什么（尚未实现）

以下方向在当前架构基础上具备可行性，但尚未实际开发：

- **完全独立的自定义角色与物理/动作**：脱离原人物动作绑定，为自定义模型接入独立动作状态机、衣物/发丝物理节点与专属挂点逻辑。
- **新剧情、任务与独立大关/地图**：基于脚本（`.dat`）与场景加载链路编写独立支线、事件或导入新地图关卡。
- **原版不存在的新系统玩法**：例如跟随宠物、召唤单位等全新实体与 AI 行为插件。
- **双人游玩 / 联机原型**：将亚特鲁与卡嘉拆分为独立可操控角色，并补齐输入路由、镜头与状态同步层。
- **更多 `1 MOD = 1 plugin.dll` 功能插件**：如自由视角/拍照模式、帧率与渲染微调、自定义音效/UI 插件等。
- **工程化与发布流程优化**：补充 CMake / GitHub Actions 自动构建与 Release 打包。

---

## 编译说明

1. 安装 Visual Studio（MSVC x64 工具链）。
2. 关闭游戏后运行（传入你的游戏根目录，脚本不含任何硬编码本地路径）：
   ```powershell
   powershell -ExecutionPolicy Bypass -File ".\scripts\build_plugins_and_winmm.ps1" -GameDir "<游戏根目录>"
   ```
   如需指定自定义编译脚本位置，可额外传入 `-CompileBat "<路径>"`。编译产物会部署为 `<游戏根目录>\winmm.dll` 以及 `<游戏根目录>\YsX PN Mod\mods\<id>\plugin.dll`。

> 详细 Hook 地址、特征码、结构体偏移与已知避坑事项请参见 [`docs/AGENT_GUIDE.md`](docs/AGENT_GUIDE.md)。

---

## 开源协议

本项目源码采用 [GNU General Public License v3.0 (GPL-3.0)](LICENSE) 协议开源。

- 基于本项目源码修改、衍生并分发的作品，同样须遵守 GPL-3.0 协议并公开源码。
- 本协议**仅适用于本仓库的自研源码与文档**，不包含 *Ys X: Proud Nordics* 游戏本体、版权资产或任何第三方汉化包。
