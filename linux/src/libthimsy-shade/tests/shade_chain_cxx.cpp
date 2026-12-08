// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The shared planner and bundle reader compiled as C++17 (make check-core): Android's bundle runner
// includes nano/shade/ShadeChainPlan.h and ShadeBundle.h from C++ at SA1 (slang-global-shaders.md
// 5.6), so a C-only construct in them fails here first. Nothing runs: the object is built only.
#include "ShadeBundle.h"
#include "ShadeChainPlan.h"

int shade_chain_cxx_uses(const sb_manifest* m) {
    scp_caps caps;
    scp_load load;
    scp_size sizes[SB_MAX_PASSES];
    scp_size original = {320, 240}, viewport = {640, 480};
    scp_geometry g;
    scp_history h;
    scp_timing t;
    float mvp[16];
    memset(&caps, 0, sizeof(caps));
    caps.gles_major = 3;
    if (!scp_plan_load(m, &caps, &load)) return 0;
    scp_pass_sizes(m, original, viewport, nullptr, 4096, sizes);
    scp_history_init(&h, m->history);
    scp_history_push(&h, scp_history_next(&h));
    scp_timing_init(&t);
    scp_timing_present(&t, 1);
    scp_mvp(scp_affine_scale(640.0f, 480.0f), 640, 480, mvp);
    return scp_geometry_plan(GS_TARGET_SURFACE, 640, 480, nullptr, nullptr, 640, 480, &g) &&
           scp_chain_bytes(m, &load, sizes, original, nullptr, 0) > 0 && scp_budget_bytes(0) > 0 &&
           scp_history_slot(&h, 1) < 0 && mvp[0] > 0.0f;
}
