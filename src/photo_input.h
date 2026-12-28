#pragma once
#include <windows.h>
#include <atomic>
#include <mutex>

// Only photo commands are queued. Movement uses the camera's continuous polling.
class PhotoInput {
    std::atomic<bool> active_{false};
    std::mutex lock_;
    // After exit, discard pending device packets for two frames and suppress
    // repeats/releases of keys owned by this session until they are released.
    std::atomic<unsigned> tail_{0};
    bool owned_[256]{};
    unsigned keys_[32]{};
    unsigned head_=0, size_=0;
public:
    bool active() const { return active_.load(); }
    bool blockingRaw() const { return active() || tail_.load()!=0; }
    void frame() {
        unsigned n=tail_.load();
        if(n) tail_.compare_exchange_strong(n,n-1);
    }
    template<class Read> static unsigned drain(Read read, UINT header) {
        alignas(8) static thread_local unsigned char scratch[16384];
        unsigned count=0;
        for (unsigned n=0;n<32;++n) {
            UINT capacity=sizeof(scratch);
            const UINT got=read(reinterpret_cast<PRAWINPUT>(scratch),&capacity,header);
            if (!got || got==UINT(-1)) break;
            count+=got;
        }
        return count;
    }
    void set(bool on) {
        std::lock_guard<std::mutex> guard(lock_);
        head_=size_=0;
        if (on || active()) tail_.store(on ? 0u : 3u);
        active_.store(on);
    }
    void clear() {
        std::lock_guard<std::mutex> guard(lock_);
        head_=size_=0;
    }
    unsigned take() {
        std::lock_guard<std::mutex> guard(lock_);
        if (!size_) return 0;
        --size_;
        return keys_[head_++ % 32];
    }
    bool consume(UINT msg, WPARAM vk, LPARAM bits) {
        if (msg==WM_KILLFOCUS) {
            clear();
            for (bool& key:owned_) key=false;
            return false;
        }
        if (vk<256 && (msg==WM_KEYUP || msg==WM_SYSKEYUP)) {
            bool wasOwned=owned_[vk];
            owned_[vk]=false;
            return wasOwned;
        }
        if (msg==WM_KEYDOWN && vk<256) {
            if (!(bits & (1L<<30))) owned_[vk]=active();
            if (!active()) return owned_[vk];
        }
        if (!active()) return false;
        if (msg==WM_KEYDOWN) {
            if (vk==VK_F6 || vk==VK_INSERT || vk==VK_ESCAPE) {
                // Exit takes precedence over a full command queue, regardless of modifiers.
                if (!(bits & (1L<<30))) {
                    std::lock_guard<std::mutex> guard(lock_);
                    if (active()) {
                        head_=0;
                        size_=1;
                        keys_[0]=static_cast<unsigned>(vk);
                    }
                }
                return true;
            }
            if (!(bits & (1L<<30))) {
                switch (vk) {
                case VK_F7: case 'H': case 'P': case 'R': case VK_TAB:
                case VK_OEM_COMMA: case VK_OEM_PERIOD: {
                    std::lock_guard<std::mutex> guard(lock_);
                    if (active() && size_<32) {
                        keys_[(head_+size_)%32]=static_cast<unsigned>(vk);
                        ++size_;
                    }
                } break;
                }
            }
            return true;
        }
        // Keep key releases and system shortcuts (e.g. Alt+Tab) available.
        return msg==WM_CHAR || msg==WM_DEADCHAR ||
               (msg>=WM_MOUSEFIRST && msg<=WM_MOUSELAST);
    }
};
