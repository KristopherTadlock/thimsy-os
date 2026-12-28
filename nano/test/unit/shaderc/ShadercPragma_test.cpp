// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// Test 12.1 (docs/linux/slang-global-shaders.md): the #pragma thimsy_target grammar and rules (3.1,
// 3.2) and the preset key (3.3), as a table of cases run through thimsy-shaderc's real front end
// over in-memory files. A wrong default or a missed contradiction would send a preset to the wrong
// path on every device. Also the text-pass and preset rules the cases lean on: the stripped line
// keeps its place, includes and #reference resolve as 2.1 and 4.3 say.
#include <cstring>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "shaderc/Preprocess.h"
#include "shaderc_test_util.h"

using namespace shadercTest;
using thimsy::shaderc::Fail;

namespace {

const char* const kPreset1 = "shaders = 1\nshader0 = a.slang\n";
const char* const kPreset2 = "shaders = 2\nshader0 = a.slang\nshader1 = b.slang\n";

struct Case {
    const char* name;
    Files files;
    const char* preset;    // the path picked
    bool ok;
    const char* target;    // "surface" or "composition" when ok
    const char* origin;    // "default", "pragma" or "preset" when ok
    const char* error;     // a part of the parse_fail reason when not ok
    const char* warning;   // a part of an expected warning, or nullptr
};

Files one(const std::string& passText, const std::string& preset = kPreset1) {
    return Files{{"/sh/p.slangp", preset}, {"/sh/a.slang", passText}};
}

Files two(const std::string& a, const std::string& b, const std::string& preset = kPreset2) {
    return Files{{"/sh/p.slangp", preset}, {"/sh/a.slang", a}, {"/sh/b.slang", b}};
}

const char* const kBad = "thimsy_target: expected surface or composition";

std::vector<Case> cases() {
    std::vector<Case> c = {
        // The default (3.2 rule 4).
        {"no pragma anywhere", one(slangPass()), "/sh/p.slangp", true, "surface", "default", "", nullptr},
        // The grammar (3.1).
        {"surface", one(slangPass("#pragma thimsy_target surface\n")), "/sh/p.slangp", true, "surface", "pragma", "", nullptr},
        {"composition", one(slangPass("#pragma thimsy_target composition\n")), "/sh/p.slangp", true, "composition", "pragma", "", nullptr},
        {"leading spaces", one(slangPass("    #pragma thimsy_target composition\n")), "/sh/p.slangp", true, "composition", "pragma", "", nullptr},
        {"tabs between the words", one(slangPass("#\tpragma\tthimsy_target\tcomposition\n")), "/sh/p.slangp", true, "composition", "pragma", "", nullptr},
        {"space after the hash", one(slangPass("# pragma thimsy_target composition\n")), "/sh/p.slangp", true, "composition", "pragma", "", nullptr},
        {"trailing line comment", one(slangPass("#pragma thimsy_target composition // whole screen\n")), "/sh/p.slangp", true, "composition", "pragma", "", nullptr},
        {"comment with no space", one(slangPass("#pragma thimsy_target composition//x\n")), "/sh/p.slangp", true, "composition", "pragma", "", nullptr},
        {"trailing spaces", one(slangPass("#pragma thimsy_target composition   \t\n")), "/sh/p.slangp", true, "composition", "pragma", "", nullptr},
        {"CRLF line end", one(slangPass("#pragma thimsy_target composition\r\n")), "/sh/p.slangp", true, "composition", "pragma", "", nullptr},
        {"capital value", one(slangPass("#pragma thimsy_target Surface\n")), "/sh/p.slangp", false, "", "", kBad, nullptr},
        {"upper-case value", one(slangPass("#pragma thimsy_target COMPOSITION\n")), "/sh/p.slangp", false, "", "", kBad, nullptr},
        {"missing value", one(slangPass("#pragma thimsy_target\n")), "/sh/p.slangp", false, "", "", kBad, nullptr},
        {"missing value with spaces", one(slangPass("#pragma thimsy_target   \n")), "/sh/p.slangp", false, "", "", kBad, nullptr},
        {"a second token", one(slangPass("#pragma thimsy_target surface composition\n")), "/sh/p.slangp", false, "", "", kBad, nullptr},
        {"a block comment", one(slangPass("#pragma thimsy_target surface /* x */\n")), "/sh/p.slangp", false, "", "", kBad, nullptr},
        {"an unknown value", one(slangPass("#pragma thimsy_target screen\n")), "/sh/p.slangp", false, "", "", kBad, nullptr},
        {"a quoted value", one(slangPass("#pragma thimsy_target \"surface\"\n")), "/sh/p.slangp", false, "", "", kBad, nullptr},
        {"no space before the value", one(slangPass("#pragma thimsy_target=composition\n")), "/sh/p.slangp", false, "", "", kBad, nullptr},
        {"another pragma's name", one(slangPass("#pragma thimsy_targets composition\n")), "/sh/p.slangp", true, "surface", "default", "", nullptr},
        {"the reason names the line", one(slangPass("\n\n#pragma thimsy_target Surface\n")), "/sh/p.slangp", false, "", "", "a.slang:6:", nullptr},
        // Where a declaration may be (3.2 rules 1, 6, 7).
        {"in the fragment stage", one(slangPass("", "", "#pragma thimsy_target composition\n")), "/sh/p.slangp", true, "composition", "pragma", "", nullptr},
        {"in the vertex stage", one(slangPass("", "#pragma thimsy_target composition\n")), "/sh/p.slangp", true, "composition", "pragma", "", nullptr},
        {"in an include",
         Files{{"/sh/p.slangp", kPreset1}, {"/sh/a.slang", slangPass("#include \"inc/t.h\"\n")}, {"/sh/inc/t.h", "#pragma thimsy_target composition\n"}},
         "/sh/p.slangp", true, "composition", "pragma", "", nullptr},
        {"in an optional include",
         Files{{"/sh/p.slangp", kPreset1}, {"/sh/a.slang", slangPass("#pragma include_optional \"t.h\"\n")}, {"/sh/t.h", "#pragma thimsy_target composition\n"}},
         "/sh/p.slangp", true, "composition", "pragma", "", nullptr},
        {"a missing optional include is fine", one(slangPass("#pragma include_optional \"none.h\"\n")), "/sh/p.slangp", true, "surface", "default", "", nullptr},
        {"inside #ifdef, still read", one(slangPass("#ifdef NEVER_DEFINED\n#pragma thimsy_target composition\n#endif\n")), "/sh/p.slangp", true, "composition", "pragma", "", nullptr},
        {"a bad line inside #ifdef is still an error", one(slangPass("#if 0\n#pragma thimsy_target sideways\n#endif\n")), "/sh/p.slangp", false, "", "", kBad, nullptr},
        {"two passes agree", two(slangPass("#pragma thimsy_target composition\n"), slangPass("#pragma thimsy_target composition\n")), "/sh/p.slangp", true, "composition", "pragma", "", nullptr},
        {"a pass without one inherits", two(slangPass("#pragma thimsy_target composition\n"), slangPass()), "/sh/p.slangp", true, "composition", "pragma", "", nullptr},
        {"two passes disagree", two(slangPass("#pragma thimsy_target composition\n"), slangPass("#pragma thimsy_target surface\n")), "/sh/p.slangp", false, "", "", "thimsy_target: a.slang:4 says composition, b.slang:4 says surface", nullptr},
        {"one pass disagrees with its include",
         Files{{"/sh/p.slangp", kPreset1}, {"/sh/a.slang", slangPass("#pragma thimsy_target surface\n#include \"t.h\"\n")}, {"/sh/t.h", "#pragma thimsy_target composition\n"}},
         "/sh/p.slangp", false, "", "", "says surface", nullptr},
        {"passes disagree even under a preset key",
         two(slangPass("#pragma thimsy_target composition\n"), slangPass("#pragma thimsy_target surface\n"), std::string(kPreset2) + "thimsy_target = composition\n"),
         "/sh/p.slangp", false, "", "", "says composition", nullptr},
        // The preset key (3.3).
        {"key alone, composition", one(slangPass(), std::string(kPreset1) + "thimsy_target = \"composition\"\n"), "/sh/p.slangp", true, "composition", "preset", "", nullptr},
        {"key alone, surface", one(slangPass(), std::string(kPreset1) + "thimsy_target = surface\n"), "/sh/p.slangp", true, "surface", "preset", "", nullptr},
        {"key beats the pragma, with a warning", one(slangPass("#pragma thimsy_target surface\n"), std::string(kPreset1) + "thimsy_target = composition\n"), "/sh/p.slangp", true, "composition", "preset", "", "the key wins"},
        {"key agrees with the pragma", one(slangPass("#pragma thimsy_target composition\n"), std::string(kPreset1) + "thimsy_target = composition\n"), "/sh/p.slangp", true, "composition", "preset", "", nullptr},
        {"a bad key value", one(slangPass(), std::string(kPreset1) + "thimsy_target = Composition\n"), "/sh/p.slangp", false, "", "", "p.slangp:3: thimsy_target: expected surface or composition", nullptr},
        {"an unknown key value", one(slangPass(), std::string(kPreset1) + "thimsy_target = screen\n"), "/sh/p.slangp", false, "", "", kBad, nullptr},
        // #reference: the outermost file's key is the preset's (3.3).
        {"the picked file's key over a reference",
         Files{{"/sh/user.slangp", "#reference \"base/p.slangp\"\nthimsy_target = composition\n"}, {"/sh/base/p.slangp", kPreset1}, {"/sh/base/a.slang", slangPass()}},
         "/sh/user.slangp", true, "composition", "preset", "", nullptr},
        {"the outermost key wins",
         Files{{"/sh/user.slangp", "#reference \"base/p.slangp\"\nthimsy_target = surface\n"},
               {"/sh/base/p.slangp", std::string(kPreset1) + "thimsy_target = composition\n"}, {"/sh/base/a.slang", slangPass()}},
         "/sh/user.slangp", true, "surface", "preset", "", nullptr},
        {"the referenced preset's key when the picked file has none",
         Files{{"/sh/user.slangp", "#reference \"base/p.slangp\"\n"},
               {"/sh/base/p.slangp", std::string(kPreset1) + "thimsy_target = composition\n"}, {"/sh/base/a.slang", slangPass()}},
         "/sh/user.slangp", true, "composition", "preset", "", nullptr},
        // .glslp (3.2 rule 9).
        {".glslp with the pragma",
         Files{{"/sh/p.glslp", "shaders = 1\nshader0 = a.glsl\n"}, {"/sh/a.glsl", glslPass("#pragma thimsy_target composition\n")}},
         "/sh/p.glslp", true, "composition", "pragma", "", nullptr},
        {".glslp without it", Files{{"/sh/p.glslp", "shaders = 1\nshader0 = a.glsl\n"}, {"/sh/a.glsl", glslPass()}}, "/sh/p.glslp", true, "surface", "default", "", nullptr},
        {".glslp with a bad line", Files{{"/sh/p.glslp", "shaders = 1\nshader0 = a.glsl\n"}, {"/sh/a.glsl", glslPass("#pragma thimsy_target Surface\n")}}, "/sh/p.glslp", false, "", "", kBad, nullptr},
    };
    return c;
}

}  // namespace

TEST(ShadercPragma, Table) {
    const std::vector<Case> all = cases();
    EXPECT_GE(all.size(), 40u);
    for (const Case& c : all) {
        SCOPED_TRACE(c.name);
        const Run r = runFront(c.files, c.preset);
        if (c.ok) {
            ASSERT_TRUE(r.ok) << r.error;
            EXPECT_STREQ(c.target, gs_target_name(r.front.target.target));
            EXPECT_STREQ(c.origin, gs_target_origin_name(r.front.target.origin));
        } else {
            ASSERT_FALSE(r.ok);
            EXPECT_EQ(Fail::Parse, r.fail);
            EXPECT_NE(std::string::npos, r.error.find(c.error)) << r.error;
        }
        if (c.warning) {
            EXPECT_TRUE(anyContains(r.warnings, c.warning));
        } else if (r.ok) {
            EXPECT_FALSE(anyContains(r.warnings, "thimsy_target"));
        }
    }
}

TEST(ShadercPragma, StrippedLineKeepsItsPlace) {
    // 3.2 rule 2: the line becomes spaces up to its newline, so glslang's line numbers hold.
    const Run r = runFront(one(slangPass("#pragma thimsy_target composition\n#pragma parameter K \"k\" 0.5 0 1 0.1\n")), "/sh/p.slangp");
    ASSERT_TRUE(r.ok) << r.error;
    const thimsy::shaderc::PassText& t = r.front.passes[0];
    ASSERT_GT(t.lines.size(), 5u);
    EXPECT_EQ(4, t.lines[3].line);
    EXPECT_EQ(std::string(strlen("#pragma thimsy_target composition"), ' '), t.lines[3].text);
    EXPECT_EQ(std::string::npos, t.lines[4].text.find("parameter"));
    const std::string vertex = thimsy::shaderc::slangStageText(t, thimsy::shaderc::SourceLine::Vertex);
    EXPECT_EQ(std::string::npos, vertex.find("thimsy_target"));
    EXPECT_EQ(0u, vertex.find("#version 450\n#extension GL_GOOGLE_cpp_style_line_directive : require\n"
                              "#define _HAS_ORIGINALASPECT_UNIFORMS\n#define _HAS_FRAMETIME_UNIFORMS\n#line 2 0\n"));
}

TEST(ShadercPragma, MatchTargetPragmaDirectly) {
    gs_target_choice v = GS_TARGET_PRESET;
    EXPECT_EQ(1, thimsy::shaderc::matchTargetPragma("#pragma thimsy_target surface", &v));
    EXPECT_EQ(GS_TARGET_SURFACE, v);
    EXPECT_EQ(0, thimsy::shaderc::matchTargetPragma("#pragma parameter X \"x\" 0 0 1", &v));
    EXPECT_EQ(0, thimsy::shaderc::matchTargetPragma("// #pragma thimsy_target composition", &v));
    EXPECT_EQ(0, thimsy::shaderc::matchTargetPragma("#pragmathimsy_target composition", &v));
    EXPECT_EQ(-1, thimsy::shaderc::matchTargetPragma("#pragma thimsy_target composition;", &v));
}

TEST(ShadercPreset, ReferenceChainDepthAndCycle) {
    Files deep{{"/sh/a.slang", slangPass()}, {"/sh/p0.slangp", kPreset1}};
    for (int i = 1; i <= 17; i++)
        deep["/sh/p" + std::to_string(i) + ".slangp"] = "#reference \"p" + std::to_string(i - 1) + ".slangp\"\n";
    EXPECT_TRUE(runFront(deep, "/sh/p16.slangp").ok);  // 16 hops
    const Run tooDeep = runFront(deep, "/sh/p17.slangp");
    EXPECT_FALSE(tooDeep.ok);
    EXPECT_NE(std::string::npos, tooDeep.error.find("deeper than 16"));
    const Run cycle = runFront(Files{{"/sh/x.slangp", "#reference \"y.slangp\"\n"}, {"/sh/y.slangp", "#reference \"x.slangp\"\n"}}, "/sh/x.slangp");
    EXPECT_FALSE(cycle.ok);
    EXPECT_NE(std::string::npos, cycle.error.find("cycle"));
    const Run mixed = runFront(Files{{"/sh/x.slangp", "#reference \"y.glslp\"\n"}, {"/sh/y.glslp", "shaders = 1\n"}}, "/sh/x.slangp");
    EXPECT_FALSE(mixed.ok);
}

TEST(ShadercPreset, OverridesApplyInPostOrder) {
    const std::string pass = slangPass("#pragma parameter CURV \"Curvature\" 0.5 0.0 1.0 0.05\n");
    const Files f{{"/sh/user.slangp", "#reference \"mid.slangp\"\nCURV = 0.9\n"},
                  {"/sh/mid.slangp", "#reference \"base.slangp\"\nCURV = 0.7\nshaders = 3\n"},
                  {"/sh/base.slangp", kPreset1},
                  {"/sh/a.slang", pass}};
    const Run r = runFront(f, "/sh/user.slangp");
    ASSERT_TRUE(r.ok) << r.error;
    ASSERT_EQ(1u, r.front.params.size());
    EXPECT_FLOAT_EQ(0.9f, r.front.params[0].initial);  // the picked file wins
    EXPECT_EQ(1u, r.front.passes.size());                // shaders comes from the referenced preset only
    EXPECT_TRUE(anyContains(r.warnings, "shaders is read only from the referenced preset"));
}

TEST(ShadercPreset, FormatsAndRefusals) {
    EXPECT_NE(std::string::npos, runFront(Files{{"/sh/p.cgp", "shaders = 1\n"}}, "/sh/p.cgp").error.find("Cg presets are not supported"));
    EXPECT_FALSE(runFront(Files{{"/sh/p.slangp", "shaders = 1\nshader0 = a.glsl\n"}, {"/sh/a.glsl", glslPass()}}, "/sh/p.slangp").ok);
    EXPECT_FALSE(runFront(Files{{"/sh/p.slangp", "shaders = 65\n"}}, "/sh/p.slangp").ok);
    EXPECT_FALSE(runFront(Files{{"/sh/p.slangp", "shader0 = a.slang\n"}, {"/sh/a.slang", slangPass()}}, "/sh/p.slangp").ok);
    // Outside the allowed roots (4.3).
    const Run out = runFront(Files{{"/sh/p.slangp", "shaders = 1\nshader0 = /other/a.slang\n"}, {"/other/a.slang", slangPass()}}, "/sh/p.slangp");
    EXPECT_FALSE(out.ok);
    EXPECT_NE(std::string::npos, out.error.find("outside the shader folders"));
}

TEST(ShadercPreset, IncludesResolveAsDesigned) {
    // Relative to the including file, ".." allowed within the roots.
    const Files ok{{"/sh/p.slangp", "shaders = 1\nshader0 = crt/a.slang\n"},
                   {"/sh/crt/a.slang", slangPass("#include \"../common/c.h\"\n")},
                   {"/sh/common/c.h", "#include \"d.h\"\n"},
                   {"/sh/common/d.h", "// d\n"}};
    const Run r = runFront(ok, "/sh/p.slangp");
    ASSERT_TRUE(r.ok) << r.error;
    const thimsy::shaderc::PassText& t = r.front.passes[0];
    ASSERT_EQ(3u, t.files.size());
    EXPECT_EQ("crt/a.slang", t.shown[0]);
    EXPECT_EQ("common/c.h", t.shown[1]);
    EXPECT_EQ("common/d.h", t.shown[2]);
    // Absolute include paths are refused; a missing include is an error; a cycle is caught.
    EXPECT_NE(std::string::npos, runFront(one(slangPass("#include \"/sh/x.h\"\n")), "/sh/p.slangp").error.find("absolute"));
    EXPECT_NE(std::string::npos, runFront(one(slangPass("#include \"none.h\"\n")), "/sh/p.slangp").error.find("cannot find"));
    const Run cyc = runFront(Files{{"/sh/p.slangp", kPreset1}, {"/sh/a.slang", slangPass("#include \"x.h\"\n")}, {"/sh/x.h", "#include \"y.h\"\n"}, {"/sh/y.h", "#include \"x.h\"\n"}}, "/sh/p.slangp");
    EXPECT_NE(std::string::npos, cyc.error.find("cycle"));
    // The first line must be #version (RetroArch's rule).
    EXPECT_FALSE(runFront(one("// hi\n" + slangPass()), "/sh/p.slangp").ok);
    // Both stages are needed.
    EXPECT_FALSE(runFront(one("#version 450\n#pragma stage fragment\nvoid main() {}\n"), "/sh/p.slangp").ok);
}

TEST(ShadercPreset, Wildcards) {
    const Files f{{"/sh/crt/p.slangp", "shaders = 1\nshader0 = $VID-DRV-SHADER-EXT$/$PRESET$.$VID-DRV-SHADER-EXT$\n"},
                  {"/sh/crt/slang/p.slang", slangPass()}};
    const Run r = runFront(f, "/sh/crt/p.slangp");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ("/sh/crt/slang/p.slang", r.front.preset.passes[0].path);
    // A replaced path that does not exist falls back to the path as written (2.1).
    const Files g{{"/sh/p.slangp", "shaders = 1\nshader0 = $CORE$.slang\n"}, {"/sh/$CORE$.slang", slangPass()}};
    EXPECT_TRUE(runFront(g, "/sh/p.slangp").ok);
}

TEST(ShadercPreset, ParametersAndTheirMeta) {
    const Files f{{"/sh/p.slangp", std::string(kPreset2) + "A = 0.25\nB = 9\n"},
                  {"/sh/a.slang", slangPass("#pragma parameter A \"Alpha | one\" 0.5 0.0 1.0 0.05\n#pragma parameter B \"Beta\" 1.0 0.0 2.0\n")},
                  {"/sh/b.slang", slangPass("#pragma parameter A \"Alpha | one\" 0.5 0.0 1.0 0.05\n")}};
    const Run r = runFront(f, "/sh/p.slangp");
    ASSERT_TRUE(r.ok) << r.error;
    ASSERT_EQ(2u, r.front.params.size());
    EXPECT_FLOAT_EQ(0.25f, r.front.params[0].initial);
    EXPECT_FLOAT_EQ(2.0f, r.front.params[1].initial);  // 9 clamped to the range, with a warning
    EXPECT_TRUE(anyContains(r.warnings, "outside its range"));
    EXPECT_FLOAT_EQ(0.2f, r.front.params[1].step);     // no step: a tenth of the range
    EXPECT_EQ("A|Alpha   one|0.25|0|1|0.05\nB|Beta|2|0|2|0.2\n", thimsy::shaderc::paramMetaText(r.front.params));
    // The same id declared differently is refused.
    const Files g{{"/sh/p.slangp", kPreset2},
                  {"/sh/a.slang", slangPass("#pragma parameter A \"Alpha\" 0.5 0.0 1.0 0.05\n")},
                  {"/sh/b.slang", slangPass("#pragma parameter A \"Alpha\" 0.6 0.0 1.0 0.05\n")}};
    EXPECT_NE(std::string::npos, runFront(g, "/sh/p.slangp").error.find("declared differently"));
    EXPECT_FALSE(runFront(one(slangPass("#pragma parameter A \"Alpha\" 0.5\n")), "/sh/p.slangp").ok);
}

// Shader authors write notes at the end of these lines; RetroArch reads past them.
TEST(ShadercPreset, ACommentAfterAPragmasValuesIsNotRead) {
    const Files f{{"/sh/p.slangp", kPreset2},
                  {"/sh/a.slang", slangPass("#pragma parameter A \"a\" 0.5 0.0 1.0 0.25 // with a step\n"
                                            "#pragma parameter B \"b\" 0.5 0.0 1.0 0.25// no space\n"
                                            "#pragma parameter C \"c\" 0.5 0.0 2.0 // without a step\n"
                                            "#pragma parameter D \"d\" 0.5 0.0 2.0// neither\n"
                                            "#pragma name First // its name\n")},
                  {"/sh/b.slang", slangPass("#pragma format R8G8B8A8_SRGB // sRGB\n")}};
    const Run r = runFront(f, "/sh/p.slangp");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ("A|a|0.5|0|1|0.25\nB|b|0.5|0|1|0.25\nC|c|0.5|0|2|0.2\nD|d|0.5|0|2|0.2\n",
              thimsy::shaderc::paramMetaText(r.front.params));
    EXPECT_FALSE(runFront(one(slangPass("#pragma parameter A \"a\" 0.5 0.0 // too few\n")), "/sh/p.slangp").ok);
    EXPECT_FALSE(runFront(one(slangPass("#pragma parameter A \"a\" 0.5 0.0 1.0x\n")), "/sh/p.slangp").ok);
}

TEST(ShadercPreset, PassOptionsAndAliases) {
    const std::string preset =
        "shaders = 2\nshader0 = a.slang\nshader1 = b.slang\nalias0 = First\nfilter_linear0 = false\n"
        "wrap_mode0 = repeat\nmipmap_input1 = true\nframe_count_mod1 = 4\nfloat_framebuffer0 = true\n"
        "scale_type0 = absolute\nscale_x0 = 320\nscale_y0 = 240\nscale_type1 = original\nscale1 = 2.0\n";
    const Run r = runFront(two(slangPass(), slangPass("#pragma name Named\n#pragma format R8G8B8A8_SRGB\n"), preset), "/sh/p.slangp");
    ASSERT_TRUE(r.ok) << r.error;
    const auto& p = r.front.preset.passes;
    EXPECT_EQ(SB_FILTER_NEAREST, p[0].filter);
    EXPECT_EQ(SB_FILTER_UNSPEC, p[1].filter);
    EXPECT_EQ(SB_WRAP_REPEAT, p[0].wrap);
    EXPECT_EQ(SB_WRAP_BORDER, p[1].wrap);  // the slang default
    EXPECT_TRUE(p[1].mipmap);
    EXPECT_EQ(4, p[1].frameCountMod);
    EXPECT_EQ(SB_SCALE_ABSOLUTE, p[0].typeX);
    EXPECT_FLOAT_EQ(240.0f, p[0].scaleY);
    EXPECT_EQ(SB_SCALE_ORIGINAL, p[1].typeY);
    EXPECT_EQ("First", r.front.aliases[0]);
    EXPECT_EQ("Named", r.front.aliases[1]);
    EXPECT_EQ(SB_FMT_RGBA16F, r.front.formats[0]);
    EXPECT_EQ(SB_FMT_SRGB8, r.front.formats[1]);
    EXPECT_FALSE(runFront(two(slangPass(), slangPass(), std::string(kPreset2) + "scale_type0 = stretch\n"), "/sh/p.slangp").ok);
    EXPECT_FALSE(runFront(two(slangPass(), slangPass(), std::string(kPreset2) + "scale_type0 = absolute\n"), "/sh/p.slangp").ok);
    // An absolute size out of range is a parse failure, checked before the whole-number cast.
    EXPECT_FALSE(runFront(two(slangPass(), slangPass(), std::string(kPreset2) + "scale_type0 = absolute\nscale_x0 = 1e30\nscale_y0 = 240\n"),
                          "/sh/p.slangp").ok);
    EXPECT_FALSE(runFront(two(slangPass(), slangPass(), std::string(kPreset2) + "scale_type0 = absolute\nscale_x0 = 320\nscale_y0 = 65537\n"),
                          "/sh/p.slangp").ok);
    EXPECT_FALSE(runFront(two(slangPass(), slangPass(), std::string(kPreset2) + "alias0 = X\nalias1 = X\n"), "/sh/p.slangp").ok);
    EXPECT_FALSE(runFront(two(slangPass("#pragma format R9_FANCY\n"), slangPass()), "/sh/p.slangp").ok);
}

TEST(ShadercPreset, TexturesAndBuiltin) {
    const Files f{{"/sh/p.slangp", std::string(kPreset1) + "textures = \"mask;lut\"\nmask = img/mask.png\nmask_linear = false\n"
                                                           "lut = img/lut.png\nlut_wrap_mode = repeat\nlut_mipmap = true\n"},
                  {"/sh/a.slang", slangPass()}, {"/sh/img/mask.png", "x"}, {"/sh/img/lut.png", "y"}};
    const Run r = runFront(f, "/sh/p.slangp");
    ASSERT_TRUE(r.ok) << r.error;
    ASSERT_EQ(2u, r.front.preset.luts.size());
    EXPECT_FALSE(r.front.preset.luts[0].linear);
    EXPECT_TRUE(r.front.preset.luts[1].linear);
    EXPECT_EQ(SB_WRAP_REPEAT, r.front.preset.luts[1].wrap);
    EXPECT_TRUE(r.front.preset.luts[1].mipmap);
    EXPECT_FALSE(runFront(Files{{"/sh/p.slangp", std::string(kPreset1) + "textures = mask\n"}, {"/sh/a.slang", slangPass()}}, "/sh/p.slangp").ok);
    // thimsy_builtin only under the built-in folder (11.1).
    const Files b{{"/sh/p.slangp", std::string(kPreset1) + "thimsy_builtin = crt-simple\n"}, {"/sh/a.slang", slangPass()}};
    EXPECT_FALSE(runFront(b, "/sh/p.slangp", "/builtin").ok);
    const Run ok = runFront(b, "/sh/p.slangp", "/sh");
    ASSERT_TRUE(ok.ok) << ok.error;
    EXPECT_EQ(GS_TYPE_CRT_SIMPLE, ok.front.builtin);
}

// Shader packs and people's own presets: a second #reference brings values, not passes.
TEST(ShadercPreset, LaterReferencesBringValues) {
    const std::string pass = slangPass("#pragma parameter A \"a\" 0.1 0.0 1.0 0.1\n#pragma parameter B \"b\" 0.1 0.0 1.0 0.1\n"
                                       "#pragma parameter C \"c\" 0.1 0.0 1.0 0.1\n#pragma parameter D \"d\" 0.1 0.0 1.0 0.1\n");
    Files f{{"/sh/user.slangp", "#reference \"base.slangp\"\n#reference \"sets/one.params\"\n#reference \"sets/two.params\"\nD = 0.8\n"},
            {"/sh/base.slangp", std::string(kPreset1) + "textures = mask\nmask = base.png\nA = 0.2\nB = 0.2\nC = 0.2\nD = 0.2\n"},
            {"/sh/sets/one.params", "#reference \"common.params\"\nB = 0.4\nC = 0.4\nshaders = 9\n"},
            {"/sh/sets/two.params", "#reference \"common.params\"\nC = 0.6\nD = 0.6\nmask = two.png\n"},
            {"/sh/sets/common.params", "B = 0.3\n"},
            {"/sh/a.slang", pass}, {"/sh/base.png", "x"}, {"/sh/sets/two.png", "y"}};
    const Run r = runFront(f, "/sh/user.slangp");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ("/sh/base.slangp", r.front.preset.rootPath);
    EXPECT_EQ(1u, r.front.passes.size());
    ASSERT_EQ(4u, r.front.params.size());
    EXPECT_FLOAT_EQ(0.2f, r.front.params[0].initial);  // A: the root's
    EXPECT_FLOAT_EQ(0.3f, r.front.params[1].initial);  // B: common.params, read again for two.params
    EXPECT_FLOAT_EQ(0.6f, r.front.params[2].initial);  // C: the later #reference
    EXPECT_FLOAT_EQ(0.8f, r.front.params[3].initial);  // D: the picked file
    ASSERT_EQ(1u, r.front.preset.luts.size());
    EXPECT_EQ("/sh/sets/two.png", r.front.preset.luts[0].path);  // beside the file that names it
    EXPECT_TRUE(anyContains(r.warnings, "sets/one.params:4: shaders is read only from the referenced preset"));

    // A file of values that is not there is left out. The preset with the passes has to be there.
    f.erase("/sh/sets/one.params");
    const Run without = runFront(f, "/sh/user.slangp");
    ASSERT_TRUE(without.ok) << without.error;
    EXPECT_TRUE(anyContains(without.warnings, "user.slangp:2: #reference: cannot find sets/one.params"));
    f.erase("/sh/base.slangp");
    EXPECT_NE(std::string::npos, runFront(f, "/sh/user.slangp").error.find("cannot find base.slangp"));
}

TEST(ShadercPreset, LaterReferencesEnd) {
    const Run cycle = runFront(Files{{"/sh/p.slangp", "#reference \"base.slangp\"\n#reference \"x.params\"\n"},
                                     {"/sh/base.slangp", kPreset1},
                                     {"/sh/x.params", "#reference \"p.slangp\"\n"},
                                     {"/sh/a.slang", slangPass()}}, "/sh/p.slangp");
    EXPECT_NE(std::string::npos, cycle.error.find("x.params:1: #reference cycle"));
    // Each file names the next one twice: 2^10 reads without the limit on files.
    Files twice{{"/sh/a.slang", slangPass()}, {"/sh/p0.slangp", kPreset1}};
    for (int i = 1; i <= 10; i++) {
        const std::string line = "#reference \"p" + std::to_string(i - 1) + ".slangp\"\n";
        twice["/sh/p" + std::to_string(i) + ".slangp"] = line + line;
    }
    EXPECT_NE(std::string::npos, runFront(twice, "/sh/p10.slangp").error.find("more than 256 files"));
}

// A line doubled by hand: RetroArch keeps the first of two equal keys in a file.
TEST(ShadercPreset, TheFirstOfTwoEqualKeys) {
    const Run r = runFront(Files{{"/sh/p.slangp", std::string(kPreset1) + "shader0 = b.slang\n"},
                                 {"/sh/a.slang", slangPass()},
                                 {"/sh/b.slang", slangPass()}}, "/sh/p.slangp");
    ASSERT_TRUE(r.ok) << r.error;
    ASSERT_EQ(1u, r.front.preset.passes.size());
    EXPECT_EQ("/sh/a.slang", r.front.preset.passes[0].path);
}

// Presets written by hand on a PC.
TEST(ShadercPreset, WindowsEditors) {
    // A byte order mark before the first line, whichever that is.
    EXPECT_TRUE(runFront(one(slangPass(), std::string("\xEF\xBB\xBF") + kPreset1), "/sh/p.slangp").ok);
    // Paths with backslashes: #reference, a pass and a texture.
    const Files f{{"/sh/mine/p.slangp", "\xEF\xBB\xBF#reference \"..\\crt\\base.slangp\"\r\n"},
                  {"/sh/crt/base.slangp", "shaders = 1\r\nshader0 = \"src\\a.slang\"\r\ntextures = mask\r\nmask = img\\mask.png\r\n"},
                  {"/sh/crt/src/a.slang", slangPass()},
                  {"/sh/crt/img/mask.png", "x"}};
    const Run r = runFront(f, "/sh/mine/p.slangp");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ("/sh/crt/src/a.slang", r.front.preset.passes[0].path);
    ASSERT_EQ(1u, r.front.preset.luts.size());
    EXPECT_EQ("/sh/crt/img/mask.png", r.front.preset.luts[0].path);
}

TEST(ShadercPreset, ReferenceWithANoteAfterIt) {
    const Files f{{"/sh/p.slangp", "#reference \"my base.slangp\"  # the one I like\n"}, {"/sh/my base.slangp", kPreset1}, {"/sh/a.slang", slangPass()}};
    const Run r = runFront(f, "/sh/p.slangp");
    EXPECT_TRUE(r.ok) << r.error;
}

// A file that is not there now and changes the outcome once it is: the deps file names its path.
TEST(ShadercPreset, PathsLookedForInVainAreRecorded) {
    using Paths = std::set<std::string>;
    // A file of values the player forgot to copy, and the same once it is there.
    Files f{{"/sh/my/p.slangp", "#reference \"../base.slangp\"\n#reference \"../sets/my.params\"\n"},
            {"/sh/base.slangp", kPreset1}, {"/sh/a.slang", slangPass()}};
    Run r = runFront(f, "/sh/my/p.slangp");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(Paths{"/sh/sets/my.params"}, r.missing);
    f["/sh/sets/my.params"] = "A = 1\n";
    r = runFront(f, "/sh/my/p.slangp");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(Paths{}, r.missing);
    // Written on Windows: the path with slashes is the one a file can come to.
    f["/sh/my/p.slangp"] = "#reference \"..\\base.slangp\"\n#reference \"..\\sets\\two.params\"\n";
    r = runFront(f, "/sh/my/p.slangp");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(1u, r.missing.count("/sh/sets/two.params"));
    // An optional include, beside the pass that names it.
    r = runFront(one(slangPass("#pragma include_optional \"inc/user.h\"\n")), "/sh/p.slangp");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(Paths{"/sh/inc/user.h"}, r.missing);
    // A wildcard's path, when the path as written is used in its place.
    r = runFront(Files{{"/sh/p.slangp", "shaders = 1\nshader0 = $VID-DRV$.slang\n"}, {"/sh/$VID-DRV$.slang", slangPass()}},
                 "/sh/p.slangp");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(Paths{"/sh/glcore.slang"}, r.missing);
}
