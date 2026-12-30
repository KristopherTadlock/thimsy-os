/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// Rows of button prompts. The minui-menu cases have the theme's own numbers (its aspect-ratio-*.xml,
// medium font) and the widths the RG ARC-D drew at 640x480 (list.41 and home.41, 2026-12-26).
#include <gtest/gtest.h>

#include <map>
#include <random>

#include "NanoHelpRow.h"

using namespace android::nanohelprow;

namespace {

// Label widths in the theme's bold font at 15.6 px, by what the prompts say in English.
const std::map<std::string, float> kEnglish = {
    {"options", 61}, {"menu", 42}, {"select", 46}, {"view media", 83}, {"Favorites", 72}, {"search", 55},
    {"system", 57}, {"page", 39}, {"back", 38}, {"random", 62}, {"choose", 57}, {"change value", 104}, {"close menu", 90}};
// Greek, one of the longest: 8.3 px a letter, as the English ones have.
const std::map<std::string, float> kGreek = {
    {"options", 66}, {"menu", 42}, {"select", 58}, {"view media", 141}, {"Favorites", 75}, {"search", 83},
    {"back", 33}, {"system", 66}, {"page", 50}, {"random", 58}};

Prompts listPrompts() {   // NanoMenu::esdeViewPrompts, a game list on a textlist
    return {{"left/right", "system"}, {"lr", "page"}, {"a", "select"}, {"b", "back"}, {"x", "view media"},
            {"back", "options"}, {"thumbstickclick", "random"}, {"y", "Favorites"}, {"start", "menu"}};
}
Prompts systemPrompts() { return {{"up/down", "choose"}, {"a", "select"}, {"back", "search"}, {"start", "menu"}}; }
const Prompts kListOwn = {{"x", "view media"}, {"y", "Favorites"}};
const Prompts kSystemOwn = {{"back", "search"}};

std::string ids(const Prompts& row) {
    std::string s;
    for (const Prompt& p : row) s += (s.empty() ? "" : " ") + p.first;
    return s;
}

struct Theme { float W, H, posL, posR, y, originY, entry, icon, padL, padR, padV; };
const Theme k43 = {640, 480, 0.065625f, 0.9265625f, 0.90416667f, 0.5f, 0.021875f, 0.0125f, 0.015625f, 0.0234375f, 0.01666667f};
const Theme k11 = {720, 720, 0.06666667f, 0.92291667f, 0.89583333f, 0.5f, 0.02083333f, 0.0125f, 0.02083333f, 0.03125f, 0.01666667f};
const Theme kUpright = {480, 640, 0.09722222f, 0.89583333f, 0.94166667f, 1.0f, 0.02777778f, 0.01041667f, 0.02777778f, 0.03472222f, 0.01666667f};
const Theme k169 = {1920, 1080, 0.04923798f, 0.94490035f, 0.90416667f, 0.5f, 0.01641266f, 0.007034f, 0.01172333f, 0.01758499f, 0.01666667f};

struct Screen {
    Theme t;
    std::vector<Prompts> prompts;
    std::vector<Row> rows;
    std::vector<Box> boxes;

    // fontSize: the theme's helpsystemFontSize (medium 0.05); the label is 0.65 of it.
    void lay(const std::map<std::string, float>& words, float fontSize = 0.05f) {
        const float unit = std::min(t.W, t.H), text = fontSize * 0.65f * unit, k = text / 15.6f;
        rows.assign(prompts.size(), Row());
        for (size_t i = 0; i < rows.size(); i++) {
            Row& r = rows[i];
            r.anchor = (i == 0 ? t.posL : t.posR) * t.W;
            r.origin = i == 0 ? 0.0f : 1.0f;
            r.height = 21.0f * k;
            r.top = t.y * t.H - t.originY * r.height;
            r.plate = true;
            r.padL = t.padL * t.W; r.padR = t.padR * t.W; r.padT = r.padB = t.padV * t.H;
            r.entrySp = t.entry * t.W; r.iconSp = t.icon * t.W;
            r.minScale = minScale(text, unit);
            const std::vector<int> w = worth(prompts[i]);
            for (size_t j = 0; j < prompts[i].size(); j++)
                r.items.push_back({20.0f * k, words.at(prompts[i][j].second) * k, w[j]});
        }
        fit(rows, boxes, t.W, t.W * 0.01f, [&](int i, int j, float s) { return rows[i].items[j].label * s; });
    }
    std::string shown(size_t i) const {
        Prompts p;
        for (int k : rows[i].shown) p.push_back(prompts[i][k]);
        return ids(p);
    }
};

float plateL(const Row& r) { return r.x - r.padL; }
float plateR(const Row& r) { return r.x + r.width + r.padR; }

// No prompt past an edge, no pill over the other one.
void expectClean(const Screen& s) {
    for (const Row& r : s.rows) {
        if (r.shown.empty()) continue;
        EXPECT_GE(r.x, -0.51f);
        EXPECT_LE(r.x + r.width, s.t.W + 0.51f);
    }
    if (s.rows.size() == 2 && !s.rows[0].shown.empty() && !s.rows[1].shown.empty()) {
        EXPECT_LE(plateR(s.rows[0]), plateL(s.rows[1]) - s.t.W * 0.01f + 1.01f);
    }
}

void expectAsThemed(const Screen& s) {   // full size, every prompt, at the theme's anchor
    for (size_t i = 0; i < s.rows.size(); i++) {
        EXPECT_EQ(s.rows[i].scale, 1.0f);
        EXPECT_EQ(s.rows[i].entryGap, s.rows[i].entrySp);
        EXPECT_EQ(s.rows[i].iconGap, s.rows[i].iconSp);
        EXPECT_EQ(s.rows[i].shown.size(), s.rows[i].items.size());
        EXPECT_EQ(s.rows[i].x, s.rows[i].anchor - s.rows[i].origin * s.rows[i].width);
    }
}

Screen minuiList(const Theme& t, const char* leftEntries = "back,start") {
    Screen s{t, {themePrompts(leftEntries, listPrompts()), themePrompts("a", listPrompts())}, {}, {}};
    addOwn(s.prompts, {true, true}, kListOwn);
    return s;
}
Screen minuiSystem(const Theme& t) {
    Screen s{t, {themePrompts("start,x", systemPrompts()), themePrompts("a", systemPrompts())}, {}, {}};
    addOwn(s.prompts, {true, true}, kSystemOwn);
    return s;
}

}  // namespace

// The owner's picture: "Y V" at the end of the left pill, the right one drawn over the rest.
TEST(NanoHelpRow, GameListOnTheArcDShowsEachPromptOnce) {
    Screen s = minuiList(k43);
    EXPECT_EQ(ids(s.prompts[0]), "back start");
    EXPECT_EQ(ids(s.prompts[1]), "a x y");
    s.lay(kEnglish);
    expectClean(s);
    expectAsThemed(s);
    EXPECT_NEAR(plateL(s.rows[0]), 32.0f, 0.6f);     // where list.41 has the left pill, the right one's end
    EXPECT_NEAR(plateR(s.rows[0]), 230.0f, 1.5f);
    EXPECT_NEAR(plateL(s.rows[1]), 268.0f, 3.0f);    // and its start
    EXPECT_NEAR(plateR(s.rows[1]), 608.0f, 0.6f);
}

// The same theme's system view had SEARCH in both pills.
TEST(NanoHelpRow, SystemViewOnTheArcDHasOneSearch) {
    Screen s = minuiSystem(k43);
    EXPECT_EQ(ids(s.prompts[0]), "start");
    EXPECT_EQ(ids(s.prompts[1]), "a back");
    s.lay(kEnglish);
    expectClean(s);
    expectAsThemed(s);
}

// What was drawn before (both pills with View Media and Favorites) does run into each other: the check
// the two cases above rest on sees it, and fitting alone ends it too.
TEST(NanoHelpRow, TheOldRowsAreSeenToOverlap) {
    Screen s = minuiList(k43);
    s.prompts[0].push_back({"x", "view media"});
    s.prompts[0].push_back({"y", "Favorites"});
    s.lay(kEnglish);
    expectClean(s);
    EXPECT_LT(s.rows[0].scale, 1.0f);
}

TEST(NanoHelpRow, TheOtherScreens) {
    for (const Theme& t : {k11, k169}) {
        Screen s = minuiList(t), y = minuiSystem(t);
        s.lay(kEnglish); y.lay(kEnglish);
        expectClean(s); expectClean(y);
        expectAsThemed(y);
        // On the Cube this theme's two pills are 80 px too wide for the screen: smaller, every prompt kept.
        if (t.W == 720) {
            EXPECT_NEAR(s.rows[0].scale, 0.85f, 0.001f);
            EXPECT_EQ(s.shown(0) + " " + s.shown(1), "back start a x y");
        } else {
            expectAsThemed(s);
        }
    }
    Theme uhd = k169; uhd.W = 3840; uhd.H = 2160;
    Screen s = minuiList(uhd, "back,start,b");   // 16:9 lists Back too
    EXPECT_EQ(ids(s.prompts[0]), "back start b");
    s.lay(kEnglish);
    expectClean(s);
    expectAsThemed(s);
}

// 480x640: both pills need 116 px more than there is. Smaller, then the least worth goes, never Select.
TEST(NanoHelpRow, UprightLeavesOutWholePrompts) {
    Screen s = minuiList(kUpright);
    s.lay(kEnglish);
    expectClean(s);
    EXPECT_EQ(s.shown(0), "back start");
    EXPECT_EQ(s.shown(1), "a y");
    EXPECT_GE(s.rows[0].scale, 0.8f);
    EXPECT_EQ(s.rows[0].scale, s.rows[1].scale);
    Screen y = minuiSystem(kUpright);
    y.lay(kEnglish);
    expectClean(y);
    EXPECT_EQ(y.shown(1), "a back");
}

TEST(NanoHelpRow, LongTranslationsAndLargeFontsStayWhole) {
    for (const Theme& t : {k43, k11, kUpright, k169})
        for (float font : {0.0333333f, 0.0416667f, 0.05f, 0.0583333f, 0.0666667f}) {   // the theme's five
            for (const auto* words : {&kEnglish, &kGreek}) {
                Screen s = minuiList(t), y = minuiSystem(t);
                s.lay(*words, font); y.lay(*words, font);
                expectClean(s); expectClean(y);
                EXPECT_NE(s.shown(1).find("a"), std::string::npos);
                EXPECT_FALSE(y.rows[0].shown.empty());
                // Never smaller than Nano's own help bars, unless the theme's text already is.
                const float unit = std::min(t.W, t.H), text = font * 0.65f * unit;
                EXPECT_GE(s.rows[0].scale * text, std::min(text, unit * 0.026f) * 0.999f);
            }
        }
}

TEST(NanoHelpRow, GreekOnTheArcDDropsViewMediaFirst) {
    Screen s = minuiList(k43);
    s.lay(kGreek);
    expectClean(s);
    EXPECT_EQ(s.shown(0), "back start");
    EXPECT_NE(s.shown(1).find("a"), std::string::npos);
    EXPECT_NE(s.shown(1).find("y"), std::string::npos);
}

// Themes with one element: the row as it was, Nano's prompts at its end in their order.
TEST(NanoHelpRow, OneElementStaysAsItWas) {
    std::vector<Prompts> rows = {themePrompts("back,a", listPrompts())};   // colorful-simplified, 1:1
    addOwn(rows, {true}, kListOwn);
    EXPECT_EQ(ids(rows[0]), "back a x y");
    rows = {themePrompts("", listPrompts())};   // no entries: every one
    addOwn(rows, {true}, kListOwn);
    EXPECT_EQ(ids(rows[0]), "back start a b left/right lr thumbstickclick x y");
    rows = {themePrompts("start a LEFT/RIGHT, up/down", systemPrompts())};
    addOwn(rows, {true}, kSystemOwn);
    EXPECT_EQ(ids(rows[0]), "start a up/down back");
}

// A theme that lists no entries has every prompt in one row, L/R PAGE among them (CU-ESDE-PAGE). On a small
// screen the directions are the first to go, then the shoulders, whole, never Select, Options or Menu.
TEST(NanoHelpRow, PageGivesWayOnASmallScreen) {
    for (const Theme& t : {k43, k11, kUpright})
        for (const auto* words : {&kEnglish, &kGreek}) {
            Screen s{t, {themePrompts("", listPrompts())}, {}, {}};
            addOwn(s.prompts, {true}, kListOwn);
            s.lay(*words);
            expectClean(s);
            const std::string row = " " + s.shown(0) + " ";
            for (const char* kept : {" a ", " start ", " back "}) EXPECT_NE(row.find(kept), std::string::npos) << row;
            EXPECT_EQ(row.find(" left/right "), std::string::npos) << row;
            if (t.W == 480) { EXPECT_EQ(row.find(" lr "), std::string::npos) << row; }
        }
    Screen wide{k169, {themePrompts("a,lr", listPrompts())}, {}, {}};
    wide.lay(kEnglish);
    EXPECT_EQ(wide.shown(0), "a lr");
}

// colorful-simplified on the Cube, medium font: 0.0462963 of 720, text 24.3 px, icons 29 px.
TEST(NanoHelpRow, TheCubesOwnRowDoesNotMove) {
    Row r;
    r.anchor = 0.0462963f * 720; r.top = 652; r.height = 30; r.plate = true;
    r.padL = r.padR = 11.33f; r.padT = r.padB = 10;
    r.entrySp = 20; r.iconSp = 0.00416f * 720; r.minScale = minScale(24.3f, 720);
    for (float w : {95.0f, 72.0f, 129.0f, 112.0f}) r.items.push_back({29, w, 1});
    std::vector<Row> rows = {r};
    fit(rows, {}, 720, 7.2f, [](int, int, float) { ADD_FAILURE() << "measured again"; return 0.0f; });
    EXPECT_EQ(rows[0].scale, 1.0f);
    EXPECT_EQ(rows[0].entryGap, 20.0f);
    EXPECT_EQ(rows[0].x, r.anchor);
    float total = 0.0f;   // as esdeDrawHelp summed it
    for (const auto& it : r.items) total += (it.icon + r.iconSp) + it.label;
    total += r.entrySp * 3.0f;
    EXPECT_EQ(rows[0].width, total);
    // German is 40 px past the edge there: tighter, not cut.
    rows[0] = r;
    const float de[] = {108, 122, 189, 122};
    for (int i = 0; i < 4; i++) rows[0].items[i].label = de[i];
    fit(rows, {}, 720, 7.2f, [&](int, int i, float s) { return de[i] * s; });
    EXPECT_EQ(rows[0].shown.size(), 4u);
    EXPECT_LE(rows[0].x + rows[0].width + rows[0].padR, 720.5f);
}

TEST(NanoHelpRow, OwnPromptsGoWhereSelectIs) {
    std::vector<Prompts> rows = {{{"a", "select"}}, {{"start", "menu"}}};
    addOwn(rows, {true, true}, kListOwn);
    EXPECT_EQ(ids(rows[0]), "a x y");
    EXPECT_EQ(ids(rows[1]), "start");
    rows = {{{"start", "menu"}}, {{"b", "back"}}};   // no Select: the last one
    addOwn(rows, {true, true}, kListOwn);
    EXPECT_EQ(ids(rows[1]), "b x y");
    rows = {{{"y", "Favorites"}, {"start", "menu"}}, {{"a", "select"}}};   // one the theme shows stays there
    addOwn(rows, {true, true}, kListOwn);
    EXPECT_EQ(ids(rows[0]), "y start");
    EXPECT_EQ(ids(rows[1]), "a x");
}

TEST(NanoHelpRow, ThemesOwnDoublesAndHiddenElements) {
    std::vector<Prompts> rows = {themePrompts("all", listPrompts()), themePrompts("a,start", listPrompts())};
    addOwn(rows, {true, true}, kListOwn);
    EXPECT_TRUE(rows[1].empty());
    // The second element is invisible: the first is the only one, as if the theme had no other.
    rows = {themePrompts("back,start", listPrompts()), themePrompts("a", listPrompts())};
    addOwn(rows, {true, false}, kListOwn);
    EXPECT_EQ(ids(rows[0]), "back start x y");
    EXPECT_EQ(ids(rows[1]), "a");
    rows = {{{"a", "select"}}};
    addOwn(rows, {false}, kListOwn);
    EXPECT_EQ(ids(rows[0]), "a");
}

// The options menu's prompts at the place of the last element (minui: right-aligned).
TEST(NanoHelpRow, TheOptionsMenusBarFits) {
    const Prompts menu = {{"left/right", "change value"}, {"a", "select"}, {"up/down", "choose"},
                          {"b", "close menu"}, {"start", "close menu"}};
    EXPECT_EQ(worth(menu)[4], 0);   // the second CLOSE MENU goes before B's
    for (const Theme& t : {k43, kUpright, k11}) {
        Screen s{t, {{}, menu}, {}, {}};
        s.lay(kEnglish);
        expectClean(s);
        EXPECT_GE(plateL(s.rows[1]), -0.5f);
        if (t.W == 480) { EXPECT_EQ(s.shown(1).find("start"), std::string::npos); }
        EXPECT_NE(s.shown(1).find("a"), std::string::npos);
        EXPECT_NE(s.shown(1).find("b"), std::string::npos);
    }
}

TEST(NanoHelpRow, AClockOnTheLineIsNotDrawnOver) {
    auto row = [] {
        Row r;
        r.anchor = 8; r.top = 456; r.height = 17; r.entrySp = 5; r.iconSp = 3; r.minScale = 0.8f;
        for (int w = 1; w <= 5; w++) r.items.push_back({17, 80, w});
        return std::vector<Row>{r};
    };
    auto label = [](int, int, float s) { return 80 * s; };
    std::vector<Row> rows = row();
    fit(rows, {{560, 455, 70, 16}}, 640, 6.4f, label);   // clear of it
    EXPECT_EQ(rows[0].scale, 1.0f);
    rows = row();
    fit(rows, {{400, 455, 70, 16}}, 640, 6.4f, label);
    EXPECT_LE(rows[0].x + rows[0].width + 6.4f, 400.01f);
    EXPECT_EQ(rows[0].shown.back(), 4);
    rows = row();
    fit(rows, {{400, 20, 70, 16}}, 640, 6.4f, label);    // at the top of the screen
    EXPECT_EQ(rows[0].scale, 1.0f);
    rows = row();
    fit(rows, {{10, 455, 70, 16}}, 640, 6.4f, label);    // the theme put the row on it: nothing would help
    EXPECT_EQ(rows[0].shown.size(), 5u);
    EXPECT_EQ(rows[0].scale, 1.0f);
}

// Near a clock but not on it: right as the theme has it, so not a pixel moves. The pill counts, not only
// the text in it.
TEST(NanoHelpRow, ARowBesideAClockStaysWhereItIs) {
    Row r;
    r.anchor = 40; r.top = 440; r.height = 20; r.entrySp = 14; r.iconSp = 4; r.minScale = 0.8f;
    r.items = {{20, 100, 17}, {20, 100, 16}, {20, 100, 12}};   // 40..440
    auto label = [](int, int, float s) { return 100 * s; };
    std::vector<Row> rows = {r};
    fit(rows, {{442, 440, 60, 20}}, 640, 6.4f, label);
    EXPECT_EQ(rows[0].scale, 1.0f);
    EXPECT_EQ(rows[0].entryGap, 14.0f);
    EXPECT_EQ(rows[0].x, 40.0f);
    r.plate = true; r.padL = r.padR = 12;
    rows = {r};
    fit(rows, {{442, 440, 60, 20}}, 640, 6.4f, label);
    EXPECT_EQ(rows[0].shown.size(), 3u);
    EXPECT_LE(rows[0].x + rows[0].width + 12.0f + 6.4f, 442.01f);
}

// ES-DWEE at 640x480: its "help" (the glow) and "help1" (the text) are one row, a pixel apart.
TEST(NanoHelpRow, AGlowBehindTheRowIsTheSameRow) {
    Row r;
    r.origin = 0.5f; r.height = 17; r.top = 459.5f; r.minScale = 1;
    Row glow = r;
    r.anchor = 320; glow.anchor = 320.64f; glow.top = 459.98f;
    const Prompts all = themePrompts("", listPrompts());
    EXPECT_EQ(echoes({glow, r}, {all, all}, {true, true}, 4.8f), (std::vector<int>{-1, 0}));
    EXPECT_EQ(echoes({glow, r, r}, {all, all, all}, {true, true, true}, 4.8f), (std::vector<int>{-1, 0, 0}));
    EXPECT_EQ(echoes({glow, r}, {all, all}, {false, true}, 4.8f), (std::vector<int>{-1, -1}));
    EXPECT_EQ(echoes({glow, r}, {all, themePrompts("a", all)}, {true, true}, 4.8f), (std::vector<int>{-1, -1}));
    glow.top = 430;   // another line
    EXPECT_EQ(echoes({glow, r}, {all, all}, {true, true}, 4.8f), (std::vector<int>{-1, -1}));
    glow.top = r.top; glow.anchor = 40;
    EXPECT_EQ(echoes({glow, r}, {all, all}, {true, true}, 4.8f), (std::vector<int>{-1, -1}));
}

// Two rows one above the other whose pills meet are not side by side: neither gives way.
TEST(NanoHelpRow, RowsOneAboveTheOtherAreLeftAlone) {
    Row a, b;
    a.anchor = b.anchor = 40; a.height = b.height = 20; a.top = 400; b.top = 430;
    a.plate = b.plate = true;
    a.padL = b.padL = a.padR = b.padR = 10; a.padT = b.padT = a.padB = b.padB = 8;
    a.items = b.items = {{20, 100, 17}, {20, 100, 12}};
    auto label = [](int, int, float s) { return 100 * s; };
    std::vector<Row> rows = {a, b};
    fit(rows, {}, 640, 6.4f, label);
    for (const Row& r : rows) {
        EXPECT_EQ(r.scale, 1.0f);
        EXPECT_EQ(r.shown.size(), 2u);
    }
    // A third row on the lower one's line, the upper row's pill over both: still only neighbours count.
    Row c = b;
    c.anchor = 600; c.origin = 1;
    rows = {a, b, c};
    fit(rows, {}, 640, 6.4f, label);
    for (const Row& r : rows) EXPECT_EQ(r.shown.size(), 2u);
}

// The short prompt goes first (worth least) but the long one makes the room: the short one comes back.
TEST(NanoHelpRow, NoPromptIsLeftOutWithoutNeed) {
    Row r;
    r.anchor = 0; r.top = 440; r.height = 20; r.minScale = 1;
    r.items = {{20, 80, 17}, {20, 30, 1}, {20, 200, 2}};
    std::vector<Row> rows = {r};
    fit(rows, {}, 200, 2, [&](int, int i, float s) { return r.items[i].label * s; });
    EXPECT_EQ(rows[0].shown, (std::vector<int>{0, 1}));
    EXPECT_EQ(rows[0].scale, 1.0f);
}

TEST(NanoHelpRow, ABandAcrossTheScreenAndABleedingPlateAreTheThemes) {
    Row r;
    r.anchor = 320; r.origin = 0.5f; r.top = 440; r.height = 20; r.plate = true; r.padL = r.padR = 320;
    r.items = {{20, 100, 1}, {20, 100, 1}};
    std::vector<Row> rows = {r};
    fit(rows, {}, 640, 6.4f, [](int, int, float) { return 0.0f; });
    EXPECT_EQ(rows[0].scale, 1.0f);
    r.anchor = 636; r.origin = 1.0f; r.padL = r.padR = 12;   // right edge 8 px past the screen, on purpose
    rows = {r};
    fit(rows, {}, 640, 6.4f, [](int, int, float) { return 0.0f; });
    EXPECT_EQ(rows[0].scale, 1.0f);
    EXPECT_EQ(rows[0].shown.size(), 2u);
}

TEST(NanoHelpRow, ALonePromptShrinksRatherThanGoes) {
    Row r;
    r.anchor = 10; r.top = 440; r.height = 20; r.minScale = 0.8f; r.items = {{20, 300, 17}};
    std::vector<Row> rows = {r};
    fit(rows, {}, 240, 2.4f, [](int, int, float s) { return 300 * s; });
    ASSERT_EQ(rows[0].shown.size(), 1u);
    EXPECT_LE(rows[0].x + rows[0].width, 240.5f);
}

// Any two rows, any widths: what is shown never overlaps nor leaves the screen.
TEST(NanoHelpRow, NothingOverlapsWhateverTheWidths) {
    std::mt19937 rng(41);
    auto pick = [&](float lo, float hi) { return lo + (hi - lo) * (float)(rng() % 1000) / 1000.0f; };
    for (int n = 0; n < 3000; n++) {
        Screen s{n % 2 ? k43 : kUpright, {}, {}, {}};
        std::vector<Row> rows(2);
        for (int i = 0; i < 2; i++) {
            Row& r = rows[i];
            r.anchor = (i ? s.t.posR : s.t.posL) * s.t.W; r.origin = (float)i;
            r.top = 420; r.height = 21; r.plate = true; r.padL = 10; r.padR = 15;
            r.entrySp = pick(0, 20); r.iconSp = pick(0, 10); r.minScale = pick(0.7f, 1);
            for (int k = (int)(rng() % 7); k > 0; k--) r.items.push_back({20, pick(20, 160), (int)(rng() % 18)});
        }
        fit(rows, {}, s.t.W, s.t.W * 0.01f, [&](int i, int j, float k) { return rows[i].items[j].label * k; });
        s.rows = rows;
        expectClean(s);
        for (const Row& r : rows)
            for (size_t k = 1; k < r.shown.size(); k++) EXPECT_LT(r.shown[k - 1], r.shown[k]);
    }
}

// One element on the Cube, anywhere, any widths, with or without a clock beside it: a row that is whole
// today is drawn at the same place to the bit.
TEST(NanoHelpRow, ARowThatFitsNeverMoves) {
    std::mt19937 rng(720);
    auto pick = [&](float lo, float hi) { return lo + (hi - lo) * (float)(rng() % 1000) / 1000.0f; };
    int fitting = 0;
    for (int n = 0; n < 20000; n++) {
        Row r;
        r.anchor = pick(0, 720); r.origin = (float)(rng() % 3) * 0.5f;
        r.top = 650; r.height = pick(15, 35); r.entrySp = pick(0, 30); r.iconSp = pick(0, 10);
        r.minScale = pick(0.7f, 1); r.plate = rng() % 2; r.padL = pick(0, 30); r.padR = pick(0, 30);
        float total = 0.0f;   // as esdeDrawHelp summed it before
        for (int k = 1 + (int)(rng() % 6); k > 0; k--) {
            r.items.push_back({rng() % 6 ? pick(10, 35) : 0.0f, pick(10, 140), (int)(rng() % 18)});
            total += (r.items.back().icon > 0.0f ? r.items.back().icon + r.iconSp : 0.0f) + r.items.back().label;
        }
        if (r.items.size() > 1) total += r.entrySp * (float)(r.items.size() - 1);
        const Box clock = {pick(0, 700), 650, pick(20, 150), 20};
        const float x = r.anchor - r.origin * total;
        const float lo = x - (r.plate ? r.padL : 0.0f), hi = x + total + (r.plate ? r.padR : 0.0f);
        if (lo < 0 || hi > 720 || (clock.x < hi && lo < clock.x + clock.w)) continue;
        fitting++;
        std::vector<Row> rows = {r};
        fit(rows, {clock}, 720, 7.2f, [](int, int, float) { return 0.0f; });
        ASSERT_EQ(rows[0].x, x);
        ASSERT_EQ(rows[0].width, total);
        ASSERT_EQ(rows[0].scale, 1.0f);
        ASSERT_EQ(rows[0].entryGap, r.entrySp);
        ASSERT_EQ(rows[0].iconGap, r.iconSp);
        ASSERT_EQ(rows[0].shown.size(), r.items.size());
    }
    EXPECT_GT(fitting, 1000);
}

// The XMB dialogs' footers: slots 0.34 / 0.5 / 0.66, 77 px apart at 480x640.
TEST(NanoHelpRow, FooterSlotsMoveApartOnlyWhenTheyMust) {
    std::vector<float> c = {163, 240, 317};
    EXPECT_EQ(fitSlots(c, {62, 66, 68}, 4, 10, 470), 1.0f);
    EXPECT_EQ(c[0], 163.0f);
    EXPECT_EQ(c[2], 317.0f);
    c = {163, 240, 317};
    const std::vector<float> de = {81, 104, 74};   // Eingabe, Abbrechen, Suchen: 15 px over each other
    EXPECT_EQ(fitSlots(c, de, 4, 10, 470), 1.0f);
    for (int i = 1; i < 3; i++) EXPECT_GE(c[i] - de[i] / 2, c[i - 1] + de[i - 1] / 2 + 4);
    EXPECT_GE(c[0] - de[0] / 2, 10.0f);
    EXPECT_LE(c[2] + de[2] / 2, 470.0f);
    c = {163, 240, 317};
    const float k = fitSlots(c, {200, 200, 200}, 4, 10, 470);
    EXPECT_LT(k, 1.0f);
    EXPECT_GE(c[1] - 100 * k, c[0] + 100 * k);
    EXPECT_LE(c[2] + 100 * k, 470.01f);
    c = {240};
    EXPECT_EQ(fitSlots(c, {100}, 4, 10, 470), 1.0f);
}
