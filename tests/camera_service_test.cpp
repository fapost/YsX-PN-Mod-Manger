#include "ysx_camera_arbiter.h"
#include "plugins/smart_camera/camera_math.h"
#include "plugins/core_ui/icon_uv_fix.h"
#include "plugins/core_ui/dxbc_occlusion.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

void TestArbiterPriorityAndCoexistence() {
    ysx_camera::Arbiter arb;
    std::vector<std::string> log;
    bool photo_active = false;

    auto make_desc = [&](const char* mod, uint32_t stage, int32_t prio, YsXCameraCallbackFn fn, void* ud) {
        YsXCameraCallbackDesc d{};
        d.struct_size = sizeof(d);
        d.mod_id = mod;
        d.stage = stage;
        d.priority = prio;
        d.callback = fn;
        d.user_data = ud;
        return d;
    };

    // Invalid registrations must fail cleanly
    YsXCameraCallbackDesc bad{};
    assert(arb.Register(&bad) == 0);
    bad.struct_size = sizeof(bad);
    bad.mod_id = "";
    bad.callback = [](const YsXCameraCallbackContext*, void*) -> int { return 0; };
    assert(arb.Register(&bad) == 0);
    bad.mod_id = "test";
    bad.stage = 99u;
    assert(arb.Register(&bad) == 0);

    struct ExCtx {
        bool* active;
        std::vector<std::string>* log;
        const char* tag;
    };
    ExCtx photo_low{&photo_active, &log, "photo_low"};
    ExCtx photo_high{&photo_active, &log, "photo_high"};

    auto ex_fn = [](const YsXCameraCallbackContext*, void* ud) -> int {
        auto* c = static_cast<ExCtx*>(ud);
        c->log->push_back(c->tag);
        return *(c->active) ? 1 : 0;
    };

    auto d1 = make_desc("Photo_Mode", YSX_CAMERA_STAGE_EXCLUSIVE, 100, ex_fn, &photo_low);
    auto d2 = make_desc("Photo_Mode", YSX_CAMERA_STAGE_EXCLUSIVE, 1000, ex_fn, &photo_high);
    const uint64_t h1 = arb.Register(&d1);
    const uint64_t h2 = arb.Register(&d2);
    assert(h1 != 0 && h2 != 0 && h1 != h2);

    auto gp_fn = [](const YsXCameraCallbackContext* ctx, void* ud) -> int {
        auto* l = static_cast<std::vector<std::string>*>(ud);
        l->push_back(ctx->exclusive_active ? "smart_paused" : "smart_run");
        return 0;
    };
    auto d3 = make_desc("smart_camera", YSX_CAMERA_STAGE_FOLLOW_POST, 50, gp_fn, &log);
    const uint64_t h3 = arb.Register(&d3);
    assert(h3 != 0 && arb.Count() == 3);

    YsXCameraCallbackContext ctx{};
    ctx.struct_size = sizeof(ctx);
    ctx.dt = 0.016f;

    // 1. Photo Mode inactive -> exclusive returns false, gameplay runs normally
    assert(!arb.DispatchExclusive(ctx));
    assert(!arb.IsExclusiveActive());
    arb.DispatchStage(YSX_CAMERA_STAGE_FOLLOW_POST, ctx);
    assert(log.size() == 3 && log[0] == "photo_high" && log[1] == "photo_low" && log[2] == "smart_run");

    // 2. Photo Mode active -> highest priority exclusive claims frame, lower exclusive skipped
    log.clear();
    photo_active = true;
    assert(arb.DispatchExclusive(ctx));
    assert(arb.IsExclusiveActive());
    arb.DispatchStage(YSX_CAMERA_STAGE_FOLLOW_POST, ctx);
    assert(log.size() == 2 && log[0] == "photo_high" && log[1] == "smart_paused");

    // 3. UnregisterByMod (case-insensitive) releases exclusive ownership & removes owner's callbacks only
    arb.UnregisterByMod("photo_mode");
    assert(!arb.IsExclusiveActive());
    assert(arb.Count() == 1);

    log.clear();
    assert(!arb.DispatchExclusive(ctx));
    arb.DispatchStage(YSX_CAMERA_STAGE_FOLLOW_POST, ctx);
    assert(log.size() == 1 && log[0] == "smart_run");

    // 4. Individual handle unregister
    assert(arb.Unregister(h3) == 1);
    assert(arb.Unregister(h3) == 0);
    assert(arb.Count() == 0);
}

void TestCornerStabilizerAndOcclusionMath() {
    using namespace smart_cam;
    CameraConfig cfg{};
    StabilizerState st{};

    // Initialize in open space
    CornerStepInput in{};
    in.vanilla_post = {0.0f, 0.20f, 6.0f};
    in.desired_dist = 6.0f;
    in.dt = 0.016f;
    auto r0 = StepCornerStabilizer(st, cfg, in);
    assert(std::fabs(r0.yaw) < 1e-5f && !r0.confined);

    // Sudden 90-degree corner snap without manual input (wall crushed camera to 1.8m)
    in.vanilla_post = {kPi * 0.5f, 0.20f, 1.8f};
    in.wall_hit = true;
    in.manual_input = false;
    auto r1 = StepCornerStabilizer(st, cfg, in);
    assert(r1.confined);
    // Spontaneous yaw change in a single 16ms frame must be tightly bounded (< 3 degrees)
    assert(std::fabs(r1.yaw) < 0.05f);

    // Corner ping-pong reversal test: rapid opposite sign whip gets damped even harder
    const float prev_yaw = r1.yaw;
    in.vanilla_post = {-kPi * 0.5f, 0.20f, 1.8f};
    auto r2 = StepCornerStabilizer(st, cfg, in);
    assert(std::fabs(r2.yaw - prev_yaw) < 0.02f);

    // Manual input in open space passes through 1:1 with zero lag
    st.Reset();
    in.vanilla_post = {0.0f, 0.20f, 6.0f};
    in.wall_hit = false;
    StepCornerStabilizer(st, cfg, in);
    in.vanilla_post = {0.45f, 0.35f, 6.0f};
    in.manual_input = true;
    auto r_open = StepCornerStabilizer(st, cfg, in);
    assert(!r_open.confined && std::fabs(r_open.yaw - 0.45f) < 1e-4f && std::fabs(r_open.pitch - 0.35f) < 1e-4f);

    // Orbit round-trip check
    const Vec3 off = OrbitToOffset(0.7f, 0.25f, 5.5f);
    const OrbitAngles back = OffsetToOrbit(off);
    assert(std::fabs(back.yaw - 0.7f) < 1e-4f);
    assert(std::fabs(back.pitch - 0.25f) < 1e-4f);
    assert(std::fabs(back.dist - 5.5f) < 1e-4f);

    // Pitch pass-through regression: even at max (+60 deg) or min (-40 deg) pitch while
    // wall-confined without gamepad input, vertical adjustments must NEVER stick or lag.
    st.Reset();
    in.vanilla_post = {0.0f, 1.0472f, 1.8f}; // +60 deg max pitch in corner
    in.wall_hit = true;
    in.manual_input = false;
    StepCornerStabilizer(st, cfg, in);
    in.vanilla_post = {0.0f, 1.03f, 1.8f}; // tiny downward pitch nudge back from max
    auto r_pitch = StepCornerStabilizer(st, cfg, in);
    assert(r_pitch.confined && std::fabs(r_pitch.pitch - 1.03f) < 1e-5f);
    in.vanilla_post = {0.0f, -0.6981f, 1.8f}; // -40 deg min pitch
    auto r_min_pitch = StepCornerStabilizer(st, cfg, in);
    assert(std::fabs(r_min_pitch.pitch - (-0.6981f)) < 1e-5f);

    // Slope / stair, raised platform / balcony, & overhead ceiling/doorway classification regression
    assert(IsGroundOrSlopeHit(0.58f, 1.0f, 1.5f, 0.15f));   // 54 deg steep hillside = ground
    assert(IsGroundOrSlopeHit(0.10f, 0.5f, 1.5f, 0.10f));   // stair riser below waist = ground
    assert(!IsGroundOrSlopeHit(0.05f, 1.4f, 1.5f, 0.10f));  // vertical wall at chest height = wall
    assert(!IsGroundOrSlopeHit(1.0f, 1.75f, 1.5f, 0.12f));  // raised stone platform above chest = occluder (must fade!)
    assert(!IsGroundOrSlopeHit(1.0f, 1.10f, 1.5f, 0.35f));  // looking down over platform/ledge = occluder (must fade!)
    assert(IsOverheadCeilingHit(-0.95f, 2.8f, 1.5f));       // flat ceiling / doorway lintel = overhead
    assert(IsOverheadCeilingHit(-0.22f, 2.2f, 1.5f));       // sloped archway overhead = overhead
    assert(!IsOverheadCeilingHit(0.0f, 1.5f, 1.5f));        // vertical side wall != overhead

    // Slow/gentle yaw rotation while wall-confined without flagged gamepad input (e.g. mouse pan)
    // must NEVER be zeroed out or deadlocked!
    st.Reset();
    in.vanilla_post = {0.0f, 0.15f, 1.8f};
    in.wall_hit = true;
    in.manual_input = false;
    StepCornerStabilizer(st, cfg, in);
    in.vanilla_post = {0.0012f, 0.15f, 1.8f}; // tiny mouse pan (< 0.0015 rad)
    auto r_slow = StepCornerStabilizer(st, cfg, in);
    assert(r_slow.confined && std::fabs(r_slow.yaw - 0.0012f) < 1e-6f);
    in.vanilla_post = {0.015f, 0.15f, 1.8f};  // normal steady turn within speed cap
    auto r_steady = StepCornerStabilizer(st, cfg, in);
    assert(std::fabs(r_steady.yaw - 0.015f) < 1e-6f);

    st.Reset();
    // Single-frame stray triangle hit on a rocky slope must NOT trigger wall occlusion
    assert(!StepWallOcclusionHysteresis(st, true, 0.016f));
    assert(!StepWallOcclusionHysteresis(st, false, 0.016f));
    // Sustained wall hit (>30ms) activates cleanly and stays steady over 1-frame dropouts
    assert(!StepWallOcclusionHysteresis(st, true, 0.016f));
    assert(StepWallOcclusionHysteresis(st, true, 0.016f));
    assert(StepWallOcclusionHysteresis(st, false, 0.016f)); // hysteresis holds smoothly

    // 1. Critically-damped spring-arm: fast collapse, smooth recovery, zero overshoot
    float sd = 6.0f, sv = 0.0f;
    for (int i = 0; i < 60; ++i) {
        StepSpringArm(sd, sv, 2.0f, cfg.spring_omega_in, cfg.spring_omega_out, 0.016f);
        assert(sd >= 1.999f); // zero inward overshoot
    }
    assert(std::fabs(sd - 2.0f) < 0.01f);
    for (int i = 0; i < 120; ++i) {
        StepSpringArm(sd, sv, 6.0f, cfg.spring_omega_in, cfg.spring_omega_out, 0.016f);
        assert(sd <= 6.001f); // zero outward overshoot
    }
    assert(std::fabs(sd - 6.0f) < 0.01f);

    // 2. Manual input cooldown timer: stays active for ~1.0s after input ends, then expires cleanly
    st.Reset();
    assert(StepManualCooldown(st, true, 1.0f, 0.016f));
    assert(StepManualCooldown(st, false, 1.0f, 0.50f));
    assert(st.manual_cooldown_timer > 0.45f);
    assert(!StepManualCooldown(st, false, 1.0f, 0.60f));
    assert(st.manual_cooldown_timer == 0.0f);

    // 3. Multi-ray whisker classification: overhead doorway, opposing jamb doorway, edge graze, solid wall
    WhiskerProbeInput wp{};
    wp.center_hit = true; wp.center_dist = 3.5f; wp.center_normal_y = 0.0f;
    wp.center_hit_y = 1.6f; wp.look_y = 1.5f; wp.desired_dist = 6.0f;
    wp.whiskers_valid = true;
    // Both sides open -> thin pillar / tree edge graze
    assert(ClassifyWhiskerProbe(wp) == OcclusionKind::EdgeGraze);
    // Upper whisker hits overhead lintel -> doorway/overhead
    wp.up_hit = true; wp.up_dist = 2.4f; wp.up_normal_y = -0.92f; wp.up_hit_y = 2.7f;
    assert(ClassifyWhiskerProbe(wp) == OcclusionKind::OverheadOrDoorway);
    // Opposing doorway jambs on left & right -> doorway
    wp.up_hit = false;
    wp.left_hit = true; wp.left_dist = 1.6f; wp.left_normal = {1.0f, 0.0f, 0.0f};
    wp.right_hit = true; wp.right_dist = 1.7f; wp.right_normal = {-1.0f, 0.0f, 0.0f};
    assert(ClassifyWhiskerProbe(wp) == OcclusionKind::OverheadOrDoorway);
    // Single-side wall + center wall (same-facing) -> SolidWall
    wp.right_hit = false; wp.left_normal = {0.0f, 0.0f, 1.0f};
    assert(ClassifyWhiskerProbe(wp) == OcclusionKind::SolidWall);

    // 4. Vertical look-at soft-zone: damps tiny stair bump & clamps max lag on big fall
    float sy = 10.0f;
    StepVerticalSoftZone(sy, 10.03f, 0.05f, 12.0f, 0.25f, 0.016f);
    assert(std::fabs(sy - 10.0f) < 0.005f); // micro-bump absorbed inside deadzone
    StepVerticalSoftZone(sy, 8.0f, 0.05f, 12.0f, 0.25f, 0.016f);
    assert(sy <= 8.2501f && sy >= 7.9999f); // max lag strictly bounded to 0.25m

    // 5. Same-pivot yaw continuity on exiting wall confinement (minimap jitter regression):
    // When StepCornerStabilizer operates on eng_orbit and confinement ends, yaw must stay continuous.
    st.Reset();
    in.vanilla_post = {0.50f, 0.25f, 5.8f};
    in.wall_hit = false;
    in.manual_input = false;
    StepCornerStabilizer(st, cfg, in);
    in.vanilla_post = {0.51f, 0.25f, 5.75f}; // gentle walking auto-follow
    auto r_walk = StepCornerStabilizer(st, cfg, in);
    assert(!r_walk.confined && std::fabs(WrapPi(r_walk.yaw - 0.51f)) < 1e-6f);

    // 6. Multi-layer GPU occlusion frustum & player capsule protection:
    // Expanding cone (r_slope > 0) opens uniform angular portal across layer 1 (z=1.5m) and layer 2 (z=3.8m),
    // and downward pitch strictly keeps the player's head/torso outside max_depth.
    float sr_near = 0.35f, sr_far = 1.10f;
    const Vec3 eye_lvl{0.0f, 1.5f, -6.0f}, tgt_lvl{0.0f, 1.3f, 0.0f}, feet_lvl{0.0f, 0.0f, 0.0f};
    auto cone_wall = ComputeGpuOcclusionCone(eye_lvl, tgt_lvl, true, feet_lvl, true, false,
                                             sr_near, sr_far, false, 0.016f);
    assert(cone_wall.active && cone_wall.r_slope > 0.20f);
    const float r_layer1 = cone_wall.r_near + cone_wall.r_slope * 1.5f;
    const float r_layer2 = cone_wall.r_near + cone_wall.r_slope * 3.8f;
    assert(r_layer2 > r_layer1 && r_layer2 >= 1.65f); // deeper layer 2 pillars widen cleanly, never shrink
    assert(cone_wall.max_depth < 6.0f - 0.55f);       // player torso strictly beyond max_depth

    // Steep 45-deg downward pitch: player head (+1.85m Y) is ~1.31m closer along fwd than feet
    const Vec3 eye_dn{0.0f, 4.5f, -4.5f}, tgt_dn{0.0f, 1.3f, 0.0f}, feet_dn{0.0f, 0.0f, 0.0f};
    const Vec3 fwd_dn = Normalize(tgt_dn - eye_dn);
    const float z_head_front = Dot(Vec3{0.0f, 1.85f, 0.0f} - eye_dn, fwd_dn) - 0.45f * std::sqrt(1.0f - fwd_dn.y * fwd_dn.y);
    auto cone_dn = ComputeGpuOcclusionCone(eye_dn, tgt_dn, true, feet_dn, true, false,
                                           sr_near, sr_far, false, 0.016f);
    assert(cone_dn.active && cone_dn.max_depth < z_head_front);

    // Lock-on: target is 5m ahead of player -> cone must stop strictly in front of player, not target
    const Vec3 tgt_lock{0.0f, 1.3f, 5.0f};
    auto cone_lock = ComputeGpuOcclusionCone(eye_lvl, tgt_lock, true, feet_lvl, true, false,
                                             sr_near, sr_far, false, 0.016f);
    assert(cone_lock.active && cone_lock.max_depth < 5.5f);
}

void TestIconUvRescaling() {
    using namespace ysx_icon_uv;
    // 1. Vanilla 1x ui_item_icon (2048x4096, cell 128x128): must remain untouched
    float r1[4] = {7.0f * 128.0f, 3.0f * 128.0f, 128.0f, 128.0f};
    assert(!RescaleIconUvRect(0u, 2048u, 4096u, r1));
    assert(r1[0] == 7.0f * 128.0f && r1[1] == 3.0f * 128.0f && r1[2] == 128.0f && r1[3] == 128.0f);

    // 2. 2x HD ui_item_icon (4096x8192): vanilla computed orig_cols=32 for idx=55 -> (23*128, 1*128, 128, 128)
    // Rescaler must recover idx=55 and emit (7*256, 3*256, 256, 256) with identical normalized UVs!
    float r2[4] = {23.0f * 128.0f, 1.0f * 128.0f, 128.0f, 128.0f};
    assert(RescaleIconUvRect(0u, 4096u, 8192u, r2));
    assert(std::fabs(r2[0] - 7.0f * 256.0f) < 1e-4f);
    assert(std::fabs(r2[1] - 3.0f * 256.0f) < 1e-4f);
    assert(std::fabs(r2[2] - 256.0f) < 1e-4f && std::fabs(r2[3] - 256.0f) < 1e-4f);
    assert(std::fabs((r2[0] / 4096.0f) - (7.0f * 128.0f / 2048.0f)) < 1e-6f);
    assert(std::fabs((r2[1] / 8192.0f) - (3.0f * 128.0f / 4096.0f)) < 1e-6f);

    // 3. ui_key: JP 2048x512 & CN 1024x1024 are both 1x (untouched); CN 2x HD 2048x2048 rescales 64->128
    float rk_jp[4] = {64.0f, 0.0f, 64.0f, 64.0f};
    float rk_cn[4] = {64.0f, 0.0f, 64.0f, 64.0f};
    assert(!RescaleIconUvRect(1u, 2048u, 512u, rk_jp));
    assert(!RescaleIconUvRect(1u, 1024u, 1024u, rk_cn));
    // idx=18 on 2048x2048: orig_cols=32 -> (18*64, 0, 64, 64); scaled -> cols=16, col=2, row=1 -> (256, 128, 128, 128)
    float rk_hd[4] = {18.0f * 64.0f, 0.0f, 64.0f, 64.0f};
    assert(RescaleIconUvRect(1u, 2048u, 2048u, rk_hd));
    assert(std::fabs(rk_hd[0] - 256.0f) < 1e-4f && std::fabs(rk_hd[1] - 128.0f) < 1e-4f);
    assert(std::fabs(rk_hd[2] - 128.0f) < 1e-4f && std::fabs(rk_hd[3] - 128.0f) < 1e-4f);

    // 4. Invalid/empty rects fail cleanly
    float rbad[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    assert(!RescaleIconUvRect(0u, 4096u, 8192u, rbad));
    assert(!RescaleIconUvRect(9u, 4096u, 8192u, r2));
}

void TestDxbcOcclusionSanity() {
    std::vector<uint8_t> out;
    const uint8_t bogus[64] = {'N', 'O', 'P', 'E'};
    assert(!dxbc_occlusion::TryPatchPixelShader(nullptr, 0, out));
    assert(!dxbc_occlusion::TryPatchPixelShader(bogus, sizeof(bogus), out));
    assert(dxbc_occlusion::IsShexDeclOpcode(0x35u)); // dcl_immediateConstantBuffer
    assert(dxbc_occlusion::IsShexDeclOpcode(0x59u)); // dcl_constantbuffer
    assert(!dxbc_occlusion::IsShexDeclOpcode(0xA7u)); // ld_structured (executable!)
    assert(sizeof(dxbc_occlusion::kOccSnippetTokens) / sizeof(uint32_t) == 485u);
    assert(sizeof(dxbc_occlusion::kOccTempOffsets) / sizeof(uint16_t) == 125u);
}

} // namespace

int main() {
    TestArbiterPriorityAndCoexistence();
    TestCornerStabilizerAndOcclusionMath();
    TestIconUvRescaling();
    TestDxbcOcclusionSanity();
    std::puts("PASS ysx.camera arbiter, corner/occlusion math, HD icon UV rescale, and DXBC patcher sanity");
    return 0;
}
