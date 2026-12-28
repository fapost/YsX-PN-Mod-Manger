# P0-03 外部规则与离线解析结果

本文前半记录 P0-03 基线。[后续阶段](COMPAT_OFFLINE.md)已接入宿主预检。

本阶段针对 S1 建立只读对照。49 条规则来自 140 项清单中的 30 个静态 AOB、9 个存档分发表槽位、10 个存档调用点。其余 91 项包括间接依赖、动态表结构和派生位置。没有为它们生成独立规则。命中只说明文件满足列出的断言，不能证明运行时对象、调用约定、存档写入或回滚安全。

## 复现

在源码仓库根目录使用 Python 3.10+。提供本机 EXE 路径，命令不会启动游戏。默认规则是 scripts/compat_s1.json。解析器依赖仓库内 docs/hook_inventory.json 的编号和定位类别。升级清单时一并运行回归。

~~~powershell
$env:YSX_SAMPLE_EXE = 'D:\Games\Ys X Proud Nordics\ysx_pn.exe'
python -B -X utf8 scripts/resolve_compat.py $env:YSX_SAMPLE_EXE
python -B -X utf8 scripts/resolve_compat.py $env:YSX_SAMPLE_EXE --rules scripts/compat_s1.json
python -B -X utf8 scripts/hook_inventory.py $env:YSX_SAMPLE_EXE --rules
python -B -X utf8 -m unittest discover -s tests -p "test_compat*.py" -v
~~~

生成器从当前源码和已知样本重建规则，经标准输出提供 JSON。与清单共用采集逻辑。默认测试对比生成内容与仓库规则。缺少环境变量时跳过两项真实样本用例。默认不读写缓存。旧缓存不能作为规则输入。

## 格式 v1

只接受 UTF-8 JSON，最大 128 KiB。根对象必须恰好包含下列字段。拒绝重复键、未知字段、类型转换和不支持的版本。任意一条规则无效则整包拒绝，无部分结果。

| 字段 | 约束 |
|---|---|
| format_version | 整数 1，结构格式 |
| rule_version | 整数 1，当前支持的规则修订 |
| sha256 | check_exe.KNOWN 中 S1 的完整小写摘要。外部规则不能授权未知 EXE |
| rules | 1 至 128 条，必须完整覆盖当前清单中指定的 49 个编号，无重复 |

每项包含 id、kind、rva，以及下表规定的第四个字段。id 和 kind 必须与清单一致。rva 和 target 均为正的 32 位整数，表示相对映像基址的地址。布尔值和浮点数无效。

| kind | 第四个字段 | 适用条件 |
|---|---|---|
| aob | pattern | 4 至 256 个用单个空格分隔的大写十六进制字节或 ??，至少 4 个固定字节。在 .text 文件与虚拟范围交集内唯一命中且起点等于 rva。重叠也算多次 |
| call | target | .text 内完整 5 字节 E8 调用，有符号 rel32 目标等于 target 并位于 .text |
| pointer64 | target | 非 .text 节内对齐的 8 字节槽位，指针减映像基址等于 target 并位于 .text |

规则没有表达式、脚本、回调、文件引用、补丁字节或写入操作。解析器不会执行规则提供的内容。摘要用于识别与复现，未提供规则来源认证。只有仓库受控基线通过了重生成比对。自定义规则的成功结果不构成发布授权。

## 结果

| status | 含义 | 退出码 |
|---|---|---|
| applicable | 所有静态断言成立 | 0 |
| missing | 未找到特征 | 1 |
| ambiguous | 至少两处命中 | 1 |
| layout_mismatch | 身份不匹配、映像异常、位置或目标不符、越界 | 1 |
| invalid_rule | 规则无效，拒绝整包 | 2 |
| error | 输入不可读或超过 EXE 读取上限 | 3 |

报告记录 resolver_version、exe_sha256、identity。合法规则另有 format_version、rule_version 和 rules_sha256。规则摘要使用键排序、无多余空白的 JSON，保留数组顺序。身份或规则被拒时 results 为空。逐项结果包括 id、status 和 reason，只有适用项返回 rva。存在多种失败时摘要按 layout_mismatch、ambiguous、missing 的顺序选择，逐项诊断仍完整保留。

## P0-03 当时的验证边界

P0-03 当时通过 12 个 Python 测试，未改动运行时。后续候选结果见[离线评审](COMPAT_OFFLINE.md)。

## 后续候选 · 查询、缓存和限制策略

- SDK 在 API v13 末尾追加 query_compat。使用 YsXQueryCompat(api, module, name) 检查版本、结构大小和指针。name 省略时查询模块，传入时使用清单中去掉模块前缀的规则名。短宿主返回 UNKNOWN。UNLISTED 表示无直接规则。MATCH 仅说明静态匹配。MISSING、AMBIGUOUS、LAYOUT、INVALID_RULE、DENIED 分别表示缺失、歧义、位置或身份不符、配置无效及策略停用。依赖阻断仍以宿主状态为准。
- resolve_compat.py 的 --cache 可读取上次的 JSON 报告。当前规则、解析器版本、完整样本摘要及所有缓存记录必须与受控基线相符。复核 19 个目标和 30 个特征现场后返回 verified。损坏或不一致返回 rescanned，未知 EXE 直接拒绝。不会写入缓存。程序启动时使用内存快照并重新扫描，未读取离线缓存。
- scripts/compat_s1.json 是离线规则源。scripts/compat_header.py 将受控基线转成 src/compat_rules.h，测试比对重生成结果。scripts/compat.rules 是可单独分发的宿主限制策略，按 EXE 摘要和规则摘要绑定。每行固定编号后跟 test 或 deny。test 仍需通过内置预检。deny 阻断所在模块。不能新增地址、代码、写入数据或授权新版本。
- 宿主仅在启动时读取 YsX PN Mod/config/compat.rules。缺省使用内置基线，存在但格式错误或无法读取时拒绝相关模块。在隔离配置中保存上一份策略，替换后重启。回退时恢复原策略或原先无文件的状态。不要把离线 JSON 当作运行时策略。用 Python 生成策略时保留 ASCII 字节，避免 PowerShell 重编码。生成器接受重复的 --deny 参数，每次指定一个不同的规则编号。
- scripts/compat_review.py 只导出固定相对 DLL 名、摘要和汇总信息。它不会读取用户存档、配置或日志，也不批准任何版本。
