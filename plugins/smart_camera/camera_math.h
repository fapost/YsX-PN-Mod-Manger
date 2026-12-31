#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace smart_cam {

constexpr float kPi       = 3.14159265358979323846f;
constexpr float kTwoPi    = 6.28318530717958647692f;
constexpr float kDegToRad = kPi / 180.0f;
constexpr float kRadToDeg = 180.0f / kPi;

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
};

inline float Dot(const Vec3& a, const Vec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec3 Cross(const Vec3& a, const Vec3& b) {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

inline float LenSq(const Vec3& v) { return Dot(v, v); }
inline float Len(const Vec3& v) { return std::sqrt((std::max)(0.0f, LenSq(v))); }

inline Vec3 Normalize(const Vec3& v, const Vec3& fallback = {0.0f, 0.0f, 1.0f}) {
    const float l = Len(v);
    return (l > 1e-5f) ? Vec3{v.x / l, v.y / l, v.z / l} : fallback;
}

inline bool IsFiniteVec3(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline float WrapPi(float rad) {
    while (rad > kPi) rad -= kTwoPi;
    while (rad < -kPi) rad += kTwoPi;
    return rad;
}

inline float ExpAlpha(float rate, float dt) {
    if (dt <= 0.0f || rate <= 0.0f) return 0.0f;
    return 1.0f - std::exp(-rate * dt);
}

struct OrbitAngles {
    float yaw   = 0.0f; // atan2(offset.x, offset.z)
    float pitch = 0.0f; // atan2(offset.y, horiz)
    float dist  = 6.0f;
};

inline OrbitAngles OffsetToOrbit(const Vec3& eye_minus_target) {
    OrbitAngles out{};
    out.dist = Len(eye_minus_target);
    if (out.dist < 1e-4f) return out;
    const float horiz = std::hypot(eye_minus_target.x, eye_minus_target.z);
    out.yaw = (horiz > 1e-4f) ? std::atan2(eye_minus_target.x, eye_minus_target.z) : 0.0f;
    out.pitch = std::atan2(eye_minus_target.y, horiz);
    return out;
}

inline Vec3 OrbitToOffset(float yaw, float pitch, float dist) {
    const float cp = std::cos(pitch);
    const float sp = std::sin(pitch);
    return {
        std::sin(yaw) * cp * dist,
        sp * dist,
        std::cos(yaw) * cp * dist
    };
}

struct CameraConfig {
    bool  corner_stabilize        = true;
    float corner_dist_threshold   = 3.4f;   // Meters below desired distance considered corner/wall-confined
    float corner_max_yaw_deg_s    = 95.0f;  // Max spontaneous yaw speed in tight corners
    float corner_max_pitch_deg_s  = 75.0f;  // Max spontaneous pitch speed in tight corners
    float corner_max_frame_jump_deg = 14.0f; // Hard anti-whip ceiling per frame without manual input
    bool  suppress_corner_autofollow = true;

    // 0 = off, 1 = pull-in/elevate only, 2 = pull-out + dither fade, 3 = full (pull-out + combat + dither fade, default)
    int   occlusion_mode          = 3;
    float distance_scale          = 1.0f;   // Overall gameplay camera distance multiplier (0.7..1.8; overridden by distance_preset if != custom)
    float combat_pullout_extra    = 1.25f;  // Extra pull-back distance during combat lock-on
    float corner_pullout_extra    = 0.75f;  // Extra pull-back distance in occluded corners so view stays wide
    float board_pullout_extra     = 0.65f;  // Extra pull-back distance while riding Mana Board for wider horizon
    float occlusion_elevate_deg   = 6.0f;   // Gentle elevation boost when obstructed (display-only, never locks pitch)
    float min_camera_dist         = 1.25f;  // Minimum distance when floor or non-fade mode pulls camera in
    float wall_margin             = 0.30f;  // Safety clearance before floor / non-fade wall hit point
    float pull_in_rate            = 16.0f;  // Legacy exponential rate (kept for compatibility)
    float pull_out_rate           = 7.5f;   // Legacy exponential rate (kept for compatibility)
    float spring_omega_in         = 18.0f;  // Critically-damped spring frequency on pull-in (rad/s)
    float spring_omega_out        = 6.5f;   // Critically-damped spring frequency on recovery pull-out (rad/s)
    float manual_cooldown_sec     = 1.0f;   // Grace period after stick/mouse input with zero automatic camera intervention
    bool  whisker_probe           = true;   // Multi-ray fan probe (left/right/up) when center ray hits
    float vertical_soft_zone      = 0.045f; // Vertical look-at deadzone on foot (meters) to absorb stair/slope bumps
    float board_vertical_soft_zone = 0.085f; // Vertical look-at deadzone on Mana Board (meters)

    float occluder_alpha          = 0.25f;  // Screen-door dither opacity for blocking walls/props (0.1..0.95)
    float fade_speed              = 10.0f;  // Dither transition speed (1/s)
    float prop_max_extent         = 26.0f;  // Models smaller than this fade whole-model; larger use per-pixel near-fade
    bool  wall_near_fade          = true;   // Per-pixel camera near-fade dither on large merged walls/terrain
};

struct StabilizerState {
    bool  initialized       = false;
    float smooth_yaw        = 0.0f;
    float smooth_pitch      = 0.0f;
    float smooth_dist       = 6.0f;
    float dist_vel          = 0.0f;
    bool  dist_initialized  = false;
    float smooth_look_y     = 0.0f;
    bool  look_y_initialized = false;
    float combat_extra      = 0.0f;
    float board_extra       = 0.0f;
    float occ_pitch_bias    = 0.0f;
    float prev_dyaw         = 0.0f;
    float wall_hold_timer   = 0.0f;
    bool  wall_confined     = false;
    float wall_enter_timer  = 0.0f;
    float wall_exit_timer   = 0.0f;
    bool  wall_occ_active   = false;
    float manual_cooldown_timer = 0.0f;

    void Reset() {
        initialized = false;
        dist_initialized = false;
        dist_vel = 0.0f;
        look_y_initialized = false;
        combat_extra = 0.0f;
        board_extra = 0.0f;
        occ_pitch_bias = 0.0f;
        prev_dyaw = 0.0f;
        wall_hold_timer = 0.0f;
        wall_confined = false;
        wall_enter_timer = 0.0f;
        wall_exit_timer = 0.0f;
        wall_occ_active = false;
        manual_cooldown_timer = 0.0f;
    }
};

struct CornerStepInput {
    OrbitAngles vanilla_post;
    float       desired_dist   = 6.0f;
    float       dt             = 0.016f;
    bool        manual_input   = false;
    bool        in_lock_on     = false;
    bool        wall_hit       = false;
};

struct CornerStepOutput {
    float yaw   = 0.0f;
    float pitch = 0.0f;
    bool  confined = false;
};

// Stabilizes erratic yaw whips and wall ping-pong oscillations inside tight corners.
// Pitch is always passed through untouched so vanilla vertical camera control and pitch limits
// can never stick or deadlock at maximum/minimum elevation.
inline CornerStepOutput StepCornerStabilizer(StabilizerState& st, const CameraConfig& cfg,
                                             const CornerStepInput& in) {
    CornerStepOutput out{};
    out.pitch = in.vanilla_post.pitch;
    st.smooth_pitch = in.vanilla_post.pitch;

    if (!st.initialized || in.dt <= 0.0f || in.dt > 0.25f) {
        st.initialized = true;
        st.smooth_yaw = in.vanilla_post.yaw;
        st.smooth_dist = in.vanilla_post.dist;
        st.prev_dyaw = 0.0f;
        st.wall_confined = in.wall_hit;
        st.wall_hold_timer = in.wall_hit ? 0.35f : 0.0f;
        out.yaw = st.smooth_yaw;
        out.confined = st.wall_confined;
        return out;
    }

    const bool tight_now = in.wall_hit ||
                           (in.vanilla_post.dist < cfg.corner_dist_threshold) ||
                           (in.desired_dist > 1.0f && in.vanilla_post.dist < in.desired_dist * 0.62f);
    if (tight_now) {
        st.wall_hold_timer = 0.35f;
    } else {
        st.wall_hold_timer = (std::max)(0.0f, st.wall_hold_timer - in.dt);
    }
    st.wall_confined = (st.wall_hold_timer > 0.0f);
    out.confined = st.wall_confined;

    if (!cfg.corner_stabilize || !st.wall_confined) {
        st.smooth_yaw = in.vanilla_post.yaw;
        st.prev_dyaw = 0.0f;
        out.yaw = st.smooth_yaw;
        return out;
    }

    float dyaw = WrapPi(in.vanilla_post.yaw - st.smooth_yaw);

    // Detect corner wall ping-pong oscillation (rapid sign reversal of yaw delta)
    const bool sign_flip = (std::fabs(st.prev_dyaw) > 0.002f &&
                            std::fabs(dyaw) > 0.002f &&
                            (dyaw * st.prev_dyaw) < 0.0f);

    if (!in.manual_input) {
        const float max_yaw_step = (std::min)(
            cfg.corner_max_yaw_deg_s * kDegToRad * in.dt,
            cfg.corner_max_frame_jump_deg * kDegToRad);
        const float lock_mult = in.in_lock_on ? 1.6f : 1.0f;
        const float limit = max_yaw_step * lock_mult;

        // Only suppress opposite-sign wall ping-pong or sudden involuntary corner whips.
        // Never zero out small deltas or drag steady rotation so mouse/stick input can never lock.
        if (sign_flip) {
            dyaw = std::clamp(dyaw * 0.25f, -limit * 0.5f, limit * 0.5f);
        } else if (std::fabs(dyaw) > limit) {
            dyaw = std::clamp(dyaw, -limit, limit);
        }
    } else if (sign_flip && std::fabs(dyaw) > 0.28f) {
        // Even with manual input, guard against sudden single-frame >16deg wall-bounce flips
        dyaw = std::clamp(dyaw, -0.28f, 0.28f);
    }

    st.prev_dyaw = dyaw;
    st.smooth_yaw = WrapPi(st.smooth_yaw + dyaw);
    out.yaw = st.smooth_yaw;
    return out;
}

// Classifies a raycast hit as walkable ground/slope/stairs rather than an occluding wall or raised platform.
// Only treats upward-facing hits strictly below player chest while looking low/upward as ground;
// raised platforms, ledges, balconies, and steps blocking a downward/level sightline are occluders!
inline bool IsGroundOrSlopeHit(float normal_y, float hit_y, float look_y, float pitch_rad) {
    if (normal_y > 0.50f && hit_y < look_y - 0.25f && pitch_rad < 0.22f) return true;
    if (hit_y < look_y - 0.55f && pitch_rad < 0.22f) return true;
    return false;
}

// Classifies a downward-facing ceiling / doorway lintel / archway overhead hit.
// Overhead hits must never elevate pitch into the roof or trigger corner confinement/locking.
inline bool IsOverheadCeilingHit(float normal_y, float hit_y, float look_y) {
    if (normal_y < -0.35f) return true;
    if (normal_y < -0.15f && hit_y > look_y + 0.45f) return true;
    return false;
}

// MHW-style post-input grace period: after any stick/mouse adjustment, suspend automatic
// yaw/pitch intervention for cooldown_sec so the camera never fights back.
inline bool StepManualCooldown(StabilizerState& st, bool manual_now, float cooldown_sec, float dt) {
    if (manual_now) {
        st.manual_cooldown_timer = (std::max)(0.0f, cooldown_sec);
    } else if (st.manual_cooldown_timer > 0.0f && dt > 0.0f) {
        st.manual_cooldown_timer = (std::max)(0.0f, st.manual_cooldown_timer - dt);
    }
    return manual_now || (st.manual_cooldown_timer > 0.0f);
}

enum class OcclusionKind : uint8_t {
    Clear = 0,
    Floor = 1,
    OverheadOrDoorway = 2,
    EdgeGraze = 3,
    SolidWall = 4,
};

struct WhiskerProbeInput {
    bool  center_hit = false;
    float center_dist = 6.0f;
    float center_normal_y = 0.0f;
    float center_hit_y = 0.0f;
    float look_y = 1.5f;
    float pitch_rad = 0.0f;
    float desired_dist = 6.0f;

    bool  whiskers_valid = false;
    bool  left_hit = false;
    float left_dist = 6.0f;
    Vec3  left_normal{};
    bool  right_hit = false;
    float right_dist = 6.0f;
    Vec3  right_normal{};
    bool  up_hit = false;
    float up_dist = 6.0f;
    float up_normal_y = 0.0f;
    float up_hit_y = 0.0f;
};

// Multi-ray whisker classifier (MHW-style): distinguishes walkable slopes, doorways/low ceilings,
// single-pillar edge grazes (both sides clear -> prop dither only), and genuine solid walls/corners.
inline OcclusionKind ClassifyWhiskerProbe(const WhiskerProbeInput& in) {
    if (!in.center_hit || in.center_dist >= in.desired_dist - 0.12f) {
        return OcclusionKind::Clear;
    }
    if (IsGroundOrSlopeHit(in.center_normal_y, in.center_hit_y, in.look_y, in.pitch_rad)) {
        return OcclusionKind::Floor;
    }
    if (IsOverheadCeilingHit(in.center_normal_y, in.center_hit_y, in.look_y)) {
        return OcclusionKind::OverheadOrDoorway;
    }
    if (in.whiskers_valid) {
        // Low lintel/ceiling detected by upper whisker right above sightline -> doorway/overhang
        if (in.up_hit && in.up_dist < in.desired_dist * 0.78f &&
            IsOverheadCeilingHit(in.up_normal_y, in.up_hit_y, in.look_y)) {
            return OcclusionKind::OverheadOrDoorway;
        }
        // Close opposing vertical jambs on both left and right -> narrow doorway frame
        if (in.left_hit && in.right_hit && in.left_dist < 2.2f && in.right_dist < 2.2f &&
            Dot(in.left_normal, in.right_normal) < -0.50f) {
            return OcclusionKind::OverheadOrDoorway;
        }
        // Both side whiskers completely clear and not deeply crushed -> thin pillar/tree edge graze
        if (!in.left_hit && !in.right_hit && in.center_dist > in.desired_dist * 0.45f) {
            return OcclusionKind::EdgeGraze;
        }
    }
    return OcclusionKind::SolidWall;
}

// Analytic critically-damped spring arm (MHW-style): fast collapse on sudden obstacles,
// silky overshoot-free recovery when clear (eliminates distance breathing jitter).
inline float StepSpringArm(float& cur, float& vel, float target,
                           float omega_in, float omega_out, float dt) {
    if (dt <= 0.0f) return cur;
    const bool pulling_in = (target < cur);
    const float omega = (std::max)(0.5f, pulling_in ? omega_in : omega_out);
    if (pulling_in && vel > 0.0f) vel = 0.0f;
    else if (!pulling_in && vel < 0.0f) vel *= 0.25f;
    const float x = cur - target;
    const float e = std::exp(-omega * dt);
    const float a = vel + omega * x;
    const float next_x = (x + a * dt) * e;
    vel = (vel - a * omega * dt) * e;
    cur = target + next_x;
    return cur;
}

// MHW-style vertical look-at soft-zone: absorbs small uphill/stair/board micro-bumps while
// strictly clamping max lag so steep drops/jumps never lose framing of the player.
inline float StepVerticalSoftZone(float& smooth_y, float target_y,
                                  float deadzone, float rate, float max_lag, float dt) {
    if (dt <= 0.0f) return smooth_y;
    const float diff = target_y - smooth_y;
    const float adiff = std::fabs(diff);
    if (adiff <= deadzone) {
        smooth_y += diff * ExpAlpha(rate * 0.25f, dt);
    } else {
        const float excess = (diff > 0.0f) ? (diff - deadzone) : (diff + deadzone);
        smooth_y += excess * ExpAlpha(rate, dt);
    }
    const float lag = target_y - smooth_y;
    if (lag > max_lag) smooth_y = target_y - max_lag;
    else if (lag < -max_lag) smooth_y = target_y + max_lag;
    return smooth_y;
}

// Debounces wall occlusion state so single-frame rock/slope/stair triangle grazes never cause
// camera distance or pitch-bias oscillation.
inline bool StepWallOcclusionHysteresis(StabilizerState& st, bool raw_wall_hit, float dt) {
    if (raw_wall_hit) {
        st.wall_enter_timer += dt;
        st.wall_exit_timer = 0.18f;
        if (st.wall_enter_timer >= 0.03f) {
            st.wall_occ_active = true;
        }
    } else {
        st.wall_enter_timer = 0.0f;
        if (st.wall_occ_active) {
            st.wall_exit_timer = (std::max)(0.0f, st.wall_exit_timer - dt);
            if (st.wall_exit_timer <= 0.0f) {
                st.wall_occ_active = false;
            }
        }
    }
    return st.wall_occ_active;
}

struct GpuOcclusionConeResult {
    bool  active    = false;
    float max_depth = 0.0f;
    float r_near    = 0.35f;
    float r_far     = 1.10f;
    float r_slope   = 0.0f;
    float floor_y   = 0.0f;
};

// Computes a perspective-consistent (expanding) occlusion frustum cone from eye toward target
// so multi-layer walls/pillars at different depths dissolve uniformly without inner pillars
// poking inside an outer cutout, while stopping strictly in front of the player's full vertical
// body cylinder (feet to head + body radius) at every camera pitch angle.
inline GpuOcclusionConeResult ComputeGpuOcclusionCone(
    const Vec3& eye, const Vec3& target,
    bool has_player_pos, const Vec3& player_pos,
    bool solid_wall, bool med_occ,
    float& smooth_r_near, float& smooth_r_far, bool was_active, float dt) {
    GpuOcclusionConeResult out{};
    const Vec3 delta = target - eye;
    const float cam_to_target = Len(delta);
    if (cam_to_target < 0.85f || !IsFiniteVec3(eye) || !IsFiniteVec3(target)) {
        return out;
    }

    const Vec3 fwd = delta * (1.0f / cam_to_target);
    float max_depth = cam_to_target - (solid_wall ? 0.35f : (med_occ ? 0.45f : 0.60f));
    if (has_player_pos && IsFiniteVec3(player_pos) && Len(player_pos - target) < 25.0f) {
        constexpr float kPlayerHeight = 1.85f;
        constexpr float kPlayerRadius = 0.48f;
        constexpr float kPlayerSafety = 0.15f;
        const float z_feet = Dot(player_pos - eye, fwd);
        const float horiz = std::sqrt((std::max)(0.0f, 1.0f - fwd.y * fwd.y));
        const float z_body_front = z_feet + (std::min)(0.0f, kPlayerHeight * fwd.y) - kPlayerRadius * horiz;
        const float player_limit = z_body_front - kPlayerSafety;
        if (player_limit < max_depth) max_depth = player_limit;
    }
    if (max_depth <= 0.15f) {
        return out;
    }

    // Perspective-aligned expanding frustum: smaller near lens, wider near player (r_slope > 0)
    // so foreground cliffs (layer 1) and inner rock pillars (layer 2) share the same angular portal.
    const float goal_r_near = solid_wall ? 0.48f : (med_occ ? 0.42f : 0.35f);
    const float raw_r_far   = solid_wall ? 2.35f : (med_occ ? 1.75f : 1.10f);
    const float goal_r_far  = (std::min)(raw_r_far, goal_r_near + max_depth * 0.75f);
    const float rate = solid_wall ? 10.0f : (med_occ ? 8.5f : 6.0f);
    const float a = ExpAlpha(rate, dt);
    if (!was_active) {
        smooth_r_near = goal_r_near;
        smooth_r_far  = goal_r_far;
    } else {
        smooth_r_near += (goal_r_near - smooth_r_near) * a;
        smooth_r_far  += (goal_r_far  - smooth_r_far)  * a;
    }

    out.active    = true;
    out.max_depth = max_depth;
    out.r_near    = smooth_r_near;
    out.r_far     = smooth_r_far;
    out.r_slope   = (smooth_r_far - smooth_r_near) / max_depth;
    // Protect flat ground beneath player's feet when looking level/down; allow elevated bridges/ledges
    // to dissolve when camera looks upward from below the player.
    out.floor_y   = (eye.y < target.y - 0.25f) ? (eye.y - 0.50f) : (target.y - 1.22f);
    return out;
}

} // namespace smart_cam
