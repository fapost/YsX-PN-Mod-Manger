#pragma once

#include "ysx_camera_service.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <mutex>
#include <string>
#include <vector>

namespace ysx_camera {

// Header-only priority/stage callback arbiter shared by core_ui and unit tests.
class Arbiter {
public:
    struct Entry {
        uint64_t            handle = 0;
        std::string         mod_id;
        uint32_t            stage = 0;
        int32_t             priority = 0;
        YsXCameraCallbackFn callback = nullptr;
        void*               user_data = nullptr;
    };

    static std::string NormalizeId(const char* mod_id) {
        if (!mod_id || !mod_id[0]) return {};
        std::string out(mod_id);
        for (char& c : out) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        return out;
    }

    uint64_t Register(const YsXCameraCallbackDesc* desc) {
        if (!desc || desc->struct_size < sizeof(YsXCameraCallbackDesc) ||
            !desc->callback || desc->stage > YSX_CAMERA_STAGE_MAIN_POST) {
            return 0;
        }
        const std::string id = NormalizeId(desc->mod_id);
        if (id.empty()) return 0;

        std::lock_guard<std::mutex> lk(mtx_);
        Entry e{};
        e.handle = next_handle_++;
        e.mod_id = id;
        e.stage = desc->stage;
        e.priority = desc->priority;
        e.callback = desc->callback;
        e.user_data = desc->user_data;
        entries_.push_back(std::move(e));
        SortLocked();
        return entries_.empty() ? 0 : next_handle_ - 1;
    }

    int Unregister(uint64_t handle) {
        if (!handle) return 0;
        std::lock_guard<std::mutex> lk(mtx_);
        const size_t before = entries_.size();
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                      [handle](const Entry& e) { return e.handle == handle; }),
                       entries_.end());
        if (exclusive_handle_.load(std::memory_order_relaxed) == handle) {
            exclusive_handle_.store(0, std::memory_order_release);
        }
        return entries_.size() != before ? 1 : 0;
    }

    void UnregisterByMod(const char* mod_id) {
        const std::string id = NormalizeId(mod_id);
        if (id.empty()) return;
        std::lock_guard<std::mutex> lk(mtx_);
        const uint64_t cur_ex = exclusive_handle_.load(std::memory_order_relaxed);
        bool cleared_ex = false;
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                      [&](const Entry& e) {
                                          if (e.mod_id != id) return false;
                                          if (e.handle == cur_ex) cleared_ex = true;
                                          return true;
                                      }),
                       entries_.end());
        if (cleared_ex) exclusive_handle_.store(0, std::memory_order_release);
    }

    void Clear() {
        std::lock_guard<std::mutex> lk(mtx_);
        entries_.clear();
        exclusive_handle_.store(0, std::memory_order_release);
    }

    bool IsExclusiveActive() const {
        return exclusive_handle_.load(std::memory_order_acquire) != 0;
    }

    // Dispatches EXCLUSIVE callbacks in descending priority order (zero heap allocs up to 16 callbacks).
    bool DispatchExclusive(YsXCameraCallbackContext& ctx) {
        Entry local[16]{};
        size_t count = 0;
        std::vector<Entry> overflow;
        CopyStage(YSX_CAMERA_STAGE_EXCLUSIVE, local, 16, count, overflow);

        uint64_t winner = 0;
        const Entry* ptr = overflow.empty() ? local : overflow.data();
        const size_t n = overflow.empty() ? count : overflow.size();
        for (size_t i = 0; i < n; ++i) {
            ctx.stage = YSX_CAMERA_STAGE_EXCLUSIVE;
            ctx.exclusive_active = (winner != 0) ? 1u : 0u;
            if (ptr[i].callback(&ctx, ptr[i].user_data) != 0) {
                winner = ptr[i].handle;
                break;
            }
        }
        exclusive_handle_.store(winner, std::memory_order_release);
        return winner != 0;
    }

    void DispatchStage(uint32_t stage, YsXCameraCallbackContext& ctx) const {
        Entry local[16]{};
        size_t count = 0;
        std::vector<Entry> overflow;
        CopyStage(stage, local, 16, count, overflow);

        const uint8_t ex = IsExclusiveActive() ? 1u : 0u;
        const Entry* ptr = overflow.empty() ? local : overflow.data();
        const size_t n = overflow.empty() ? count : overflow.size();
        for (size_t i = 0; i < n; ++i) {
            ctx.stage = stage;
            ctx.exclusive_active = ex;
            ptr[i].callback(&ctx, ptr[i].user_data);
        }
    }

    size_t Count() const {
        std::lock_guard<std::mutex> lk(mtx_);
        return entries_.size();
    }

private:
    void SortLocked() {
        std::stable_sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) {
            if (a.stage != b.stage) return a.stage < b.stage;
            if (a.priority != b.priority) return a.priority > b.priority;
            return a.handle < b.handle;
        });
    }

    void CopyStage(uint32_t stage, Entry* local, size_t cap, size_t& out_count,
                   std::vector<Entry>& overflow) const {
        out_count = 0;
        std::lock_guard<std::mutex> lk(mtx_);
        for (const auto& e : entries_) {
            if (e.stage != stage) continue;
            if (overflow.empty() && out_count < cap) {
                local[out_count++] = e;
            } else {
                if (overflow.empty()) overflow.assign(local, local + out_count);
                overflow.push_back(e);
            }
        }
    }

    mutable std::mutex     mtx_;
    std::vector<Entry>     entries_;
    uint64_t               next_handle_ = 1;
    std::atomic<uint64_t>  exclusive_handle_{0};
};

} // namespace ysx_camera
