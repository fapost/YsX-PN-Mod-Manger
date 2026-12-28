#pragma once
#include "ysx_mod_plugin.h"

#include <cstdint>

#define YSX_UI_SERVICE_NAME    "ysx.ui"
#define YSX_UI_SERVICE_VERSION 1u

#ifdef __cplusplus
extern "C" {
#endif

// Opaque handle to a 2D BGRA software-backed D3D11 overlay surface owned by core_ui.
struct YsXUiSurface;

// Per-frame render context passed to registered HUD layers on the DX11 Present thread.
struct YsXUiRenderContext {
    uint32_t struct_size;   // sizeof(YsXUiRenderContext)
    int screen_width;       // Backbuffer width in pixels
    int screen_height;      // Backbuffer height in pixels
    int safe_left;          // Centered 16:9 safe frame left
    int safe_top;           // Centered 16:9 safe frame top
    int safe_width;         // Centered 16:9 safe frame width
    int safe_height;        // Centered 16:9 safe frame height
    void* swapchain;        // IDXGISwapChain* (for advanced layers)
    void* d3d11_device;     // ID3D11Device*
    void* d3d11_context;    // ID3D11DeviceContext*
};

// HUD layer render callback invoked on the DX11 render thread inside core_ui's shared Present hook.
using YsXUi_HudRender_Fn = void (*)(const YsXUiRenderContext* ctx, void* user_data);

struct YsXUiHudLayerDesc {
    uint32_t struct_size;         // Must be sizeof(YsXUiHudLayerDesc)
    const char* mod_id;           // Owning mod ID (e.g. "exp_hud")
    int32_t z_order;              // Lower renders first (background -> foreground)
    YsXUi_HudRender_Fn on_render; // Per-frame render callback (DX11 render thread)
    void* user_data;              // Opaque pointer passed to on_render
};

// C ABI interface registered by core_ui under YSX_UI_SERVICE_NAME ("ysx.ui"), version 1.
struct YsXUiServiceV1 {
    uint32_t struct_size; // sizeof(YsXUiServiceV1)
    uint32_t version;     // YSX_UI_SERVICE_VERSION (1)

    // --- 1. Native Item Menu "MOD" Tab Registry ---
    int (*is_mod_item_tab_available)(void);
    uint32_t (*register_mod_item)(const YsXModItemDesc* desc);
    int (*update_mod_item)(uint32_t item_id, const YsXModItemDesc* desc);
    int (*unregister_mod_item)(uint32_t item_id);
    void (*unregister_mod_items_by_mod)(const char* mod_id);

    // --- 2. Shared HUD Layer Manager ---
    // Returns a non-zero layer handle on success, or 0 on failure.
    uint32_t (*register_hud_layer)(const YsXUiHudLayerDesc* desc);
    int (*unregister_hud_layer)(uint32_t layer_id);
    void (*unregister_hud_layers_by_mod)(const char* mod_id);

    // --- 3. Managed 2D Overlay Surface API (call ONLY from inside on_render on the DX11 render thread) ---
    // Creates or resizes a surface. Returns nullptr on failure.
    YsXUiSurface* (*create_surface)(int width, int height);
    int (*resize_surface)(YsXUiSurface* surface, int width, int height);
    void (*destroy_surface)(YsXUiSurface* surface);

    // 2D software drawing primitives (premultiplied BGRA, coordinates relative to surface top-left).
    void (*surface_clear)(YsXUiSurface* surface);
    void (*surface_fill_rect)(YsXUiSurface* surface, int x, int y, int w, int h,
                              uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    void (*surface_draw_outlined_text)(YsXUiSurface* surface, int x, int y, int font_px,
                                       const wchar_t* text,
                                       uint8_t r, uint8_t g, uint8_t b, uint8_t a,
                                       int align_right);

    // Uploads CPU pixels if dirty != 0, then draws the surface quad onto the backbuffer at [left, top, right, bottom].
    int (*surface_present)(const YsXUiRenderContext* ctx, YsXUiSurface* surface,
                           float dst_left, float dst_top, float dst_right, float dst_bottom,
                           int upload_dirty);

    // Optional v1 tail. Check struct_size before use. The owner persists its own read state.
    int (*set_item_new)(const char* mod_id, uint32_t item_id, int unread);
    // Optional. An enabled item requires on_confirm. Invoked only after native Use.
    int (*set_item_usable)(const char* mod_id, uint32_t item_id, int enabled);
    // Optional native save prompt. Null report invalidates consent. Null retry means blocked.
    // -1 unavailable, 0 reject this load, 1 confirmed one-time retry for the same report and image.
    int (*save_prompt)(const char* report, const char* key, const char* title, const char* retry);
    // Optional synchronous decision for this load only. -1 requests host fallback, 0 cancels, 1 continues.
    int (*confirm_load)(const char* report, const char* title, const char* accept);
};

#ifdef __cplusplus
} // extern "C"
#endif
