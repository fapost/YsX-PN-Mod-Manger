#pragma once
#include <cstdint>
// ysx.music v1. Handles are process-local. Newest live request wins.
// Commands take effect on Present. Release handles on exit and disable.
// level 0..1, fade 0..60000 ms. Does not modify retail music.
struct YsXMusicV1 {
    uint32_t size,version;
    uint64_t (*play)(const char* owner,const char* bgm_key,int loop,float level,uint32_t fade_ms);
    int (*pause)(uint64_t handle,int paused);
    int (*volume)(uint64_t handle,float level,uint32_t fade_ms);
    int (*stop)(uint64_t handle,uint32_t fade_ms);
    void (*release_owner)(const char* owner);
    // 0 absent, 1 pending, 2 playing, 3 paused/covered, 4 fading out
    int (*state)(uint64_t handle);
};
