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

// nano/NanoSoc.h: the chips whose display Nano must treat differently at boot, by the names the
// supported devices give (device_profiles_plan.md section 4, HOTKEYS.md).

#include "NanoSoc.h"

#include <gtest/gtest.h>

namespace ns = android::nanosoc;

TEST(NanoSoc, UnisocDevices) {
    EXPECT_TRUE(ns::isUnisoc("ums9620"));  // T820: RG Cube, RG556, RG406H/V, RG476H, RG Slide
    EXPECT_TRUE(ns::isUnisoc("ums512"));   // T618: RG405M/V, RG505
    EXPECT_TRUE(ns::isUnisoc("sc9863a"));
    EXPECT_FALSE(ns::isQualcomm("ums9620", "ums9620_1h10"));
}

TEST(NanoSoc, QualcommByCodeName) {
    EXPECT_TRUE(ns::isQualcomm("bengal", ""));  // Mangmi Air X
    EXPECT_TRUE(ns::isQualcomm("parrot", ""));  // Retroid Pocket Classic
    EXPECT_TRUE(ns::isQualcomm("kona", ""));    // Retroid Pocket 5, Mini, Flip 2
    EXPECT_TRUE(ns::isQualcomm("taro", ""));    // AYANEO Pocket DMG
    EXPECT_TRUE(ns::isQualcomm("kalama", ""));  // AYANEO Pocket S
    EXPECT_TRUE(ns::isQualcomm("sdm845", ""));
    EXPECT_TRUE(ns::isQualcomm("sm6150", ""));
    EXPECT_FALSE(ns::isUnisoc("parrot"));
}

// A chip newer than the list is known by its hardware name.
TEST(NanoSoc, QualcommWithAnUnknownCodeName) {
    EXPECT_TRUE(ns::isQualcomm("pineapple", "qcom"));
    EXPECT_TRUE(ns::isQualcomm("sun", "qcom"));
    EXPECT_TRUE(ns::isQualcomm("", "qcom"));
}

// Allwinner's hardware names start with "sun", as one of Qualcomm's code names does.
TEST(NanoSoc, TheOthersTakeTheScreenEarly) {
    const char* const others[][2] = {
        {"ceres", "sun50iw10p1"},  // A133P: TrimUI Brick, MagicX
        {"rk356x", "rk30board"},   // RG DS
        {"mt6789", "mt6789"},      // Helio G99
        {"mt6893", "mt6893"},      // Dimensity 1100
        {"mt6897", "mt6897"},      // Dimensity 8300: RG557, RG477M/V
        {"", ""},
    };
    for (const auto& o : others) {
        EXPECT_FALSE(ns::isQualcomm(o[0], o[1])) << o[0];
        EXPECT_FALSE(ns::isUnisoc(o[0])) << o[0];
    }
}
