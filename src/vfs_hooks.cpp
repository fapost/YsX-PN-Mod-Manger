#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "chs_mod_core.h"

#include <windows.h>

#include <atomic>
#include <vector>
#include <sstream>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace chs_mod {

namespace {

bool IsReadable(const void* ptr, size_t len) {
    if (!ptr || len == 0) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(ptr, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    const DWORD p = mbi.Protect & 0xFF;
    const bool ok = (p == PAGE_READONLY || p == PAGE_READWRITE ||
                     p == PAGE_EXECUTE_READ || p == PAGE_EXECUTE_READWRITE ||
                     p == PAGE_WRITECOPY || p == PAGE_EXECUTE_WRITECOPY);
    if (!ok) return false;
    const auto start = reinterpret_cast<uintptr_t>(ptr);
    const auto region_end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return start + len <= region_end;
}

bool PatchDisp32(const char* label, uintptr_t disp_addr, uintptr_t next_rip, uintptr_t target_addr) {
    const int64_t delta = static_cast<int64_t>(target_addr) - static_cast<int64_t>(next_rip);
    if (delta < INT32_MIN || delta > INT32_MAX) {
        LogError("PATCH", "E206", std::string(label) + ": target out of +/-2GB RIP range.");
        return false;
    }
    const auto disp = static_cast<int32_t>(delta);
    DWORD old_prot = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(disp_addr), sizeof(disp), PAGE_EXECUTE_READWRITE, &old_prot)) {
        LogError("PATCH", "E207", std::string(label) + ": VirtualProtect failed.");
        return false;
    }
    std::memcpy(reinterpret_cast<void*>(disp_addr), &disp, sizeof(disp));
    DWORD dummy = 0;
    VirtualProtect(reinterpret_cast<void*>(disp_addr), sizeof(disp), old_prot, &dummy);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(disp_addr), sizeof(disp));
    return true;
}

bool SafeCopyCString(const char* src, char* dst, size_t dst_cap) {
    if (!src || !dst || dst_cap == 0) return false;
    __try {
        size_t len = 0;
        while (len < dst_cap - 1 && src[len] != '\0') {
            dst[len] = src[len];
            ++len;
        }
        dst[len] = '\0';
        return len > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        dst[0] = '\0';
        return false;
    }
}

void SafeWriteWrapperMeta(uint8_t* wrapper, uint64_t fsz, int32_t mode) {
    if (!wrapper) return;
    __try {
        *reinterpret_cast<uint64_t*>(wrapper + 0x10) = fsz;
        *reinterpret_cast<int32_t*>(wrapper + 0x08) = mode;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

using VfsOpenFn = int (*)(void* stream, const char* path, int mode);
using VecResizeFn = void (*)(void* vec, uint64_t new_size);

VfsOpenFn g_orig_vfs_open = nullptr;
VecResizeFn g_vec_resize_fn = nullptr;
std::atomic<int> g_vfs_trace_state{-1}; // -1=uninit, 0=off, 1=on

bool ShouldTraceVfsPath(const char* p) {
    if (!p || !p[0]) return false;
    int st = g_vfs_trace_state.load(std::memory_order_relaxed);
    if (st < 0) {
        const std::wstring w_flag = Utf8ToWide(GetExeDir() + "YsX PN Mod\\enable_vfs_trace");
        const DWORD attr = GetFileAttributesW(w_flag.c_str());
        st = (attr != INVALID_FILE_ATTRIBUTES) ? 1 : 0;
        g_vfs_trace_state.store(st, std::memory_order_relaxed);
    }
    if (st == 0) return false;
    // Filter to scene/script/map/arena/table assets so the trace stays concise and readable.
    return (std::strstr(p, "scene") != nullptr ||
            std::strstr(p, "script") != nullptr ||
            std::strstr(p, "scena") != nullptr ||
            std::strstr(p, "mp_") != nullptr ||
            std::strstr(p, "arena") != nullptr);
}

void WriteVfsTrace(const char* line) {
    if (!line || !line[0]) return;
    const std::wstring w_log = Utf8ToWide(GetExeDir() + "YsX PN Mod\\logs\\vfs_trace.log");
    HANDLE h = CreateFileW(w_log.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(h, line, static_cast<DWORD>(std::strlen(line)), &written, nullptr);
        CloseHandle(h);
    }
}

std::string TraceKey(std::string s) {
    for (auto& c : s) {
        if (c == '/') c = '\\';
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    }
    return s;
}
bool TraceResource(const char* path) {
    static const auto filters = [] {
        std::vector<std::string> list;
        auto ini = Utf8ToWide(GetExeDir()+"YsX PN Mod\\config\\resource_trace.ini");
        if (GetPrivateProfileIntW(L"trace",L"enabled",0,ini.c_str())==1) {
            wchar_t buf[2048]{};
            GetPrivateProfileStringW(L"trace",L"match",L"",buf,2048,ini.c_str());
            std::istringstream in(WideToUtf8(buf));
            std::string token;
            while (std::getline(in,token,',')) if (!token.empty()) list.push_back(TraceKey(token));
        }
        return list;
    }();
    if (filters.empty()) return false;
    auto key=TraceKey(path);
    for (const auto& f : filters) if (key.find(f)!=std::string::npos) return true;
    return false;
}

int HookedVfsOpen(void* stream, const char* path, int mode) {
    char local_path[260]{};
    const bool has_path = SafeCopyCString(path, local_path, sizeof(local_path));
    const bool do_trace = has_path && ShouldTraceVfsPath(local_path);
    const bool detail = has_path && TraceResource(local_path);
    static std::atomic<unsigned long long> seq{0};
    const auto id = detail ? ++seq : 0;
    const char* reason = "NO_ROUTE";
    DWORD error = 0;
    uint64_t bytes = 0;
    auto event = [&](const char* stage, const char* source, const char* target, int result) {
        char line[1400]{};
        std::snprintf(line,sizeof(line),"[%s] tick=%llu id=%llu lang=%d mode=%d path=\"%s\" source=\"%s\" target=\"%s\" bytes=%llu error=%lu ret=%d\r\n",
            stage,GetTickCount64(),id,GetActiveGameLanguage(),mode,local_path,source,target,bytes,error,result);
        WriteVfsTrace(line);
    };
    if (detail) event("REQUEST","","",0);
    if (has_path) {
        char rel_buf[512]{};
        std::string provider;
        if (ResolveUnifiedVfsPath(local_path, mode, rel_buf, sizeof(rel_buf), detail ? &provider : nullptr)) {
            if (detail) event("RESOLVE",provider.c_str(),rel_buf,0);
            reason = "RESIZE_OR_PATH";
            const std::string abs_redir = GetExeDir() + rel_buf;
            const std::wstring w_abs = Utf8ToWide(abs_redir);

            VecResizeFn vec_resize = g_vec_resize_fn;
            if (vec_resize && !w_abs.empty()) {
                reason = "OPEN";
                HANDLE h = CreateFileW(w_abs.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (h != INVALID_HANDLE_VALUE) {
                    reason = "SIZE";
                    LARGE_INTEGER li{};
                    if (GetFileSizeEx(h, &li)) {
                        if (li.QuadPart == 0) {
                            // 0-byte override file acts as a VFS whiteout/mask (e.g. masking scene/*.bin so engine loads *.json)
                            CloseHandle(h);
                            const int wret = g_orig_vfs_open(stream, "__vfs_whiteout_nonexistent__", mode);
                            if (do_trace) {
                                char tbuf[768]{};
                                std::snprintf(tbuf, sizeof(tbuf), "[WHITEOUT] mode=%d path=\"%s\" -> \"%s\" orig_ret=%d\r\n",
                                              mode, local_path, rel_buf, wret);
                                WriteVfsTrace(tbuf);
                            }
                            if (detail) event("MASK",provider.c_str(),rel_buf,wret);
                            return wret;
                        }
                        if (li.QuadPart > 0) {
                            const uint64_t fsz = static_cast<uint64_t>(li.QuadPart);
                            auto* sb = static_cast<uint8_t*>(stream);
                            vec_resize(sb + 0x18, fsz);
                            uint8_t* dst = *reinterpret_cast<uint8_t**>(sb + 0x18);
                            reason = "ALLOC";
                            if (dst) {
                                uint64_t total_read = 0;
                                bool read_ok = true;
                                while (total_read < fsz) {
                                    const uint64_t rem = fsz - total_read;
                                    const DWORD chunk = (rem > 0x40000000ULL) ? 0x40000000U : static_cast<DWORD>(rem);
                                    DWORD got = 0;
                                    BOOL ok = ReadFile(h, dst + total_read, chunk, &got, nullptr);
                                    if (!ok || got == 0) {
                                        reason = ok ? "SHORT_READ" : "READ";
                                        error = ok ? ERROR_HANDLE_EOF : GetLastError();
                                        bytes = total_read;
                                        read_ok = false;
                                        break;
                                    }
                                    total_read += got;
                                }
                                CloseHandle(h);
                                if (read_ok && total_read == fsz) {
                                    uint8_t* wrapper = *reinterpret_cast<uint8_t**>(sb + 0x08);
                                    SafeWriteWrapperMeta(wrapper, fsz, mode);
                                    if (do_trace) {
                                        char tbuf[768]{};
                                        std::snprintf(tbuf, sizeof(tbuf), "[SERVED]   mode=%d path=\"%s\" -> \"%s\" (%llu B)\r\n",
                                                      mode, local_path, rel_buf, static_cast<unsigned long long>(fsz));
                                        WriteVfsTrace(tbuf);
                                    }
                                    if (detail) {
                                        bytes = total_read;
                                        event("READ_OK",provider.c_str(),rel_buf,0);
                                    }
                                    return 0;
                                }
                            } else {
                                CloseHandle(h);
                            }
                        }
                    } else {
                        error = GetLastError();
                        CloseHandle(h);
                    }
                } else error = GetLastError();
            }
            if (detail) event("READ_FAIL",reason,rel_buf,-1);

            char msg[512]{};
            std::snprintf(msg, sizeof(msg), "\"%s\" -> \"%s\" (local read failed, fallback)",
                          local_path, abs_redir.c_str());
            LogWarn("VFS", "REDIR_FALLBACK", msg);
        }
    }
    const int oret = g_orig_vfs_open(stream, path, mode);
    if (detail) event("ORIGINAL",reason,"",oret);
    if (do_trace) {
        char tbuf[512]{};
        std::snprintf(tbuf, sizeof(tbuf), "[ORIG]     mode=%d path=\"%s\" ret=%d\r\n", mode, local_path, oret);
        WriteVfsTrace(tbuf);
    }
    return oret;
}

std::atomic<bool> g_vfs_hook_available{false};

} // namespace

bool IsGenericVfsAvailable() {
    return g_vfs_hook_available.load(std::memory_order_acquire);
}

bool InstallGenericVfsHook() {
    g_vfs_hook_available.store(false, std::memory_order_release);
    AobResult r_vfs_open = ScanTextSection(
        "vfs_open_call_0x7e05e2",
        "48 8B D5 48 8B CB 4C 8B 48 10 48 8D 05 ?? ?? ?? ?? 4C 3B C8 75 07 E8 ?? ?? ?? ?? EB 03 41 FF D1");
    if (r_vfs_open.match_count != 1 || r_vfs_open.address == 0) {
        LogWarn("VFS", "E231", "vfs_open_call_0x7e05e2 not uniquely matched; generic VFS override skipped.");
        return false;
    }
    const uintptr_t call_site = r_vfs_open.address + 22;

    int32_t rel = 0;
    std::memcpy(&rel, reinterpret_cast<const void*>(call_site + 1), 4);
    const uintptr_t open_entry_init = call_site + 5 + rel;
    g_orig_vfs_open = reinterpret_cast<VfsOpenFn>(open_entry_init);

    // Cache FileStream::Open+0xC7 std::vector::resize before patching the entry
    const uintptr_t resize_call_site = open_entry_init + 0xC7;
    if (IsReadable(reinterpret_cast<const void*>(resize_call_site), 5) &&
        *reinterpret_cast<const uint8_t*>(resize_call_site) == 0xE8) {
        int32_t rrel = 0;
        std::memcpy(&rrel, reinterpret_cast<const void*>(resize_call_site + 1), 4);
        g_vec_resize_fn = reinterpret_cast<VecResizeFn>(resize_call_site + 5 + rrel);
    } else {
        LogWarn("VFS", "E231", "vec_resize call site at FileStream::Open+0xC7 mismatch; skipping generic VFS hook.");
        return false;
    }

    const uintptr_t open_entry = reinterpret_cast<uintptr_t>(g_orig_vfs_open);
    const auto* orig_bytes = reinterpret_cast<const uint8_t*>(open_entry);
    const bool can_trampoline = IsReadable(orig_bytes, 5) &&
        orig_bytes[0] == 0x48 && orig_bytes[1] == 0x89 && orig_bytes[2] == 0x5C &&
        orig_bytes[3] == 0x24 && orig_bytes[4] == 0x08;

    if (can_trampoline) {
        uint8_t* tramp = static_cast<uint8_t*>(AllocNearModuleExec(open_entry, 64));
        if (!tramp) return false;

        size_t tp = 0;
        std::memcpy(tramp + tp, orig_bytes, 5); tp += 5;
        tramp[tp++] = 0xFF; tramp[tp++] = 0x25;
        tramp[tp++] = 0x00; tramp[tp++] = 0x00; tramp[tp++] = 0x00; tramp[tp++] = 0x00;
        const uint64_t ret_addr = static_cast<uint64_t>(open_entry + 5);
        std::memcpy(tramp + tp, &ret_addr, 8); tp += 8;

        uint8_t* hook_stub = tramp + 32;
        const uint64_t fn = reinterpret_cast<uint64_t>(&HookedVfsOpen);
        size_t sp = 0;
        hook_stub[sp++] = 0x48; hook_stub[sp++] = 0xB8;
        std::memcpy(hook_stub + sp, &fn, 8); sp += 8;
        hook_stub[sp++] = 0xFF; hook_stub[sp++] = 0xE0;

        DWORD old_p = 0;
        VirtualProtect(tramp, 64, PAGE_EXECUTE_READ, &old_p);
        FlushInstructionCache(GetCurrentProcess(), tramp, 64);

        g_orig_vfs_open = reinterpret_cast<VfsOpenFn>(tramp);

        DWORD entry_prot = 0;
        if (VirtualProtect(reinterpret_cast<void*>(open_entry), 5, PAGE_EXECUTE_READWRITE, &entry_prot)) {
            uint8_t jmp[5]{};
            jmp[0] = 0xE9;
            const int32_t entry_rel = static_cast<int32_t>(
                reinterpret_cast<int64_t>(hook_stub) - static_cast<int64_t>(open_entry + 5));
            std::memcpy(jmp + 1, &entry_rel, 4);
            std::memcpy(reinterpret_cast<void*>(open_entry), jmp, 5);
            DWORD dummy = 0;
            VirtualProtect(reinterpret_cast<void*>(open_entry), 5, entry_prot, &dummy);
            FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(open_entry), 5);
            g_vfs_hook_available.store(true, std::memory_order_release);
            LogInfo("VFS", "VFS_ENTRY_HOOK_ACTIVE",
                    "Hooked FileStream::Open entry trampoline (generic host VFS, Unicode-safe).");
            return true;
        }
        return false;
    }

    uint8_t* stub = static_cast<uint8_t*>(AllocNearModuleExec(call_site, 32));
    if (!stub) return false;
    const uint64_t fn = reinterpret_cast<uint64_t>(&HookedVfsOpen);
    size_t sp = 0;
    stub[sp++] = 0x48; stub[sp++] = 0xB8;
    std::memcpy(stub + sp, &fn, 8); sp += 8;
    stub[sp++] = 0xFF; stub[sp++] = 0xE0;
    DWORD old_p = 0;
    VirtualProtect(stub, 32, PAGE_EXECUTE_READ, &old_p);
    FlushInstructionCache(GetCurrentProcess(), stub, 32);
    if (PatchDisp32("vfs_open_call_0x7e05e2.hook", call_site + 1, call_site + 5, reinterpret_cast<uintptr_t>(stub))) {
        g_vfs_hook_available.store(true, std::memory_order_release);
        LogInfo("VFS", "VFS_CALL_HOOK_ACTIVE", "Hooked vfs_open call site (generic host VFS).");
        return true;
    }
    return false;
}

} // namespace chs_mod
