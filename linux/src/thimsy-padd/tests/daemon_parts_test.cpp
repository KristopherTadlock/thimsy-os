// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The daemon's decisions that need no kernel:
// a grabbed keyboard's held keys (core/HeldKeys.h).
#include <linux/input.h>

#include <string>
#include <vector>

#include "core/HeldKeys.h"
#include "gtest/gtest.h"
#include "padd_test_util.h"

using namespace padd;
using padd_test::Strings;
using padd_test::fmt;

TEST(HeldKeys, AKeyboardUnpluggedWithKeysHeldLetsThemGo) {
    HeldKeys h;
    h.sent({Dev::Tap, EV_KEY, KEY_DOWN, 1});
    h.sent({Dev::Tap, EV_SYN, SYN_REPORT, 0});
    h.sent({Dev::Tap, EV_KEY, KEY_DOWN, 2});  // its repeat: still down, once
    h.sent({Dev::Tap, EV_KEY, KEY_ENTER, 1});
    // In code order: Enter is 28, Down 108.
    EXPECT_EQ(fmt(h.letGo()), (Strings{"tap KEY_ENTER 0", "tap KEY_DOWN 0", "tap SYN_REPORT 0"}));
    EXPECT_TRUE(h.letGo().empty());  // once
}

TEST(HeldKeys, KeysLetGoAlreadyAreNotSentAgain) {
    HeldKeys h;
    EXPECT_TRUE(h.letGo().empty());
    h.sent({Dev::Tap, EV_KEY, KEY_ENTER, 1});
    h.sent({Dev::Tap, EV_KEY, KEY_ENTER, 0});
    EXPECT_TRUE(h.letGo().empty());
}
