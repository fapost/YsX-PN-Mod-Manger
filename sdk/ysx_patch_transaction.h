#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace ysx_patch {

// Safe committed-page readability check (explicitly excludes PAGE_GUARD & PAGE_NOACCESS).
inline bool IsReadable(const void* ptr, size_t len) {
    if (!ptr || len == 0) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(ptr, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    const DWORD p = mbi.Protect & 0xFFu;
    const bool ok = (p == PAGE_READONLY || p == PAGE_READWRITE ||
                     p == PAGE_EXECUTE_READ || p == PAGE_EXECUTE_READWRITE ||
                     p == PAGE_WRITECOPY || p == PAGE_EXECUTE_WRITECOPY);
    if (!ok) return false;
    const auto start = reinterpret_cast<uintptr_t>(ptr);
    const auto region_end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return start + len <= region_end;
}

// Tighten an allocated trampoline page from RWX down to RX and flush instruction cache.
inline bool TightenExecPage(void* addr, size_t size) {
    if (!addr || size == 0) return false;
    FlushInstructionCache(GetCurrentProcess(), addr, size);
    DWORD old_prot = 0;
    return VirtualProtect(addr, size, PAGE_EXECUTE_READ, &old_prot) != FALSE;
}

// Lightweight atomic .text patch transaction: stages edits, applies all-or-nothing, rolls back on failure.
class PatchTransaction {
public:
    struct Record {
        std::string name;
        uintptr_t addr = 0;
        std::vector<uint8_t> old_bytes;
        std::vector<uint8_t> new_bytes;
        bool applied = false;
    };

    void Begin() {
        records_.clear();
        committed_ = false;
    }

    bool StageBytes(const char* name, uintptr_t addr, const uint8_t* bytes, size_t len) {
        if (!addr || !bytes || len == 0) return false;
        Record r{};
        r.name = name ? name : "";
        r.addr = addr;
        r.old_bytes.resize(len);
        r.new_bytes.assign(bytes, bytes + len);
        std::memcpy(r.old_bytes.data(), reinterpret_cast<const void*>(addr), len);
        records_.push_back(std::move(r));
        return true;
    }

    bool StageDisp32(const char* name, uintptr_t disp_addr, uintptr_t next_rip, uintptr_t target) {
        const int64_t delta = static_cast<int64_t>(target) - static_cast<int64_t>(next_rip);
        if (delta < INT32_MIN || delta > INT32_MAX) return false;
        const int32_t disp = static_cast<int32_t>(delta);
        return StageBytes(name, disp_addr, reinterpret_cast<const uint8_t*>(&disp), sizeof(disp));
    }

    bool ApplyAll() {
        if (committed_) return true;
        for (size_t i = 0; i < records_.size(); ++i) {
            if (!WriteRaw(records_[i].addr, records_[i].new_bytes.data(), records_[i].new_bytes.size())) {
                RollbackCount(i);
                return false;
            }
            records_[i].applied = true;
        }
        committed_ = true;
        return true;
    }

    void Rollback() {
        RollbackCount(records_.size());
        committed_ = false;
    }

    size_t Count() const { return records_.size(); }

private:
    static bool WriteRaw(uintptr_t addr, const uint8_t* data, size_t len) {
        DWORD old_prot = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(addr), len, PAGE_EXECUTE_READWRITE, &old_prot)) {
            return false;
        }
        std::memcpy(reinterpret_cast<void*>(addr), data, len);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<const void*>(addr), len);
        DWORD dummy = 0;
        VirtualProtect(reinterpret_cast<void*>(addr), len, old_prot, &dummy);
        return true;
    }

    void RollbackCount(size_t n) {
        for (size_t i = n; i > 0; --i) {
            auto& r = records_[i - 1];
            if (r.applied) {
                WriteRaw(r.addr, r.old_bytes.data(), r.old_bytes.size());
                r.applied = false;
            }
        }
    }

    std::vector<Record> records_;
    bool committed_ = false;
};

} // namespace ysx_patch
