# L1.3 字体检查与 M1.2 动作切片

## 词条检查

在仓库根目录执行下列命令。传入主包目录和已启用的独立译包目录，按原有词典规则合并。示例的两个字体参数指向本地 FCV 2 字体文件。

```powershell
python scripts/audit_words.py mod_test_arena zh_cn font_chs.fnt font_mes_chs.fnt sdk/examples/l1/mod_test_arena
```

可用 `--limits widths.json` 提供宽度预算。JSON 对象用 ui、message 或完整词条键指定正整数，词条优先。单位为字体文件中的字形前进量。工具按显式换行分行，默认将角色、道具、事件、地图和标题归入 UI，其余用消息字体。返回码 1 表示缺字或超预算。未给预算的行标为 unbounded，未解析变量和控制符列在 controls 中。实际字体选择、缩放、自动折行和裁切需在游戏内确认。

## 动作切片与非同轴重定向

```powershell
python scripts/convert_motion.py bank.mdl target.mdl cache --build BUILD_ID --list-keys
python scripts/convert_motion.py bank.mdl target.mdl cache --build BUILD_ID --slice 10 20 --events events.json
python scripts/convert_motion.py bank.mdl target.mdl cache --build BUILD_ID --allow-non-coaxial
```

示例时间单位为秒。先列出所有轨道共有的时间，再选择两个端点。片段包含两端，时间从零开始。events.json 是事件名到源时间的映射，例如 `{"impact":12}`。在示例片段内，该事件变为第 2 秒。超出范围的事件会中止转换。切片不插值，不改变关键帧载荷，不将根位移重置为原点。相邻片段共用端点，事件应仅分配给其中一个片段。默认严格要求源、目标骨骼同轴；传入 `--allow-non-coaxial` 可对绑定姿势欧拉角不同的骨骼做世界增量四元数重定向，报告 JSON 中的 `diagnostics` 字段会输出 `non_coaxial_bones`、`foot_clearance` 与 `hand_reach` 供离线核对。缓存区分源文件、区间、骨架和转换选项。结果只写指定缓存，不自动安装。

## 统一 SDK CLI（`scripts/ysx.py`）

```powershell
python scripts/ysx.py build <MOD_DIR> --ui-font font_chs.fnt --msg-font font_mes_chs.fnt
python scripts/ysx.py check --game "<GAME_DIR>" [--profile profile.json] [--strict] [--publish]
python scripts/ysx.py explain <KEY> --game "<GAME_DIR>"
python scripts/ysx.py pack <MOD_DIR> --out dist/<mod_id>.zip
python scripts/ysx.py test --game "<GAME_DIR>" --with-cpp
```

- `check` 默认只读，不修改 `registration.ini`、`load_plan.json` 或 `saves/`；存在冲突或损坏包时自动隔离失败包及其必需依赖者并在剩余包上重算稳定计划。
- `pack` 先执行 `build` 校验，仅打包作者声明与资源，自动排除 `registration.ini`、`load_plan.json`、`cache/`、`logs/`、`saves/`、`*.modsave`、`*.earned`、`*.pdb`、`__pycache__/` 与符号链接。

## 联合验收待测补充

- 收获箱普通、复数及额外奖励。核对图标、基本食材数量和额外物品，确认没有 Y00RM 占位符。
- 卡嘉绿色选项“那个……”、另一选项“我就不必了”及标题确认菜单。验证选择、取消后分支不变。
- 结合第 31 项观察白猫自我介绍、银铃英文说明的换行与截断。记录界面缩放和文本框可用宽度。
- 动作预览时核对首尾姿势、脚底、武器握点和事件时刻。未替换现有游戏动作。

## 动态文字与严格打包

用 --samples 传入按词条键分组的 JSON。每行按文本中变量和控制符的出现顺序代入，跨行继续计数，显式换行不占一项。样本只替换一次。下例假设台词中有一个角色名和一个数量。

    {"talk.reward":["亚特鲁","999"]}

数组中的空字符串表示已知不占宽度的控制符，null 表示尚无样本。数量不符、键名错误、样本含换行都会报错。同一组样本用于包内所有语言，分语言测量时请分别运行 audit_words.py。出现缺字或未解析项时，只有已知部分超过预算才会直接报溢出，其余显示未知。

    python scripts/audit_words.py sample zh_cn ui.fnt msg.fnt sample --samples values.json --limits widths.json --strict
    python scripts/ysx.py build sample --ui-font ui.fnt --msg-font msg.fnt --samples values.json --limits widths.json --strict-text
    python scripts/ysx.py pack sample --out sample.zip --ui-font ui.fnt --msg-font msg.fnt --samples values.json --limits widths.json --strict-text

严格模式要求每行有预算、无缺字且所有变量均已代入。默认模式保留无预算的测量结果，incomplete 表示缺字或变量未解析的行数，unbounded 表示没有宽度预算的行数。实际画面仍需核对自动换行、字号和图标。

## 独立动作检查

转换器 m1.5 在 diagnostics 中记录 root_delta 和 event_poses。输入事件时间与采样点取并集，即使事件位于关键帧之间也会计算根、左右手和左右脚的骨架空间坐标。max_near_floor_step 为同侧脚连续两个近地样本的最大水平间距，近地带宽为目标腿长的 1%，详见 near_floor_band。该距离受采样间隔与根位移影响，不能直接等同于脚滑或地面碰撞。

tests/public_offline.py 在临时目录内生成两组不同腿长与臂长的数值骨架，核对插值时刻的手部位置与分段事件。样本无角色外观和武器碰撞体，不安装到游戏。G07–G08 仍使用独立可播放样例。

## 相邻动作批量切片

    python scripts/convert_motion.py bank.mdl target.mdl cache --build BUILD_ID --cuts 0 10 20 --events events.json

--cuts 包含首尾，严格递增，和 --slice、--list-keys 互斥。先用 --list-keys 查可用时间。事件名不得重复。距离边界 0.000005 秒以内的时间吸附到该边界，无法唯一确定边界时拒绝。共用姿势保留两次，共用事件归入右段的第 0 秒，最终端点归入最后一段。超出整个序列的事件会在写入缓存前报错。

命令输出 JSON。clips 列出缓存文件名、源区间和片段内事件时间。seams 给出每个接缝的通道数、局部平移最大差和四元数夹角最大值（度），旋转比较忽略四元数符号。接缝数值不能判断脚滑、武器接触和实机命中时机。
