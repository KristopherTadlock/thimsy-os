// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Thimsy Gamepad's SDL and RetroArch mappings, made from the pad's layout (core/Mappings.h).
#include "core/Mappings.h"

#include <linux/input.h>

#include <string>

#include "core/PadSpec.h"
#include "gtest/gtest.h"
#include "padd_test_util.h"

using namespace padd;

namespace {

AbsInfo range(int32_t min, int32_t max) {
    AbsInfo a;
    a.min = min;
    a.max = max;
    return a;
}

// The ARC's pad: thirteen buttons, no sticks (ABS_X and ABS_Y still declared), the hat.
Layout arc() {
    Layout l;
    l.padKeys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_TL2,
                 BTN_TR2, BTN_SELECT, BTN_START, BTN_MODE, BTN_THUMBL, BTN_THUMBR};
    l.padAbs[ABS_X] = range(kStickMin, kStickMax);
    l.padAbs[ABS_Y] = range(kStickMin, kStickMax);
    l.padAbs[ABS_HAT0X] = range(-1, 1);
    l.padAbs[ABS_HAT0Y] = range(-1, 1);
    return l;
}

}  // namespace

TEST(Mappings, Guid) {
    EXPECT_EQ(sdlGuid(kBusVirtual, kVendor, kPadProduct, kVersion), "06000000485400000100000001000000");
    EXPECT_EQ(sdlGuid(0x0003, 0x045e, 0x028e, 0x0114), "030000005e0400008e02000014010000");
}

TEST(Mappings, SdlLineForTheArc) {
    EXPECT_EQ(sdlMapping(arc()),
              "06000000485400000100000001000000,Thimsy Gamepad,a:b0,b:b1,x:b3,y:b2,back:b8,guide:b10,start:b9,"
              "leftstick:b11,rightstick:b12,leftshoulder:b4,rightshoulder:b5,lefttrigger:b6,righttrigger:b7,"
              "leftx:a0,lefty:a1,dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,platform:Linux,\n");
}

TEST(Mappings, SticksAndAnalogTriggers) {
    Layout l = arc();
    l.padKeys.erase(BTN_TL2);
    l.padKeys.erase(BTN_TR2);
    l.padAbs[ABS_RX] = range(kStickMin, kStickMax);
    l.padAbs[ABS_RY] = range(kStickMin, kStickMax);
    l.padAbs[ABS_Z] = range(kTriggerMin, kTriggerMax);
    l.padAbs[ABS_RZ] = range(kTriggerMin, kTriggerMax);
    std::string m = sdlMapping(l);
    // Buttons: SOUTH EAST NORTH WEST TL TR SELECT START MODE THUMBL THUMBR; axes: X Y Z RX RY RZ.
    EXPECT_NE(m.find(",back:b6,guide:b8,start:b7,leftstick:b9,rightstick:b10,"), std::string::npos) << m;
    EXPECT_NE(m.find(",lefttrigger:a2,righttrigger:a5,leftx:a0,lefty:a1,rightx:a3,righty:a4,"), std::string::npos)
        << m;
    std::string ra = retroarchAutoconfig(l);
    EXPECT_NE(ra.find("input_l2_axis = \"+2\"\ninput_r2_axis = \"+5\"\n"), std::string::npos) << ra;
    EXPECT_NE(ra.find("input_r_y_minus_axis = \"-4\"\n"), std::string::npos) << ra;
    EXPECT_EQ(ra.find("input_l2_btn"), std::string::npos) << ra;
}

TEST(Mappings, NoHatNoDpad) {
    Layout l = arc();
    l.padAbs.erase(ABS_HAT0X);
    l.padAbs.erase(ABS_HAT0Y);
    EXPECT_EQ(sdlMapping(l).find("dpup"), std::string::npos);
    EXPECT_EQ(retroarchAutoconfig(l).find("h0up"), std::string::npos);
}

TEST(Mappings, RetroArchForTheArc) {
    EXPECT_EQ(retroarchAutoconfig(arc()),
              "# Thimsy Gamepad, written by thimsy-padd from this device's layout (docs/linux/controls.md):\n"
              "# by position, the bottom button is the RetroPad's B.\n"
              "input_driver = \"udev\"\n"
              "input_device = \"Thimsy Gamepad\"\n"
              "input_vendor_id = \"21576\"\n"
              "input_product_id = \"1\"\n"
              "input_b_btn = \"0\"\n"
              "input_a_btn = \"1\"\n"
              "input_y_btn = \"3\"\n"
              "input_x_btn = \"2\"\n"
              "input_select_btn = \"8\"\n"
              "input_start_btn = \"9\"\n"
              "input_l_btn = \"4\"\n"
              "input_r_btn = \"5\"\n"
              "input_l2_btn = \"6\"\n"
              "input_r2_btn = \"7\"\n"
              "input_l3_btn = \"11\"\n"
              "input_r3_btn = \"12\"\n"
              "input_up_btn = \"h0up\"\n"
              "input_down_btn = \"h0down\"\n"
              "input_left_btn = \"h0left\"\n"
              "input_right_btn = \"h0right\"\n"
              "input_l_x_plus_axis = \"+0\"\n"
              "input_l_x_minus_axis = \"-0\"\n"
              "input_l_y_plus_axis = \"+1\"\n"
              "input_l_y_minus_axis = \"-1\"\n");
}
