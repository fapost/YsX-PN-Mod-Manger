# 伊苏 X · Core 后续实施规划

2026-12-26　[覆盖矩阵](YSX_CORE_COVERAGE.md) · [缺口与用例](YSX_CORE_GAPS.md) · [90 表附录](YSX_TABLE_INDEX.md)

**A–E 已完成有证据支持的离线工作。音频输出专项受阻，F/G 暂不扩展服务。** [项目导航](README.md) · [兼容性路线](SDK_ROADMAP.md) · [统一验收](JOINT_TEST.md)。阶段交付与验证见文末，编号独立于 docs/SDK_ROADMAP.md，原兼容路线状态保持不变。

## 计划与停止条件

|次序|前置与建议工作|完成依据|停止或回滚边界|
|---|---|---|---|
|A · P0 来源证据 G01|固定候选、安装、配置、计划、日志的独立版本信息。先复用 SDK explain 和 F8 现有输出。用 t_text 双路径、t_status 缺省、t_shop 双目录、t_event 发布做样例|每例可区分声明、规划、发布、实际读取；过期和未知有标记；不靠旧日志推断候选状态|已有输出够用就只更新用例。否则单独补诊断，撤销时不改变 VFS 顺序或注册表|
|B · P0 所有者与编号 G02|依赖 A 的 owner 与代次。整理 item、图标、UI、存档键、临时句柄的有效期，复用 SavedItem 和现有就绪判断|同名不同包、旧代、取消和重绑有清晰结果。旧插件保持原行为|优先文档和夹具。若定位到实现错误，仅改对应调用方，禁止重新分号或迁移存档|
|C · P0 生命周期 G03|依赖 A。分别验证会话观察者归属和音乐按包清理，逐条检查失败、停用和退出|System 重置不被覆盖。目标包退出后资源收回，其他包继续；无法复现时记录条件|两个独立变更单元。无缺陷则停止。若服务不可用沿用旧关闭路径，不引入第二套监听系统|
|D · P1 战斗共存 G04|A、C 后复核两插件行为表和 S1 静态边界。列独立补验场景|四组合与两种顺序的预期可复核，缺证据的实际伤害标为待验|只做共存测试。没有共同事件需求就保留独立挂载，不改变数值|
|E · P1 商店样例 G05|A、B 后，先研究 SDK 只读报告。按子表验证主键、区间、空值和物品引用|每条诊断定位目录、表、子表、记录和证据。未知布局安全跳过，原文件不变|字段语义不足则停在结构清单。可单独移除检查。任何写入方案另审|
|F · P1 媒体 G06|C 通过且有正式使用方后，核实文件解析与实际播放需求|损坏输入、并发、暂停、释放有可复现用例|仅一个测试包时保留路径解析。不得替换原生总线|
|G · P2 分域复评 G07、G08、G09、G10|按新 MOD 需求逐项启动。模型看槽位与动作，UI 看输入争用，语言看布局，World 看场景状态|至少两个真实调用点共享语义，或已有可复现的跨包冲突。明确所有者、时序、失败路径和离线夹具|逐域决策。单包策略继续独立。无共同生命周期就不增加 Core 或公共接口|

A 至 E 可先做离线证据和测试设计。F、G 是条件项。优先级表达调查收益，不授权部署。每次后续变更应独立留存差异与测试结果，基于当时工作树保存原有未提交内容，回滚限于该步新增差异。

## 兼容与发布约束

1. 保持现有七 Core、服务名、版本与单一发布路径。先查现有接口，有新增需求再决定是否追加可选尾字段。调用前同时检查版本、结构大小和函数指针。旧宿主或不支持的版本安全降级，不能借用内部 content.stage。
2. 先在临时副本和合成夹具验证。新旧 SDK 与宿主组合分别检查。涉及语言或世界发布时，失败保留最后有效代次和原归属，避免部分新状态可见。绝不把未知版本当作已兼容。
3. 现有路线 P0-01 至 P2-01 处于 S1 离线候选。docs/COMPAT_OFFLINE.md 既有记录为 140 项中 104 项有文件证据、36 项待验，49 项静态规则和 23 项动态语言检查口径有重合。初始盘点未重新运行。P2-02 继续等第二个真实版本与统一实机验收。勿将静态匹配视作运行安全证明。
4. 保留原始 EXE、P3A、影片、多语言资源及玩家存档。不得覆盖 t_status_base_define.tbl 或调整成长。证据调查无需部署。白猫和竞技场的爬墙、瞬闪不纳入正式验收或放行门槛。

## 后续统一实机清单，全未执行

|原计划|结合本次缺口追加的观察|通过依据|
|---|---|---|
|R1 冷启动、两次重扫、开关后重启|G01、G03、G09，记录包版本、语言、代次、文件实际命中|七个主服务各一；禁用者无响应，切语言无旧代污染，回标题无残留|
|R2 同槽竞争、停用胜者再重启|G07，检查模型、贴图、附件是否一起切换|次选包完整接管，无混搭|
|R3 海陆拍照、暂停、HUD 和退出|G08，确认焦点、输入、时间与图层恢复|无按键回放、残层或卡死|
|R4 原版及 MOD 物品页、空商店|G02、G05、G09，检查名称、图标、NEW、预览取消与确认|无重复消费、禁用物不可用、空列表稳定|
|R5 仅独立存档副本|G02、G03、G10，原版读取、另存、缺包取消、恢复依赖再读|取消保持会话，必要地图缺失时拦截，恢复后进度一致|

另列 G04 伤害组合、G06 音频和 G10 切区等按需补验，不能以 R1–R5 已通过代替。每条保留样本摘要、包版本与开关、复现步骤、预期、实测、日志位置和结论。没有真实样本时标记待核，不给出通过结论。

## 初始盘点范围

只读比对了归档索引、现有提取表头、安装目录、配置和历史日志、SDK、生产源码、文档及候选文件摘要。未构建、未跑插件或回归套件、未实现接口、未部署、未启动游戏、未改存档。所有正式实机结论留待后续安排。

## 阶段交付记录

2026-12-26，基于同一份未提交工作树的隔离副本。正式交付为仓库中的源码、测试和文档。构建物、合成夹具及探针留在工作目录。没有发布版本或改变玩家配置。七 Core、Core ABI v1、Plugin API v13、存档格式及挂载点保持原样。

|阶段|交付与离线结果|边界及待验|
|---|---|---|
|A / G01|planner.check 与 explain 对齐宿主普通索引的默认值及 on 标记，区分未索引声明、语言精确与回退候选。CLI 测试用临时 profile 明确启用 Dana，避免依赖本机开关。test_plan 和 CLI 隔离、级联、打包用例通过|外部语言包中的 t_text 两条路径、t_shop 和 t_event 候选未误列为普通索引胜者。t_status 查询无直接匹配，Content 仍可使用英文基底。发布代和实际命中离线为 null，R1/R4 待查|
|B / G02|修复 SavedItem 持有键和已读键忽略 ASCII 大小写后相同时仍同步或确认的问题。修复前独立探针复现。saved_item_state、item_tab_new、content_state、item_image 和发布测试通过，含零值、跨包、重绑、旧 API、取消、失效和图像撤销|原有持久键不重写。旧二进制要重新编译才采用头文件检查。R4/R5 待验|
|C / G03|修复前宿主移除 owner 的探针未收到释放通知。CleanupModHostResources 现在先检查 ysx.music v1、长度与指针，再通知服务。manager_state、music、save_state 和 System DLL 用例验证服务缺失、旧前缀、重复释放、异包隔离、会话重置与卸载解绑|只覆盖进入该清理函数的路径。热开关仍由插件履行停止责任。正常收尾依赖后续 Present，整体退出由服务 shutdown 清理。单槽留给 System，未增加多播。R1/R5 和实际声音待验|
|D / G04|system_core_dll_test 新增 --assist-only。隔离构建的 System DLL 通过两种注册顺序 × 四种开关、场景拒绝、会话恢复及观察者解除。临时双编译单元另验无 System 时互不影响。既有兼容性用例覆盖缺失、歧义与降级|没有安装游戏挂载点。S1 两个受击位置相邻，执行顺序和最终伤害待实机。未改插件规则|
|E / G05|新增只读 inspect-shop、test_shop 和 SDK 说明。测试涵盖重复候选键、缺引用、哨兵、空店、截断、重叠、步长及未知子表。七份输入检查前后商店表摘要一致。详见下节|只读命令独立于 check 和发布，不自动纠正内容。未确认商品含义、定价及名称映射。R4 待验|
|F / G06|现有 Media 验证、图标绑定、模拟混音和按包释放通过。计划中两条音效仍来自一个测试包|缺正式消费者，原生 SE 和空间播放不扩展。额外真实输出测试阻塞见下|
|G / G07–G10|已用现有测试核对角色路由、动作转换与切片、字体、语言回退、输入焦点、地图撤销和发布回滚|未见第二个同语义消费者或需新增接口的冲突。保留现有独立实现。R2/R3、切区及语言显示仍待实机|

### 商店证据与不确定性

以小端 32 位值和从零开始的偏移比对。五个原版提取目录各配同目录 t_item。五份均为 74 / 1844 / 32 条，三子表步长 32 / 96 / 24。

- ProductInfo +4 的 53 个不同值全部出现在 ShopInfo +0。另有 21 个店铺候选键未被引用。原顺序有 57 段，不能假定每店仅一段。ProductInfo +0 仅 942 个不同值，ShopNameInfo +0 也有重复，不将它们强制作为唯一键。
- ProductInfo +72 排除 0xffffffff 后，五份原版各 854 条，都能在对应 ItemTableData +0 中找到。零个未解析候选只表示集合包含关系。尚无证据确定全部字段用途。
- 读表使用 SDK 的 TblPatcher。未知布局返回错误。已知结构中未匹配的候选仅报告表、行、偏移和值，不阻断其他内容发布。后续须以实际菜单和脚本证据确认 +72 的含义，才考虑任何写入。

### 集成证据和剩余阻塞

- 独立 OutDir 构建成功，含 winmm.dll、管理器及 12 个插件。tests/run_compat.cmd 通过，S1 静态检查 49/49。额外运行 music、asset_state、content_state、world_state。既有 test_media、test_words、test_motion、test_offline_assets 通过。未把旧安装目录 DLL 的运行记录算作新构建结果。
- 新构建 Content、World、Lang DLL 与隔离副本完成发布测试。8 个无效策略保留此前脚本和注册表。无效词条使第 17 代回滚，随后第 18 代发布成功。另通过 WIC 解码、WARP 676 像素回读、图层移除和词条冲突检查。该代次仅属于测试夹具。
- 加开 audio.only 后，publication_test.cpp 的播放态断言未通过。短静音 WAV 与独立两秒静音 WAV 均未就绪，Media Foundation 返回 0xC00D36FA（MF_E_CANNOT_CREATE_SINK）。当前环境不能创建输出端，未证实驱动或设备根因。未改系统设置。后续有输出端时单独重测播放、暂停、恢复和释放。模拟测试无法替代此项。
- 统一实机 R1–R5、战斗结果和第二真实版本仍待安排。未启动游戏、部署或接触玩家存档。测试场景只用于接口与发布数据，排除爬墙和瞬闪功能验收。

### 复现与回滚

仓库根目录使用 Python 3.10+。用实际只读路径替换占位符。原生测试在 x64 开发命令行的独立输出目录运行。System 测试使用本轮构建的 core_system DLL，运行参数为 DLL 路径及 --assist-only。

~~~powershell
python -B scripts/ysx.py explain table_eng/t_shop.tbl --game $GameRoot
python -B scripts/ysx.py inspect-shop $ShopFile --items $ItemFile
python -B tests/test_shop.py
python -B tests/test_plan.py $GameRoot
python -B tests/test_cli_and_quarantine.py $GameRoot
$env:YSX_SAMPLE_EXE = Join-Path $GameRoot ysx_pn.exe
tests/run_compat.cmd
~~~

回退只撤销本轮对应差异和配套用例，不覆盖旧工作树。A 限 planner 与 profile 夹具。B 限 SavedItem 头和说明，重新构建使用者。C 的宿主释放通知可独立回退，恢复插件自行清理。D 仅测试分支。E 同时移除 cli 子命令、测试入口、tbl 只读函数及其用例。F/G 没有新增运行时代码。

### 本轮快照 SHA-256

用于识别候选和历史证据。重新构建的时间戳可能影响摘要。安装与候选列只对照同名组件，原版样本摘要见覆盖矩阵。

|组件|隔离构建|已安装或历史文件|
|---|---|---|
|character_core|f9b99a067fdd0227df71cac68549a0fffff244019249af2d25b4b9dd7a2c84e9|ecd9846f84237fd6ad970dc12b4073e9c4aa7e22ace40d46ed790afc260b003a|
|content_core|9afbccb4f6ad1f1748be25217e4e825dd06f7ad99f87bce1a659e9b620974357|0f658079811f45c77b4ccf6875d58fa6ecf32e3443a1e57c676d4b59e6c82a35|
|lang_core|1c9d8e104ae23c6f58e54b47291a3c6ffc655503c2c4266280b9f4fa3ceb1f66|f9f8d3c586c69ba8d3ddb055c7616bb07fc29b12041d90fd20083b04b4427662|
|system_core|275a98753d8f5e2f496fc05856b49900a5e9e089eecd4f178a3b61f3d5ccd8df|7259b04e57afff16970bcb8b78319c90b56af8b6417d76c1749315cdffed6b5d|
|ui_core|325bf3709d6242308d9453d4f53954eb920b6651c39b4c67819bf174c283ed6d|2cddebe78060cde1cbc6a7f03ff10bca128d49d067479af1a92707db1a56e259|
|world_core|bd965fd896148f885b59be567294e5aace8beafd74a2c41798e3f9c0aa3b8881|bcaf0acd3adca996ba708674ef9f5defa5545841450eebbade216802e313acea|
|dana_karja|31ae9dab1117b63413d70373434bce23b9fe63c6549c9494aa930e1536bedd5c|a89ed38ea7e189fbf1730119fb6e7542b551020e4d1847aefa74482b8dc4b752|
|exp_hud|9907538ee8238ea7a0fed1dab9404febda4f0d0aacf61345b4a4612a4439188b|a6f9cb0c16cd90a2c180e0eff7bb720ff60d1a5b9d27b8ba7bacfbe4dff43080|
|god_mode|6033a0835b70b05e6d0869eb3001df3df5ce9c38e2161379ac6a3920012abd42|fb6fdfa104d018cc604092dd137bcee600914430f6a8204cfb1e79b29e5a5cf6|
|mod_manager|e02d4e72e1e8a54aa1fddb5530d35fdb09e3265da94c2184d55b8a53bd5e09d3|3ff4ebd6f241fb2f72f435d2ea26575a1d66541af51ddbd257eea29ef14ccbf7|
|one_hit_999999|6ab9dfd97a698bf045be74a6b2646eb2b37ef0db48a3c7e59cd9bc5f3f7a7bd6|d5a3da780892b77ffd0d530fc65eb6b2fc7dc64018b535364d4ebbc73d93cea5|
|photo_mode|b1e5b6cb24040e877faafc06d5e42c5b7c12789d7f4182959684df287717cc9c|8348cf6a0615c400283548e8c3318890fb9df9b1197adf0bc199b5a96479bf40|
|save_core|4a3249c49f32cdc8b99ef6070594a59df3c05371a2597b19e5b20fa3584bfdd6|954218c0b551c0ff4f8bfb416850c907c8c4d78570f8eef991c3d4d377c27084|
|winmm.dll|a73f51e449cf04f9a9cd374436d3a0f90c922563a84c2e0ea753fc64f3640822|3b57b9a940f7ff8e0892cd1cfdd3f769ad77bfc7dcd681019bfe45207dfcf732|
|mods.cfg|—|81c45a9fa4f9cc5f7b5f76e4e3864015a6584b0859da82173e537775724aae2a|
|config/load_plan.json|—|1f85e9ad1e49e05c604425c4bbccff991e9320b1d3e7deed81a0eb0ff3237bc9|
|logs/chs_mod.log|—|2d287dc166d30f837f5eef5013159861ef998bda07294d1aa66cd6025a1af504|
