/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * ShadeBundle.h and GlobalShaderModel.h compiled as C11, as libthimsy-shade compiles them (built with
 * -std=c11 -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes in the shaderc test build). The C++
 * test calls the one function, so a header that stops compiling as C fails the suite. */
#include "shade/ShadeBundle.h"

static sb_manifest g_manifest;
static sb_param g_params[4];
static sb_bind g_binds[8];

int shade_bundle_c11_check(void);

int shade_bundle_c11_check(void) {
    static const char text[] =
        "thimsy-bundle 2\n"
        "target surface\n"
        "target-from default\n"
        "needs es300\n"
        "geometry quad01\n"
        "preamble bare\n"
        "pass 0 pass0 scale=viewport:1,viewport:1 filter=unspec wrap=border mipmap=0 format=rgba8 variants=es300\n"
        "bind 0 TUV.MVP mvp\n"
        "bind 0 Source source\n";
    char err[128];
    char out[1024];
    gs_target_resolved own;
    char line[64];
    sb_manifest_init(&g_manifest, g_params, 4, g_binds, 8);
    if (sb_manifest_parse(text, sizeof(text) - 1, &g_manifest, err, sizeof(err)) != SB_PARSE_OK) return 0;
    if (sb_manifest_write(&g_manifest, out, sizeof(out)) != sizeof(text) - 1) return 0;
    if (strcmp(out, text) != 0) return 0;
    own.target = g_manifest.target;
    own.origin = g_manifest.target_from;
    gs_shader_target_format(own, line, sizeof(line));
    if (!gs_shader_target_parse(line, strlen(line), &own)) return 0;
    return gs_target_resolve_own(GS_TARGET_COMPOSITION, own).target == GS_TARGET_COMPOSITION;
}
