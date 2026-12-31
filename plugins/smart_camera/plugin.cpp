#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ysx_mod_plugin.h"
#include "ysx_plugin_util.h"
#include "ysx_camera_service.h"
#include "ysx_system_service.h"
#include "camera_math.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace {

using namespace smart_cam;

const YsXModHostAPI*      g_api = nullptr;
const YsXCameraServiceV1* g_cam = nullptr;
const YsXSystemV1*        g_sys = nullptr;
uint32_t                  g_sys_ability = 0;

uint64_t g_cb_pre = 0;
uint64_t g_cb_post = 0;
uint64_t g_cb_main_post = 0;

std::atomic<bool> g_mod_enabled{false};
std::atomic<bool> g_restore_requested{false};
CameraConfig      g_cfg{};
StabilizerState   g_st{};

// Saved pre-frame state during CFollowCameraActor::UpdateCore -> MainCamera::Update
struct FrameScratch {
    bool  modified_autofollow = false;
    float saved_autofollow = 0.5f;
    bool  has_frame_plan = false;
    bool  is_board_cam = false;
    float frame_dt = 0.016f;
    float desired_dist = 6.0f;
    bool  wall_occ_active = false;
    bool  floor_hit = false;
    bool  overhead_hit = false;
    bool  edge_graze = false;
    bool  allow_terrain_near_fade = false;
    float floor_clear_dist = 6.0f;
    float target_pitch_bias = 0.0f;
    bool  mode1_wall_pullin = false;
    float mode1_target_dist = 6.0f;
    bool  manual_active = false;
    bool  severe_crush = false;
    bool  corner_crush_hold = false;
    bool  prev_vanilla_valid = false;
    float prev_vanilla_yaw = 0.0f;
    float prev_vanilla_pitch = 0.0f;
    float prev_vanilla_dyaw = 0.0f;
    void* last_scene = nullptr;
    void* last_follow_cam = nullptr;
    float gpu_r_near = 0.35f;
    float gpu_r_far = 1.10f;
    bool  gpu_cone_active = false;
    bool  has_player_pos = false;
    Vec3  player_pos{};
} g_frame;

using ysx_util::IsPlausiblePtr;

bool HasPixelOcclusionCap() {
    return g_cam &&
           g_cam->struct_size >= offsetof(YsXCameraServiceV1, set_pixel_occlusion_cone) +
                                     sizeof(g_cam->set_pixel_occlusion_cone) &&
           g_cam->set_pixel_occlusion_cone != nullptr &&
           (g_cam->get_capabilities() & YSX_CAMERA_CAP_PIXEL_OCCLUSION) != 0;
}

void ClearGpuOcclusionCone() {
    if (g_frame.gpu_cone_active && HasPixelOcclusionCap()) {
        g_cam->set_pixel_occlusion_cone(nullptr);
    }
    g_frame.gpu_cone_active = false;
    g_frame.gpu_r_near = 0.35f;
    g_frame.gpu_r_far = 1.10f;
}

void UpdateGpuOcclusionCone(const YsXCameraSnapshot& /*snap*/, const Vec3& eye, const Vec3& target, float dt) {
    if (!HasPixelOcclusionCap()) return;
    if ((g_cfg.occlusion_mode & 2) == 0) {
        ClearGpuOcclusionCone();
        return;
    }

    const bool solid_wall = g_frame.wall_occ_active;
    const bool med_occ    = !solid_wall && g_frame.allow_terrain_near_fade;
    const GpuOcclusionConeResult res = ComputeGpuOcclusionCone(
        eye, target, g_frame.has_player_pos, g_frame.player_pos,
        solid_wall, med_occ, g_frame.gpu_r_near, g_frame.gpu_r_far, g_frame.gpu_cone_active, dt);
    if (!res.active) {
        ClearGpuOcclusionCone();
        return;
    }

    const Vec3 fwd = Normalize(target - eye);
    YsXCameraOcclusionCone cone{};
    cone.struct_size    = sizeof(cone);
    cone.enabled        = 1u;
    cone.eye[0]         = eye.x;
    cone.eye[1]         = eye.y;
    cone.eye[2]         = eye.z;
    cone.forward[0]     = fwd.x;
    cone.forward[1]     = fwd.y;
    cone.forward[2]     = fwd.z;
    cone.max_depth      = res.max_depth;
    cone.r_near         = res.r_near;
    cone.r_slope        = res.r_slope;
    cone.floor_y_cutoff = res.floor_y;
    cone.min_alpha      = 0.0f;
    g_cam->set_pixel_occlusion_cone(&cone);
    g_frame.gpu_cone_active = true;
}

void LogInfo(const char* code, const char* msg) {
    if (g_api && g_api->log_info) g_api->log_info("SMARTCAM", code, msg);
}

void LogWarn(const char* code, const char* msg) {
    if (g_api && g_api->log_warn) g_api->log_warn("SMARTCAM", code, msg);
}

std::string Trim(std::string s) {
    auto ws = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && ws(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && ws(static_cast<unsigned char>(s.back()))) s.pop_back();
    return s;
}

std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

void LoadConfig(const YsXModHostAPI* api) {
    g_cfg = CameraConfig{};
    if (!api || !api->mod_dir || !api->mod_dir[0]) return;
    const std::string path = std::string(api->mod_dir) + "\\camera.ini";
    std::ifstream in(path);
    if (!in.is_open()) return;

    std::string line;
    std::string dist_preset;
    while (std::getline(in, line)) {
        const size_t hash = line.find_first_of("#;");
        if (hash != std::string::npos) line.resize(hash);
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = Lower(Trim(line.substr(0, eq)));
        const std::string v = Trim(line.substr(eq + 1));
        if (k.empty() || v.empty()) continue;

        auto parse_f = [&](float& dst, float lo, float hi) {
            char* endp = nullptr;
            const float val = std::strtof(v.c_str(), &endp);
            if (endp && endp != v.c_str() && std::isfinite(val)) {
                dst = std::clamp(val, lo, hi);
            }
        };
        auto parse_b = [&](bool& dst) {
            const std::string lv = Lower(v);
            if (lv == "1" || lv == "true" || lv == "yes" || lv == "on") dst = true;
            else if (lv == "0" || lv == "false" || lv == "no" || lv == "off") dst = false;
        };

        if (k == "corner_stabilize") parse_b(g_cfg.corner_stabilize);
        else if (k == "corner_dist_threshold") parse_f(g_cfg.corner_dist_threshold, 1.5f, 8.0f);
        else if (k == "corner_max_yaw_deg") parse_f(g_cfg.corner_max_yaw_deg_s, 20.0f, 360.0f);
        else if (k == "corner_max_pitch_deg") parse_f(g_cfg.corner_max_pitch_deg_s, 20.0f, 240.0f);
        else if (k == "corner_max_frame_jump_deg") parse_f(g_cfg.corner_max_frame_jump_deg, 4.0f, 45.0f);
        else if (k == "suppress_corner_autofollow") parse_b(g_cfg.suppress_corner_autofollow);
        else if (k == "occlusion_mode") {
            const int m = std::atoi(v.c_str());
            g_cfg.occlusion_mode = std::clamp(m, 0, 3);
        }
        else if (k == "distance_scale") parse_f(g_cfg.distance_scale, 0.70f, 1.80f);
        else if (k == "distance_preset") dist_preset = Lower(v);
        else if (k == "combat_pullout_extra") parse_f(g_cfg.combat_pullout_extra, 0.0f, 4.0f);
        else if (k == "corner_pullout_extra") parse_f(g_cfg.corner_pullout_extra, 0.0f, 4.0f);
        else if (k == "board_pullout_extra") parse_f(g_cfg.board_pullout_extra, 0.0f, 4.0f);
        else if (k == "occlusion_elevate_deg") parse_f(g_cfg.occlusion_elevate_deg, 0.0f, 35.0f);
        else if (k == "min_camera_dist") parse_f(g_cfg.min_camera_dist, 0.60f, 3.0f);
        else if (k == "wall_margin") parse_f(g_cfg.wall_margin, 0.10f, 1.0f);
        else if (k == "spring_pull_in") parse_f(g_cfg.spring_omega_in, 4.0f, 40.0f);
        else if (k == "spring_pull_out") parse_f(g_cfg.spring_omega_out, 2.0f, 25.0f);
        else if (k == "manual_cooldown_sec") parse_f(g_cfg.manual_cooldown_sec, 0.0f, 3.0f);
        else if (k == "whisker_probe") parse_b(g_cfg.whisker_probe);
        else if (k == "vertical_soft_zone") parse_f(g_cfg.vertical_soft_zone, 0.0f, 0.25f);
        else if (k == "board_vertical_soft_zone") parse_f(g_cfg.board_vertical_soft_zone, 0.0f, 0.35f);
        else if (k == "occluder_alpha") parse_f(g_cfg.occluder_alpha, 0.10f, 0.95f);
        else if (k == "fade_speed") parse_f(g_cfg.fade_speed, 1.0f, 30.0f);
        else if (k == "prop_max_extent") parse_f(g_cfg.prop_max_extent, 4.0f, 120.0f);
        else if (k == "wall_near_fade") parse_b(g_cfg.wall_near_fade);
    }

    if (dist_preset == "near" || dist_preset == "1") g_cfg.distance_scale = 0.88f;
    else if (dist_preset == "standard" || dist_preset == "normal" || dist_preset == "2") g_cfg.distance_scale = 1.00f;
    else if (dist_preset == "far" || dist_preset == "wide" || dist_preset == "3") g_cfg.distance_scale = 1.22f;
}

bool IsAllowedBySystem() {
    if (!g_mod_enabled.load(std::memory_order_relaxed)) return false;
    if (g_sys && g_sys_ability && g_sys->check_ability) {
        return g_sys->check_ability(g_sys_ability) != 0;
    }
    return true;
}

bool IsUnsupportedFollowCameraName(const char* name, bool* out_is_board = nullptr) {
    if (out_is_board) *out_is_board = false;
    if (!name || !name[0]) return false;
    if (out_is_board && std::strstr(name, "Board") != nullptr) *out_is_board = true;
    // Skip sailing ship camera and scripted Mana Rail camera; keep MainFollowCamera & BoardFollowCamera
    return (std::strncmp(name, "Ship", 4) == 0) || (std::strstr(name, "Rail") != nullptr);
}

void ResetAllState() {
    ClearGpuOcclusionCone();
    g_st.Reset();
    g_frame.has_frame_plan = false;
    g_frame.is_board_cam = false;
    g_frame.wall_occ_active = false;
    g_frame.floor_hit = false;
    g_frame.overhead_hit = false;
    g_frame.edge_graze = false;
    g_frame.allow_terrain_near_fade = false;
    g_frame.mode1_wall_pullin = false;
    g_frame.manual_active = false;
    g_frame.severe_crush = false;
    g_frame.corner_crush_hold = false;
    g_frame.prev_vanilla_valid = false;
    g_frame.prev_vanilla_dyaw = 0.0f;
    g_frame.target_pitch_bias = 0.0f;
    g_frame.has_player_pos = false;
}

bool HasManualCameraInput(const float rot_vel[4], const OrbitAngles& vanilla_orbit) {
    const float rot_sum = std::fabs(rot_vel[0]) + std::fabs(rot_vel[1]) +
                          std::fabs(rot_vel[2]) + std::fabs(rot_vel[3]);
    if (rot_sum > 0.01f) return true;

    // Mouse camera delta is stack-local inside UpdateCore (never written to fc+0x840).
    // Only treat smooth yaw pan as manual mouse input when vanilla auto-follow was suppressed
    // for this frame; otherwise vanilla's own auto-rotation around walls/platforms would falsely
    // trigger manual cooldown and disable stabilization.
    if (g_frame.prev_vanilla_valid) {
        const float dpitch = std::fabs(vanilla_orbit.pitch - g_frame.prev_vanilla_pitch);
        if (dpitch > 0.0055f) return true;
        if (g_frame.modified_autofollow) {
            const float dyaw = WrapPi(vanilla_orbit.yaw - g_frame.prev_vanilla_yaw);
            if (std::fabs(dyaw) > 0.0005f && std::fabs(dyaw) < 0.14f &&
                (dyaw * g_frame.prev_vanilla_dyaw) > 0.0f) {
                return true;
            }
        }
    }
    return false;
}

int OnFollowPre(const YsXCameraCallbackContext* ctx, void* /*user_data*/) {
    g_frame.modified_autofollow = false;
    g_frame.has_frame_plan = false;

    if (!ctx || ctx->exclusive_active || g_restore_requested.exchange(false, std::memory_order_relaxed) ||
        !IsAllowedBySystem()) {
        ResetAllState();
        return 0;
    }

    if (!ctx->follow_camera || ctx->snap_mode != 0) {
        g_st.Reset();
        return 0;
    }

    // Suppress vanilla's automatic camera follow rotation only under debounced wall confinement
    // (sets auto-follow blend = 1.0f temporarily; never flickers on single-frame stray rays and never blocks manual input).
    if (g_cfg.corner_stabilize && g_cfg.suppress_corner_autofollow &&
        (g_st.wall_confined || g_frame.wall_occ_active) &&
        g_cam && g_cam->set_follow_auto_blend &&
        g_cam->set_follow_auto_blend(ctx->follow_camera, 1.0f, &g_frame.saved_autofollow)) {
        g_frame.modified_autofollow = true;
    }
    return 0;
}

int OnFollowPost(const YsXCameraCallbackContext* ctx, void* /*user_data*/) {
    // Capture whether vanilla auto-follow was suppressed on this tick before restoring auto-follow blend
    const bool suppressed_autofollow_this_tick = g_frame.modified_autofollow;
    if (g_frame.modified_autofollow && ctx && ctx->follow_camera && g_cam && g_cam->set_follow_auto_blend) {
        g_cam->set_follow_auto_blend(ctx->follow_camera, g_frame.saved_autofollow, nullptr);
        g_frame.modified_autofollow = false;
    }

    if (!ctx || !IsPlausiblePtr(ctx->follow_camera) || ctx->exclusive_active || !IsAllowedBySystem()) {
        g_frame.has_frame_plan = false;
        return 0;
    }

    YsXCameraSnapshot snap{};
    snap.struct_size = sizeof(snap);
    if (!g_cam || !g_cam->get_snapshot(&snap)) return 0;

    // Scene or active camera instance transition guard (e.g. MainFollowCamera <-> BoardFollowCamera)
    if (snap.scene != g_frame.last_scene || ctx->follow_camera != g_frame.last_follow_cam) {
        g_frame.last_scene = snap.scene;
        g_frame.last_follow_cam = ctx->follow_camera;
        ResetAllState();
    }

    YsXCameraFollowParams fp{};
    fp.struct_size = sizeof(fp);
    if (!g_cam->get_follow_params || !g_cam->get_follow_params(ctx->follow_camera, &fp)) {
        ResetAllState();
        return 0;
    }

    // Strict gameplay-only guard: never interfere with cutscenes, menus, fishing/event cameras,
    // ship/rail cameras, non-player targets, or snaps
    bool is_board_cam = false;
    if (!snap.follow_active || snap.input_blocked || snap.exclusive_active ||
        snap.follow_target_mode != 0 || ctx->snap_mode != 0 ||
        IsUnsupportedFollowCameraName(fp.cam_name, &is_board_cam)) {
        ResetAllState();
        return 0;
    }

    const float dt = std::clamp(ctx->dt, 0.0f, 0.1f);
    if (dt <= 1e-5f) {
        if (g_frame.gpu_cone_active) ResetAllState();
        else g_frame.has_frame_plan = false;
        return 0;
    }

    g_frame.has_player_pos = (fp.has_player_pos != 0u);
    g_frame.player_pos = {fp.player_pos[0], fp.player_pos[1], fp.player_pos[2]};

    const Vec3 post_eye{fp.eye[0], fp.eye[1], fp.eye[2]};
    const Vec3 post_look{fp.look_at[0], fp.look_at[1], fp.look_at[2]};
    const Vec3 target_pos{fp.target[0], fp.target[1], fp.target[2]};
    float base_dist = fp.base_dist;
    float zoom_scale = fp.zoom_scale;

    if (!IsFiniteVec3(post_eye) || !IsFiniteVec3(post_look) || !IsFiniteVec3(target_pos)) {
        g_st.Reset();
        return 0;
    }

    base_dist = std::clamp(base_dist, 2.0f, 16.0f);
    zoom_scale = std::clamp(zoom_scale, 0.5f, 3.0f);

    // Smoothly ramp combat lock-on and Mana Board pull-out bonuses
    const float combat_goal = (snap.in_lock_on && (g_cfg.occlusion_mode & 1)) ? g_cfg.combat_pullout_extra : 0.0f;
    g_st.combat_extra += (combat_goal - g_st.combat_extra) * ExpAlpha(4.5f, dt);
    const float board_goal = is_board_cam ? g_cfg.board_pullout_extra : 0.0f;
    g_st.board_extra += (board_goal - g_st.board_extra) * ExpAlpha(4.0f, dt);

    const float desired_dist = std::clamp(
        base_dist * zoom_scale * g_cfg.distance_scale + g_st.combat_extra + g_st.board_extra,
        g_cfg.min_camera_dist, 18.0f);

    // Measure vanilla orbit around target_pos — the EXACT pivot CFollowCameraActor::UpdateCore uses
    // for pitch clamping ([min_pitch*0.5, max_pitch*0.75]) and manual rotation!
    const OrbitAngles vanilla_orbit = OffsetToOrbit(post_eye - target_pos);
    g_frame.modified_autofollow = suppressed_autofollow_this_tick;
    const bool manual_now = HasManualCameraInput(fp.rot_vel, vanilla_orbit);
    g_frame.modified_autofollow = false;
    const bool manual_active = StepManualCooldown(g_st, manual_now, g_cfg.manual_cooldown_sec, dt);
    const float raw_dyaw = g_frame.prev_vanilla_valid ? WrapPi(vanilla_orbit.yaw - g_frame.prev_vanilla_yaw) : 0.0f;
    g_frame.prev_vanilla_dyaw = raw_dyaw;
    g_frame.prev_vanilla_yaw = vanilla_orbit.yaw;
    g_frame.prev_vanilla_pitch = vanilla_orbit.pitch;
    g_frame.prev_vanilla_valid = true;

    // 1. Cast 1 center ray; ONLY when it hits, cast 3 lightweight whisker rays (left/right/up)
    // to accurately classify Floor / OverheadOrDoorway / EdgeGraze / SolidWall (MHW-style).
    OcclusionKind occ_kind = OcclusionKind::Clear;
    float hit_dist = desired_dist;
    float target_pitch_bias = 0.0f;
    bool mode1_pullin = false;
    float mode1_dist = desired_dist;

    const bool can_ray = (g_cam->get_capabilities() & YSX_CAMERA_CAP_RAYCAST) != 0 && g_cam->raycast != nullptr;
    if (can_ray && g_cfg.occlusion_mode != 0) {
        const float s3[3] = {post_look.x, post_look.y, post_look.z};
        const Vec3 base_off = OrbitToOffset(vanilla_orbit.yaw, vanilla_orbit.pitch, desired_dist);
        const Vec3 desired_eye = post_look + base_off;
        const float e3[3] = {desired_eye.x, desired_eye.y, desired_eye.z};

        YsXCameraRayHit main_hit{};
        bool ray_ok = g_cam->raycast(s3, e3, snap.player_actor, 4u, &main_hit) != 0;

        // Secondary chest-level probe catches half-height raised platforms/railings/ledges that block
        // the player's torso while barely passing beneath the head sightline.
        if (!ray_ok || !main_hit.hit || main_hit.distance > desired_dist * 0.85f) {
            const float c3[3] = {post_look.x, post_look.y - 0.45f, post_look.z};
            YsXCameraRayHit chest_hit{};
            if (g_cam->raycast(c3, e3, snap.player_actor, 4u, &chest_hit) &&
                chest_hit.hit && chest_hit.distance < desired_dist - 0.15f &&
                !IsGroundOrSlopeHit(chest_hit.normal[1], chest_hit.pos[1], post_look.y, vanilla_orbit.pitch)) {
                if (!ray_ok || !main_hit.hit || chest_hit.distance < main_hit.distance) {
                    main_hit = chest_hit;
                    ray_ok = true;
                }
            }
        }

        if (ray_ok && main_hit.hit && main_hit.distance < desired_dist - 0.12f) {
            hit_dist = main_hit.distance;
            WhiskerProbeInput wp{};
            wp.center_hit = true;
            wp.center_dist = main_hit.distance;
            wp.center_normal_y = main_hit.normal[1];
            wp.center_hit_y = main_hit.pos[1];
            wp.look_y = post_look.y;
            wp.pitch_rad = vanilla_orbit.pitch;
            wp.desired_dist = desired_dist;

            // Only fire the 3 whisker rays when center hit is neither obvious floor nor obvious ceiling
            if (g_cfg.whisker_probe &&
                !IsGroundOrSlopeHit(wp.center_normal_y, wp.center_hit_y, wp.look_y, wp.pitch_rad) &&
                !IsOverheadCeilingHit(wp.center_normal_y, wp.center_hit_y, wp.look_y)) {
                const Vec3 cam_fwd = Normalize(post_look - desired_eye);
                const Vec3 cam_right = Normalize(Cross(cam_fwd, Vec3{0.0f, 1.0f, 0.0f}), Vec3{1.0f, 0.0f, 0.0f});
                auto cast_whisker = [&](const Vec3& end_pt, bool& hit_out, float& dist_out, Vec3& norm_out, float& hy_out) {
                    const float we[3] = {end_pt.x, end_pt.y, end_pt.z};
                    YsXCameraRayHit wh{};
                    if (g_cam->raycast(s3, we, snap.player_actor, 4u, &wh) && wh.hit && wh.distance < desired_dist - 0.12f) {
                        hit_out = true;
                        dist_out = wh.distance;
                        norm_out = {wh.normal[0], wh.normal[1], wh.normal[2]};
                        hy_out = wh.pos[1];
                    }
                };
                float dummy_y = 0.0f;
                Vec3 up_n{};
                cast_whisker(desired_eye - cam_right * 0.55f, wp.left_hit, wp.left_dist, wp.left_normal, dummy_y);
                cast_whisker(desired_eye + cam_right * 0.55f, wp.right_hit, wp.right_dist, wp.right_normal, dummy_y);
                cast_whisker(desired_eye + Vec3{0.0f, 0.45f, 0.0f}, wp.up_hit, wp.up_dist, up_n, wp.up_hit_y);
                wp.up_normal_y = up_n.y;
                wp.whiskers_valid = true;
            }

            occ_kind = ClassifyWhiskerProbe(wp);

            if (occ_kind == OcclusionKind::SolidWall &&
                (g_cfg.occlusion_mode & 2) == 0 && (g_cfg.occlusion_mode & 1) != 0) {
                // Mode 1 (pull-in / elevate only, transparency disabled)
                float best_clear = main_hit.distance;
                float best_bias = 0.0f;
                const float max_bias = g_cfg.occlusion_elevate_deg * kDegToRad;
                if (max_bias > 0.02f && !manual_active) {
                    for (float mult : {0.55f, 1.0f}) {
                        const float bias = max_bias * mult;
                        const float cand_pitch = std::clamp(vanilla_orbit.pitch + bias, -0.75f, 1.15f);
                        const Vec3 cand_eye = post_look + OrbitToOffset(vanilla_orbit.yaw, cand_pitch, desired_dist);
                        const float ce3[3] = {cand_eye.x, cand_eye.y, cand_eye.z};
                        YsXCameraRayHit ch{};
                        if (g_cam->raycast(s3, ce3, snap.player_actor, 4u, &ch)) {
                            const float clear_d = ch.hit ? ch.distance : desired_dist;
                            if (clear_d > best_clear + 0.65f) {
                                best_clear = clear_d;
                                best_bias = bias;
                                if (!ch.hit) break;
                            }
                        }
                    }
                }
                target_pitch_bias = best_bias;
                if (best_clear < desired_dist) {
                    mode1_pullin = true;
                    mode1_dist = (std::max)(g_cfg.min_camera_dist, best_clear - g_cfg.wall_margin);
                    if (best_clear < g_cfg.min_camera_dist + g_cfg.wall_margin) {
                        mode1_dist = (std::max)(0.45f, best_clear - 0.18f);
                    }
                }
                hit_dist = best_clear;
            }
        }
    }

    const bool hit_is_floor = (occ_kind == OcclusionKind::Floor);
    const bool hit_is_overhead = (occ_kind == OcclusionKind::OverheadOrDoorway);
    const bool hit_is_graze = (occ_kind == OcclusionKind::EdgeGraze);
    const bool raw_wall_hit = (occ_kind == OcclusionKind::SolidWall);

    // Debounce solid-wall/platform occlusion so bumpy slopes/stairs never flicker wall mode.
    // When transparency mode (occlusion_mode & 2) is enabled, keep camera pitch steady (no auto-tilt)
    // and fade blocking walls/platforms/railings instead of rotating the player's view.
    const bool wall_occ = StepWallOcclusionHysteresis(g_st, raw_wall_hit, dt);

    // 2. Corner confinement flag passed to OnMainPost, where StepCornerStabilizer runs directly
    // on eng_orbit (same eng_look pivot -> zero yaw jump / minimap jitter when toggling stabilization).
    const bool severe_crush = !hit_is_floor && !hit_is_overhead && !hit_is_graze &&
                              (vanilla_orbit.dist < (std::min)(g_cfg.corner_dist_threshold, desired_dist * 0.62f));

    // Hand frame plan to OnMainPost, which builds on top of the engine's ALREADY-SMOOTHED
    // g_world_camera pose. Fade blocking terrain/platforms/railings/arches whenever sightline is occluded.
    g_frame.has_frame_plan = true;
    g_frame.is_board_cam = is_board_cam;
    g_frame.frame_dt = dt;
    g_frame.desired_dist = desired_dist;
    g_frame.wall_occ_active = wall_occ;
    g_frame.floor_hit = hit_is_floor;
    g_frame.overhead_hit = hit_is_overhead;
    g_frame.edge_graze = hit_is_graze;
    g_frame.allow_terrain_near_fade = (wall_occ || hit_is_overhead || hit_is_graze) &&
                                      (hit_dist < desired_dist - 0.25f);
    g_frame.floor_clear_dist = (std::max)(0.75f, hit_dist - g_cfg.wall_margin);
    g_frame.target_pitch_bias = target_pitch_bias;
    g_frame.mode1_wall_pullin = mode1_pullin;
    g_frame.mode1_target_dist = mode1_dist;
    g_frame.manual_active = manual_active;
    g_frame.severe_crush = severe_crush;
    return 0;
}

int OnMainPost(const YsXCameraCallbackContext* ctx, void* /*user_data*/) {
    if (!ctx || ctx->exclusive_active || !g_frame.has_frame_plan || !IsAllowedBySystem()) {
        if (g_frame.gpu_cone_active) {
            ResetAllState();
        }
        return 0;
    }

    YsXCameraSnapshot snap{};
    snap.struct_size = sizeof(snap);
    if (!g_cam || !g_cam->get_snapshot(&snap) || !snap.follow_active ||
        snap.follow_camera != g_frame.last_follow_cam ||
        snap.input_blocked || snap.exclusive_active) {
        ResetAllState();
        return 0;
    }

    // Use the engine's finalized, vertically smoothed world camera pose (NOT raw fc+0x830!),
    // enhanced with MHW-style vertical soft-zone damping & critically-damped spring arm.
    const Vec3 eng_eye{snap.pose.eye[0], snap.pose.eye[1], snap.pose.eye[2]};
    const Vec3 eng_look{snap.pose.look_at[0], snap.pose.look_at[1], snap.pose.look_at[2]};
    if (!IsFiniteVec3(eng_eye) || !IsFiniteVec3(eng_look)) return 0;

    const OrbitAngles eng_orbit = OffsetToOrbit(eng_eye - eng_look);
    if (eng_orbit.dist < 0.1f) return 0;

    const float dt = (ctx->dt > 1e-5f && ctx->dt <= 0.1f) ? ctx->dt : g_frame.frame_dt;
    if (!g_st.dist_initialized) {
        g_st.smooth_dist = eng_orbit.dist;
        g_st.dist_vel = 0.0f;
        g_st.dist_initialized = true;
    }
    if (!g_st.look_y_initialized || std::fabs(eng_look.y - g_st.smooth_look_y) > 2.0f) {
        g_st.smooth_look_y = eng_look.y;
        g_st.look_y_initialized = true;
    }

    // Vertical look-at soft-zone (stronger on Mana Board for smooth high-speed slopes/ramps)
    const float v_dead = g_frame.is_board_cam ? g_cfg.board_vertical_soft_zone : g_cfg.vertical_soft_zone;
    const float v_rate = g_frame.is_board_cam ? 10.0f : 14.0f;
    const float v_max_lag = g_frame.is_board_cam ? 0.35f : 0.22f;
    if (v_dead > 0.001f) {
        StepVerticalSoftZone(g_st.smooth_look_y, eng_look.y, v_dead, v_rate, v_max_lag, dt);
    } else {
        g_st.smooth_look_y = eng_look.y;
    }
    const float look_y_delta = g_st.smooth_look_y - eng_look.y;
    const bool need_look_y_override = std::fabs(look_y_delta) > 0.004f;
    const Vec3 render_look{eng_look.x, need_look_y_override ? g_st.smooth_look_y : eng_look.y, eng_look.z};

    // Run corner yaw anti-spin directly on eng_orbit (same eng_look pivot as rendering & minimap)
    // so toggling stabilization can never introduce a pivot-mismatch yaw jump.
    CornerStepInput cin{};
    cin.vanilla_post = eng_orbit;
    cin.desired_dist = g_frame.desired_dist;
    cin.dt = dt;
    cin.manual_input = g_frame.manual_active || g_frame.overhead_hit || g_frame.edge_graze;
    cin.in_lock_on = snap.in_lock_on != 0;
    cin.wall_hit = !g_frame.overhead_hit && !g_frame.edge_graze &&
                   (g_frame.wall_occ_active || g_frame.severe_crush);
    const CornerStepOutput stabilized = StepCornerStabilizer(g_st, g_cfg, cin);
    const bool need_yaw_override = !g_frame.overhead_hit && !g_frame.manual_active &&
                                   (std::fabs(WrapPi(stabilized.yaw - eng_orbit.yaw)) > 0.0005f);

    // Compute target distance relative to engine's smooth pose:
    // - Clear sightline / edge graze: follow engine distance * preset scale + combat/board bonus,
    //   only engaging anti-corner-crush hold when vanilla's collision sphere sharply crushes distance
    //   (< desired_dist - 0.55m), avoiding unnecessary overrides during normal walking follow-lag.
    // - Slopes / doorways / ceilings: follow engine's natural clearance smoothly (no forced pull-behind)
    // - Solid vertical-wall confinement with transparency: pull out behind wall & fade wall
    // - Mode 1 (no transparency): smoothly pull in front of wall
    if (g_frame.floor_hit || g_frame.overhead_hit || g_cfg.occlusion_mode == 0) {
        g_frame.corner_crush_hold = false;
    } else if (eng_orbit.dist < g_frame.desired_dist - 0.55f) {
        g_frame.corner_crush_hold = true;
    } else if (eng_orbit.dist >= g_frame.desired_dist - 0.20f) {
        g_frame.corner_crush_hold = false;
    }

    float target_dist = eng_orbit.dist;
    if (g_cfg.occlusion_mode == 0) {
        target_dist = eng_orbit.dist;
    } else if (g_frame.wall_occ_active && !g_frame.overhead_hit && (g_cfg.occlusion_mode & 2) != 0) {
        const float extra = (g_cfg.occlusion_mode & 1) ? g_cfg.corner_pullout_extra : 0.0f;
        target_dist = std::clamp(g_frame.desired_dist + extra, g_cfg.min_camera_dist, 18.0f);
    } else if (g_frame.mode1_wall_pullin) {
        target_dist = g_frame.mode1_target_dist;
    } else if (g_frame.floor_hit || g_frame.overhead_hit) {
        target_dist = eng_orbit.dist;
    } else if ((g_cfg.occlusion_mode & 2) != 0 && g_frame.corner_crush_hold) {
        // Sightline is clear of ground/ceiling, yet vanilla's fat corner collision sphere crushed the
        // camera inward next to a corner wall/railing -> hold desired_dist smoothly.
        const float scaled_eng = eng_orbit.dist * g_cfg.distance_scale + g_st.combat_extra + g_st.board_extra;
        target_dist = std::clamp((std::max)(scaled_eng, g_frame.desired_dist), g_cfg.min_camera_dist, 18.0f);
    } else {
        target_dist = std::clamp(
            eng_orbit.dist * g_cfg.distance_scale + g_st.combat_extra + g_st.board_extra,
            g_cfg.min_camera_dist, 18.0f);
    }

    g_st.occ_pitch_bias += (g_frame.target_pitch_bias - g_st.occ_pitch_bias) * ExpAlpha(6.0f, dt);

    const bool need_dist_override =
        (g_frame.wall_occ_active && !g_frame.overhead_hit) || g_frame.mode1_wall_pullin ||
        std::fabs(target_dist - eng_orbit.dist) > 0.02f ||
        std::fabs(g_st.smooth_dist - eng_orbit.dist) > 0.02f;
    const bool need_pitch_override = std::fabs(g_st.occ_pitch_bias) > 0.002f;

    Vec3 final_eye = eng_eye;
    if (need_dist_override || need_pitch_override || need_yaw_override || need_look_y_override) {
        StepSpringArm(g_st.smooth_dist, g_st.dist_vel, target_dist,
                      g_cfg.spring_omega_in, g_cfg.spring_omega_out, dt);
        if (!g_frame.wall_occ_active && !g_frame.mode1_wall_pullin &&
            std::fabs(target_dist - eng_orbit.dist) <= 0.02f &&
            std::fabs(g_st.smooth_dist - eng_orbit.dist) <= 0.02f) {
            g_st.smooth_dist = eng_orbit.dist;
            g_st.dist_vel = 0.0f;
        }
        const float rendered_yaw = need_yaw_override ? stabilized.yaw : eng_orbit.yaw;
        const float rendered_pitch = std::clamp(eng_orbit.pitch + g_st.occ_pitch_bias, -0.78f, 1.15f);
        final_eye = render_look + OrbitToOffset(rendered_yaw, rendered_pitch, g_st.smooth_dist);
        if (IsFiniteVec3(final_eye) && g_cam->apply_world_camera_pose) {
            YsXCameraPose pose = snap.pose;
            pose.eye[0] = final_eye.x;
            pose.eye[1] = final_eye.y;
            pose.eye[2] = final_eye.z;
            pose.look_at[1] = render_look.y;
            g_cam->apply_world_camera_pose(&pose, 0, 1);
        }
    } else {
        g_st.smooth_dist = eng_orbit.dist;
        g_st.dist_vel = 0.0f;
    }

    // Apply GPU pixel-level occlusion cone (all map#/basic# geometry including zero-collision trusses)
    // while keeping characters 100% solid.
    UpdateGpuOcclusionCone(snap, final_eye, render_look, dt);
    return 0;
}

} // namespace

extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api) {
    if (!api || !api->mod_id) return 0;
    g_api = api;
    g_mod_enabled.store(api->initial_enabled != 0, std::memory_order_relaxed);
    LoadConfig(api);

    g_cam = ysx_util::GetService<YsXCameraServiceV1>(api, YSX_CAMERA_SERVICE_NAME, YSX_CAMERA_SERVICE_VERSION);
    if (!g_cam) {
        LogWarn("NO_CAMERA_SVC", "ysx.camera v1 unavailable (requires updated ui_core).");
        ysx_util::ReportStatus(api, YSX_MOD_STATUS_FAILED, "缺少 ui_core 的 ysx.camera 服务");
        return 0;
    }
    const size_t min_cam_size = offsetof(YsXCameraServiceV1, set_follow_auto_blend) + sizeof(g_cam->set_follow_auto_blend);
    if (g_cam->struct_size < min_cam_size || !g_cam->get_capabilities ||
        !g_cam->register_callback || !g_cam->get_snapshot ||
        !g_cam->get_follow_params || !g_cam->set_follow_auto_blend) {
        ysx_util::ReportStatus(api, YSX_MOD_STATUS_FAILED, "ysx.camera 服务版本不匹配（需更新 ui_core）");
        return 0;
    }

    const uint32_t caps = g_cam->get_capabilities();
    if ((caps & YSX_CAMERA_CAP_FOLLOW_HOOK) == 0 || (caps & YSX_CAMERA_CAP_MAIN_HOOK) == 0) {
        LogWarn("NO_FOLLOW_HOOK", "ysx.camera follow/main hook capability missing.");
        ysx_util::ReportStatus(api, YSX_MOD_STATUS_FAILED, "游戏相机挂载未就绪");
        return 0;
    }

    // Optional integration with system_core (ysx.system v1) for policy/zone gating
    if (const auto* sys = ysx_util::GetService<YsXSystemV1>(api, "ysx.system", 1u)) {
        if (sys->size >= offsetof(YsXSystemV1, check_ability) + sizeof(sys->check_ability) &&
            sys->define_ability && sys->set_enabled && sys->check_ability) {
            g_sys = sys;
            g_sys_ability = g_sys->define_ability(
                api->mod_id, "system.smart_camera", "camera", nullptr, api->initial_enabled ? 1 : 0);
        }
    }

    YsXCameraCallbackDesc d{};
    d.struct_size = sizeof(d);
    d.mod_id = api->mod_id;
    d.priority = 100;

    d.stage = YSX_CAMERA_STAGE_FOLLOW_PRE;
    d.callback = &OnFollowPre;
    g_cb_pre = g_cam->register_callback(&d);

    d.stage = YSX_CAMERA_STAGE_FOLLOW_POST;
    d.callback = &OnFollowPost;
    g_cb_post = g_cam->register_callback(&d);

    d.stage = YSX_CAMERA_STAGE_MAIN_POST;
    d.callback = &OnMainPost;
    g_cb_main_post = g_cam->register_callback(&d);

    if (!g_cb_pre || !g_cb_post || !g_cb_main_post) {
        if (g_cam->unregister_by_mod) g_cam->unregister_by_mod(api->mod_id);
        ysx_util::ReportStatus(api, YSX_MOD_STATUS_FAILED, "注册相机回调失败");
        return 0;
    }

    char msg[160]{};
    std::snprintf(msg, sizeof(msg),
                  "Smart Camera ready via ysx.camera v1 (caps=0x%X, mode=%d, corner=%d).",
                  caps, g_cfg.occlusion_mode, g_cfg.corner_stabilize ? 1 : 0);
    LogInfo("READY", msg);

    if ((caps & YSX_CAMERA_CAP_RAYCAST) == 0 || (caps & YSX_CAMERA_CAP_PIXEL_OCCLUSION) == 0) {
        ysx_util::ReportStatus(api, YSX_MOD_STATUS_DEGRADED, "部分相机增强(射线/GPU遮挡虚化)已降级");
    } else {
        ysx_util::ReportStatus(api, YSX_MOD_STATUS_OK, "角落防乱转 + 遮挡拉远与半透明已启用");
    }
    return 1;
}

extern "C" __declspec(dllexport) void YsXMod_OnToggle(int enabled) {
    g_mod_enabled.store(enabled != 0, std::memory_order_relaxed);
    if (g_sys && g_sys_ability && g_sys->set_enabled) {
        g_sys->set_enabled(g_sys_ability, enabled ? 1 : 0);
    }
    if (!enabled) {
        g_restore_requested.store(true, std::memory_order_relaxed);
    }
}

extern "C" __declspec(dllexport) void YsXMod_Shutdown(void) {
    g_mod_enabled.store(false, std::memory_order_relaxed);
    ClearGpuOcclusionCone();
    if (g_cam && g_cam->unregister_by_mod && g_api && g_api->mod_id) {
        g_cam->unregister_by_mod(g_api->mod_id);
    }
    g_cb_pre = g_cb_post = g_cb_main_post = 0;
}
