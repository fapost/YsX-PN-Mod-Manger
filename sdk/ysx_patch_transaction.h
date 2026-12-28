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
    const auto offset = start - reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    return offset < mbi.RegionSize && len <= mbi.RegionSize - offset;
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
        DWORD original_protection = 0;
    };

    bool Begin() {
        if (committed_ || rollback_failed_) return false;
        records_.clear();
        return true;
    }

    bool StageBytes(const char* name, uintptr_t addr, const uint8_t* bytes, size_t len) {
        if (rollback_failed_ || committed_ || !bytes || !IsReadable(reinterpret_cast<const void*>(addr), len)) return false;
        for (const auto& r : records_) {
            if (addr >= r.addr ? addr - r.addr < r.old_bytes.size() : r.addr - addr < len)
                return false;
        }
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
        if (rollback_failed_) return false;
        if (committed_) return true;
        // Reject stale targets before the first write. Recheck each one during commit.
        for (const auto& r : records_) {
            auto p = reinterpret_cast<const void*>(r.addr);
            if (!IsReadable(p,r.old_bytes.size()) || std::memcmp(p,r.old_bytes.data(),r.old_bytes.size())) return false;
        }
        for (size_t i = 0; i < records_.size(); ++i) {
            auto& r = records_[i];
            const void* target = reinterpret_cast<const void*>(r.addr);
            if (!IsReadable(target, r.old_bytes.size()) ||
                std::memcmp(target, r.old_bytes.data(), r.old_bytes.size()) != 0 ||
                !WriteRaw(r, r.new_bytes.data())) {
                RollbackCount(i+1);
                return false;
            }
        }
        committed_ = true;
        return true;
    }

    bool Rollback() {
        RollbackCount(records_.size());
        committed_ = false;
        return !rollback_failed_;
    }
    bool RollbackFailed() const { return rollback_failed_; }

    size_t Count() const { return records_.size(); }

private:
    static bool WriteRaw(Record& r, const uint8_t* data) {
        const auto addr = r.addr;
        const auto len = r.old_bytes.size();
        DWORD old_prot = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(addr), len, PAGE_EXECUTE_READWRITE, &old_prot)) {
            return false;
        }
        if (!r.applied) r.original_protection = old_prot;
        r.applied = true;
        std::memcpy(reinterpret_cast<void*>(addr), data, len);
        const bool flushed = FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<const void*>(addr), len)!=FALSE;
        DWORD dummy = 0;
        const bool restored = VirtualProtect(reinterpret_cast<void*>(addr), len, r.original_protection, &dummy)!=FALSE;
        return restored && flushed && !std::memcmp(reinterpret_cast<const void*>(addr),data,len);
    }

    void RollbackCount(size_t n) {
        rollback_failed_ = false;
        for (size_t i = n; i > 0; --i) {
            auto& r = records_[i - 1];
            if (r.applied) {
                const auto* p=reinterpret_cast<const void*>(r.addr);
                const size_t len=r.old_bytes.size();
                // Never overwrite a different owner's intervening change.
                if (IsReadable(p,len) && (!std::memcmp(p,r.old_bytes.data(),len) ||
                    !std::memcmp(p,r.new_bytes.data(),len)) && WriteRaw(r,r.old_bytes.data())) {
                    r.applied=false;
                } else rollback_failed_=true;
            }
        }
    }

    std::vector<Record> records_;
    bool committed_ = false;
    bool rollback_failed_ = false;
};

} // namespace ysx_patch
