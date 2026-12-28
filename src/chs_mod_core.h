#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct YsXCustomLanguageDesc;
struct YsXModItemDesc;

namespace chs_mod {

constexpr int kHostVersionMajor = 1;
constexpr int kHostVersionMinor = 9;
constexpr const char* kLogPath = "YsX PN Mod\\logs\\chs_mod.log";

enum class OverlayCapState : int {
    Pending = 0,
    Available = 1,
    Failed = 2
};

// 宿主运行时能力状态（供依赖检查与插件查询；动态字段使用原子访问保证跨线程安全）
struct HostCapabilities {
    bool vfs_available = false;
    std::atomic<int> overlay_state{static_cast<int>(OverlayCapState::Pending)};
    std::atomic<bool> present_available{false};
    bool return_to_title_available = false;
    bool qpc_hook_available = false;
    bool raw_input_hook_available = false;
    bool lang_registry_available = false;

    OverlayCapState GetOverlayState() const {
        return static_cast<OverlayCapState>(overlay_state.load(std::memory_order_acquire));
    }
    void SetOverlayState(OverlayCapState st) {
        overlay_state.store(static_cast<int>(st), std::memory_order_release);
    }
};

// UTF-8 <-> UTF-16 path/string conversion helpers (Unicode-safe across all Windows code pages)
std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& ws);

// 统一日志与错误提醒（静默写日志；关键失败可选弹窗）
void LogInfo(const char* module, const char* code, const std::string& msg);
void LogWarn(const char* module, const char* code, const std::string& msg);
void LogError(const char* module, const char* code, const std::string& msg, bool popup = false);

// 严格唯一特征码扫描：仅在命中次数 == 1 时返回有效地址；0 或 >1 返回 0 并记录告警
struct AobResult {
    uintptr_t address = 0;
    size_t match_count = 0;
};

AobResult ScanTextSection(const char* pattern_name, const char* ida_pattern);
// Shared by the runtime scanner and the file-only compatibility comparison.
AobResult ScanBytes(const uint8_t* data, size_t size, const char* ida_pattern);

// 统一获取游戏 exe 所在目录（UTF-8，带末尾反斜杠，缓存）
std::string GetExeDir();

// 在目标地址 +/-2GB 内分配可执行 RWX 内存（供 rel32 trampoline 使用）
void* AllocNearModuleExec(uintptr_t anchor, size_t size);

// 通用 PE IAT Hook 工具（按 OriginalFirstThunk 解析导入名表；无 OFT 时安全跳过）
bool PatchIatEntry(void* module_handle, const char* target_dll, const char* func_name,
                   void* hook_fn, void** out_orig);

// 通用 VFS 入口挂钩（FileStream::Open trampoline，与任何特定 MOD 解耦）
bool InstallGenericVfsHook();
bool IsGenericVfsAvailable();

// 通用动态语言注册表服务（多语言 MOD 共存，零硬编码枚举值，仅在有自定义语言注册时原子提交补丁）
bool ProbeLanguageRegistry();
bool IsLanguageRegistryAvailable();
int32_t RegisterCustomLanguage(const YsXCustomLanguageDesc* desc);
void RevokeCustomLanguagesForMod(const std::string& mod_id);
bool HasRegisteredCustomLanguages();
bool FinalizeLanguageRegistry(std::vector<std::string>* out_registered_mod_ids = nullptr);
int32_t GetActiveGameLanguage();
int GetActiveGameLanguageProvider(char* out_mod_id, size_t out_cap);


// MOD 管理器（核心 MOD：YsX PN Mod\mods\mod_manager\plugin.dll）
int InitModManager(bool from_main_thread, const char* core_mod_id = nullptr);
void LoadEarlyPluginsOnce();
void ShutdownModManager();

// 统一 VFS 路径解析（按 priority DESC, mod_id ASC 统一仲裁插件 VFS 拦截器与通用 MOD override/ 索引）
bool ResolveUnifiedVfsPath(const char* local_path, int mode, char* out_rel_path, size_t out_cap, std::string* provider = nullptr);

void StartModOverlay();

} // namespace chs_mod
