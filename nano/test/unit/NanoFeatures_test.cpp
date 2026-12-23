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

// NanoFeatures.gen.h: what each platform's build is told. The header is read three times here, once for
// each platform and each in a namespace of its own, whatever platform this program is built for.
#include <gtest/gtest.h>
#include <string.h>

#undef NANO_FEATURES_ANDROID
#undef NANO_FEATURES_LINUX
namespace on_firmware {
#include "NanoFeatures.gen.h"
}

#undef NANO_FEATURES_GEN_H
#undef NANO_FEATURE_PICK
#define NANO_FEATURES_LINUX
namespace on_linux {
#include "NanoFeatures.gen.h"
}

#undef NANO_FEATURES_GEN_H
#undef NANO_FEATURE_PICK
#undef NANO_FEATURES_LINUX
#define NANO_FEATURES_ANDROID
namespace on_android {
#include "NanoFeatures.gen.h"
}

TEST(NanoFeatures, theFirmwareHasEveryCapability) {
    for (bool on : on_firmware::feature::kCapOn) EXPECT_TRUE(on);
}

TEST(NanoFeatures, theFirmwareHidesNoSetting) {
    EXPECT_TRUE(on_firmware::feature::kSettingsOff[0] == nullptr);
    EXPECT_FALSE(on_firmware::feature::settingOff("persist.gammaos.swap.size_mb"));
    EXPECT_FALSE(on_firmware::feature::settingOff(""));
}

TEST(NanoFeatures, swapIsOffInTheAppOnly) {
    EXPECT_TRUE(on_firmware::feature::kSwap);
    EXPECT_TRUE(on_linux::feature::kSwap);
    EXPECT_FALSE(on_android::feature::kSwap);
    EXPECT_FALSE(on_linux::feature::settingOff("persist.gammaos.swap.size_mb"));
    EXPECT_TRUE(on_android::feature::settingOff("persist.gammaos.swap.size_mb"));
}

TEST(NanoFeatures, linuxHidesWhatOnlyAndroidReads) {
    EXPECT_TRUE(on_linux::feature::settingOff("zen_mode"));
    EXPECT_TRUE(on_linux::feature::settingOff("persist.gammaos.drm.force_l3"));
    EXPECT_FALSE(on_linux::feature::settingOff("persist.gammaos.refresh.lock"));
}

TEST(NanoFeatures, aStarStandsForEveryKeyThatStartsSo) {
    EXPECT_TRUE(on_linux::feature::settingOff("persist.gammaos.launch.guard.enabled"));
    EXPECT_TRUE(on_linux::feature::settingOff("persist.gammaos.launch.guard.callers"));
    EXPECT_FALSE(on_firmware::feature::settingOff("persist.gammaos.launch.guard.enabled"));
}

TEST(NanoFeatures, aKeyWithoutAStarIsTheWholeKey) {
    EXPECT_FALSE(on_linux::feature::settingOff("zen_mode_more"));
    EXPECT_FALSE(on_linux::feature::settingOff("zen"));
}

TEST(NanoFeatures, everyPlatformAnswersTheSameCapabilities) {
    EXPECT_EQ(sizeof(on_firmware::feature::kCapOn), sizeof(on_linux::feature::kCapOn));
    EXPECT_EQ(sizeof(on_firmware::feature::kCapOn), sizeof(on_android::feature::kCapOn));
}
