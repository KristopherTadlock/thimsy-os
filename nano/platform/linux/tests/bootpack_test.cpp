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
