// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The charge screen's picture (core/Picture.h) in a buffer in memory: the panel's rotation turned
// back so the picture reads upright, the layout inside the picture, the text, the fill.
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "core/Picture.h"
#include "gtest/gtest.h"

using namespace thimsy::charge;

// The build files name it; else the path from linux/src/thimsy-charge.
#ifndef THIMSY_PANEL_FIXTURE
#define THIMSY_PANEL_FIXTURE "../libthimsy-plane/tests/fixtures/panel_rotation.txt"
#endif

namespace {

struct Buffer {
    Buffer(int w, int h, int stride) : width(w), height(h), stride(stride), px(static_cast<size_t>(stride) * h, 0x12345678u) {}
    uint32_t at(int x, int y) const { return px[static_cast<size_t>(y) * stride + x]; }
    int width, height, stride;
    std::vector<uint32_t> px;
};

Reading level(int percent) {
    Reading r;
    r.batteryFound = true;
    r.percent = percent;
    r.status = "Charging";
    r.online = true;
    return r;
}

}  // namespace

TEST(Canvas, RotationTurnsThePictureBackOntoTheBuffer) {
    // The RG ARC-D: a 480x640 panel, rotation 90; the buffer is the 640x480 picture turned clockwise.
    Buffer b(480, 640, 480);
    Canvas c(b.px.data(), b.width, b.height, b.stride, 90);
    EXPECT_EQ(c.viewWidth(), 640);
    EXPECT_EQ(c.viewHeight(), 480);
    int x = -1, y = -1;
    // The picture's top-left is the buffer's top-right (the panel's native right edge is the top).
    ASSERT_TRUE(c.toBuffer(0, 0, &x, &y));
    EXPECT_EQ(x, 479);
    EXPECT_EQ(y, 0);
    ASSERT_TRUE(c.toBuffer(639, 0, &x, &y));
    EXPECT_EQ(x, 479);
    EXPECT_EQ(y, 639);
    ASSERT_TRUE(c.toBuffer(0, 479, &x, &y));
    EXPECT_EQ(x, 0);
    EXPECT_EQ(y, 0);
    EXPECT_FALSE(c.toBuffer(640, 0, &x, &y));
    EXPECT_FALSE(c.toBuffer(0, -1, &x, &y));

    Canvas c180(b.px.data(), b.width, b.height, b.stride, 180);
    ASSERT_TRUE(c180.toBuffer(0, 0, &x, &y));
    EXPECT_EQ(x, 479);
    EXPECT_EQ(y, 639);
    Canvas c270(b.px.data(), b.width, b.height, b.stride, 270);
    EXPECT_EQ(c270.viewWidth(), 640);
    ASSERT_TRUE(c270.toBuffer(0, 0, &x, &y));
    EXPECT_EQ(x, 0);
    EXPECT_EQ(y, 639);
    ASSERT_TRUE(c270.toBuffer(639, 479, &x, &y));
    EXPECT_EQ(x, 479);
    EXPECT_EQ(y, 0);
    // Any other value is no rotation.
    Canvas c45(b.px.data(), b.width, b.height, b.stride, 45);
    EXPECT_EQ(c45.rotation(), 0);
    EXPECT_EQ(c45.viewWidth(), 480);
}

// The anchor libthimsy-plane's tests share (tests/fixtures/panel_rotation.txt, docs/linux/
// global-shaders.md 4.2): each "panel <name> <w> <h> <device-tree rotation> -> <env> <x> <y>" line
// says where the picture's top-left corner lands in the panel buffer; device.json's panel.rotation is
// the device tree's value. <x> <y> is a corner point, so w or h there is the last pixel's far edge.
TEST(Canvas, ThePictureCornerIsWherePlanesFixtureSays) {
    std::FILE* f = std::fopen(THIMSY_PANEL_FIXTURE, "r");
    ASSERT_TRUE(f != nullptr) << THIMSY_PANEL_FIXTURE;
    char line[256];
    int panels = 0;
    while (std::fgets(line, sizeof line, f)) {
        char name[64];
        int w = 0, h = 0, rot = 0, env = 0, cx = 0, cy = 0;
        if (std::sscanf(line, "panel %63s %d %d %d -> %d %d %d", name, &w, &h, &rot, &env, &cx, &cy) != 7) continue;
        ++panels;
        Buffer b(w, h, w);
        Canvas c(b.px.data(), b.width, b.height, b.stride, rot);
        int x = -1, y = -1;
        ASSERT_TRUE(c.toBuffer(0, 0, &x, &y)) << name;
        EXPECT_EQ(x, cx == w ? w - 1 : cx) << name;
        EXPECT_EQ(y, cy == h ? h - 1 : cy) << name;
    }
    std::fclose(f);
    EXPECT_GE(panels, 2);
}

TEST(Canvas, EveryPictureCornerLandsOnTheBufferOnce) {
    for (int rot : {0, 90, 180, 270}) {
        Buffer b(6, 4, 8);
        Canvas c(b.px.data(), b.width, b.height, b.stride, rot);
        c.clear(0);
        for (int v = 0; v < c.viewHeight(); ++v) {
            for (int u = 0; u < c.viewWidth(); ++u) c.put(u, v, 1 + static_cast<uint32_t>(v * c.viewWidth() + u));
        }
        std::vector<int> seen(24, 0);
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 6; ++x) {
                const uint32_t p = b.at(x, y);
                ASSERT_GE(p, 1u) << rot;
                ASSERT_LE(p, 24u) << rot;
                seen[p - 1]++;
            }
        }
        for (int s : seen) EXPECT_EQ(s, 1) << rot;
        // The stride's padding is left alone.
        EXPECT_EQ(b.at(6, 0), 0x12345678u);
    }
}

TEST(Layout, TheBatteryAndTheTextFitThePicture) {
    for (const auto& size : std::vector<std::pair<int, int>>{{640, 480}, {720, 720}, {1280, 720}, {320, 240}, {480, 640}}) {
        const int w = size.first, h = size.second;
        const Layout l = layoutFor(w, h);
        EXPECT_GE(l.body.x, 0) << w << "x" << h;
        EXPECT_LE(l.nub.x + l.nub.w, w) << w << "x" << h;
        EXPECT_EQ(l.nub.x, l.body.x + l.body.w);
        EXPECT_EQ(l.body.w, 2 * l.body.h);
        EXPECT_LE(l.body.h, h / 3);
        EXPECT_GT(l.fillArea.w, 0);
        EXPECT_GT(l.fillArea.x, l.body.x);
        EXPECT_LT(l.fillArea.x + l.fillArea.w, l.body.x + l.body.w);
        EXPECT_GT(l.textY, l.body.y + l.body.h);
        EXPECT_LE(l.textY + 7 * l.scale, h) << w << "x" << h;
        EXPECT_GE(l.scale, 1);
        // "100%" fits across.
        EXPECT_LE(textWidth("100%", l.scale), w);
    }
}

TEST(Text, LevelsAndTheQuestionMark) {
    EXPECT_EQ(levelText(level(57)), "57%");
    EXPECT_EQ(levelText(level(100)), "100%");
    EXPECT_EQ(levelText(level(0)), "0%");
    Reading unknown;
    EXPECT_EQ(levelText(unknown), "?");
    Reading noLevel = level(50);
    noLevel.percent = -1;
    EXPECT_EQ(levelText(noLevel), "?");
    EXPECT_EQ(textWidth("", 3), 0);
    EXPECT_EQ(textWidth("5", 1), 5);
    EXPECT_EQ(textWidth("57%", 2), 34);   // 3 glyphs of 5, 2 gaps of 1, at 2x
    EXPECT_TRUE(glyph('0') != nullptr);
    EXPECT_TRUE(glyph('%') != nullptr);
    EXPECT_TRUE(glyph('?') != nullptr);
    EXPECT_TRUE(glyph('A') == nullptr);
}

TEST(Text, AGlyphIsDrawnAtItsScale) {
    Buffer b(20, 20, 20);
    Canvas c(b.px.data(), 20, 20, 20, 0);
    c.clear(kBlack);
    drawText(c, 2, 3, "1", 2, kWhite);
    // '1' row 0 is 0x04: the middle column only, 2x2 at (2 + 2*2, 3).
    EXPECT_EQ(b.at(6, 3), kWhite);
    EXPECT_EQ(b.at(7, 4), kWhite);
    EXPECT_EQ(b.at(4, 3), kBlack);
    EXPECT_EQ(b.at(8, 3), kBlack);
    // Its last row is 0x0E: columns 1 to 3.
    EXPECT_EQ(b.at(4, 3 + 12), kWhite);
    EXPECT_EQ(b.at(9, 3 + 13), kWhite);
    EXPECT_EQ(b.at(2, 3 + 12), kBlack);
}

TEST(Screen, TheFillFollowsTheLevel) {
    Buffer b(640, 480, 640);
    Canvas c(b.px.data(), 640, 480, 640, 0);
    const Layout l = layoutFor(640, 480);
    const int midY = l.fillArea.y + l.fillArea.h / 2;
    drawChargeScreen(c, level(50));
    // The outline's left edge is white, the fill green to half the bar, black after it.
    EXPECT_EQ(b.at(l.body.x, midY), kWhite);
    EXPECT_EQ(b.at(l.fillArea.x, midY), kGreen);
    EXPECT_EQ(b.at(l.fillArea.x + l.fillArea.w / 2 - 1, midY), kGreen);
    EXPECT_EQ(b.at(l.fillArea.x + l.fillArea.w / 2 + 1, midY), kBlack);
    EXPECT_EQ(b.at(l.nub.x, l.nub.y), kWhite);
    EXPECT_EQ(b.at(0, 0), kBlack);

    drawChargeScreen(c, level(10));
    EXPECT_EQ(b.at(l.fillArea.x, midY), kRed);
    drawChargeScreen(c, level(100));
    EXPECT_EQ(b.at(l.fillArea.x + l.fillArea.w - 1, midY), kGreen);
    Reading unknown;
    drawChargeScreen(c, unknown);
    EXPECT_EQ(b.at(l.fillArea.x, midY), kBlack);
}

TEST(Screen, TurnedItIsTheSamePicture) {
    // Drawn on a 480x640 buffer at 90, each picture pixel equals the unturned 640x480 drawing's.
    Buffer flat(640, 480, 640), turned(480, 640, 480);
    Canvas cf(flat.px.data(), 640, 480, 640, 0);
    Canvas ct(turned.px.data(), 480, 640, 480, 90);
    drawChargeScreen(cf, level(73));
    drawChargeScreen(ct, level(73));
    for (int v = 0; v < 480; v += 7) {
        for (int u = 0; u < 640; u += 5) {
            int x = 0, y = 0;
            ASSERT_TRUE(ct.toBuffer(u, v, &x, &y));
            ASSERT_EQ(turned.at(x, y), flat.at(u, v)) << u << "," << v;
        }
    }
}
