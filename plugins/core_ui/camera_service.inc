// Included by plugins/core_ui/plugin.cpp (inside anonymous namespace).
// Implements the shared "ysx.camera" v1 service owned by ui_core.

namespace camera_core {

using MainCameraUpdateFn   = void(__fastcall*)(void* cam, float dt);
using UpdateMatricesFn     = void(__fastcall*)(void* cam);
using FollowUpdateCoreFn   = void(__fastcall*)(void* follow_cam, float dt, void* input_ctx, uint8_t snap_mode);
using SceneRayCastFn       = void(__fastcall*)(void* scene, const void* ray_desc, void* callback);
using InputBlockQueryFn    = uint8_t(__fastcall*)(void* input_gate, uint32_t mask);
using DxCreatePixelShaderFn = void*(__fastcall*)(void* renderer, const void* bytecode, size_t size);
using DxSetPsCbFn           = int(__fastcall*)(void* cmd_ctx, uint32_t slot, void* buf_wrapper);
using DxExecCmdListFn       = int(__fastcall*)(void* cmd_ctx);

constexpr size_t kDxRendererOffDev = 0xEA7B0; // ID3D11Device*
constexpr size_t kDxRendererOffCtx = 0xEA7B8; // ID3D11DeviceContext* (immediate)
constexpr size_t kDxCmdCtxOffRend  = 0x60;    // DX11Renderer*
constexpr size_t kDxCmdCtxOffD3d   = 0x68;    // ID3D11DeviceContext* (immediate or deferred)

struct alignas(16) OccConeGpuData {
    float eye_en[4];   // cb13[0]: eye.xyz, enabled
    float fwd_maxd[4]; // cb13[1]: fwd.xyz, max_depth
    float params[4];   // cb13[2]: r_near, r_slope, floor_y_cutoff, min_alpha
};
static_assert(sizeof(OccConeGpuData) == 48, "OccConeGpuData must match cb13[3]");

// Verified fdk::Camera (g_world_camera) layout (S1)
constexpr size_t kCamOffEye         = 0x008;
constexpr size_t kCamOffLookAt      = 0x018;
constexpr size_t kCamOffUp          = 0x028;
constexpr size_t kCamOffShakenEye   = 0x128;
constexpr size_t kCamOffShakenLook  = 0x138;
constexpr size_t kCamOffShakeOffset = 0x148;
constexpr size_t kCamOffFov         = 0x1B8;
constexpr size_t kCamOffRoll        = 0x1C8;
constexpr size_t kCamOffDirtyFlag   = 0x1D8;
constexpr size_t kCamOffShakeDeltas = 0x1E0;
constexpr size_t kCamOffProjShift   = 0x1F8;
constexpr size_t kCamOffBlendDur    = 0xE30; // float > 0 while blending between cameras
constexpr size_t kCamOffActiveProxy = 0xE40; // CameraProxy* currently driving g_world_camera

// Verified CFollowCameraActor & CBaseActor offsets (S1)
constexpr size_t kActorOffPos        = 0x0F0;
constexpr size_t kFollowOffAutoBlend = 0x7B0; // float: 0.5 default, 1.0 = no auto-follow
constexpr size_t kFollowOffBaseDist  = 0x7D0; // float: base follow distance
constexpr size_t kFollowOffZoomScale = 0x7D4; // float: zoom scale (0.5..3.0)
constexpr size_t kFollowOffTarget    = 0x810;
constexpr size_t kFollowOffLookAt    = 0x830;
constexpr size_t kFollowOffRotVel    = 0x840; // float[4]: input rotation velocity
constexpr size_t kFollowOffTargetMod = 0x8A4;
constexpr size_t kFollowOffCamComp   = 0x8B0; // CameraComponent*
constexpr size_t kCamCompOffName     = 0x078; // const char* ("MainFollowCamera", "BoardFollowCamera", ...)
constexpr size_t kCamCompOffProxy    = 0x188; // CameraProxy* owned by this follow camera

// Verified g_app & player offsets (S1)
constexpr size_t kAppOffMapStateBase  = 0x1128;  // int32[slot*3]: CMapMenu active state
constexpr size_t kAppOffMapStateIdx   = 0x115C;  // int32: current slot index
constexpr size_t kAppOffMsgLogState   = 0x2250;  // int32: CMsgLogMenu active state
constexpr size_t kAppOffPlayer        = 0x20140;
constexpr size_t kAppOffInputGate     = 0x24558;
constexpr size_t kAppOffMenuStateBase = 0x27460; // int32[slot*3]: pause/fullscreen menu state
constexpr size_t kAppOffMenuStateIdx  = 0x27494; // int32: current slot index
constexpr size_t kPlayerOffLockPtr    = 0x1428;
constexpr size_t kPlayerOffLockFlag   = 0x1455;

struct alignas(16) EngineRayDesc {
    uintptr_t vtbl;
    float     start[4];       // +0x08..+0x17
    float     end[4];         // +0x18..+0x27
    uint32_t  mask;           // +0x28
    uint32_t  flags;          // +0x2C
};
static_assert(offsetof(EngineRayDesc, start) == 0x08, "EngineRayDesc::start offset");
static_assert(offsetof(EngineRayDesc, end) == 0x18, "EngineRayDesc::end offset");
static_assert(offsetof(EngineRayDesc, mask) == 0x28, "EngineRayDesc::mask offset");

struct alignas(16) EngineRayCallback {
    uint8_t raw[0xE0];
};

ysx_camera::Arbiter      g_arbiter;
ysx_patch::PatchTransaction g_cam_tx;
std::atomic<uint32_t>    g_caps{0};
std::atomic<bool>        g_ready{false};

MainCameraUpdateFn   g_orig_main_update = nullptr;
FollowUpdateCoreFn   g_orig_follow_update = nullptr;
SceneRayCastFn       g_scene_raycast = nullptr;

DxCreatePixelShaderFn g_orig_dx_create_ps = nullptr;
DxSetPsCbFn           g_orig_dx_set_ps_cb = nullptr;
DxExecCmdListFn       g_orig_dx_exec_cmdlist = nullptr;

std::mutex                         g_occ_cb_mtx;
std::mutex                         g_occ_data_mtx;
std::atomic<ID3D11Buffer*>         g_occ_cb{nullptr};
std::atomic<ID3D11DeviceContext*>  g_occ_imm_ctx{nullptr};
std::atomic<uint64_t>              g_occ_seq{1};
std::atomic<uint64_t>              g_occ_uploaded_seq{0};
std::atomic<uint32_t>              g_occ_patched_ps_count{0};
std::atomic<bool>                  g_occ_logged_bind{false};
std::atomic<bool>                  g_occ_logged_upload{false};
OccConeGpuData                     g_occ_data{};

void*     g_world_camera = nullptr;
void**    g_app_ptr_slot = nullptr;
void**    g_scene_ptr_slot = nullptr;
uintptr_t g_ray_cb_vtbl = 0;
uintptr_t g_ray_desc_vtbl = 0;

std::atomic<void*>     g_last_follow_cam{nullptr};
std::atomic<ULONGLONG> g_last_follow_tick{0};
std::atomic<uint8_t>   g_last_follow_snap{0};

// Unmodified vanilla pose snapshot so MAIN_POST render overrides never feed back into
// MainCamera::Update's previous-frame LerpCamera/wall-raycast state on the next frame.
struct SavedVanillaCam {
    float eye[3]{};
    float look_at[3]{};
    float up[3]{};
    float shaken_eye[3]{};
    float shaken_look[3]{};
    float fov = 0.0f;
    float roll = 0.0f;
    float applied_eye[3]{};
    float applied_look[3]{};
    bool  valid = false;
    bool  post_applied = false;
} g_vanilla_cam;

inline bool Vec3Near(const float a[3], const float b[3]) {
    return std::fabs(a[0] - b[0]) < 1e-4f &&
           std::fabs(a[1] - b[1]) < 1e-4f &&
           std::fabs(a[2] - b[2]) < 1e-4f;
}

inline void CaptureVanillaWorldCam(const uint8_t* cam) {
    std::memcpy(g_vanilla_cam.eye, cam + kCamOffEye, sizeof(g_vanilla_cam.eye));
    std::memcpy(g_vanilla_cam.look_at, cam + kCamOffLookAt, sizeof(g_vanilla_cam.look_at));
    std::memcpy(g_vanilla_cam.up, cam + kCamOffUp, sizeof(g_vanilla_cam.up));
    std::memcpy(g_vanilla_cam.shaken_eye, cam + kCamOffShakenEye, sizeof(g_vanilla_cam.shaken_eye));
    std::memcpy(g_vanilla_cam.shaken_look, cam + kCamOffShakenLook, sizeof(g_vanilla_cam.shaken_look));
    std::memcpy(&g_vanilla_cam.fov, cam + kCamOffFov, sizeof(float));
    std::memcpy(&g_vanilla_cam.roll, cam + kCamOffRoll, sizeof(float));
    g_vanilla_cam.valid = true;
    g_vanilla_cam.post_applied = false;
}

inline void RestoreVanillaBeforeUpdate(uint8_t* cam) {
    if (!g_vanilla_cam.valid || !g_vanilla_cam.post_applied) return;
    float cur_eye[3]{}, cur_look[3]{};
    std::memcpy(cur_eye, cam + kCamOffEye, sizeof(cur_eye));
    std::memcpy(cur_look, cam + kCamOffLookAt, sizeof(cur_look));
    // Only restore if no external script/teleport/cutscene wrote to g_world_camera between frames.
    if (Vec3Near(cur_eye, g_vanilla_cam.applied_eye) && Vec3Near(cur_look, g_vanilla_cam.applied_look)) {
        std::memcpy(cam + kCamOffEye, g_vanilla_cam.eye, sizeof(g_vanilla_cam.eye));
        std::memcpy(cam + kCamOffLookAt, g_vanilla_cam.look_at, sizeof(g_vanilla_cam.look_at));
        std::memcpy(cam + kCamOffUp, g_vanilla_cam.up, sizeof(g_vanilla_cam.up));
        std::memcpy(cam + kCamOffShakenEye, g_vanilla_cam.shaken_eye, sizeof(g_vanilla_cam.shaken_eye));
        std::memcpy(cam + kCamOffShakenLook, g_vanilla_cam.shaken_look, sizeof(g_vanilla_cam.shaken_look));
        std::memcpy(cam + kCamOffFov, &g_vanilla_cam.fov, sizeof(float));
        std::memcpy(cam + kCamOffRoll, &g_vanilla_cam.roll, sizeof(float));
    }
    g_vanilla_cam.post_applied = false;
}

using ysx_util::IsPlausiblePtr;
using ysx_util::ResolveRip;

inline void* SafeReadPtr(void* const* slot) {
    if (!IsPlausiblePtr(slot)) return nullptr;
    void* val = *slot;
    return IsPlausiblePtr(val) ? val : nullptr;
}

void* GetActivePlayer() {
    void* app = SafeReadPtr(g_app_ptr_slot);
    if (!app) return nullptr;
    auto* bytes = static_cast<uint8_t*>(app);
    return SafeReadPtr(reinterpret_cast<void**>(bytes + kAppOffPlayer));
}

void* GetActiveLockOnTarget(void* player, bool* out_active) {
    if (out_active) *out_active = false;
    if (!IsPlausiblePtr(player)) return nullptr;
    auto* bytes = static_cast<uint8_t*>(player);
    void* target = SafeReadPtr(reinterpret_cast<void**>(bytes + kPlayerOffLockPtr));
    const uint8_t flag = bytes[kPlayerOffLockFlag];
    if (target && flag != 0) {
        if (out_active) *out_active = true;
        return target;
    }
    return nullptr;
}

bool IsCameraInputBlocked() {
    void* app = SafeReadPtr(g_app_ptr_slot);
    if (!app) return true;
    const auto* ab = static_cast<const uint8_t*>(app);

    // Block gameplay camera mods while CMapMenu, CMsgLogMenu, or fullscreen pause menus are open.
    int32_t map_idx = 0;
    std::memcpy(&map_idx, ab + kAppOffMapStateIdx, sizeof(map_idx));
    if (map_idx >= 0 && map_idx < 4) {
        int32_t map_state = 0;
        std::memcpy(&map_state, ab + kAppOffMapStateBase + static_cast<size_t>(map_idx) * 12u, sizeof(map_state));
        if (map_state != 0) return true;
    }
    int32_t msglog_state = 0;
    std::memcpy(&msglog_state, ab + kAppOffMsgLogState, sizeof(msglog_state));
    if (msglog_state != 0) return true;

    int32_t menu_idx = 0;
    std::memcpy(&menu_idx, ab + kAppOffMenuStateIdx, sizeof(menu_idx));
    if (menu_idx >= 0 && menu_idx < 4) {
        int32_t menu_state = 0;
        std::memcpy(&menu_state, ab + kAppOffMenuStateBase + static_cast<size_t>(menu_idx) * 12u, sizeof(menu_state));
        if (menu_state != 0) return true;
    }

    auto* gate = static_cast<uint8_t*>(app) + kAppOffInputGate;
    void** vtbl = *reinterpret_cast<void***>(gate);
    if (!IsPlausiblePtr(vtbl) || !IsPlausiblePtr(vtbl[1])) return false;
    auto query = reinterpret_cast<InputBlockQueryFn>(vtbl[1]);
    return (query(gate, 3u) != 0) || (query(gate, 1u) != 0);
}

bool IsFollowCameraActiveOwner(void* follow_cam) {
    if (!IsPlausiblePtr(follow_cam) || !IsPlausiblePtr(g_world_camera)) return false;
    const auto* cam = static_cast<const uint8_t*>(g_world_camera);
    float blend_dur = 0.0f;
    std::memcpy(&blend_dur, cam + kCamOffBlendDur, sizeof(float));
    if (blend_dur > 0.0f) return false; // actively blending between cameras (e.g. fishing/board/cutscene)

    void* active_proxy = SafeReadPtr(reinterpret_cast<void* const*>(cam + kCamOffActiveProxy));
    if (!active_proxy) return false;

    void* comp = SafeReadPtr(reinterpret_cast<void* const*>(
        static_cast<const uint8_t*>(follow_cam) + kFollowOffCamComp));
    if (!comp) return false;

    void* fc_proxy = SafeReadPtr(reinterpret_cast<void* const*>(
        static_cast<const uint8_t*>(comp) + kCamCompOffProxy));
    return (fc_proxy != nullptr && fc_proxy == active_proxy);
}

void CallOriginalMainUpdate(void* cam, float dt) {
    if (g_orig_main_update) g_orig_main_update(cam, dt);
}

int Svc_SetPixelOcclusionCone(const YsXCameraOcclusionCone* cone);

void __fastcall Hook_MainCameraUpdate(void* cam, float dt) {
    if (!g_orig_main_update) return;
    if (!g_ready.load(std::memory_order_acquire) || !cam || cam != g_world_camera) {
        g_orig_main_update(cam, dt);
        return;
    }

    YsXCameraCallbackContext ctx{};
    ctx.struct_size = sizeof(ctx);
    ctx.dt = dt;
    ctx.world_camera = cam;
    ctx.follow_camera = g_last_follow_cam.load(std::memory_order_relaxed);
    ctx.snap_mode = g_last_follow_snap.load(std::memory_order_relaxed);
    ctx.call_original_main_update = &CallOriginalMainUpdate;

    const bool was_exclusive = g_arbiter.IsExclusiveActive();
    if (g_arbiter.DispatchExclusive(ctx)) {
        g_vanilla_cam.valid = false;
        g_vanilla_cam.post_applied = false;
        if (!was_exclusive) {
            Svc_SetPixelOcclusionCone(nullptr);
            YsXCameraCallbackContext notify = ctx;
            notify.follow_camera = nullptr;
            notify.input_context = nullptr;
            notify.exclusive_active = 1u;
            g_arbiter.DispatchStage(YSX_CAMERA_STAGE_FOLLOW_PRE, notify);
        }
        return;
    }

    auto* cam_bytes = static_cast<uint8_t*>(cam);
    RestoreVanillaBeforeUpdate(cam_bytes);
    g_orig_main_update(cam, dt);
    CaptureVanillaWorldCam(cam_bytes);
    g_arbiter.DispatchStage(YSX_CAMERA_STAGE_MAIN_POST, ctx);
}

void __fastcall Hook_FollowCameraUpdateCore(void* follow_cam, float dt, void* input_ctx, uint8_t snap_mode) {
    if (!g_orig_follow_update) return;
    if (!g_ready.load(std::memory_order_acquire) || !follow_cam) {
        g_orig_follow_update(follow_cam, dt, input_ctx, snap_mode);
        return;
    }

    // Background CFollowCameraActors (e.g. MainFollowCamera while fishing or riding Mana Board)
    // still tick UpdateCore even when another camera owns g_world_camera. Ignore non-owners so
    // gameplay camera mods never interfere with fishing/event cameras or thrash between Main & Board.
    if (!IsFollowCameraActiveOwner(follow_cam)) {
        g_orig_follow_update(follow_cam, dt, input_ctx, snap_mode);
        return;
    }

    g_last_follow_cam.store(follow_cam, std::memory_order_relaxed);
    g_last_follow_tick.store(GetTickCount64(), std::memory_order_relaxed);
    g_last_follow_snap.store(snap_mode, std::memory_order_relaxed);

    YsXCameraCallbackContext ctx{};
    ctx.struct_size = sizeof(ctx);
    ctx.dt = dt;
    ctx.world_camera = g_world_camera;
    ctx.follow_camera = follow_cam;
    ctx.input_context = input_ctx;
    ctx.snap_mode = snap_mode;
    ctx.exclusive_active = g_arbiter.IsExclusiveActive() ? 1u : 0u;
    ctx.call_original_main_update = &CallOriginalMainUpdate;

    if (!ctx.exclusive_active) {
        g_arbiter.DispatchStage(YSX_CAMERA_STAGE_FOLLOW_PRE, ctx);
    }

    g_orig_follow_update(follow_cam, dt, input_ctx, snap_mode);

    ctx.exclusive_active = g_arbiter.IsExclusiveActive() ? 1u : 0u;
    if (!ctx.exclusive_active) {
        g_arbiter.DispatchStage(YSX_CAMERA_STAGE_FOLLOW_POST, ctx);
    }
}

void EnsureOccConstantBuffer(void* renderer) {
    if (!IsPlausiblePtr(renderer) || g_occ_cb.load(std::memory_order_acquire) != nullptr) return;
    std::lock_guard<std::mutex> lk(g_occ_cb_mtx);
    if (g_occ_cb.load(std::memory_order_relaxed) != nullptr) return;
    auto* rb = static_cast<const uint8_t*>(renderer);
    auto* dev = *reinterpret_cast<ID3D11Device* const*>(rb + kDxRendererOffDev);
    auto* imm = *reinterpret_cast<ID3D11DeviceContext* const*>(rb + kDxRendererOffCtx);
    if (!IsPlausiblePtr(dev)) return;
    if (IsPlausiblePtr(imm)) g_occ_imm_ctx.store(imm, std::memory_order_release);

    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = sizeof(OccConeGpuData);
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    OccConeGpuData init_zero{};
    D3D11_SUBRESOURCE_DATA init_data{&init_zero, 0, 0};
    ID3D11Buffer* buf = nullptr;
    if (SUCCEEDED(dev->CreateBuffer(&desc, &init_data, &buf)) && buf) {
        g_occ_cb.store(buf, std::memory_order_release);
    }
}

void MaybeUploadOccCbOnImmediate(ID3D11DeviceContext* imm_ctx) {
    if (!IsPlausiblePtr(imm_ctx)) return;
    const uint64_t seq = g_occ_seq.load(std::memory_order_acquire);
    if (seq == g_occ_uploaded_seq.load(std::memory_order_relaxed)) return;
    ID3D11Buffer* cb = g_occ_cb.load(std::memory_order_acquire);
    if (!cb) return;
    OccConeGpuData snap{};
    {
        std::lock_guard<std::mutex> lk(g_occ_data_mtx);
        snap = g_occ_data;
    }
    imm_ctx->UpdateSubresource(cb, 0, nullptr, &snap, 0, 0);
    g_occ_uploaded_seq.store(seq, std::memory_order_release);
    if (snap.eye_en[3] > 0.5f && !g_occ_logged_upload.exchange(true, std::memory_order_relaxed)) {
        char msg[160]{};
        std::snprintf(msg, sizeof(msg),
                      "First active cb13 uploaded (eye=%.1f,%.1f,%.1f max_d=%.2f r_near=%.2f patched_ps=%u).",
                      snap.eye_en[0], snap.eye_en[1], snap.eye_en[2],
                      snap.fwd_maxd[3], snap.params[0],
                      g_occ_patched_ps_count.load(std::memory_order_relaxed));
        LogInfo("GPU_OCC_UPLOAD", msg);
    }
}

void* __fastcall Hook_DxCreatePixelShader(void* renderer, const void* bytecode, size_t size) {
    if (!g_orig_dx_create_ps) return nullptr;
    EnsureOccConstantBuffer(renderer);
    if (g_ready.load(std::memory_order_acquire) && bytecode && size >= 36u) {
        std::vector<uint8_t> patched;
        if (dxbc_occlusion::TryPatchPixelShader(bytecode, size, patched)) {
            void* ps = g_orig_dx_create_ps(renderer, patched.data(), patched.size());
            if (ps) {
                if (g_occ_patched_ps_count.fetch_add(1u, std::memory_order_relaxed) == 0u) {
                    LogInfo("GPU_OCC_ACTIVE", "Option B GPU pixel-occlusion active (first map#/basic# PS patched).");
                }
                return ps;
            }
        }
    }
    return g_orig_dx_create_ps(renderer, bytecode, size);
}

int __fastcall Hook_DxSetPsCb(void* cmd_ctx, uint32_t slot, void* buf_wrapper) {
    if (!g_orig_dx_set_ps_cb) return 0;
    if (slot == 13u && g_ready.load(std::memory_order_acquire)) {
        ID3D11Buffer* cb = g_occ_cb.load(std::memory_order_acquire);
        if (cb && IsPlausiblePtr(cmd_ctx)) {
            auto* d3d = *reinterpret_cast<ID3D11DeviceContext* const*>(
                static_cast<const uint8_t*>(cmd_ctx) + kDxCmdCtxOffD3d);
            if (IsPlausiblePtr(d3d)) d3d->PSSetConstantBuffers(13u, 1u, &cb);
            return 0;
        }
    }
    const int res = g_orig_dx_set_ps_cb(cmd_ctx, slot, buf_wrapper);
    if (slot == 0u && buf_wrapper != nullptr && g_ready.load(std::memory_order_acquire)) {
        ID3D11Buffer* cb = g_occ_cb.load(std::memory_order_acquire);
        if (cb && IsPlausiblePtr(cmd_ctx)) {
            auto* d3d = *reinterpret_cast<ID3D11DeviceContext* const*>(
                static_cast<const uint8_t*>(cmd_ctx) + kDxCmdCtxOffD3d);
            if (IsPlausiblePtr(d3d)) {
                if (d3d == g_occ_imm_ctx.load(std::memory_order_relaxed)) {
                    MaybeUploadOccCbOnImmediate(d3d);
                }
                d3d->PSSetConstantBuffers(13u, 1u, &cb);
                if (!g_occ_logged_bind.exchange(true, std::memory_order_relaxed)) {
                    LogInfo("GPU_OCC_BIND", "First cb13 bound on PS context alongside cb0.");
                }
            }
        }
    }
    return res;
}

int __fastcall Hook_DxExecCmdList(void* cmd_ctx) {
    if (!g_orig_dx_exec_cmdlist) return 0;
    if (g_ready.load(std::memory_order_acquire) && IsPlausiblePtr(cmd_ctx)) {
        auto* renderer = *reinterpret_cast<void* const*>(
            static_cast<const uint8_t*>(cmd_ctx) + kDxCmdCtxOffRend);
        if (IsPlausiblePtr(renderer)) {
            auto* imm = *reinterpret_cast<ID3D11DeviceContext* const*>(
                static_cast<const uint8_t*>(renderer) + kDxRendererOffCtx);
            if (IsPlausiblePtr(imm)) {
                g_occ_imm_ctx.store(imm, std::memory_order_relaxed);
                MaybeUploadOccCbOnImmediate(imm);
            }
        }
    }
    return g_orig_dx_exec_cmdlist(cmd_ctx);
}

bool StageJumpHookReloc(const YsXModHostAPI* api, uintptr_t hook_addr, size_t len,
                        int rip_disp_off, uintptr_t hook_fn, uintptr_t* out_orig, const char* tag) {
    void* orig = nullptr;
    if (!ysx_util::StageNearDetour(api, g_cam_tx, tag, hook_addr, len,
                                   reinterpret_cast<void*>(hook_fn), &orig, rip_disp_off)) {
        return false;
    }
    *out_orig = reinterpret_cast<uintptr_t>(orig);
    return true;
}

bool StageJumpHook(const YsXModHostAPI* api, uintptr_t hook_addr, const uint8_t* expected, size_t len,
                   uintptr_t hook_fn, uintptr_t* out_orig, const char* tag) {
    if (!expected || len < 5 || std::memcmp(reinterpret_cast<const void*>(hook_addr), expected, len) != 0) {
        return false;
    }
    return StageJumpHookReloc(api, hook_addr, len, -1, hook_fn, out_orig, tag);
}

uint32_t Svc_GetCapabilities() {
    return g_caps.load(std::memory_order_acquire);
}

uint64_t Svc_RegisterCallback(const YsXCameraCallbackDesc* desc) {
    return g_arbiter.Register(desc);
}

int Svc_UnregisterCallback(uint64_t handle) {
    return g_arbiter.Unregister(handle);
}

void Svc_UnregisterByMod(const char* mod_id) {
    g_arbiter.UnregisterByMod(mod_id);
}

int Svc_IsExclusiveActive() {
    return g_arbiter.IsExclusiveActive() ? 1 : 0;
}

int Svc_GetSnapshot(YsXCameraSnapshot* out) {
    if (!out || out->struct_size < sizeof(YsXCameraSnapshot)) return 0;
    const uint32_t sz = out->struct_size;
    std::memset(out, 0, sizeof(YsXCameraSnapshot));
    out->struct_size = sz;

    out->world_camera = g_world_camera;
    void* follow = g_last_follow_cam.load(std::memory_order_relaxed);
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG last = g_last_follow_tick.load(std::memory_order_relaxed);
    const bool follow_fresh = (follow != nullptr && last != 0 && (now - last) <= 200ULL &&
                               IsFollowCameraActiveOwner(follow));
    out->follow_camera = follow_fresh ? follow : nullptr;
    out->follow_active = follow_fresh ? 1u : 0u;
    out->follow_snap_mode = g_last_follow_snap.load(std::memory_order_relaxed);
    out->exclusive_active = g_arbiter.IsExclusiveActive() ? 1u : 0u;

    if (follow_fresh && IsPlausiblePtr(follow)) {
        std::memcpy(&out->follow_target_mode,
                    static_cast<const uint8_t*>(follow) + kFollowOffTargetMod, sizeof(int32_t));
    }

    void* player = GetActivePlayer();
    out->player_actor = player;
    bool in_lock = false;
    out->lock_on_actor = GetActiveLockOnTarget(player, &in_lock);
    out->in_lock_on = in_lock ? 1u : 0u;
    out->input_blocked = IsCameraInputBlocked() ? 1u : 0u;
    out->scene = SafeReadPtr(g_scene_ptr_slot);

    if (IsPlausiblePtr(g_world_camera)) {
        const auto* cam = static_cast<const uint8_t*>(g_world_camera);
        std::memcpy(out->pose.eye, cam + kCamOffEye, sizeof(out->pose.eye));
        std::memcpy(out->pose.look_at, cam + kCamOffLookAt, sizeof(out->pose.look_at));
        std::memcpy(out->pose.up, cam + kCamOffUp, sizeof(out->pose.up));
        std::memcpy(&out->pose.fov, cam + kCamOffFov, sizeof(float));
        std::memcpy(&out->pose.roll, cam + kCamOffRoll, sizeof(float));
    }
    return 1;
}

int Svc_ApplyWorldCameraPose(const YsXCameraPose* pose, int clear_shake, int rebuild_matrices) {
    if (!pose || !IsPlausiblePtr(g_world_camera)) return 0;
    auto* cam = static_cast<uint8_t*>(g_world_camera);
    std::memcpy(cam + kCamOffEye, pose->eye, sizeof(pose->eye));
    std::memcpy(cam + kCamOffLookAt, pose->look_at, sizeof(pose->look_at));
    std::memcpy(cam + kCamOffUp, pose->up, sizeof(pose->up));
    if (pose->fov > 0.05f && pose->fov < 140.0f) {
        std::memcpy(cam + kCamOffFov, &pose->fov, sizeof(float));
    }
    std::memcpy(cam + kCamOffRoll, &pose->roll, sizeof(float));
    if (clear_shake) {
        const float zeros[5]{};
        std::memcpy(cam + kCamOffShakeOffset, zeros, sizeof(float) * 3);
        std::memcpy(cam + kCamOffShakeDeltas, zeros, sizeof(float) * 5);
        std::memcpy(cam + kCamOffProjShift, zeros, sizeof(float) * 3);
    }
    // Keep shaken_eye (+0x128) & shaken_look_at (+0x138) coherent with eye/look_at + shake_offset.
    float shake[3]{};
    std::memcpy(shake, cam + kCamOffShakeOffset, sizeof(shake));
    const float se[3] = {pose->eye[0] + shake[0], pose->eye[1] + shake[1], pose->eye[2] + shake[2]};
    const float sl[3] = {pose->look_at[0] + shake[0], pose->look_at[1] + shake[1], pose->look_at[2] + shake[2]};
    std::memcpy(cam + kCamOffShakenEye, se, sizeof(se));
    std::memcpy(cam + kCamOffShakenLook, sl, sizeof(sl));
    if (g_vanilla_cam.valid) {
        std::memcpy(g_vanilla_cam.applied_eye, pose->eye, sizeof(g_vanilla_cam.applied_eye));
        std::memcpy(g_vanilla_cam.applied_look, pose->look_at, sizeof(g_vanilla_cam.applied_look));
        g_vanilla_cam.post_applied = true;
    }
    if (rebuild_matrices) {
        void** vtbl = *reinterpret_cast<void***>(g_world_camera);
        if (IsPlausiblePtr(vtbl) && IsPlausiblePtr(vtbl[2])) {
            reinterpret_cast<UpdateMatricesFn>(vtbl[2])(g_world_camera);
        }
        cam[kCamOffDirtyFlag] = 0;
    }
    return 1;
}

int Svc_Raycast(const float start[3], const float end[3], void* ignore_actor,
                uint32_t mask, YsXCameraRayHit* out_hit) {
    if (!start || !end || !out_hit) return 0;
    std::memset(out_hit, 0, sizeof(*out_hit));
    if (!g_scene_raycast || !g_ray_cb_vtbl || !g_ray_desc_vtbl) return 0;
    void* scene = SafeReadPtr(g_scene_ptr_slot);
    if (!scene) return 0;

    EngineRayCallback cb{};
    std::memset(&cb, 0, sizeof(cb));
    std::memcpy(cb.raw + 0x00, &g_ray_cb_vtbl, sizeof(uintptr_t));
    std::memcpy(cb.raw + 0x08, &ignore_actor, sizeof(void*));
    std::memcpy(cb.raw + 0x10, &scene, sizeof(void*));
    std::memcpy(cb.raw + 0x18, start, sizeof(float) * 3);
    const float max_dist_sq = 1.0e8f;
    std::memcpy(cb.raw + 0x90, &max_dist_sq, sizeof(float));

    EngineRayDesc desc{};
    desc.vtbl = g_ray_desc_vtbl;
    desc.start[0] = start[0]; desc.start[1] = start[1]; desc.start[2] = start[2]; desc.start[3] = 0.0f;
    desc.end[0]   = end[0];   desc.end[1]   = end[1];   desc.end[2]   = end[2];   desc.end[3]   = 0.0f;
    desc.mask  = mask ? mask : 4u;
    desc.flags = 7u;

    g_scene_raycast(scene, &desc, &cb);

    out_hit->hit = cb.raw[0x94];
    if (out_hit->hit) {
        float dist_sq = 0.0f;
        std::memcpy(&dist_sq, cb.raw + 0x90, sizeof(float));
        out_hit->distance = dist_sq > 0.0f ? std::sqrt(dist_sq) : 0.0f;
        std::memcpy(out_hit->pos, cb.raw + 0x28, sizeof(out_hit->pos));
        std::memcpy(out_hit->normal, cb.raw + 0x38, sizeof(out_hit->normal));
        std::memcpy(&out_hit->hit_node, cb.raw + 0x60, sizeof(void*));
        std::memcpy(&out_hit->hit_collider, cb.raw + 0x78, sizeof(void*));
    }
    return 1;
}

int Svc_SetPixelOcclusionCone(const YsXCameraOcclusionCone* cone) {
    if ((g_caps.load(std::memory_order_acquire) & YSX_CAMERA_CAP_PIXEL_OCCLUSION) == 0) {
        return 0;
    }
    OccConeGpuData next{};
    if (cone && cone->struct_size >= sizeof(YsXCameraOcclusionCone) && cone->enabled != 0u) {
        const bool ok =
            std::isfinite(cone->eye[0]) && std::isfinite(cone->eye[1]) && std::isfinite(cone->eye[2]) &&
            std::isfinite(cone->forward[0]) && std::isfinite(cone->forward[1]) && std::isfinite(cone->forward[2]) &&
            std::isfinite(cone->max_depth) && std::isfinite(cone->r_near) && std::isfinite(cone->r_slope) &&
            std::isfinite(cone->floor_y_cutoff) && std::isfinite(cone->min_alpha) &&
            cone->max_depth > 0.10f;
        if (ok) {
            next.eye_en[0] = cone->eye[0];
            next.eye_en[1] = cone->eye[1];
            next.eye_en[2] = cone->eye[2];
            next.eye_en[3] = 1.0f;
            next.fwd_maxd[0] = cone->forward[0];
            next.fwd_maxd[1] = cone->forward[1];
            next.fwd_maxd[2] = cone->forward[2];
            next.fwd_maxd[3] = cone->max_depth;
            next.params[0] = std::clamp(cone->r_near, 0.25f, 6.0f);
            next.params[1] = std::clamp(cone->r_slope, -2.0f, 2.0f);
            next.params[2] = cone->floor_y_cutoff;
            next.params[3] = std::clamp(cone->min_alpha, 0.0f, 0.95f);
        }
    }
    {
        std::lock_guard<std::mutex> lk(g_occ_data_mtx);
        if (std::memcmp(&g_occ_data, &next, sizeof(next)) == 0) return 1;
        g_occ_data = next;
    }
    g_occ_seq.fetch_add(1u, std::memory_order_release);
    return 1;
}

int GetFollowParamsInner(void* follow_camera, void* player, YsXCameraFollowParams* out) {
    __try {
        const auto* fc = static_cast<const uint8_t*>(follow_camera);
        std::memcpy(out->eye, fc + kActorOffPos, sizeof(out->eye));
        std::memcpy(out->look_at, fc + kFollowOffLookAt, sizeof(out->look_at));
        std::memcpy(out->target, fc + kFollowOffTarget, sizeof(out->target));
        std::memcpy(out->rot_vel, fc + kFollowOffRotVel, sizeof(out->rot_vel));
        std::memcpy(&out->base_dist, fc + kFollowOffBaseDist, sizeof(float));
        std::memcpy(&out->zoom_scale, fc + kFollowOffZoomScale, sizeof(float));
        std::memcpy(&out->auto_blend, fc + kFollowOffAutoBlend, sizeof(float));

        if (IsPlausiblePtr(player)) {
            std::memcpy(out->player_pos, static_cast<const uint8_t*>(player) + kActorOffPos, sizeof(out->player_pos));
            out->has_player_pos = 1u;
        }

        void* comp = nullptr;
        std::memcpy(&comp, fc + kFollowOffCamComp, sizeof(comp));
        if (IsPlausiblePtr(comp)) {
            const char* cname = nullptr;
            std::memcpy(&cname, static_cast<const uint8_t*>(comp) + kCamCompOffName, sizeof(cname));
            if (IsPlausiblePtr(cname)) {
                size_t n = 0;
                while (n + 1 < sizeof(out->cam_name) && cname[n] != '\0') {
                    out->cam_name[n] = cname[n];
                    ++n;
                }
                out->cam_name[n] = '\0';
            }
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

int Svc_GetFollowParams(void* follow_camera, YsXCameraFollowParams* out_params) {
    if (!IsPlausiblePtr(follow_camera) || !out_params || out_params->struct_size < sizeof(YsXCameraFollowParams)) {
        return 0;
    }
    const uint32_t sz = out_params->struct_size;
    std::memset(out_params, 0, sizeof(YsXCameraFollowParams));
    out_params->struct_size = sz;
    return GetFollowParamsInner(follow_camera, GetActivePlayer(), out_params);
}

int SetFollowAutoBlendInner(void* follow_camera, float blend, float* out_prev) {
    __try {
        auto* fc = static_cast<uint8_t*>(follow_camera);
        if (out_prev) {
            std::memcpy(out_prev, fc + kFollowOffAutoBlend, sizeof(float));
        }
        std::memcpy(fc + kFollowOffAutoBlend, &blend, sizeof(float));
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

int Svc_SetFollowAutoBlend(void* follow_camera, float blend, float* out_prev) {
    if (!IsPlausiblePtr(follow_camera) || !std::isfinite(blend)) return 0;
    return SetFollowAutoBlendInner(follow_camera, blend, out_prev);
}

const YsXCameraServiceV1 g_service = {
    sizeof(YsXCameraServiceV1),
    YSX_CAMERA_SERVICE_VERSION,
    &Svc_GetCapabilities,
    &Svc_RegisterCallback,
    &Svc_UnregisterCallback,
    &Svc_UnregisterByMod,
    &Svc_IsExclusiveActive,
    &Svc_GetSnapshot,
    &Svc_ApplyWorldCameraPose,
    nullptr, // deprecated: apply_follow_camera_pose (kept for v1 ABI layout)
    &Svc_Raycast,
    nullptr, // deprecated: set_model_dither_alpha
    nullptr, // deprecated: set_model_near_fade
    nullptr, // deprecated: get_model_near_fade
    nullptr, // deprecated: enum_scene_actors
    nullptr, // deprecated: set_actor_dither_alpha
    &Svc_SetPixelOcclusionCone,
    &Svc_GetFollowParams,
    &Svc_SetFollowAutoBlend,
};

bool Install(const YsXModHostAPI* api) {
    if (!api || !api->scan_text || !api->alloc_near_exec || !api->register_service) return false;
    g_cam_tx.Begin();
    uint32_t caps = 0;

    // 1. MainCamera::Update + g_world_camera
    size_t main_cnt = 0, world_cnt = 0;
    const uintptr_t main_cam_fn = api->scan_text(
        "CoreCamera_MainCameraUpdate",
        "48 8B C4 48 89 58 10 48 89 70 18 55 57 41 56 "
        "48 8D A8 B8 FE FF FF 48 81 EC 30 02 00 00 0F 29 70",
        &main_cnt);
    const uintptr_t world_site = api->scan_text(
        "CoreCamera_WorldCamera",
        "44 0F 10 05 ? ? ? ? 0F 28 CF 48 8D 0D ? ? ? ? E8 ? ? ? ? F3 0F 10 15 ? ? ? ? F3 0F 5C 15",
        &world_cnt);
    if (!main_cam_fn || main_cnt != 1 || !world_site || world_cnt != 1) return false;
    const uintptr_t world_cam = ResolveRip(world_site + 18);
    if (ResolveRip(world_site + 23) != main_cam_fn ||
        ResolveRip(world_site + 8) != world_cam + kCamOffEye ||
        ResolveRip(world_site + 31) != world_cam + kCamOffLookAt) {
        return false;
    }
    g_world_camera = reinterpret_cast<void*>(world_cam);

    const uint8_t main_expected[7] = {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10};
    uintptr_t orig_main = 0;
    if (!StageJumpHook(api, main_cam_fn, main_expected, sizeof(main_expected),
                       reinterpret_cast<uintptr_t>(&Hook_MainCameraUpdate), &orig_main,
                       "ui_core.MainCameraUpdate")) {
        return false;
    }
    g_orig_main_update = reinterpret_cast<MainCameraUpdateFn>(orig_main);
    caps |= YSX_CAMERA_CAP_MAIN_HOOK;

    // 2. CFollowCameraActor::UpdateCore (optional degradation if absent on a future build)
    size_t follow_cnt = 0;
    const uintptr_t follow_fn = api->scan_text(
        "CoreCamera_FollowCameraUpdateCore",
        "48 8B C4 48 89 58 10 55 56 57 41 54 41 55 41 56 41 57 "
        "48 8D A8 58 FD FF FF 48 81 EC 70 03 00 00",
        &follow_cnt);
    if (follow_fn && follow_cnt == 1) {
        // Extract g_app_ptr_slot from input gate check inside UpdateCore (+0x16B -> 0x17E73B)
        const uint8_t* inp = reinterpret_cast<const uint8_t*>(follow_fn + 0x16B);
        if (inp[0] == 0x48 && inp[1] == 0x8B && inp[2] == 0x0D &&
            inp[7] == 0x48 && inp[8] == 0x81 && inp[9] == 0xC1) {
            g_app_ptr_slot = reinterpret_cast<void**>(ResolveRip(follow_fn + 0x16B + 7));
        }

        const uint8_t follow_expected[7] = {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10};
        uintptr_t orig_follow = 0;
        if (StageJumpHook(api, follow_fn, follow_expected, sizeof(follow_expected),
                          reinterpret_cast<uintptr_t>(&Hook_FollowCameraUpdateCore), &orig_follow,
                          "ui_core.FollowCameraUpdateCore")) {
            g_orig_follow_update = reinterpret_cast<FollowUpdateCoreFn>(orig_follow);
            caps |= YSX_CAMERA_CAP_FOLLOW_HOOK;
        }
    }

    // 3. Scene::RayCast + vtables + g_scene_ptr_slot
    size_t cb_cnt = 0, call_cnt = 0;
    const uintptr_t cb_site = api->scan_text(
        "CoreCamera_RaycastCbVtbl",
        "4D 85 FF 40 0F 94 C7 48 8D 05 ? ? ? ? 48 89 85 E0 00 00 00 "
        "45 33 F6 4C 89 B5 E8 00 00 00",
        &cb_cnt);
    const uintptr_t call_site = api->scan_text(
        "CoreCamera_RaycastCall",
        "0F 28 45 E0 0F 28 4D 00 48 8D 1D ? ? ? ? 48 89 5D 90 "
        "0F 11 45 98 0F 11 4D A8 C7 45 B8 04 00 00 00 C7 45 BC 07 00 00 00 "
        "4C 8D 85 E0 00 00 00 48 8D 55 90 E8",
        &call_cnt);
    if (cb_site && cb_cnt == 1 && call_site && call_cnt == 1) {
        g_ray_cb_vtbl = ResolveRip(cb_site + 7 + 7);
        const uint8_t* scn = reinterpret_cast<const uint8_t*>(cb_site + 0x7E);
        if (scn[0] == 0x48 && scn[1] == 0x8B && scn[2] == 0x0D) {
            g_scene_ptr_slot = reinterpret_cast<void**>(ResolveRip(cb_site + 0x7E + 7));
        }
        g_ray_desc_vtbl = ResolveRip(call_site + 8 + 7);
        g_scene_raycast = reinterpret_cast<SceneRayCastFn>(ResolveRip(call_site + 0x34 + 5));
        if (g_scene_ptr_slot && g_ray_cb_vtbl && g_ray_desc_vtbl && g_scene_raycast) {
            caps |= YSX_CAMERA_CAP_RAYCAST;
        }
    }

    // 4. GPU pixel-level occlusion cone (CreatePixelShader + SetPSConstantBuffer + ExecuteCommandList)
    // Patterns extend through the unique DX11 vtable call (FF 50 78 / FF 90 80 00 00 00) so sibling
    // shader-stage wrappers (VS/HS/DS/GS/CS) are never matched.
    size_t cps_cnt = 0, scb_cnt = 0, ecl_cnt = 0;
    const uintptr_t cps_fn = api->scan_text(
        "CoreCamera_DxCreatePixelShader",
        "40 53 56 57 48 83 EC 50 48 8B 05 ? ? ? ? 48 33 C4 48 89 44 24 40 "
        "48 8B F2 48 C7 44 24 38 00 00 00 00 48 8B F9 48 8D 54 24 38 "
        "48 8B 89 B0 A7 0E 00 45 33 C9 48 89 54 24 20 49 8B D8 48 8B D6 48 8B 01 FF 50 78",
        &cps_cnt);
    const uintptr_t scb_fn = api->scan_text(
        "CoreCamera_DxSetPsConstantBuffer",
        "48 83 EC 38 48 8B 05 ? ? ? ? 48 33 C4 48 89 44 24 28 "
        "4D 85 C0 74 06 49 8B 40 10 EB 02 33 C0 48 8B 49 68 "
        "4C 8D 4C 24 20 48 89 44 24 20 41 B8 01 00 00 00 48 8B 01 FF 90 80 00 00 00",
        &scb_cnt);
    const uintptr_t ecl_fn = api->scan_text(
        "CoreCamera_DxExecuteCommandList",
        "40 53 48 83 EC 20 48 8B D9 48 8B 49 68 48 8B 01 FF 90 80 03 00 00 "
        "83 F8 01 75 3F 48 8B 53 70 48 85 D2 74 36",
        &ecl_cnt);
    if (cps_fn && cps_cnt == 1 && scb_fn && scb_cnt == 1 && ecl_fn && ecl_cnt == 1) {
        const uint8_t cps_exp[8]  = {0x40, 0x53, 0x56, 0x57, 0x48, 0x83, 0xEC, 0x50};
        const uint8_t ecl_exp[13] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xD9, 0x48, 0x8B, 0x49, 0x68};
        uintptr_t orig_cps = 0, orig_scb = 0, orig_ecl = 0;
        if (StageJumpHook(api, cps_fn, cps_exp, sizeof(cps_exp),
                          reinterpret_cast<uintptr_t>(&Hook_DxCreatePixelShader), &orig_cps,
                          "ui_core.DxCreatePixelShader") &&
            StageJumpHookReloc(api, scb_fn, 14, 7,
                               reinterpret_cast<uintptr_t>(&Hook_DxSetPsCb), &orig_scb,
                               "ui_core.DxSetPsConstantBuffer") &&
            StageJumpHook(api, ecl_fn, ecl_exp, sizeof(ecl_exp),
                          reinterpret_cast<uintptr_t>(&Hook_DxExecCmdList), &orig_ecl,
                          "ui_core.DxExecuteCommandList")) {
            g_orig_dx_create_ps    = reinterpret_cast<DxCreatePixelShaderFn>(orig_cps);
            g_orig_dx_set_ps_cb    = reinterpret_cast<DxSetPsCbFn>(orig_scb);
            g_orig_dx_exec_cmdlist = reinterpret_cast<DxExecCmdListFn>(orig_ecl);
            caps |= YSX_CAMERA_CAP_PIXEL_OCCLUSION;
        }
    }

    if (!g_cam_tx.ApplyAll()) {
        g_orig_main_update = nullptr;
        g_orig_follow_update = nullptr;
        return false;
    }

    g_caps.store(caps, std::memory_order_release);
    g_ready.store(true, std::memory_order_release);
    if (!api->register_service(api->mod_id, YSX_CAMERA_SERVICE_NAME, YSX_CAMERA_SERVICE_VERSION, &g_service)) {
        g_ready.store(false, std::memory_order_release);
        g_cam_tx.Rollback();
        return false;
    }
    return true;
}

void Shutdown() {
    g_ready.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lk(g_occ_data_mtx);
        g_occ_data = OccConeGpuData{};
    }
    g_occ_seq.fetch_add(1u, std::memory_order_release);
    g_arbiter.Clear();
    g_cam_tx.Rollback();
    if (ID3D11Buffer* cb = g_occ_cb.exchange(nullptr, std::memory_order_acq_rel)) {
        cb->Release();
    }
    g_occ_imm_ctx.store(nullptr, std::memory_order_release);
    g_vanilla_cam = SavedVanillaCam{};
    g_caps.store(0, std::memory_order_release);
}

} // namespace camera_core
