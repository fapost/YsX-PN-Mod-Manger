# P0 测试版

## 实机验收

1. 重启游戏，按 F8。顶部六项应全为绿色正常，下面仅列普通 MOD。异常项查看 logs/chs_mod.log 的 CORE_MISSING、依赖与插件初始化记录。状态依据服务注册、会话启用和故障标记，只表示服务启动情况。
2. 读已获得银铃的 save008，在 MOD 页查看银铃，贴墙试跑。另存新槽，触发自动保存，退回标题后分别读取两份新档。两份都应保留银铃，白猫不能重复挑战。
3. 换到未获奖档或开新游戏，银铃与爬墙应未解锁。再读原档确认仍有银铃。历史空记录不会自动补发。
4. 进序章核对白猫未出现。启停 Dana 并按游戏需要重载场景，检查卡嘉服装、武器、汉化和竞技场。验证白猫红蓝招和瞬闪未受影响。

## 诊断

save_core 在成功打开存档时记下槽位和内容摘要，当前角色标记首次解码时提交。重复回调记录 REPLAY，保持会话当前值。清空标记结束旧会话。读失败或损坏时隔离，未确认的解码不写回。按 SAVE_CORE 日志的 session、read、digest 和 keys 追查。当前以最近一次 user.dat 打开和活动标记解码配对，若游戏会并行预览多个档位，需实机确认顺序。

在 YsX PN Mod/config/resource_trace.ini 将 enabled 改成 1，match 填逗号分隔的路径片段，中间不加空格。重启后看 logs/vfs_trace.log。同一请求按 id 和 tick 串联，lang 为当前游戏语言编号。REQUEST 表示请求，RESOLVE 记录解析服务和目标路径，READ_OK 写出实读字节数，MASK 表示空文件遮蔽，READ_FAIL 对应失败环节和系统错误码，ORIGINAL 记录原版返回值。日志只能证明资源读取，不能证明已渲染或装备完成。测完改回 0 并重启。

## 安装和回退

六服务在 core_mod 下。宿主 mod_manager 保持启动器固定路径。旧依赖名由宿主转换。SDK 的五个旧源码目录仍用 core_ 前缀，package.ps1 发布时统一转换。运行 tests/run_state_tests.cmd 检查宿主、世界、存档、角色、内容和资源读取。离线另测了 save008 副本及 Dana 开关、竞技场注册、白猫资源。游戏内画面和存档回调顺序待实测。

关闭游戏后回退时，先备份新增存档，移走 core_mod，再将 _cn_work/backups/p0_silver_core_20261222/runtime 内容还原到 YsX PN Mod。旧版忽略 resource_trace.ini。仅恢复程序和配置，保留 saves 和编号注册表。
