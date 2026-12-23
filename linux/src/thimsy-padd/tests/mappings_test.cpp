// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Thimsy Gamepad's SDL and RetroArch mappings, made from the pad's layout (core/Mappings.h).
#include "core/Mappings.h"

#include <linux/input.h>

#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include <utility>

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

// An Xbox 360 pad as xpad declares it: the pad SDL's and RetroArch's own mappings below are for.
Layout xpad() {
    Layout l;
    l.padKeys = {BTN_A, BTN_B, BTN_X, BTN_Y, BTN_TL, BTN_TR, BTN_SELECT, BTN_START, BTN_MODE, BTN_THUMBL, BTN_THUMBR};
    for (uint16_t a : {ABS_X, ABS_Y, ABS_RX, ABS_RY}) l.padAbs[a] = range(-32768, 32767);
    l.padAbs[ABS_Z] = range(0, 255);
    l.padAbs[ABS_RZ] = range(0, 255);
    l.padAbs[ABS_HAT0X] = range(-1, 1);
    l.padAbs[ABS_HAT0Y] = range(-1, 1);
    return l;
}

// "name:b3" or "name:a2" entries of an SDL mapping line, by name.
std::map<std::string, std::string> sdlEntries(const std::string& line) {
    std::map<std::string, std::string> out;
    size_t i = 0;
    while (i < line.size()) {
        size_t comma = line.find(',', i);
        if (comma == std::string::npos) comma = line.size();
        const std::string e = line.substr(i, comma - i);
        const size_t colon = e.find(':');
        if (colon != std::string::npos) out[e.substr(0, colon)] = e.substr(colon + 1);
        i = comma + 1;
    }
    return out;
}

// The index rule from outside the code (Mappings.h: keys from BTN_JOYSTICK up, then the lower ones;
// axes without the hats; check C-9 still has to show the lower-keys half on a device). SDL's own
// gamecontrollerdb.txt line for the Xbox 360 pad through xpad (GUID 030000005e0400008e02000014010000),
// with each SDL name the code xpad sends for it.
TEST(Mappings, TheIndexRuleMatchesSdlsOwnLineForXpad) {
    const std::map<std::string, std::string> sdl = sdlEntries(
        "030000005e0400008e02000014010000,Xbox 360 Controller,a:b0,b:b1,x:b2,y:b3,leftshoulder:b4,"
        "rightshoulder:b5,back:b6,start:b7,guide:b8,leftstick:b9,rightstick:b10,leftx:a0,lefty:a1,"
        "lefttrigger:a2,rightx:a3,righty:a4,righttrigger:a5,");
    const std::map<std::string, uint16_t> keys = {
        {"a", BTN_A},       {"b", BTN_B},          {"x", BTN_X},          {"y", BTN_Y},
        {"leftshoulder", BTN_TL}, {"rightshoulder", BTN_TR}, {"back", BTN_SELECT}, {"start", BTN_START},
        {"guide", BTN_MODE}, {"leftstick", BTN_THUMBL}, {"rightstick", BTN_THUMBR}};
    const std::map<std::string, uint16_t> axes = {{"leftx", ABS_X},  {"lefty", ABS_Y},  {"lefttrigger", ABS_Z},
                                                  {"rightx", ABS_RX}, {"righty", ABS_RY}, {"righttrigger", ABS_RZ}};
    const std::map<uint16_t, int> b = buttonIndexes(xpad());
    const std::map<uint16_t, int> a = axisIndexes(xpad());
    for (const auto& k : keys) EXPECT_EQ("b" + std::to_string(b.at(k.second)), sdl.at(k.first)) << k.first;
    for (const auto& x : axes) EXPECT_EQ("a" + std::to_string(a.at(x.second)), sdl.at(x.first)) << x.first;
    EXPECT_EQ(b.size(), keys.size());
    EXPECT_EQ(a.size(), axes.size());  // the hat is no axis
}

// The same rule against RetroArch's shipped udev autoconfig for that pad (retroarch-joypad-autoconfig,
// udev/Microsoft X-Box 360 pad.cfg), with each RetroPad name the code xpad sends for it.
TEST(Mappings, TheIndexRuleMatchesRetroArchsOwnXpadAutoconfig) {
    const std::map<std::string, std::pair<uint16_t, int>> shipped = {
        {"input_b_btn", {BTN_A, 0}},      {"input_a_btn", {BTN_B, 1}},      {"input_y_btn", {BTN_X, 2}},
        {"input_x_btn", {BTN_Y, 3}},      {"input_l_btn", {BTN_TL, 4}},     {"input_r_btn", {BTN_TR, 5}},
        {"input_select_btn", {BTN_SELECT, 6}}, {"input_start_btn", {BTN_START, 7}},
        {"input_menu_toggle_btn", {BTN_MODE, 8}}, {"input_l3_btn", {BTN_THUMBL, 9}}, {"input_r3_btn", {BTN_THUMBR, 10}}};
    const std::map<std::string, std::pair<uint16_t, int>> shippedAxes = {
        {"input_l_x_plus_axis", {ABS_X, 0}}, {"input_l_y_plus_axis", {ABS_Y, 1}}, {"input_l2_axis", {ABS_Z, 2}},
        {"input_r_x_plus_axis", {ABS_RX, 3}}, {"input_r_y_plus_axis", {ABS_RY, 4}}, {"input_r2_axis", {ABS_RZ, 5}}};
    const std::map<uint16_t, int> b = buttonIndexes(xpad());
    const std::map<uint16_t, int> a = axisIndexes(xpad());
    for (const auto& k : shipped) EXPECT_EQ(b.at(k.second.first), k.second.second) << k.first;
    for (const auto& x : shippedAxes) EXPECT_EQ(a.at(x.second.first), x.second.second) << x.first;
}

// What padd's own line adds: positions. x is the left button (BTN_WEST) and y the top (BTN_NORTH, the
// code BTN_X has), so SDL's automatic X/Y cross never happens (controls.md 5.1).
TEST(Mappings, SdlLineForTheArcIsByPosition) {
    const std::string line = sdlMapping(arc());
    EXPECT_EQ(line.compare(0, 48, "06000000485400000100000001000000,Thimsy Gamepad,"), 0) << line;
    EXPECT_EQ(line.substr(line.size() - 17), ",platform:Linux,\n");
    const std::map<std::string, std::string> e = sdlEntries(line);
    const std::map<uint16_t, int> b = buttonIndexes(arc());
    EXPECT_EQ(e.at("a"), "b" + std::to_string(b.at(BTN_SOUTH)));
    EXPECT_EQ(e.at("b"), "b" + std::to_string(b.at(BTN_EAST)));
    EXPECT_EQ(e.at("x"), "b" + std::to_string(b.at(BTN_WEST)));
    EXPECT_EQ(e.at("y"), "b" + std::to_string(b.at(BTN_NORTH)));
    EXPECT_EQ(e.at("guide"), "b" + std::to_string(b.at(BTN_MODE)));
    EXPECT_EQ(e.at("lefttrigger"), "b" + std::to_string(b.at(BTN_TL2)));  // digital on the ARC
    EXPECT_EQ(e.at("dpup"), "h0.1");
    EXPECT_EQ(e.at("dpleft"), "h0.8");
    EXPECT_EQ(e.count("rightx"), 0u);  // no right stick
}

// A line for each player's device: the GUIDs differ in the version alone (playerVersion), the buttons are one
// layout. Player 1's line is the one there always was.
TEST(Mappings, AnSdlLineForEveryPlayer) {
    const std::string all = sdlMappings(arc());
    std::vector<std::string> lines;
    for (size_t at = 0; at < all.size();) {
        const size_t end = all.find('\n', at);
        ASSERT_NE(end, std::string::npos);
        lines.push_back(all.substr(at, end - at + 1));
        at = end + 1;
    }
    ASSERT_EQ(lines.size(), 16u);
    EXPECT_EQ(lines[0], sdlMapping(arc()));
    EXPECT_EQ(lines[1].compare(0, 49, "06000000485400000100000002000000,Thimsy Player 2,"), 0) << lines[1];
    EXPECT_EQ(lines[15].compare(0, 50, "06000000485400000100000010000000,Thimsy Player 16,"), 0) << lines[15];
    std::set<std::string> guids;
    const std::string binds = lines[0].substr(lines[0].find(",a:"));
    for (const std::string& l : lines) {
        guids.insert(l.substr(0, 32));
        EXPECT_EQ(l.substr(l.find(",a:")), binds) << l;
    }
    EXPECT_EQ(guids.size(), 16u);
    EXPECT_EQ(playerVersion(1), kVersion);
    EXPECT_EQ(playerVersion(4), 4);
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

TEST(Mappings, RetroArchForTheArcIsByPosition) {
    const std::string ra = retroarchAutoconfig(arc());
    const std::map<uint16_t, int> b = buttonIndexes(arc());
    auto line = [](const char* key, int i) { return std::string(key) + " = \"" + std::to_string(i) + "\"\n"; };
    EXPECT_NE(ra.find("input_driver = \"udev\"\ninput_device = \"Thimsy Gamepad\"\n"), std::string::npos) << ra;
    EXPECT_NE(ra.find("input_vendor_id = \"21576\"\ninput_product_id = \"1\"\n"), std::string::npos) << ra;
    // The RetroPad's B is the bottom button, A the right, Y the left, X the top.
    EXPECT_NE(ra.find(line("input_b_btn", b.at(BTN_SOUTH))), std::string::npos) << ra;
    EXPECT_NE(ra.find(line("input_a_btn", b.at(BTN_EAST))), std::string::npos) << ra;
    EXPECT_NE(ra.find(line("input_y_btn", b.at(BTN_WEST))), std::string::npos) << ra;
    EXPECT_NE(ra.find(line("input_x_btn", b.at(BTN_NORTH))), std::string::npos) << ra;
    EXPECT_NE(ra.find("input_up_btn = \"h0up\"\n"), std::string::npos) << ra;
    EXPECT_EQ(ra.find("input_r_x_plus_axis"), std::string::npos) << ra;  // no right stick
}

// Mupen64Plus' shipped [Thimsy Gamepad] and [Thimsy Player] section (CU-PARITY-11 Part D): every button(n)/axis(n)
// names the intended evdev code on the merge-room layout (the ARC's pad plus both sticks), so a
// layout change breaks this test, not the game. C buttons are the right stick only.
TEST(Mappings, Mupen64plusThimsySectionNamesTheIntendedCodes) {
    Layout l = arc();
    l.padAbs[ABS_RX] = range(kStickMin, kStickMax);
    l.padAbs[ABS_RY] = range(kStickMin, kStickMax);
    const std::map<uint16_t, int> b = buttonIndexes(l);
    const std::map<uint16_t, int> a = axisIndexes(l);
    std::ifstream in(padd_test::linuxDir() + "/package/mupen64plus/InputAutoCfg-thimsy.ini");
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();
    ASSERT_FALSE(text.empty());
    // One set under both names: input-sdl's autoconfig.c gives consecutive headers what follows them, and
    // "[Thimsy Player]" matches every device with both words in its name.
    EXPECT_NE(text.find("\n[Thimsy Gamepad]\n[Thimsy Player]\n"), std::string::npos);
    auto number = [&text](const std::string& key, const std::string& kind) {
        const size_t at = text.find(key + " =");
        EXPECT_NE(at, std::string::npos) << key;
        const size_t open = text.find(kind + "(", at);
        EXPECT_NE(open, std::string::npos) << key;
        return std::stoi(text.substr(open + kind.size() + 1));
    };
    EXPECT_EQ(number("A Button", "button"), b.at(BTN_SOUTH));
    EXPECT_EQ(number("B Button", "button"), b.at(BTN_WEST));
    EXPECT_EQ(number("Z Trig", "button"), b.at(BTN_TL2));
    EXPECT_EQ(number("L Trig", "button"), b.at(BTN_TL));
    EXPECT_EQ(number("R Trig", "button"), b.at(BTN_TR));
    EXPECT_EQ(number("Start", "button"), b.at(BTN_START));
    EXPECT_EQ(number("C Button R", "axis"), a.at(ABS_RX));
    EXPECT_EQ(number("C Button L", "axis"), a.at(ABS_RX));
    EXPECT_EQ(number("C Button D", "axis"), a.at(ABS_RY));
    EXPECT_EQ(number("C Button U", "axis"), a.at(ABS_RY));
    EXPECT_EQ(number("X Axis", "axis"), a.at(ABS_X));
    EXPECT_EQ(number("Y Axis", "axis"), a.at(ABS_Y));
    EXPECT_NE(text.find("DPad U = \"hat(0 Up)\""), std::string::npos);
}

// RetroArch finds its autoconfig by name, so each has a file, the same but for the name.
TEST(Mappings, EveryPlayersRetroArchFile) {
    const std::string one = retroarchAutoconfig(arc());
    EXPECT_NE(one.find("input_device = \"Thimsy Gamepad\"\n"), std::string::npos) << one;
    std::string three = retroarchAutoconfig(arc(), playerDeviceName(3));
    const size_t at = three.find("Thimsy Player 3");
    ASSERT_NE(at, std::string::npos) << three;
    for (size_t i = at; i != std::string::npos; i = three.find("Thimsy Player 3")) {
        three.replace(i, std::string("Thimsy Player 3").size(), "Thimsy Gamepad");
    }
    EXPECT_EQ(three, one);
}
