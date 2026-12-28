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

// The firmware's Emulators (platform/firmware/Emulators.cpp) answers "none of my own" wherever Linux
// has a table: the shared code that turns systems off or rewrites them for a platform with defaults of
// its own (OA-55 Q15, parity-02) then does nothing on Android. What a system Nano adds by itself
// starts with comes from the image's systems instead (NanoMenu::imageEmuDefaults, PARITY.md PA-313).

#include <memory>

#include <gtest/gtest.h>

#include "platform/firmware/Emulators.h"

TEST(FirmwareEmulators, NoTableOfItsOwn) {
    const std::unique_ptr<nanoplat::Emulators> e = nanoplat::firmware::makeEmulators();
    ASSERT_TRUE(e != nullptr);
    EXPECT_TRUE(e->imageDefaults().empty());
    EXPECT_TRUE(e->coreOptions().empty());
    EXPECT_TRUE(e->platformSystems().empty());
    EXPECT_TRUE(e->ownEmulators().empty());   // an emulator is an installed app: the catalog is as it was
}

TEST(FirmwareEmulators, TheCatalogCountsThePackageListAlone) {
    const std::unique_ptr<nanoplat::Emulators> e = nanoplat::firmware::makeEmulators();
    EXPECT_TRUE(e->catalogAppReady("org.ppsspp.ppsspp", true));
    EXPECT_FALSE(e->catalogAppReady("org.ppsspp.ppsspp", false));
}
