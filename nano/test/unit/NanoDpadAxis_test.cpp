// D-pad Direction's shared rules (NanoDpadAxis.h, CU-DPAD-AXIS): which modes a device has, the hotkeys, the
// face buttons by position, the reset and the kept choice, the daemon's word, and the sticks in the pipeline.
#include <gtest/gtest.h>

#include "NanoDpadAxis.h"
#include "NanoPadTransform.h"

using namespace android;
using dpadaxis::Mode;
using dpadaxis::Sticks;

TEST(DpadAxis, ChoicesByTheDevicesSticks) {
    using M = std::vector<Mode>;
    EXPECT_EQ(dpadaxis::choices(Sticks{false, false}), (M{Mode::Dpad, Mode::Left, Mode::Right, Mode::Both}));
    EXPECT_FALSE(dpadaxis::offered(Sticks{true, true}));
    EXPECT_FALSE(dpadaxis::offered(Sticks{}));   // not known
    EXPECT_FALSE(dpadaxis::allowed(Mode::Left, Sticks{true, false}));
    EXPECT_TRUE(dpadaxis::allowed(Mode::Right, Sticks{true, false}));
    EXPECT_FALSE(dpadaxis::allowed(Mode::Right, Sticks{false, true}));
    EXPECT_TRUE(dpadaxis::allowed(Mode::Left, Sticks{false, true}));
    for (const Sticks& s : {Sticks{false, false}, Sticks{true, false}, Sticks{false, true}})
        EXPECT_TRUE(dpadaxis::allowed(Mode::Dpad, s));
}

TEST(DpadAxis, WordsBothWays) {
    for (Mode m : dpadaxis::kModes) {
        Mode back = Mode::Dpad;
        EXPECT_TRUE(dpadaxis::parse(dpadaxis::name(m), &back));
        EXPECT_EQ(back, m);
        EXPECT_TRUE(dpadaxis::parseSaid(dpadaxis::said(7, m), &back));
        EXPECT_EQ(back, m);
    }
    Mode m = Mode::Left;
    EXPECT_TRUE(dpadaxis::parse("", &m));
    EXPECT_EQ(m, Mode::Dpad);
    EXPECT_FALSE(dpadaxis::parse("Left", &m));
    for (const char* bad : {"", "left", "3;", "3;up"}) EXPECT_FALSE(dpadaxis::parseSaid(bad, &m)) << bad;
    for (const Sticks& s : {Sticks{false, false}, Sticks{true, false}, Sticks{false, true}, Sticks{true, true}}) {
        const Sticks back = dpadaxis::parseSticks(dpadaxis::sticksValue(s));
        EXPECT_EQ(back.left, s.left);
        EXPECT_EQ(back.right, s.right);
    }
}

TEST(DpadAxis, DirectionsAndFaceButtons) {
    const struct { int code; Mode mode; } keys[] = {{0x222, Mode::Left}, {0x223, Mode::Right}, {0x220, Mode::Both}, {0x221, Mode::Dpad}};
    for (const auto& k : keys) {
        Mode m = Mode::Dpad;
        EXPECT_TRUE(dpadaxis::isBtnDpad(k.code));
        EXPECT_TRUE(dpadaxis::modeOfHotkey(dpadaxis::hotkeyOfDirection(k.code), &m));
        EXPECT_EQ(m, k.mode);
    }
    Mode m;
    EXPECT_FALSE(dpadaxis::modeOfHotkey(hkcombo::kSaveState, &m));
    EXPECT_FALSE(dpadaxis::isBtnDpad(0x224));
    int x = 9, y = 9;
    EXPECT_TRUE(dpadaxis::faceDirection(0x130, &x, &y));   // the bottom button: down
    EXPECT_EQ(x, 0);
    EXPECT_EQ(y, 1);
    EXPECT_TRUE(dpadaxis::faceDirection(0x133, &x, &y));   // the top one: up
    EXPECT_EQ(y, -1);
    EXPECT_FALSE(dpadaxis::faceDirection(0x136, &x, &y));
}

TEST(DpadAxis, TheStart) {
    const Sticks none{false, false};
    EXPECT_EQ(dpadaxis::atStart("", true, "left", none), Mode::Dpad);
    EXPECT_EQ(dpadaxis::atStart("", false, "left", none), Mode::Left);
    EXPECT_EQ(dpadaxis::atStart("right", true, "", none), Mode::Right);   // the daemon alone started again
    EXPECT_EQ(dpadaxis::atStart("", false, "left", Sticks{true, false}), Mode::Dpad);
    EXPECT_EQ(dpadaxis::atStart("", false, "nonsense", none), Mode::Dpad);
    EXPECT_TRUE(dpadaxis::resets(""));
    EXPECT_TRUE(dpadaxis::resets("1"));
    EXPECT_FALSE(dpadaxis::resets("0"));
}

TEST(DpadAxis, Sentences) {
    EXPECT_STREQ(dpadaxis::sentence(Mode::Dpad, false), "D-pad: Normal");
    EXPECT_STREQ(dpadaxis::sentence(Mode::Dpad, true), "D-pad: Left Stick (D-Pad to Analog)");
    EXPECT_STREQ(dpadaxis::sentence(Mode::Left, true), "D-pad: Left Stick");
}

// The sticks join after Invert and Global Sensitivity (a digital direction is always full) and before Axis Remap.
TEST(DpadAxis, InThePipeline) {
    padxform::Caps caps;
    caps.axes = {padxform::kAbsX, padxform::kAbsY, padxform::kAbsRX, padxform::kAbsRY, padxform::kAbsHat0X, padxform::kAbsHat0Y};
    padxform::Config c;
    c.invertLeft = true;
    padxform::Pipeline p;
    p.setConfig(c);
    padxform::Oriented o;
    o.x = -1;
    o.ry = 1;
    p.setOriented(o);
    padxform::State s = p.apply({}, 0, caps);
    EXPECT_EQ(s.axes[padxform::kAbsX], padxform::kNormMin);
    EXPECT_EQ(s.axes[padxform::kAbsRY], padxform::kNormMax);
    c.remapAxes[padxform::kAbsX] = padxform::kAbsRX;
    p.setConfig(c);
    s = p.apply({}, 10, caps);
    EXPECT_EQ(s.axes[padxform::kAbsRX], padxform::kNormMin);
    p.setOriented({});
    s = p.apply({}, 20, caps);
    for (const auto& a : s.axes) EXPECT_EQ(a.second, 0) << a.first;
}
