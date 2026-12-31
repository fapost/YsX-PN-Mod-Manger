# 标题模组页翻译接口 V1

运行时使用 sdk/ysx_word_service.h 的 ysx.word V1。只需 UTF-8 文本文件，无需 DLL。适用范围为标题入口、选中说明、五页管理面板与模组名称和说明。F8 浮窗保留原本的语言偏好。

将 sdk/examples/title_translation 复制到游戏的 YsX PN Mod/mods/title_translation，启用该模组并重启。选择英文，检查入口说明是否显示 View installed mods and change their settings. 。示例默认关闭。

- translation.ini 填写 target=ui_core 和 locale=en。译文放在 locales/en.ini。每个翻译补丁选一个目标和一个语言。已有其他目标时新建独立补丁，不覆盖原文件。
- 原版语言代码为 en、fr、de、it、ja、es。意大利语对应程序枚举 4，本机没有独立的意大利语标题布局，不新增游戏语言选项。自动模式或枚举不可用时根据实际加载的布局选择。
- 扩展语言使用当前语言提供者的模组目录 ID，例如 ko_kr。新语言包完成现有 lang.ini 注册后，可在同一包中放 translation.ini 和 locales/包ID.ini，也可以使用独立补丁。无需固定扩展枚举值。字库由语言包负责。
- 完整稳定键见 plugins/core_ui/dialogue.ini。可以只提供部分键。额外支持 mod.模组ID.name 与 mod.模组ID.desc，使用小写 ID。缺少翻译时沿用内置词表、模组本身的语言字段或英文及 ID。未知扩展语言的面板默认英文。
- 每行一项，键值使用等号分隔。保留 %llu、%ls、%d 等占位符及顺序。不要加入换行、尖括号、颜色标签。入口宜短，选中说明颜色由界面添加。单项最多 512 个 UTF-8 字节。模组名和说明在界面分别限长 120、240 字节。
- 同一语言的补丁出现同键异值时，词条服务拒绝冲突目录。可在 ui_core/words.ini 中设置 prefer.en=翻译补丁ID 选择来源。查看日志 WORD_REJECTED 和 TITLE_LANG。重新进入标题菜单时读取词表，变更翻译文件后建议重启。
