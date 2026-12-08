// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// The semantic table (docs/linux/slang-global-shaders.md 4.5.2): which bind kind a slang or legacy
// name becomes, the causality and history limits, the type rules, and the #pragma format names.
// The backend calls these with the names SPIRV-Cross reflects; the bind table they produce is what
// both runners trust, so a name mapped to the wrong kind would draw wrongly on both builds.
#include <string>

#include <gtest/gtest.h>

#include "shaderc/Diag.h"
#include "shaderc/Frontend.h"
#include "shaderc/Semantics.h"

using namespace thimsy::shaderc;

namespace {

SemanticContext ctx(int pass) {
    SemanticContext c;
    c.pass = pass;
    c.passCount = 4;
    c.aliases["Glow"] = 1;
    c.aliases["Late"] = 3;
    c.luts = {"mask", "noise"};
    c.params = {"CURV", "MaskSize"};
    return c;
}

struct Expect {
    const char* name;
    bool sampler;
    sb_bind_kind kind;
    int index;
    const char* ref;
};

}  // namespace

TEST(ShadercSemantics, SlangNames) {
    const Expect cases[] = {
        {"MVP", false, SB_BIND_MVP, -1, ""},
        {"OutputSize", false, SB_BIND_OUTPUT_SIZE, -1, ""},
        {"FinalViewportSize", false, SB_BIND_FINAL_VIEWPORT_SIZE, -1, ""},
        {"FrameCount", false, SB_BIND_FRAME_COUNT, -1, ""},
        {"FrameDirection", false, SB_BIND_FRAME_DIRECTION, -1, ""},
        {"Rotation", false, SB_BIND_ROTATION, -1, ""},
        {"OriginalAspect", false, SB_BIND_ORIGINAL_ASPECT, -1, ""},
        {"OriginalAspectRotated", false, SB_BIND_ORIGINAL_ASPECT_ROTATED, -1, ""},
        {"OriginalFPS", false, SB_BIND_ORIGINAL_FPS, -1, ""},
        {"FrameTimeDelta", false, SB_BIND_FRAME_TIME_DELTA, -1, ""},
        {"TotalSubFrames", false, SB_BIND_SUBFRAMES, -1, ""},
        {"CurrentSubFrame", false, SB_BIND_SUBFRAMES, -1, ""},
        {"OriginalSize", false, SB_BIND_ORIGINAL_SIZE, -1, ""},
        {"SourceSize", false, SB_BIND_SOURCE_SIZE, -1, ""},
        {"OriginalHistorySize0", false, SB_BIND_ORIGINAL_SIZE, -1, ""},
        {"OriginalHistorySize7", false, SB_BIND_HISTORY_SIZE, 7, ""},
        {"PassOutputSize1", false, SB_BIND_PASS_OUTPUT_SIZE, 1, ""},
        {"PassFeedbackSize3", false, SB_BIND_PASS_FEEDBACK_SIZE, 3, ""},
        {"GlowSize", false, SB_BIND_PASS_OUTPUT_SIZE, 1, ""},
        {"LateFeedbackSize", false, SB_BIND_PASS_FEEDBACK_SIZE, 3, ""},
        {"maskSize", false, SB_BIND_LUT_SIZE, -1, "mask"},
        {"UserSize1", false, SB_BIND_LUT_SIZE, -1, "noise"},
        {"CURV", false, SB_BIND_PARAM, -1, "CURV"},
        {"MaskSize", false, SB_BIND_PARAM, -1, "MaskSize"},  // a parameter, not a LUT's size
        {"HDRMode", false, SB_BIND_ZERO, -1, ""},
        {"Original", true, SB_BIND_ORIGINAL, -1, ""},
        {"Source", true, SB_BIND_SOURCE, -1, ""},
        {"OriginalHistory0", true, SB_BIND_ORIGINAL, -1, ""},
        {"OriginalHistory32", true, SB_BIND_HISTORY, 32, ""},
        {"PassOutput0", true, SB_BIND_PASS_OUTPUT, 0, ""},
        {"PassFeedback3", true, SB_BIND_PASS_FEEDBACK, 3, ""},
        {"Glow", true, SB_BIND_PASS_OUTPUT, 1, ""},
        {"LateFeedback", true, SB_BIND_PASS_FEEDBACK, 3, ""},
        {"mask", true, SB_BIND_LUT, -1, "mask"},
        {"User0", true, SB_BIND_LUT, -1, "mask"},
    };
    for (const Expect& e : cases) {
        SCOPED_TRACE(e.name);
        Semantic s;
        ASSERT_TRUE(classifySlang(e.name, e.sampler, ctx(2), &s));
        EXPECT_EQ(e.kind, s.kind);
        EXPECT_EQ(e.index, s.index);
        EXPECT_EQ(std::string(e.ref), s.ref);
    }
    Semantic s;
    EXPECT_FALSE(classifySlang("Unknown", false, ctx(2), &s));
    EXPECT_FALSE(classifySlang("Source", false, ctx(2), &s));    // a texture name as a value
    EXPECT_FALSE(classifySlang("SourceSize", true, ctx(2), &s)); // a size as a sampler
    EXPECT_FALSE(classifySlang("User5", true, ctx(2), &s));      // no sixth texture
}

TEST(ShadercSemantics, CausalityAndLimits) {
    Semantic s;
    // This frame's output of this pass or a later one is refused (compile_fail).
    try {
        classifySlang("PassOutput2", true, ctx(2), &s);
        ADD_FAILURE() << "PassOutput2 in pass 2 was accepted";
    } catch (const ShadercError& e) {
        EXPECT_EQ(Fail::Compile, e.kind());
    }
    try {
        classifySlang("Late", true, ctx(2), &s);
        ADD_FAILURE() << "an alias of a later pass was accepted";
    } catch (const ShadercError& e) {
        EXPECT_EQ(Fail::Compile, e.kind());
    }
    // Feedback may name any pass that exists, even a later one.
    EXPECT_TRUE(classifySlang("PassFeedback3", true, ctx(0), &s));
    try {
        classifySlang("PassFeedback4", true, ctx(0), &s);
        ADD_FAILURE() << "feedback of a pass that does not exist was accepted";
    } catch (const ShadercError& e) {
        EXPECT_EQ(Fail::Compile, e.kind());
    }
    // History deeper than 32 is parse_fail (4.6).
    try {
        classifySlang("OriginalHistory33", true, ctx(0), &s);
        ADD_FAILURE() << "history 33 was accepted";
    } catch (const ShadercError& e) {
        EXPECT_EQ(Fail::Parse, e.kind());
    }
}

TEST(ShadercSemantics, TypeRules) {
    Semantic s;
    UniType mat4;
    mat4.base = UniType::Float;
    mat4.vecsize = 4;
    mat4.columns = 4;
    UniType vec4 = mat4;
    vec4.columns = 1;
    UniType u;
    u.base = UniType::UInt;
    UniType i;
    i.base = UniType::Int;
    UniType f;
    f.base = UniType::Float;
    s.kind = SB_BIND_MVP;
    EXPECT_EQ("", checkSemanticType(s, mat4));
    EXPECT_NE("", checkSemanticType(s, vec4));
    s.kind = SB_BIND_SOURCE_SIZE;
    EXPECT_EQ("", checkSemanticType(s, vec4));
    EXPECT_NE("", checkSemanticType(s, f));
    s.kind = SB_BIND_FRAME_COUNT;
    EXPECT_EQ("", checkSemanticType(s, u));
    EXPECT_NE("", checkSemanticType(s, i));  // RetroArch wants uint
    s.kind = SB_BIND_FRAME_DIRECTION;
    EXPECT_EQ("", checkSemanticType(s, i));
    EXPECT_NE("", checkSemanticType(s, u));
    s.kind = SB_BIND_PARAM;
    EXPECT_EQ("", checkSemanticType(s, f));
    UniType arr = f;
    arr.array = true;
    EXPECT_NE("", checkSemanticType(s, arr));
}

TEST(ShadercSemantics, LegacyNames) {
    const Expect cases[] = {
        {"MVPMatrix", false, SB_BIND_MVP, -1, ""},
        {"Texture", false, SB_BIND_SOURCE, -1, ""},
        {"OrigTexture", false, SB_BIND_ORIGINAL, -1, ""},
        {"InputSize", false, SB_BIND_SOURCE_SIZE, -1, ""},
        {"TextureSize", false, SB_BIND_SOURCE_SIZE, -1, ""},
        {"OutputSize", false, SB_BIND_OUTPUT_SIZE, -1, ""},
        {"OrigInputSize", false, SB_BIND_ORIGINAL_SIZE, -1, ""},
        {"Pass1Texture", false, SB_BIND_PASS_OUTPUT, 0, ""},
        {"Pass2InputSize", false, SB_BIND_PASS_OUTPUT_SIZE, 1, ""},
        {"PassPrev1Texture", false, SB_BIND_PASS_OUTPUT, 1, ""},
        {"PassPrev3Texture", false, SB_BIND_ORIGINAL, -1, ""},
        {"PrevTexture", false, SB_BIND_HISTORY, 1, ""},
        {"Prev6Texture", false, SB_BIND_HISTORY, 7, ""},
        {"Prev2TextureSize", false, SB_BIND_HISTORY_SIZE, 3, ""},
        {"mask", false, SB_BIND_LUT, -1, "mask"},
        {"CURV", false, SB_BIND_PARAM, -1, "CURV"},
    };
    for (const Expect& e : cases) {
        SCOPED_TRACE(e.name);
        Semantic s;
        ASSERT_TRUE(classifyLegacy(e.name, ctx(2), &s));
        EXPECT_EQ(e.kind, s.kind);
        EXPECT_EQ(e.index, s.index);
        EXPECT_EQ(std::string(e.ref), s.ref);
    }
    Semantic s;
    EXPECT_TRUE(classifyLegacy("InputSize", ctx(0), &s));
    EXPECT_TRUE(s.vec2);
    EXPECT_FALSE(classifyLegacy("Pass3Texture", ctx(2), &s));  // a later pass's output
    EXPECT_FALSE(classifyLegacy("Prev7Texture", ctx(2), &s));
    EXPECT_FALSE(classifyLegacy("COLOR", ctx(2), &s));
}

TEST(ShadercSemantics, PragmaFormatNames) {
    sb_format f = SB_FMT_RGBA8;
    bool unsupported = false;
    ASSERT_TRUE(formatFromVulkanName("R16G16B16A16_SFLOAT", &f, &unsupported));
    EXPECT_EQ(SB_FMT_RGBA16F, f);
    ASSERT_TRUE(formatFromVulkanName("A2B10G10R10_UNORM_PACK32", &f, &unsupported));
    EXPECT_EQ(SB_FMT_RGB10A2, f);
    ASSERT_TRUE(formatFromVulkanName("R32G32_UINT", &f, &unsupported));
    EXPECT_EQ(SB_FMT_RG32UI, f);
    ASSERT_TRUE(formatFromVulkanName("A2B10G10R10_UINT_PACK32", &f, &unsupported));
    EXPECT_TRUE(unsupported);
    EXPECT_FALSE(formatFromVulkanName("r8g8b8a8_unorm", &f, &unsupported));
}
