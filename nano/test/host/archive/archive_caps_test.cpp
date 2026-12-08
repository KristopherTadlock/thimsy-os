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

// Cap::ArchiveBrowsing on Linux when Nano is built with NANO_WITH_ARCHIVE=ON (the catch-up's ARCHIVE
// package, docs/linux/DECISIONS.md CU-ARCHIVE-4). archive.mk builds nano/platform/linux's
// Capabilities.cpp and Settings.cpp with NANO_FEATURE_ARCHIVE, the define archive.cmake adds, so this
// is the answer the image's Nano gives; platform/linux/tests/capabilities_test.cpp checks the same
// rule with the switch off. No marker, device key or runtime key takes part: the File Explorer's
// archive rows follow the build alone.

#include "Capabilities.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <memory>
#include <string>

#include "compat_test_util.h"

using compat_test::ScratchDir;
using nanoplat::Cap;

namespace {

class ArchiveCapabilityTest : public ::testing::Test {
  protected:
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
        features = dir / "features";
        family = dir / "family";
        ASSERT_EQ(mkdir(features.c_str(), 0700), 0);
        ASSERT_EQ(mkdir(family.c_str(), 0700), 0);
        // An empty features folder and family hook: nothing but the build can turn the rule on.
        setenv("THIMSY_FEATURES_DIR", features.c_str(), 1);
        setenv("THIMSY_FAMILY_DIR", family.c_str(), 1);
        setenv("THIMSY_PLANE_LIB", "/nonexistent/libthimsy-plane.so", 1);
        setenv("THIMSY_SHADERS_DIR", "/nonexistent/builtin", 1);
    }
    void TearDown() override {
        unsetenv("THIMSY_FEATURES_DIR");
        unsetenv("THIMSY_FAMILY_DIR");
        unsetenv("THIMSY_PLANE_LIB");
        unsetenv("THIMSY_SHADERS_DIR");
    }

    ScratchDir dir;
    std::string features;
    std::string family;
};

TEST_F(ArchiveCapabilityTest, OnWithTheSwitchsDefine) {
    std::unique_ptr<nanoplat::Capabilities> caps = nanolinux::caps::create();
    ASSERT_TRUE(caps != nullptr);
    EXPECT_TRUE(caps->has(Cap::ArchiveBrowsing));
    // Only ARCHIVE's define was given: the other switches' capabilities stay off.
    EXPECT_FALSE(caps->has(Cap::ManualViewer));
    EXPECT_FALSE(caps->has(Cap::MediaPlayback));
}

TEST_F(ArchiveCapabilityTest, TheRuleIsTheDefineAlone) {
    const nanolinux::caps::Rule* rule = nanolinux::caps::ruleFor(Cap::ArchiveBrowsing);
    ASSERT_TRUE(rule != nullptr);
    EXPECT_EQ(rule->first.source, nanolinux::caps::Source::Define);
    EXPECT_STREQ(rule->first.name, "NANO_FEATURE_ARCHIVE");
    EXPECT_TRUE(rule->first.defined);
    EXPECT_EQ(rule->second.source, nanolinux::caps::Source::None);
}

TEST_F(ArchiveCapabilityTest, AMarkerOfTheSameNameChangesNothing) {
    // A stray marker file is not how this capability turns on (or off).
    FILE* f = fopen((features + "/archive").c_str(), "w");
    ASSERT_TRUE(f != nullptr);
    fclose(f);
    EXPECT_TRUE(nanolinux::caps::create()->has(Cap::ArchiveBrowsing));
}

}  // namespace
