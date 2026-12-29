/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// What a physical keyboard types into the on-screen keyboard (NanoKeyboardText.h).
#include <gtest/gtest.h>

#include <linux/input.h>

#include "NanoKeyboardText.h"

using namespace android::nanokbd;

namespace {
Locks locks(bool caps, bool num) {
    Locks l;
    l.caps = caps;
    l.num = num;
    return l;
}
}  // namespace

TEST(KeyboardText, CapsLockIsForLettersOnly) {
    const Locks caps = locks(true, true);
    EXPECT_EQ(codepoint(KEY_A, false, caps), 'A');
    EXPECT_EQ(codepoint(KEY_Z, true, caps), 'z');       // Shift with it: small again
    EXPECT_EQ(codepoint(KEY_1, false, caps), '1');
    EXPECT_EQ(codepoint(KEY_1, true, caps), '!');
    EXPECT_EQ(codepoint(KEY_MINUS, false, caps), '-');
    const Locks none = locks(false, true);
    EXPECT_EQ(codepoint(KEY_A, false, none), 'a');
    EXPECT_EQ(codepoint(KEY_A, true, none), 'A');
}

TEST(KeyboardText, TheNumberPadTypesWithNumLockOn) {
    const Locks on = locks(false, true);
    const int keys[] = {KEY_KP0, KEY_KP1, KEY_KP2, KEY_KP3, KEY_KP4, KEY_KP5, KEY_KP6, KEY_KP7, KEY_KP8, KEY_KP9};
    for (int i = 0; i < 10; i++) {
        EXPECT_EQ(codepoint(keys[i], false, on), '0' + i);
        EXPECT_EQ(keypadArrow(keys[i], on), 0);
    }
    EXPECT_EQ(codepoint(KEY_KPDOT, false, on), '.');
}

TEST(KeyboardText, WithNumLockOffItsDigitsAreArrowsOrNothing) {
    const Locks off = locks(false, false);
    for (int key : {KEY_KP0, KEY_KP1, KEY_KP2, KEY_KP3, KEY_KP4, KEY_KP5, KEY_KP6, KEY_KP7, KEY_KP8, KEY_KP9, KEY_KPDOT})
        EXPECT_EQ(codepoint(key, false, off), 0) << key;
    EXPECT_EQ(keypadArrow(KEY_KP8, off), KEY_UP);
    EXPECT_EQ(keypadArrow(KEY_KP2, off), KEY_DOWN);
    EXPECT_EQ(keypadArrow(KEY_KP4, off), KEY_LEFT);
    EXPECT_EQ(keypadArrow(KEY_KP6, off), KEY_RIGHT);
    EXPECT_EQ(keypadArrow(KEY_KP5, off), 0);
    EXPECT_EQ(keypadArrow(KEY_A, off), 0);
}

TEST(KeyboardText, TheNumberPadsSignsNeedNoNumLock) {
    for (const Locks& l : {locks(false, true), locks(false, false)}) {
        EXPECT_EQ(codepoint(KEY_KPSLASH, false, l), '/');
        EXPECT_EQ(codepoint(KEY_KPASTERISK, false, l), '*');
        EXPECT_EQ(codepoint(KEY_KPMINUS, false, l), '-');
        EXPECT_EQ(codepoint(KEY_KPPLUS, false, l), '+');
    }
    EXPECT_EQ(codepoint(KEY_KPENTER, false, locks(false, true)), 0);   // Enter: the caller's
}

// Nano's home has the keyboard to itself, or padd holds it: no lamp changes, the presses alone count.
TEST(KeyboardText, APressSwitchesALockWithNobodyKeepingTheLamps) {
    Locks l;
    l.fromLamps(false, true, false);
    l.event(EV_KEY, KEY_CAPSLOCK, 1);
    l.event(EV_KEY, KEY_CAPSLOCK, 2);   // held
    l.event(EV_KEY, KEY_CAPSLOCK, 0);
    EXPECT_TRUE(l.caps);
    l.event(EV_KEY, KEY_NUMLOCK, 1);
    l.event(EV_KEY, KEY_NUMLOCK, 0);
    EXPECT_TRUE(l.num);
    l.event(EV_KEY, KEY_CAPSLOCK, 1);
    EXPECT_FALSE(l.caps);
}

// The system keeps the lamps: Linux's console switches one at the press, Android at the release.
TEST(KeyboardText, ALampThatFollowsThePressIsNotCountedTwice) {
    Locks l;
    l.fromLamps(false, true, false);
    l.event(EV_KEY, KEY_CAPSLOCK, 1);
    l.event(EV_LED, LED_CAPSL, 1);
    l.event(EV_KEY, KEY_CAPSLOCK, 0);
    EXPECT_TRUE(l.caps);
    l.event(EV_KEY, KEY_CAPSLOCK, 1);
    l.event(EV_KEY, KEY_CAPSLOCK, 0);
    l.event(EV_LED, LED_CAPSL, 0);
    EXPECT_FALSE(l.caps);
}

TEST(KeyboardText, TheLampsSayHowTheLocksStandAtFirst) {
    Locks l;
    l.fromLamps(true, true, false);    // plugged in, or left so by the game: Caps lit, Num Lock dark
    EXPECT_TRUE(l.caps);
    EXPECT_FALSE(l.num);
    l.fromLamps(false, true, true);
    EXPECT_FALSE(l.caps);
    EXPECT_TRUE(l.num);
    l.fromLamps(false, false, false);  // no Num Lock lamp at all: digits
    EXPECT_TRUE(l.num);
}
