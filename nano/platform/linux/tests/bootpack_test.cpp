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
// The boot screen's ready-made picture (splash/NanoBootPack.h): what the writer packs, the reader
// paints, in each of the panel's four turns, and a broken file paints nothing it should not.
#include "splash/NanoBootPack.h"
#include "splash/StartScreen.h"
#include "bootscreen/NanoBootStatus.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include <gtest/gtest.h>

using namespace nanoboot;

namespace {

constexpr uint8_t kBg[3] = {0x1a, 0x1a, 0x2e};
constexpr uint32_t kBgPx = 0xFF1A1A2Eu, kWhite = 0xFFFFFFFFu, kRed = 0xFFFF0000u;

// An 8 x 6 picture: red at (2, 1) and (3, 1), and lines at y 4: "a" white at x 1..2 (German: x 5),
// "b" half covered at x 6.
std::vector<uint8_t> packBytes() {
    BootPackWriter w(8, 6, kBg);
    std::vector<uint8_t> rgba;
    for (int i = 0; i < 8 * 6; i++) {
        const bool red = i == 8 + 2 || i == 8 + 3;
        for (int k = 0; k < 3; k++) rgba.push_back(red ? (k == 0 ? 255 : 0) : kBg[k]);
        rgba.push_back(255);
    }
    w.base(rgba);
    EXPECT_TRUE(w.strip("a", "en", Box{1, 4, 2, 1}, {255, 255}));
    EXPECT_TRUE(w.strip("a", "de", Box{5, 4, 1, 1}, {255}));
    EXPECT_TRUE(w.strip("b", "en", Box{6, 4, 1, 1}, {128}));
    return w.bytes();
}

struct Buffer {
    int w, h, pitchPx;
    std::vector<uint32_t> px;
    Buffer(int w_, int h_, int extra = 0) : w(w_), h(h_), pitchPx(w_ + extra), px((size_t)pitchPx * h_, 0xDEADBEEF) {}
    Surface surface() {
        Surface s;
        s.pixels = px.data();
        s.w = w;
        s.h = h;
        s.pitch = (size_t)pitchPx * 4;
        return s;
    }
    uint32_t at(int x, int y) const { return px[(size_t)y * pitchPx + x]; }
    // The picture's pixel (u, v) where panel_rotation.txt's convention puts it: turned clockwise.
    uint32_t picture(int rotation, int u, int v) const {
        switch (rotation) {
            case 90: return at(w - 1 - v, u);
            case 180: return at(w - 1 - u, h - 1 - v);
            case 270: return at(v, h - 1 - u);
            default: return at(u, v);
        }
    }
};

}  // namespace

TEST(BootPack, PaintsThePictureInEveryTurn) {
    BootPack p;
    ASSERT_TRUE(p.parse(packBytes()));
    EXPECT_EQ(p.width(), 8);
    EXPECT_EQ(p.height(), 6);
    for (int rotation : {0, 90, 180, 270}) {
        SCOPED_TRACE(rotation);
        const bool side = rotation == 90 || rotation == 270;
        Buffer b(side ? 6 : 8, side ? 8 : 6, 3);   // a pitch wider than the picture
        p.paint(b.surface(), rotation, "a", "en");
        for (int v = 0; v < 6; v++)
            for (int u = 0; u < 8; u++) {
                const uint32_t want = v == 1 && (u == 2 || u == 3) ? kRed : v == 4 && (u == 1 || u == 2) ? kWhite : kBgPx;
                EXPECT_EQ(b.picture(rotation, u, v), want) << u << "," << v;
            }
        for (int y = 0; y < b.h; y++)
            for (int x = b.w; x < b.pitchPx; x++) EXPECT_EQ(b.at(x, y), 0xDEADBEEFu);   // the padding is not ours
    }
}

TEST(BootPack, TheStatusLineReplacesTheOneBefore) {
    BootPack p;
    ASSERT_TRUE(p.parse(packBytes()));
    for (int rotation : {0, 90, 180, 270}) {
        SCOPED_TRACE(rotation);
        const bool side = rotation == 90 || rotation == 270;
        Buffer b(side ? 6 : 8, side ? 8 : 6), whole = b;
        p.paint(b.surface(), rotation, "a", "de");
        EXPECT_EQ(b.picture(rotation, 5, 4), kWhite);
        const Box dirty = p.paintStatus(b.surface(), rotation, "b", "de");   // no German: the English one
        whole.px = b.px;
        EXPECT_EQ(b.picture(rotation, 5, 4), kBgPx);
        EXPECT_EQ(b.picture(rotation, 6, 4), 0xFF000000u | (0x8Du << 16) | (0x8Du << 8) | 0x97u);   // half white
        p.paint(b.surface(), rotation, "b", "de");
        EXPECT_EQ(b.px, whole.px);   // the same as painting all of it anew
        // Only the band of the lines (x 1..6, y 4), and it says so in the buffer's coordinates.
        EXPECT_EQ(dirty.w * dirty.h, 6);
        EXPECT_EQ(side ? dirty.w : dirty.h, 1);
        EXPECT_TRUE(p.paintStatus(b.surface(), rotation, "a", "en").x == dirty.x);
    }
}

TEST(BootPack, AnotherScreenSizeShowsItCentred) {
    BootPack p;
    ASSERT_TRUE(p.parse(packBytes()));
    Buffer big(12, 10);   // 2 to spare each side
    p.paint(big.surface(), 0, "a", "en");
    EXPECT_EQ(big.at(0, 0), kBgPx);
    EXPECT_EQ(big.at(4, 3), kRed);
    EXPECT_EQ(big.at(3, 6), kWhite);
    Buffer small(4, 4);   // cut, never written outside
    p.paint(small.surface(), 0, "a", "en");
    EXPECT_EQ(small.at(0, 0), kRed);
    EXPECT_EQ(small.at(0, 3), kWhite);
    p.paintStatus(small.surface(), 0, "b", "en");
    EXPECT_EQ(small.at(0, 3), kBgPx);
}

TEST(BootPack, WhatIsNotThereIsLeftOut) {
    BootPack p;
    ASSERT_TRUE(p.parse(packBytes()));
    EXPECT_TRUE(p.has("a", "de"));
    EXPECT_FALSE(p.has("b", "de"));
    Buffer b(8, 6);
    p.paint(b.surface(), 0, "nothing", "en");   // an unknown key: the picture alone
    EXPECT_EQ(b.at(2, 1), kRed);
    EXPECT_EQ(b.at(1, 4), kBgPx);
    p.paint(b.surface(), 45, "a", "en");        // no such turn: upright
    EXPECT_EQ(b.at(1, 4), kWhite);
    BootPack none;
    Buffer plain(8, 6);
    none.paint(plain.surface(), 90, "a", "en");
    for (uint32_t px : plain.px) EXPECT_EQ(px, kBgPx);
    EXPECT_TRUE(none.paintStatus(plain.surface(), 0, "a", "en").empty());
}

TEST(BootPack, ABrokenFileIsRefused) {
    const std::vector<uint8_t> good = packBytes();
    BootPack p;
    for (size_t n = 0; n < good.size(); n++) {   // cut anywhere
        ASSERT_FALSE(p.parse(std::vector<uint8_t>(good.begin(), good.begin() + (long)n))) << n;
        ASSERT_FALSE(p.ok());
    }
    // Any byte of the header and the table changed: refused, or still painted inside its own bytes
    // (the sanitizers watch).
    for (size_t i = 0; i < 28 + 3 * 44; i++)
        for (int bit = 0; bit < 8; bit++) {
            std::vector<uint8_t> bad = good;
            bad[i] ^= (uint8_t)(1 << bit);
            if (!p.parse(bad)) continue;
            Buffer b(8, 6);
            p.paint(b.surface(), 90, "a", "de");
            p.paintStatus(b.surface(), 270, "b", "en");
        }
}

TEST(BootPack, TheWriterRefusesALineOutsideThePicture) {
    BootPackWriter w(8, 6, kBg);
    EXPECT_FALSE(w.strip("a", "en", Box{-1, 0, 4, 1}, std::vector<uint8_t>(4)));   // wider than the screen
    EXPECT_FALSE(w.strip("a", "en", Box{5, 0, 4, 1}, std::vector<uint8_t>(4)));
    EXPECT_FALSE(w.strip("a", "en", Box{0, 0, 2, 1}, std::vector<uint8_t>(3)));
    EXPECT_FALSE(w.strip("a-key-of-17-chars", "en", Box{0, 0, 1, 1}, std::vector<uint8_t>(1)));
    EXPECT_FALSE(w.strip("a", "en", Box{0, 0, 0, 1}, {}));
}

// ---- The start system's screen (splash/StartScreen.h) --------------------------------------------

namespace {

constexpr int kW = 100, kH = 80;
constexpr uint32_t kTrackPx = 0xFF3A3A55u;

// A 100 x 80 picture with "check" and the hint as short lines and each character two pixels wide and
// six high at (10, 40), full where a pixel of the bar's row may be.
BootPack startPack() {
    BootPackWriter w(kW, kH, kBg);
    std::vector<uint8_t> rgba;
    for (int i = 0; i < kW * kH; i++) rgba.insert(rgba.end(), {kBg[0], kBg[1], kBg[2], 255});
    w.base(rgba);
    EXPECT_TRUE(w.strip("check", "en", Box{40, 34, 3, 1}, {255, 255, 255}));
    EXPECT_TRUE(w.strip("check", "de", Box{50, 34, 1, 1}, {255}));
    EXPECT_TRUE(w.strip(kStartHint, "en", Box{40, 50, 1, 1}, {255}));
    for (const char* c = kStartChars; *c; c++) {
        EXPECT_TRUE(w.strip(std::string("c") + *c, "en", Box{10, 40, 2, 6}, std::vector<uint8_t>(12, 255)));
    }
    BootPack p;
    EXPECT_TRUE(p.parse(w.bytes()));
    return p;
}

int count(const Buffer& b, uint32_t px) {
    int n = 0;
    for (uint32_t v : b.px) n += v == px;
    return n;
}

StartView view(const char* text, int percent = -1, const char* file = "") {
    StartView v;
    v.text = text;
    v.percent = percent;
    v.file = file;
    return v;
}

}  // namespace

TEST(StartScreen, TheBarAndThePercentInEveryTurn) {
    const BootPack p = startPack();
    for (int rotation : {0, 90, 180, 270}) {
        SCOPED_TRACE(rotation);
        const bool turned = rotation % 180 != 0;
        Buffer b(turned ? kH : kW, turned ? kW : kH);
        paintStart(p, b.surface(), rotation, "en", view("check", 50));
        // Half of the shorter side wide, centred, two high, level with the digits.
        EXPECT_EQ(b.picture(rotation, 30, 42), kWhite);
        EXPECT_EQ(b.picture(rotation, 49, 43), kWhite);
        EXPECT_EQ(b.picture(rotation, 50, 42), kTrackPx);
        EXPECT_EQ(b.picture(rotation, 69, 43), kTrackPx);
        EXPECT_EQ(b.picture(rotation, 70, 42), kBgPx);
        EXPECT_EQ(b.picture(rotation, 50, 41), kBgPx);
        EXPECT_EQ(b.picture(rotation, 40, 34), kWhite);   // the step's name
        EXPECT_EQ(b.picture(rotation, 40, 50), kWhite);   // "Do not switch off"
        EXPECT_EQ(count(b, kWhite), 3 + 1 + 20 * 2 + 3 * 12);   // and "50 %"
    }
}

TEST(StartScreen, FromNothingToAll) {
    const BootPack p = startPack();
    Buffer b(kW, kH);
    paintStart(p, b.surface(), 0, "en", view("check", 0));
    EXPECT_EQ(count(b, kTrackPx), 80);
    paintStart(p, b.surface(), 0, "en", view("check", 100));
    EXPECT_EQ(count(b, kTrackPx), 0);
    EXPECT_EQ(b.at(69, 43), kWhite);
    paintStart(p, b.surface(), 0, "en", view("check", 7));   // the picture is new each time
    EXPECT_EQ(b.at(33, 42), kTrackPx);
}

TEST(StartScreen, ATextAloneInTheLanguage) {
    const BootPack p = startPack();
    Buffer b(kW, kH);
    paintStart(p, b.surface(), 0, "de", view("check"));
    EXPECT_EQ(count(b, kWhite), 1);
    EXPECT_EQ(b.at(50, 34), kWhite);
}

TEST(StartScreen, AFilesNameUnderTheText) {
    const BootPack p = startPack();
    Buffer b(kW, kH);
    const int down = (kStartRows - 1 - kStartCharsRow) * startRowHeight(kW, kH);
    paintStart(p, b.surface(), 0, "en", view("check", -1, "a-1.tar"));
    EXPECT_EQ(count(b, kWhite), 3 + 7 * 12);
    int first = kW, last = 0;
    for (int x = 0; x < kW; x++) {
        if (b.at(x, 40 + down) == kWhite) {
            first = std::min(first, x);
            last = std::max(last, x);
        }
    }
    EXPECT_NEAR(first + last, kW, 3) << "in the middle";
    // One that is wider than the screen loses its ends, and nothing outside is touched.
    Buffer wide(kW, kH, 5);
    paintStart(p, wide.surface(), 0, "en", view("check", -1, std::string(200, 'x').c_str()));
    for (int y = 0; y < kH; y++) {
        for (int x = kW; x < kW + 5; x++) ASSERT_EQ(wide.at(x, y), 0xDEADBEEF);
    }
}

TEST(StartScreen, WithoutItsPictureItIsPlain) {
    BootPack none;
    Buffer b(kW, kH);
    paintStart(none, b.surface(), 0, "en", view("check", 50));
    EXPECT_EQ(count(b, kBgPx), kW * kH);
}
