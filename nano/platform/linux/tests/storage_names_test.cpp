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

// Linux's StorageNames (CU-W40-C1-6; ../StorageNames.cpp): the same names as Android's, because
// the image carries them as links (10-android-links.sh, S00base), so the shared respelling in
// NanoLaunch.cpp and NanoRomSeed.cpp works on Linux unchanged.

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "platform/seams/StorageNames.h"

TEST(LinuxStorageNames, TheNamesTheImageLinks) {
    const nanoseam::storage::Names& n = nanoseam::storage::names();
    EXPECT_EQ(std::string(n.internalRaw), "/data/media/0/");
    EXPECT_EQ(std::string(n.internalApp), "/sdcard/");
    EXPECT_EQ(std::string(n.internalStorage), "/storage/emulated/0/");
    auto strings = [](const std::vector<const char*>& v) {
        return std::vector<std::string>(v.begin(), v.end());
    };
    EXPECT_EQ(strings(n.internal),
              (std::vector<std::string>{"/data/media/0/", "/sdcard/", "/storage/emulated/0/"}));
    EXPECT_EQ(strings(n.internalWithSelf),
              (std::vector<std::string>{"/data/media/0/", "/sdcard/", "/storage/emulated/0/",
                                        "/storage/self/primary/"}));
    EXPECT_EQ(std::string(n.volumes), "/storage/");
    EXPECT_EQ(std::string(n.volumesRaw), "/mnt/media_rw/");
    EXPECT_EQ(strings(n.notVolumes), (std::vector<std::string>{"emulated", "self"}));
}
