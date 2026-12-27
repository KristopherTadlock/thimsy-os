// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// Test 12.6 (docs/linux/slang-global-shaders.md): OA-74's order of precedence for the target, the
// menu (Apply To), then the preset key, then the pragma, then surface (3.6). Every one of the 27
// combinations, written out with its expected target and origin. Each row runs the files through
// thimsy-shaderc's front end, as 12.1 does, which gives the preset's own target (what the bundle and
// .shader_target carry); then .shader_target's text is read back and gs_target_resolve_own() adds
// the menu, as Nano does. A slip such as the pragma beating the key would be silent on every device.
#include <cstring>
#include <string>

#include <gtest/gtest.h>

#include "shade/GlobalShaderModel.h"
#include "shaderc_test_util.h"

using namespace shadercTest;

namespace {

enum Src { NONE, SURF, COMP };

struct Row {
    Src menu, key, pragma;
    const char* target;
    const char* origin;
};

// The rule, written down (not computed): the first source that is set wins.
const Row kRows[27] = {
    {NONE, NONE, NONE, "surface", "default"},      {NONE, NONE, SURF, "surface", "pragma"},
    {NONE, NONE, COMP, "composition", "pragma"},   {NONE, SURF, NONE, "surface", "preset"},
    {NONE, SURF, SURF, "surface", "preset"},       {NONE, SURF, COMP, "surface", "preset"},
    {NONE, COMP, NONE, "composition", "preset"},   {NONE, COMP, SURF, "composition", "preset"},
    {NONE, COMP, COMP, "composition", "preset"},   {SURF, NONE, NONE, "surface", "menu"},
    {SURF, NONE, SURF, "surface", "menu"},         {SURF, NONE, COMP, "surface", "menu"},
    {SURF, SURF, NONE, "surface", "menu"},         {SURF, SURF, SURF, "surface", "menu"},
    {SURF, SURF, COMP, "surface", "menu"},         {SURF, COMP, NONE, "surface", "menu"},
    {SURF, COMP, SURF, "surface", "menu"},         {SURF, COMP, COMP, "surface", "menu"},
    {COMP, NONE, NONE, "composition", "menu"},     {COMP, NONE, SURF, "composition", "menu"},
    {COMP, NONE, COMP, "composition", "menu"},     {COMP, SURF, NONE, "composition", "menu"},
    {COMP, SURF, SURF, "composition", "menu"},     {COMP, SURF, COMP, "composition", "menu"},
    {COMP, COMP, NONE, "composition", "menu"},     {COMP, COMP, SURF, "composition", "menu"},
    {COMP, COMP, COMP, "composition", "menu"},
};

const char* word(Src s) { return s == SURF ? "surface" : "composition"; }

gs_target_choice choice(Src s) {
    return s == SURF ? GS_TARGET_SURFACE : (s == COMP ? GS_TARGET_COMPOSITION : GS_TARGET_PRESET);
}

// What persist.gammaos.shader.custom.target holds for the menu's choice (Preset's Choice: empty).
const char* property(Src s) { return s == SURF ? "surface" : (s == COMP ? "composition" : ""); }

}  // namespace

TEST(ShadercTarget, PrecedenceTable) {
    for (const Row& row : kRows) {
        SCOPED_TRACE(std::string("menu=") + property(row.menu) + " key=" + (row.key ? word(row.key) : "-") +
                     " pragma=" + (row.pragma ? word(row.pragma) : "-"));
        std::string preset = "shaders = 1\nshader0 = a.slang\n";
        if (row.key != NONE) preset += std::string("thimsy_target = ") + word(row.key) + "\n";
        const std::string pass = slangPass(row.pragma != NONE ? std::string("#pragma thimsy_target ") + word(row.pragma) + "\n" : "");
        const Run r = runFront(Files{{"/sh/p.slangp", preset}, {"/sh/a.slang", pass}}, "/sh/p.slangp");
        ASSERT_TRUE(r.ok) << r.error;

        // Step one, shaderc: orders 2 to 4, written to .shader_target and the bundle.
        char line[64];
        gs_shader_target_format(r.front.target, line, sizeof(line));
        gs_target_resolved own;
        ASSERT_TRUE(gs_shader_target_parse(line, strlen(line), &own)) << line;
        EXPECT_EQ(r.front.target.target, own.target);
        EXPECT_EQ(r.front.target.origin, own.origin);
        EXPECT_NE(GS_ORIGIN_MENU, own.origin);

        // Step two, Nano: the menu's choice on top, read as the property is read.
        const gs_target_resolved eff = gs_target_resolve_own(gs_custom_target_parse(property(row.menu)), own);
        EXPECT_STREQ(row.target, gs_target_name(eff.target));
        EXPECT_STREQ(row.origin, gs_target_origin_name(eff.origin));

        // The same rule called in one step, with every input at once.
        const gs_target_resolved direct = gs_target_resolve(choice(row.menu), choice(row.key), choice(row.pragma));
        EXPECT_STREQ(row.target, gs_target_name(direct.target));
        EXPECT_STREQ(row.origin, gs_target_origin_name(direct.origin));
    }
}

TEST(ShadercTarget, ShaderTargetFileIsStrict) {
    gs_target_resolved r;
    EXPECT_TRUE(gs_shader_target_parse("composition pragma\r\n", 20, &r));
    EXPECT_EQ(GS_TARGET_COMPOSITION, r.target);
    EXPECT_EQ(GS_ORIGIN_PRAGMA, r.origin);
    const char* bad[] = {"", "surface", "surface  default", "Surface default", "surface menu", "surface defaults", "composition\tpreset",
                         "composition default"};
    for (const char* b : bad) EXPECT_FALSE(gs_shader_target_parse(b, strlen(b), &r)) << b;
}

TEST(ShadercTarget, ApplyToPropertyStaysLenient) {
    // Android's parseTarget: any case, quotes; anything else is Preset's Choice (GlobalShaderModel.h).
    EXPECT_EQ(GS_TARGET_COMPOSITION, gs_custom_target_parse(" \"Composition\" "));
    EXPECT_EQ(GS_TARGET_PRESET, gs_custom_target_parse("whole screen"));
    gs_target_choice t;
    EXPECT_FALSE(gs_target_parse_strict("Composition", 11, &t));
}
