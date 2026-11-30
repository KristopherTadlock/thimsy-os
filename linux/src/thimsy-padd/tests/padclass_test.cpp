// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Which nodes padd takes as external pads (core/PadClass.h), the face-button source tags, mirror
// phys, and player numbering (core/Players.h): docs/linux/controls.md 4.1, 4.7 and 5.4.
#include "core/PadClass.h"

#include <linux/input.h>

#include <string>
#include <vector>

#include "core/Players.h"
#include "gtest/gtest.h"
#include "padd_test_util.h"

using namespace padd;

namespace {

// An Xbox 360 pad as xpad reports it.
NodeClassInput xpad() {
    NodeClassInput n;
    n.name = "Microsoft X-Box 360 pad";
    n.bus = BUS_USB;
    n.ev = {EV_SYN, EV_KEY, EV_ABS, EV_FF};
    n.keys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_SELECT, BTN_START, BTN_MODE};
    n.abs = {ABS_X, ABS_Y, ABS_Z, ABS_RX, ABS_RY, ABS_RZ, ABS_HAT0X, ABS_HAT0Y};
    return n;
}

}  // namespace

TEST(PadClass, AGamepadIsTaken) {
    Classified c = classifyNode(xpad(), {});
    EXPECT_EQ(c.cls, NodeClass::External);
    EXPECT_EQ(c.why, "");
}

TEST(PadClass, AHatAloneIsEnough) {
    NodeClassInput n = xpad();
    n.abs = {ABS_HAT0X, ABS_HAT0Y};
    EXPECT_EQ(classifyNode(n, {}).cls, NodeClass::External);
}

TEST(PadClass, VirtualDevicesAreNeverTaken) {
    NodeClassInput n = xpad();
    n.isVirtual = true;  // a port's uinput pad, or padd's own mirror
    Classified c = classifyNode(n, {});
    EXPECT_EQ(c.cls, NodeClass::Ignore);
    EXPECT_EQ(c.why, "a virtual device (uinput: padd's own, a port's)");
    n = xpad();
    n.bus = BUS_VIRTUAL;
    EXPECT_EQ(classifyNode(n, {}).cls, NodeClass::Ignore);
    // Devices to Capture does not take a virtual device either.
    n.isVirtual = true;
    EXPECT_EQ(classifyNode(n, {n.name}).cls, NodeClass::Ignore);
}

TEST(PadClass, UinputPathsAreVirtualAndUhidPathsAreNot) {
    // uinput: padd's mirrors, Thimsy Keys, a port's pad.
    EXPECT_TRUE(isUinputPath("/sys/devices/virtual/input/input31/event13"));
    // uhid: a Bluetooth LE pad through BlueZ (the Xbox Wireless Controller, 8BitDo BLE modes).
    EXPECT_FALSE(isUinputPath("/sys/devices/virtual/misc/uhid/0005:045E:0B13.0001/input/input20/event11"));
    // A USB pad and a classic Bluetooth one.
    EXPECT_FALSE(isUinputPath("/sys/devices/platform/usbhost/fcc00000.dwc3/xhci-hcd.0.auto/usb1/1-1/1-1:1.0/"
                              "input/input7/event7"));
    EXPECT_FALSE(isUinputPath("/sys/devices/platform/fe650000.serial/serial1/serial1-0/bluetooth/hci0/"
                              "hci0:11/0005:054C:09CC.0002/input/input9/event9"));
    EXPECT_FALSE(isUinputPath(""));
}

TEST(PadClass, ABluetoothLePadIsTaken) {
    NodeClassInput n = xpad();
    n.name = "Xbox Wireless Controller";
    n.bus = BUS_BLUETOOTH;
    n.phys = "a0:b1:c2:d3:e4:f5";
    n.isVirtual = isUinputPath("/sys/devices/virtual/misc/uhid/0005:045E:0B13.0001/input/input20/event11");
    EXPECT_EQ(classifyNode(n, {}).cls, NodeClass::External);
    n.isVirtual = isUinputPath("/sys/devices/virtual/input/input31/event13");
    EXPECT_EQ(classifyNode(n, {}).cls, NodeClass::Ignore);
}

TEST(PadClass, PaddsOwnMirrorIsKnownByItsPhys) {
    // A mirror keeps its pad's bus, so if the path test could not tell (realpath failed), the phys
    // still keeps padd from taking its own mirror.
    NodeClassInput n = xpad();
    n.phys = mirrorPhys(2, "usb-xhci-hcd.0.auto-1/input0");
    Classified c = classifyNode(n, {});
    EXPECT_EQ(c.cls, NodeClass::Ignore);
    EXPECT_EQ(c.why, "padd's own mirror (its phys starts with thimsy-padd/)");
    n.phys = mirrorPhys(Players::kBuiltIn, "");  // Thimsy Gamepad
    EXPECT_EQ(classifyNode(n, {}).cls, NodeClass::Ignore);
    EXPECT_EQ(classifyNode(n, {n.name}).cls, NodeClass::Ignore);  // nor by Devices to Capture
    n.phys = "usb-xhci-hcd.0.auto-1/input0/thimsy-padd/";  // only a prefix counts
    EXPECT_EQ(classifyNode(n, {}).cls, NodeClass::External);
    n.phys = "thimsy-pad";
    EXPECT_EQ(classifyNode(n, {}).cls, NodeClass::External);
}

TEST(PadClass, SensorsAndPointersAreLeftAlone) {
    NodeClassInput motion = xpad();
    motion.name = "Sony Interactive Entertainment Wireless Controller Motion Sensors";
    motion.props = {INPUT_PROP_ACCELEROMETER};
    EXPECT_EQ(classifyNode(motion, {}).why, "a motion sensor");
    NodeClassInput touchpad = xpad();
    touchpad.props = {INPUT_PROP_POINTER, INPUT_PROP_BUTTONPAD};
    EXPECT_EQ(classifyNode(touchpad, {}).why, "a pointer or touchpad");
    EXPECT_EQ(classifyNode(touchpad, {touchpad.name}).cls, NodeClass::Ignore);
}

TEST(PadClass, KeyboardsAndJoysticksWithoutAGamepadButton) {
    NodeClassInput kbd;
    kbd.name = "USB Keyboard";
    kbd.bus = BUS_USB;
    kbd.ev = {EV_SYN, EV_KEY, EV_MSC, EV_LED, EV_REP};
    kbd.keys = {KEY_A, KEY_ENTER, KEY_ESC};
    EXPECT_EQ(classifyNode(kbd, {}).why, "not a gamepad (no BTN_GAMEPAD)");
    NodeClassInput stick = xpad();
    stick.keys = {BTN_TRIGGER, BTN_THUMB, BTN_THUMB2};  // an old HID joystick (question Q4)
    EXPECT_EQ(classifyNode(stick, {}).cls, NodeClass::Ignore);
    NodeClassInput keysOnly = xpad();
    keysOnly.abs.clear();
    keysOnly.ev.erase(EV_ABS);
    EXPECT_EQ(classifyNode(keysOnly, {}).why, "not a gamepad (no stick or hat)");
}

TEST(PadClass, DevicesToCaptureTakesANamedNode) {
    NodeClassInput stick = xpad();
    stick.name = "Generic USB Joystick";
    stick.keys = {BTN_TRIGGER, BTN_THUMB};
    EXPECT_EQ(classifyNode(stick, parseDeviceList("Other; Generic USB Joystick ;")).cls, NodeClass::External);
}

TEST(PadClass, DeviceList) {
    EXPECT_EQ(parseDeviceList(""), std::vector<std::string>{});
    EXPECT_EQ(parseDeviceList(" a ;b;;  ; c d "), (std::vector<std::string>{"a", "b", "c d"}));
}

TEST(PadClass, SysfsBitmaps) {
    EXPECT_EQ(parseSysfsBitmap("0\n", 64), std::set<uint16_t>{});
    EXPECT_EQ(parseSysfsBitmap("b\n", 64), (std::set<uint16_t>{0, 1, 3}));  // EV_SYN EV_KEY EV_ABS
    // BTN_SOUTH (0x130) is bit 48 of the fifth 64-bit word from the right.
    EXPECT_EQ(parseSysfsBitmap("1000000000000 0 0 0 0", 64), std::set<uint16_t>{BTN_SOUTH});
    // On a 32-bit kernel the same bit is bit 16 of the tenth word.
    EXPECT_EQ(parseSysfsBitmap("10000 0 0 0 0 0 0 0 0 0", 32), std::set<uint16_t>{BTN_SOUTH});
    EXPECT_EQ(parseSysfsBitmap("3 30000", 64), (std::set<uint16_t>{16, 17, 64, 65}));
    EXPECT_EQ(parseSysfsBitmap("zz", 64), std::set<uint16_t>{});
    EXPECT_EQ(parseSysfsBitmap("12345678901234567", 64), std::set<uint16_t>{});  // wider than a word
}

TEST(PadClass, FaceTags) {
    PadSpec s;
    EXPECT_EQ(faceTagFor(s), kTagXbox);  // none given
    s.faceLayout = "xbox";
    EXPECT_EQ(faceTagFor(s), kTagXbox);
    s.faceLayout = "nintendo";
    EXPECT_EQ(faceTagFor(s), kTagNintendo);
    s.faceLayout = "saturn";  // the ARC
    EXPECT_EQ(faceTagFor(s), kTagNintendo);
    NodeInfo n;
    n.vendor = 0x045e;
    EXPECT_EQ(faceTagForExternal(n), kTagXbox);
    n.vendor = 0x057e;  // a Switch Pro
    EXPECT_EQ(faceTagForExternal(n), kTagNintendo);
}

TEST(PadClass, MirrorPhys) {
    EXPECT_EQ(mirrorPhys(1, ""), "thimsy-padd/p1");
    EXPECT_EQ(mirrorPhys(3, "usb-xhci-hcd.0.auto-1/input0"), "thimsy-padd/p3/usb-xhci-hcd.0.auto-1/input0");
    std::string longPhys(100, 'x');
    std::string p = mirrorPhys(2, longPhys);
    EXPECT_EQ(p.size(), 63u);
    EXPECT_EQ(p.compare(0, 15, "thimsy-padd/p2/"), 0);
}

TEST(Players, BuiltInIsOneAndExternalPadsTakeTheLowestFree) {
    Players p;
    EXPECT_TRUE(p.taken(Players::kBuiltIn));
    EXPECT_EQ(p.take(), 2);
    EXPECT_EQ(p.take(), 3);
    EXPECT_EQ(p.take(), 4);
    p.give(3);
    EXPECT_FALSE(p.taken(3));
    EXPECT_EQ(p.take(), 3);  // the lowest free number, as Android's InputReader gives
    p.give(Players::kBuiltIn);
    EXPECT_TRUE(p.taken(Players::kBuiltIn));  // the built-in pad keeps 1
    EXPECT_EQ(p.all(), (std::set<int>{1, 2, 3, 4}));
}

TEST(Players, Value) {
    EXPECT_EQ(playerValue("event12", 0x045e, 0x028e, "Microsoft X-Box 360 pad"),
              "event12 045e:028e Microsoft X-Box 360 pad");
    EXPECT_EQ(playerValue("", 0x5448, 1, "Thimsy Gamepad"), "- 5448:0001 Thimsy Gamepad");
    EXPECT_EQ(playerValue("event1", 1, 2, std::string(200, 'n')).size(), 91u);
}
