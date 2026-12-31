#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ysx_mod_plugin.h"
#include "ysx_plugin_util.h"
#include "ysx_ui_service.h"
#include "ysx_camera_service.h"

#include <windows.h>
#include "hotkeys.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#include <vector>

#pragma comment(lib, "user32.lib")

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kDegToRad = kPi / 180.0f;
constexpr float kRadToDeg = 180.0f / kPi;

// MainCamera struct offsets (verified in ysx_pn.exe)
constexpr size_t kCamOffEye          = 0x008; // float[3]
constexpr size_t kCamOffLookAt       = 0x018; // float[3]
constexpr size_t kCamOffUp           = 0x028; // float[3]
constexpr size_t kCamOffShakenEye    = 0x128; // float[3]
constexpr size_t kCamOffShakenLook   = 0x138; // float[3]
constexpr size_t kCamOffShakeOffset  = 0x148; // float[3]
constexpr size_t kCamOffFov          = 0x1B8; // float (vertical FOV)
constexpr size_t kCamOffRoll         = 0x1C8; // float (radians)
constexpr size_t kCamOffDirtyFlag    = 0x1D8; // uint8_t
constexpr size_t kCamOffShakeDeltas  = 0x1E0; // float[5] (+0x1E0..+0x1F0)
constexpr size_t kCamOffProjShift    = 0x1F8; // float[3] (+0x1F8..+0x200)

using MainCameraUpdateFn = void(__fastcall*)(void* cam, float dt);
using UpdateMatricesFn   = void(__fastcall*)(void* cam);

const YsXModHostAPI* g_api = nullptr;
const YsXUiServiceV1* g_ui = nullptr;
const YsXCameraServiceV1* g_cam_svc = nullptr;
uint64_t g_cam_cb_handle = 0;
uint32_t g_hud_layer_id = 0;
YsXUiSurface* g_surface = nullptr;

// Atomic / shared flags read directly by assembly stubs & render thread
alignas(4) volatile uint32_t g_time_override_flag = 0;
alignas(4) volatile float    g_time_scale_val     = 0.0f;
std::atomic<uint32_t> g_hide_hud_flag{0};
std::atomic<unsigned> g_hidden_layers{0}, g_hidden_fx{0};

std::atomic<bool> g_mod_enabled{false};
std::atomic<bool> g_photo_active{false};
std::atomic<bool> g_show_overlay{true};
std::mutex g_mode_lock;
std::atomic<bool> g_hide_hud_pref{true};

std::atomic<bool> g_cam_hook_ok{false};
std::atomic<bool> g_time_hook_ok{false};
std::atomic<bool> g_mana_sense_hook_ok{false};
std::atomic<bool> g_hud_hook_ok{false};
std::atomic<unsigned> g_keys{0};
std::atomic<bool> g_pending_toggle{false};

// Free camera state (game thread only; UI thread reads relaxed atomics for display)
struct CameraState {
    bool  captured       = false;
    bool  restore_needed = false;
    bool  fov_is_radians = true;
    float orig_fov_raw   = 0.78539816f;
    float orig_roll_rad  = 0.0f;

    float eye_x = 0.0f, eye_y = 0.0f, eye_z = 0.0f;
    float yaw   = 0.0f; // radians
    float pitch = 0.0f; // radians
    float roll_deg = 0.0f;
    float fov_deg  = 45.0f;
    float move_speed = 6.0f;
    unsigned travel_index = 0;

    int scale_idx = 0; // 0 = paused, last = normal speed
    bool  rmb_dragging = false;
    POINT last_mouse{0, 0};

    LARGE_INTEGER qpc_freq{};
    LARGE_INTEGER last_qpc{};
    bool          qpc_init = false;

    // Edge-triggered key states
    bool prev_toggle = false;
    bool held[7]{};
};

constexpr float kTimeScales[] = {0.0f, 0.1f, 0.25f, 0.5f, 1.0f};
constexpr int   kTimeScaleCount = static_cast<int>(sizeof(kTimeScales) / sizeof(kTimeScales[0]));

CameraState g_cam;

// Snapshot for DX11 overlay thread
std::atomic<float> g_disp_fov{45.0f};
std::atomic<float> g_disp_roll{0.0f};
constexpr unsigned kTravelRates[]={1,5,10,20};
constexpr size_t kTravelCount=sizeof(kTravelRates)/sizeof(kTravelRates[0]);
std::atomic<float> g_disp_move_multiplier{1.f};

float TravelMultiplier(bool shift,bool alt) {
    return kTravelRates[g_cam.travel_index]*(shift ? 3.f : alt ? .25f : 1.f);
}
std::atomic<float> g_disp_timescale{0.0f};
std::atomic<int>   g_disp_hud_hidden{0};

bool IsKeyDown(int vk) {
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

bool IsGameWindowFocused() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD fg_pid = 0;
    GetWindowThreadProcessId(fg, &fg_pid);
    return fg_pid == GetCurrentProcessId();
}

void SyncRuntimeFlags() {
    const bool active = g_mod_enabled.load(std::memory_order_relaxed) &&
                        g_photo_active.load(std::memory_order_relaxed);
    if (!active) {
        g_time_override_flag = 0;
        g_hide_hud_flag = 0;
        g_disp_hud_hidden.store(0, std::memory_order_relaxed);
        return;
    }

    const float ts = kTimeScales[g_cam.scale_idx];
    g_time_scale_val = ts;
    g_time_override_flag = (ts < 0.999f) ? 1u : 0u;
    g_disp_timescale.store(ts, std::memory_order_relaxed);

    const bool hide_hud = g_hide_hud_pref.load(std::memory_order_relaxed);
    g_hide_hud_flag = hide_hud ? 1u : 0u;
    g_disp_hud_hidden.store(hide_hud ? 1 : 0, std::memory_order_relaxed);
}

float StepWallDt() {
    if (!g_cam.qpc_init) {
        QueryPerformanceFrequency(&g_cam.qpc_freq);
        QueryPerformanceCounter(&g_cam.last_qpc);
        g_cam.qpc_init = true;
        return 0.0f;
    }
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const double elapsed = static_cast<double>(now.QuadPart - g_cam.last_qpc.QuadPart) /
                           static_cast<double>(g_cam.qpc_freq.QuadPart);
    // Deduplicate multiple MainCamera::Update calls within the same frame (< 1.5ms)
    if (elapsed < 0.0015) {
        return 0.0f;
    }
    g_cam.last_qpc = now;
    return std::clamp(static_cast<float>(elapsed), 0.0f, 0.1f);
}

void CaptureCamera(uint8_t* cam_bytes) {
    float eye[3]{}, look[3]{};
    std::memcpy(eye, cam_bytes + kCamOffEye, sizeof(eye));
    std::memcpy(look, cam_bytes + kCamOffLookAt, sizeof(look));
    float raw_fov = 0.0f;
    float raw_roll = 0.0f;
    std::memcpy(&raw_fov, cam_bytes + kCamOffFov, sizeof(float));
    std::memcpy(&raw_roll, cam_bytes + kCamOffRoll, sizeof(float));

    g_cam.orig_fov_raw = raw_fov;
    g_cam.orig_roll_rad = raw_roll;
    if (raw_fov > 0.05f && raw_fov < 4.0f) {
        g_cam.fov_is_radians = true;
        g_cam.fov_deg = std::clamp(raw_fov * kRadToDeg, 15.0f, 110.0f);
    } else if (raw_fov >= 10.0f && raw_fov <= 140.0f) {
        g_cam.fov_is_radians = false;
        g_cam.fov_deg = std::clamp(raw_fov, 15.0f, 110.0f);
    } else {
        g_cam.fov_is_radians = true;
        g_cam.fov_deg = 45.0f;
    }

    g_cam.eye_x = eye[0];
    g_cam.eye_y = eye[1];
    g_cam.eye_z = eye[2];

    float dx = look[0] - eye[0];
    float dy = look[1] - eye[1];
    float dz = look[2] - eye[2];
    const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len > 1e-4f) {
        dx /= len;
        dy /= len;
        dz /= len;
    } else {
        dx = 0.0f;
        dy = 0.0f;
        dz = 1.0f;
    }

    g_cam.yaw = std::atan2(dx, dz);
    g_cam.pitch = std::asin(std::clamp(dy, -0.995f, 0.995f));
    g_cam.roll_deg = raw_roll * kRadToDeg;
    g_cam.rmb_dragging = false;
    g_cam.captured = true;
    g_cam.restore_needed = false;

    g_disp_fov.store(g_cam.fov_deg, std::memory_order_relaxed);
    g_disp_roll.store(g_cam.roll_deg, std::memory_order_relaxed);

}

bool HasPhotoInput(const YsXModHostAPI* api = g_api) {
    return api && api->struct_size >= offsetof(YsXModHostAPI,photo_panel_open)+sizeof(api->photo_panel_open)
        && api->set_photo_capture && api->take_photo_command && api->photo_panel_open;
}

void TogglePhotoModeFromTrigger() {
    std::lock_guard<std::mutex> lock(g_mode_lock);
    if (!g_mod_enabled.load(std::memory_order_relaxed)) return;
    const bool next = !g_photo_active.load(std::memory_order_relaxed);
    g_photo_active.store(next, std::memory_order_relaxed);
    if (!next && g_api && g_api->log_info) {
        char msg[80]{};
        std::snprintf(msg,sizeof(msg),"HUD=0x%04X UI_FX=0x%X",g_hidden_layers.exchange(0),g_hidden_fx.exchange(0));
        g_api->log_info("PHOTOMODE","HUD_RESULT",msg);
    }
    if (next) {
        g_hidden_layers.store(0);
        g_hidden_fx.store(0);
        g_cam.captured = false;
        for (bool& down : g_cam.held) down=false;
        g_cam.travel_index=0;
        g_disp_move_multiplier.store(1.f);
        g_cam.scale_idx = 0; // 0.0x Pause
        g_hide_hud_pref.store(true, std::memory_order_relaxed);
        g_show_overlay.store(true, std::memory_order_relaxed);
    } else {
        g_cam.restore_needed = true;
        g_cam.rmb_dragging = false;
    }
    if (const auto* api=g_api; api && HasPhotoInput(api)) api->set_photo_capture(next);
    SyncRuntimeFlags();
    if (g_api && g_api->log_info) g_api->log_info("PHOTOMODE","MODE",
        next ? (HasPhotoInput() ? "Active, keyboard/mouse captured" : "Active, legacy polling") : "Exited, input released");
}

void OnHostPhotoHotkey(uint32_t /*vk*/, uint32_t /*mods*/, void* /*user*/) {
    // WndProc may run off the camera thread. Consume a press only once per frame.
    if(g_mod_enabled.load())g_pending_toggle.store(true);
}

void ApplyPhotoCommand(unsigned key) {
    switch (key) {
    case 'P':
        g_cam.scale_idx = g_cam.scale_idx == 0 ? kTimeScaleCount-1 : 0;
        break;
    case VK_OEM_COMMA: if (g_cam.scale_idx>0) --g_cam.scale_idx; break;
    case VK_OEM_PERIOD: if (g_cam.scale_idx<kTimeScaleCount-1) ++g_cam.scale_idx; break;
    case 'H': g_hide_hud_pref.store(!g_hide_hud_pref.load()); break;
    case VK_F7:
        g_cam.travel_index=(g_cam.travel_index+1)%kTravelCount;
        g_disp_move_multiplier.store(TravelMultiplier(false,false));
        if (g_api && g_api->log_info) {
            char msg[48]{};
            std::snprintf(msg,sizeof(msg),"Camera movement %ux",kTravelRates[g_cam.travel_index]);
            g_api->log_info("PHOTOMODE","MOVE",msg);
        }
        return;
    case VK_TAB: g_show_overlay.store(!g_show_overlay.load()); return;
    case 'R':
        g_cam.roll_deg = 0.0f;
        g_cam.fov_deg = std::clamp(g_cam.orig_fov_raw * (g_cam.fov_is_radians ? kRadToDeg : 1.f),15.f,110.f);
        return;
    default: return;
    }
    SyncRuntimeFlags();
    if (g_api && g_api->log_info) {
        char text[96]{};
        std::snprintf(text,sizeof(text),"Time=%.2fx HUD=%s",g_disp_timescale.load(),
                      g_disp_hud_hidden.load() ? "hidden" : "shown");
        g_api->log_info("PHOTOMODE","CONTROL",text);
    }
}

bool ProcessPhotoCommands() {
    while (unsigned key = g_api->take_photo_command()) {
        if (key==VK_F6 || key==VK_INSERT || key==VK_ESCAPE) {
            if (g_photo_active.load()) TogglePhotoModeFromTrigger();
            return false;
        }
        ApplyPhotoCommand(key);
    }
    return true;
}

void RotatePhoto(float dx,float dy) {
    constexpr float sensitivity=0.0032f;
    g_cam.yaw = std::remainder(g_cam.yaw - dx*sensitivity, 2.f*kPi);
    g_cam.pitch = std::remainder(g_cam.pitch - dy*sensitivity, 2.f*kPi);
}

void UpdatePhotoDrag() {
    POINT cur{};
    HWND wnd=GetForegroundWindow();
    RECT client{};
    DWORD pid=0;
    if (!IsKeyDown(VK_RBUTTON) || !wnd || !GetWindowThreadProcessId(wnd,&pid) ||
        pid!=GetCurrentProcessId() || !GetClientRect(wnd,&client) ||
        client.right<2 || client.bottom<2 || !GetCursorPos(&cur)) {
        g_cam.rmb_dragging=false;
        return;
    }
    POINT center{client.right/2,client.bottom/2};
    if (!ClientToScreen(wnd,&center)) { g_cam.rmb_dragging=false; return; }
    if (g_cam.rmb_dragging)
        RotatePhoto(float(cur.x-g_cam.last_mouse.x),float(cur.y-g_cam.last_mouse.y));
    // Rebase the drag in client space, so the desktop edge cannot stop the camera.
    if (GetForegroundWindow()!=wnd) { g_cam.rmb_dragging=false; return; }
    if ((cur.x!=center.x || cur.y!=center.y) && SetCursorPos(center.x,center.y))
        cur=center;
    g_cam.last_mouse=cur;
    g_cam.rmb_dragging=true;
}

void UpdateFreeCameraInput(float dt) {
    const bool pressed=g_pending_toggle.exchange(false);
    // Captured exit is independent of modifier state and window-focus sampling.
    if (g_photo_active.load() && HasPhotoInput() && !g_api->photo_panel_open()
        && !ProcessPhotoCommands()) return;
    if (!IsGameWindowFocused() || (HasPhotoInput() && g_api->photo_panel_open())) {
        g_cam.rmb_dragging = false;
        return;
    }

    // Toggle Photo Mode: F6 or Insert (use host hotkey registry when available; fallback to polling on older hosts)
    if (pressed) TogglePhotoModeFromTrigger();
    if (g_keys.load() & photo_keys::Poll) {
        const bool toggle_now = IsKeyDown(VK_F6) || IsKeyDown(VK_INSERT);
        if (toggle_now && !g_cam.prev_toggle) {
            TogglePhotoModeFromTrigger();
        }
        g_cam.prev_toggle = toggle_now;
    }

    if (!g_photo_active.load(std::memory_order_relaxed)) {
        return;
    }

    if (!HasPhotoInput()) {
        constexpr int keys[]={'P','H',VK_TAB,'R',VK_OEM_COMMA,VK_OEM_PERIOD,VK_F7};
        for (size_t i=0;i<sizeof(keys)/sizeof(keys[0]);++i) {
            const bool down=IsKeyDown(keys[i]);
            if (down && !g_cam.held[i]) ApplyPhotoCommand(keys[i]);
            g_cam.held[i]=down;
        }
    }

    if (dt <= 0.0f) return;

    UpdatePhotoDrag();

    // Look: Arrow keys (fine framing)
    const float key_rot_speed = (IsKeyDown(VK_MENU) ? 0.45f : 1.5f) * dt;
    if (IsKeyDown(VK_LEFT))  g_cam.yaw   += key_rot_speed;
    if (IsKeyDown(VK_RIGHT)) g_cam.yaw   -= key_rot_speed;
    if (IsKeyDown(VK_UP))    g_cam.pitch += key_rot_speed;
    if (IsKeyDown(VK_DOWN))  g_cam.pitch -= key_rot_speed;

    g_cam.pitch = std::remainder(g_cam.pitch, 2.f*kPi);
    g_cam.yaw = std::remainder(g_cam.yaw, 2.f*kPi);

    // Forward & screen-right vectors (right-handed Y-up: right = cross(fwd, worldUp))
    const float cp = std::cos(g_cam.pitch);
    const float sp = std::sin(g_cam.pitch);
    const float sy = std::sin(g_cam.yaw);
    const float cy = std::cos(g_cam.yaw);

    const float fwd_x = sy * cp;
    const float fwd_y = sp;
    const float fwd_z = cy * cp;

    const float right_x = -cy;
    const float right_z =  sy;

    const float speed_mult=TravelMultiplier(IsKeyDown(VK_SHIFT),IsKeyDown(VK_MENU));
    const float step = g_cam.move_speed * speed_mult * dt;
    if (IsKeyDown('W')) { g_cam.eye_x += fwd_x * step;   g_cam.eye_y += fwd_y * step; g_cam.eye_z += fwd_z * step; }
    if (IsKeyDown('S')) { g_cam.eye_x -= fwd_x * step;   g_cam.eye_y -= fwd_y * step; g_cam.eye_z -= fwd_z * step; }
    if (IsKeyDown('D')) { g_cam.eye_x += right_x * step; g_cam.eye_z += right_z * step; }
    if (IsKeyDown('A')) { g_cam.eye_x -= right_x * step; g_cam.eye_z -= right_z * step; }
    if (IsKeyDown('E') || IsKeyDown(VK_SPACE)) { g_cam.eye_y += step; }
    if (IsKeyDown('Q') || IsKeyDown('C'))      { g_cam.eye_y -= step; }

    // Roll: Z / X
    const float roll_speed = (IsKeyDown(VK_MENU) ? 18.0f : 55.0f) * dt;
    if (IsKeyDown('Z')) g_cam.roll_deg -= roll_speed;
    if (IsKeyDown('X')) g_cam.roll_deg += roll_speed;
    g_cam.roll_deg = std::clamp(g_cam.roll_deg, -180.0f, 180.0f);

    // FOV: [ / ] or - / =
    const float fov_speed = (IsKeyDown(VK_MENU) ? 12.0f : 35.0f) * dt;
    if (IsKeyDown(VK_OEM_4) || IsKeyDown(VK_OEM_MINUS)) g_cam.fov_deg -= fov_speed;
    if (IsKeyDown(VK_OEM_6) || IsKeyDown(VK_OEM_PLUS))  g_cam.fov_deg += fov_speed;
    g_cam.fov_deg = std::clamp(g_cam.fov_deg, 15.0f, 110.0f);

    g_disp_fov.store(g_cam.fov_deg, std::memory_order_relaxed);
    g_disp_roll.store(g_cam.roll_deg, std::memory_order_relaxed);
    g_disp_move_multiplier.store(speed_mult, std::memory_order_relaxed);
}

// Returns 1 if Photo Mode handled MainCamera::Update (called orig_fn itself),
// or 0 to let the arbiter run vanilla MainCamera::Update and gameplay modifiers.
int RunPhotoCameraFrame(void* cam, float dt, MainCameraUpdateFn orig_fn) {
    if (!cam) return 0;

    auto* cam_bytes = reinterpret_cast<uint8_t*>(cam);

    if (!g_mod_enabled.load(std::memory_order_relaxed)) {
        if (g_cam.restore_needed) {
            if (orig_fn) orig_fn(cam, dt);
            std::memcpy(cam_bytes + kCamOffFov, &g_cam.orig_fov_raw, sizeof(float));
            std::memcpy(cam_bytes + kCamOffRoll, &g_cam.orig_roll_rad, sizeof(float));
            g_cam.restore_needed = false;
            g_cam.captured = false;
            return 1;
        }
        return 0;
    }

    const float wall_dt = StepWallDt();
    UpdateFreeCameraInput(wall_dt);

    if (!g_photo_active.load(std::memory_order_relaxed)) {
        if (g_cam.restore_needed) {
            if (orig_fn) orig_fn(cam, dt);
            std::memcpy(cam_bytes + kCamOffFov, &g_cam.orig_fov_raw, sizeof(float));
            std::memcpy(cam_bytes + kCamOffRoll, &g_cam.orig_roll_rad, sizeof(float));
            void** vtbl = *reinterpret_cast<void***>(cam);
            if (vtbl && vtbl[2]) {
                reinterpret_cast<UpdateMatricesFn>(vtbl[2])(cam);
            }
            cam_bytes[kCamOffDirtyFlag] = 0;
            g_cam.restore_needed = false;
            g_cam.captured = false;
            return 1;
        }
        return 0;
    }

    // Capture the exact rendered camera pose BEFORE orig_fn runs so Photo Mode never snaps into
    // vanilla's wall-crushed eye inside the player (which triggers near-camera fade hiding the player).
    if (!g_cam.captured) {
        CaptureCamera(cam_bytes);
        SyncRuntimeFlags();
    }

    if (orig_fn) orig_fn(cam, dt);

    // Build photo matrices without making the next world update start from the
    // photographer's position. The game reads eye/target immediately on return.
    struct NativePose {
        uint8_t* data;
        float eye[3],target[3],up[3],shaken_eye[3],shaken_look[3],shake[3],deltas[5],shift[3];
        void sync(bool restore) {
            auto field=[&](size_t offset,auto& value) {
                if (restore) std::memcpy(data+offset,value,sizeof(value));
                else std::memcpy(value,data+offset,sizeof(value));
            };
            field(kCamOffEye,eye); field(kCamOffLookAt,target); field(kCamOffUp,up);
            field(kCamOffShakenEye,shaken_eye); field(kCamOffShakenLook,shaken_look);
            field(kCamOffShakeOffset,shake); field(kCamOffShakeDeltas,deltas);
            field(kCamOffProjShift,shift);
        }
    } native{cam_bytes};
    native.sync(false);

    // Apply free-camera transform
    const float cp = std::cos(g_cam.pitch);
    const float sp = std::sin(g_cam.pitch);
    const float sy = std::sin(g_cam.yaw);
    const float cy = std::cos(g_cam.yaw);

    const float eye[3]  = {g_cam.eye_x, g_cam.eye_y, g_cam.eye_z};
    const float look[3] = {
        g_cam.eye_x + sy * cp * 5.0f,
        g_cam.eye_y + sp * 5.0f,
        g_cam.eye_z + cy * cp * 5.0f
    };
    // Tangent to the pitch arc stays perpendicular even when looking straight up/down.
    const float up[3]   = {-sy*sp, cp, -cy*sp};
    const float zeros5[5] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f};

    std::memcpy(cam_bytes + kCamOffEye, eye, sizeof(eye));
    std::memcpy(cam_bytes + kCamOffLookAt, look, sizeof(look));
    std::memcpy(cam_bytes + kCamOffUp, up, sizeof(up));
    std::memcpy(cam_bytes + kCamOffShakenEye, eye, sizeof(eye));
    std::memcpy(cam_bytes + kCamOffShakenLook, look, sizeof(look));
    std::memcpy(cam_bytes + kCamOffShakeOffset, zeros5, sizeof(float) * 3);
    std::memcpy(cam_bytes + kCamOffShakeDeltas, zeros5, sizeof(float) * 5);
    std::memcpy(cam_bytes + kCamOffProjShift, zeros5, sizeof(float) * 3);

    const float fov_val = g_cam.fov_is_radians ? (g_cam.fov_deg * kDegToRad) : g_cam.fov_deg;
    const float roll_val = g_cam.roll_deg * kDegToRad;
    std::memcpy(cam_bytes + kCamOffFov, &fov_val, sizeof(float));
    std::memcpy(cam_bytes + kCamOffRoll, &roll_val, sizeof(float));

    // Rebuild View / Projection / ViewProjection matrices via vtable[+0x10]
    void** vtbl = *reinterpret_cast<void***>(cam);
    if (vtbl && vtbl[2]) {
        reinterpret_cast<UpdateMatricesFn>(vtbl[2])(cam);
    }
    native.sync(true);
    cam_bytes[kCamOffDirtyFlag] = 0;
    return 1;
}

int OnCameraServiceExclusive(const YsXCameraCallbackContext* ctx, void* /*user_data*/) {
    if (!ctx || !ctx->world_camera) return 0;
    return RunPhotoCameraFrame(ctx->world_camera, ctx->dt, ctx->call_original_main_update);
}

bool AttachCameraService(const YsXModHostAPI* api) {
    const auto* svc = ysx_util::GetService<YsXCameraServiceV1>(
        api, YSX_CAMERA_SERVICE_NAME, YSX_CAMERA_SERVICE_VERSION);
    if (!svc || svc->struct_size < offsetof(YsXCameraServiceV1, unregister_by_mod) + sizeof(svc->unregister_by_mod) ||
        !svc->get_capabilities || !svc->register_callback ||
        (svc->get_capabilities() & YSX_CAMERA_CAP_MAIN_HOOK) == 0) {
        return false;
    }
    YsXCameraCallbackDesc desc{};
    desc.struct_size = sizeof(desc);
    desc.mod_id = api->mod_id;
    desc.stage = YSX_CAMERA_STAGE_EXCLUSIVE;
    desc.priority = 1000;
    desc.callback = &OnCameraServiceExclusive;
    desc.user_data = nullptr;
    const uint64_t h = svc->register_callback(&desc);
    if (!h) return false;
    g_cam_svc = svc;
    g_cam_cb_handle = h;
    g_cam_hook_ok.store(true);
    if (api->log_info) {
        api->log_info("PHOTOMODE", "OK_CAM_SVC", "Attached to shared ysx.camera v1 exclusive stage.");
    }
    return true;
}

void EmitU64(std::vector<uint8_t>& code, uint64_t v) {
    for (int i = 0; i < 8; ++i) code.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
}

void EmitAbsJump(std::vector<uint8_t>& code, uintptr_t target) {
    code.insert(code.end(), {0xFF, 0x25, 0x00, 0x00, 0x00, 0x00});
    EmitU64(code, target);
}

// Emits `if (g_time_override_flag == 0) goto orig;` and returns the rel8 patch offset.
size_t EmitTimeOverrideGuard(std::vector<uint8_t>& code) {
    code.insert(code.end(), {0x48, 0xB8});
    EmitU64(code, reinterpret_cast<uintptr_t>(&g_time_override_flag));
    code.insert(code.end(), {0x83, 0x38, 0x00, 0x74, 0x00}); // cmp dword [rax],0; je rel8
    return code.size() - 1;
}

void PatchRel8Here(std::vector<uint8_t>& code, size_t je_off) {
    code[je_off] = static_cast<uint8_t>(code.size() - (je_off + 1));
}

// 1. World::GetTimeScale (0x1402F7DC0)
bool InstallTimeScaleHook(const YsXModHostAPI* api) {
    const char* kPat =
        "48 8B 81 28 E1 01 00 F3 0F 10 81 68 41 02 00 48 8B 00 80 78 19 00 75";
    size_t match_count = 0;
    const uintptr_t hook_addr = api->scan_text("PhotoMode_GetTimeScale", kPat, &match_count);
    if (!hook_addr || match_count != 1) {
        if (api->log_warn) api->log_warn("PHOTOMODE", "AOB_TIME_SKIP", "World::GetTimeScale pattern not unique.");
        return false;
    }

    uint8_t* stub = static_cast<uint8_t*>(api->alloc_near_exec(hook_addr, 4096));
    if (!stub) return false;

    std::vector<uint8_t> code;
    const size_t je_off = EmitTimeOverrideGuard(code);
    code.insert(code.end(), {0x48, 0xB8}); EmitU64(code, reinterpret_cast<uintptr_t>(&g_time_scale_val));
    code.insert(code.end(), {0xF3, 0x0F, 0x10, 0x00, 0xC3}); // movss xmm0, [rax]; ret
    PatchRel8Here(code, je_off);

    const uint8_t expected[7] = {0x48, 0x8B, 0x81, 0x28, 0xE1, 0x01, 0x00};
    code.insert(code.end(), expected, expected + sizeof(expected));
    EmitAbsJump(code, hook_addr + sizeof(expected));

    if (!ysx_util::PatchRelJump(g_api, "photo_mode.GetTimeScale", hook_addr, expected, sizeof(expected), stub, code)) return false;

    g_time_hook_ok.store(true);
    if (api->log_info) {
        char msg[160]{};
        std::snprintf(msg, sizeof(msg), "Installed World::GetTimeScale hook @ 0x%llX",
                      static_cast<unsigned long long>(hook_addr));
        api->log_info("PHOTOMODE", "OK_TIME", msg);
    }
    return true;
}

// 1b. Freeze/slow unscaled raw_dt consumers used by Mana Sense & active world VFX:
//   - ManaSenseController::Update (0x1403431E0): duration timer & periodic pulse VFX spawner
//   - Scene::Update (0x140364510): scene->raw_dt (+0xCB8) & unscaled_time (+0xCD8) read by ManaSenseRenderer/post-FX
//   - World::Update -> EffectMgr::Update call site (0x1402FDEAD): active world effect fade/tween/age (MainMenu untouched)
//   - EffectMgr inv-timescale callback (0x14030D8A0): 0x100000 unscaled VFX obey slow-mo (0.10x/0.25x/0.50x) as well as pause
bool InstallRawDtPrologueHook(const YsXModHostAPI* api, const char* scan_name, const char* patch_name,
                              const char* pattern, const uint8_t* expected, size_t stolen_len) {
    size_t match_count = 0;
    const uintptr_t hook_addr = api->scan_text(scan_name, pattern, &match_count);
    if (!hook_addr || match_count != 1) return false;

    uint8_t* stub = static_cast<uint8_t*>(api->alloc_near_exec(hook_addr, 4096));
    if (!stub) return false;

    std::vector<uint8_t> code;
    const size_t je_off = EmitTimeOverrideGuard(code);
    code.insert(code.end(), {0x48, 0xB8}); EmitU64(code, reinterpret_cast<uintptr_t>(&g_time_scale_val));
    code.insert(code.end(), {0xF3, 0x0F, 0x59, 0x08}); // mulss xmm1, [rax]
    PatchRel8Here(code, je_off);

    code.insert(code.end(), expected, expected + stolen_len);
    EmitAbsJump(code, hook_addr + stolen_len);

    return ysx_util::PatchRelJump(g_api, patch_name, hook_addr, expected, stolen_len, stub, code);
}

bool InstallWorldEffectMgrTimeHook(const YsXModHostAPI* api) {
    if (!YsXCanClaimPatch(api)) return false;
    size_t count = 0;
    const uintptr_t start = api->scan_text(
        "PhotoMode_WorldEffectMgrUpdate",
        "48 8D 8F E0 02 00 00 0F 28 CF E8 ? ? ? ? 4C 8B 07 4D 8B 40 78 41 0F",
        &count);
    if (!start || count != 1) return false;

    const uintptr_t call_site = start + 10;
    const uintptr_t target = ysx_util::ResolveRip(call_site + 5);

    uint8_t* stub = static_cast<uint8_t*>(api->alloc_near_exec(call_site, 4096));
    if (!stub) return false;

    std::vector<uint8_t> code;
    const size_t je_off = EmitTimeOverrideGuard(code);
    code.insert(code.end(), {0x48, 0xB8}); EmitU64(code, reinterpret_cast<uintptr_t>(&g_time_scale_val));
    code.insert(code.end(), {0xF3, 0x0F, 0x59, 0x08}); // mulss xmm1, [rax]
    PatchRel8Here(code, je_off);
    EmitAbsJump(code, target);

    std::memcpy(stub, code.data(), code.size());
    if (!ysx_patch::TightenExecPage(stub, 4096)) return false;

    ysx_patch::PatchTransaction tx;
    tx.Begin();
    if (!api->claim_code_patch(api->mod_id, call_site, 5, "photo_mode.WorldEffectMgrUpdate") ||
        !tx.StageDisp32("photo_mode.WorldEffectMgrUpdate", call_site + 1, call_site + 5,
                        reinterpret_cast<uintptr_t>(stub))) {
        return false;
    }
    return tx.ApplyAll();
}

bool InstallEffectInvTimeScaleHook(const YsXModHostAPI* api) {
    size_t count = 0;
    const uintptr_t hook_addr = api->scan_text(
        "PhotoMode_EffectInvTimeScale",
        "48 83 EC 28 E8 ? ? ? ? F3 0F 10 0D ? ? ? ? 0F 28 D0 0F 2F CA F3 0F 10 05 ? ? ? ? 77 04 F3 0F 5E C2 48 83 C4 28 C3",
        &count);
    if (!hook_addr || count != 1) return false;

    uint8_t expected[9]{};
    std::memcpy(expected, reinterpret_cast<const void*>(hook_addr), sizeof(expected));
    if (expected[0] != 0x48 || expected[1] != 0x83 || expected[2] != 0xEC ||
        expected[3] != 0x28 || expected[4] != 0xE8) {
        return false;
    }
    const uintptr_t get_ts_target = ysx_util::ResolveRip(hook_addr + 9);

    uint8_t* stub = static_cast<uint8_t*>(api->alloc_near_exec(hook_addr, 4096));
    if (!stub) return false;

    std::vector<uint8_t> code;
    const size_t je_off = EmitTimeOverrideGuard(code);
    code.insert(code.end(), {0xB8, 0x00, 0x00, 0x80, 0x3F, 0x66, 0x0F, 0x6E, 0xC0, 0xC3}); // mov eax,1.0f; movd xmm0,eax; ret
    PatchRel8Here(code, je_off);

    code.insert(code.end(), {0x48, 0x83, 0xEC, 0x28, 0x48, 0xB8}); EmitU64(code, get_ts_target);
    code.insert(code.end(), {0xFF, 0xD0}); // call rax (World::GetTimeScale)
    EmitAbsJump(code, hook_addr + 9);

    return ysx_util::PatchRelJump(g_api, "photo_mode.EffectInvTimeScale", hook_addr, expected, sizeof(expected), stub, code);
}

bool InstallManaSenseTimeHooks(const YsXModHostAPI* api) {
    constexpr uint8_t kManaExp[8] = {0x48, 0x8B, 0xC4, 0x53, 0x48, 0x83, 0xEC, 0x70};
    const bool ok_ms = InstallRawDtPrologueHook(
        api, "PhotoMode_ManaSenseUpdate", "photo_mode.ManaSenseUpdate",
        "48 8B C4 53 48 83 EC 70 80 79 08 00 48 8B D9 0F 29 78 D8 0F 28 F9 0F 84",
        kManaExp, sizeof(kManaExp));

    constexpr uint8_t kSceneExp[7] = {0x4C, 0x8B, 0xDC, 0x49, 0x89, 0x5B, 0x10};
    const bool ok_scene = InstallRawDtPrologueHook(
        api, "PhotoMode_SceneRawDt", "photo_mode.SceneRawDt",
        "4C 8B DC 49 89 5B 10 57 48 81 EC A0 00 00 00 45 0F 29 43 E8 45 0F 29 4B D8 45 0F 29 53 C8",
        kSceneExp, sizeof(kSceneExp));

    const bool ok_eff = InstallWorldEffectMgrTimeHook(api);
    const bool ok_inv = InstallEffectInvTimeScaleHook(api);

    g_mana_sense_hook_ok.store(ok_ms && ok_scene && ok_eff && ok_inv);
    if (api->log_info) {
        char msg[128]{};
        std::snprintf(msg, sizeof(msg), "ManaSense/RawDt time hooks: ctrl=%d scene=%d eff=%d inv=%d",
                      ok_ms ? 1 : 0, ok_scene ? 1 : 0, ok_eff ? 1 : 0, ok_inv ? 1 : 0);
        api->log_info("PHOTOMODE", "OK_MANASENSE_TIME", msg);
    }
    return ok_ms && ok_scene && ok_eff && ok_inv;
}

// Keep UI preparation alive. Filter the final gameplay passes only.
using DrawLayerFn=void(__fastcall*)(void*,void*,uint32_t);
DrawLayerFn g_draw_layer=nullptr;
void __fastcall RenderPhotoLayer(void* ui,void* context,uint32_t layer) {
    if (g_hide_hud_flag.load(std::memory_order_relaxed)) {
        switch (layer) {
        case 0: case 1: case 2: case 4: case 11: case 15:
            g_hidden_layers.fetch_or(1u<<layer,std::memory_order_relaxed);
            return;
        }
    }
    g_draw_layer(ui,context,layer);
}

bool InstallHudHideHook(const YsXModHostAPI* api) {
    size_t count=0;
    const uintptr_t addr=api->scan_text("PhotoMode_DrawLayer",
        "48 89 5C 24 18 48 89 74 24 20 57 48 83 EC 60 48 8B 05 ? ? ? ? 48 33 C4 48 89 44 24 50 48 6B 41 40 58 48 8B 59 38",
        &count);
    if (!addr || count!=1) return false;
    constexpr uint8_t expected[]={0x48,0x89,0x5C,0x24,0x18};
    uint8_t* page=static_cast<uint8_t*>(api->alloc_near_exec(addr,4096));
    if (!page) return false;
    std::vector<uint8_t> code;
    auto jump=[&](uintptr_t to){
        code.insert(code.end(),{0xff,0x25,0,0,0,0});
        for (unsigned i=0;i<8;++i) code.push_back(uint8_t(to>>(i*8)));
    };
    jump(reinterpret_cast<uintptr_t>(&RenderPhotoLayer));
    code.resize(64,0xcc);
    g_draw_layer=reinterpret_cast<DrawLayerFn>(page+code.size());
    code.insert(code.end(),expected,expected+sizeof(expected));
    jump(addr+sizeof(expected));
    if (!ysx_util::PatchRelJump(g_api, "photo_mode.DrawLayer", addr, expected, sizeof(expected), page, code)) return false;
    g_hud_hook_ok.store(true);
    if (api->log_info) api->log_info("PHOTOMODE","OK_HUD","Gameplay layer filter active, world camera only");
    return true;
}

// ShipSpeedGauge has an EffectPoint independent of the layout sprites.
// Restrict filtering to the before/after-fade 2D and after-UI calls in CGame::Render.
// Do not intercept scene effects, portraits, main menu or fade transitions.
using UiFxFn=void(__fastcall*)(void*,unsigned,void*,void*,void*,void*);
UiFxFn g_draw_ui_fx=nullptr;

void __fastcall RenderPhotoUiFx(void* renderer,unsigned layer,void* context,void* view,void* color,void* depth) {
    if ((layer==3 || layer==4 || layer==16) && g_hide_hud_flag.load(std::memory_order_relaxed)) {
        g_hidden_fx.fetch_or(1u<<layer,std::memory_order_relaxed);
        return;
    }
    g_draw_ui_fx(renderer,layer,context,view,color,depth);
}

bool InstallUiEffects(const YsXModHostAPI* api) {
    struct Pass { const char* name; const char* pattern; unsigned offset; };
    constexpr Pass passes[]={
        {"PhotoUiBeforeFade","4C 8B C7 49 8B CD 4C 89 64 24 20 BA 03 00 00 00 E8 ? ? ? ? 48 8B 07",16},
        {"PhotoUiAfterFade","4C 8B C7 48 89 5C 24 28 BA 04 00 00 00 4C 89 64 24 20 E8 ? ? ? ? 48 8B 07",18},
        {"PhotoUiAfterAll","4C 8B C7 BA 10 00 00 00 4C 89 64 24 20 49 8B CD E8 ? ? ? ? 48 8B 07",16}
    };
    uintptr_t sites[3]{},draw=0;
    for (size_t i=0;i<3;++i) {
        size_t count=0;
        auto start=api->scan_text(passes[i].name,passes[i].pattern,&count);
        if (!start || count!=1) return false;
        sites[i]=start+passes[i].offset;
        int32_t rel;
        std::memcpy(&rel,reinterpret_cast<const void*>(sites[i]+1),4);
        const auto dest=sites[i]+5+rel;
        if (i && dest!=draw) return false;
        draw=dest;
    }
    if (!YsXCanClaimPatch(api)) return false;
    auto* stub=static_cast<uint8_t*>(api->alloc_near_exec(sites[0],4096));
    if (!stub) return false;
    const uintptr_t target=reinterpret_cast<uintptr_t>(&RenderPhotoUiFx);
    const uint8_t jump[]={0xff,0x25,0,0,0,0};
    std::memcpy(stub,jump,sizeof(jump));
    std::memcpy(stub+sizeof(jump),&target,sizeof(target));
    if (!ysx_patch::TightenExecPage(stub,4096)) return false;
    ysx_patch::PatchTransaction tx;
    tx.Begin();
    for (size_t i=0;i<3;++i) {
        if (!api->claim_code_patch(api->mod_id,sites[i],5,passes[i].name) ||
            !tx.StageDisp32(passes[i].name,sites[i]+1,sites[i]+5,reinterpret_cast<uintptr_t>(stub))) return false;
    }
    g_draw_ui_fx=reinterpret_cast<UiFxFn>(draw);
    return tx.ApplyAll();
}

// Compact status & hotkey HUD rendered via core_ui
void OnRenderPhotoHud(const YsXUiRenderContext* ctx, void* /*user_data*/) {
    if (!ctx || !g_ui) return;
    if (!g_mod_enabled.load(std::memory_order_relaxed)) return;
    if (!g_photo_active.load(std::memory_order_relaxed)) return;
    if (!g_show_overlay.load(std::memory_order_relaxed)) return;

    constexpr int kSurfW = 720;
    constexpr int kSurfH = 96;
    if (!g_surface) {
        g_surface = g_ui->create_surface(kSurfW, kSurfH);
        if (!g_surface) return;
    }

    g_ui->surface_clear(g_surface);
    // Sleek dark translucent backdrop + cyan accent stripe
    g_ui->surface_fill_rect(g_surface, 0, 0, kSurfW, kSurfH, 12, 16, 24, 195);
    g_ui->surface_fill_rect(g_surface, 0, 0, 4, kSurfH, 76, 201, 240, 255);

    const float fov   = g_disp_fov.load(std::memory_order_relaxed);
    const float roll  = g_disp_roll.load(std::memory_order_relaxed);
    const float ts    = g_disp_timescale.load(std::memory_order_relaxed);
    const int   hid   = g_disp_hud_hidden.load(std::memory_order_relaxed);

    const int ui_lang = ysx_util::ResolveUiLang(g_api);

    wchar_t line1[192]{};
    wchar_t line2[160]{};
    const float travel=g_disp_move_multiplier.load(std::memory_order_relaxed);
    const wchar_t* line3 = nullptr;
    if (ui_lang == 1) {
        std::swprintf(line1, 192,
                      L"Photo Mode [%ls Exit]  |  Time: %.2fx  |  HUD: %ls  |  FOV: %.1f°  |  Roll: %.1f°",
                      HasPhotoInput() ? L"F6/Ins/Esc" : photo_keys::label(g_keys.load()), ts, hid ? L"Hidden" : L"Shown", fov, roll);
        std::swprintf(line2,160,L"WASD Move  E/Q Up/Down  RMB/Arrows Look  F7 %.3gx  Shift ×3  Alt ×0.25",travel);
        line3 = L"Z/X Roll  [-/=] or [[/]] FOV  R Reset  P Pause  [,/.] Speed  H HUD  Tab Overlay";
    } else if (ui_lang == 2) {
        std::swprintf(line1, 192,
                      L"フォトモード [%ls終了]  |  時間: %.2fx  |  HUD: %ls  |  FOV: %.1f°  |  Roll: %.1f°",
                      HasPhotoInput() ? L"F6/Ins/Esc" : photo_keys::label(g_keys.load()), ts, hid ? L"非表示" : L"表示", fov, roll);
        std::swprintf(line2,160,L"WASD移動  E/Q上下  右ドラッグ/矢印視点  F7 移動%.3g倍  Shift ×3  Alt ×0.25",travel);
        line3 = L"Z/X傾き  [-/=]/[[/]]画角  Rリセット  P一時停止  [,/.]速度  H HUD  Tab非表示";
    } else {
        std::swprintf(line1, 192,
                      L"拍照模式 [%ls退出]  |  时间: %.2fx  |  HUD: %ls  |  FOV: %.1f°  |  Roll: %.1f°",
                      HasPhotoInput() ? L"F6/Ins/Esc" : photo_keys::label(g_keys.load()), ts, hid ? L"隐藏" : L"显示", fov, roll);
        std::swprintf(line2,160,L"WASD移动  E/空格升  Q/C降  右键/方向键转向  F7 移速%.3g倍  Shift ×3  Alt ×0.25",travel);
        line3 = L"Z/X滚转  [-/=]或[[/]]调FOV  R重置  P暂停  [,/.]慢动作  H切HUD  Tab隐面板";
    }

    g_ui->surface_draw_outlined_text(g_surface, 14, 10, 17, line1, 240, 248, 255, 255, 0);
    g_ui->surface_draw_outlined_text(g_surface, 14, 38, 14, line2, 195, 215, 235, 245, 0);
    g_ui->surface_draw_outlined_text(g_surface, 14, 62, 14, line3, 170, 195, 220, 235, 0);

    const float scale = (std::max)(0.75f, static_cast<float>(ctx->safe_width) / 1920.0f);
    const float x0 = static_cast<float>(ctx->safe_left) + 20.0f * scale;
    const float y0 = static_cast<float>(ctx->safe_top) + 20.0f * scale;
    g_ui->surface_present(ctx, g_surface, x0, y0, x0 + kSurfW * scale, y0 + kSurfH * scale, 1);
}

} // namespace

extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api) {
    if (!api || api->struct_size < offsetof(YsXModHostAPI, register_present_callback) || api->api_version < 1u) {
        return 0;
    }
    g_api = api;
    g_mod_enabled.store(api->initial_enabled != 0, std::memory_order_relaxed);
    g_photo_active.store(false, std::memory_order_relaxed);
    SyncRuntimeFlags();

    if (!AttachCameraService(api)) {
        ysx_util::ReportStatus(api, YSX_MOD_STATUS_FAILED, "缺少 ui_core 的 ysx.camera 服务");
        return 0;
    }
    const bool ok_time = InstallTimeScaleHook(api);
    const bool ok_ms   = ok_time && InstallManaSenseTimeHooks(api);
    const bool ok_hud  = InstallHudHideHook(api);
    const bool ok_fx = ok_hud && InstallUiEffects(api);
    if (ok_fx && api->log_info) api->log_info("PHOTOMODE","UI_FX","2D HUD effect filter ready");
    if (!ok_fx && api->log_warn) api->log_warn("PHOTOMODE","UI_FX_SKIP","2D HUD effects unchanged");

    // Optional core_ui status overlay
    if (const auto* svc = ysx_util::GetService<YsXUiServiceV1>(api, YSX_UI_SERVICE_NAME, YSX_UI_SERVICE_VERSION)) {
        g_ui = svc;
        YsXUiHudLayerDesc desc{};
        desc.struct_size = sizeof(desc);
        desc.mod_id = api->mod_id;
        desc.z_order = 900;
        desc.on_render = &OnRenderPhotoHud;
        desc.user_data = nullptr;
        g_hud_layer_id = g_ui->register_hud_layer(&desc);
    }

    const auto keys=photo_keys::bind(api,&OnHostPhotoHotkey);
    g_keys.store(keys);
    const auto available=keys & photo_keys::Both;
    if(!available)ysx_util::ReportStatus(api,YSX_MOD_STATUS_DEGRADED,"拍照热键不可用，请检查宿主接口和按键冲突");
    else if(available!=photo_keys::Both)
        ysx_util::ReportStatus(api,YSX_MOD_STATUS_DEGRADED,available==photo_keys::F6?"仅 F6 可用，Insert 注册失败":"仅 Insert 可用，F6 注册失败");
    else if(!HasPhotoInput())ysx_util::ReportStatus(api,YSX_MOD_STATUS_DEGRADED,"旧版管理器不支持拍照输入隔离");
    else if(!ok_time || !ok_ms || !ok_hud || !ok_fx)ysx_util::ReportStatus(api,YSX_MOD_STATUS_DEGRADED,"部分辅助Hook(暂停/HUD)跳过");
    else ysx_util::ReportStatus(api,YSX_MOD_STATUS_OK,"按 F6 或 Insert 开关拍照模式");
    return 1;
}

extern "C" __declspec(dllexport) void YsXMod_OnToggle(int enabled) {
    std::lock_guard<std::mutex> lock(g_mode_lock);
    g_mod_enabled.store(enabled != 0, std::memory_order_relaxed);
    if (!enabled) {
        if (HasPhotoInput()) g_api->set_photo_capture(0);
        g_pending_toggle.store(false);
        if (g_photo_active.exchange(false, std::memory_order_relaxed)) {
            g_cam.restore_needed = true;
        }
        g_time_override_flag = 0;
        g_hide_hud_flag = 0;
        g_disp_hud_hidden.store(0, std::memory_order_relaxed);
    }
}

extern "C" __declspec(dllexport) void YsXMod_Shutdown(void) {
    YsXMod_OnToggle(0);
    if (g_ui) {
        if (g_hud_layer_id && g_ui->unregister_hud_layer) {
            g_ui->unregister_hud_layer(g_hud_layer_id);
            g_hud_layer_id = 0;
        }
        if (g_surface && g_ui->destroy_surface) {
            g_ui->destroy_surface(g_surface);
            g_surface = nullptr;
        }
    }
    if (g_cam_svc && g_cam_svc->unregister_by_mod && g_api && g_api->mod_id) {
        g_cam_svc->unregister_by_mod(g_api->mod_id);
        g_cam_cb_handle = 0;
    }
}
