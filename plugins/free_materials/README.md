# 升级与兑换免材料 v1.3

需 v1.9 系列管理器（提供 `scan_text` 与 `register_present_callback`）。通过 `FreeMat_RecipeTable` + `FreeMat_ShipTable` 双 AOB 动态解析全局表根指针与表偏移，并结合 FNV-1a 内容指纹校验（不再硬锁 PE 时间戳），未知布局或篡改表安全拒绝写入。首次安装需要重启游戏。

默认关闭。支持在管理器内热切换启停（若正处于商店或改船界面内切换，需切页或重开界面刷新显示）。插件没有独立快捷键。若管理器提示表冲突，请关闭插件并检查其他配方 MOD。

- 免除武器、防具和配件升级材料、船只改造材料、兑换及以物易物材料、挑战迷宫额外强化材料。保留金币、贡献值和强化原装备。普通购买、分解、料理、制药、任务提交、剧情解锁、经验等级不在范围内。
- 不直接改存档。关闭仅还原后续费用，不撤销已完成的交易或升级。卸载前关闭开关，退出游戏后移除 `YsX PN Mod/mods/free_materials`。
- `RecipeTableData` 按 `t_shop` 中 `BUY_GOLD_RSC`、`EXCHANGE`、`COMPOSE`、`ENHANCE` 引用及 `CD_EXTRA` 类型筛选；`ShipPowerUpPlan` 仅处理成本段。变更缓存改为 `std::vector<Change>` 按需分配（DLL 体积由 348 KB 精简至 ~131 KB），两表独立检查，未知表不写入。
- 离线测试使用 `tests/free_materials_test.cpp`，传入提取的 `t_recipe.tbl` 及一个或多个 `t_ship_power_up_plan.tbl`，已验证启停、同址重载、篡改保护及还原。
