// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// Test 12.7 (docs/linux/slang-global-shaders.md): the per-preset override file (9.6), against
// GlobalShaderModel.h directly. Format, then parse, gives the same values; an older file's target
// line is skipped; a missing file, a wrong first line, a preset path that does not match, unknown
// lines, a value equal to the preset's own (not written), an empty set (no file: the caller
// deletes it), an id the preset no longer declares, and the one-time migration from
// .shader_params. The file is the only place the user's choices live, and it sits in storage
// other apps can write, so bad input must mean "no overrides", never a part of them or a crash.
#include <clocale>
#include <cstring>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "shade/GlobalShaderModel.h"
#include "shade/ShadeBundle.h"

namespace {

const char kPreset[] = "/data/media/0/GammaShader/crt/crt-geom.slangp";

// CURVATURE at the preset's own 0.50, SCANLINE_WEIGHT moved from 1.0 to 2.0, GAMMA at its own.
std::vector<gs_override_entry> entries() {
    std::vector<gs_override_entry> e(3);
    strcpy(e[0].id, "CURVATURE");
    e[0].initial = e[0].value = 0.5f;
    e[0].decimals = 2;
    strcpy(e[1].id, "SCANLINE_WEIGHT");
    e[1].initial = 1.0f;
    e[1].value = 2.0f;
    e[1].decimals = 1;
    strcpy(e[2].id, "GAMMA");
    e[2].initial = e[2].value = 1.0f;
    e[2].decimals = 2;
    return e;
}

std::string format(const std::vector<gs_override_entry>& e, const char* preset = kPreset) {
    const int need = gs_override_format(e.data(), (int)e.size(), preset, nullptr, 0);
    if (need <= 0) return std::string();
    std::string out((size_t)need + 1, '\0');
    EXPECT_EQ(gs_override_format(e.data(), (int)e.size(), preset, &out[0], out.size()), need);
    out.resize((size_t)need);
    return out;
}

int applyTo(const std::string& text, std::vector<gs_override_entry>* e, const char* preset = kPreset) {
    return gs_override_apply(text.data(), text.size(), preset, e->data(), (int)e->size());
}

std::string valuesText(const std::string& text, const char* preset = kPreset) {
    std::string buf(text.size() + 1, '\0');
    const int n = gs_override_values_text(text.data(), text.size(), preset, &buf[0], buf.size());
    return n > 0 ? std::string(buf.data(), (size_t)n) : std::string();
}

}  // namespace

TEST(ShaderOverride, TheNameIsTheCacheIndexName) {
    // The first 32 hex digits of sha256(canonical preset path), the cache index's name too (9.6):
    // sha256sum of the path, truncated, is the oracle.
    char name[SB_KEY_HEX + 1];
    sb_path_name(kPreset, name);
    EXPECT_STREQ(name, "ff1a8e941e6c40063c48997b8c48e063");
    EXPECT_EQ(std::string(GS_OVERRIDE_DIR) + "/" + name + GS_OVERRIDE_EXT,
              ".params/ff1a8e941e6c40063c48997b8c48e063.ovr");
}

TEST(ShaderOverride, FormatThenParseGivesTheSameValues) {
    const std::string text = format(entries());
    // Only the value that differs from the preset's own is written.
    EXPECT_EQ(text, "thimsy-overrides 1\n"
                    "preset /data/media/0/GammaShader/crt/crt-geom.slangp\n"
                    "param SCANLINE_WEIGHT 2.0\n");
    std::vector<gs_override_entry> back = entries();
    back[1].value = back[1].initial;
    EXPECT_EQ(applyTo(text, &back), 1);
    EXPECT_FLOAT_EQ(back[0].value, 0.5f);
    EXPECT_FLOAT_EQ(back[1].value, 2.0f);
    EXPECT_FLOAT_EQ(back[2].value, 1.0f);
    // And the .shader_params it stands for, without a meta.
    EXPECT_EQ(valuesText(text), "SCANLINE_WEIGHT=2.0\n");
    // Formatting what was parsed gives the same file again.
    EXPECT_EQ(format(back), text);
}

TEST(ShaderOverride, AValueEqualToThePresetsOwnIsNotWrittenAndAnEmptySetIsNoFile) {
    std::vector<gs_override_entry> e = entries();
    e[1].value = e[1].initial;
    EXPECT_EQ(gs_override_format(e.data(), (int)e.size(), kPreset, nullptr, 0), 0);
    EXPECT_TRUE(format(e).empty());  // the caller deletes the file
    // Compared as text at the meta's decimals: float noise under the last decimal writes no line,
    // a step at the last decimal does.
    e[0].value = 0.504f;
    EXPECT_TRUE(format(e).empty());
    e[0].value = 0.51f;
    EXPECT_NE(format(e).find("param CURVATURE 0.51\n"), std::string::npos);
    EXPECT_FALSE(gs_override_differs(0.5f, 0.504f, 2));
    EXPECT_TRUE(gs_override_differs(0.51f, 0.5f, 2));
    // -0.0 is the preset's own 0.0: no "-0.00" line that would keep the file alive for good.
    e[0].initial = 0.0f;
    e[0].value = -0.0f;
    EXPECT_FALSE(gs_override_differs(-0.0f, 0.0f, 2));
    EXPECT_TRUE(format(e).empty());
}

TEST(ShaderOverride, AnOlderTargetLineAndUnknownLinesAreSkipped) {
    const std::string text = "thimsy-overrides 1\n"
                             "preset /data/media/0/GammaShader/crt/crt-geom.slangp\n"
                             "target composition\n"
                             "note written by a later version\n"
                             "\n"
                             "param CURVATURE 0.75\n";
    std::vector<gs_override_entry> e = entries();
    EXPECT_EQ(applyTo(text, &e), 1);
    EXPECT_FLOAT_EQ(e[0].value, 0.75f);
    EXPECT_EQ(valuesText(text), "CURVATURE=0.75\n");
}

TEST(ShaderOverride, ABadFileCountsAsNoOverrides) {
    const std::string head = "thimsy-overrides 1\npreset " + std::string(kPreset) + "\n";
    const std::string bad[] = {
        "",                                                              // a missing file's text
        "thimsy-overrides 2\npreset " + std::string(kPreset) + "\nparam CURVATURE 0.75\n",  // a wrong first line
        "thimsy-overrides 1\n",                                          // no preset line
        "thimsy-overrides 1\npreset /elsewhere/crt-geom.slangp\nparam CURVATURE 0.75\n",  // another preset's file
        "thimsy-overrides 1\npreset " + std::string(kPreset) + " \nparam CURVATURE 0.75\n",
        head + "preset " + kPreset + "\nparam CURVATURE 0.75\n",         // a second preset line
        head + "param CURVATURE\n",                                      // no value
        head + "param CURVATURE 0.75 extra\n",                           // a third token
        head + "param CURVATURE 0.75x\n",                                // a value that is not a number
        head + "param CURVATURE nan\n",
        head + "param CURVATURE inf\n",
        head + "param =0.75\n",                                          // no id
        head + "param CURV=ATURE 0.75\n",
        head + "param #CURVATURE 0.75\n",                                // not an identifier
        head + "param 9CURVATURE 0.75\n",
        head + "param CURV-ATURE 0.75\n",
        // A good line before a bad one: still no overrides, never a part of them.
        head + "param CURVATURE 0.75\nparam GAMMA bogus\n",
    };
    for (const std::string& text : bad) {
        SCOPED_TRACE(text);
        std::vector<gs_override_entry> e = entries();
        EXPECT_EQ(applyTo(text, &e), 0);
        EXPECT_FLOAT_EQ(e[0].value, 0.5f);  // untouched
        EXPECT_TRUE(valuesText(text).empty());
        EXPECT_FALSE(gs_override_valid(text.data(), text.size(), kPreset));
    }
    // A NUL byte anywhere, even in an unknown line.
    std::string nul = head + "note a";
    nul.push_back('\0');
    nul += "b\nparam CURVATURE 0.75\n";
    std::vector<gs_override_entry> e = entries();
    EXPECT_EQ(applyTo(nul, &e), 0);
    // The same file read for another preset is no overrides for it.
    EXPECT_EQ(applyTo(format(entries()), &e, "/data/media/0/GammaShader/other.slangp"), 0);
}

TEST(ShaderOverride, AnIdThePresetNoLongerDeclaresIsIgnoredAndDroppedAtTheNextWrite) {
    const std::string text = "thimsy-overrides 1\n"
                             "preset /data/media/0/GammaShader/crt/crt-geom.slangp\n"
                             "param GONE 3.0\n"
                             "param CURVATURE 0.75\n";
    std::vector<gs_override_entry> e = entries();
    EXPECT_EQ(applyTo(text, &e), 1);
    EXPECT_FLOAT_EQ(e[0].value, 0.75f);
    // It rides into .shader_params (the runner ignores it), and the next write drops it.
    EXPECT_EQ(valuesText(text), "GONE=3.0\nCURVATURE=0.75\n");
    EXPECT_EQ(format(e).find("GONE"), std::string::npos);
}

TEST(ShaderOverride, TheMigrationFromShaderParams) {
    // .shader_params as the old version left it: every value, one moved, one the preset no longer
    // declares, comments and spacing as its reader allows.
    const std::string values = "# the current preset's values\n"
                               "CURVATURE=0.50\n"
                               "SCANLINE_WEIGHT = 2.0\n"
                               "GONE=3.0\n";
    std::vector<gs_override_entry> e = entries();
    e[1].value = 9.0f;  // migration starts from the preset's own, not from what is in memory
    EXPECT_EQ(gs_override_migrate(values.data(), values.size(), e.data(), (int)e.size()), 1);
    EXPECT_FLOAT_EQ(e[0].value, 0.5f);
    EXPECT_FLOAT_EQ(e[1].value, 2.0f);
    EXPECT_EQ(format(e), format(entries()));
    // Nothing moved, or no file: nothing to save, so no override file is written.
    const std::string same = "CURVATURE=0.5\nSCANLINE_WEIGHT=1.0\nGAMMA=1\n";
    EXPECT_EQ(gs_override_migrate(same.data(), same.size(), e.data(), (int)e.size()), 0);
    EXPECT_TRUE(format(e).empty());
    EXPECT_EQ(gs_override_migrate("", 0, e.data(), (int)e.size()), 0);
    EXPECT_EQ(gs_override_migrate(nullptr, 0, e.data(), (int)e.size()), 0);
}

TEST(ShaderOverride, CrlfAndNoLastNewlineAndAPresetPathWithSpaces) {
    const char* preset = "/data/media/0/GammaShader/my presets/crt geom.slangp";
    std::vector<gs_override_entry> e = entries();
    const std::string text = format(e, preset);
    EXPECT_NE(text.find("preset /data/media/0/GammaShader/my presets/crt geom.slangp\n"), std::string::npos);
    std::string crlf;
    for (char c : text) {
        if (c == '\n') crlf += "\r\n";
        else crlf += c;
    }
    crlf.resize(crlf.size() - 2);  // and no last newline
    std::vector<gs_override_entry> back = entries();
    back[1].value = back[1].initial;
    EXPECT_EQ(applyTo(crlf, &back, preset), 1);
    EXPECT_FLOAT_EQ(back[1].value, 2.0f);
    // A header and preset line alone are a valid file with no overrides in it.
    const std::string empty = "thimsy-overrides 1\npreset " + std::string(kPreset) + "\n";
    EXPECT_TRUE(gs_override_valid(empty.data(), empty.size(), kPreset));
    EXPECT_EQ(applyTo(empty, &back), 0);
    EXPECT_TRUE(valuesText(empty).empty());
}

TEST(ShaderOverride, ARepeatedIdIsWrittenOnceWithItsLastValue) {
    // A meta with the parameter twice: the file holds one line, the last entry's value, as a
    // reader applying the lines in order would leave it.
    std::vector<gs_override_entry> e = entries();
    e.push_back(e[1]);
    e[1].value = 3.0f;
    e[3].value = 2.0f;
    const std::string text = format(e);
    EXPECT_EQ(text.find("SCANLINE_WEIGHT"), text.rfind("SCANLINE_WEIGHT"));
    EXPECT_NE(text.find("param SCANLINE_WEIGHT 2.0\n"), std::string::npos);
    // And when the last entry is back at the preset's own, nothing is written for the id.
    e[3].value = e[3].initial;
    EXPECT_TRUE(format(e).empty());
}

TEST(ShaderOverride, AnIdThatIsNotAnIdentifierIsNotWritten) {
    // The writer's side of the strict reader: an id from a damaged meta cannot break the line
    // it is written on or start a comment in .shader_params.
    std::vector<gs_override_entry> e = entries();
    strcpy(e[1].id, "SCANLINE\nparam GAMMA 9");
    EXPECT_TRUE(format(e).empty());
    strcpy(e[1].id, "#SCANLINE_WEIGHT");
    EXPECT_TRUE(format(e).empty());
    strcpy(e[1].id, "_SCANLINE_WEIGHT2");
    EXPECT_NE(format(e).find("param _SCANLINE_WEIGHT2 2.0\n"), std::string::npos);
}

// Where the Parameters rows take their values from (gs_param_rows_source): the menu's rule, so a
// slider confirm always writes back the preset's whole set of values, never the meta's defaults
// over its saved ones or another preset's values into its file.
TEST(ShaderOverride, TheRowsTakeThisPresetsValuesOrItsOwnFile) {
    const std::string mine = std::string(kPreset) + "\n";
    const std::string other = "/data/media/0/GammaShader/crt/other.slangp\n";
    const std::string ovr = format(entries());
    const std::string otherOvr = format(entries(), "/data/media/0/GammaShader/crt/other.slangp");
    auto source = [](const char* canonical, gs_rows_file ownerState, const std::string& owner,
                     gs_rows_file valuesState, gs_rows_file ovrState, const std::string& ovrText) {
        return gs_param_rows_source(canonical, ownerState, owner.data(), owner.size(), valuesState, ovrState,
                                    ovrText.data(), ovrText.size());
    };
    // The owner file names this preset: .shader_params is its set (the override file aside).
    EXPECT_EQ(source(kPreset, GS_ROWS_FILE_READ, mine, GS_ROWS_FILE_READ, GS_ROWS_FILE_READ, ovr), GS_ROWS_VALUES);
    EXPECT_EQ(source(kPreset, GS_ROWS_FILE_READ, mine, GS_ROWS_FILE_READ, GS_ROWS_FILE_ABSENT, ""), GS_ROWS_VALUES);
    // No owner file (from before it existed): the values are this preset's, as the migration reads them.
    EXPECT_EQ(source(kPreset, GS_ROWS_FILE_ABSENT, "", GS_ROWS_FILE_READ, GS_ROWS_FILE_ABSENT, ""), GS_ROWS_VALUES);
    // The owner names another preset (the Settings tree's row changed it): never its values.
    EXPECT_EQ(source(kPreset, GS_ROWS_FILE_READ, other, GS_ROWS_FILE_READ, GS_ROWS_FILE_ABSENT, ""), GS_ROWS_DEFAULTS);
    EXPECT_EQ(source(kPreset, GS_ROWS_FILE_READ, other, GS_ROWS_FILE_READ, GS_ROWS_FILE_READ, ovr), GS_ROWS_OVERRIDE);
    // ... and a bad override file (another preset's copied over it, or unreadable) hides the rows.
    EXPECT_EQ(source(kPreset, GS_ROWS_FILE_READ, other, GS_ROWS_FILE_READ, GS_ROWS_FILE_READ, otherOvr), GS_ROWS_HIDE);
    EXPECT_EQ(source(kPreset, GS_ROWS_FILE_READ, other, GS_ROWS_FILE_READ, GS_ROWS_FILE_READ, "garbage\n"),
              GS_ROWS_HIDE);
    EXPECT_EQ(source(kPreset, GS_ROWS_FILE_READ, other, GS_ROWS_FILE_READ, GS_ROWS_FILE_BAD, ""), GS_ROWS_HIDE);
    // An owner file there but unreadable says nothing: not the values, the override file instead.
    EXPECT_EQ(source(kPreset, GS_ROWS_FILE_BAD, "", GS_ROWS_FILE_READ, GS_ROWS_FILE_ABSENT, ""), GS_ROWS_DEFAULTS);
    EXPECT_EQ(source(kPreset, GS_ROWS_FILE_BAD, "", GS_ROWS_FILE_READ, GS_ROWS_FILE_READ, ovr), GS_ROWS_OVERRIDE);
    // This preset's, but no .shader_params to read whole (deleted, or over the limit): the
    // override file too, the defaults alone not being the whole set.
    EXPECT_EQ(source(kPreset, GS_ROWS_FILE_READ, mine, GS_ROWS_FILE_ABSENT, GS_ROWS_FILE_READ, ovr), GS_ROWS_OVERRIDE);
    EXPECT_EQ(source(kPreset, GS_ROWS_FILE_READ, mine, GS_ROWS_FILE_BAD, GS_ROWS_FILE_BAD, ""), GS_ROWS_HIDE);
    EXPECT_EQ(source(kPreset, GS_ROWS_FILE_ABSENT, "", GS_ROWS_FILE_ABSENT, GS_ROWS_FILE_ABSENT, ""), GS_ROWS_DEFAULTS);
    // A preset path with a trailing \r\n in the owner file is still this preset's; a prefix is not.
    EXPECT_EQ(source(kPreset, GS_ROWS_FILE_READ, std::string(kPreset) + "\r\n", GS_ROWS_FILE_READ,
                     GS_ROWS_FILE_ABSENT, ""), GS_ROWS_VALUES);
    EXPECT_EQ(source(kPreset, GS_ROWS_FILE_READ, std::string(kPreset).substr(0, 20) + "\n", GS_ROWS_FILE_READ,
                     GS_ROWS_FILE_ABSENT, ""), GS_ROWS_DEFAULTS);
    // The preset is gone: the defaults, which no confirm saves (the menu names no preset then).
    EXPECT_EQ(source("", GS_ROWS_FILE_ABSENT, "", GS_ROWS_FILE_READ, GS_ROWS_FILE_READ, ovr), GS_ROWS_DEFAULTS);
    EXPECT_EQ(source(nullptr, GS_ROWS_FILE_ABSENT, "", GS_ROWS_FILE_READ, GS_ROWS_FILE_READ, ovr), GS_ROWS_DEFAULTS);
}

// A preset's row from outside: no "nan", no "inf", nothing past +-1e9, and never more steps than a held
// button could walk through.
TEST(ShaderParamMeta, NumbersFromAPresetAreBounded) {
    auto parse = [](const std::string& line, gs_param_meta* m) {
        memset(m, 0, sizeof(*m));
        return gs_param_meta_parse(line.data(), line.size(), m);
    };
    gs_param_meta m;
    ASSERT_EQ(parse("A|Name|0.5|0.0|1.0|0.05", &m), 1);
    EXPECT_FLOAT_EQ(m.initial, 0.5f);
    EXPECT_FLOAT_EQ(m.step, 0.05f);
    ASSERT_EQ(parse("A|Name|nan|-inf|inf|nan", &m), 1);
    EXPECT_FLOAT_EQ(m.initial, 0.0f);
    EXPECT_FLOAT_EQ(m.min, 0.0f);
    EXPECT_FLOAT_EQ(m.max, 0.0f);
    EXPECT_FLOAT_EQ(m.step, 0.01f);
    ASSERT_EQ(parse("A|Name|0|-1e30|1e30|1", &m), 1);
    EXPECT_FLOAT_EQ(m.min, -1e9f);
    EXPECT_FLOAT_EQ(m.max, 1e9f);
    ASSERT_EQ(parse("A|Name|0|0|100|0.0000001", &m), 1);
    EXPECT_FLOAT_EQ(m.step, 0.01f);
}

// A process whose decimal point is a comma: what is saved must still read back, or every saved value
// becomes 0 and the override file counts as none.
TEST(ShaderOverride, ACommaLocaleDoesNotChangeWhatIsSaved) {
    const std::string text = format(entries());
    const char* loc = setlocale(LC_NUMERIC, "de_DE.UTF-8");
    if (loc == nullptr) loc = setlocale(LC_NUMERIC, "fr_FR.UTF-8");
    if (loc == nullptr) GTEST_SKIP() << "no locale with a decimal comma is installed";
    char line[64];
    const int n = gs_param_values_line("CURVATURE", -0.75f, 2, line, sizeof(line));
    const std::string there = format(entries());
    std::vector<gs_override_entry> back = entries();
    back[1].value = back[1].initial;
    const int applied = applyTo(there, &back);
    setlocale(LC_NUMERIC, "C");
    EXPECT_STREQ("CURVATURE=-0.75\n", line);
    EXPECT_EQ(16, n);
    EXPECT_EQ(text, there);
    EXPECT_EQ(1, applied);
    EXPECT_FLOAT_EQ(2.0f, back[1].value);
}

// A slider that runs from -0.5 in steps of 0.01 reaches 0 as a hair under it: that is the preset's own
// 0, not a saved "-0.00".
TEST(ShaderOverride, AHairUnderZeroIsZero) {
    char buf[16];
    EXPECT_EQ(4, gs_format_value(-1.1e-8f, 2, buf, sizeof(buf)));
    EXPECT_STREQ("0.00", buf);
    EXPECT_EQ(1, gs_format_value(-0.2f, 0, buf, sizeof(buf)));
    EXPECT_STREQ("0", buf);
    EXPECT_EQ(5, gs_format_value(-0.01f, 2, buf, sizeof(buf)));
    EXPECT_STREQ("-0.01", buf);
    EXPECT_FALSE(gs_override_differs(-1.1e-8f, 0.0f, 2));
}

// The decimals a preset's values are shown and saved with: enough for every value its slider reaches,
// and for the value it starts at, which is written too when another slider moves.
TEST(ShaderParamMeta, TheDecimalsSayEveryValueOfTheSlider) {
    const struct {
        const char* line;
        int decimals;
    } rows[] = {
        {"A|Name|0.5|0|1|0.05", 2},   // as always
        {"A|Name|1|0|10|1", 0},
        {"A|Name|1|0|2|0.1", 1},
        {"A|Name|0|0|1|0.005", 3},
        {"A|Name|0|0|2|0.25", 2},     // was 1: 0.25 was saved as 0.2
        {"A|Name|0|0|10|2.5", 1},     // was 0
        {"A|Name|0|0|1|0.125", 3},
        {"A|Name|0|0|1|0.0001", 4},   // was 3: a step changed nothing
        {"A|Name|1.5|0.5|8.5|1", 1},  // the range starts between the steps
        {"A|Name|0.031|0|0.125|0.01", 3},   // the preset's own value is finer than its step
        {"A|Name|0|-3.14159265|3.14159265|0.0174532925", 4},   // no short decimal
        {"A|Name|0|0|0.001|0.00001", 5},
    };
    for (const auto& r : rows) {
        gs_param_meta m;
        ASSERT_EQ(gs_param_meta_parse(r.line, strlen(r.line), &m), 1) << r.line;
        EXPECT_EQ(r.decimals, m.decimals) << r.line;
    }
    // One step of 0.25, from the slider to the file and back; and the file an older version wrote for
    // the same step, which goes on being read as the value the picture had.
    gs_param_meta m;
    const std::string meta = "A|Name|0|0|2|0.25";
    ASSERT_EQ(gs_param_meta_parse(meta.data(), meta.size(), &m), 1);
    std::vector<gs_override_entry> e(1);
    strcpy(e[0].id, m.id);
    e[0].initial = m.initial;
    e[0].value = m.min + m.step;
    e[0].decimals = m.decimals;
    const std::string text = format(e);
    EXPECT_NE(text.find("param A 0.25\n"), std::string::npos) << text;
    e[0].value = m.initial;
    EXPECT_EQ(applyTo(text, &e), 1);
    EXPECT_FLOAT_EQ(e[0].value, 0.25f);
    const std::string older = "thimsy-overrides 1\npreset " + std::string(kPreset) + "\nparam A 0.2\n";
    EXPECT_EQ(applyTo(older, &e), 1);
    EXPECT_FLOAT_EQ(e[0].value, 0.2f);
    EXPECT_EQ(valuesText(older), "A=0.2\n");
}

TEST(ShaderParamMeta, AnIdTooLongIsRefusedAndNeverCutToAnother) {
    const std::string longest(GS_PARAM_ID_MAX - 1, 'A');   // the longest id a row holds
    const std::string longer = longest + "B";
    gs_param_meta m;
    const std::string row = longest + "|Name|0|0|1|0.1", bad = longer + "|Name|0|0|1|0.1", none = "|Name|0|0|1|0.1";
    ASSERT_EQ(gs_param_meta_parse(row.data(), row.size(), &m), 1);
    EXPECT_EQ(longest, m.id);
    EXPECT_EQ(gs_param_meta_parse(bad.data(), bad.size(), &m), 0);
    EXPECT_EQ(gs_param_meta_parse(none.data(), none.size(), &m), 0);
    // And in .shader_params: the line is skipped, the next one read.
    const std::string values = longer + "=5\n=6\n" + longest + "=7\n";
    char id[GS_PARAM_ID_MAX];
    float value = 0.0f;
    size_t pos = 0;
    ASSERT_EQ(gs_param_values_next(values.data(), values.size(), &pos, id, sizeof(id), &value), 1);
    EXPECT_EQ(longest, id);
    EXPECT_FLOAT_EQ(7.0f, value);
    EXPECT_EQ(gs_param_values_next(values.data(), values.size(), &pos, id, sizeof(id), &value), 0);
}

TEST(ShaderOverride, ARepeatedIdReadsBackAsItIsWritten) {
    // A meta with SCANLINE_WEIGHT twice: its saved value goes to both entries, so the next write
    // keeps it, and the migration counts the one line it stands for.
    std::vector<gs_override_entry> e = entries();
    e[1].value = e[1].initial;
    e.push_back(e[1]);
    EXPECT_EQ(applyTo(format(entries()), &e), 1);
    EXPECT_FLOAT_EQ(2.0f, e[1].value);
    EXPECT_FLOAT_EQ(2.0f, e[3].value);
    EXPECT_EQ(format(entries()), format(e));
    const std::string values = "SCANLINE_WEIGHT=2.0\n";
    EXPECT_EQ(gs_override_migrate(values.data(), values.size(), e.data(), (int)e.size()), 1);
    EXPECT_EQ(format(entries()), format(e));
    // An id that cannot be written is not counted as a line either.
    strcpy(e[0].id, "NOT-AN-ID");
    const std::string bad = "NOT-AN-ID=0.75\n";
    EXPECT_EQ(gs_override_migrate(bad.data(), bad.size(), e.data(), (int)e.size()), 0);
    EXPECT_TRUE(format(e).empty());
}

// The built-in tables hold what their readers take for granted: a type's rows stand together, the
// menu's places are all taken once, and a slider's numbers are written exactly at its decimals.
TEST(ShaderModelTables, TheRowsHoldTogether) {
    int listed = 0;
    for (int i = 0; i < GS_TYPE_COUNT; i++) listed += gs_type_rows()[i].menu_index >= 0 ? 1 : 0;
    EXPECT_EQ(GS_MENU_COUNT, listed);
    for (int i = 0; i < GS_MENU_COUNT; i++) EXPECT_NE(GS_TYPE_UNKNOWN, gs_menu_type(i)) << i;
    for (int t = GS_TYPE_CRT_SIMPLE; t < GS_TYPE_UNKNOWN; t++) {
        const gs_type type = (gs_type)t;
        EXPECT_EQ(type, gs_type_rows()[t].type);
        EXPECT_EQ(type, gs_type_parse(gs_type_name(type)));
        int n = 0;
        const int first = gs_param_first(type, &n);
        for (int i = first; i < first + n; i++) EXPECT_EQ(type, gs_param_row_get(i)->type) << i;
    }
    for (int i = 0; i < GS_PARAM_COUNT; i++) {
        const gs_param_row* r = gs_param_row_get(i);
        SCOPED_TRACE(r->suffix);
        EXPECT_LE(r->lo, r->min);
        EXPECT_LE(r->min, r->def);
        EXPECT_LE(r->def, r->max);
        EXPECT_LE(r->max, r->hi);
        const float written[] = {r->min, r->max, r->step, r->def};
        for (float v : written) {
            char text[48];
            gs_format_value(v, r->decimals, text, sizeof(text));
            EXPECT_EQ(v, strtof(text, nullptr)) << text;
        }
    }
}
