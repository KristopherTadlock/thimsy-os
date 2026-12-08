// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Gamepad Settings > Vibration's PWM Enable and PWM Intensity on the built-in motor (core/Rumble.h,
// docs/linux/controls.md P-42 and 11.8): read as gammapad reads them, scaled on top of FF_GAIN, the
// motor's path only, and the command playing now sent again when the level changes.
#include <map>
#include <string>
#include <vector>

#include "core/Router.h"
#include "core/Rumble.h"
#include "gtest/gtest.h"
#include "thimsy/padd_protocol.h"

using namespace padd;
namespace pp = thimsy::padd;

namespace {

MotorLevel level(const std::map<std::string, std::string>& values) {
    return motorLevelFrom([&values](const std::string& key) {
        auto it = values.find(key);
        return it == values.end() ? std::string() : it->second;
    });
}

VibCommand on(uint16_t strong, uint16_t weak, uint32_t ms) {
    VibCommand c;
    c.on = true;
    c.strong = strong;
    c.weak = weak;
    c.durationMs = ms;
    return c;
}

constexpr int64_t kMs = 1000000;

}  // namespace

TEST(XformPwm, TheLevelAsGammapadReadsIt) {
    EXPECT_TRUE(level({}) == (MotorLevel{true, 255}));
    EXPECT_TRUE(level({{pp::kPwmEnableKey, "0"}}) == (MotorLevel{false, 255}));
    EXPECT_TRUE(level({{pp::kPwmEnableKey, "true"}}) == (MotorLevel{true, 255}));  // not a number: the default
    EXPECT_TRUE(level({{pp::kPwmIntensityKey, "128"}}) == (MotorLevel{true, 128}));
    EXPECT_TRUE(level({{pp::kPwmIntensityKey, "300"}}) == (MotorLevel{true, 255}));
    EXPECT_TRUE(level({{pp::kPwmIntensityKey, "-5"}}) == (MotorLevel{true, 0}));
    EXPECT_TRUE(level({{pp::kPwmIntensityKey, "abc"}}) == (MotorLevel{true, 255}));
}

TEST(XformPwm, TheMotorsCommand) {
    const VibCommand c = on(0x8000, 0x2000, 200);
    EXPECT_TRUE(motorCommand(c, MotorLevel{}) == c);
    EXPECT_TRUE(motorCommand(c, MotorLevel{true, 128}) == on(0x4040, 0x1010, 200));
    EXPECT_TRUE(motorCommand(c, MotorLevel{false, 255}) == VibCommand{});
    EXPECT_TRUE(motorCommand(c, MotorLevel{true, 0}) == VibCommand{});
    EXPECT_TRUE(motorCommand(VibCommand{}, MotorLevel{true, 128}) == VibCommand{});
    EXPECT_TRUE(motorCommand(on(1, 0, 0), MotorLevel{true, 128}) == VibCommand{});  // scaled to nothing: off
}

TEST(XformPwm, OnlyTheMotorsPath) {
    Router::RumbleTarget t;
    EXPECT_TRUE(t.motor());  // the built-in motor
    t.kind = Router::RumbleTarget::Kind::Direct;
    EXPECT_TRUE(t.motor());  // the Vibration Device, gammapad's direct path
    t.kind = Router::RumbleTarget::Kind::Merged;
    EXPECT_FALSE(t.motor());
    t.kind = Router::RumbleTarget::Kind::None;
    EXPECT_FALSE(t.motor());
}

TEST(XformPwm, WhatPlaysNow) {
    Rumble r;
    std::vector<VibCommand> out;
    EXPECT_TRUE(r.current(0) == VibCommand{});
    RumbleEffect e;
    e.id = 0;
    e.strong = 0x8000;
    e.weak = 0x2000;
    e.lengthMs = 200;
    ASSERT_EQ(r.upload(e, 0, &out), 0);
    r.play(0, 1, 0, &out);
    ASSERT_EQ(out.size(), 1u);
    EXPECT_TRUE(out[0] == on(0x8000, 0x2000, 200));
    EXPECT_TRUE(r.current(50 * kMs) == on(0x8000, 0x2000, 150));
    EXPECT_TRUE(r.current(250 * kMs) == VibCommand{});  // ran out
    // An endless effect: until the next command.
    e.id = 1;
    e.lengthMs = 0;
    out.clear();
    ASSERT_EQ(r.upload(e, 300 * kMs, &out), 0);
    r.play(1, 1, 300 * kMs, &out);
    EXPECT_TRUE(r.current(400 * kMs) == on(0x8000, 0x2000, 0));
}

// Router reads PWM Enable and Intensity on change; the daemon and the replay send what plays now again
// only when the level changed and the motor runs, or the last command left it running.
TEST(XformPwm, ResendOnALevelChange) {
    const MotorLevel full{true, 255};
    const MotorLevel half{true, 128};
    const MotorLevel off{false, 255};
    const VibCommand playing = on(0x8000, 0x2000, 100);
    EXPECT_TRUE(resendOnLevelChange(full, half, playing, true));          // at the new level
    EXPECT_TRUE(resendOnLevelChange(full, off, playing, true));           // PWM Enable off: it stops
    EXPECT_TRUE(resendOnLevelChange(off, full, playing, false));          // back on mid-effect: it starts
    EXPECT_TRUE(resendOnLevelChange(full, half, VibCommand{}, true));     // ran out, left on: off now
    EXPECT_FALSE(resendOnLevelChange(full, half, VibCommand{}, false));   // nothing plays: nothing sent
    EXPECT_FALSE(resendOnLevelChange(half, half, playing, true));         // another setting changed
    // What is sent: the command playing now through motorCommand at the new level.
    EXPECT_TRUE(motorCommand(playing, MotorLevel{true, 64}) == on(0x2020, 0x0808, 100));
}
