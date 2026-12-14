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

// The firmware's PadOpen (platform/firmware/PadOpen.cpp; platform/seams/PadOpen.h, CU-W40-D5-9):
// gammapad starts a Launch App action itself, so Android's home is never asked. The home's tick
// (NanoMenu::padOpenTick, through takeWhenReady) must then ask nothing else either: whether the home
// could start an app is NanoMenu::isLaunchReady(), which starts and uses up the one-time waits for
// the card and for the screens, and asked on every idle tick it left Android's first launch not
// waiting for a card that mounts late (stack review round 2, M4).

#include <optional>
#include <string>

#include <gtest/gtest.h>

#include "platform/seams/PadOpen.h"

TEST(FirmwarePadOpen, NothingIsEverPendingOrTaken) {
    EXPECT_FALSE(nanoseam::padopen::pending());
    EXPECT_FALSE(nanoseam::padopen::take());
}

TEST(FirmwarePadOpen, TheIdleHomeIsNeverAskedWhetherItCouldLaunch) {
    int asked = 0;
    for (int tick = 0; tick < 8; tick++) {
        const std::optional<std::string> id = nanoseam::padopen::takeWhenReady([&asked]() {
            asked++;
            return true;
        });
        EXPECT_FALSE(id);
    }
    EXPECT_EQ(asked, 0);
}
