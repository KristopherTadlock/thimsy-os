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

// System Update's file list, and the watch over Android's flasher (NanoOtaRules.h).

#include "NanoOtaRules.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using nanoota::FlasherWatch;
using nanoota::UpdateFile;

namespace {

UpdateFile file(const std::string& dir, const std::string& name, uint64_t size, int64_t mtime) {
    UpdateFile f;
    f.path = dir + "/" + name;
    f.name = name;
    f.size = size;
    f.mtime = mtime;
    return f;
}

}  // namespace

TEST(OtaRules, AMacsCompanionFileIsNotOffered) {
    EXPECT_TRUE(nanoota::offered("thimsy-57.zip", ".zip"));
    EXPECT_FALSE(nanoota::offered("._thimsy-57.zip", ".zip"));
    EXPECT_TRUE(nanoota::offered("thimsy-linux-0.2.0.update.tar", ".update.tar"));
    EXPECT_FALSE(nanoota::offered("._thimsy-linux-0.2.0.update.tar", ".update.tar"));
    EXPECT_FALSE(nanoota::offered("saves.tar", ".update.tar"));
    EXPECT_FALSE(nanoota::offered(".zip", ".zip"));
    EXPECT_FALSE(nanoota::offered("", ".zip"));
}

TEST(OtaRules, OfTwoFilesWithOneNameAndSizeTheNewerIsListed) {
    // A test package built again keeps its name, and often its size: the one copied last is meant,
    // whichever folder is looked at first.
    const std::vector<UpdateFile> list = nanoota::listed({
            file("/sdcard", "test.zip", 1000, 10),
            file("/sdcard", "other.zip", 1000, 20),
            file("/sdcard/Download", "test.zip", 1000, 30),
            file("/data/gammaos_ota", "test.zip", 2000, 5),
    });
    ASSERT_EQ(3u, list.size());
    EXPECT_EQ("/sdcard/Download/test.zip", list[0].path);
    EXPECT_EQ("/sdcard/other.zip", list[1].path);
    EXPECT_EQ("/data/gammaos_ota/test.zip", list[2].path);   // another size: another package
}

TEST(OtaRules, AFlasherThatEndsIsNoticed) {
    const int64_t gone = FlasherWatch::kGoneMs;
    FlasherWatch w;
    w.start(1000);
    EXPECT_FALSE(w.gone(false, 0, 1100));   // init has not started it yet
    EXPECT_FALSE(w.seen());
    EXPECT_FALSE(w.gone(true, 0, 2000));
    EXPECT_FALSE(w.gone(true, 0, 2000 + 10 * gone));   // slow is not gone
    EXPECT_TRUE(w.seen());
    const int64_t last = 2000 + 10 * gone;
    EXPECT_FALSE(w.gone(false, 0, last + gone));
    EXPECT_TRUE(w.gone(false, 0, last + gone + 1));
}

TEST(OtaRules, AFlasherThatNeverStartsIsNoticed) {
    FlasherWatch w;
    w.start(1000);
    EXPECT_FALSE(w.gone(false, 0, 1000 + FlasherWatch::kGoneMs));
    EXPECT_TRUE(w.gone(false, 0, 1001 + FlasherWatch::kGoneMs));
    EXPECT_FALSE(w.seen());
    w.start(500000);   // Install again
    EXPECT_FALSE(w.gone(false, 0, 500100));
}

TEST(OtaRules, ProgressCountsAsAlive) {
    // Copied to memory it may run outside init's service: its percentage still speaks for it.
    FlasherWatch w;
    w.start(0);
    EXPECT_FALSE(w.gone(false, 10, 50000));
    EXPECT_FALSE(w.gone(false, 11, 109000));
    EXPECT_FALSE(w.gone(false, 11, 109000 + FlasherWatch::kGoneMs));
    EXPECT_TRUE(w.gone(false, 11, 109001 + FlasherWatch::kGoneMs));
}
