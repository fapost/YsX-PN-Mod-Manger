# MOD 冲突防护与资源自动分配技术文档

本文档描述 *Ys X: Proud Nordics* MOD Manager & SDK（Host API **v13**、`ysx.world` **v2**、`ysx.ui` **v1**、`ysx.save` **v1**、`ysx.system` **v1**）的多 MOD 冲突防护机制、纯 Core 自动编号规范、冲突诊断日志与开发接入指南。

---

## 1. 设计原则

1. **禁止手动填写数值编号**：事件 ID、地图 Area ID、自定义道具 ID、自定义语言枚举均由 Core 统一自动分配并持久化映射，消除跨 MOD 撞号。
2. **显式拒绝而非静默覆盖**：对二进制补丁区间、热键绑定、服务名、地图名、`.scpp` 脚本函数哈希、`.scene` 追加 Actor 名等独占资源，跨 MOD 冲突时立即拒绝并输出结构化诊断日志。
3. **按 `mod_id` 生命周期自动回收**：MOD 卸载或禁用时，宿主与各核心服务按 `mod_id` 统一回收其代码补丁声明、热键绑定、服务注册及世界补丁。
4. **命名空间隔离**：自定义持久化状态（Flag / 变量）按 `mod_id` 隔离存储，避免直接抢占原版全局 Flag/Work 编号。

---

## 2. Core 自动分配总览

| 资源类型 | 负责模块 | 自动分配范围 | 持久化与稳定映射 |
| --- | --- | --- | --- |
| 自定义道具 ID | `core_ui` | `>= 0x90000001` | 运行时由 `core_ui` 管理 |
| 自定义语言枚举 | `mod_manager` | `>= orig_max + 1`（如 `zh_cn` → `7`） | 由宿主语言表动态分配 |
| 自定义事件 ID (`event_id`) | `core_world` | `>= 10000`（避开原版并集与保留值） | `YsX PN Mod\config\world_id_registry.ini` (`[event]`) |
| 自定义地图 Area ID (`area_id`) | `core_world` | `>= 250`（避开原版并集与保留值） | `YsX PN Mod\config\world_id_registry.ini` (`[area]`) |

### `world_patch.ini` 与 `.scpp` 符号重定位

- `world_patch.ini` 中**禁止**填写 `event_id` 或 `area_id`；若出现手动编号，`core_world` 会拒绝整个 MOD 的声明式配置并输出 `[CONFIG_ERROR]`。
- `.scpp` 脚本补丁支持 `rkind == 3`（`EVENT_ID_REF`）符号重定位：
  - 指令操作数中存放补丁字符串表内的偏移，指向事件符号键（如 `"event.arena_enter"` 或 `"<mod_id>/event.arena_enter"`）。
  - `core_world` 在 `MergeScpScripts` 阶段自动将符号键解析为该事件当次分配的真实 `event_id` 并回填字节码，MOD 无需硬编码事件号。

---

## 3. 高优先级防护（High）

### H1：代码补丁地址区间互斥锁（Host API v12）

**问题背景**：多个二进制插件若同时修改同一函数或重叠的指令地址区间，后加载的插件会覆盖前者的机器码，导致崩溃或功能异常。

**SDK 接口**（`sdk/ysx_mod_plugin.h`，`YSX_MOD_PLUGIN_API_VERSION = 12u`）：

```c
// 声明独占 [address, address + length) 代码补丁区间。
// 返回 1 表示申请成功（同 mod_id 重复声明同一区间允许幂等通过）；
// 返回 0 表示与其它 MOD 的已声明区间重叠，并记录 [PATCH_CONFLICT]。
int (*claim_code_patch)(const char* mod_id, uintptr_t address, size_t length, const char* patch_name);

// 释放 mod_id 声明的全部代码补丁区间（卸载时由宿主 CleanupModHostResources 自动调用）。
void (*release_code_patches_by_mod)(const char* mod_id);
```

**接入规范**：
- 插件在调用 `VirtualProtect` 写入机器码之前，必须先调用 `g_api->claim_code_patch(g_api->mod_id, target_addr, patch_len, "patch_label")`。
- 若返回 `0`，插件应立即放弃写入并安全降级或报告冲突状态。
- 参考实现：`plugins/god_mode/plugin.cpp`、`plugins/one_hit_999999/plugin.cpp`。

---

### H2：MOD 隔离持久化 Flag / Var 存储（`ysx.world` v2）

**问题背景**：不同 MOD 若直接复用原版全局 Flag 或 Work 槽位保存自定义剧情进度或计数器，极易互相覆盖存档逻辑。

**SDK 接口**（`sdk/ysx_world_service.h`，`YSX_WORLD_SERVICE_VERSION = 2u`）：

```c
// get_*：键存在时写入 *out_value 并返回 1；未设置或参数无效时写 0 并返回 0。
// set_*：写入并持久化成功返回 1；参数无效或落盘失败返回 0。
int (*get_mod_flag)(const char* mod_id, const char* key_utf8, int* out_value);
int (*set_mod_flag)(const char* mod_id, const char* key_utf8, int value);
int (*get_mod_var)(const char* mod_id, const char* key_utf8, int64_t* out_value);
int (*set_mod_var)(const char* mod_id, const char* key_utf8, int64_t value);
```

**实现细节**：
- 键名与 `mod_id` 均做大小写不敏感归一化，且禁止包含控制字符与 INI 特殊符号（`[`、`]`、`=`、`\r`、`\n`）。
- 现已统一委托给 `save_core`（`ysx.save` v1）持久化至存档内嵌区与 `YsX PN Mod\saves\saveNNN\<sha256>.modsave` 独立备份中，与存档槽位严格绑定：

```text
mod_test_arena/flag.bell=1
mod_test_arena/var.clear_count=3
```

---

## 4. 中优先级防护（Medium）

### M1：`core_world` 跨 MOD 命名空间冲突检测

1. **`map_name` 与 `minimap_name` 唯一性**：
   - `WorldIdRegistry` 同时追踪 `mod_map_names` 与 `mod_minimap_names`（覆盖 `world_patch.ini` 声明式与 `register_map` 动态注册）。
   - 若两个 MOD 声明了相同的 `map_name` 或 `minimap_name`（大小写不敏感），拒绝后者并记录 `[MAP_NAME_CONFLICT]`。
   - 命名建议：地图名统一带 MOD 前缀（如 `mp_<mod_id>_<zone>`）。

2. **`.scpp` 脚本函数哈希（`nhash`）跨 MOD 冲突检测**：
   - `MergeScpScripts` 合并同一 `target_script` 时，记录每个注入函数哈希的所属 `mod_id`（`added_func_owners`）。
   - 若不同 MOD 向同一脚本注入了相同哈希的函数，立即中止该脚本合并并记录 `[SCPP_FUNC_CONFLICT]`（含函数名、哈希值与冲突双方 `mod_id`），避免静默覆盖。
   - 命名建议：自定义脚本函数统一加 MOD 前缀（如 `EV_<MOD_ID>_...`）。

3. **`.scene` JSON Actor 冲突检测**：
   - `MergeSceneJsons` 在追加 `append_actors_json` 前，解析顶层 Actor 对象的 `"name"` 字段并按 `target_scene` 记录所属 `mod_id`。
   - 若不同 MOD 在同一场景中追加了同名 Actor，中止该场景合并并记录 `[SCENE_ACTOR_CONFLICT]`。
   - 若多个 MOD 在同一场景的 `disable_actors` 中禁用了同一个原版 Actor，允许继续合并但输出 `[SCENE_DISABLE_CONFLICT]` 告警，便于排查意图冲突。

---

### M2：统一热键注册表（Host API v12）

**问题背景**：多个插件各自通过 `GetAsyncKeyState` 或 `WndProc` 监听快捷键容易产生按键冲突，或在 MOD 面板打开时误触发。

**SDK 接口**（`sdk/ysx_mod_plugin.h`）：

```c
enum YsXModHotkeyModifiers : uint32_t {
    YSX_MOD_KEY_NONE  = 0u,
    YSX_MOD_KEY_CTRL  = 1u << 0,
    YSX_MOD_KEY_ALT   = 1u << 1,
    YSX_MOD_KEY_SHIFT = 1u << 2
};

using YsXMod_Hotkey_Fn = void (*)(uint32_t vk_code, uint32_t modifiers, void* user_data);

uint32_t (*register_hotkey)(const char* mod_id, uint32_t vk_code, uint32_t modifiers,
                            YsXMod_Hotkey_Fn callback, void* user_data);
int (*unregister_hotkey)(uint32_t hotkey_id);
void (*unregister_hotkeys_by_mod)(const char* mod_id);
```

**仲裁规则**：
- `VK_F8`（无修饰键）由宿主保留为 MOD 管理面板开关，任何插件尝试注册均被拒绝。
- 相同 `(vk_code, modifiers)` 已被占用时返回 `0` 并记录 `[HOTKEY_CONFLICT]`；注册成功返回非零 `hotkey_id`，可由 `unregister_hotkey(hotkey_id)` 或卸载时 `unregister_hotkeys_by_mod(mod_id)` 回收。
- 宿主在 `Hook_WndProc` 收到 `WM_KEYDOWN`（忽略按键连发 `lParam & (1 << 30)`）且 MOD 面板关闭（`!g_panel_open`）时统一分发。

---

### M3：跨插件服务名独占（Host API）

- `Host_RegisterService` 强制校验服务名（大小写不敏感）的 `owner_mod_id`。
- 若不同 MOD 尝试注册同名服务，直接拒绝并记录 `[SVC_CONFLICT]`。

---

## 5. 低优先级防护（Low）

### L1：`core_ui` HUD 图层 `z_order` 确定性排序与碰撞诊断

- `plugins/core_ui/plugin.cpp` 在渲染 HUD 图层时使用 `std::stable_sort`，按 `(z_order ASC, mod_id ASC)` 保证跨会话渲染顺序确定。
- 在 `Svc_RegisterHudLayer` 中，若新注册的图层与其它 MOD 已注册图层拥有相同的 `z_order`，输出 `[HUD_ZORDER_COLLISION]` 诊断日志，提示开发者调整层级。

---

## 6. 冲突日志代码速查表

所有冲突诊断均输出至 `YsX PN Mod\logs\chs_mod.log`：

| 日志代码 | 模块 | 级别 | 触发条件与处理方式 |
| --- | --- | --- | --- |
| `PATCH_CONFLICT` | `mod_manager` | 拒绝 | 两个 MOD 声明了重叠的内存补丁地址区间 |
| `HOTKEY_CONFLICT` | `mod_manager` | 拒绝 | 申请宿主保留键 `VK_F8`，或与其它 MOD 绑定相同 `(vk, modifiers)` |
| `SVC_CONFLICT` | `mod_manager` | 拒绝 | 两个 MOD 注册了相同的服务名 |
| `CONFIG_ERROR` | `core_world` | 拒绝 | `world_patch.ini` 中手动填写了 `event_id` / `area_id` 或缺少必填字段 |
| `STABLE_ID_CONFLICT` | `core_world` | 拒绝 | `world_id_registry.ini` 中持久化的稳定 ID 已被占用，拒绝静默改号 |
| `MAP_NAME_CONFLICT` | `core_world` | 拒绝 | 两个 MOD 声明了相同的 `map_name` 或 `minimap_name` |
| `SCPP_FUNC_CONFLICT` | `core_world` | 拒绝 | 两个 MOD 向同一脚本注入了相同函数哈希（`nhash`） |
| `SCENE_ACTOR_CONFLICT` | `core_world` | 拒绝 | 两个 MOD 在同一场景中追加了同名 Actor |
| `SCENE_DISABLE_CONFLICT` | `core_world` | 告警 | 多个 MOD 在同一场景禁用了同一原版 Actor（允许继续合并） |
| `HUD_ZORDER_COLLISION` | `core_ui` | 提示 | 两个 MOD 注册了相同 `z_order` 的 HUD 图层（按 `mod_id` 顺序稳定渲染） |

---

## 7. 后续规划：人物 / 怪物独立 SDK（`core_chara`）

角色与怪物类 MOD 涉及模型编号（如 `c9010`）、`chr_id` 槽位、动画/语音资产映射及战斗参数表，数据结构与世界脚本/场景不同。该部分将在后续独立抽取为 `core_chara` SDK，同样遵循「纯 Core 自动分配 + 符号名引用 + 跨 MOD 冲突检测」原则。
