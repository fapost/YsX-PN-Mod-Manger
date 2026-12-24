#include "ysx_character_service.h"
#include "ysx_mod_plugin.h"
#include "ysx_optional_api.h"
#include "ysx_patch_transaction.h"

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

struct AttachPairAtomic {
    std::atomic<uintptr_t> parent_node{0};
    std::atomic<uintptr_t> child_model{0};
};

constexpr size_t kMaxPairs = 64;
std::mutex g_state_mtx;
AttachPairAtomic g_karja_pairs[kMaxPairs]{};
std::atomic<size_t> g_karja_pair_count{0};
size_t g_karja_pair_cursor = 0;

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

bool FileExists(const std::string& path) {
    const std::wstring wp = Utf8ToWide(path);
    if (wp.empty()) return false;
    DWORD attr = GetFileAttributesW(wp.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool CheckOverrideAssets(const YsXModHostAPI* api) {
    if (!api || !api->mod_dir || !api->log_info || !api->log_warn) return false;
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
    return ok_cnt == total;
}

bool IsReadableRange(const void* ptr, size_t len) {
    return ysx_patch::IsReadable(ptr, len);
}

void RecordKarjaPair(uintptr_t parent_node, uintptr_t child_model) {
    if (parent_node == 0 || child_model == 0) return;
    std::lock_guard<std::mutex> lk(g_state_mtx);
    const size_t count = g_karja_pair_count.load(std::memory_order_relaxed);
    // Sweep ALL stale entries sharing parent_node or child_model, and track the first reusable/empty slot.
    size_t target_slot = kMaxPairs;
    for (size_t i = 0; i < count; ++i) {
        const uintptr_t p = g_karja_pairs[i].parent_node.load(std::memory_order_relaxed);
        const uintptr_t c = g_karja_pairs[i].child_model.load(std::memory_order_relaxed);
        if (p == 0 && c == 0) {
            if (target_slot == kMaxPairs) target_slot = i;
            continue;
        }
        if (p == parent_node || c == child_model) {
            if (target_slot == kMaxPairs) {
                target_slot = i;
            } else {
                g_karja_pairs[i].parent_node.store(0, std::memory_order_release);
                g_karja_pairs[i].child_model.store(0, std::memory_order_release);
            }
        }
    }
    if (target_slot < kMaxPairs) {
        g_karja_pairs[target_slot].parent_node.store(parent_node, std::memory_order_release);
        g_karja_pairs[target_slot].child_model.store(child_model, std::memory_order_release);
        return;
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

void EvictKarjaPair(uintptr_t parent_node, uintptr_t child_model) {
    const size_t count = g_karja_pair_count.load(std::memory_order_acquire);
    if (count == 0) return;
    std::lock_guard<std::mutex> lk(g_state_mtx);
    const size_t cur = g_karja_pair_count.load(std::memory_order_relaxed);
    for (size_t i = 0; i < cur; ++i) {
        const uintptr_t p = g_karja_pairs[i].parent_node.load(std::memory_order_relaxed);
        const uintptr_t c = g_karja_pairs[i].child_model.load(std::memory_order_relaxed);
        if ((parent_node && p == parent_node) || (child_model && c == child_model)) {
            g_karja_pairs[i].parent_node.store(0, std::memory_order_release);
            g_karja_pairs[i].child_model.store(0, std::memory_order_release);
        }
    }
}

bool IsKarjaPair(uintptr_t parent_node, uintptr_t child_model) {
    if (parent_node == 0 || child_model == 0) return false;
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

// Tail-called directly from `call FindNode` at AttachChildModel+0x57 (0x074B217).
// Preserves exact Win64 ABI and leaves the `je +0x0E` target at 0x074B21F untouched.
extern "C" void* __fastcall Dana_WrappedFindNode(void* root_node, const char* parent_node_name,
                                                 void* parent_scene, void* child_model) {
    void* parent_node = g_find_node ? g_find_node(root_node, parent_node_name) : nullptr;
    if (parent_node && parent_node_name && parent_scene && child_model && g_find_node) {
        char pname[48]{};
        ExtractAsciiName(parent_node_name, pname, sizeof(pname));
        if (std::strcmp(pname, "RightHand_Point") == 0 && root_node && IsReadableRange(root_node, 0x40)) {
            // Karja/Dana: has "Null_BeltD01_Point_Scale", no "Null_Saya_Sword_Anm"
            // Adol:       has "Null_Saya_Sword_Anm",      no "Null_BeltD01_Point_Scale"
            const bool has_belt = (g_find_node(root_node, "Null_BeltD01_Point_Scale") != nullptr);
            const bool has_saya = (g_find_node(root_node, "Null_Saya_Sword_Anm") != nullptr);
            if (has_belt && !has_saya) {
                RecordKarjaPair(reinterpret_cast<uintptr_t>(parent_node),
                                reinterpret_cast<uintptr_t>(child_model));
            } else {
                // Non-Karja character reusing a previously freed node/model address -> evict stale cache entry.
                EvictKarjaPair(reinterpret_cast<uintptr_t>(parent_node),
                               reinterpret_cast<uintptr_t>(child_model));
            }
        }
    }
    return parent_node;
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
    stack_mat[12] += stack_mat[0] * kAxeShiftX + stack_mat[4] * kAxeShiftY + stack_mat[8]  * kAxeShiftZ;
    stack_mat[13] += stack_mat[1] * kAxeShiftX + stack_mat[5] * kAxeShiftY + stack_mat[9]  * kAxeShiftZ;
    stack_mat[14] += stack_mat[2] * kAxeShiftX + stack_mat[6] * kAxeShiftY + stack_mat[10] * kAxeShiftZ;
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
    ysx_patch::TightenExecPage(stub, 4096);

    if (YsXCanClaimPatch(api) &&
        !api->claim_code_patch(api->mod_id, hook_addr, sizeof(expected), "dana_karja.SyncOneAttachment")) {
        if (api->log_warn) api->log_warn("DANA", "SYNC_CONFLICT", "SyncOneAttachment range already claimed.");
        return false;
    }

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

        const uintptr_t call_site = base_addr + 6;
        if (*reinterpret_cast<const uint8_t*>(call_site) != 0xE8) {
            if (api->log_warn) api->log_warn("DANA", "PROBE_CALL", "Expected E8 call FindNode at base+6.");
            return false;
        }
        int32_t fn_rel = 0;
        std::memcpy(&fn_rel, reinterpret_cast<const void*>(call_site + 1), 4);
        const uintptr_t fn_addr = call_site + 5 + static_cast<int64_t>(fn_rel);
        g_find_node = reinterpret_cast<FindNodeFn>(fn_addr);

        // Patch ONLY the 4-byte rel32 of `call FindNode` (0x74B217..0x74B21B),
        // keeping the `je +0x0E` branch target at 0x74B21F (test rbp, rbp) 100% intact.
        uint8_t* stub = static_cast<uint8_t*>(api->alloc_near_exec(call_site, 64));
        if (!stub) {
            if (api->log_warn) api->log_warn("DANA", "PROBE_CALL", "Could not allocate near RWX stub.");
            return false;
        }
        const int64_t rel = static_cast<int64_t>(reinterpret_cast<uintptr_t>(stub)) -
                            static_cast<int64_t>(call_site + 5);
        if (rel < INT32_MIN || rel > INT32_MAX) {
            if (api->log_warn) api->log_warn("DANA", "PROBE_CALL", "Call wrapper stub rel32 out of range.");
            return false;
        }

        const uint64_t target_fn = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&Dana_WrappedFindNode));
        size_t sp = 0;
        stub[sp++] = 0x49; stub[sp++] = 0x89; stub[sp++] = 0xF8; // mov r8, rdi (parent_scene)
        stub[sp++] = 0x49; stub[sp++] = 0x89; stub[sp++] = 0xF1; // mov r9, rsi (child_model)
        stub[sp++] = 0x48; stub[sp++] = 0xB8;                    // mov rax, &Dana_WrappedFindNode
        std::memcpy(stub + sp, &target_fn, 8); sp += 8;
        stub[sp++] = 0xFF; stub[sp++] = 0xE0;                    // jmp rax (tail-call)
        DWORD old_sp = 0;
        VirtualProtect(stub, 64, PAGE_EXECUTE_READ, &old_sp);
        FlushInstructionCache(GetCurrentProcess(), stub, sp);

        int32_t orig_rel = 0;
        std::memcpy(&orig_rel, reinterpret_cast<const void*>(call_site + 1), 4);

        if (YsXCanClaimPatch(api) &&
            !api->claim_code_patch(api->mod_id, call_site + 1, 4, "dana_karja.AttachChildModel")) {
            if (api->log_warn) api->log_warn("DANA", "ATTACH_CONFLICT", "AttachChildModel call range already claimed.");
            return false;
        }

        DWORD old_prot = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(call_site + 1), 4, PAGE_EXECUTE_READWRITE, &old_prot)) {
            if (api->log_warn) api->log_warn("DANA", "PROBE_CALL", "VirtualProtect failed on call FindNode.");
            return false;
        }
        const int32_t new_rel = static_cast<int32_t>(rel);
        std::memcpy(reinterpret_cast<void*>(call_site + 1), &new_rel, 4);
        DWORD dummy = 0;
        VirtualProtect(reinterpret_cast<void*>(call_site + 1), 4, old_prot, &dummy);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(call_site + 1), 4);

        g_attach_hook_ok.store(true);
        if (api->log_info) {
            char msg[160]{};
            std::snprintf(msg, sizeof(msg),
                          "Hooked AttachChildModel call FindNode @ 0x%llX -> orig 0x%llX",
                          static_cast<unsigned long long>(call_site),
                          static_cast<unsigned long long>(fn_addr));
            api->log_info("DANA", "ATTACH_HOOK_OK", msg);
        }

        if (!InstallSyncMatrixHook(api)) {
            bool rb_ok = false;
            DWORD rb_prot = 0;
            if (VirtualProtect(reinterpret_cast<void*>(call_site + 1), 4, PAGE_EXECUTE_READWRITE, &rb_prot)) {
                std::memcpy(reinterpret_cast<void*>(call_site + 1), &orig_rel, 4);
                DWORD rb_dummy = 0;
                const BOOL prot_ok = VirtualProtect(reinterpret_cast<void*>(call_site + 1), 4, rb_prot, &rb_dummy);
                const BOOL flush_ok = FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(call_site + 1), 4);
                int32_t verify_rel = 0;
                std::memcpy(&verify_rel, reinterpret_cast<const void*>(call_site + 1), 4);
                rb_ok = (prot_ok && flush_ok && verify_rel == orig_rel);
            }
            g_attach_hook_ok.store(false);
            if (rb_ok) {
                if (api->log_warn) {
                    api->log_warn("DANA", "ATTACH_ROLLBACK_OK", "Rolled back and verified call FindNode patch after SyncMatrixHook failed.");
                }
            } else {
                if (api->log_error) {
                    api->log_error("DANA", "ATTACH_ROLLBACK_FAIL", "Failed to roll back or verify call FindNode patch!", 0);
                }
            }
            return false;
        }
        return true;
    }

    return InstallSyncMatrixHook(api);
}

} // namespace

extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api) {
    if (!api || api->struct_size < offsetof(YsXModHostAPI, register_present_callback) || api->api_version < 1u) {
        return 0;
    }
    g_api = api;
    const bool active_this_session = (api->initial_enabled != 0);
    g_dana_enabled.store(active_this_session ? 1u : 0u);
    if(active_this_session){
        if(api->api_version<11 || !api->get_service)return 0;
        auto core=static_cast<const YsXCharacterServiceV1*>(api->get_service("ysx.character",1,nullptr));
        if(!core || core->size<sizeof(*core))return 0;
        char slot[128]{};
        if(!core->owner("asset/common/model/c0010.mdl",slot,sizeof(slot)) || _stricmp(slot,api->mod_id)){
            g_dana_enabled.store(0);
            api->log_warn("DANA","SLOT_INACTIVE","Costume group unavailable. Attachment adjustments skipped.");
            return 1;
        }
    }
    const bool assets_ok = CheckOverrideAssets(api);
    if (!active_this_session) {
        // 禁用时不安装挂点 Hook，彻底避免禁用状态仍执行挂点识别及热切换不同步
        if (api->log_info) {
            api->log_info("DANA", "INIT_DISABLED", "dana_karja disabled at startup; hooks skipped (requires restart when enabled).");
        }
        return 1;
    }
    auto report_fail = [&](const char* reason) {
        if (api->api_version >= 5u &&
            api->struct_size >= offsetof(YsXModHostAPI, report_status) + sizeof(api->report_status) &&
            api->report_status) {
            api->report_status(api->mod_id, YSX_MOD_STATUS_FAILED, reason);
        }
    };
    if (api->api_version >= 5u &&
        api->struct_size >= offsetof(YsXModHostAPI, host_cap_flags) + sizeof(api->host_cap_flags) &&
        (api->host_cap_flags & YSX_HOST_CAP_VFS) == 0) {
        if (api->log_warn) {
            api->log_warn("DANA", "INIT_FAIL_VFS", "Host VFS capability unavailable; refusing to hook dana_karja.");
        }
        report_fail("VFS不可用");
        return 0;
    }
    if (!assets_ok) {
        if (api->log_warn) {
            api->log_warn("DANA", "INIT_FAIL_ASSETS", "Missing required dana_karja override assets; refusing to hook.");
        }
        report_fail("资源缺失");
        return 0;
    }
    const bool sync_ok = InstallHooks(api);
    if (!g_attach_hook_ok.load() || !sync_ok) {
        if (api->log_warn) {
            api->log_warn("DANA", "INIT_FAIL_HOOK", "dana_karja attachment/sync hooks incomplete.");
        }
        report_fail("Hook失败");
        return 0;
    }
    return 1;
}

extern "C" __declspec(dllexport) void YsXMod_Shutdown(void) {
    g_dana_enabled.store(0u);
    {
        std::lock_guard<std::mutex> lk(g_state_mtx);
        const size_t count = g_karja_pair_count.load(std::memory_order_relaxed);
        for (size_t i = 0; i < count; ++i) {
            g_karja_pairs[i].parent_node.store(0, std::memory_order_release);
            g_karja_pairs[i].child_model.store(0, std::memory_order_release);
        }
        g_karja_pair_count.store(0, std::memory_order_release);
        g_karja_pair_cursor = 0;
    }
    g_api = nullptr;
}
