// D-pad Acts As's shared rules (NanoDpadAxis.h, CU-DPAD-AXIS): which modes a device has, the hotkeys, the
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
}

// BTN_SOUTH, EAST, NORTH, WEST: by their codes on a diamond, and on the RG ARC, where they are printed B, A, X, Y,
// B is right, A down, X left and Y up.
TEST(DpadAxis, WhereEachFaceButtonLies) {
    using dpadaxis::Faces;
    const struct { Faces faces; int code, x, y; } all[] = {
        {Faces::Diamond, 0x130, 0, 1}, {Faces::Diamond, 0x131, 1, 0}, {Faces::Diamond, 0x133, 0, -1}, {Faces::Diamond, 0x134, -1, 0},
        {Faces::Saturn, 0x130, 1, 0}, {Faces::Saturn, 0x131, 0, 1}, {Faces::Saturn, 0x133, -1, 0}, {Faces::Saturn, 0x134, 0, -1}};
    for (const auto& c : all) {
        int x = 9, y = 9;
        EXPECT_TRUE(dpadaxis::faceDirection(c.code, c.faces, &x, &y));
        EXPECT_EQ(x, c.x) << c.code;
        EXPECT_EQ(y, c.y) << c.code;
        EXPECT_EQ(dpadaxis::faceAt(c.faces, c.y != 0, c.x + c.y), c.code);
    }
    int x, y;
    EXPECT_FALSE(dpadaxis::faceDirection(0x136, Faces::Diamond, &x, &y));
    EXPECT_FALSE(dpadaxis::faceDirection(0x132, Faces::Saturn, &x, &y));   // C is no part of the four
    EXPECT_EQ(dpadaxis::facesOf("saturn"), Faces::Saturn);
    EXPECT_EQ(dpadaxis::facesOf("nintendo"), Faces::Diamond);
    EXPECT_EQ(dpadaxis::facesOf(""), Faces::Diamond);
}

TEST(DpadAxis, AModeWithoutADpadOrButtonsBlocksMenus) {
    EXPECT_FALSE(dpadaxis::blocksMenus(Mode::Dpad));
    EXPECT_FALSE(dpadaxis::blocksMenus(Mode::Left));
    EXPECT_TRUE(dpadaxis::blocksMenus(Mode::Right));
    EXPECT_TRUE(dpadaxis::blocksMenus(Mode::Both));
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
