// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// KeyMachine with a fake clock: every event carries its own time and ticks pass "now". Also the
// brightness chord (C-9b) and the volume mirror (Y-2b), SESSION-POWER.
#include <linux/input-event-codes.h>

#include <vector>

#include "core/InputCodes.h"
#include "core/KeyMachine.h"
#include "gtest/gtest.h"

using namespace thimsy::session;

namespace {

KeyEvent key(int code, int value, Ms t) {
    KeyEvent e;
    e.type = EV_KEY;
    e.code = code;
    e.value = value;
    e.time = t;
    return e;
}

KeyEvent lid(int value, Ms t) {
    KeyEvent e;
    e.type = EV_SW;
    e.code = SW_LID;
    e.value = value;
    e.time = t;
    return e;
}

KeyContext ctx(bool nano, bool game) {
    KeyContext c;
    c.nanoRunning = nano;
    c.gameRunning = game;
    return c;
}

// Feeds a press at 0, ticks every 100 ms up to the release time, then the release; returns every
// action seen, in order.
std::vector<KeyAction> pressFor(KeyMachine* km, Ms holdMs, const KeyContext& c) {
    std::vector<KeyAction> all;
    auto add = [&all](const std::vector<KeyAction>& a) { all.insert(all.end(), a.begin(), a.end()); };
    add(km->onEvent(key(KEY_POWER, 1, 0), c));
    for (Ms t = 100; t < holdMs; t += 100) add(km->onTick(t, c));
    add(km->onTick(holdMs, c));
    add(km->onEvent(key(KEY_POWER, 0, holdMs), c));
    return all;
}

}  // namespace

// Parity plan item 5: the long press is PhoneWindowManager's 0.5 s, at the home and over a game.
TEST(KeyMachine, PressOf499msIsShortAndSleeps) {
    KeyMachine km;
    std::vector<KeyAction> a = pressFor(&km, 499, ctx(true, false));
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::Sleep);
}

// OA-17: the 3 s power-off with Nano not running is gone; a 7 s hold is PowerWatch's orderly
// shutdown (power_watch_test.cpp).
TEST(KeyMachine, PressOf600msDoesNothingWhenNeitherNanoNorAGameRuns) {
    KeyMachine km;
    std::vector<KeyAction> a = pressFor(&km, 600, ctx(false, false));
    EXPECT_TRUE(a.empty());
    EXPECT_FALSE(km.powerHeld());
}

TEST(KeyMachine, PressOf600msGoesToNanoWhenItRuns) {
    KeyMachine km;
    std::vector<KeyAction> a = pressFor(&km, 600, ctx(true, false));
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::PowerLongPress);
}

// Over a game the home Nano has exited for the launch: the overlay answers, so a game running
// alone is enough.
TEST(KeyMachine, PressOf600msGoesToNanoOverAGame) {
    KeyMachine km;
    std::vector<KeyAction> a = pressFor(&km, 600, ctx(false, true));
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::PowerLongPress);
}

TEST(KeyMachine, LongPressFiresAt500msWhileStillHeld) {
    KeyMachine km;
    KeyContext c = ctx(true, false);
    EXPECT_TRUE(km.onEvent(key(KEY_POWER, 1, 1000), c).empty());
    EXPECT_EQ(km.nextDeadline(), 1500);
    EXPECT_TRUE(km.onTick(1499, c).empty());
    std::vector<KeyAction> a = km.onTick(1500, c);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::PowerLongPress);
    EXPECT_EQ(km.nextDeadline(), kNever);
    EXPECT_TRUE(km.onTick(9000, c).empty());
    EXPECT_TRUE(km.onEvent(key(KEY_POWER, 0, 9500), c).empty());  // the release does nothing more
}

TEST(KeyMachine, ALateReleaseStampedPast500msIsStillLong) {
    // Stamped events read in one batch: the loop never ticked between them.
    KeyMachine km;
    KeyContext c = ctx(false, true);
    EXPECT_TRUE(km.onEvent(key(KEY_POWER, 1, 0), c).empty());
    std::vector<KeyAction> a = km.onEvent(key(KEY_POWER, 0, 600), c);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::PowerLongPress);
    KeyMachine km2;
    EXPECT_TRUE(km2.onEvent(key(KEY_POWER, 1, 0), c).empty());
    a = km2.onEvent(key(KEY_POWER, 0, 499), c);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::Sleep);
}

TEST(KeyMachine, AutorepeatOfThePowerKeyIsIgnored) {
    KeyMachine km;
    KeyContext c = ctx(true, false);
    km.onEvent(key(KEY_POWER, 1, 0), c);
    EXPECT_TRUE(km.onEvent(key(KEY_POWER, 2, 200), c).empty());
    std::vector<KeyAction> a = km.onEvent(key(KEY_POWER, 0, 400), c);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::Sleep);
}

TEST(KeyMachine, TheWakePressDoesNotSleepAgain) {
    KeyMachine km;
    KeyContext c = ctx(true, false);
    km.noteResumed(50000);
    // The press that woke the device, stamped just before and after the resume.
    EXPECT_TRUE(km.onEvent(key(KEY_POWER, 1, 49990), c).empty());
    EXPECT_TRUE(km.onEvent(key(KEY_POWER, 0, 50200), c).empty());
    EXPECT_TRUE(km.onEvent(key(KEY_POWER, 1, 50300), c).empty());
    EXPECT_TRUE(km.onEvent(key(KEY_POWER, 0, 50400), c).empty());
    EXPECT_EQ(km.nextDeadline(), kNever);
    // A deliberate press later sleeps again.
    km.onEvent(key(KEY_POWER, 1, 53000), c);
    std::vector<KeyAction> a = km.onEvent(key(KEY_POWER, 0, 53200), c);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::Sleep);
}

TEST(KeyMachine, AReleaseWithoutAPressIsIgnored) {
    KeyMachine km;
    EXPECT_TRUE(km.onEvent(key(KEY_POWER, 0, 100), ctx(false, false)).empty());
}

TEST(KeyMachine, VolumeKeysStepOnPressAndRepeat) {
    KeyMachine km;
    KeyContext c = ctx(true, false);
    std::vector<KeyAction> a = km.onEvent(key(KEY_VOLUMEUP, 1, 0), c);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::VolumeUp);
    a = km.onEvent(key(KEY_VOLUMEUP, 2, 300), c);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_TRUE(km.onEvent(key(KEY_VOLUMEUP, 0, 400), c).empty());
    a = km.onEvent(key(KEY_VOLUMEDOWN, 1, 500), c);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::VolumeDown);
}

TEST(KeyMachine, TheSleepKeySleepsAndTheBrightnessKeysStep) {
    // A button action's Sleep and Brightness keys on padd's Thimsy Keys (CU-W40-D5-7).
    KeyMachine km;
    KeyContext c;
    c.nanoRunning = true;
    std::vector<KeyAction> a = km.onEvent(key(KEY_SLEEP, 1, 0), c);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::SleepKey);
    EXPECT_TRUE(km.onEvent(key(KEY_SLEEP, 0, 100), c).empty());
    a = km.onEvent(key(KEY_BRIGHTNESSUP, 1, 200), c);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::BrightnessUp);
    a = km.onEvent(key(KEY_BRIGHTNESSUP, 2, 500), c);  // autorepeat: another step
    ASSERT_EQ(a.size(), 1u);
    EXPECT_TRUE(km.onEvent(key(KEY_BRIGHTNESSUP, 0, 600), c).empty());
    // Nano's menu in front: still the session's (Nano reads no brightness keys).
    c.nanoHandlesFn = true;
    a = km.onEvent(key(KEY_BRIGHTNESSDOWN, 1, 700), c);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::BrightnessDown);
    EXPECT_STREQ(toString(KeyAction::SleepKey), "sleep-key");
}

TEST(KeyMachine, ClosingTheLidSleepsOncePerClose) {
    KeyMachine km;
    KeyContext c = ctx(true, true);
    std::vector<KeyAction> a = km.onEvent(lid(1, 0), c);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::Sleep);
    EXPECT_TRUE(km.lidClosed());
    EXPECT_TRUE(km.onEvent(lid(1, 10), c).empty());
    a = km.onEvent(lid(0, 20), c);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::LidOpen);  // the session wakes a doze on it
    EXPECT_FALSE(km.lidClosed());
    EXPECT_TRUE(km.onEvent(lid(0, 25), c).empty());  // already open: nothing
    a = km.onEvent(lid(1, 30), c);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::Sleep);
}

TEST(KeyMachine, OpeningALidNeverSeenClosedDoesNothing) {
    KeyMachine km;
    EXPECT_TRUE(km.onEvent(lid(0, 0), ctx(true, false)).empty());
    EXPECT_STREQ(toString(KeyAction::LidOpen), "lid-open");
}

// C-9b: function + Volume steps the brightness over a game (or with no Nano), never the volume.
TEST(KeyMachine, FunctionAndVolumeStepTheBrightness) {
    KeyMachine km;
    KeyContext c = ctx(true, true);
    c.fnHeld = true;
    std::vector<KeyAction> a = km.onEvent(key(KEY_VOLUMEUP, 1, 0), c);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::BrightnessUp);
    a = km.onEvent(key(KEY_VOLUMEUP, 2, 300), c);   // autorepeat: another step
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::BrightnessUp);
    EXPECT_TRUE(km.onEvent(key(KEY_VOLUMEUP, 0, 400), c).empty());
    a = km.onEvent(key(KEY_VOLUMEDOWN, 1, 500), c);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::BrightnessDown);
    // Nano not running at all: the session still steps it.
    KeyContext none = ctx(false, false);
    none.fnHeld = true;
    a = km.onEvent(key(KEY_VOLUMEDOWN, 1, 600), none);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::BrightnessDown);
    EXPECT_STREQ(toString(KeyAction::BrightnessUp), "brightness-up");
}

TEST(KeyMachine, NanosMenuStepsTheBrightnessItselfAndTheVolumeStays) {
    KeyMachine km;
    KeyContext c = ctx(true, false);
    c.fnHeld = true;
    c.nanoHandlesFn = true;
    EXPECT_TRUE(km.onEvent(key(KEY_VOLUMEUP, 1, 0), c).empty());
    EXPECT_TRUE(km.onEvent(key(KEY_VOLUMEDOWN, 2, 100), c).empty());
    // Let go of the function button: the volume keys are the volume again.
    c.fnHeld = false;
    std::vector<KeyAction> a = km.onEvent(key(KEY_VOLUMEUP, 1, 200), c);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0], KeyAction::VolumeUp);
}

TEST(BrightnessChord, StepsLikeAndroidAndStayInRange) {
    EXPECT_EQ(brightnessStepFor(0), kAndroidBrightnessStep);
    EXPECT_EQ(brightnessStepFor(-3), 26);
    EXPECT_EQ(brightnessStepFor(10), 26);    // 255 / 10, rounded
    EXPECT_EQ(brightnessStepFor(16), 16);
    EXPECT_EQ(brightnessStepFor(1000), 1);
    EXPECT_EQ(stepBrightness(128, +1, 26), 154);
    EXPECT_EQ(stepBrightness(128, -1, 26), 102);
    EXPECT_EQ(stepBrightness(250, +1, 26), 255);
    EXPECT_EQ(stepBrightness(10, -1, 26), 1);   // never off
    EXPECT_EQ(stepBrightness(0, 0, 26), 1);     // out of range: clamped
    EXPECT_EQ(stepBrightness(400, -1, 0), 254);   // a step under 1 is 1
    EXPECT_EQ(brightnessPercent(255), 100);
    EXPECT_EQ(brightnessPercent(1), 1);
    EXPECT_EQ(brightnessPercent(128), 50);
    EXPECT_EQ(brightnessLevelFromRaw(100, 255), 100);
    EXPECT_EQ(brightnessLevelFromRaw(0, 4095), 1);
    EXPECT_EQ(brightnessLevelFromRaw(4095, 4095), 255);
    EXPECT_EQ(brightnessLevelFromRaw(5, 0), -1);
}

// Y-2b: the index and range Nano's volume bar reads.
TEST(VolumeMirror, LevelOverFiveOutOfTwenty) {
    EXPECT_EQ(volumeMirrorOf(0).index, 0);
    EXPECT_EQ(volumeMirrorOf(65).index, 13);
    EXPECT_EQ(volumeMirrorOf(100).index, 20);
    EXPECT_EQ(volumeMirrorOf(100).max, 20);
    EXPECT_EQ(volumeMirrorOf(63).index, 13);   // not a step of 5: the nearest
    EXPECT_EQ(volumeMirrorOf(-5).index, 0);
    EXPECT_EQ(volumeMirrorOf(150).index, 20);
}

TEST(InputCodes, NamesAndNumbers) {
    InputCode c;
    ASSERT_TRUE(inputCodeByName("BTN_MODE", &c));
    EXPECT_EQ(c.type, EV_KEY);
    EXPECT_EQ(c.code, BTN_MODE);
    ASSERT_TRUE(inputCodeByName("SW_LID", &c));
    EXPECT_EQ(c.type, EV_SW);
    ASSERT_TRUE(inputCodeByName("1:116", &c));
    EXPECT_EQ(c.code, KEY_POWER);
    EXPECT_FALSE(inputCodeByName("KEY_NOPE", &c));
    EXPECT_EQ(inputCodeName(EV_KEY, KEY_POWER), "KEY_POWER");
    EXPECT_EQ(inputCodeName(EV_KEY, 999), "1:999");
}
