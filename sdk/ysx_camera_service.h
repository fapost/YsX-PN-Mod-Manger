#pragma once

#include <cstddef>
#include <cstdint>

#define YSX_CAMERA_SERVICE_NAME "ysx.camera"
#define YSX_CAMERA_SERVICE_VERSION 1u

// Callback execution stages on the game's camera thread.
// Higher priority runs first within the same stage.
enum YsXCameraStage : uint32_t {
    // Exclusive camera override inside MainCamera::Update (e.g. Photo Mode).
    // Return non-zero from callback to take exclusive ownership for this frame
    // (suppresses vanilla MainCamera::Update and gameplay modifiers).
    YSX_CAMERA_STAGE_EXCLUSIVE = 0u,

    // Gameplay follow-camera pre-update (before CFollowCameraActor::UpdateCore).
    // Skipped automatically while an exclusive override is active.
    YSX_CAMERA_STAGE_FOLLOW_PRE = 1u,

    // Gameplay follow-camera post-update (after CFollowCameraActor::UpdateCore).
    // Skipped automatically while an exclusive override is active.
    YSX_CAMERA_STAGE_FOLLOW_POST = 2u,

    // Post-MainCamera::Update hook (after vanilla MainCamera::Update finishes).
    // Skipped automatically while an exclusive override is active.
    YSX_CAMERA_STAGE_MAIN_POST = 3u,
};

struct YsXCameraPose {
    float eye[3];
    float look_at[3];
    float up[3];
    float fov;   // Native camera FOV field (radians in Ys X)
    float roll;  // Radians
};

struct YsXCameraSnapshot {
    uint32_t struct_size;
    void*    world_camera;     // fdk::Camera* (g_world_camera)
    void*    follow_camera;    // Active CFollowCameraActor* (nullable)
    void*    player_actor;     // Active player CChrActor* (nullable)
    void*    lock_on_actor;    // Active lock-on target actor (nullable)
    void*    scene;            // Active scene pointer (nullable)
    YsXCameraPose pose;
    int32_t  follow_target_mode; // 0 = player follow; non-zero = scripted/other target
    uint8_t  follow_active;      // 1 if CFollowCameraActor updated recently
    uint8_t  follow_snap_mode;   // 1 if current follow update is a reset/snap
    uint8_t  in_lock_on;         // 1 if player has an active combat lock-on
    uint8_t  input_blocked;      // 1 if camera input is blocked (menus/events/cutscenes)
    uint8_t  exclusive_active;   // 1 if an exclusive override currently owns the camera
    uint8_t  reserved[3];
};

struct YsXCameraRayHit {
    uint8_t  hit;
    uint8_t  reserved[3];
    float    distance;
    float    pos[3];
    float    normal[3];
    void*    hit_node;
    void*    hit_collider;
};

struct YsXCameraActorInfo {
    void*   actor;
    void*   model;
    float   aabb_min[3];
    float   aabb_max[3];
    uint8_t is_player;
    uint8_t is_lock_on_target;
    uint8_t has_valid_aabb;
    uint8_t flags; // YsXCameraActorFlags
};

enum YsXCameraActorFlags : uint8_t {
    YSX_CAMERA_ACTOR_FLAG_MAP_OBJECT     = 1u << 0,
    YSX_CAMERA_ACTOR_FLAG_STATIC_BATCHED = 1u << 1,
    YSX_CAMERA_ACTOR_FLAG_MULTI_INSTANCE = 1u << 2,
};

struct YsXCameraCallbackContext {
    uint32_t struct_size;
    uint32_t stage;              // YsXCameraStage
    float    dt;
    void*    world_camera;       // fdk::Camera*
    void*    follow_camera;      // CFollowCameraActor* (valid in FOLLOW_PRE/POST)
    void*    input_context;      // Follow input context (valid in FOLLOW_PRE/POST)
    uint8_t  snap_mode;          // Follow snap/reset flag (valid in FOLLOW_PRE/POST)
    uint8_t  exclusive_active;   // 1 if another mod holds exclusive control
    uint8_t  reserved[2];
    // Allows an EXCLUSIVE callback to invoke vanilla MainCamera::Update when restoring/idle.
    void (*call_original_main_update)(void* world_camera, float dt);
};

// Return non-zero in YSX_CAMERA_STAGE_EXCLUSIVE to claim exclusive control for this frame.
// Return value is ignored in FOLLOW_PRE / FOLLOW_POST / MAIN_POST.
using YsXCameraCallbackFn = int (*)(const YsXCameraCallbackContext* ctx, void* user_data);

// Return 0 from visitor to stop enumeration early; non-zero to continue.
using YsXCameraActorVisitorFn = int (*)(const YsXCameraActorInfo* info, void* user_data);

struct YsXCameraCallbackDesc {
    uint32_t            struct_size;
    const char*         mod_id;
    uint32_t            stage;       // YsXCameraStage
    int32_t             priority;    // Higher runs first
    YsXCameraCallbackFn callback;
    void*               user_data;
};

struct YsXCameraFollowParams {
    uint32_t struct_size;    // Must be sizeof(YsXCameraFollowParams)
    float    eye[3];         // CFollowCameraActor world pos
    float    look_at[3];     // CFollowCameraActor look-at pos
    float    target[3];      // CFollowCameraActor pivot/target pos
    float    rot_vel[4];     // Input rotation velocity
    float    base_dist;      // Vanilla base distance
    float    zoom_scale;     // Vanilla zoom scale
    float    auto_blend;     // Auto-follow blend (0.5 default, 1.0 = suppressed)
    float    player_pos[3];  // Active player world pos (when has_player_pos != 0)
    uint8_t  has_player_pos;
    uint8_t  reserved[3];
    char     cam_name[64];   // CameraComponent name (e.g. "MainFollowCamera", "BoardFollowCamera")
};

struct YsXCameraOcclusionCone {
    uint32_t struct_size;
    uint32_t enabled;        // 0 = disabled, 1 = active
    float    eye[3];         // World-space camera eye (also guards main camera vs shadow/reflection passes)
    float    forward[3];     // Unit vector from eye toward player look-at target
    float    max_depth;      // Planar distance along forward where cone ends (strictly < cam_to_player)
    float    r_near;         // Cone radius (meters) at camera plane (z = 0)
    float    r_slope;        // Radial taper per meter of depth: r(z) = max(0.20, r_near + r_slope * z)
    float    floor_y_cutoff; // World Y below which pixels are never faded (keeps floor/ground solid)
    float    min_alpha;      // Core opacity inside cone (0.0 = fully dissolved core with Bayer rim)
};

// Shared camera arbitration & engine-primitive service ("ysx.camera" v1),
// hosted by ui_core to keep a single binary hook owner on MainCamera::Update
// and CFollowCameraActor::UpdateCore.
struct YsXCameraServiceV1 {
    uint32_t struct_size;
    uint32_t version; // YSX_CAMERA_SERVICE_VERSION (1)

    // Availability mask: bit 0 = MainCamera hook, bit 1 = FollowCamera hook,
    // bit 2 = Scene raycast, bit 3 = Model dither/near-fade.
    uint32_t (*get_capabilities)(void);

    uint64_t (*register_callback)(const YsXCameraCallbackDesc* desc);
    int      (*unregister_callback)(uint64_t handle);
    void     (*unregister_by_mod)(const char* mod_id);

    int (*is_exclusive_active)(void);
    int (*get_snapshot)(YsXCameraSnapshot* out_snapshot);

    // Writes eye/look_at/up/fov/roll onto world_camera (optionally clears shake
    // and rebuilds view/projection matrices via vtbl[+0x10]).
    int (*apply_world_camera_pose)(const YsXCameraPose* pose, int clear_shake, int rebuild_matrices);

    // Synchronizes follow camera internal eye/look_at/prev fields so next frame starts cleanly.
    int (*apply_follow_camera_pose)(void* follow_camera, const float eye[3], const float look_at[3]);

    // Wraps engine Scene::RayCast (mask=4 default for camera/wall geometry).
    int (*raycast)(const float start[3], const float end[3], void* ignore_actor,
                   uint32_t mask, YsXCameraRayHit* out_hit);

    // Wraps engine Model_SetFadeParam for screen-door dither alpha (0..1) and per-pixel near-fade.
    int (*set_model_dither_alpha)(void* model, float alpha);
    int (*set_model_near_fade)(void* model, int enable, float start_dist, float end_dist);
    int (*get_model_near_fade)(void* model, float* out_start_dist, float* out_end_dist);

    // Enumerates live actors in the active scene that own a renderable fdk::Model.
    int (*enum_scene_actors)(YsXCameraActorVisitorFn visitor, void* user_data);

    // Applies screen-door dither alpha (0..1) across both GPU static-batched MapObjectActors
    // (instances_g.color.w + cull flag 0x20 when alpha <= 0.01) and non-batched actors
    // (per-frame opacity +0x54C for map# shaders + Model_SetFadeParam mask 0x40 for chara# shaders).
    // Check struct_size >= offsetof(YsXCameraServiceV1, set_actor_dither_alpha) + sizeof(set_actor_dither_alpha).
    int (*set_actor_dither_alpha)(void* actor, void* model, float alpha);

    // Sets or clears the per-frame GPU pixel-level screen-door occlusion cone (cb13 on map#/basic# PS).
    // Pass nullptr or enabled==0 to disable. Check struct_size and YSX_CAMERA_CAP_PIXEL_OCCLUSION.
    int (*set_pixel_occlusion_cone)(const YsXCameraOcclusionCone* cone);

    // Optional v1 tail: reads CFollowCameraActor fields & active player position without hardcoded offsets.
    // Check struct_size >= offsetof(YsXCameraServiceV1, set_follow_auto_blend) + sizeof(set_follow_auto_blend).
    int (*get_follow_params)(void* follow_camera, YsXCameraFollowParams* out_params);

    // Optional v1 tail: overrides CFollowCameraActor auto-follow blend (1.0f = suppress vanilla auto-follow),
    // optionally returning the previous value in *out_prev.
    int (*set_follow_auto_blend)(void* follow_camera, float blend, float* out_prev);
};

enum YsXCameraCapabilityBits : uint32_t {
    YSX_CAMERA_CAP_MAIN_HOOK       = 1u << 0,
    YSX_CAMERA_CAP_FOLLOW_HOOK     = 1u << 1,
    YSX_CAMERA_CAP_RAYCAST         = 1u << 2,
    YSX_CAMERA_CAP_MODEL_FADE      = 1u << 3,
    YSX_CAMERA_CAP_PIXEL_OCCLUSION = 1u << 4,
};
