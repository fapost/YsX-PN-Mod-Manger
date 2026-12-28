"""Generate a read-only source inventory from the repository root."""
import argparse
import json
import re
import struct
from pathlib import Path
from check_exe import inspect, load
from compat_language import probe

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("exe", type=Path)
formats = parser.add_mutually_exclusive_group()
formats.add_argument("--markdown", action="store_true")
formats.add_argument("--rules", action="store_true")
args = parser.parse_args()
data = load(args.exe)
report = inspect(data)
if report["status"] != "known":
    parser.error("inventory requires the exact reference sample")
pe = report["pe"]
sections = pe["sections"]
code = next(s for s in sections if s["name"] == ".text")
text = data[code["offset"]:code["offset"] + min(code["length"], code["virtual"])]
rows = []
sources = {}
anchors = {}
rules = []


def read(rva, size):
    for s in sections:
        delta = rva - s["rva"]
        if 0 <= delta <= s["length"] - size:
            start = s["offset"] + delta
            return data[start:start + size]
    raise ValueError(hex(rva))


def relative(end):
    return end + struct.unpack("<i", read(end - 4, 4))[0]


def call(site):
    target = relative(site + 5)
    if read(site, 1) != b"\xe8" or not 0 <= target - code["rva"] < len(text):
        raise ValueError("invalid call " + hex(site))
    return target


def group(name, source, dependencies, failure):
    global module, path, deps, fallback, src
    module, deps, fallback = name, dependencies, failure
    path = source if "/" in source else f"plugins/{source}/plugin.cpp"
    src = Path(path).read_text(encoding="utf-8-sig")
    sources[path] = src


def add(symbol, method, layout, evidence=None, failure=None, key=None):
    if symbol not in src:
        raise ValueError(f"{path}: missing {symbol}")
    uid = module + "." + (key or symbol)
    if any(r["id"] == uid for r in rows):
        raise ValueError(uid)
    rows.append(dict(id=uid, module=module, source=path, symbol=symbol,
                     method=method, layout=layout, dependencies=deps,
                     failure=failure or fallback, sample=report["sha256"],
                     evidence=evidence or "待验", runtime="待验"))


def pattern(name, layout, failure=None):
    # Use the same literal(s) as the runtime, including adjacent C++ strings.
    match = re.search(r'"' + re.escape(name) + r'"\s*,\s*', src)
    expr = src[match.end():]
    if not expr.startswith('"'):
        var = re.match(r'\w+', expr)[0]
        expr = re.split(r'\b' + var + r'\s*=\s*', src[:match.start()])[-1]
    literals = re.match(r'(?:"[A-Fa-f0-9? ]+"\s*)+', expr)
    if not literals:
        raise ValueError(name)
    tokens = literals[0].replace('"', '').split()
    rx = b"".join(b"." if x in ("?", "??") else re.escape(bytes.fromhex(x)) for x in tokens)
    hits = [m.start() for m in re.finditer(b"(?=" + rx + b")", text, re.S)]
    if len(hits) != 1:
        raise ValueError(f"{name}: {len(hits)} matches")
    site = code["rva"] + hits[0]
    anchors[name] = site
    add(name, ".text AOB", layout, "唯一 " + hex(site), failure)
    rules.append(dict(id=rows[-1]["id"], kind="aob", rva=site,
                      pattern=" ".join("??" if x == "?" else x.upper() for x in tokens)))
    return site


def verify(ok, label):
    if not ok:
        raise ValueError(label)
    return label


group("save_core", "save_core", "宿主补丁登记、近端分配", "注销服务并请求回滚，初始化失败")
add("install", "PE", "完整摘要、时间戳、映像大小及 19 个位置",
    verify((pe["timestamp"], pe["image_size"]) == (0x6a1fcd81, 0xf06000), "S1 身份与 19 项核对见下表"))
for table, offset, target, fn in re.findall(
        r"link\(([fs])(?:\+(\d+))?,(0x\w+),\w+,(\w+)\)", src):
    slot = {"f": 0xb7a9d8, "s": 0xb497b8}[table] + int(offset or 0)
    actual = struct.unpack("<Q", read(slot, 8))[0] - pe["image_base"]
    add(fn, "分发表 " + hex(slot), "64 位指针，目标 " + target,
        verify(actual == int(target, 16), "目标一致"))
    rules.append(dict(id=rows[-1]["id"], kind="pointer64", rva=slot, target=int(target, 16)))
if len(rows) != 10:
    raise ValueError("save dispatch count")
for match in re.findall(r"0x[0-9a-f]+", re.search(r"for\(U p:\{([^}]+)", src)[1]):
    site = int(match, 16)
    add("saveBuffer", "CALL " + match, "writer，缓冲区 0x78008",
        verify(call(site) == 0x3e64e0, "→ 0x3e64e0"), key="write_" + match)
    rules.append(dict(id=rows[-1]["id"], kind="call", rva=site, target=0x3e64e0))
for pos, index in re.findall(r"connect\((0x\w+),([123])\)", src):
    target = 0x960f5c if index == "3" else 0x3e6650
    fn = ["", "diskLoad", "internalLoad", "stageLoad"][int(index)]
    add(fn, "CALL " + pos, "阶段复制" if index == "3" else "reader，区分磁盘及内部读取",
        verify(call(int(pos, 16)) == target, "→ " + hex(target)), key=fn + "_" + pos)
    rules.append(dict(id=rows[-1]["id"], kind="call", rva=int(pos, 16), target=target))
if len(rows) != 20:
    raise ValueError("save call count")
add("isActive", "全局指针", "[0xd2a0e8]+0x24578 为活动对象", failure="不按活动对象处理，错误布局有误读风险")
add("embedded", "存档格式", "0x78008、标记 0x14e40ea3、扩展体上限 64 KiB", failure="格式不符无法确认扩展区，须在副本验证")

group("vfs", "src/vfs_hooks.cpp", "宿主、文件路由", "跳过通用覆盖，依赖 VFS 的包受阻")
entry = call(pattern("vfs_open_call_0x7e05e2", "+22 为 Open 调用点，入口不符时可改调用点") + 22)
add("g_orig_vfs_open", "rel32", "入口前五字节可搬移",
    verify(read(entry, 5) == bytes.fromhex("48 89 5c 24 08"), hex(entry) + " 前缀一致"))
add("g_vec_resize_fn", "Open+0xC7", "vector resize", "CALL → " + hex(call(entry + 0xc7)))
add("HookedVfsOpen", "对象成员", "流 +8 包装器、+0x18 向量，包装器 +8 模式、+0x10 长度",
    failure="覆盖失败回原路径，成员语义仍需实测")

group("winmm", "src/winmm_proxy.cpp", "系统 winmm、宿主 DLL", "启动可能中断，查 bootstrap.log")
add("DllMain", "代理导出", "进程附加及转发时序")
add("Hook_Bootstrap_GetStartupInfoW", "KERNEL32 IAT", "主线程在 WinMain 前调用")
add("BootstrapWatchdogThread", "线程", "初始化前可创建诊断线程", failure="缺少看门狗诊断")

group("language", "src/lang_registry.cpp", "语言注册表、近端分配", "探测失败停止扩展，提交失败尝试回滚")
dynamic, lang_count, mess_count = probe(src, text, code["rva"], pe["image_base"], read, relative)
report["language_tables"] = dict(languages=lang_count, messages=mess_count)
for name in ("lang_enum_scan_1", "lang_enum_scan_3", "mess_ref_1", "mess_ref_3",
             "lang_enum_call_2", "lang_enum_from_str_end", "localizer_outer_cmp", "mess_ref_2"):
    layout = ("MESS 首尾引用一致" if name.startswith("mess") else "枚举表边界、16 字节步长及语言数")
    add(name, "动态表探测", layout + ("，起点在终点引用 +0x2E" if name == "mess_ref_2" else ""),
        "唯一 " + hex(dynamic[name]))
for kind, count, meaning in [("total", 4, "总大小"), ("stride", 6, "每语言跨度"), ("cnt", 5, "词条数")]:
    for i in range(1, count + 1):
        add(f"loc_{kind}_{i}", "动态 AOB", meaning + " +4" +
            ("，语言数 +10" if kind == "stride" and i in (1, 2, 4, 6) else ""),
            "唯一 " + hex(dynamic[f"loc_{kind}_{i}"]))
for name, layout in [("text_lang_setter_call", "+8 虚调用"), ("fix_lang_whitelist", "+19 CALL"),
                     ("localizer_de_load_tail", "加载尾部调用顺序"), ("ui_text_lang_add5_call", "+43 CALL"),
                     ("lang_suffix_table", "+11 位移，指针数组")]:
    pattern(name, layout)

group("manager", "src/mod_manager.cpp", "宿主、DXGI 或系统导入", "对应入口不可用")
title = pattern("ReturnToTitle_UI", "app +0x1E3B8", "回标题不可用")
for fn, off in [("g_fn_ret_prep", 0), ("g_fn_ret_queue", 26), ("g_fn_ret_flush", 48)]:
    add(fn, "回标题 +" + str(off), "rel32", "CALL → " + hex(call(title + off)))
for fn, off in [("g_str_to_title", 5), ("g_app_ptr_slot", 12)]:
    add(fn, "回标题 +" + str(off), "RIP+7", "引用 " + hex(relative(title + off + 7)))
for fn, how, impact in [
        ("CreateSwapChain", "IDXGIFactory[10]", "旧交换链捕获"), ("CreateSwapChainForHwnd", "IDXGIFactory2[15]", "窗口交换链捕获"),
        ("Present", "IDXGISwapChain[8]", "F8 与 HUD 绘制"), ("WndProc", "GWLP_WNDPROC", "面板输入"),
        ("GetRawInputBuffer", "USER32 IAT", "原始输入过滤"), ("QueryPerformanceCounter", "KERNEL32 IAT", "面板暂停计时")]:
    add("Hook_" + fn, how, "系统 ABI、原调用链及生命周期", failure=impact + "可能失效")


group("ui_core", "core_ui", "宿主扫描、补丁事务", "MOD 页签降级，保留原生页签")
shop = pattern("ui_shop_empty_r11", "清理分支 +0x3AE", "空列表保护不可用")
for name, offset in [("shop_missing_list", 0x1a), ("shop_empty_list", 0x23)]:
    add(name, "商店 +" + hex(offset), "短跳到 +0x40",
        verify(read(shop + offset, 2) == bytes([0x74, 0x3e-offset]), "跳转一致"), "空列表保护不可用")
setup = pattern("menu_item_setup_tabs_call", "调用 +8，RSI 页面")
q = pattern("menu_item_tab_wrap_q", "+19 上限，+0x4A 重建")
pattern("menu_item_tab_wrap_e", "+7 上限，页签字段 +0x338")
refresh = pattern("menu_item_refresh_new", "15 字节入口，+0x1F9 五槽循环")
desc = pattern("menu_item_update_desc_text", "15 字节入口，+0x320 选择")
confirm = pattern("menu_item_on_confirm", "6 字节入口，固定 0x59b570")
icon = pattern("menu_item_dlc_slot_icon", "图标指针 +0x49")
verify(confirm == 0x59b570, "confirm")
verify(read(refresh + 0x1f9, 13) == bytes.fromhex("89 82 bc 00 00 00 ff c3 83 fb 05 72 ca"), "visibility")
rb = call(q + 0x4a)
for fn, base, off in [("g_orig_setup_tabs", setup, 8), ("g_fn_set_ui_text", desc, 0x36),
                      ("g_fn_refresh_icon", icon, 0x66), ("g_fn_set_ui_number", icon, 0x8f)]:
    add(fn, "rel32 +" + hex(off), "原界面调用约定", "CALL → " + hex(call(base + off)))
add("g_icon_mgr_global_ptr", "DLC +0x49", "RIP 全局指针", "引用 " + hex(relative(icon + 0x50)))
for fn, off in re.findall(r'(g_fn_\w+)\s*=.*?ResolveRel32Target\(rb \+ (0x\w+)\)', src):
    add(fn, "重建函数 +" + off, "网格、分配及选中状态", "CALL → " + hex(call(rb + int(off, 16))))
for fn, (addr, raw) in zip(["item_use_input", "item_can_use", "item_no_target",
                            "api.create", "api.add", "api.open", "api.close"],
                           re.findall(r'!check\((0x\w+),\{([^}]+)\}', src), strict=True):
    prefix = bytes(int(x, 0) for x in raw.split(","))
    add(fn, "固定 " + addr, "菜单入口及调用约定", verify(read(int(addr, 16), len(prefix)) == prefix, "前缀一致"))
add("api.game", "固定全局", "[0xd2a0e8]+0x1D168，使用菜单")
add("OnSharedPresent", "宿主回调", "DX11 设备、上下文及画布", failure="共享绘制不可用")

group("photo_mode", "photo_mode", "ui_core、overlay", "相机初始化失败")
cam = pattern("PhotoMode_MainCameraUpdate", "入口 7 字节")
world = pattern("PhotoMode_WorldCamera", "eye +8、lookAt +24，指向同一相机")
verify(call(world + 18) == cam and relative(world + 8) == relative(world + 18) + 8 and
       relative(world + 31) == relative(world + 18) + 24, "camera")
pattern("PhotoMode_GetTimeScale", "入口 7 字节，世界 +0x1E128", "暂停降级")
pattern("PhotoMode_DrawLayer", "入口 5 字节，图层映射", "HUD 及特效过滤降级")
effects = []
for name, off in [("PhotoUiBeforeFade", 16), ("PhotoUiAfterFade", 18), ("PhotoUiAfterAll", 16)]:
    effects.append(call(pattern(name, f"+{off} 共用绘制目标", "特效过滤降级") + off))
verify(len(set(effects)) == 1, "photo effects")

group("exp_hud", "exp_hud", "ui_core、overlay", "经验 HUD 初始化失败")
exp = pattern("ExpHud_CallSite", "状态 RSI，返回 +0x54")
add("g_get_level_entry", "首个 CALL", "等级记录及角色 ID", "→ " + hex(call(exp)))
ratio = call(exp + 0x4f)
add("g_hook_target", "CALL +0x4F", "SetExpBarRatio 入口 14 字节",
    verify(read(ratio, 14) == bytes.fromhex("48 83 ec 08 48 8b 01 4c 8b 98 c8 00 00 00"), hex(ratio) + " 前缀一致"))

group("dana_karja", "dana_karja", "character_core、VFS", "任一失败则初始化失败")
pattern("Dana_AttachResolve", "+6 FindNode 调用，保留分支")
pattern("Dana_SyncOneAttachment", "+30，父矩阵及栈帧位置")
group("god_mode", "god_mode", "宿主、可选 ysx.system", "AddHp 失败则拒绝初始化")
pattern("GodMode_AddHp", "生命变动、对象阵营字段")
pattern("GodMode_RecvDmg", "伤害寄存器现场", "普通飘字降级")
pattern("GodMode_DoT", "+16 比较及条件移动", "持续伤害飘字降级")
group("one_hit_999999", "one_hit_999999", "宿主、可选 ysx.system", "HP 失败则拒绝初始化")
pattern("OneHit999999_RecvDmg", "+29，9 字节现场")
pattern("OneHit999999_DurDmg", "+36，7 字节浮点现场", "破甲降级")

for folder, depspec, layout, services in [
        ("core_character", "资源路由", "模型与换装槽", "ysx.character"),
        ("core_content", "lang_core、save_core、system_core、资源路由", "表结构、编号、媒体与代次",
         "ysx.content ysx.media ysx.music ysx.motion ysx.content.stage"),
        ("core_world", "content_core、VFS", "地图事件表、脚本及场景", "YSX_WORLD_SERVICE_NAME ysx.registration"),
        ("core_lang", "宿主语言注册表", "词条与控制符", "ysx.lang ysx.word"),
        ("core_system", "save_core", "会话句柄及权限策略", "ysx.system"),
        ("core_ui", "宿主", "画布及图标接口", "YSX_UI_SERVICE_NAME ysx.item_image"),
        ("save_core", "原生桥接", "存档与独立系统缺席时的兼容服务", "ysx.save ysx.system")]:
    name = folder[5:] + "_core" if folder.startswith("core_") else folder
    group(name, folder, depspec, "注册失败，模块初始化失败")
    for service in services.split():
        add(service, "服务注册", layout)
group("sdk", "sdk/ysx_mod_plugin.h", "宿主 API v13", "接口缺失时按调用方降级或拒绝加载")
for symbol in ["YsXModHostAPI", "scan_text", "claim_code_patch", "alloc_near_exec", "register_present_callback"]:
    add(symbol, "ABI", "结构前缀、函数指针与生命周期")
group("sdk", "sdk/ysx_patch_transaction.h", "宿主内存访问", "阶段失败停止，提交失败尝试回滚")
add("PatchTransaction", "共享事务", "页面可读、原字节与保护状态")
group("scanner", "src/aob_scanner.cpp", "宿主映像", "调用方拒绝非唯一命中")
add("ScanTextSection", "PE 节", "内存 .text 范围及通配符")

# Guard against silently dropping new literal scan sites or runtime plugins.
for file in Path("plugins").glob("*/plugin.cpp"):
    if file.as_posix() not in sources:
        raise ValueError("unreviewed plugin: " + file.as_posix())
for source in sources.values():
    for name in re.findall(r'(?:scan_text|ScanTextSection)\(\s*"([^"]+)"', source):
        if name not in anchors:
            raise ValueError("unreviewed scan: " + name)

report["inventory_version"] = 2
report["items"] = rows
if args.rules:
    print(json.dumps(dict(format_version=1, rule_version=1, sha256=report["sha256"],
                          rules=rules), indent=2, sort_keys=True))
elif not args.markdown:
    print(json.dumps(report, indent=2, sort_keys=True, ensure_ascii=False))
else:
    checked = sum(r["evidence"] != "待验" for r in rows)
    print("# 游戏更新兼容性 · 挂载点清单\n")
    print("[路线图](SDK_ROADMAP.md) · [机器清单](hook_inventory.json) · [生成器](../scripts/hook_inventory.py)\n")
    print(f"样本 S1 为 {pe['architecture']}，{len(data)} 字节，时间戳 {pe['timestamp']:#x}，"
          f"映像大小 {pe['image_size']:#x}，规则 v{report['rule_version']}。SHA-256 为 `{report['sha256']}`。\n")
    print(f"共 {len(rows)} 项，{checked} 项有文件级证据，{len(rows)-checked} 项待验。"
          "所有条目均使用 S1，尚未实机验收。地址为 RVA，唯一指文件 .text 特征或通过表结构验证的唯一候选。"
          "静态命中不能证明调用约定、对象布局、运行期内存或失败回滚正确。服务条目记录间接依赖。"
          "按定位锚点归组，同一锚点的多处字段写入合列。新增动态规则、固定地址或成员偏移须人工复核。\n")
    print(f"动态语言表核对了 {lang_count} 个语言枚举和 {mess_count} 条消息记录。23 项动态检查独立于 49 条规则。")
    last = None
    for r in rows:
        if last != r["source"]:
            last = r["source"]
            print(f"\n## [{last}](../{last})\n")
            print("| 编号（模块.符号或位置） | 源码符号 | 定位 | 布局假设 | 依赖 | 失败影响 | S1 静态证据 |")
            print("|---|---|---|---|---|---|---|")
        print("| " + " | ".join(r[k] for k in ("id", "symbol", "method", "layout", "dependencies", "failure", "evidence")) + " |")
