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

#include <gtest/gtest.h>

#include "NanoNetPoll.h"

using namespace android::nanonetpoll;

TEST(NanoNetPoll, LooksAtOnceThenEveryTwoSeconds) {
    Pace p;
    EXPECT_TRUE(p.due(500, false));
    p.looked(600, true);
    EXPECT_FALSE(p.due(2599, true));
    EXPECT_TRUE(p.due(2600, true));
}

// wpa_supplicant or bluetoothctl that does not answer: a look of 9 s was followed by the next one at once.
TEST(NanoNetPoll, ASlowLookIsFollowedByAPause) {
    Pace p;
    const int64_t began = 10000, ended = 19000;
    ASSERT_TRUE(p.due(began, true));
    p.looked(ended, true);
    EXPECT_FALSE(p.due(ended, true));
    EXPECT_TRUE(p.due(ended + 2000, true));
}

TEST(NanoNetPoll, LooksLessOftenWhileIdle) {
    Pace p;
    p.looked(0, false);
    EXPECT_FALSE(p.due(3999, false));
    EXPECT_TRUE(p.due(4000, false));
    p.looked(4000, false);
    EXPECT_FALSE(p.due(11999, false));
    EXPECT_TRUE(p.due(12000, false));
    p.looked(12000, false);
    EXPECT_FALSE(p.due(19999, false));
    // The player is back, or opens the Wi-Fi screen: no wait for the rest.
    EXPECT_TRUE(p.due(12100, true));
    p.looked(12200, true);
    EXPECT_FALSE(p.due(12300, true));
    EXPECT_TRUE(p.due(14200, false));
}

// Connected, and one look times out: the icon went and Network Status said not connected.
TEST(NanoNetPoll, OneUnansweredLookKeepsTheLastState) {
    Unanswered u;
    EXPECT_FALSE(u.keepLast(true));
    EXPECT_TRUE(u.keepLast(false));
    EXPECT_FALSE(u.keepLast(true));
}

TEST(NanoNetPoll, AServiceThatStaysSilentIsUnknown) {
    Unanswered u;
    EXPECT_TRUE(u.keepLast(false));
    EXPECT_TRUE(u.keepLast(false));
    EXPECT_FALSE(u.keepLast(false));
    EXPECT_FALSE(u.keepLast(false));
    // It answers again, and the next miss is held as the first was.
    EXPECT_FALSE(u.keepLast(true));
    EXPECT_TRUE(u.keepLast(false));
}

TEST(NanoNetPoll, BluetoothShowsTheChoiceUntilTheRadioFollows) {
    EXPECT_EQ(btChoice(true, true, true, false), BtChoice::Stands);
    EXPECT_EQ(btChoice(true, false, true, true), BtChoice::Stands);
    EXPECT_EQ(btChoice(true, true, true, true), BtChoice::Reached);
    EXPECT_EQ(btChoice(true, false, true, false), BtChoice::Reached);
    EXPECT_EQ(btChoice(false, true, true, false), BtChoice::None);
}

// The radio starts and does not answer yet: the choice stands, and is not taken for reached.
TEST(NanoNetPoll, BluetoothThatDoesNotAnswerLeavesTheChoice) {
    EXPECT_EQ(btChoice(true, true, false, true), BtChoice::Stands);
    EXPECT_EQ(btChoice(true, false, false, false), BtChoice::Stands);
    EXPECT_EQ(btChoice(false, true, false, false), BtChoice::None);
}

// Wi-Fi turned on, the radio follows after 4 s: the look at 2 s said "Wi-Fi is off. Press X to turn it on."
TEST(NanoNetPoll, ALookDuringAWifiSwitchDoesNotTellTheRadio) {
    EXPECT_FALSE(tellsWifiRadio(true, true, 1, 1));   // under way as it began, done by its end or not
    EXPECT_FALSE(tellsWifiRadio(false, false, 1, 1));
    EXPECT_TRUE(tellsWifiRadio(true, false, 0, 0));
    EXPECT_TRUE(tellsWifiRadio(true, false, 1, 1));   // an earlier switch, long done
}

// The look reads "off", then waits seconds for bluetoothctl. Meanwhile the player turns Wi-Fi on and the radio
// follows: no switch is under way at either end of the look.
TEST(NanoNetPoll, AWifiSwitchWithinOneLookDoesNotLetItTell) {
    EXPECT_FALSE(tellsWifiRadio(true, false, 0, 1));
    EXPECT_FALSE(tellsWifiRadio(true, false, 4, 6));   // on and off again
}
