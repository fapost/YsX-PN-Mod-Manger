# 游戏更新兼容性 · 挂载点清单

[路线图](SDK_ROADMAP.md) · [机器清单](hook_inventory.json) · [生成器](../scripts/hook_inventory.py)

样本 S1 为 x64，14418904 字节，时间戳 0x6a1fcd81，映像大小 0xf06000，规则 v1。SHA-256 为 `4022a33c289c19b3eac79356db6718ed0a962e4781f80d6b549dad384a7d285b`。

共 140 项，104 项有文件级证据，36 项待验。所有条目均使用 S1，尚未实机验收。地址为 RVA，唯一指文件 .text 特征或通过表结构验证的唯一候选。静态命中不能证明调用约定、对象布局、运行期内存或失败回滚正确。服务条目记录间接依赖。按定位锚点归组，同一锚点的多处字段写入合列。新增动态规则、固定地址或成员偏移须人工复核。

动态语言表核对了 7 个语言枚举和 914 条消息记录。23 项动态检查独立于 49 条规则。

## [plugins/save_core/plugin.cpp](../plugins/save_core/plugin.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| save_core.install | install | PE | 完整摘要、时间戳、映像大小及 19 个位置 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | S1 身份与 19 项核对见下表 |
| save_core.openFile | openFile | 分发表 0xb7a9e8 | 64 位指针，目标 0x830df0 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | 目标一致 |
| save_core.writeFile | writeFile | 分发表 0xb7aa08 | 64 位指针，目标 0x831170 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | 目标一致 |
| save_core.closeFile | closeFile | 分发表 0xb7a9f0 | 64 位指针，目标 0x831030 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | 目标一致 |
| save_core.destroyFile | destroyFile | 分发表 0xb7a9d8 | 64 位指针，目标 0x830d70 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | 目标一致 |
| save_core.clear | clear | 分发表 0xb497d8 | 64 位指针，目标 0x25c6a0 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | 目标一致 |
| save_core.encode | encode | 分发表 0xb497f0 | 64 位指针，目标 0x25c180 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | 目标一致 |
| save_core.decode | decode | 分发表 0xb497f8 | 64 位指针，目标 0x25c340 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | 目标一致 |
| save_core.query | query | 分发表 0xb497c0 | 64 位指针，目标 0x25bd40 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | 目标一致 |
| save_core.change | change | 分发表 0xb497d0 | 64 位指针，目标 0x32d840 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | 目标一致 |
| save_core.write_0x1c084e | saveBuffer | CALL 0x1c084e | writer，缓冲区 0x78008 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | → 0x3e64e0 |
| save_core.write_0x3e530d | saveBuffer | CALL 0x3e530d | writer，缓冲区 0x78008 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | → 0x3e64e0 |
| save_core.write_0x3e54eb | saveBuffer | CALL 0x3e54eb | writer，缓冲区 0x78008 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | → 0x3e64e0 |
| save_core.write_0x3f21e1 | saveBuffer | CALL 0x3f21e1 | writer，缓冲区 0x78008 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | → 0x3e64e0 |
| save_core.write_0x3f36aa | saveBuffer | CALL 0x3f36aa | writer，缓冲区 0x78008 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | → 0x3e64e0 |
| save_core.write_0x4c00b2 | saveBuffer | CALL 0x4c00b2 | writer，缓冲区 0x78008 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | → 0x3e64e0 |
| save_core.stageLoad_0x3f619d | stageLoad | CALL 0x3f619d | 阶段复制 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | → 0x960f5c |
| save_core.diskLoad_0x3f61d1 | diskLoad | CALL 0x3f61d1 | reader，区分磁盘及内部读取 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | → 0x3e6650 |
| save_core.internalLoad_0x3e2ab3 | internalLoad | CALL 0x3e2ab3 | reader，区分磁盘及内部读取 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | → 0x3e6650 |
| save_core.internalLoad_0x4bfee7 | internalLoad | CALL 0x4bfee7 | reader，区分磁盘及内部读取 | 宿主补丁登记、近端分配 | 注销服务并请求回滚，初始化失败 | → 0x3e6650 |
| save_core.isActive | isActive | 全局指针 | [0xd2a0e8]+0x24578 为活动对象 | 宿主补丁登记、近端分配 | 不按活动对象处理，错误布局有误读风险 | 待验 |
| save_core.embedded | embedded | 存档格式 | 0x78008、标记 0x14e40ea3、扩展体上限 64 KiB | 宿主补丁登记、近端分配 | 格式不符无法确认扩展区，须在副本验证 | 待验 |

## [src/vfs_hooks.cpp](../src/vfs_hooks.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| vfs.vfs_open_call_0x7e05e2 | vfs_open_call_0x7e05e2 | .text AOB | +22 为 Open 调用点，入口不符时可改调用点 | 宿主、文件路由 | 跳过通用覆盖，依赖 VFS 的包受阻 | 唯一 0x7e05cc |
| vfs.g_orig_vfs_open | g_orig_vfs_open | rel32 | 入口前五字节可搬移 | 宿主、文件路由 | 跳过通用覆盖，依赖 VFS 的包受阻 | 0x831290 前缀一致 |
| vfs.g_vec_resize_fn | g_vec_resize_fn | Open+0xC7 | vector resize | 宿主、文件路由 | 跳过通用覆盖，依赖 VFS 的包受阻 | CALL → 0x7ebe70 |
| vfs.HookedVfsOpen | HookedVfsOpen | 对象成员 | 流 +8 包装器、+0x18 向量，包装器 +8 模式、+0x10 长度 | 宿主、文件路由 | 覆盖失败回原路径，成员语义仍需实测 | 待验 |

## [src/winmm_proxy.cpp](../src/winmm_proxy.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| winmm.DllMain | DllMain | 代理导出 | 进程附加及转发时序 | 系统 winmm、宿主 DLL | 启动可能中断，查 bootstrap.log | 待验 |
| winmm.Hook_Bootstrap_GetStartupInfoW | Hook_Bootstrap_GetStartupInfoW | KERNEL32 IAT | 主线程在 WinMain 前调用 | 系统 winmm、宿主 DLL | 启动可能中断，查 bootstrap.log | 待验 |
| winmm.BootstrapWatchdogThread | BootstrapWatchdogThread | 线程 | 初始化前可创建诊断线程 | 系统 winmm、宿主 DLL | 缺少看门狗诊断 | 待验 |

## [src/lang_registry.cpp](../src/lang_registry.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| language.lang_enum_scan_1 | lang_enum_scan_1 | 动态表探测 | 枚举表边界、16 字节步长及语言数 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x86e689 |
| language.lang_enum_scan_3 | lang_enum_scan_3 | 动态表探测 | 枚举表边界、16 字节步长及语言数 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x87098d |
| language.mess_ref_1 | mess_ref_1 | 动态表探测 | MESS 首尾引用一致 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x86e889 |
| language.mess_ref_3 | mess_ref_3 | 动态表探测 | MESS 首尾引用一致 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x87040e |
| language.lang_enum_call_2 | lang_enum_call_2 | 动态表探测 | 枚举表边界、16 字节步长及语言数 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x86f320 |
| language.lang_enum_from_str_end | lang_enum_from_str_end | 动态表探测 | 枚举表边界、16 字节步长及语言数 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x86e43f |
| language.localizer_outer_cmp | localizer_outer_cmp | 动态表探测 | 枚举表边界、16 字节步长及语言数 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x86ebc7 |
| language.mess_ref_2 | mess_ref_2 | 动态表探测 | MESS 首尾引用一致，起点在终点引用 +0x2E | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x86ea7f |
| language.loc_total_1 | loc_total_1 | 动态 AOB | 总大小 +4 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x86f35f |
| language.loc_total_2 | loc_total_2 | 动态 AOB | 总大小 +4 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x86f3aa |
| language.loc_total_3 | loc_total_3 | 动态 AOB | 总大小 +4 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0xa88736 |
| language.loc_total_4 | loc_total_4 | 动态 AOB | 总大小 +4 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0xa8bb1a |
| language.loc_stride_1 | loc_stride_1 | 动态 AOB | 每语言跨度 +4，语言数 +10 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x2b37b8 |
| language.loc_stride_2 | loc_stride_2 | 动态 AOB | 每语言跨度 +4，语言数 +10 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x86ea6b |
| language.loc_stride_3 | loc_stride_3 | 动态 AOB | 每语言跨度 +4 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x86ea92 |
| language.loc_stride_4 | loc_stride_4 | 动态 AOB | 每语言跨度 +4，语言数 +10 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x86f396 |
| language.loc_stride_5 | loc_stride_5 | 动态 AOB | 每语言跨度 +4 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x8703d8 |
| language.loc_stride_6 | loc_stride_6 | 动态 AOB | 每语言跨度 +4，语言数 +10 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0xa8bb06 |
| language.loc_cnt_1 | loc_cnt_1 | 动态 AOB | 词条数 +4 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x2b37ee |
| language.loc_cnt_2 | loc_cnt_2 | 动态 AOB | 词条数 +4 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x86e9ff |
| language.loc_cnt_3 | loc_cnt_3 | 动态 AOB | 词条数 +4 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x86ebb5 |
| language.loc_cnt_4 | loc_cnt_4 | 动态 AOB | 词条数 +4 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x870719 |
| language.loc_cnt_5 | loc_cnt_5 | 动态 AOB | 词条数 +4 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x870b1f |
| language.text_lang_setter_call | text_lang_setter_call | .text AOB | +8 虚调用 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x84eac0 |
| language.fix_lang_whitelist | fix_lang_whitelist | .text AOB | +19 CALL | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x8541db |
| language.localizer_de_load_tail | localizer_de_load_tail | .text AOB | 加载尾部调用顺序 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x84555b |
| language.ui_text_lang_add5_call | ui_text_lang_add5_call | .text AOB | +43 CALL | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x5c05eb |
| language.lang_suffix_table | lang_suffix_table | .text AOB | +11 位移，指针数组 | 语言注册表、近端分配 | 探测失败停止扩展，提交失败尝试回滚 | 唯一 0x86f3da |

## [src/mod_manager.cpp](../src/mod_manager.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| manager.ReturnToTitle_UI | ReturnToTitle_UI | .text AOB | app +0x1E3B8 | 宿主、DXGI 或系统导入 | 回标题不可用 | 唯一 0x5afc16 |
| manager.g_fn_ret_prep | g_fn_ret_prep | 回标题 +0 | rel32 | 宿主、DXGI 或系统导入 | 对应入口不可用 | CALL → 0x314a20 |
| manager.g_fn_ret_queue | g_fn_ret_queue | 回标题 +26 | rel32 | 宿主、DXGI 或系统导入 | 对应入口不可用 | CALL → 0x4c6100 |
| manager.g_fn_ret_flush | g_fn_ret_flush | 回标题 +48 | rel32 | 宿主、DXGI 或系统导入 | 对应入口不可用 | CALL → 0x4c6620 |
| manager.g_str_to_title | g_str_to_title | 回标题 +5 | RIP+7 | 宿主、DXGI 或系统导入 | 对应入口不可用 | 引用 0xb5d038 |
| manager.g_app_ptr_slot | g_app_ptr_slot | 回标题 +12 | RIP+7 | 宿主、DXGI 或系统导入 | 对应入口不可用 | 引用 0xd2a0e8 |
| manager.Hook_CreateSwapChain | Hook_CreateSwapChain | IDXGIFactory[10] | 系统 ABI、原调用链及生命周期 | 宿主、DXGI 或系统导入 | 旧交换链捕获可能失效 | 待验 |
| manager.Hook_CreateSwapChainForHwnd | Hook_CreateSwapChainForHwnd | IDXGIFactory2[15] | 系统 ABI、原调用链及生命周期 | 宿主、DXGI 或系统导入 | 窗口交换链捕获可能失效 | 待验 |
| manager.Hook_Present | Hook_Present | IDXGISwapChain[8] | 系统 ABI、原调用链及生命周期 | 宿主、DXGI 或系统导入 | F8 与 HUD 绘制可能失效 | 待验 |
| manager.Hook_WndProc | Hook_WndProc | GWLP_WNDPROC | 系统 ABI、原调用链及生命周期 | 宿主、DXGI 或系统导入 | 面板输入可能失效 | 待验 |
| manager.Hook_GetRawInputBuffer | Hook_GetRawInputBuffer | USER32 IAT | 系统 ABI、原调用链及生命周期 | 宿主、DXGI 或系统导入 | 原始输入过滤可能失效 | 待验 |
| manager.Hook_QueryPerformanceCounter | Hook_QueryPerformanceCounter | KERNEL32 IAT | 系统 ABI、原调用链及生命周期 | 宿主、DXGI 或系统导入 | 面板暂停计时可能失效 | 待验 |

## [plugins/core_ui/plugin.cpp](../plugins/core_ui/plugin.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| ui_core.ui_shop_empty_r11 | ui_shop_empty_r11 | .text AOB | 清理分支 +0x3AE | 宿主扫描、补丁事务 | 空列表保护不可用 | 唯一 0x65f381 |
| ui_core.shop_missing_list | shop_missing_list | 商店 +0x1a | 短跳到 +0x40 | 宿主扫描、补丁事务 | 空列表保护不可用 | 跳转一致 |
| ui_core.shop_empty_list | shop_empty_list | 商店 +0x23 | 短跳到 +0x40 | 宿主扫描、补丁事务 | 空列表保护不可用 | 跳转一致 |
| ui_core.menu_item_setup_tabs_call | menu_item_setup_tabs_call | .text AOB | 调用 +8，RSI 页面 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | 唯一 0x598dd0 |
| ui_core.menu_item_tab_wrap_q | menu_item_tab_wrap_q | .text AOB | +19 上限，+0x4A 重建 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | 唯一 0x59a2ed |
| ui_core.menu_item_tab_wrap_e | menu_item_tab_wrap_e | .text AOB | +7 上限，页签字段 +0x338 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | 唯一 0x59a3dd |
| ui_core.menu_item_refresh_new | menu_item_refresh_new | .text AOB | 15 字节入口，+0x1F9 五槽循环 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | 唯一 0x59d6c0 |
| ui_core.menu_item_update_desc_text | menu_item_update_desc_text | .text AOB | 15 字节入口，+0x320 选择 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | 唯一 0x59b100 |
| ui_core.menu_item_on_confirm | menu_item_on_confirm | .text AOB | 6 字节入口，固定 0x59b570 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | 唯一 0x59b570 |
| ui_core.menu_item_dlc_slot_icon | menu_item_dlc_slot_icon | .text AOB | 图标指针 +0x49 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | 唯一 0x59511f |
| ui_core.g_orig_setup_tabs | g_orig_setup_tabs | rel32 +0x8 | 原界面调用约定 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | CALL → 0x630e10 |
| ui_core.g_fn_set_ui_text | g_fn_set_ui_text | rel32 +0x36 | 原界面调用约定 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | CALL → 0x7dda00 |
| ui_core.g_fn_refresh_icon | g_fn_refresh_icon | rel32 +0x66 | 原界面调用约定 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | CALL → 0x2b8a60 |
| ui_core.g_fn_set_ui_number | g_fn_set_ui_number | rel32 +0x8f | 原界面调用约定 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | CALL → 0x7d72b0 |
| ui_core.g_icon_mgr_global_ptr | g_icon_mgr_global_ptr | DLC +0x49 | RIP 全局指针 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | 引用 0xe26988 |
| ui_core.g_fn_grid_destroy | g_fn_grid_destroy | 重建函数 +0x0062 | 网格、分配及选中状态 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | CALL → 0x59c720 |
| ui_core.g_fn_game_alloc | g_fn_game_alloc | 重建函数 +0x0220 | 网格、分配及选中状态 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | CALL → 0x923910 |
| ui_core.g_fn_grid_reset_scroll | g_fn_grid_reset_scroll | 重建函数 +0x032C | 网格、分配及选中状态 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | CALL → 0x596f40 |
| ui_core.g_fn_grid_scroll_to_sel | g_fn_grid_scroll_to_sel | 重建函数 +0x039B | 网格、分配及选中状态 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | CALL → 0x596ca0 |
| ui_core.g_fn_grid_update_cursor | g_fn_grid_update_cursor | 重建函数 +0x03A6 | 网格、分配及选中状态 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | CALL → 0x596af0 |
| ui_core.g_fn_grid_build_cat | g_fn_grid_build_cat | 重建函数 +0x0B32 | 网格、分配及选中状态 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | CALL → 0x595b30 |
| ui_core.g_fn_update_desc | g_fn_update_desc | 重建函数 +0x0D00 | 网格、分配及选中状态 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | CALL → 0x59bf80 |
| ui_core.g_fn_select_tab | g_fn_select_tab | 重建函数 +0x0D28 | 网格、分配及选中状态 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | CALL → 0x631660 |
| ui_core.item_use_input | item_use_input | 固定 0x599e30 | 菜单入口及调用约定 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | 前缀一致 |
| ui_core.item_can_use | item_can_use | 固定 0x59d5c0 | 菜单入口及调用约定 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | 前缀一致 |
| ui_core.item_no_target | item_no_target | 固定 0x59b8b0 | 菜单入口及调用约定 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | 前缀一致 |
| ui_core.api.create | api.create | 固定 0x6da420 | 菜单入口及调用约定 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | 前缀一致 |
| ui_core.api.add | api.add | 固定 0x6dd950 | 菜单入口及调用约定 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | 前缀一致 |
| ui_core.api.open | api.open | 固定 0x6dde30 | 菜单入口及调用约定 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | 前缀一致 |
| ui_core.api.close | api.close | 固定 0x6dec50 | 菜单入口及调用约定 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | 前缀一致 |
| ui_core.api.game | api.game | 固定全局 | [0xd2a0e8]+0x1D168，使用菜单 | 宿主扫描、补丁事务 | MOD 页签降级，保留原生页签 | 待验 |
| ui_core.OnSharedPresent | OnSharedPresent | 宿主回调 | DX11 设备、上下文及画布 | 宿主扫描、补丁事务 | 共享绘制不可用 | 待验 |

## [plugins/photo_mode/plugin.cpp](../plugins/photo_mode/plugin.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| photo_mode.PhotoMode_MainCameraUpdate | PhotoMode_MainCameraUpdate | .text AOB | 入口 7 字节 | ui_core、overlay | 相机初始化失败 | 唯一 0x2c6140 |
| photo_mode.PhotoMode_WorldCamera | PhotoMode_WorldCamera | .text AOB | eye +8、lookAt +24，指向同一相机 | ui_core、overlay | 相机初始化失败 | 唯一 0x2fd961 |
| photo_mode.PhotoMode_GetTimeScale | PhotoMode_GetTimeScale | .text AOB | 入口 7 字节，世界 +0x1E128 | ui_core、overlay | 暂停降级 | 唯一 0x2f7dc0 |
| photo_mode.PhotoMode_DrawLayer | PhotoMode_DrawLayer | .text AOB | 入口 5 字节，图层映射 | ui_core、overlay | HUD 及特效过滤降级 | 唯一 0x7bfd60 |
| photo_mode.PhotoUiBeforeFade | PhotoUiBeforeFade | .text AOB | +16 共用绘制目标 | ui_core、overlay | 特效过滤降级 | 唯一 0x2fe092 |
| photo_mode.PhotoUiAfterFade | PhotoUiAfterFade | .text AOB | +18 共用绘制目标 | ui_core、overlay | 特效过滤降级 | 唯一 0x2fe1e9 |
| photo_mode.PhotoUiAfterAll | PhotoUiAfterAll | .text AOB | +16 共用绘制目标 | ui_core、overlay | 特效过滤降级 | 唯一 0x2fe655 |

## [plugins/exp_hud/plugin.cpp](../plugins/exp_hud/plugin.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| exp_hud.ExpHud_CallSite | ExpHud_CallSite | .text AOB | 状态 RSI，返回 +0x54 | ui_core、overlay | 经验 HUD 初始化失败 | 唯一 0x30753f |
| exp_hud.g_get_level_entry | g_get_level_entry | 首个 CALL | 等级记录及角色 ID | ui_core、overlay | 经验 HUD 初始化失败 | → 0x382d50 |
| exp_hud.g_hook_target | g_hook_target | CALL +0x4F | SetExpBarRatio 入口 14 字节 | ui_core、overlay | 经验 HUD 初始化失败 | 0x6f1820 前缀一致 |

## [plugins/dana_karja/plugin.cpp](../plugins/dana_karja/plugin.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| dana_karja.Dana_AttachResolve | Dana_AttachResolve | .text AOB | +6 FindNode 调用，保留分支 | character_core、VFS | 任一失败则初始化失败 | 唯一 0x74b211 |
| dana_karja.Dana_SyncOneAttachment | Dana_SyncOneAttachment | .text AOB | +30，父矩阵及栈帧位置 | character_core、VFS | 任一失败则初始化失败 | 唯一 0x74b873 |

## [plugins/god_mode/plugin.cpp](../plugins/god_mode/plugin.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| god_mode.GodMode_AddHp | GodMode_AddHp | .text AOB | 生命变动、对象阵营字段 | 宿主、可选 ysx.system | AddHp 失败则拒绝初始化 | 唯一 0x3811f0 |
| god_mode.GodMode_RecvDmg | GodMode_RecvDmg | .text AOB | 伤害寄存器现场 | 宿主、可选 ysx.system | 普通飘字降级 | 唯一 0x23875d |
| god_mode.GodMode_DoT | GodMode_DoT | .text AOB | +16 比较及条件移动 | 宿主、可选 ysx.system | 持续伤害飘字降级 | 唯一 0x23906d |

## [plugins/one_hit_999999/plugin.cpp](../plugins/one_hit_999999/plugin.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| one_hit_999999.OneHit999999_RecvDmg | OneHit999999_RecvDmg | .text AOB | +29，9 字节现场 | 宿主、可选 ysx.system | HP 失败则拒绝初始化 | 唯一 0x238737 |
| one_hit_999999.OneHit999999_DurDmg | OneHit999999_DurDmg | .text AOB | +36，7 字节浮点现场 | 宿主、可选 ysx.system | 破甲降级 | 唯一 0x237b5b |

## [plugins/core_character/plugin.cpp](../plugins/core_character/plugin.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| character_core.ysx.character | ysx.character | 服务注册 | 模型与换装槽 | 资源路由 | 注册失败，模块初始化失败 | 待验 |

## [plugins/core_content/plugin.cpp](../plugins/core_content/plugin.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| content_core.ysx.content | ysx.content | 服务注册 | 表结构、编号、媒体与代次 | lang_core、save_core、system_core、资源路由 | 注册失败，模块初始化失败 | 待验 |
| content_core.ysx.media | ysx.media | 服务注册 | 表结构、编号、媒体与代次 | lang_core、save_core、system_core、资源路由 | 注册失败，模块初始化失败 | 待验 |
| content_core.ysx.music | ysx.music | 服务注册 | 表结构、编号、媒体与代次 | lang_core、save_core、system_core、资源路由 | 注册失败，模块初始化失败 | 待验 |
| content_core.ysx.motion | ysx.motion | 服务注册 | 表结构、编号、媒体与代次 | lang_core、save_core、system_core、资源路由 | 注册失败，模块初始化失败 | 待验 |
| content_core.ysx.content.stage | ysx.content.stage | 服务注册 | 表结构、编号、媒体与代次 | lang_core、save_core、system_core、资源路由 | 注册失败，模块初始化失败 | 待验 |

## [plugins/core_world/plugin.cpp](../plugins/core_world/plugin.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| world_core.YSX_WORLD_SERVICE_NAME | YSX_WORLD_SERVICE_NAME | 服务注册 | 地图事件表、脚本及场景 | content_core、VFS | 注册失败，模块初始化失败 | 待验 |
| world_core.ysx.registration | ysx.registration | 服务注册 | 地图事件表、脚本及场景 | content_core、VFS | 注册失败，模块初始化失败 | 待验 |

## [plugins/core_lang/plugin.cpp](../plugins/core_lang/plugin.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| lang_core.ysx.lang | ysx.lang | 服务注册 | 词条与控制符 | 宿主语言注册表 | 注册失败，模块初始化失败 | 待验 |
| lang_core.ysx.word | ysx.word | 服务注册 | 词条与控制符 | 宿主语言注册表 | 注册失败，模块初始化失败 | 待验 |

## [plugins/core_system/plugin.cpp](../plugins/core_system/plugin.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| system_core.ysx.system | ysx.system | 服务注册 | 会话句柄及权限策略 | save_core | 注册失败，模块初始化失败 | 待验 |

## [plugins/core_ui/plugin.cpp](../plugins/core_ui/plugin.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| ui_core.YSX_UI_SERVICE_NAME | YSX_UI_SERVICE_NAME | 服务注册 | 画布及图标接口 | 宿主 | 注册失败，模块初始化失败 | 待验 |
| ui_core.ysx.item_image | ysx.item_image | 服务注册 | 画布及图标接口 | 宿主 | 注册失败，模块初始化失败 | 待验 |

## [plugins/save_core/plugin.cpp](../plugins/save_core/plugin.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| save_core.ysx.save | ysx.save | 服务注册 | 存档与独立系统缺席时的兼容服务 | 原生桥接 | 注册失败，模块初始化失败 | 待验 |
| save_core.ysx.system | ysx.system | 服务注册 | 存档与独立系统缺席时的兼容服务 | 原生桥接 | 注册失败，模块初始化失败 | 待验 |

## [sdk/ysx_mod_plugin.h](../sdk/ysx_mod_plugin.h)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| sdk.YsXModHostAPI | YsXModHostAPI | ABI | 结构前缀、函数指针与生命周期 | 宿主 API v13 | 接口缺失时按调用方降级或拒绝加载 | 待验 |
| sdk.scan_text | scan_text | ABI | 结构前缀、函数指针与生命周期 | 宿主 API v13 | 接口缺失时按调用方降级或拒绝加载 | 待验 |
| sdk.claim_code_patch | claim_code_patch | ABI | 结构前缀、函数指针与生命周期 | 宿主 API v13 | 接口缺失时按调用方降级或拒绝加载 | 待验 |
| sdk.alloc_near_exec | alloc_near_exec | ABI | 结构前缀、函数指针与生命周期 | 宿主 API v13 | 接口缺失时按调用方降级或拒绝加载 | 待验 |
| sdk.register_present_callback | register_present_callback | ABI | 结构前缀、函数指针与生命周期 | 宿主 API v13 | 接口缺失时按调用方降级或拒绝加载 | 待验 |

## [sdk/ysx_patch_transaction.h](../sdk/ysx_patch_transaction.h)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| sdk.PatchTransaction | PatchTransaction | 共享事务 | 页面可读、原字节与保护状态 | 宿主内存访问 | 阶段失败停止，提交失败尝试回滚 | 待验 |

## [src/aob_scanner.cpp](../src/aob_scanner.cpp)

| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |
|---|---|---|---|---|---|---|
| scanner.ScanTextSection | ScanTextSection | PE 节 | 内存 .text 范围及通配符 | 宿主映像 | 调用方拒绝非唯一命中 | 待验 |
