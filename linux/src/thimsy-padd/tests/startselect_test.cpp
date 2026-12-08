// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// padd's half of Start+Select LED (core/StartSelect.h; DECISIONS.md CU-RGB-LED-7, CU-RGB-LED-12):
// the value sys.thimsy.padd.startselect gets, written only on a change and never while the setting
// is off. tests/traces/startselect.trace runs the same tracker through the daemon's Router.
#include "core/StartSelect.h"

#include <linux/input.h>

#include <string>
#include <vector>

#include "gtest/gtest.h"

using namespace padd;

namespace {

constexpr int kPad = -1;  // Chords::kBuiltIn: Thimsy Gamepad
constexpr int kP2 = 2;    // a mirror

KeyEdge down(uint16_t code) { return KeyEdge{code, true}; }
KeyEdge up(uint16_t code) { return KeyEdge{code, false}; }

// What take() gives: the value, or "-" for nothing to write.
std::string taken(StartSelect& s) {
    std::string v;
    return s.take(&v) ? v : "-";
}

TEST(StartSelectTest, TheSettingsValue) {
    EXPECT_TRUE(StartSelect::enabledValue("1"));
    EXPECT_FALSE(StartSelect::enabledValue("0"));
    EXPECT_FALSE(StartSelect::enabledValue(""));       // unset: Nano's row defaults to 0
    EXPECT_FALSE(StartSelect::enabledValue("true"));   // Nano stores 0 or 1 (getInt on Android)
}

TEST(StartSelectTest, OnlyAChangeIsWritten) {
    StartSelect s;
    s.setEnabled(true);
    EXPECT_EQ(taken(s), "-");
    s.keys(kPad, {down(BTN_START)});
    EXPECT_EQ(taken(s), "-");
    s.keys(kPad, {down(BTN_SELECT)});
    EXPECT_EQ(taken(s), "1");
    EXPECT_EQ(taken(s), "-");   // still held: no second write
    s.keys(kPad, {down(BTN_SOUTH), up(BTN_SOUTH)});
    EXPECT_EQ(taken(s), "-");   // other keys change nothing
    s.keys(kPad, {up(BTN_START)});
    EXPECT_EQ(taken(s), "0");
    s.keys(kPad, {up(BTN_SELECT)});
    EXPECT_EQ(taken(s), "-");
    // Both in one batch.
    s.keys(kPad, {down(BTN_SELECT), down(BTN_START)});
    EXPECT_EQ(taken(s), "1");
    s.keys(kPad, {up(BTN_SELECT), up(BTN_START)});
    EXPECT_EQ(taken(s), "0");
}

TEST(StartSelectTest, OffWritesNothing) {
    StartSelect s;
    s.keys(kPad, {down(BTN_START), down(BTN_SELECT)});
    EXPECT_TRUE(s.together());
    EXPECT_EQ(taken(s), "-");
    s.keys(kPad, {up(BTN_START), up(BTN_SELECT)});
    EXPECT_EQ(taken(s), "-");
    // Turned on with the chord already held: "1" at once; turned off while held: one "0".
    s.keys(kPad, {down(BTN_START), down(BTN_SELECT)});
    s.setEnabled(true);
    EXPECT_EQ(taken(s), "1");
    s.setEnabled(false);
    EXPECT_EQ(taken(s), "0");
    s.keys(kPad, {up(BTN_START), up(BTN_SELECT)});
    EXPECT_EQ(taken(s), "-");
}

TEST(StartSelectTest, OnOnePad) {
    StartSelect s;
    s.setEnabled(true);
    // Start on the built-in pad and Select on a mirror: two pads, no chord.
    s.keys(kPad, {down(BTN_START)});
    s.keys(kP2, {down(BTN_SELECT)});
    EXPECT_FALSE(s.together());
    EXPECT_EQ(taken(s), "-");
    // Start on the mirror too: the mirror holds both.
    s.keys(kP2, {down(BTN_START)});
    EXPECT_EQ(taken(s), "1");
    s.keys(kP2, {up(BTN_START), up(BTN_SELECT)});
    EXPECT_EQ(taken(s), "0");
    s.keys(kPad, {up(BTN_START)});
    EXPECT_FALSE(s.together());
}

TEST(StartSelectTest, KeysGoneEndTheChord) {
    StartSelect s;
    s.setEnabled(true);
    s.keys(kPad, {down(BTN_START), down(BTN_SELECT)});
    EXPECT_EQ(taken(s), "1");
    // The merged pad left Thimsy Gamepad with Select held: no release edge, the chord ends.
    s.keysGone(kPad, {BTN_SELECT});
    EXPECT_EQ(taken(s), "0");
    s.keysGone(kP2, {BTN_START});   // a controller with nothing held
    EXPECT_EQ(taken(s), "-");
    s.keys(kPad, {up(BTN_SELECT)});   // a release of a key already gone changes nothing
    EXPECT_EQ(taken(s), "-");
    s.keys(kPad, {down(BTN_SELECT)});
    EXPECT_EQ(taken(s), "1");
}

}  // namespace
