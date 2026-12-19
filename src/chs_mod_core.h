#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace chs_mod {

// 独立第 8 项枚举（保留官方预留的 4=Italian 空槽位不占用）
constexpr int kLangEnumChinese = 7;
constexpr const char* kLangNameChinese = "Chinese";
constexpr const char* kLogPath = "YsX PN Mod\\logs\\chs_mod.log";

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

// 运行时扩展语言枚举表（0..6 原样保留 + 新增 7="Chinese"）
struct LangEnumEntry {
    int32_t value;
    int32_t pad;
    const char* name;
};

// 统一获取游戏 exe 所在目录（带末尾反斜杠，缓存）
std::string GetExeDir();

// 通用 PE IAT Hook 工具（支持 OriginalFirstThunk 回退）
bool PatchIatEntry(void* module_handle, const char* target_dll, const char* func_name,
                   void* hook_fn, void** out_orig);

// 初始化所有 AOB Hooks（任一特征码失败仅跳过对应模块，不崩溃）
bool InstallLanguageHooks();

// 安装只读 CreateFileW/A + UCRT stdio 文件打开监听
bool InstallVfsLogger();
void ReportVfsStatus();

// MOD 管理器（YsX PN Mod\mods\<id>\ + YsX PN Mod\mods.cfg + DX11 悬浮界面）
void InitModManager();
void ShutdownModManager();
bool IsModEnabled(const char* mod_id);
bool ResolveChsAssetPath(const char* exe_dir, const char* rel_subpath, char* out_rel_path, size_t out_cap);
bool ResolveModOverridePath(const char* exe_dir, const char* norm_rel_path, char* out_rel_path, size_t out_cap);
void StartModOverlay();

} // namespace chs_mod
