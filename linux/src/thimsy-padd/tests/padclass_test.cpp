// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Which nodes padd takes as external pads (core/PadClass.h), held to the table gammapad shares
// (nano/test/fixtures/padclass/nodes.json), the face-button source tags, mirror phys, and player
// numbering (core/Players.h): docs/linux/controls.md 4.1, 4.7 and 5.4.
#include "core/PadClass.h"

#include <linux/input.h>

#include <stdlib.h>

#include <set>
#include <string>
#include <vector>

#include "core/InputCodes.h"
#include "core/Players.h"
#include "gtest/gtest.h"
#include "padd_test_util.h"
#include "thimsy/atomic_file.h"
#include "thimsy/json.h"

using namespace padd;

namespace {

using thimsy::json::Value;

// nano/test/fixtures (THIMSY_NANO_FIXTURES, set by the Makefile and CTest).
std::string fixturesDir() {
    const char* d = getenv("THIMSY_NANO_FIXTURES");
    return d && *d ? d : padd_test::tracesDir() + "/../../../../../nano/test/fixtures";
}

std::set<uint16_t> codes(const Value& names, bool abs, bool* ok) {
    std::set<uint16_t> out;
    for (const Value& n : names.elements()) {
        const int c = abs ? absCodeByName(n.asString()) : keyCodeByName(n.asString());
        if (c < 0) *ok = false;
        else out.insert(static_cast<uint16_t>(c));
    }
    return out;
}

std::set<uint16_t> props(const Value& names, bool* ok) {
    std::set<uint16_t> out;
    for (const Value& n : names.elements()) {
        const std::string& s = n.asString();
        if (s == "INPUT_PROP_POINTER") out.insert(INPUT_PROP_POINTER);
        else if (s == "INPUT_PROP_BUTTONPAD") out.insert(INPUT_PROP_BUTTONPAD);
        else if (s == "INPUT_PROP_ACCELEROMETER") out.insert(INPUT_PROP_ACCELEROMETER);
        else *ok = false;
    }
    return out;
}

const char* reasonName(IgnoreReason r) {
    switch (r) {
        case IgnoreReason::None: return "";
        case IgnoreReason::Virtual: return "virtual";
        case IgnoreReason::OwnMirror: return "own_mirror";
        case IgnoreReason::Sensor: return "sensor";
        case IgnoreReason::Pointer: return "pointer";
        case IgnoreReason::NoGamepadButton: return "no_gamepad_button";
        case IgnoreReason::NoStickOrHat: return "no_stick_or_hat";
    }
    return "?";
}

}  // namespace

// The shared table (nano/test/fixtures/padclass/nodes.json): the same pads taken on both builds.
TEST(PadClass, TheSharedNodeTable) {
    std::string text, err;
    ASSERT_TRUE(thimsy::readFile(fixturesDir() + "/padclass/nodes.json", &text)) << fixturesDir();
    Value doc;
    ASSERT_TRUE(thimsy::json::parse(text, &doc, &err)) << err;
    int run = 0;
    for (const Value& c : doc["nodes"].elements()) {
        SCOPED_TRACE(c["name"].asString());
        const Value& j = c["node"];
        bool ok = true;
        NodeClassInput n;
        n.name = j["name"].asString();
        n.phys = j["phys"].asString();
        n.bus = static_cast<int>(j["bus"].asInt());
        n.isVirtual = isUinputPath(j["path"].asString());
        n.keys = codes(j["keys"], false, &ok);
        n.abs = codes(j["abs"], true, &ok);
        n.props = props(j["props"], &ok);
        if (!n.keys.empty()) n.ev.insert(EV_KEY);
        if (!n.abs.empty()) n.ev.insert(EV_ABS);
        std::vector<std::string> capture;
        for (const Value& v : j["capture"].elements()) capture.push_back(v.asString());
        ASSERT_TRUE(ok) << "a name the table uses is unknown here";
        const Classified got = classifyNode(n, capture);
        EXPECT_EQ(got.cls == NodeClass::External ? std::string("external") : std::string("ignore"),
                  c["want"].asString());
        EXPECT_EQ(std::string(reasonName(got.reason)), c["reason"].asString(""));
        ++run;
    }
    EXPECT_GE(run, 15);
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

TEST(PadClass, AVirtualDeviceIsNoSourceOnceThePadStands) {
    NodeClassInput real, made;
    made.isVirtual = true;
    EXPECT_TRUE(mayBeSource(real, false));
    EXPECT_TRUE(mayBeSource(real, true));   // the built-in pad's driver bound again
    EXPECT_TRUE(mayBeSource(made, false));   // at boot: a driver that gives its device no parent
    EXPECT_FALSE(mayBeSource(made, true));   // later it is a port's, whatever its name says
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
    // Every external pad is 2, a Switch Pro too, as gammapad tags every pad but its built-in one
    // (controls.md question Q5).
    NodeInfo n;
    n.vendor = 0x045e;
    EXPECT_EQ(faceTagForExternal(n), kTagXbox);
    n.vendor = 0x057e;
    EXPECT_EQ(faceTagForExternal(n), kTagXbox);
}

TEST(PadClass, MirrorPhys) {
    EXPECT_EQ(mirrorPhys(1, ""), "thimsy-padd/p1");
    EXPECT_EQ(mirrorPhys(3, "usb-xhci-hcd.0.auto-1/input0"), "thimsy-padd/p3/usb-xhci-hcd.0.auto-1/input0");
    std::string longPhys(100, 'x');
    std::string p = mirrorPhys(2, longPhys);
    EXPECT_EQ(p.size(), 63u);
    EXPECT_EQ(p.compare(0, 15, "thimsy-padd/p2/"), 0);
}

// Who has which number is nano/NanoPadMerge.h's PlayerPlan, which shared_cases_test holds the Router to
// with nano/test/fixtures/players/cases.json.
TEST(Players, BuiltInIsOne) { EXPECT_EQ(Players::kBuiltIn, 1); }

TEST(Players, Value) {
    EXPECT_EQ(playerValue("event12", 0x045e, 0x028e, "Microsoft X-Box 360 pad"),
              "event12 045e:028e Microsoft X-Box 360 pad");
    EXPECT_EQ(playerValue("", 0x5448, 1, "Thimsy Gamepad"), "- 5448:0001 Thimsy Gamepad");
    EXPECT_EQ(playerValue("event1", 1, 2, std::string(200, 'n')).size(), 91u);
}

// OA-76 Q10: each node's code family (nano/NanoPadStandard.h's padCodesFor; the drivers and their
// sources are nano/test/fixtures/padcodes/drivers.json, which shared_cases_test runs).
TEST(PadClass, CodeFamilies) {
    using android::bmap::PadCodes;
    auto node = [](int vendor, int product, const char* driver, const char* phys = "") {
        NodeInfo n;
        n.vendor = vendor;
        n.product = product;
        n.driver = driver;
        n.phys = phys;
        return n;
    };
    EXPECT_EQ(padCodesOf(node(0x045e, 0x028e, "xpad")), PadCodes::XInput);         // Xbox 360 over USB
    EXPECT_EQ(padCodesOf(node(0x2dc8, 0x3106, "xpad")), PadCodes::XInput);         // a third-party XInput pad
    EXPECT_EQ(padCodesOf(node(0x045e, 0x0b13, "microsoft")), PadCodes::XInput);    // Xbox over Bluetooth
    EXPECT_EQ(padCodesOf(node(0x045e, 0x0b20, "hid-generic")), PadCodes::XInput);  // the same, BLE through uhid
    EXPECT_EQ(padCodesOf(node(0x045e, 0x02e0, "hid-generic")), PadCodes::XboxBtLegacy);
    EXPECT_EQ(padCodesOf(node(0x054c, 0x0ce6, "playstation")), PadCodes::Standard);
    EXPECT_EQ(padCodesOf(node(0x057e, 0x2009, "nintendo")), PadCodes::Standard);
    EXPECT_EQ(padCodesOf(node(0x054c, 0x0268, "sony")), PadCodes::Standard);
    EXPECT_EQ(padCodesOf(node(0x2dc8, 0x6006, "")), PadCodes::Standard);  // unknown: gamepad.rst
    // A padd device's phys says its family whatever its ids (a mirror keeps its pad's).
    EXPECT_EQ(padCodesOf(node(0x054c, 0x0ce6, "", "thimsy-padd/p2/x/usb-1/input0")), PadCodes::XInput);
    EXPECT_EQ(padCodesOf(node(0x045e, 0x028e, "", "thimsy-padd/p3/usb-1/input0")), PadCodes::Standard);
    // The token goes after the player number; gamepad.rst's family carries none.
    EXPECT_EQ(mirrorPhys(2, "usb-1/input0", PadCodes::XInput), "thimsy-padd/p2/x/usb-1/input0");
    EXPECT_EQ(mirrorPhys(4, "a0:b1:c2:d3:e4:f6", PadCodes::XboxBtLegacy), "thimsy-padd/p4/l/a0:b1:c2:d3:e4:f6");
    EXPECT_EQ(mirrorPhys(3, "usb-1/input0", PadCodes::Standard), "thimsy-padd/p3/usb-1/input0");
    EXPECT_EQ(mirrorPhys(5, "", PadCodes::XInput), "thimsy-padd/p5/x");
    for (PadCodes c : {PadCodes::Standard, PadCodes::XInput, PadCodes::XboxBtLegacy}) {
        PadCodes back = PadCodes::Standard;
        ASSERT_TRUE(android::bmap::padCodesFromPhys(mirrorPhys(2, "usb-xhci-hcd.0.auto-1/input0", c), &back));
        EXPECT_EQ(back, c);
        ASSERT_TRUE(android::bmap::padCodesFromPhys(mirrorPhys(2, "", c), &back));
        EXPECT_EQ(back, c);
    }
}
