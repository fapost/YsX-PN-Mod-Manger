# 自创内容的注册和合并

内容包使用运行时 ID `content_core`，人物路由增加 `character_core`，剧情增加 `world_core`。下文 `core_*` 指源码目录或旧别名。依赖声明优先使用安装 ID。改动资源后重启游戏。个人注册表 config/registration.ini 和预检报告 config/load_plan.json 不随包分发。首次发布可以从 content_ids.ini 和 world_id_registry.ini 导入，原文件保留。

## 运行时提交

content_core 负责准备分配结果和绑定文件。world_core 校验内容包集合，构建缓存并复核语言、注册版本和包状态，统一提交编号并切换路由。ysx.content.stage 仅供合并和角色路由准备阶段使用。普通插件使用 ysx.content，第一次查询可触发合并。ysx.registration 可检查地图归属。独立模型使用已发布集合，丹娜等替换型包独立处理。

## 可撤销的动作资格

在 content.ini 同时声明 flag.bell=save 和 system.wall_run=flag.bell|movement.vertical。将 animation_bindings.ini 的动作资格操作数绑定到 system.wall_run，奖励授予和显示仍绑定 flag.bell。临时资格没有存档编号。脚本在每步前复查权限，撤销时走原有释放分支。

ysx.system 服务由独立核心 `system_core`（`core_mod/system_core`）提供（若未部署 `system_core` 则由 `save_core` 回退兜底），接口见 `sdk/ysx_system_service.h`。地图适配器只有在能保证退出清理时才能使用临时授权。规则列表使用完整符号 mod_test_arena/system.wall_run，多个符号用英文逗号分隔。enter 返回 0 表示拒绝，调用者应停止进入并给出安全返回路径。区域离开时传空规则给 zone，场景退出调用 leave。禁止把 VFS 加载当作场景进入事件。

## 角色、动作和道具

在 MOD 根目录放 UTF-8 的 content.ini。左侧是包内符号，跨包引用加 MOD 目录名和斜杠。右侧的模型名是包内源文件的五字符文件名，不决定游戏槽位。图标号引用游戏已有的贴图。

```ini
model.whitecat=c9010
character.unknown=@model.whitecat
character.whitecat=白猫
action.wait=wait
item.bell=347|白猫的银铃|剧情道具|沿墙奔跑
flag.bell=save
```

core_content 在加载时对所有启用包分配编号。名称、状态、卡片由同一份语言底表合成。模型和匿名战斗状态通过 model 键关联。core_character 用 character.ini 的 model_key 和 standalone 匹配源模型，并整组处理 slot 声明。Dana 替换指定的原版服装槽，独立角色不需要 slot。

bindings.ini 每行声明一个绑定。场景 JSON 以字符串占位，合并时还原为实际类型。动作绑定同时改写脚本内加载和播放的字符串操作数，保留引擎约定的 AniAtk 等回调。独立人物脚本的导出示例见白猫包。追加到原版角色的脚本可用 animation_bindings.ini，存档标记的操作数位置由生成器记录。

```ini
scene/mp_mod_arena.json=whitecat_ys9/character.unknown
scene/mp_mod_arena.json=whitecat_ys9/model.whitecat
script/ani/c9010.dat=action.wait|wait
```

优先从 patches 读取模板，其次从 override 读取。整份角色脚本同时有两个替换者时拒绝合并。剧情状态由 save_core 管理。临时脚本句柄只在当前进程内有效。重复键、编号冲突或容量耗尽会阻止登记并写入 CONTENT 日志。

## 剧情

world_patch.ini 用事件和地图节名登记，省略 event_id 和 area_id。场景追加对象可以用 @actor:LocatorActor、@actor:EventBox 或 @actor:Enemy。独立地图使用 SceneBuilder.next_actor_id。共享脚本中的函数名和场景资源文件名仍须唯一。

使用 build_scpp_patch 生成可重定位脚本。push_int("@id:item.bell")、push_int("@id:whitecat_ys9/character.whitecat") 自动生成类型 4 引用。push_str("@action:whitecat_ys9/action.wait") 链接动作，push_str("@dialogue:win.reward") 链接对话。对话由 core_world 在各自脚本字符串池分配地址。每个 scp_append 节用 dialogue=dialogue.ini 指向本包词表。语言选择由 lang_core 的 ysx.word 执行，换行写成反斜杠加 n。

core_lang 注册语言包并提供底表查询。私有汉化包负责字体和特定提示。打包时可向 scripts/package.ps1 传入 -ContentBase 指向本机 core_content/base。这里存放从对应版本提取的五套 t_name、t_status、t_item 表，源码仓库不包含这些游戏数据。

## 独立存档

v1.9 使用 `save_core` 提供的 `ysx.save` v1，在存档中内嵌扩展并保留独立副本。纯外观替换无需声明存档依赖。存档桥有 EXE 版本限制，变更后使用独立副本验证。见[存档回归 R5](JOINT_TEST.md)和[按存档管理道具](../sdk/ysx_saved_item.md)。

声明 flag.bell=save 后，脚本继续使用 push_int("@id:flag.bell") 和原来的布尔读写指令。save_core 在进入游戏的剧情标记存储前处理临时句柄。持久化键为 MOD 目录名加字段名，不依赖加载顺序。建议只用小写、数字、下划线和点。改名会改变持久化键，开发期可重建测试档。

原 ysx.world v2 的 set_mod_flag(owner, "bell", 1) 和 ysx.save v1 的 set(owner, "flag.bell", 1) 指向同一条目。整数变量使用 var. 前缀，支持有符号 64 位。使用 ysx_save_service.h 的 revision() 刷新道具栏。set 只更新当前游戏状态，成功写出游戏存档后才保存到磁盘。游戏新开局时重置状态。未启用的 MOD 数据随存档保留。全局编号注册文件仍由 core_world 和 core_content 管理。

本地数据在 YsX PN Mod/saves/saveNNN/ 下，文件名为该槽 user.dat 的 SHA-256，扩展名为 .modsave。读档按槽和内容匹配。覆盖后保留旧版本供回滚。迁移电脑时另行备份 saves 目录，Steam 云不会自动同步这里的文件。存档桥限定当前游戏版本，校验不通过时停止安装并记录 SAVE_CORE 日志。

## 新增语言包

每个语言包使用一个独立的 MOD 目录，以 UTF-8 编写 mod.ini 和 lang.ini。下面以 ko_kr 为例。

mod.ini

```ini
name=한국어
requires=core_lang
provides_lang=ko
default_enabled=1
index_override=0
hot_toggle=0
```

lang.ini

```ini
name=Korean
message=multilanguage/message_ko.yaml
```

把实际 YAML 放在包的 multilanguage 文件夹中。对应资源放在 override 下，确保字体包含目标字符。语言名使用未被占用的 ASCII 标识符。俄语、繁体中文可分别用 Russian 和 TraditionalChinese。建议提供 MESS_SETTINGS_OPTION_text_language_Korean 与 MESS_SETTINGS_DESCRIPTION_text_language_Korean，缺少的自定义语言菜单键会在多包缓存中用标识符补齐。语言包可在自己的 YAML 中为其他语言选项提供本地化名称。

重启时扫描已启用且 index_override=0 的语言包，保留简中优先顺序，随后按 MOD 目录名排序。宿主最多接受 16 个自定义语言。枚举值可能随安装列表变化，翻译文件使用 locales/ko_kr.ini、locales/ru_ru.ini、locales/zh_tw.ini 等稳定提供者名称。游戏文本语言与 F8 管理器自身界面是两个系统。

## P2.1 可选爬墙规则

在地图所属包根目录增加 systems.ini，参考 sdk/examples/p21/arena/systems.ini。未声明时沿用普通银铃逻辑。SDK 预检和运行时会核对当前包 world_patch.ini 中的 [map.符号] 与 mp_mod_ 场景名。只支持一个已启用的 system.wall_run 提供者。声明上限为所有包合计 64 个地图和区域段，每个文件最多 64 KiB。

- 地图显式声明 policy。inherit 继承，deny_external 禁其他包的能力，allow_list 只允许 allow 列出的完整符号。地图和爬墙属于同一包时，解谜区用空 allow_list 可以禁用本包爬墙。
- [zone.名称] 用 map 指向本包已声明的地图符号，bounds 顺序为最小 X、Y、Z 和最大 X、Y、Z。使用场景坐标，六面均为开边界，坐标按脚本浮点精度量化。区域默认 inherit。任一匹配规则的 deny、deny_category 或白名单限制优先。
- temporary_grant 填完整能力名，仅在当前脚本检查时补足永久解锁条件。require 校验本层或上层已声明可用的临时授权，重叠区域仍然拒绝优先。不得用临时句柄表示永久解锁。当前实现仅约束亚特鲁爬墙，其他动作及显式令牌接口不自动读取此文件。
- 复测时用 tests/prepare_publication.py 建立隔离副本，再复制示例到副本中 mod_test_arena 根目录。运行 tests/publication_test.cpp 的测试程序后执行 python tests/wall_vm.py 副本目录。tests/verify_wall_sources.py 接受包含 script 和 script_eng 的原版解包目录。测试程序会在隔离副本中暂时替换示例配置。

## P2.2 状态与媒体

ModPackageBuilder.declare_wall_policy(map_key, mode, provider, zone=..., bounds=...) 需要先 declare_map。mode 支持 inherit、deny_external、puzzle、training。先写地图，再按需写区域。provider 使用完整符号，例如 mod_test_arena/system.wall_run。构建器会写入依赖，同一段重复生成只更新该段。当前自动适配器仅支持一个爬墙提供者，纯解谜模板也需要它。P2.2 两套整图样例适用于现有竞技场，不能同时启用。

ysx.system v1 末尾的 wall_snapshot 返回当前存档会话、角色永久资格、显式作用域、基础权限及脚本服务查询次数。调用者先检查接口大小并设置 YsXWallSnapshot.size。读取快照没有计数副作用。读档、重置及显式作用域切换清零统计。临时通过次数只计未永久解锁且实际通过的服务请求。脚本本地拒绝不会访问服务。自动区域授权仅存在于单次脚本求值期间。

### 媒体资源由 content_core 管理

作者在包内放好文件，使用 declare_media(kind, key, relative_file) 或在 content.ini 中声明。以下为格式示例，只有两条白猫音效随本轮实际启用。

~~~ini
sfx.flash=feedback/flash.wav
sfx.crush=feedback/crush.wav
bgm.harbor=media/harbor.ogg
icon.bell=media/bell.png
~~~

- 使用包内相对路径和正斜杠。禁止上级目录、绝对路径和链接。音频支持常规 WAV 和首包为 Vorbis 的 OGG，图片支持 PNG、DDS。音乐最多 512 MiB，其余 32 MiB。宽高分别不超过 4096。登记只检查文件头、路径和大小，消费者仍须验证实际解码格式。
- 每种类型独立编号。跨包引用用 owner/sfx.key 等完整符号。编号由 registration.ini 保存，不能作为游戏音轨或图集编号。load_plan.json 的 media 字段列出资源归属、类型、自动编号、相对路径和已绑定道具。修改声明或文件后重启。
- 使用 sdk/ysx_media_service.h 请求 ysx.media 版本 1。resolve 返回编号并写入绝对 UTF-8 路径。item_icon 接受 content_core 分配的道具编号，按同包同名 item.bell 和 icon.bell 解析。未发布、文件不可用、类型不符或缓冲区太小返回零。保持原版图标作为回退。缺少已明确声明的文件会阻止该次内容预检，和未声明图片的普通道具不同。
- 白猫音效仍使用原播放通道，要求标准 44 字节头、单声道、48 kHz、16 位 PCM WAV。音频与渲染适配器负责设备、解码、播放或显示，content_core 不在初始化时解码整首音乐。
- 隔离验证先运行 tests/prepare_publication.py GAME NEW_DIR --migrate，然后将 sdk/examples/p21/arena/systems.ini 放入副本的 mod_test_arena。运行 tests/test_media.py NEW_DIR 写入测试音频和图标，再运行 publication_test 和 wall_vm.py NEW_DIR。不可将游戏目录用作测试副本。

## P2.3 音乐与图片调用

通过宿主 get_service 取版本 1，检查 size 和函数指针。内容发布成功后才解析键。[历史示例](../tests/reference/whitecat_reward/reward.cpp)只供查阅，不进入发行包。

~~~ini
icon.bell=media/bell.png
bgm.bell=media/bell.wav
~~~

这是可选声明，放在 mod_test_arena/content.ini。两项可独立使用，只写实际存在的文件。建议先用透明 PNG 和 16 位 PCM WAV 验收。游戏目录没有装入离线测试像素或静音音频。请勿将 tests/test_media.py 的临时样本作为正式资源。

### ysx.music

使用 sdk/ysx_music_service.h。play(owner, "bgm.bell", loop, volume, fade_ms) 返回本进程的请求句柄，零表示拒绝。支持跨包完整键。volume 范围 0 至 1，淡变 0 至 60000 毫秒。pause(handle, 1) 暂停，传 0 恢复。volume(handle, level, fade_ms) 改变音量。stop(handle, fade_ms) 结束指定请求。作用域结束和插件停用时调用 release_owner(owner)。state 从 0 到 4 依次为已结束或不存在、等待加载、播放、暂停或被覆盖、淡出。

最多保留八个请求。最新请求加载完成后暂停上一首，停止或自然结束时从旧位置恢复。淡变以 Present 间隔计时，解码使用 Windows Media Foundation。加载失败或超时关闭请求，保留其余音轨。OGG 取决于本机 Vorbis 解码器。仅控制 MOD 音轨，原版音乐可同时播放。系统暂停与游戏暂停联动需要调用方显式传入。未接入原版总音量、场景和战斗总线。

### ysx.item_image

使用 sdk/ysx_item_image.h。用 content_core.lookup 得到 item.bell 的编号，在初始化时调用 prepare(id)，由同一包的 icon.bell 提供图片。show(id, ms) 显示 1 至 10000 毫秒，hide(id) 隐藏。自制 HUD 可在 on_render 内调用 draw(ctx, id, x, y, box)，参数为后缓冲像素和正方形边长。使用 WIC 解码为预乘透明度 BGRA，最长边限制 512，最多缓存 64 张。DDS 支持范围受系统 WIC 解码器限制。无法解码时保留原生图标。

历史示例中的银铃发奖监听 ysx.save.script_grant(owner, "flag.bell")，只跟踪脚本从无到有的变更。读档、清空或撤销时归零，编号不进存档。新奖励触发 2.6 秒右上方图片和可选音乐，音量 65%，淡入 200 毫秒，约 6 秒后淡出 700 毫秒。MOD 栏确认银铃可再次预览图片，预览不重播音乐。原生格子和 GET ITEM 卡片仍使用原图集，预览的时点跟随银铃标记，此示例不在当前验收范围。

## P3.2 只读战斗对照

白猫脚本的警示、判定开启和关闭标志、当前角色变化、计时增量在零与正数之间切换，以及经过原有 Battle.resolve 的接触，记录到 WC_FLASH 的 P3 标签。使用 python scripts/combat_report.py 游戏日志路径 读取。结果 0 到 5 依次为原生处理、免疫、未命中、瞬闪、破防、命中。contact 输出为分流决策，实际扣血需结合原 HIT 结果判断。前置免疫和原生直接返回不经过该函数。epoch 为观察器重置次数，tick 为观察区间内的计时回调序号。cast 和 arm 分别是警示与开启次数，不能替代原生招式和命中段。报告不会把已有旧日志当作本次实测。

## L1.1 对白目录

主包保留 dialogue.ini 原文，使用 [default]。脚本的 scp_append 继续声明 dialogue=dialogue.ini，支持 @text:键 和 @dialogue:键。words.ini 中 default=zh_cn 指定默认词典，language.1=en 等条目仅映射当前构建原生语言。定制语言使用当前语言包目录 ID。locales/zh_cn.ini 和 locales/en.ini 为无节名的 UTF-8 键值文件，换行用反斜杠加 n。键名使用小写字母、数字、点、下划线和连字符。

同目录的独立翻译包放 translation.ini，含 target=mod_test_arena 和 locale=en，词条放在自己的 locales/en.ini。启用后按单条执行指定译包、主包当前语言、默认语言、随包原文的回退。相同值可合并，冲突时在主包 words.ini 中用 prefer.en=译包目录名 明确唯一外部提供者。对照示例 sdk/examples/l1。游戏的语言列表不增加独立翻译条目。声明或文件变更后重启。集成测试 publication_test.exe 参数现在依次为隔离目录、content_core、world_core、lang_core 的 DLL 路径。

## M1.1 动作库

content_core 提供 ysx.motion v1。lookup(owner, symbol, clip, capacity) 返回已发布的动作编号及声明的片段名，允许完整键跨包查询。调用方仍须明确挂载动作库并验证对应角色脚本。Python 的 motion.resolve 按人物单招覆盖、人物动作集、父动作集选择完整符号。即使存在覆盖也会拒绝继承环。

离线命令为 python scripts/convert_motion.py 源动作包.mdl 目标模型.mdl 独立缓存目录 --build 6a1fcd81 --root leg。输入为已解包的同版本 MDL 2 或 4，源只含骨架与平移、旋转动画。支持 --mapping 骨名映射.json 和 --events 时间点.json。映射为源骨名到目标骨名，时间点为事件名到动画秒数。转换器保留目标骨长与额外骨骼，复用同轴绑定姿势的局部旋转。leg 按腿长比例缩放局部平移增量，keep 保留位移，ai 去掉 Root 的水平位移。事件保存在报告中，不改写战斗判定。缓存按源内容、目标骨架、映射、事件、位移策略、游戏构建和转换器版本区分，校验输出后复用。转换结果不会覆盖游戏模型。
