# 按存档管理 MOD 道具

声明键 item.* 由 Content 按包和发布代次解析。UI 编号只在本次注册期间有效，禁止用作存档键。切档或撤销后先检查内容就绪，再按 owner 和持久键重绑。持有键与已读键按 ASCII 忽略大小写后必须不同，重复时 syncNew 与 confirm 返回 false。

C++17，包含 `ysx_saved_item.h`。从宿主取得 v1 的 `ysx.save` 和 `ysx.ui`，每个道具独立保存持有键、已读键和一个 GrantCursor。服务指针和键字符串须在整个使用期间有效。

```cpp
ysx::SavedItem entry{saves, ui, api->mod_id, "flag.pass", "item.pass.read"};
ysx::GrantCursor cursor{entry.grantSerial()};
```

- 存档修订号变化时查询 `entry.owned()`。持有时注册道具并调用 `entry.syncNew(id)`，未持有时注销该存档的道具。id 使用 register_mod_item 的返回值。切档时清理旧预览。
- 注册时设置 on_confirm，按道具调用 `entry.setUsable(id, enabled)`。仅在原生使用确认回调内执行 `entry.confirm(id)`。取消和自动预览不写已读。调用方自行决定使用效果及消耗。
- 每次完成同步后调用 `cursor.consume(entry.grantSerial())`，包括读档归零和未持有时。仅当返回 true 且仍持有时展示新奖励。注册失败应先重试，不要提前消费序号。
- 缺少可选接口时操作返回 false。写入失败保留 NEW。宿主只提供旧版接口时不要假定使用开关生效。确认回调由宿主控制，confirm 本身只负责已读状态。
- 离线样例见 tests/saved_item_state_test.cpp。无需启动游戏或安装内容包。

## 独立构建

仓库内可运行 `python scripts/package_cpp_sdk.py release/YsX-Common-CPP-SDK.zip` 导出头文件、说明和独立样例。解压后在 x64 Visual Studio 开发者命令提示符中运行以下命令。

```bat
cl /nologo /utf-8 /std:c++17 /EHsc /Isdk tests\saved_item_state_test.cpp
saved_item_state_test.exe
```

[Documentation](../docs/README.md) · [Content services](../docs/CONTENT_SERVICES.md)
