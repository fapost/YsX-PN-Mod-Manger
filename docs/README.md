# 文档导航

[Core 专项 A–G](YSX_CORE_PLAN.md) · [覆盖矩阵](YSX_CORE_COVERAGE.md) · [十项缺口](YSX_CORE_GAPS.md)。专项离线结果单列，P2-02 与 R1–R5 仍待验。

[候选构建评审与后续验收](COMPAT_OFFLINE.md)

当前维护基线为 v1.9 工作树，含本地审计修复。[外部规则与解析结果](COMPAT_RULES.md)已可离线复现。已建立[单版本只读基线](HOOK_INVENTORY.md)，[离线检查说明](SDK_ROADMAP.md#只读复现)列出命令及结果含义。版本、构建和实机验收分别记录，旧版结论仅适用于对应产物。

| 要做的事 | 从这里开始 |
| --- | --- |
| 了解安装、分发与当前进度 | [项目说明](../README.md) · [开发进度](../PROGRESS.md) · [English](../PROGRESS.en.md) |
| 继续开发 | [兼容性推进计划](SDK_ROADMAP.md) · [维护指南](AGENT_GUIDE.md) · [Maintenance guide](AGENT_GUIDE.en.md) |
| 判断能否部署 | [审计记录](CODE_AUDIT_1_9.md) · [当前验收清单](JOINT_TEST.md) |
| 开发内容包 | [内容与存档](CONTENT_SERVICES.md) · [冲突防护](CONFLICT_PREVENTION.md) · [按存档管理道具](../sdk/ysx_saved_item.md) · [存档分享](SAVE_SHARE.md) |
| 标题界面与多语译表 | [标题模组页说明](TITLE_PREVIEW.md) · [标题翻译接入](TITLE_TRANSLATION.md) |
| 制作与检查资源 | [Python SDK](../sdk/python/README.md) · [字体和动作](OFFLINE_ASSETS.md) |
| 追溯旧方案和验收证据 | [历史索引](archive/README.md) |

## 口径与来源

- 宿主版本见 [chs_mod_core.h](../src/chs_mod_core.h)，插件 API 见 [ysx_mod_plugin.h](../sdk/ysx_mod_plugin.h)，服务版本以各自 SDK 头文件和注册调用为准。当前为宿主 1.9、Core ABI v1、插件 API v13、`ysx.world` v2、`ysx.camera` v1。
- 源码目录 `plugins/core_world` 对应运行时 `core_mod/world_core`。其余 `core_*` 同理，`save_core` 保留原名。宿主固定在 `mods/mod_manager`。以 [stage.ps1](../scripts/stage.ps1) 和各模块 `mod.ini` 为准。
- [推进计划](SDK_ROADMAP.md) 管理未来任务，[进度](../PROGRESS.md) 记录已经实现的功能，[验收清单](JOINT_TEST.md) 记录测试状态。行为变化时同时维护中英文入口。
