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

// NanoMenuBackdrop.h: when the blurred home behind the ES-DE menu is taken again.

#include "NanoMenuBackdrop.h"

#include <gtest/gtest.h>

using android::menubackdrop::Keep;
using android::menubackdrop::View;

namespace {

View home() {
    View v;
    v.w = 640; v.h = 480;
    v.port[2] = 640; v.port[3] = 480;
    v.turn[0] = v.turn[3] = 1.0f;
    v.theme = 1; v.system = 2; v.game = 0;
    return v;
}

}  // namespace

TEST(MenuBackdrop, ScrollingTheMenuOverAStillHomeTakesItOnceASecond) {
    Keep k;
    int taken = 0;
    for (int64_t t = 5000; t < 8000; t += 16)
        if (k.due(home(), false, t)) { k.taken(home(), false, t); taken++; }
    EXPECT_EQ(3, taken);
}

TEST(MenuBackdrop, AMovingHomeIsTakenTenTimesASecondAndOnceMoreWhenItStops) {
    Keep k;
    int taken = 0;
    for (int64_t t = 0; t < 1000; t += 20)
        if (k.due(home(), true, t)) { k.taken(home(), true, t); taken++; }
    EXPECT_EQ(10, taken);
    EXPECT_TRUE(k.due(home(), false, 1000));   // the slide's last frame, not one before it
    k.taken(home(), false, 1000);
    EXPECT_FALSE(k.due(home(), false, 1016));
}

TEST(MenuBackdrop, WhateverChangesBelowTakesItAtOnce) {
    Keep k;
    k.taken(home(), false, 0);
    ASSERT_FALSE(k.due(home(), false, 1));
    auto changed = [&](void (*change)(View&)) {
        View v = home();
        change(v);
        return k.due(v, false, 1);
    };
    EXPECT_TRUE(changed([](View& v) { v.theme++; }));          // another theme, variant or colours
    EXPECT_TRUE(changed([](View& v) { v.w = 1920; }));         // the menu went to a monitor
    EXPECT_TRUE(changed([](View& v) { v.port[1] = 8; }));
    EXPECT_TRUE(changed([](View& v) { v.turn[0] = -1.0f; }));  // the picture was turned
    EXPECT_TRUE(changed([](View& v) { v.system = 3; }));
    EXPECT_TRUE(changed([](View& v) { v.game = 1; }));
    EXPECT_TRUE(changed([](View& v) { v.gamelist = true; }));
    EXPECT_TRUE(changed([](View& v) { v.overApp = true; }));
}

TEST(MenuBackdrop, AClosedMenuStartsWithANewPicture) {
    Keep k;
    EXPECT_TRUE(k.due(home(), false, 0));
    k.taken(home(), false, 0);
    k.forget();
    EXPECT_FALSE(k.have());
    EXPECT_TRUE(k.due(home(), false, 1));
}
