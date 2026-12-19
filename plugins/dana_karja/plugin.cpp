#include "chs_mod_plugin.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

using FindNodeFn = void* (__fastcall*)(void* root_node, const char* name);

constexpr float kAxeShiftX = 0.055f;
constexpr float kAxeShiftY = 0.020f;
constexpr float kAxeShiftZ = 0.000f;

const YsXModHostAPI* g_api = nullptr;
FindNodeFn g_find_node = nullptr;
std::atomic<uint32_t> g_dana_enabled{0};
std::atomic<bool> g_attach_hook_ok{false};
std::atomic<bool> g_sync_hook_ok{false};
std::atomic<uint32_t> g_sync_hit_logs{0};

struct AttachPairAtomic {
    std::atomic<uintptr_t> parent_node{0};
    std::atomic<uintptr_t> child_model{0};
};

constexpr size_t kMaxPairs = 64;
std::mutex g_state_mtx;
AttachPairAtomic g_karja_pairs[kMaxPairs]{};
std::atomic<size_t> g_karja_pair_count{0};
size_t g_karja_pair_cursor = 0;
std::unordered_set<uintptr_t> g_seen_rh_log;

bool FileExists(const std::string& path) {
    DWORD attr = GetFileAttributesA(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

void CheckOverrideAssets(const YsXModHostAPI* api) {
    if (!api || !api->mod_dir || !api->log_info || !api->log_warn) return;
    const std::string base = std::string(api->mod_dir) + "override\\";
    const char* kRequired[] = {
        "asset\\common\\model\\c0010.mdl",
        "asset\\common\\model\\c0011.mdl",
        "asset\\common\\model\\c0012.mdl",
        "asset\\common\\model\\c0013.mdl",
        "asset\\dx11\\image\\dana_p0050.dds",
        "asset\\dx11\\image\\dana_p0052.dds",
        "asset\\dx11\\image\\dana_p0052n.dds",
        "asset\\dx11\\image\\dana_p0053.dds",
        "asset\\dx11\\image\\dana_p0055.dds",
    };

    int ok_cnt = 0;
    const int total = static_cast<int>(sizeof(kRequired) / sizeof(kRequired[0]));
    for (const char* rel : kRequired) {
        if (FileExists(base + rel)) {
            ++ok_cnt;
        } else {
            std::string msg = std::string("Missing override asset: ") + rel;
            api->log_warn("DANA", "MISSING_ASSET", msg.c_str());
        }
    }

    char summary[160]{};
    std::snprintf(summary, sizeof(summary),
                  "dana_karja assets=%d/%d (enabled=%u)", ok_cnt, total, g_dana_enabled.load());
    api->log_info("DANA", "ASSETS", summary);
}

bool IsReadableRange(const void* ptr, size_t len) {
    if (!ptr) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(ptr, &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT) return false;
    const DWORD prot = mbi.Protect & 0xFF;
    if (prot == PAGE_NOACCESS || prot == PAGE_EXECUTE) return false;
    const uintptr_t start = reinterpret_cast<uintptr_t>(ptr);
    const uintptr_t end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return (start + len) <= end;
}

void RecordKarjaPair(uintptr_t parent_node, uintptr_t child_model) {
    std::lock_guard<std::mutex> lk(g_state_mtx);
    const size_t count = g_karja_pair_count.load(std::memory_order_relaxed);
    for (size_t i = 0; i < count; ++i) {
        if (g_karja_pairs[i].parent_node.load(std::memory_order_relaxed) == parent_node &&
            g_karja_pairs[i].child_model.load(std::memory_order_relaxed) == child_model) {
            return;
        }
    }
    if (count < kMaxPairs) {
        g_karja_pairs[count].parent_node.store(parent_node, std::memory_order_relaxed);
        g_karja_pairs[count].child_model.store(child_model, std::memory_order_relaxed);
        g_karja_pair_count.store(count + 1, std::memory_order_release);
    } else {
        g_karja_pairs[g_karja_pair_cursor].parent_node.store(parent_node, std::memory_order_release);
        g_karja_pairs[g_karja_pair_cursor].child_model.store(child_model, std::memory_order_release);
        g_karja_pair_cursor = (g_karja_pair_cursor + 1) % kMaxPairs;
    }
}

bool IsKarjaPair(uintptr_t parent_node, uintptr_t child_model) {
    const size_t count = g_karja_pair_count.load(std::memory_order_acquire);
    if (count == 0) return false;
    for (size_t i = 0; i < count; ++i) {
        if (g_karja_pairs[i].parent_node.load(std::memory_order_relaxed) == parent_node &&
            g_karja_pairs[i].child_model.load(std::memory_order_relaxed) == child_model) {
            return true;
        }
    }
    return false;
}

thread_local const char* g_tls_parent_node_name = nullptr;

void ExtractAsciiName(const void* ptr, char* out_buf, size_t out_sz) {
    out_buf[0] = '\0';
    if (!ptr || out_sz < 2 || !IsReadableRange(ptr, 32)) return;
    const char* s = reinterpret_cast<const char*>(ptr);
    size_t i = 0;
    for (; i < out_sz - 1; ++i) {
        char c = s[i];
        if (c == '\0') break;
        out_buf[i] = (c >= 32 && c <= 126) ? c : '?';
    }
    out_buf[i] = '\0';
}

// Called from trampoline at AttachChildModel+0x52 (0x074B212), right before call FindNode
extern "C" void __cdecl Dana_OnBeforeFindNode(const char* parent_node_name, void* parent_scene,
                                              void* child_model, const char* child_node_name) {
    g_tls_parent_node_name = parent_node_name;
    (void)parent_scene;
    (void)child_model;
    (void)child_node_name;
}

// Called from trampoline at AttachChildModel+0x5D (0x074B21D), right after call FindNode
// Identifies Karja/Dana RightHand_Point attachments ONLY (never writes to scene node memory).
extern "C" void __cdecl Dana_OnAttachNodeResolved(void* parent_node, void* parent_scene,
                                                  void* child_model, const char* child_node_name) {
    const char* parent_node_name = g_tls_parent_node_name;
    g_tls_parent_node_name = nullptr;
    (void)child_node_name;

    if (!parent_node || !parent_scene || !child_model || !g_find_node) return;
    if (!IsReadableRange(parent_scene, 0x50)) return;

    char pname[48]{};
    ExtractAsciiName(parent_node_name, pname, sizeof(pname));
    if (std::strcmp(pname, "RightHand_Point") != 0) return;

    void* root_node = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(parent_scene) + 0x48);
    if (!root_node || !IsReadableRange(root_node, 0x40)) return;

    // Karja/Dana: has "Null_BeltD01_Point_Scale", no "Null_Saya_Sword_Anm"
    // Adol:       has "Null_Saya_Sword_Anm",      no "Null_BeltD01_Point_Scale"
    const bool has_belt = (g_find_node(root_node, "Null_BeltD01_Point_Scale") != nullptr);
    const bool has_saya = (g_find_node(root_node, "Null_Saya_Sword_Anm") != nullptr);
    const bool is_karja_dana = (has_belt && !has_saya);

    if (is_karja_dana) {
        RecordKarjaPair(reinterpret_cast<uintptr_t>(parent_node),
                        reinterpret_cast<uintptr_t>(child_model));
    }

    bool should_log = false;
    {
        std::lock_guard<std::mutex> lk(g_state_mtx);
        if (g_seen_rh_log.size() < 48 &&
            g_seen_rh_log.insert(reinterpret_cast<uintptr_t>(parent_node)).second) {
            should_log = true;
        }
    }
    if (should_log && g_api && g_api->log_info) {
        const char* role = is_karja_dana ? "KARJA_DANA" : (has_saya ? "ADOL" : "OTHER");
        char msg[220]{};
        std::snprintf(msg, sizeof(msg),
                      "role=%s belt=%d saya=%d pnode=%p child=%p tracked=%d",
                      role, has_belt ? 1 : 0, has_saya ? 1 : 0,
                      parent_node, child_model, is_karja_dana ? 1 : 0);
        g_api->log_info("DANA", "RH_ID", msg);
    }
}

// Called every frame from SyncOneAttachment (0x074B891) right after loading parent_node->M_world
// into stack matrix [rbp+0x30..0x6F]. Modifies ONLY the stack matrix copy — zero heap mutation!
// rcx = Attachment* att (rdi), rdx = float* stack_mat (rbp + 0x30)
extern "C" void __cdecl Dana_OnSyncWorldMatrix(void* att, float* stack_mat) {
    if (!g_dana_enabled.load(std::memory_order_relaxed)) return;
    if (!att || !stack_mat) return;
    if (g_karja_pair_count.load(std::memory_order_acquire) == 0) return;

    const uintptr_t child_model = *reinterpret_cast<const uintptr_t*>(reinterpret_cast<const uint8_t*>(att) + 0x00);
    const uintptr_t parent_node = *reinterpret_cast<const uintptr_t*>(reinterpret_cast<const uint8_t*>(att) + 0x10);
    if (!IsKarjaPair(parent_node, child_model)) return;

    // Row-major 4x4: row0=X basis [0..2], row1=Y basis [4..6], row2=Z basis [8..10], pos=[12..14]
    const float bx = stack_mat[12];
    const float by = stack_mat[13];
    const float bz = stack_mat[14];
    stack_mat[12] += stack_mat[0] * kAxeShiftX + stack_mat[4] * kAxeShiftY + stack_mat[8]  * kAxeShiftZ;
    stack_mat[13] += stack_mat[1] * kAxeShiftX + stack_mat[5] * kAxeShiftY + stack_mat[9]  * kAxeShiftZ;
    stack_mat[14] += stack_mat[2] * kAxeShiftX + stack_mat[6] * kAxeShiftY + stack_mat[10] * kAxeShiftZ;

    const uint32_t cnt = g_sync_hit_logs.fetch_add(1, std::memory_order_relaxed);
    if (cnt < 8 && g_api && g_api->log_info) {
        char msg[240]{};
        std::snprintf(msg, sizeof(msg),
                      "pnode=%p child=%p wpos=(%.4f,%.4f,%.4f)->(%.4f,%.4f,%.4f)",
                      reinterpret_cast<void*>(parent_node),
                      reinterpret_cast<void*>(child_model),
                      bx, by, bz, stack_mat[12], stack_mat[13], stack_mat[14]);
        g_api->log_info("DANA", "SYNC_HIT", msg);
    }
}

bool Install6ByteDynamicStub(const YsXModHostAPI* api, uintptr_t hook_addr,
                             const uint8_t expected[6], void* callback_fn,
                             bool rcx_from_rax, bool rcx_from_r8, const char* tag) {
    if (std::memcmp(reinterpret_cast<const void*>(hook_addr), expected, 6) != 0) {
        if (api->log_warn) api->log_warn("DANA", tag, "Unexpected bytes at hook site.");
        return false;
    }
    uint8_t* stub = static_cast<uint8_t*>(api->alloc_near_exec(hook_addr, 4096));
    if (!stub) {
        if (api->log_warn) api->log_warn("DANA", tag, "Could not allocate near RWX trampoline.");
        return false;
    }
    const int64_t rel = static_cast<int64_t>(reinterpret_cast<uintptr_t>(stub)) -
                        static_cast<int64_t>(hook_addr + 5);
    if (rel < INT32_MIN || rel > INT32_MAX) {
        if (api->log_warn) api->log_warn("DANA", tag, "Trampoline rel32 out of range.");
        return false;
    }

    std::vector<uint8_t> code;
    auto emit = [&](std::initializer_list<uint8_t> bytes) { code.insert(code.end(), bytes); };
    auto emit_u64 = [&](uint64_t v) {
        for (int i = 0; i < 8; ++i) code.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    };

    emit({0x9C});                                           // pushfq
    emit({0x50, 0x51, 0x52});                               // push rax, rcx, rdx
    emit({0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53}); // push r8, r9, r10, r11
    emit({0x55});                                           // push rbp
    emit({0x48, 0x89, 0xE5});                               // mov rbp, rsp
    emit({0x48, 0x83, 0xE4, 0xF0});                         // and rsp, -16
    emit({0x48, 0x83, 0xEC, 0x20});                         // sub rsp, 0x20
    if (rcx_from_rax) {
        emit({0x48, 0x89, 0xC1});                           // mov rcx, rax
    } else if (rcx_from_r8) {
        emit({0x4C, 0x89, 0xC1});                           // mov rcx, r8
    }
    emit({0x48, 0x89, 0xFA});                               // mov rdx, rdi
    emit({0x49, 0x89, 0xF0});                               // mov r8, rsi
    emit({0x49, 0x89, 0xD9});                               // mov r9, rbx
    emit({0x48, 0xB8});
    emit_u64(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(callback_fn)));
    emit({0xFF, 0xD0});                                     // call rax
    emit({0x48, 0x89, 0xEC});                               // mov rsp, rbp
    emit({0x5D});                                           // pop rbp
    emit({0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58}); // pop r11, r10, r9, r8
    emit({0x5A, 0x59, 0x58});                               // pop rdx, rcx, rax
    emit({0x9D});                                           // popfq

    for (int i = 0; i < 6; ++i) code.push_back(expected[i]);
    emit({0xFF, 0x25, 0x00, 0x00, 0x00, 0x00});             // jmp qword ptr [rip+0]
    emit_u64(static_cast<uint64_t>(hook_addr + 6));

    std::memcpy(stub, code.data(), code.size());
    FlushInstructionCache(GetCurrentProcess(), stub, code.size());

    DWORD old_prot = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(hook_addr), 6, PAGE_EXECUTE_READWRITE, &old_prot)) {
        if (api->log_warn) api->log_warn("DANA", tag, "VirtualProtect failed.");
        return false;
    }
    uint8_t patch[6] = {0xE9, 0, 0, 0, 0, 0x90};
    const int32_t rel32 = static_cast<int32_t>(rel);
    std::memcpy(patch + 1, &rel32, 4);
    std::memcpy(reinterpret_cast<void*>(hook_addr), patch, sizeof(patch));
    DWORD dummy = 0;
    VirtualProtect(reinterpret_cast<void*>(hook_addr), 6, old_prot, &dummy);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(hook_addr), 6);
    return true;
}

bool InstallSyncMatrixHook(const YsXModHostAPI* api) {
    if (g_sync_hook_ok.load()) return true;
    // Inside SyncOneAttachment (0x074B7A0):
    //   +0  (0x074B873): 0F 10 41 78           movups xmm0, [rcx+0x78]
    //   +4  (0x074B877): 0F 29 45 30           movaps [rbp+0x30], xmm0
    //   +8  (0x074B87B): 0F 10 89 88 00 00 00  movups xmm1, [rcx+0x88]
    //   +15 (0x074B882): 0F 29 4D 40           movaps [rbp+0x40], xmm1
    //   +19 (0x074B886): 0F 10 81 98 00 00 00  movups xmm0, [rcx+0x98]
    //   +26 (0x074B88D): 0F 29 45 50           movaps [rbp+0x50], xmm0
    //   +30 (0x074B891): 0F 10 89 A8 00 00 00  movups xmm1, [rcx+0xA8]
    //   +37 (0x074B898): 0F 29 4D 60           movaps [rbp+0x60], xmm1
    //   +41 (0x074B89C): 48 85 D2 74 ??        test rdx, rdx; je ...
    const char* kSyncPat =
        "0F 10 41 78 0F 29 45 30 0F 10 89 88 00 00 00 0F 29 4D 40 "
        "0F 10 81 98 00 00 00 0F 29 45 50 0F 10 89 A8 00 00 00 0F 29 4D 60 48 85 D2 74";
    size_t match_count = 0;
    const uintptr_t base = api->scan_text("Dana_SyncOneAttachment", kSyncPat, &match_count);
    if (!base || match_count != 1) {
        if (api->log_warn) api->log_warn("DANA", "SYNC_AOB_SKIP", "SyncOneAttachment pattern not unique or not found.");
        return false;
    }

    const uintptr_t hook_addr = base + 30;
    const uint8_t expected[11] = {
        0x0F, 0x10, 0x89, 0xA8, 0x00, 0x00, 0x00, // movups xmm1, [rcx+0xA8]
        0x0F, 0x29, 0x4D, 0x60                    // movaps [rbp+0x60], xmm1
    };
    if (std::memcmp(reinterpret_cast<const void*>(hook_addr), expected, sizeof(expected)) != 0) {
        if (api->log_warn) api->log_warn("DANA", "SYNC_HOOK", "Unexpected bytes at SyncOneAttachment hook site.");
        return false;
    }

    uint8_t* stub = static_cast<uint8_t*>(api->alloc_near_exec(hook_addr, 4096));
    if (!stub) {
        if (api->log_warn) api->log_warn("DANA", "SYNC_HOOK", "Could not allocate near RWX trampoline.");
        return false;
    }
    const int64_t rel = static_cast<int64_t>(reinterpret_cast<uintptr_t>(stub)) -
                        static_cast<int64_t>(hook_addr + 5);
    if (rel < INT32_MIN || rel > INT32_MAX) {
        if (api->log_warn) api->log_warn("DANA", "SYNC_HOOK", "Trampoline rel32 out of range.");
        return false;
    }

    std::vector<uint8_t> code;
    auto emit = [&](std::initializer_list<uint8_t> bytes) { code.insert(code.end(), bytes); };
    auto emit_u64 = [&](uint64_t v) {
        for (int i = 0; i < 8; ++i) code.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    };

    // Execute original 11 bytes first so [rbp+0x30..0x6F] holds the complete 4x4 matrix
    for (size_t i = 0; i < sizeof(expected); ++i) code.push_back(expected[i]);

    // Save flags + volatile GPRs + r12 (use r12 to preserve original rsp across alignment)
    emit({0x9C});                                           // pushfq
    emit({0x50, 0x51, 0x52});                               // push rax, rcx, rdx
    emit({0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53}); // push r8, r9, r10, r11
    emit({0x41, 0x54});                                     // push r12
    emit({0x49, 0x89, 0xE4});                               // mov r12, rsp
    emit({0x48, 0x83, 0xE4, 0xF0});                         // and rsp, -16
    emit({0x48, 0x83, 0xEC, 0x40});                         // sub rsp, 0x40 (0x20 shadow + xmm0/xmm1)
    emit({0xF3, 0x0F, 0x7F, 0x44, 0x24, 0x20});             // movdqu [rsp+0x20], xmm0
    emit({0xF3, 0x0F, 0x7F, 0x4C, 0x24, 0x30});             // movdqu [rsp+0x30], xmm1
    emit({0x48, 0x89, 0xF9});                               // mov rcx, rdi (Attachment* att)
    emit({0x48, 0x8D, 0x55, 0x30});                         // lea rdx, [rbp+0x30] (float* stack_mat)
    emit({0x48, 0xB8});
    emit_u64(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&Dana_OnSyncWorldMatrix)));
    emit({0xFF, 0xD0});                                     // call rax
    emit({0xF3, 0x0F, 0x6F, 0x4C, 0x24, 0x30});             // movdqu xmm1, [rsp+0x30]
    emit({0xF3, 0x0F, 0x6F, 0x44, 0x24, 0x20});             // movdqu xmm0, [rsp+0x20]
    emit({0x4C, 0x89, 0xE4});                               // mov rsp, r12
    emit({0x41, 0x5C});                                     // pop r12
    emit({0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58}); // pop r11, r10, r9, r8
    emit({0x5A, 0x59, 0x58});                               // pop rdx, rcx, rax
    emit({0x9D});                                           // popfq

    emit({0xFF, 0x25, 0x00, 0x00, 0x00, 0x00});             // jmp qword ptr [rip+0]
    emit_u64(static_cast<uint64_t>(hook_addr + sizeof(expected)));

    std::memcpy(stub, code.data(), code.size());
    FlushInstructionCache(GetCurrentProcess(), stub, code.size());

    DWORD old_prot = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(hook_addr), sizeof(expected), PAGE_EXECUTE_READWRITE, &old_prot)) {
        if (api->log_warn) api->log_warn("DANA", "SYNC_HOOK", "VirtualProtect failed.");
        return false;
    }
    uint8_t patch[11] = {0xE9, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
    const int32_t rel32 = static_cast<int32_t>(rel);
    std::memcpy(patch + 1, &rel32, 4);
    std::memcpy(reinterpret_cast<void*>(hook_addr), patch, sizeof(patch));
    DWORD dummy = 0;
    VirtualProtect(reinterpret_cast<void*>(hook_addr), sizeof(expected), old_prot, &dummy);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(hook_addr), sizeof(expected));

    g_sync_hook_ok.store(true);
    if (api->log_info) {
        char msg[160]{};
        std::snprintf(msg, sizeof(msg),
                      "Installed SyncOneAttachment stack-matrix hook @ 0x%llX (shift=%.3f,%.3f,%.3f)",
                      static_cast<unsigned long long>(hook_addr),
                      kAxeShiftX, kAxeShiftY, kAxeShiftZ);
        api->log_info("DANA", "SYNC_HOOK_OK", msg);
    }
    return true;
}

bool InstallHooks(const YsXModHostAPI* api) {
    if (!api || !api->scan_text || !api->alloc_near_exec) return false;

    if (!g_attach_hook_ok.load()) {
        const char* kPat = "49 8B D0 48 8B CD E8 ? ? ? ? 48 8B E8 48 85 ED 0F 84 ? ? ? ? 80 3B 00 4C 8B 76 48";
        size_t match_count = 0;
        const uintptr_t base_addr = api->scan_text("Dana_AttachResolve", kPat, &match_count);
        if (!base_addr || match_count != 1) {
            if (api->log_warn) api->log_warn("DANA", "PROBE_AOB_SKIP", "AttachResolve pattern not unique or not found.");
            return false;
        }

        int32_t fn_rel = 0;
        std::memcpy(&fn_rel, reinterpret_cast<const void*>(base_addr + 7), 4);
        const uintptr_t fn_addr = base_addr + 11 + static_cast<int64_t>(fn_rel);
        g_find_node = reinterpret_cast<FindNodeFn>(fn_addr);

        const uint8_t exp_before[6] = {0x49, 0x8B, 0xD0, 0x48, 0x8B, 0xCD};
        const uint8_t exp_after[6]  = {0x48, 0x8B, 0xE8, 0x48, 0x85, 0xED};
        const bool ok1 = Install6ByteDynamicStub(api, base_addr, exp_before,
                                                 reinterpret_cast<void*>(&Dana_OnBeforeFindNode),
                                                 false, true, "PROBE_BEFORE");
        const bool ok2 = Install6ByteDynamicStub(api, base_addr + 11, exp_after,
                                                 reinterpret_cast<void*>(&Dana_OnAttachNodeResolved),
                                                 true, false, "PROBE_AFTER");
        if (ok1 && ok2) {
            g_attach_hook_ok.store(true);
            if (api->log_info) {
                char msg[160]{};
                std::snprintf(msg, sizeof(msg),
                              "AttachResolve ID hooks @ 0x%llX & 0x%llX, FindNode @ 0x%llX",
                              static_cast<unsigned long long>(base_addr),
                              static_cast<unsigned long long>(base_addr + 11),
                              static_cast<unsigned long long>(fn_addr));
                api->log_info("DANA", "ATTACH_HOOK_OK", msg);
            }
        }
    }

    return InstallSyncMatrixHook(api);
}

} // namespace

extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api) {
    if (!api || api->struct_size < sizeof(YsXModHostAPI) || api->api_version != YSX_MOD_PLUGIN_API_VERSION) {
        return 0;
    }
    g_api = api;
    g_dana_enabled.store(api->initial_enabled ? 1u : 0u);
    CheckOverrideAssets(api);
    InstallHooks(api);
    return 1;
}

extern "C" __declspec(dllexport) void YsXMod_OnToggle(int enabled) {
    const bool en = (enabled != 0);
    g_dana_enabled.store(en ? 1u : 0u);
    if (g_api && g_api->log_info) {
        char msg[96]{};
        std::snprintf(msg, sizeof(msg), "enabled=%d (live stack-matrix hook)", en ? 1 : 0);
        g_api->log_info("DANA", "TOGGLE", msg);
    }
}

extern "C" __declspec(dllexport) void YsXMod_Shutdown(void) {
    g_dana_enabled.store(0u);
    g_api = nullptr;
}
