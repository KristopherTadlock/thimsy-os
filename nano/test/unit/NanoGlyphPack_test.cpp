// The text glyph atlas arithmetic (NanoGlyphPack.h, OWNER_DECISIONS_45 text-1..text-5): the ring
// around every glyph, the UVs of the bitmap inside it, the raster size and magnification of text,
// and whole-pixel snapping.

#include <gtest/gtest.h>

#include <vector>

#include "NanoGlyphPack.h"

using namespace android::nanoglyph;

namespace {
// A model atlas: texel owner id per cell (0 = nobody). Packs glyphs with pack() and marks the
// whole block, so a test can check blocks never overlap and every bitmap is surrounded by ring.
struct Atlas {
    int w, h;
    std::vector<int> owner;
    int curX = 0, curY = 0, rowH = 0;
    Atlas(int w_, int h_) : w(w_), h(h_), owner((size_t)w_ * h_, 0) {}
    bool add(int id, int bw, int bh, Slot* out) {
        Slot s = pack(curX, curY, rowH, bw, bh, w, h);
        if (!s.fits) return false;
        for (int y = 0; y < s.blockH; y++)
            for (int x = 0; x < s.blockW; x++) {
                int& o = owner[(size_t)(s.blockY + y) * w + s.blockX + x];
                EXPECT_EQ(o, 0) << "glyph " << id << " overlaps glyph " << o;
                o = id;
            }
        curX = s.nextX; curY = s.nextY; rowH = s.rowH;
        *out = s;
        return true;
    }
};
}  // namespace

TEST(GlyphPack, TheBlockIsTheBitmapPlusARingOnEverySide) {
    Slot s = pack(0, 0, 0, 10, 20, 256, 256);
    ASSERT_TRUE(s.fits);
    EXPECT_EQ(s.blockW, 10 + 2 * kRing);
    EXPECT_EQ(s.blockH, 20 + 2 * kRing);
    EXPECT_EQ(s.bitmapX, s.blockX + kRing);
    EXPECT_EQ(s.bitmapY, s.blockY + kRing);
    EXPECT_GE(kRing, 1);   // GL_LINEAR reads one texel past the bitmap
}

TEST(GlyphPack, UvsCoverTheBitmapNotTheRing) {
    Slot s = pack(40, 8, 12, 10, 20, 1024, 2048);
    ASSERT_TRUE(s.fits);
    Uv r = uv(s, 10, 20, 1024, 2048);
    EXPECT_NEAR(r.u0, (40.0f + kRing) / 1024.0f, 1e-6f);
    EXPECT_NEAR(r.u1, (40.0f + kRing + 10) / 1024.0f, 1e-6f);
    EXPECT_NEAR(r.v0, (8.0f + kRing) / 2048.0f, 1e-6f);
    EXPECT_NEAR(r.v1, (8.0f + kRing + 20) / 2048.0f, 1e-6f);
    // One texel past each UV edge is still inside the block, i.e. in the ring.
    EXPECT_GE(r.u0 * 1024.0f - 1.0f, (float)s.blockX);
    EXPECT_LE(r.u1 * 1024.0f + 1.0f, (float)(s.blockX + s.blockW));
    EXPECT_GE(r.v0 * 2048.0f - 1.0f, (float)s.blockY);
    EXPECT_LE(r.v1 * 2048.0f + 1.0f, (float)(s.blockY + s.blockH));
}

// The atlas is not cleared at the start (BOOT-1S): what GL_LINEAR reads anywhere in a glyph's UVs, their very
// edges included, must be texels the glyph wrote itself.
TEST(GlyphPack, LinearSamplingReadsOnlyTheGlyphsOwnBlock) {
    int curX = 0, curY = 0, rowH = 0;
    for (int size : {1, 2, 7, 64, 128}) {
        const Slot s = pack(curX, curY, rowH, size, size, 1024, 2048);
        ASSERT_TRUE(s.fits);
        const Uv r = uv(s, size, size, 1024, 2048);
        for (float u : {r.u0, r.u1}) {
            const int first = (int)std::floor(u * 1024 - 0.5f);   // of the two texels it lies between
            EXPECT_GE(first, s.blockX);
            EXPECT_LT(first + 1, s.blockX + s.blockW);
        }
        for (float v : {r.v0, r.v1}) {
            const int first = (int)std::floor(v * 2048 - 0.5f);
            EXPECT_GE(first, s.blockY);
            EXPECT_LT(first + 1, s.blockY + s.blockH);
        }
    }
}

TEST(GlyphPack, NoTwoGlyphsShareATexelEvenAcrossRowsAndASingleTexelGlyph) {
    Atlas a(128, 128);
    int id = 1;
    Slot s;
    const int sizes[][2] = {{1, 1}, {7, 12}, {20, 5}, {1, 30}, {9, 9}, {30, 3}, {2, 2}};
    for (int round = 0; round < 6; round++)
        for (const auto& sz : sizes)
            if (!a.add(id++, sz[0], sz[1], &s)) goto full;
full:
    EXPECT_GT(id, 20);   // many fitted, none overlapped (checked in add)
}

TEST(GlyphPack, AGlyphThatDoesNotFitTheRowStartsTheNextOneBelowTheTallestBlock) {
    Slot a = pack(0, 0, 0, 30, 10, 64, 64);
    ASSERT_TRUE(a.fits);
    Slot b = pack(a.nextX, a.nextY, a.rowH, 30, 25, 64, 64);   // 32 + 32 = 64 fits
    ASSERT_TRUE(b.fits);
    EXPECT_EQ(b.blockY, 0);
    Slot c = pack(b.nextX, b.nextY, b.rowH, 5, 5, 64, 64);     // the row is full
    ASSERT_TRUE(c.fits);
    EXPECT_EQ(c.blockX, 0);
    EXPECT_EQ(c.blockY, 25 + 2 * kRing);   // below the tallest block of the first row
    EXPECT_EQ(c.rowH, 5 + 2 * kRing);
}

TEST(GlyphPack, AFullAtlasAndAnOversizedGlyphDoNotFit) {
    EXPECT_FALSE(pack(0, 60, 4, 10, 10, 64, 64).fits);                 // no room below
    EXPECT_TRUE(pack(0, 54, 4, 10, 8, 64, 64).fits);                   // exactly fits (54 + 10 = 64)
    EXPECT_FALSE(pack(0, 0, 0, 63, 5, 64, 64).fits);                   // wider than the atlas with its ring
    EXPECT_FALSE(pack(0, 0, 0, 5, 63, 64, 64).fits);
}

TEST(GlyphPack, AGlyphAtTheFirstSlotStartsInTheCorner) {
    Slot s = pack(0, 0, 0, 4, 4, 64, 64);
    EXPECT_EQ(s.blockX, 0);
    EXPECT_EQ(s.blockY, 0);
}

TEST(GlyphPack, RasterSizeIsTheNearestWholeSizeWithinTheCap) {
    EXPECT_EQ(rasterPx(30.4f, 128), 30);
    EXPECT_EQ(rasterPx(30.6f, 128), 31);
    EXPECT_EQ(rasterPx(2.0f, 128), kRasterMin);
    EXPECT_EQ(rasterPx(75.0f, kMonoRasterMax), 75);   // the 1440p list: no longer clamped to 64
    EXPECT_EQ(rasterPx(300.0f, kMonoRasterMax), kMonoRasterMax);
}

TEST(GlyphPack, RegularTextIsDrawnOneToOneUpToTheCapAndScaledOnlyBeyondIt) {
    EXPECT_EQ(monoResidual(20.0f, kMonoRasterMax), 1.0f);
    EXPECT_EQ(monoResidual(64.0f, kMonoRasterMax), 1.0f);
    EXPECT_EQ(monoResidual(75.3f, kMonoRasterMax), 1.0f);   // was 75.3 / 64 before the cap moved
    EXPECT_EQ(monoResidual(128.0f, kMonoRasterMax), 1.0f);
    EXPECT_NEAR(monoResidual(192.0f, kMonoRasterMax), 1.5f, 1e-6f);
}

TEST(GlyphPack, ColourGlyphsStayOnTheMasterStrike) {
    EXPECT_NEAR(colorResidual(32.0f, 64), 0.5f, 1e-6f);
    EXPECT_NEAR(colorResidual(96.0f, 64), 1.5f, 1e-6f);
    // measureText's colour width keeps its old rule: only text over the master scales it.
    EXPECT_EQ(colorMeasureResidual(32.0f, 64), 1.0f);
    EXPECT_NEAR(colorMeasureResidual(96.0f, 64), 1.5f, 1e-6f);
}

TEST(GlyphPack, SnappingGoesToTheNearestPixelEdge) {
    EXPECT_EQ(snapPx(10.49f), 10.0f);
    EXPECT_EQ(snapPx(10.5f), 11.0f);
    EXPECT_EQ(snapPx(-0.4f), 0.0f);
    EXPECT_EQ(snapPx(1439.75f), 1440.0f);
}

TEST(GlyphPack, ShadowOffsetsAreWholePixelsOfAtLeastOne) {
    EXPECT_EQ(wholeOffset(0.4f), 1.0f);
    EXPECT_EQ(wholeOffset(1.0f), 1.0f);
    EXPECT_EQ(wholeOffset(1.4f), 1.0f);
    EXPECT_EQ(wholeOffset(1.5f), 2.0f);
    EXPECT_EQ(wholeOffset(2.9f), 3.0f);
    EXPECT_EQ(wholeOffset(0.0f), 1.0f);
}

// CU-MENU-MEMORY-4: 512 rows, then 1024, then 2048 and no more.
TEST(GlyphPack, TheAtlasDoublesUpToItsFullHeight) {
    EXPECT_EQ(startH(2048), 512);
    EXPECT_EQ(grownH(512, 2048), 1024);
    EXPECT_EQ(grownH(1024, 2048), 2048);
    EXPECT_EQ(grownH(2048, 2048), 2048);
}

// The GPU had no memory for it once: asked again later, and not at every letter.
TEST(GlyphPack, AnAtlasThatCouldNotGrowTriesAgain) {
    const int64_t failed = 50000, again = failed + android::nanoglyph::kGrowAgainMs;
    EXPECT_TRUE(android::nanoglyph::mayGrow(512, 2048, 0, 0));
    EXPECT_FALSE(android::nanoglyph::mayGrow(512, 2048, failed, again));
    EXPECT_FALSE(android::nanoglyph::mayGrow(512, 2048, again - 1, again));
    EXPECT_TRUE(android::nanoglyph::mayGrow(512, 2048, again, again));
    EXPECT_FALSE(android::nanoglyph::mayGrow(2048, 2048, again, again));   // it is at its full height
}

// A letter keeps its texels: its coordinates in the taller atlas are the ones it would be given there.
TEST(GlyphPack, AGrownAtlasShowsTheSameLetters) {
    for (const int y : {0, 1, 63, 130, 477}) {
        const Slot s = pack(700, y, 34, 21, 31, 2048, 512);
        ASSERT_TRUE(s.fits);
        const Uv low = uv(s, 21, 31, 2048, 512), mid = uv(s, 21, 31, 2048, 1024), full = uv(s, 21, 31, 2048, 2048);
        EXPECT_EQ(grownV(low.v0, 512, 1024), mid.v0);
        EXPECT_EQ(grownV(low.v1, 512, 1024), mid.v1);
        EXPECT_EQ(grownV(mid.v1, 1024, 2048), full.v1);
        EXPECT_EQ(low.u0, full.u0);
        EXPECT_EQ(low.u1, full.u1);
    }
}

// The one that did not fit goes on where the row was, over none of the others.
TEST(GlyphPack, TheLettersAfterGrowingGoBelowTheOthers) {
    Atlas a(256, 64);
    Slot s;
    int id = 1;
    while (a.add(id, 20, 28, &s)) id++;
    a.h = 128;
    a.owner.resize((size_t)256 * 128, 0);
    const int before = id;
    while (a.add(id, 20, 28, &s)) id++;
    EXPECT_GT(id, before);
}

TEST(GlyphPack, GrownBeforeAPictureOnlyWhenNearlyFull) {
    EXPECT_FALSE(nearlyFull(0, 0, 512));
    EXPECT_FALSE(nearlyFull(410, 38, 512));   // 448: an eighth is left
    EXPECT_TRUE(nearlyFull(411, 38, 512));
}
