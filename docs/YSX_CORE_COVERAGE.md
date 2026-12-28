# 伊苏 X 北境历险 · Core 接口覆盖矩阵

2026-12-26 专项开始前的本地只读快照　[表级证据](YSX_TABLE_INDEX.md) · [缺口清单](YSX_CORE_GAPS.md) · [实施规划](YSX_CORE_PLAN.md)

实施后状态见[阶段交付记录](YSX_CORE_PLAN.md#阶段交付记录)。下文行号及缺口描述以专项开始前的工作树为准。

**建议保留七个 Core 和现有宿主。** 先让作者能判断文件来源、编号用途和卸载责任。下一项最值得验证的是两个战斗 MOD 的受击路径能否安全共存。新内容优先做商店引用的离线检查。暂缓全表写入服务、通用战斗总线和存档扩展。

## 证据与版本

- 【实测】本机文件、表头、配置、哈希。游戏根目录为 E:\SteamLibrary\steamapps\common\Ys X Proud Nordics，下称 G。M 为 G 下的 YsX PN Mod。未读取玩家存档正文。目录清点只覆盖此次列出的发行资源与 MOD，无法枚举引擎内部状态。
- 【源码】E:\GitHub\YsX-PN-Mod-Manger，main 7f5d4a0 加本地未提交工作树。下文路径相对于此目录。以当前实现和注册版本为准。依据 PROGRESS.md、docs/README.md、SDK_ROADMAP.md、CONTENT_SERVICES.md、NANO_REFACTOR.md、COMPAT_OFFLINE.md、HOOK_INVENTORY.md、JOINT_TEST.md（后六项位于 docs）。已按全局 AGENTS.md 及 nano-coding 完整规范审阅调用方与共享边界。
- 【历史】M/config/load_plan.json（12-23 23:59）有 16 包、29 个 ids、48 个 owners、2 个 catalogue 和 2 个媒体项。M/mods.cfg（12-25 00:43）有 16 项、15 开。M/logs/chs_mod.log（12-25 00:45）可见七个主服务、中文早期初始化、禁用 Dana、两代 PLAN_COMMIT（content 23、world 10）。各计数口径、时间不同，不能相加，也不能倒推当前激活条目。
- 【实测】work/nano_build 对应的 13 个 plugin.dll 和 winmm.dll 与安装目录同名对应文件的 SHA-256 全部不同。中文和两个测试包未计入这 13 个。差异本身不能证明行为变化。S1 的 ysx_pn.exe 为 14,418,904 字节，SHA-256 为 4022a33c289c19b3eac79356db6718ed0a962e4781f80d6b549dad384a7d285b。仅此一个样本。
- 【判断】下文的归属、优先级与按表名归类均为建议。未见接口指本次检查的公开头、注册点和消费者没有支持该语义的稳定入口。未覆盖的内部函数、闭源 DLL 和实时资源命中均待核。

## 发行数据实测

按 P3A v1200 目录读取路径，统一大小写和斜线，10 包共 74,718 条。没有解包或改写归档。归档条目数与表记录数不等价。

|包名省略 .p3a|条目与组成|当前接入层次和边界|
|---|---|---|
|asset_common_model / asset_common_model_info|11,105（11,103 MDL、2 MI）及 1,487 MI|Character 槽位路由、Content 模型占号。未解析全体骨架和材质依赖|
|asset_image / asset_shader|8,789 DDS 及 21,298 FXO|文件路径，部分图标可走 Media/UI。未见纹理区域合成、着色器生命周期服务|
|dialogue / se|22,347 OPUS（11,205 原目录、11,142 英语目录）及 1,682 OPUS|可按路径处理。语音行、音效表与引擎播放实例的映射待核|
|misc|1,335，含 LAY 915、MAYA_SCENE 205、MONS_AI 175、PNG 25、SKILL_TREE 5、JSON 4、FNT 4、OTF 与 TTF 各 1|语言和文件路由可复用。布局、AI、技能树未见公共语义编辑|
|scene|906，BIN 453、JSON 452、DAT 1|World 对特定 JSON 有补丁能力。不能假设全量成对|
|script|3,118，TBL 450、DAT 2,668。默认 scena 276、ani 260，其余四目录各 273、260|World 定向改脚本，Content/World 处理部分表。语言间脚本集合有差异|
|vfx|2,651，battle 1,820、event 502、system 214、map 91、minigame 21、excont 3|文件替换。未见特效实例创建、追踪、撤销接口|

散装资源另计。bgm 有 131 个 OPUS，movie 和 movie_jp 分别有 72、1 个 WEBM，cursors 有 1 个 CUR，multilanguage 下有 5 个 message、3 个 prompts YAML，presets 有 4 个 YAML。语言注册覆盖部分消息链路，原版影片、语言文件和预设保持原样。Python planner.retail 仅读取四个包的相关占号信息，不能据其通过推断所有资源可用。

## 服务矩阵【源码】

宿主 Plugin API v13，Core ABI v1。下列服务名省略 ysx. 前缀。world 实际注册 v2，头中结构名仍带 V1。其余列出的服务为 v1。入口见 sdk/ysx_mod_plugin.h、ysx_core_abi.h、ysx_*_service.h、ysx_registration.h、ysx_item_image.h。文件覆盖、编号分配、记录合并、实时控制分列理解。

|归属与依赖|已统一的接口与职责|尚未统一或应保留的边界|缺口|
|---|---|---|---|
|宿主 winmm → mod_manager|发现和依赖、有效包快照、VFS/解析器、语言底层、服务注册、热键、Present、代码区间占用、F8、存档依赖确认、可选 query_compat|文件胜出不等于字段合并。区间声明不提供行为排序。拍照专用输入缺通用仲裁需求|G01、G04、G08|
|lang_core → 宿主语言与 VFS|lang.register_pack / lookup / publish，后者比对预期基底。word.catalogue 提供 MOD 词条|字库、中文规则、版面和原版对白对应关系；语言包自行维护排版|G01、G09|
|content_core → Lang、Save、System，与 World 协作|content.lookup，character/model/action/item/flag/system/bgm/sfx/icon 声明；media.resolve / item_icon，motion.lookup，music 播放、暂停、音量、停止、按 owner 释放、状态|解析到文件或 ID 后，原生播放、发放、装备、施招仍需各自执行路径。content.stage 供内部发布使用|G02、G03、G05、G06、G07|
|world_core → VFS、Content 暂存结果|world 注册 event/map/SCP/scene、重建、按 MOD 注销。registration 提供代次、就绪、归属、隔离和条目查询。flag/var 转交 Save 的 flag. 与 var. 键|统一发布和失败回滚已有机制。场景加载完成、实时 Actor、任务状态、掉落执行均未见通用订阅|G01、G02、G10|
|character_core → VFS，内容关联时查 registration|character.owner，character.ini 的槽、组、必需项、别名、独立模型与 model_key 路由|资源所有权以外的骨骼附着、换装适配、表情及动作播放缺公共契约|G07|
|ui_core → 宿主覆盖层，持久化由调用方接 Save|ui 的 MOD 物品页、增改撤、NEW/可用、HUD 图层和绘图表面。item_image 准备、显示、隐藏和绘制|物品页状态不代表原生背包。没有通用经验数据源、全菜单或相机服务|G02、G08|
|save_core → 宿主读档和依赖链|save 的 bind/get/set、revision、script_grant、临时句柄及批次、会话和单观察者。YSXPNM01 嵌入、YSXPNB01 备份。缺 System 时有兼容提供路径|观察者已有消费者，不能供多方轮流覆盖。避免开放原始存档写入|G02、G03|
|system_core → Save 会话、句柄|system 的 define/enter/zone/leave/allowed、能力定义、开关、检查及回滚。负责作用域与授权|授权不执行战斗、AI、输入或镜头操作。具体玩法留给 MOD|G03、G04、G08|

Python 工具在 sdk/python/ysx_content_sdk，入口 scripts/ysx.py。build/check/explain/pack/test、planner、mod_builder、tbl/scp/scene、media、words/font_metrics、motion/motion_slice 等可复用。离线动作转换与切片不能证明引擎可播放。sdk/ysx_combat_preview.h 是影子模型。sdk/ysx_saved_item.h 是双键绑定辅助。两者均未注册为独立服务。

## 90 表的能力分界

[逐表目录](YSX_TABLE_INDEX.md)含五语言核对、子表规模和中文覆盖。专用逻辑涉及 **5 个表名**，其余 85 个未识别到内置记录合并器。五目录的 t_item、t_status、t_name 共 15 份提取文件与已装 content_core/base 字节一致。此比对不涵盖整个归档正文。

|组|数据与已证实边界|建议去向|
|---|---|---|
|C1|t_name 的 SNameTable、t_status 的 Status 模板克隆、t_item 的 ItemTableData 占位或追加|Content 继续管限定生成。禁止改成长及 t_status_base_define|
|W1|t_event 追加 EventTable，t_map_info 处理 MapInfoTable、MapAreaTable。未覆盖组表、海域和岛表|World 原路径。引入新子表须单独举证|
|C2|商店、配方、箱子、奖励等。t_shop 有 74 店铺记录、1,844 商品记录和 32 名称记录|先 SDK 引用校验，再考虑 Content|
|C3|技能、状态条件、敌方等级等，含空表情形|先核格式，战斗数值归 MOD|
|C4|音乐、音效、对白与主动语音|Content 校验文件，Lang 管词条，原生播放待核|
|H1|服装、染色、动画参数、表情等|Character 做路由，适配归 MOD|
|W2|场景、标记、地图及传送等，t_map_scene_actor 有 49,772 条记录|World 先查引用，不提供任意 Actor 写入|
|W3|任务、对话、图鉴等|World 可查静态引用，任务逻辑归 MOD|
|W4、W5|海战、船、夺回战、竞技、小游戏|各玩法保持独立；跨包重用后再评估|
|L1、U1|文本、提示、按键和选项菜单|Lang/UI 各守现有边界，避免全局改键|
|X1|成长基表、常量、调试、成就、DLC、UDS 及语义不明表|仅记录，排除写入和权限类接口|

## 实际接入【安装配置 + 源码，非实机验收】

除常驻管理器和七个 Core 外，下列八个包均按本地清单核对。中文和两测试包未见当前 plugins 下同名生产实现，不能假定参考代码等于安装 DLL。

|包与配置|已有接入与数据|独立路径或盲区|
|---|---|---|
|zh_cn 开|依赖 Lang/VFS，早期加载，index_override=0。override 916 文件，623 DDS、169 DAT、90 TBL、32 MAYA_SCENE、JSON 与 LAY 各 1|message_zh.yaml、字体、ui_rules.tsv、zh_tokens.bin 由包维护。语言索引与宿主普通覆盖须分辨|
|dana_karja 关|Character/VFS，4 MDL、5 DDS，4 槽、8 别名，禁热切|AttachChildModel、SyncOneAttachment 特例。未验证启用状态|
|exp_hud 开|UI/HUD 与宿主覆盖层|SetExpBarRatio 采样在插件，未证明是完整经验值|
|photo_mode 开|UI、热键、宿主专用输入|MainCameraUpdate、WorldCamera、GetTimeScale、DrawLayer 和渲染阶段适配由插件持有|
|god_mode 开|共享 combat_assist.h，可选 System，缺失有本地开关路径|AddHp、RecvDmg、DoT。免伤规则留本包|
|one_hit_999999 开|同一辅助头，各 DLL 独立状态|RecvDmg、DurDmg。尚未证明与上包占同地址|
|whitecat_ys9 开，测试|Character、Content、VFS，19 action、2 character、2 sfx、1 model，23 个覆盖文件|资源声明样例，未据此认定通用技能接口|
|mod_test_arena 开，测试|Content、World、UI、Lang、白猫，item/action/flag/system 各一，event/map/script/scene 声明，5 VFX 加 1 MDL|用于核对接入关系。两个测试包的爬墙和瞬闪均排除正式验收|

### 源码定位

- 宿主见 src/mod_manager.cpp 的 CleanupModHostResources（约 787 行）、src/vfs_hooks.cpp、src/lang_registry.cpp、src/compat_preflight.h。语言路径见 sdk/ysx_asset_index.h 和 plugins/core_lang/plugin.cpp 第 45–85 行。
- plugins/core_content/plugin.cpp 第 203–295、449–475、678–705 行及 media.inc、music.inc。plugins/core_world/plugin.cpp 第 1636、1727、1863、2269、2392、3014、3220 行附近。场景补丁生成 JSON 与空 BIN，仍须实机证明目标版本的读取顺序。
- plugins/core_character/plugin.cpp 第 140–155 行，plugins/core_ui/plugin.cpp 与对应 SDK 头。plugins/save_core/plugin.cpp 第 90–129、804 行，plugins/core_system/plugin.cpp 第 381–404 行。各独立包以 plugins/包名 和 M/mods/包名 交叉检查。行号随工作树变化，以符号为准。
