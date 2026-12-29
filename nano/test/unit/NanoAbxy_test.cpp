// NanoAbxy.h: Nano reading each pad's face buttons by its print (A confirms), from gammapad's source
// tag on Android and thimsy-padd's on Linux (docs/linux/controls.md 5.4). Driven through unswapWith
// with a fake pad check and a fake ABXY Swap, so no device and no property is needed: both builds run
// it (Android's host tests and the fork's).

#include <gtest/gtest.h>

#include <linux/input.h>

#include "NanoAbxy.h"

using namespace nanoabxy;

namespace {

// Every case its own key into the shared state table, cleared first.
int freshFd(int fd) {
    forget(fd);
    stateOf(fd).tag.store(0);
    return fd;
}

input_event key(int code, int value) {
    input_event ev = {};
    ev.type = EV_KEY;
    ev.code = (unsigned short)code;
    ev.value = value;
    return ev;
}

input_event tag(int value) {
    input_event ev = {};
    ev.type = EV_MSC;
    ev.code = MSC_SERIAL;
    ev.value = value;
    return ev;
}

// One event through unswapWith; returns the code it leaves.
int decode(int fd, input_event ev, bool pad, bool swap) {
    unswapWith(fd, ev, [pad](int) { return pad; }, [swap]() { return swap; });
    return ev.code;
}

}  // namespace

TEST(Abxy, TagAndSwapDecideTheCodeOnAPad) {
    // gammapad (and padd) give every pad's face buttons by position; Nano wants the bottom and right
    // ones by their print and the top and left ones at their gamepad.rst positions (BTN_NORTH top).
    struct Case {
        PadCodes codes;  // the device's family: gammapad's virtual pad is XInput, padd's Standard
        int tag;         // 0: no tag seen yet (taken as Nintendo)
        bool swap;
        int in, want;
    };
    const Case kCases[] = {
        // gammapad's virtual pad (Generic.kl: 307 is the left button, 308 the top).
        {PadCodes::XInput, 1, false, BTN_A, BTN_B},  // a Nintendo print: the bottom button is printed B
        {PadCodes::XInput, 1, false, BTN_X, BTN_WEST},   // its left button (printed Y) is BTN_WEST
        {PadCodes::XInput, 1, false, BTN_Y, BTN_NORTH},  // its top (printed X) BTN_NORTH, as before
        {PadCodes::XInput, 2, false, BTN_A, BTN_A},  // an Xbox print: bottom and right as given
        {PadCodes::XInput, 2, false, BTN_Y, BTN_NORTH},  // Y is the top: BTN_NORTH (OA-76 Q10)
        {PadCodes::XInput, 2, false, BTN_X, BTN_WEST},   // X is the left: BTN_WEST
        {PadCodes::XInput, 1, true, BTN_A, BTN_A},   // ABXY Swap undoes the Nintendo flip
        {PadCodes::XInput, 2, true, BTN_A, BTN_B},   // and flips an Xbox print
        {PadCodes::XInput, 2, true, BTN_X, BTN_NORTH},   // the top, sent at the left by the swap
        {PadCodes::XInput, 0, false, BTN_B, BTN_A},  // no tag yet: Nintendo
        // padd's Thimsy Gamepad and a gamepad.rst pad's mirror (Standard): top BTN_NORTH, left BTN_WEST.
        {PadCodes::Standard, 1, false, BTN_EAST, BTN_SOUTH},   // the ARC's printed A (right): A
        {PadCodes::Standard, 1, false, BTN_NORTH, BTN_NORTH},  // its printed X (top): the top
        {PadCodes::Standard, 1, false, BTN_WEST, BTN_WEST},    // its printed Y (left): the left
        {PadCodes::Standard, 1, true, BTN_WEST, BTN_NORTH},    // Swap on: the top, sent at the left
        {PadCodes::Standard, 2, false, BTN_WEST, BTN_WEST},    // a DualSense's Square: the left
        {PadCodes::Standard, 2, true, BTN_SOUTH, BTN_EAST},
    };
    int fd = 900;
    for (const Case& c : kCases) {
        SCOPED_TRACE(testing::Message() << "codes " << (int)c.codes << " tag " << c.tag << " swap " << c.swap
                                        << " code " << c.in);
        freshFd(++fd);
        setCodes(fd, c.codes);
        if (c.tag) decode(fd, tag(c.tag), true, c.swap);
        EXPECT_EQ(decode(fd, key(c.in, 1), true, c.swap), c.want);
        EXPECT_EQ(decode(fd, key(c.in, 0), true, c.swap), c.want);  // the release, the same
    }
}

TEST(Abxy, EveryFamilyReadsTheTopAndLeftButtonsAtTheirPositions) {
    // OA-76 Q10: the same physical button gives Nano the same code on every pad, tagged or raw.
    struct Case {
        PadCodes codes;
        int top, left;  // what the driver sends for them
    };
    const Case kCases[] = {
        {PadCodes::Standard, 307, 308},      // hid-playstation, hid-nintendo, hid-sony, Thimsy Gamepad
        {PadCodes::XInput, 308, 307},        // xpad, the Xbox pads over Bluetooth
        {PadCodes::XboxBtLegacy, 307, 306},  // 045e:02e0's first Bluetooth firmware
    };
    int fd = 960;
    for (const Case& c : kCases) {
        SCOPED_TRACE(testing::Message() << "codes " << (int)c.codes);
        for (bool pad : {true, false}) {  // padd's mirror (tag 2), or a raw node (Android, gammapad off)
            freshFd(++fd);
            setCodes(fd, c.codes);
            if (pad) decode(fd, tag(2), true, false);
            EXPECT_EQ(decode(fd, key(c.top, 1), pad, false), BTN_NORTH);
            EXPECT_EQ(decode(fd, key(c.top, 0), pad, false), BTN_NORTH);
            EXPECT_EQ(decode(fd, key(c.left, 1), pad, false), BTN_WEST);
            EXPECT_EQ(decode(fd, key(c.left, 0), pad, false), BTN_WEST);
            EXPECT_EQ(modelCode(fd, BTN_WEST), BTN_WEST);  // the built-in pad's left (printed Y)
        }
    }
    // The legacy pad's LB (308) is BTN_TL, not a face button; its Xbox button (KEY_MENU) is BTN_MODE.
    const int legacy = freshFd(970);
    setCodes(legacy, PadCodes::XboxBtLegacy);
    EXPECT_EQ(decode(legacy, key(308, 1), false, false), BTN_TL);
    EXPECT_EQ(decode(legacy, key(KEY_MENU, 1), false, false), BTN_MODE);
    // An Xbox pad's KEY_BACK (some Bluetooth firmware's View) is left as sent: it means Back in menus.
    const int ble = freshFd(971);
    setCodes(ble, PadCodes::XInput);
    EXPECT_EQ(decode(ble, key(KEY_BACK, 1), false, false), KEY_BACK);
    // A device with no family set reads as Standard: unchanged (a keyboard, the Cube's raw built-in pad).
    const int raw = freshFd(972);
    EXPECT_EQ(decode(raw, key(BTN_X, 1), false, false), BTN_X);
    // forget() drops the family with the held buttons: a new device on the same fd is read again.
    setCodes(raw, PadCodes::XInput);
    forget(raw);
    EXPECT_EQ(storedCodes(raw), PadCodes::Standard);
}

// The action editor's capture stores gammapad's code space (NanoPadRemap.h: 307 the left button, 308
// the top), which thimsy-padd reads its rules in (ButtonActions::ruleCode).
TEST(Abxy, ACapturedKeyIsStoredInGammapadsCodeSpace) {
    const auto pad = [](int) { return true; };
    const auto notPad = [](int) { return false; };
    // gammapad's virtual pad sends that space itself: every code is stored as read (Android).
    const int virt = freshFd(980);
    setCodes(virt, PadCodes::XInput);
    for (int code = 0; code <= KEY_MAX; ++code) {
        ASSERT_EQ(ruleCodeWith(virt, code, pad, storedCodes), code) << code;
    }
    // Thimsy Gamepad sends gamepad.rst codes: its left button (BTN_WEST, 308) is the space's 307 ("X
    // (West)" in the editor's list), its top (BTN_NORTH, 307) the space's 308; nothing else moves.
    const int thimsy = freshFd(981);
    setCodes(thimsy, PadCodes::Standard);
    EXPECT_EQ(ruleCodeWith(thimsy, BTN_WEST, pad, storedCodes), 307);
    EXPECT_EQ(ruleCodeWith(thimsy, BTN_NORTH, pad, storedCodes), 308);
    for (int code = 0; code <= KEY_MAX; ++code) {
        if (code == BTN_WEST || code == BTN_NORTH) continue;
        ASSERT_EQ(ruleCodeWith(thimsy, code, pad, storedCodes), code) << code;
    }
    // padd's mirror of an xpad pad keeps the pad's family: as the virtual pad. The first Xbox
    // Bluetooth firmware's codes go to their positions (its X is 306, its Y 307, its LB 308).
    const int legacy = freshFd(982);
    setCodes(legacy, PadCodes::XboxBtLegacy);
    EXPECT_EQ(ruleCodeWith(legacy, 306, pad, storedCodes), 307);
    EXPECT_EQ(ruleCodeWith(legacy, 307, pad, storedCodes), 308);
    EXPECT_EQ(ruleCodeWith(legacy, 308, pad, storedCodes), BTN_TL);
    // A device that is no pad of gammapad's or padd's (a keyboard, a raw node with gammapad off on
    // Android) is stored as read, whatever its family.
    EXPECT_EQ(ruleCodeWith(thimsy, BTN_WEST, notPad, storedCodes), BTN_WEST);
    EXPECT_EQ(ruleCodeWith(legacy, 306, notPad, storedCodes), 306);
    EXPECT_EQ(ruleCodeWith(-1, BTN_WEST, pad, storedCodes), BTN_WEST);
    // The menu feed's keys are gamepad.rst codes already.
    EXPECT_EQ(nanoabxy::ruleFromStandard(BTN_WEST), 307);
    EXPECT_EQ(nanoabxy::ruleFromStandard(BTN_NORTH), 308);
    EXPECT_EQ(nanoabxy::ruleFromStandard(BTN_SOUTH), BTN_SOUTH);
}

TEST(Abxy, AReleaseTakesItsPressesCode) {
    const int fd = freshFd(940);
    decode(fd, tag(1), true, false);
    EXPECT_EQ(decode(fd, key(BTN_A, 1), true, false), BTN_B);
    // ABXY Swap turned on and another pad's tag in between: the release is still the press's.
    decode(fd, tag(2), true, true);
    EXPECT_EQ(decode(fd, key(BTN_A, 0), true, true), BTN_B);
    // The next press follows the new state.
    EXPECT_EQ(decode(fd, key(BTN_A, 1), true, true), BTN_B);
    EXPECT_EQ(decode(fd, key(BTN_A, 0), true, false), BTN_B);
    EXPECT_EQ(decode(fd, key(BTN_A, 1), true, false), BTN_A);
}

TEST(Abxy, ADeviceThatIsNoPadPassesUntouched) {
    const int fd = freshFd(941);
    decode(fd, tag(1), false, false);  // not a pad: its tag is not taken
    EXPECT_EQ(stateOf(fd).tag.load(), 0);
    EXPECT_EQ(decode(fd, key(BTN_A, 1), false, true), BTN_A);
    EXPECT_EQ(decode(fd, key(BTN_A, 0), false, true), BTN_A);
    EXPECT_EQ(modelCode(fd, BTN_A), BTN_A);
    EXPECT_EQ(gameCode(fd, BTN_A), BTN_A);
}

TEST(Abxy, OtherKeysAndNoDescriptor) {
    const int fd = freshFd(942);
    decode(fd, tag(1), true, false);
    EXPECT_EQ(decode(fd, key(BTN_TL, 1), true, false), BTN_TL);
    EXPECT_EQ(decode(fd, key(BTN_START, 1), true, true), BTN_START);
    input_event ev = key(BTN_A, 1);
    unswapWith(-1, ev, [](int) { return true; }, []() { return true; });
    EXPECT_EQ(ev.code, BTN_A);
    EXPECT_FALSE(isGammapadPad(-1));
}

TEST(Abxy, ModelAndGameCodes) {
    // An Xbox print's bottom button arrives as BTN_A and sits where the built-in pad's BTN_B does.
    const int fd = freshFd(943);
    decode(fd, tag(2), true, false);
    const int code = decode(fd, key(BTN_A, 1), true, false);
    EXPECT_EQ(code, BTN_A);
    EXPECT_EQ(modelCode(fd, code), BTN_B);
    EXPECT_EQ(gameCode(fd, code), BTN_B);
    decode(fd, key(BTN_A, 0), true, false);
    // With ABXY Swap the game gets the position swapped.
    const int code2 = decode(fd, key(BTN_A, 1), true, true);
    EXPECT_EQ(code2, BTN_B);
    EXPECT_EQ(modelCode(fd, code2), BTN_A);
    EXPECT_EQ(gameCode(fd, code2), BTN_B);
    decode(fd, key(BTN_A, 0), true, true);
    // An Xbox print's top button (Y) is BTN_NORTH already, where the built-in pad's top (printed X)
    // is: the model leaves the top and left alone; the game gets it swapped with ABXY Swap.
    const int top = decode(fd, key(BTN_NORTH, 1), true, false);
    EXPECT_EQ(top, BTN_NORTH);
    EXPECT_EQ(modelCode(fd, top), BTN_NORTH);
    EXPECT_EQ(gameCode(fd, top), BTN_NORTH);
    decode(fd, key(BTN_NORTH, 0), true, false);
    const int top2 = decode(fd, key(BTN_WEST, 1), true, true);  // the top, sent at the left by the swap
    EXPECT_EQ(top2, BTN_NORTH);
    EXPECT_EQ(gameCode(fd, top2), BTN_WEST);
}

TEST(Abxy, EachTapKeyKeepsItsOwnState) {
    // Linux's tap: one key per player, so two pads' tags and held buttons never mix.
    const int p1 = freshFd(tapKey(1)), p2 = freshFd(tapKey(2));
    EXPECT_NE(p1, p2);
    input_event t1 = tag(1), t2 = tag(2);
    unswapTagged(p1, t1);
    unswapTagged(p2, t2);
    EXPECT_EQ(stateOf(p1).tag.load(), 1);
    EXPECT_EQ(stateOf(p2).tag.load(), 2);
    // Swap from the property: unset on the host, off.
    input_event a1 = key(BTN_A, 1), a2 = key(BTN_A, 1);
    unswapTagged(p1, a1);
    unswapTagged(p2, a2);
    EXPECT_EQ(a1.code, BTN_B);
    EXPECT_EQ(a2.code, BTN_A);
    input_event r1 = key(BTN_A, 0);
    unswapTagged(p1, r1);
    EXPECT_EQ(r1.code, BTN_B);
    EXPECT_EQ(tapKey(1), kTapKeyBase - 1);
    EXPECT_EQ(tapKey(0), kTapKeyBase - 63);   // out of range: the last key
    EXPECT_EQ(tapKey(64), kTapKeyBase - 63);
}

// Whose pad a device is (padmerge56 sections 6.1 and 8.2): gammapad's player devices, and Linux's
// thimsy-padd's, by their phys.
TEST(Abxy, PlayerByPhys) {
    EXPECT_EQ(slotFromPhys("gammapad-virtual:p1"), 1);
    EXPECT_EQ(slotFromPhys("gammapad-virtual:p16"), 16);
    for (const char* none : {"gammapad-virtual", "gammapad-virtual:p0", "gammapad-virtual:p17", "gammapad-virtual:p01",
                             "gammapad-virtual:p2x", "thimsy-padd/p0", "thimsy-padd/p17", "thimsy-padd/p01",
                             "thimsy-padd/p2/usb-1/input0", "thimsy-padd/keys", "thimsy-padd/mouse", "thimsy-padd/",
                             "usb-1/thimsy-padd/p2", ""})
        EXPECT_EQ(slotFromPhys(none), 0) << none;
    EXPECT_EQ(slotFromPhys(nullptr), 0);
    EXPECT_EQ(slotFromPhys("thimsy-padd/p1"), 1);
    EXPECT_EQ(slotFromPhys("thimsy-padd/p16"), 16);
    EXPECT_TRUE(isGammapadPadPhys("gammapad-virtual"));
    EXPECT_TRUE(isGammapadPadPhys("gammapad-virtual:p3"));
    EXPECT_FALSE(isGammapadPadPhys("gammapad-virtual:p17"));
    EXPECT_EQ(classifyPlayer("gammapad-virtual:p2", true, true), 2);
    EXPECT_EQ(classifyPlayer("thimsy-padd/p1", true, true), 1);
    EXPECT_EQ(classifyPlayer("thimsy-padd/p2", true, true), 2);
    // padd's keys and mouse are no controller, whatever they declare: they always reach the menus.
    EXPECT_EQ(classifyPlayer("thimsy-padd/keys", true, true), 0);
    EXPECT_EQ(classifyPlayer("thimsy-padd/mouse", false, false), 0);
    EXPECT_EQ(classifyPlayer("gammapad-triggers", true, true), 0);
    EXPECT_EQ(classifyPlayer("usb-1/input0", true, true), -1);
    EXPECT_FALSE(menuEventAllowed(classifyPlayer("thimsy-padd/p2", true, true), true));
    EXPECT_TRUE(menuEventAllowed(classifyPlayer("thimsy-padd/p1", true, true), true));
    EXPECT_EQ(classifyPlayer("gpio-keys/input0", false, true), 0);
    EXPECT_TRUE(menuEventAllowed(1, true));
    EXPECT_FALSE(menuEventAllowed(2, true));
    EXPECT_FALSE(menuEventAllowed(-1, true));
    EXPECT_TRUE(menuEventAllowed(-1, false));   // no slot device (Controller Enable off): every pad
}

// Which devices' ABS_X and ABS_Y move the menus (isStickFd's rule), as each one's bits give it.
TEST(Abxy, OnlyAPadsAxesAreAStick) {
    // A USB or built-in pad read directly: ABS_X and BTN_SOUTH.
    EXPECT_TRUE(isRawStick(classifyPlayer("usb-1/input0", true, true), false, false, false));
    // The touchscreen: ABS_X, BTN_TOUCH, INPUT_PROP_DIRECT, no pad button.
    EXPECT_FALSE(isRawStick(classifyPlayer("goodix-ts/input0", true, false), true, true, false));
    // A touchscreen driver that also sends keys of a pad.
    EXPECT_FALSE(isRawStick(classifyPlayer("input/ts", true, true), true, false, false));
    // QEMU's USB tablet, a drawing tablet: an absolute pointer with mouse or pen buttons.
    EXPECT_FALSE(isRawStick(classifyPlayer("usb-2/input0", true, false), false, false, false));
    // A DualSense's motion sensors: axes alone, INPUT_PROP_ACCELEROMETER.
    EXPECT_FALSE(isRawStick(classifyPlayer("usb-1/input3", true, false), false, false, true));
    EXPECT_FALSE(isRawStick(classifyPlayer("usb-1/input3", true, true), false, false, true));
}
