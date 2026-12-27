#include <gtest/gtest.h>

#include <math.h>

#include <algorithm>

#include "NanoCanyonGround.h"

using namespace canyonground;

namespace {

constexpr double kFrame = 1.0 / 60.0;
constexpr int kFadeFrames = 7 * 60;   // a landscape fades into the next for 7 seconds

// Speed, scroll and texture scale of some of the visualizer's landscapes, as in its table.
struct Landscape { float speed, slide, texScale; };
constexpr Landscape k7 = {36.0f, 3.9f, 10.0f};
constexpr Landscape k14 = {33.53f, 50.4998f, 3.31f};
constexpr Landscape k15 = {49.0f, 3.9f, 0.0f};
constexpr Landscape k40 = {36.39f, 0.0f, 10.0f};
constexpr Landscape k41 = {1.1f, 126.329f, 13.5254f};

void frame(Travel* t, const Landscape& l) { t->fly(kFrame * (double)l.speed, l.slide, scale(l.texScale)); }

Landscape mix(const Landscape& a, const Landscape& b, float x) {
    const float s = x * x * (3.0f - 2.0f * x);
    return {a.speed + (b.speed - a.speed) * s, a.slide + (b.slide - a.slide) * s,
            a.texScale + (b.texScale - a.texScale) * s};
}

// The way from one place to the next, over the point where the count starts again.
double moved(double from, double to) {
    const double d = to - from;
    return d < -kWrap / 2 ? d + kWrap : d;
}

double fraction(double v) { return v - floor(v); }

// How far apart two places in a tile are, the tile's end being its start.
double apart(double a, double b) {
    const double d = fabs(fraction(a) - fraction(b));
    return std::min(d, 1.0 - d);
}

// Every frame of a fade moves the ground forward, by no more than the two landscapes' speeds allow, and
// by the same after three hours as at the start.
void checkFade(const Landscape& a, const Landscape& b) {
    Travel fresh, old;
    for (int i = 0; i < 3 * 60 * 60 * 60; i++) frame(&old, k7);
    const double most = kFrame * (double)std::max(a.speed, b.speed) * (1.0 + (double)std::max(a.slide, b.slide)) /
                        (double)(std::min(scale(a.texScale), scale(b.texScale)) * kTile);
    for (int i = 0; i < kFadeFrames; i++) {
        const Landscape now = mix(a, b, (float)i / (float)kFadeFrames);
        const double freshWas = fresh.tiles, oldWas = old.tiles;
        frame(&fresh, now);
        frame(&old, now);
        const double step = moved(freshWas, fresh.tiles);
        ASSERT_GT(step, 0.0) << i;
        ASSERT_LE(step, most * 1.0001) << i;
        ASSERT_NEAR(step, moved(oldWas, old.tiles), 1e-9) << i;
    }
}

}  // namespace

// Nine landscapes have a negative width, which was raised to 0.1: a strip a tenth as wide as the ground.
TEST(CanyonGround, ANegativeWidthIsAsWideAsTheTableSays) {
    EXPECT_FLOAT_EQ(1.1499f, width(-1.1499f, 2.0f, 0.0f));
    EXPECT_FLOAT_EQ(0.4099f, width(2.0f, -0.4099f, 1.0f));
    EXPECT_FLOAT_EQ(0.3f, width(0.3f, 10.48f, 0.0f));
    EXPECT_FLOAT_EQ(10.48f, width(0.3f, 10.48f, 1.0f));
}

// Landscape 18's -0.09, and a fade from a wide ground to a negative one: with its sign it passed 0, and the
// ground closed to a strip for up to a second.
TEST(CanyonGround, TheGroundNeverCloses) {
    EXPECT_FLOAT_EQ(0.1f, width(-0.09f, -0.09f, 0.5f));
    for (int i = 0; i <= 100; i++) {
        const float t = (float)i / 100.0f;
        EXPECT_GE(width(2.3f, -1.0f, t), 0.9999f) << i;
        EXPECT_LE(width(2.3f, -1.0f, t), 2.3001f) << i;
    }
}

// Landscape 15's texture scale is 0, and it is divided by.
TEST(CanyonGround, AScaleOfNothingIsLimited) {
    EXPECT_FLOAT_EQ(0.1f, scale(0.0f));
    EXPECT_FLOAT_EQ(1.25f, tilesPerUnit(scale(0.0f)));
    EXPECT_FLOAT_EQ(13.5254f, scale(13.5254f));
}

// One landscape alone lies where the whole distance flown puts it: a minute of 36 units a second is
// 2160 units, and with the scroll 10584, of 80 units a tile.
TEST(CanyonGround, OneLandscapeMovesAtItsOwnSpeed) {
    Travel t;
    EXPECT_EQ(0.0, t.tiles);
    for (int i = 0; i < 60 * 60; i++) frame(&t, k7);
    EXPECT_NEAR(132.3 - kWrap, t.tiles, 1e-3);
}

// A fade changed the scroll and scale of the whole distance flown: hundreds of tiles in a frame.
TEST(CanyonGround, AFadeMovesTheGroundAtTheLandscapesSpeeds) {
    checkFade(k40, k41);
    checkFade(k41, k40);
    checkFade(k14, k15);
}

// Both readings of the picture go on at the same place when the count starts again.
TEST(CanyonGround, TheNewStartOfTheCountIsNotSeen) {
    const float unitScale = 0.125f;   // one unit is one tile
    Travel t;
    t.fly(99.99, 0.0f, unitScale);
    const double was = t.tiles;
    EXPECT_NEAR(99.99, was, 1e-9);
    t.fly(0.02, 0.0f, unitScale);
    EXPECT_NEAR(0.01, t.tiles, 1e-9);
    EXPECT_NEAR(0.02, apart(was, t.tiles), 1e-6);
    EXPECT_NEAR(0.02 * (double)kOctave, apart(was * (double)kOctave, t.tiles * (double)kOctave), 1e-5);
}
