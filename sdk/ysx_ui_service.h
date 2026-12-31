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

enum YsXUiTextKind : uint32_t {
    YSX_UI_TEXT_ITEM   = 0u,
    YSX_UI_TEXT_ISLAND = 1u,
};

struct YsXUiSeaChartIsland {
    uint32_t island_id;
    float    wx, wy, wz;
};

struct YsXUiSeaChartState {
    uint32_t struct_size;       // Must be sizeof(YsXUiSeaChartState)
    uint8_t  open;              // 1 if Sea Chart is open and visible
    uint8_t  sub_menu_open;     // 1 if a Sea Chart sub-menu / fast travel prompt is open
    uint8_t  info_win_open;     // 1 if CMapMenuInfoWindow is visible & faded in
    uint8_t  reserved;
    float    view[16];          // Map camera View 4x4
    float    proj[16];          // Map camera Proj 4x4
    uint32_t hovered_island_id; // 0 if none
    float    info_root_x;
    float    info_root_y;
    float    info_win_x;
    float    info_win_y;
    float    info_win_w;
    float    info_win_h;
    uint32_t island_count;
    YsXUiSeaChartIsland islands[64];
};

struct YsXUiListMenuInjectDesc {
    uint32_t    struct_size;    // Must be sizeof(YsXUiListMenuInjectDesc)
    int32_t     item_id;        // Unique positive item ID injected into the ListMenu
    const char* label_utf8;     // UTF-8 display text (copied immediately during callback)
    const char* help_utf8;      // Optional help text (empty if null)
};

// Called on the main game thread right after a native script ListMenu adds an item.
// `stack_words` is a read-only snapshot of the top `stack_word_count` words of the calling script VM stack.
// Return 1 to inject the item described in `out_inject` immediately into this menu.
using YsXUi_ListMenuAdd_Fn     = int (*)(int32_t menu_id, int32_t added_item_id,
                                         const uint32_t* stack_words, size_t stack_word_count,
                                         YsXUiListMenuInjectDesc* out_inject, void* user_data);
// Called when a player confirms an item injected by this hook inside ListMenuWait.
// Return 1 to pause ListMenuWait and hide the menu while `on_wait_tick` returns 1;
// return 0 to immediately restore the ListMenu without leaving it.
using YsXUi_ListMenuConfirm_Fn = int (*)(int32_t menu_id, int32_t item_id, void* user_data);
// Called each frame while a handled confirmation is active. Return 1 to keep paused, 0 to restore ListMenu.
using YsXUi_ListMenuTick_Fn    = int (*)(int32_t menu_id, int32_t item_id, void* user_data);

struct YsXUiListMenuHookDesc {
    uint32_t                 struct_size;    // Must be sizeof(YsXUiListMenuHookDesc)
    const char*              mod_id;         // Owning mod ID
    int32_t                  target_menu_id; // Target ListMenu ID (e.g. 5 for shop/talk menus); -1 for any non-title menu
    YsXUi_ListMenuAdd_Fn     on_add_item;    // Optional
    YsXUi_ListMenuConfirm_Fn on_confirm;     // Optional
    YsXUi_ListMenuTick_Fn    on_wait_tick;   // Optional
    void*                    user_data;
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
    // Optional v1 tail (check struct_size before calling):
    // Global screen fade-to-black opacity in [0.0, 1.0] (AOB-resolved; 0.0 when unavailable).
    float (*get_screen_fade_alpha)(void);
    // Read-only Sea Chart view/projection, info-window rect, and visible island markers (1 if open, 0 otherwise).
    int (*get_sea_chart_state)(YsXUiSeaChartState* out_state);
    // Read-only UTF-8 lookup from ItemTableData (YSX_UI_TEXT_ITEM) or MapIslandTable (YSX_UI_TEXT_ISLAND).
    int (*get_game_text_name)(uint32_t kind, uint32_t id, char* out_utf8, size_t out_cap);
    // Optional v1 tail (check struct_size before calling):
    // Push a native game slide-in announcement banner (AnnounceMgr::AddAnnounce).
    // duration_sec <= 0.0f uses the engine default. Returns 1 if delivered/queued, 0 if unavailable or suppressed.
    int (*show_announce)(const char* utf8_text, float duration_sec, int32_t priority);
    // Native script ListMenu extension hooks sharing core_ui's single ListMenu detour.
    uint32_t (*register_list_menu_hook)(const YsXUiListMenuHookDesc* desc);
    int (*unregister_list_menu_hook)(uint32_t hook_id);
    void (*unregister_list_menu_hooks_by_mod)(const char* mod_id);
    // Launch a native MainMenuShop by shop_id (ShopInfo lookup) and query whether any MainMenu is open.
    int (*open_shop_menu)(uint32_t shop_id);
    int (*is_main_menu_open)(void);
};

#ifdef __cplusplus
} // extern "C"
#endif
