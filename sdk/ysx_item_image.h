#pragma once
#include <cstdint>
// ysx.item_image v1. IDs are published content IDs, not MOD-tab handles.
// prepare loads a same-owner icon. show is a limited-duration safe-frame
// preview. draw is for custom HUD layers during their render callback only.
struct YsXUiRenderContext;
struct YsXItemImageV1 {
    uint32_t size,version;
    int (*prepare)(uint32_t content_item);
    int (*show)(uint32_t content_item,uint32_t duration_ms);
    void (*hide)(uint32_t content_item);
    int (*draw)(const YsXUiRenderContext*,uint32_t content_item,float x,float y,float box);
};
