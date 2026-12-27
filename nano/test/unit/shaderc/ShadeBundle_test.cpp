// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// Test 12.3 (docs/linux/slang-global-shaders.md): the bundle manifest's writer against its parser,
// both in nano/shade/ShadeBundle.h, for every item of formats 1 and 2; the parser's strictness; the
// deps file, the published value and the SHA-256 the cache key and the names use. The parser runs
// in games and in SurfaceFlinger on files from storage, so a wrong refusal or a missed one matters.
// The round trips cannot see a mistake the writer and the parser share, so the text and the tables
// are also held to values written out here.
#include "shade/ShadeBundle.h"

#include <clocale>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <dirent.h>

#include <gtest/gtest.h>

extern "C" int shade_bundle_c11_check(void);
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size);  // shade_bundle_fuzzer.cpp

namespace {

struct Tables {
    std::vector<sb_param> params;
    std::vector<sb_bind> binds;
    std::unique_ptr<sb_manifest> m;
    explicit Tables(int paramCap = 64, int bindCap = 256) : params(paramCap), binds(bindCap), m(new sb_manifest) {
        sb_manifest_init(m.get(), params.data(), paramCap, binds.data(), bindCap);
    }
};

std::string write(const sb_manifest* m) {
    std::vector<char> buf(sb_manifest_write(m, nullptr, 0) + 1);
    sb_manifest_write(m, buf.data(), buf.size());
    return std::string(buf.data());
}

int parse(const std::string& text, Tables* t, std::string* err = nullptr) {
    char e[256] = {0};
    const int r = sb_manifest_parse(text.data(), text.size(), t->m.get(), e, sizeof(e));
    if (err) *err = e;
    return r;
}

void addBind(sb_manifest* m, int pass, const char* name, sb_bind_kind kind, int index, const char* ref, int vec2) {
    sb_bind& b = m->binds[m->bind_count++];
    memset(&b, 0, sizeof(b));
    b.pass = pass;
    snprintf(b.name, sizeof(b.name), "%s", name);
    b.kind = kind;
    b.index = index;
    snprintf(b.ref, sizeof(b.ref), "%s", ref);
    b.vec2 = vec2;
}

// A format-2 manifest with every item and every bind kind.
void fillFormat2(sb_manifest* m) {
    m->format = 2;
    m->target = GS_TARGET_COMPOSITION;
    m->target_from = GS_ORIGIN_PRESET;
    m->needs = SB_NEEDS_ES310;
    m->geometry_quad01 = 1;
    m->preamble_bare = 1;
    m->builtin = GS_TYPE_CRT_SIMPLE;
    snprintf(m->source, sizeof(m->source), "%s", "/data/media/0/GammaShader/crt dir/crt-geom.slangp");
    snprintf(m->compiler, sizeof(m->compiler), "%s", "thimsy-shaderc 1.0.0 glslang=15.1.0 spirv-cross=vulkan-sdk-1.4.304.0");
    // Each pass's two axes, so every scale type shows on both axes somewhere.
    const sb_scale_type tx[4] = {SB_SCALE_SOURCE, SB_SCALE_ORIGINAL, SB_SCALE_ABSOLUTE, SB_SCALE_VIEWPORT};
    const float fx[4] = {2.0f, 0.5f, 320.0f, 1.0f};
    const sb_scale_type ty[4] = {SB_SCALE_ORIGINAL, SB_SCALE_ABSOLUTE, SB_SCALE_VIEWPORT, SB_SCALE_SOURCE};
    const float fy[4] = {0.25f, 240.0f, 1.0f, 2.0f};
    const sb_filter filters[4] = {SB_FILTER_LINEAR, SB_FILTER_NEAREST, SB_FILTER_UNSPEC, SB_FILTER_LINEAR};
    const sb_wrap wraps[4] = {SB_WRAP_BORDER, SB_WRAP_EDGE, SB_WRAP_REPEAT, SB_WRAP_MIRROR};
    const sb_format formats[4] = {SB_FMT_RGBA16F, SB_FMT_SRGB8, SB_FMT_R32UI, SB_FMT_RGBA8};
    const unsigned variants[4] = {SB_VARIANT_ES100 | SB_VARIANT_ES300, SB_VARIANT_ES300, SB_VARIANT_ES310,
                                  SB_VARIANT_ES300 | SB_VARIANT_SKSL | SB_VARIANT_SPIRV};
    for (int i = 0; i < 4; i++) {
        sb_pass& p = m->passes[i];
        snprintf(p.file, sizeof(p.file), "pass%d", i);
        p.scale_given = 1;
        p.sx.type = tx[i];
        p.sx.factor = fx[i];
        p.sy.type = ty[i];
        p.sy.factor = fy[i];
        p.filter = filters[i];
        p.wrap = wraps[i];
        p.mipmap = i % 2;
        p.format = formats[i];
        p.variants = variants[i];
    }
    snprintf(m->passes[1].alias, sizeof(m->passes[1].alias), "%s", "crt_glow");
    m->passes[2].frame_count_mod = 2;
    m->pass_count = 4;
    sb_param& a = m->params[m->param_count++];
    snprintf(a.uniform, sizeof(a.uniform), "%s", "CURVATURE");
    snprintf(a.key, sizeof(a.key), "%s", "file:CURVATURE");
    a.def = 0.5f;
    a.min = 0.0f;
    a.max = 1.0f;
    a.step = 0.05f;
    sb_param& b = m->params[m->param_count++];
    snprintf(b.uniform, sizeof(b.uniform), "%s", "BLOOM_STRENGTH");
    snprintf(b.key, sizeof(b.key), "%s", "file:BLOOM_STRENGTH");
    b.def = -1.25f;
    b.min = -3.0f;
    b.max = 3.0f;
    b.step = 0.0f;
    for (int i = 0; i < 2; i++) {
        sb_lut& l = m->luts[m->lut_count++];
        snprintf(l.name, sizeof(l.name), "%s", i == 0 ? "shadowMask" : "SamplerLUT");
        snprintf(l.file, sizeof(l.file), "%s", i == 0 ? "lut-shadowMask.rgba" : "lut-SamplerLUT.rgba");
        l.width = i == 0 ? 6 : 1024;
        l.height = i == 0 ? 4 : 32;
        l.filter_linear = i;
        l.wrap = i == 0 ? SB_WRAP_REPEAT : SB_WRAP_EDGE;
        l.mipmap = 1 - i;
    }
    m->history = 3;
    m->feedback[1] = 1;
    m->fragcoord_last = 1;
    addBind(m, 0, "TUV.MVP", SB_BIND_MVP, -1, "", 0);
    addBind(m, 0, "TPV.OutputSize", SB_BIND_OUTPUT_SIZE, -1, "", 0);
    addBind(m, 0, "TPF.FinalViewportSize", SB_BIND_FINAL_VIEWPORT_SIZE, -1, "", 0);
    addBind(m, 0, "TPF.FrameCount", SB_BIND_FRAME_COUNT, -1, "", 0);
    addBind(m, 0, "TPF.FrameDirection", SB_BIND_FRAME_DIRECTION, -1, "", 0);
    addBind(m, 0, "TPF.Rotation", SB_BIND_ROTATION, -1, "", 0);
    addBind(m, 0, "TPF.OriginalAspect", SB_BIND_ORIGINAL_ASPECT, -1, "", 0);
    addBind(m, 0, "TPF.OriginalAspectRotated", SB_BIND_ORIGINAL_ASPECT_ROTATED, -1, "", 0);
    addBind(m, 0, "TPF.OriginalFPS", SB_BIND_ORIGINAL_FPS, -1, "", 0);
    addBind(m, 0, "TPF.FrameTimeDelta", SB_BIND_FRAME_TIME_DELTA, -1, "", 0);
    addBind(m, 0, "TPF.TotalSubFrames", SB_BIND_SUBFRAMES, -1, "", 0);
    addBind(m, 0, "Original", SB_BIND_ORIGINAL, -1, "", 0);
    addBind(m, 0, "TUF.OriginalSize", SB_BIND_ORIGINAL_SIZE, -1, "", 0);
    addBind(m, 0, "Source", SB_BIND_SOURCE, -1, "", 0);
    addBind(m, 0, "TPF.SourceSize", SB_BIND_SOURCE_SIZE, -1, "", 0);
    addBind(m, 1, "OriginalHistory3", SB_BIND_HISTORY, 3, "", 0);
    addBind(m, 1, "TPF.OriginalHistorySize3", SB_BIND_HISTORY_SIZE, 3, "", 0);
    addBind(m, 2, "crt_glow", SB_BIND_PASS_OUTPUT, 1, "", 0);
    addBind(m, 2, "TPF.PassOutputSize1", SB_BIND_PASS_OUTPUT_SIZE, 1, "", 0);
    addBind(m, 0, "crt_glowFeedback", SB_BIND_PASS_FEEDBACK, 1, "", 0);
    addBind(m, 0, "TPF.PassFeedbackSize1", SB_BIND_PASS_FEEDBACK_SIZE, 1, "", 0);
    addBind(m, 3, "shadowMask", SB_BIND_LUT, -1, "shadowMask", 0);
    addBind(m, 3, "TPF.shadowMaskSize", SB_BIND_LUT_SIZE, -1, "shadowMask", 0);
    addBind(m, 3, "TPF.BLOOM_STRENGTH", SB_BIND_PARAM, -1, "BLOOM_STRENGTH", 0);
    addBind(m, 3, "TPF.HDRMode", SB_BIND_ZERO, -1, "", 0);
    addBind(m, 3, "COLOR_unknown", SB_BIND_UNSET, -1, "", 0);
    addBind(m, 3, "InputSize", SB_BIND_SOURCE_SIZE, -1, "", 1);
}

void expectSameManifest(const sb_manifest* a, const sb_manifest* b) {
    EXPECT_EQ(a->format, b->format);
    EXPECT_EQ(a->target, b->target);
    EXPECT_EQ(a->target_from, b->target_from);
    EXPECT_EQ(a->needs, b->needs);
    EXPECT_EQ(a->geometry_quad01, b->geometry_quad01);
    EXPECT_EQ(a->preamble_bare, b->preamble_bare);
    EXPECT_EQ(a->builtin, b->builtin);
    EXPECT_STREQ(a->source, b->source);
    EXPECT_STREQ(a->compiler, b->compiler);
    ASSERT_EQ(a->pass_count, b->pass_count);
    for (int i = 0; i < a->pass_count; i++) {
        const sb_pass& p = a->passes[i];
        const sb_pass& q = b->passes[i];
        SCOPED_TRACE(i);
        EXPECT_STREQ(p.file, q.file);
        EXPECT_EQ(p.sx.type, q.sx.type);
        EXPECT_EQ(p.sx.factor, q.sx.factor);
        EXPECT_STREQ(p.sx.param, q.sx.param);
        EXPECT_EQ(p.sy.type, q.sy.type);
        EXPECT_EQ(p.sy.factor, q.sy.factor);
        EXPECT_STREQ(p.sy.param, q.sy.param);
        EXPECT_EQ(p.scale_given, q.scale_given);
        EXPECT_EQ(p.filter, q.filter);
        EXPECT_EQ(p.wrap, q.wrap);
        EXPECT_EQ(p.mipmap, q.mipmap);
        EXPECT_EQ(p.format, q.format);
        EXPECT_STREQ(p.alias, q.alias);
        EXPECT_EQ(p.frame_count_mod, q.frame_count_mod);
        EXPECT_EQ(p.final_logical, q.final_logical);
        EXPECT_EQ(p.variants, q.variants);
    }
    ASSERT_EQ(a->param_count, b->param_count);
    for (int i = 0; i < a->param_count; i++) {
        EXPECT_STREQ(a->params[i].uniform, b->params[i].uniform);
        EXPECT_STREQ(a->params[i].key, b->params[i].key);
        EXPECT_EQ(a->params[i].def, b->params[i].def);
        EXPECT_EQ(a->params[i].min, b->params[i].min);
        EXPECT_EQ(a->params[i].max, b->params[i].max);
        EXPECT_EQ(a->params[i].step, b->params[i].step);
    }
    ASSERT_EQ(a->lut_count, b->lut_count);
    for (int i = 0; i < a->lut_count; i++) {
        EXPECT_STREQ(a->luts[i].name, b->luts[i].name);
        EXPECT_STREQ(a->luts[i].file, b->luts[i].file);
        EXPECT_EQ(a->luts[i].width, b->luts[i].width);
        EXPECT_EQ(a->luts[i].height, b->luts[i].height);
        EXPECT_EQ(a->luts[i].filter_linear, b->luts[i].filter_linear);
        EXPECT_EQ(a->luts[i].wrap, b->luts[i].wrap);
        EXPECT_EQ(a->luts[i].mipmap, b->luts[i].mipmap);
    }
    EXPECT_EQ(a->history, b->history);
    EXPECT_EQ(0, memcmp(a->feedback, b->feedback, sizeof(a->feedback)));
    EXPECT_EQ(a->fragcoord_last, b->fragcoord_last);
    ASSERT_EQ(a->bind_count, b->bind_count);
    for (int i = 0; i < a->bind_count; i++) {
        SCOPED_TRACE(a->binds[i].name);
        EXPECT_EQ(a->binds[i].pass, b->binds[i].pass);
        EXPECT_STREQ(a->binds[i].name, b->binds[i].name);
        EXPECT_EQ(a->binds[i].kind, b->binds[i].kind);
        EXPECT_EQ(a->binds[i].index, b->binds[i].index);
        EXPECT_STREQ(a->binds[i].ref, b->binds[i].ref);
        EXPECT_EQ(a->binds[i].vec2, b->binds[i].vec2);
    }
}

}  // namespace

TEST(ShadeBundle, Format2RoundTripsEveryItemAndBindKind) {
    Tables a;
    fillFormat2(a.m.get());
    // Every bind kind is in the manifest above.
    std::vector<int> seen(SB_BIND_KIND_COUNT, 0);
    for (int i = 0; i < a.m->bind_count; i++) seen[a.m->binds[i].kind] = 1;
    for (int k = 0; k < SB_BIND_KIND_COUNT; k++) EXPECT_EQ(1, seen[k]) << sb_bind_kind_name(static_cast<sb_bind_kind>(k));

    const std::string text = write(a.m.get());
    Tables b;
    std::string err;
    ASSERT_EQ(SB_PARSE_OK, parse(text, &b, &err)) << err << "\n" << text;
    expectSameManifest(a.m.get(), b.m.get());
    EXPECT_EQ(text, write(b.m.get()));  // the writer is canonical
    EXPECT_EQ(0u, text.find("thimsy-bundle 2\ntarget composition\ntarget-from preset\nneeds es310\n"));
    EXPECT_NE(std::string::npos, text.find("bind 2 crt_glow pass-output:1\n"));
    EXPECT_NE(std::string::npos, text.find("bind 3 InputSize source-size vec2\n"));
    EXPECT_NE(std::string::npos, text.find("source /data/media/0/GammaShader/crt dir/crt-geom.slangp\n"));
}

TEST(ShadeBundle, Format2TextIsWhatTheDesignSays) {
    Tables a;
    fillFormat2(a.m.get());
    a.m->passes[3].final_logical = 1;
    EXPECT_EQ(
        "thimsy-bundle 2\n"
        "target composition\n"
        "target-from preset\n"
        "needs es310\n"
        "geometry quad01\n"
        "preamble bare\n"
        "source /data/media/0/GammaShader/crt dir/crt-geom.slangp\n"
        "compiler thimsy-shaderc 1.0.0 glslang=15.1.0 spirv-cross=vulkan-sdk-1.4.304.0\n"
        "pass 0 pass0 scale=source:2,original:0.25 filter=linear wrap=border mipmap=0 format=rgba16f variants=es100,es300\n"
        "pass 1 pass1 scale=original:0.5,absolute:240 filter=nearest wrap=edge mipmap=1 format=srgb8 alias=crt_glow variants=es300\n"
        "pass 2 pass2 scale=absolute:320,viewport:1 filter=unspec wrap=repeat mipmap=0 format=r32ui mod=2 variants=es310\n"
        "pass 3 pass3 scale=viewport:1,source:2 filter=linear wrap=mirror mipmap=1 format=rgba8 final-logical variants=es300,sksl,spirv\n"
        "builtin crt-simple\n"
        "param CURVATURE file:CURVATURE 0.5 0 1 0.05\n"
        "param BLOOM_STRENGTH file:BLOOM_STRENGTH -1.25 -3 3 0\n"
        "lut shadowMask lut-shadowMask.rgba 6 4 nearest repeat 1\n"
        "lut SamplerLUT lut-SamplerLUT.rgba 1024 32 linear edge 0\n"
        "history 3\n"
        "feedback 1\n"
        "fragcoord-last\n"
        "bind 0 TUV.MVP mvp\n"
        "bind 0 TPV.OutputSize output-size\n"
        "bind 0 TPF.FinalViewportSize final-viewport-size\n"
        "bind 0 TPF.FrameCount frame-count\n"
        "bind 0 TPF.FrameDirection frame-direction\n"
        "bind 0 TPF.Rotation rotation\n"
        "bind 0 TPF.OriginalAspect original-aspect\n"
        "bind 0 TPF.OriginalAspectRotated original-aspect-rotated\n"
        "bind 0 TPF.OriginalFPS original-fps\n"
        "bind 0 TPF.FrameTimeDelta frame-time-delta\n"
        "bind 0 TPF.TotalSubFrames subframes\n"
        "bind 0 Original original\n"
        "bind 0 TUF.OriginalSize original-size\n"
        "bind 0 Source source\n"
        "bind 0 TPF.SourceSize source-size\n"
        "bind 1 OriginalHistory3 history:3\n"
        "bind 1 TPF.OriginalHistorySize3 history-size:3\n"
        "bind 2 crt_glow pass-output:1\n"
        "bind 2 TPF.PassOutputSize1 pass-output-size:1\n"
        "bind 0 crt_glowFeedback pass-feedback:1\n"
        "bind 0 TPF.PassFeedbackSize1 pass-feedback-size:1\n"
        "bind 3 shadowMask lut:shadowMask\n"
        "bind 3 TPF.shadowMaskSize lut-size:shadowMask\n"
        "bind 3 TPF.BLOOM_STRENGTH param:BLOOM_STRENGTH\n"
        "bind 3 TPF.HDRMode zero\n"
        "bind 3 COLOR_unknown unset\n"
        "bind 3 InputSize source-size vec2\n",
        write(a.m.get()));
    Tables b;
    std::string err;
    ASSERT_EQ(SB_PARSE_OK, parse(write(a.m.get()), &b, &err)) << err;
    expectSameManifest(a.m.get(), b.m.get());
}

TEST(ShadeBundle, FormatRowsAreWhatTheirNamesSay) {
    // r8ui: one channel of 8 bits, unsigned integers. A wrong size here is a wrong memory budget
    // (7.6), a wrong flag a filter GLES refuses. The two names with channels of their own come first.
    for (int i = 0; i < SB_FMT_COUNT; i++) {
        const sb_format_row& r = sb_format_rows()[i];
        ASSERT_NE(nullptr, r.name) << i;
        const std::string name = r.name;
        SCOPED_TRACE(name);
        int bytes = 4;
        std::string kind;
        if (name != "srgb8" && name != "rgb10a2") {
            const size_t digits = name.find_first_of("0123456789");
            const size_t after = name.find_first_not_of("0123456789", digits);
            ASSERT_NE(std::string::npos, digits);
            const std::string channels = name.substr(0, digits);
            ASSERT_TRUE(channels == "r" || channels == "rg" || channels == "rgba");
            bytes = static_cast<int>(channels.size()) * atoi(name.c_str() + digits) / 8;
            if (after != std::string::npos) kind = name.substr(after);
            ASSERT_TRUE(kind == "" || kind == "f" || kind == "ui" || kind == "i");
        }
        EXPECT_EQ(bytes, r.bytes);
        EXPECT_EQ(kind == "f" ? 1 : 0, r.is_float);
        EXPECT_EQ(kind == "ui" || kind == "i" ? 1 : 0, r.is_int);
        EXPECT_EQ(name == "rgba8" || name == "rgba16f" || name == "srgb8" ? 1 : 0, r.in_f1);
        for (int k = 0; k < i; k++) EXPECT_STRNE(r.name, sb_format_rows()[k].name);
    }
}

TEST(ShadeBundle, SamplerKindsAndVariantFilesAreTheRunners) {
    // The runner gives a texture unit to exactly these kinds; every other one sets a number.
    std::string samplers;
    for (int k = 0; k < SB_BIND_KIND_COUNT; k++)
        if (sb_bind_kind_rows()[k].sampler) samplers += std::string(sb_bind_kind_rows()[k].name) + " ";
    EXPECT_EQ("original source history pass-output pass-feedback lut ", samplers);
    const struct {
        unsigned bit;
        int stage;
        const char* file;
    } files[] = {
        {SB_VARIANT_ES100, 0, "pass0.es100.glsl"}, {SB_VARIANT_ES300, 0, "pass0.es300.glsl"},
        {SB_VARIANT_ES310, 0, "pass0.es310.glsl"}, {SB_VARIANT_SKSL, 0, "pass0.sksl"},
        {SB_VARIANT_SPIRV, 0, "pass0.vert.spv"},   {SB_VARIANT_SPIRV, 1, "pass0.frag.spv"},
    };
    for (const auto& f : files) {
        char name[SB_FILE_MAX];
        EXPECT_EQ(static_cast<int>(strlen(f.file)), sb_variant_file("pass0", f.bit, f.stage, name, sizeof(name)));
        EXPECT_STREQ(f.file, name);
    }
    char name[SB_FILE_MAX];
    EXPECT_EQ(-1, sb_variant_file("pass0", SB_VARIANT_ES100 | SB_VARIANT_ES300, 0, name, sizeof(name)));
}

TEST(ShadeBundle, ReadersSurviveDamagedText) {
    // The fuzz target over real files with a few bytes changed, dropped or doubled, the same ones
    // every run. It aborts when a manifest that parsed does not write back to itself, and the
    // sanitizers this test is built with catch a read past the end.
    Tables f2;
    fillFormat2(f2.m.get());
    const std::string seeds[] = {
        write(f2.m.get()),
        "needs es100\nbuiltin blur-fill\npass 0 down.glsl scale=viewport:@uResScale filter=linear wrap=clamp\n"
        "pass 1 blur_h.glsl scale=source:1,absolute:240 format=rgba16f alias=x mod=2\npass 2 b.glsl final-logical\n"
        "param uMask shader.mask 0.5 0 1 0.05\nhistory 2\nfeedback 0\nfragcoord-last\n",
        "4096 1733600000123456789 1733600000987654321 /data/media/0/GammaShader/my presets/crt.slangp\n1 2 3 /a\n",
        "16 lut-mask.rgba\n0 param_meta\n15 pass0.es300.glsl\n16 manifest\n",
        "composition:3f2a00112233445566778899aabbccdd",
        "composition preset\n",
        "CURV|Curvature|0.5|0|1|0.05\nBLOOM|Bloom, strength|-1.25|-3|3|0\n",
    };
    const char bytes[] = " \t\r\n=:,.|@#/-+eE019afz_[]\x01\x7f\xff";
    uint32_t state = 1;
    const auto next = [&state](size_t below) {
        state = state * 1664525u + 1013904223u;
        return static_cast<size_t>(state >> 16) % below;
    };
    for (const std::string& seed : seeds) {
        for (int copy = 0; copy < 400; copy++) {
            std::string s = seed;
            for (size_t edits = next(4); edits > 0 && s.size() > 1; edits--) {
                const size_t at = next(s.size()), n = 1 + next(24);
                switch (next(4)) {
                    case 0: s[at] = bytes[next(sizeof(bytes) - 1)]; break;
                    case 1: s[at] = static_cast<char>(next(256)); break;
                    case 2: s.erase(at, n); break;
                    default: s.insert(at, s.substr(next(s.size()), n)); break;
                }
            }
            // A copy of just its own size, so the sanitizer sees a read past the end.
            const std::vector<uint8_t> exact(s.begin(), s.end());
            EXPECT_EQ(0, LLVMFuzzerTestOneInput(exact.data(), exact.size()));
        }
    }
}

TEST(ShadeBundle, Format1ReadsTheBuiltInsAsManifestCDoes) {
    const std::string blur =
        "# Blur Fill\n"
        "needs es100\n"
        "builtin blur-fill\n"
        "pass 0 down.glsl scale=viewport:@uResScale filter=linear wrap=clamp\n"
        "pass 1 blur_h.glsl scale=source:1 filter=linear wrap=clamp\n"
        "pass 2 blur_v.glsl filter=nearest wrap=border mipmap=1 format=rgba16f\n"
        "pass 3 composite.glsl filter=linear wrap=clamp\n";
    Tables t;
    std::string err;
    ASSERT_EQ(SB_PARSE_OK, parse(blur, &t, &err)) << err;
    EXPECT_EQ(1, t.m->format);
    EXPECT_EQ(SB_NEEDS_ES100, t.m->needs);
    EXPECT_EQ(GS_TYPE_BLUR_FILL, t.m->builtin);
    EXPECT_STREQ("uResScale", t.m->passes[0].sx.param);
    EXPECT_EQ(SB_SCALE_SOURCE, t.m->passes[2].sx.type);   // no scale: source:1
    EXPECT_EQ(SB_SCALE_VIEWPORT, t.m->passes[3].sx.type); // the last pass without one: viewport:1
    EXPECT_EQ(SB_WRAP_EDGE, t.m->passes[0].wrap);
    // Round trip through the format-1 writer.
    Tables u;
    ASSERT_EQ(SB_PARSE_OK, parse(write(t.m.get()), &u, &err)) << err;
    expectSameManifest(t.m.get(), u.m.get());
    // A @param that names nothing is refused, as manifest.c refuses it.
    Tables v;
    EXPECT_EQ(SB_PARSE_FAIL, parse("needs es100\npass 0 a.glsl scale=viewport:@uNope\n", &v));
    // A CRLF line end is read; a second CR is a control byte and is refused, so the writer never
    // ends a line with a value that still holds one (the fuzzer's round trip).
    Tables w;
    ASSERT_EQ(SB_PARSE_OK, parse("needs es100\r\npass 0 a.glsl alias=x\r\n", &w, &err)) << err;
    EXPECT_STREQ("x", w.m->passes[0].alias);
    Tables x;
    EXPECT_EQ(SB_PARSE_FAIL, parse("needs es100\npass 0 a.glsl alias=x\r\r\n", &x));
    // An absolute size far out of range is refused before any cast.
    Tables y;
    EXPECT_EQ(SB_PARSE_FAIL, parse("needs es100\npass 0 a.glsl scale=absolute:3e38\n", &y));
}

TEST(ShadeBundle, ShippedBuiltInManifestsParse) {
    const char* dir = getenv("THIMSY_SHADE_BUILTIN");
    if (dir == nullptr || dir[0] == '\0') GTEST_SKIP() << "THIMSY_SHADE_BUILTIN is not set";
    DIR* d = opendir(dir);
    ASSERT_NE(nullptr, d) << dir;
    int n = 0;
    while (struct dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        const std::string path = std::string(dir) + "/" + e->d_name + "/manifest";
        FILE* f = fopen(path.c_str(), "rb");
        if (f == nullptr) continue;
        std::string text;
        char buf[4096];
        size_t got;
        while ((got = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, got);
        fclose(f);
        Tables t;
        std::string err;
        EXPECT_EQ(SB_PARSE_OK, parse(text, &t, &err)) << path << ": " << err;
        EXPECT_EQ(1, t.m->format) << path;
        n++;
    }
    closedir(d);
    EXPECT_EQ(6, n);  // CRT Simple, LCD3x, LCD, Blur Fill, 4:3 and 8:7 Cropped
}

TEST(ShadeBundle, UnknownFormatIsUnsupportedNotParseFail) {
    Tables t;
    std::string err;
    EXPECT_EQ(SB_PARSE_UNSUPPORTED, parse("thimsy-bundle 3\nwhatever comes next\n", &t, &err));
    EXPECT_EQ("bundle format 3", err);
    // Only the first line can name a format.
    EXPECT_EQ(SB_PARSE_FAIL, parse("needs es100\nthimsy-bundle 2\npass 0 a.glsl\n", &t));
}

TEST(ShadeBundle, Format2IsStrict) {
    Tables good;
    fillFormat2(good.m.get());
    const std::string base = write(good.m.get());
    struct Case {
        const char* what;
        std::string text;
    };
    auto replaced = [&](const std::string& from, const std::string& to) {
        std::string s = base;
        const size_t at = s.find(from);
        EXPECT_NE(std::string::npos, at) << from;
        if (at != std::string::npos) s.replace(at, from.size(), to);
        return s;
    };
    const Case cases[] = {
        {"unknown item", base + "colour red\n"},
        {"no target", replaced("target composition\n", "")},
        {"bad target", replaced("target composition\n", "target Composition\n")},
        {"target-from menu", replaced("target-from preset\n", "target-from menu\n")},
        {"no geometry", replaced("geometry quad01\n", "")},
        {"other geometry", replaced("geometry quad01\n", "geometry triangle\n")},
        {"no preamble", replaced("preamble bare\n", "")},
        {"two needs", replaced("needs es310\n", "needs es310\nneeds es300\n")},
        {"needs below a pass", replaced("needs es310\n", "needs es300\n")},
        {"a pass without variants", replaced(" variants=es300\n", "\n")},
        {"variants without GLSL", replaced("variants=es100,es300\n", "variants=sksl\n")},
        {"an unknown variant", replaced("variants=es100,es300\n", "variants=es100,es200\n")},
        {"one scale axis", replaced("scale=source:2,original:0.25", "scale=source:2")},
        {"a @param factor", replaced("scale=source:2,", "scale=source:@CURVATURE,")},
        {"an option twice", replaced(" filter=nearest", " filter=nearest filter=linear")},
        {"absolute not whole", replaced("absolute:320", "absolute:320.5")},
        {"absolute out of range", replaced("absolute:320", "absolute:3e38")},
        {"absolute above 65536", replaced("absolute:320", "absolute:65537")},
        {"source with a CR", replaced("crt-geom.slangp\n", "crt-geom.slangp\r\r\n")},
        {"a control byte in a line", replaced("crt-geom.slangp\n", "crt-geom.slangp\x01\n")},
        {"a param key that is not file:<id>", replaced("file:CURVATURE", "crt.curvature")},
        {"a param outside its range", replaced("param CURVATURE file:CURVATURE 0.5", "param CURVATURE file:CURVATURE 1.5")},
        {"a bind of an unknown lut", replaced("lut:shadowMask\n", "lut:shadowmask\n")},
        {"a bind of an unknown param", replaced("param:BLOOM_STRENGTH", "param:BLOOM")},
        {"a later pass's output", replaced("bind 2 crt_glow pass-output:1", "bind 2 crt_glow pass-output:2")},
        {"feedback with no feedback line", replaced("feedback 1\n", "")},
        {"history deeper than its line", replaced("history 3\n", "history 2\n")},
        {"a kind with a stray argument", replaced("TUV.MVP mvp", "TUV.MVP mvp:1")},
        {"a kind without its argument", replaced("pass-output:1", "pass-output")},
        {"trailing bind text", replaced("source-size vec2", "source-size vec3")},
        {"text after history", replaced("history 3\n", "history 3 4\n")},
        {"text after feedback", replaced("feedback 1\n", "feedback 1 2\n")},
        {"text after fragcoord-last", replaced("fragcoord-last\n", "fragcoord-last 1\n")},
        {"a long word after needs", replaced("needs es310\n", "needs es310 a-word-longer-than-the-value\n")},
        {"mod twice, the first 0", replaced(" mod=2 ", " mod=0 mod=2 ")},
        {"a pass file with a slash", replaced("pass 0 pass0 ", "pass 0 sub/pass0 ")},
        {"a lut file outside", replaced("lut-shadowMask.rgba", "../lut.rgba")},
        {"a bind of a pass that does not exist", base + "bind 9 TPF.X mvp\n"},
        {"passes out of order", replaced("pass 1 pass1", "pass 2 pass1")},
        {"no header line: the format-2 items are unknown", replaced("thimsy-bundle 2\n", "")},
    };
    for (const Case& c : cases) {
        Tables t;
        std::string err;
        EXPECT_EQ(SB_PARSE_FAIL, parse(c.text, &t, &err)) << c.what;
    }
}

TEST(ShadeBundle, TablesTheCallerGaveAreLimits) {
    Tables good;
    fillFormat2(good.m.get());
    const std::string text = write(good.m.get());
    Tables small(64, 4);  // fewer bind slots than the manifest has
    std::string err;
    EXPECT_EQ(SB_PARSE_FAIL, parse(text, &small, &err));
    EXPECT_NE(std::string::npos, err.find("too many binds"));
    // thimsy-shaderc reads each manifest back into tables of just its size before it publishes the
    // bundle, so an exact fit is read; one param slot fewer is not.
    const int params = good.m->param_count, binds = good.m->bind_count;
    Tables exact(params, binds);
    ASSERT_EQ(SB_PARSE_OK, parse(text, &exact, &err)) << err;
    expectSameManifest(good.m.get(), exact.m.get());
    Tables fewer(params - 1, binds);
    EXPECT_EQ(SB_PARSE_FAIL, parse(text, &fewer, &err));
    EXPECT_NE(std::string::npos, err.find("too many params"));
    Tables none(1, 0);
    EXPECT_EQ(SB_PARSE_FAIL, parse(text, &none, &err));
}

TEST(ShadeBundle, WriteReportsTheLengthItNeeds) {
    Tables a;
    fillFormat2(a.m.get());
    const size_t need = sb_manifest_write(a.m.get(), nullptr, 0);
    char small[16];
    EXPECT_EQ(need, sb_manifest_write(a.m.get(), small, sizeof(small)));
    EXPECT_EQ('\0', small[sizeof(small) - 1]);
    EXPECT_EQ(need, write(a.m.get()).size());
}

TEST(ShadeBundle, FloatsAreShortAndExact) {
    const float values[] = {0.0f, 1.0f, 0.5f, 0.1f, 0.05f, 1.0f / 3.0f, 1e-7f, 123456.789f, -2.75f, 3.4e38f};
    for (float v : values) {
        char buf[32];
        sb_float_text(v, buf, sizeof(buf));
        EXPECT_EQ(v, strtof(buf, nullptr)) << buf;
    }
    char buf[32];
    sb_float_text(0.1f, buf, sizeof(buf));
    EXPECT_STREQ("0.1", buf);
}

TEST(ShadeBundle, ACommaLocaleDoesNotChangeTheText) {
    Tables a;
    fillFormat2(a.m.get());
    const std::string text = write(a.m.get());
    const char* loc = setlocale(LC_NUMERIC, "de_DE.UTF-8");
    if (loc == nullptr) loc = setlocale(LC_NUMERIC, "fr_FR.UTF-8");
    if (loc == nullptr) GTEST_SKIP() << "no locale with a decimal comma is installed";
    char half[32], tiny[32];
    sb_float_text(-2.75f, half, sizeof(half));
    sb_float_text(1.5e-7f, tiny, sizeof(tiny));
    const std::string there = write(a.m.get());
    Tables b;
    std::string err;
    const int read = parse(there, &b, &err);
    setlocale(LC_NUMERIC, "C");
    EXPECT_STREQ("-2.75", half);
    EXPECT_STREQ("1.5e-07", tiny);
    EXPECT_EQ(text, there);
    ASSERT_EQ(SB_PARSE_OK, read) << err;
    expectSameManifest(a.m.get(), b.m.get());
}

TEST(ShadeBundle, DepsRoundTripWithSpacesInPaths) {
    sb_dep d;
    memset(&d, 0, sizeof(d));
    d.size = 4096;
    d.mtime_ns = 1733600000123456789LL;
    d.ctime_ns = 1733600000987654321LL;
    snprintf(d.path, sizeof(d.path), "%s", "/data/media/0/GammaShader/my presets/crt.slangp");
    char line[SB_PATH_MAX + 96];
    sb_dep_format(&d, line, sizeof(line));
    const std::string text = std::string(line) + "\r\n" + line;
    size_t pos = 0;
    int bad = 0, n = 0;
    sb_dep out;
    while (sb_dep_next(text.data(), text.size(), &pos, &out, &bad)) {
        EXPECT_EQ(d.size, out.size);
        EXPECT_EQ(d.mtime_ns, out.mtime_ns);
        EXPECT_EQ(d.ctime_ns, out.ctime_ns);
        EXPECT_STREQ(d.path, out.path);
        n++;
    }
    EXPECT_EQ(0, bad);
    EXPECT_EQ(2, n);
    const char* broken[] = {"12 34\n", "12 34 56 relative/path\n", "-1 2 3 /a\n", "1 2 3  /a\n", "x 2 3 /a\n"};
    for (const char* b : broken) {
        pos = 0;
        bad = 0;
        EXPECT_EQ(0, sb_dep_next(b, strlen(b), &pos, &out, &bad)) << b;
        EXPECT_EQ(1, bad) << b;
    }
}

TEST(ShadeBundle, PublishedValueIsTargetAndKeyInOne) {
    const char* key = "3f2a00112233445566778899aabbccdd";
    char buf[96];
    ASSERT_GT(sb_published_format(GS_TARGET_SURFACE, key, buf, sizeof(buf)), 0);
    EXPECT_STREQ("surface:3f2a00112233445566778899aabbccdd", buf);
    EXPECT_LT(strlen(buf), 92u);  // Android's property value limit
    gs_target_choice t = GS_TARGET_PRESET;
    char k[SB_KEY_HEX + 1];
    ASSERT_TRUE(sb_published_parse("composition:3f2a00112233445566778899aabbccdd", &t, k));
    EXPECT_EQ(GS_TARGET_COMPOSITION, t);
    EXPECT_STREQ(key, k);
    const char* bad[] = {"", "surface", "surface:", "Surface:3f2a00112233445566778899aabbccdd",
                         "surface:3F2A00112233445566778899AABBCCDD", "surface:3f2a", "surface:3f2a00112233445566778899aabbccdd0",
                         ":3f2a00112233445566778899aabbccdd"};
    for (const char* b : bad) EXPECT_FALSE(sb_published_parse(b, &t, k)) << b;
    EXPECT_EQ(-1, sb_published_format(GS_TARGET_PRESET, key, buf, sizeof(buf)));
    EXPECT_EQ(-1, sb_published_format(GS_TARGET_SURFACE, "short", buf, sizeof(buf)));
}

TEST(ShadeBundle, Sha256KnownAnswers) {
    struct {
        const char* in;
        const char* hex32;
    } const cases[] = {
        {"", "e3b0c44298fc1c149afbf4c8996fb924"},
        {"abc", "ba7816bf8f01cfea414140de5dae2223"},
        {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", "248d6a61d20638b8e5c026930c3e6039"},
    };
    for (const auto& c : cases) {
        sb_sha256 s;
        unsigned char d[32];
        char hex[SB_KEY_HEX + 1];
        sb_sha256_init(&s);
        // Fed a byte at a time, so the block boundary logic is exercised too.
        for (size_t i = 0; i < strlen(c.in); i++) sb_sha256_update(&s, c.in + i, 1);
        sb_sha256_final(&s, d);
        sb_digest_hex(d, hex);
        EXPECT_STREQ(c.hex32, hex) << c.in;
    }
    char name[SB_KEY_HEX + 1];
    sb_path_name("abc", name);
    EXPECT_STREQ("ba7816bf8f01cfea414140de5dae2223", name);
}

TEST(ShadeBundle, CompilesAsC11) { EXPECT_EQ(1, shade_bundle_c11_check()); }
