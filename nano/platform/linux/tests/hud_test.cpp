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

// The HUD seam's Linux side (platform/seams/Hud.h, parity-08; ../Hud.cpp over ../HudKeys.h): the
// session's sys.thimsy.hud.* keys, one step per change of a kind's step count (or of its level
// where no count was written), volume first, the first call only recording. The session is another
// process: its writes come through a second ConfigStore on the same roots, which is how a step at
// a limit (the same level rewritten) reaches Nano.

#include <stdio.h>

#include <map>
#include <memory>
#include <string>

#include <gtest/gtest.h>

#include <cutils/properties.h>
#include <thimsy/config.h>

#include "compat_test_util.h"
#include "platform/linux/HudKeys.h"
#include "platform/seams/Hud.h"

namespace hud = nanoseam::hud;
using compat_test::ScratchDir;

namespace {

class LinuxHud : public ::testing::Test {
 protected:
    ScratchDir dir;
    std::unique_ptr<thimsy::ConfigStore> session;   // thimsy-session's own store
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
        session = thimsy::ConfigStore::open({dir / "persist.props", dir / "run"}, &err);
        ASSERT_TRUE(session != nullptr) << err;
        hud::Step step;
        while (hud::take(&step)) {}   // the seam's state is the process's: start from this store
    }
    // As Session::writeHudStep: the level, then the count one higher.
    void sessionStep(const char* levelKey, const char* stepsKey, const std::string& level) {
        ASSERT_TRUE(session->set(levelKey, level));
        long long n = 0;
        const std::string was = session->get(stepsKey);
        if (!was.empty()) n = std::stoll(was);
        ASSERT_TRUE(session->set(stepsKey, std::to_string(n + 1)));
    }
};

// The rule alone, over a map: a fresh tracker each test.
struct FakeKeys {
    std::map<std::string, std::string> keys;
    void operator()(const char* key, char* buf, size_t size) const {
        auto it = keys.find(key);
        snprintf(buf, size, "%s", it == keys.end() ? "" : it->second.c_str());
    }
};

bool takeFrom(nanolinux::hud::Tracker& t, const FakeKeys& keys, hud::Step* step) {
    return t.take(keys, step);
}

}  // namespace

TEST(HudKeys, TheFirstCallOnlyRecords) {
    nanolinux::hud::Tracker t;
    FakeKeys k;
    k.keys[hud::kVolumeKey] = "60";
    k.keys[hud::kVolumeStepKey] = "4";
    hud::Step step;
    EXPECT_FALSE(takeFrom(t, k, &step));   // a level an earlier game left: no bar at the next park
    EXPECT_FALSE(takeFrom(t, k, &step));
    k.keys[hud::kVolumeKey] = "65";
    k.keys[hud::kVolumeStepKey] = "5";
    ASSERT_TRUE(takeFrom(t, k, &step));
    EXPECT_TRUE(step.kind == hud::Step::Kind::Volume);
    EXPECT_EQ(step.value, 65);
    EXPECT_FALSE(takeFrom(t, k, &step));
}

TEST(HudKeys, TheCountIsTheStep) {
    nanolinux::hud::Tracker t;
    FakeKeys k;
    k.keys[hud::kVolumeKey] = "100";
    k.keys[hud::kVolumeStepKey] = "9";
    hud::Step step;
    EXPECT_FALSE(takeFrom(t, k, &step));
    // Volume Up at 100: the same level, a new count. A step.
    k.keys[hud::kVolumeStepKey] = "10";
    ASSERT_TRUE(takeFrom(t, k, &step));
    EXPECT_EQ(step.value, 100);
    // The level written, its count not yet (the session between its two writes): no step until the
    // count comes, and then one step, with the new level.
    k.keys[hud::kVolumeKey] = "95";
    EXPECT_FALSE(takeFrom(t, k, &step));
    k.keys[hud::kVolumeStepKey] = "11";
    ASSERT_TRUE(takeFrom(t, k, &step));
    EXPECT_EQ(step.value, 95);
    EXPECT_FALSE(takeFrom(t, k, &step));
    // A session started again whose count went back: a different count is still a step.
    k.keys[hud::kVolumeStepKey] = "1";
    EXPECT_TRUE(takeFrom(t, k, &step));
}

TEST(HudKeys, NoCountMeansTheLevel) {
    // The headless scenarios write the level alone: a changed level is the step.
    nanolinux::hud::Tracker t;
    FakeKeys k;
    hud::Step step;
    EXPECT_FALSE(takeFrom(t, k, &step));
    k.keys[hud::kBrightnessKey] = "126";
    ASSERT_TRUE(takeFrom(t, k, &step));
    EXPECT_TRUE(step.kind == hud::Step::Kind::Brightness);
    EXPECT_EQ(step.value, 126);
    EXPECT_FALSE(takeFrom(t, k, &step));
    // Out of range, or not a number: no step.
    k.keys[hud::kBrightnessKey] = "0";
    EXPECT_FALSE(takeFrom(t, k, &step));
    k.keys[hud::kBrightnessKey] = "12x";
    EXPECT_FALSE(takeFrom(t, k, &step));
    k.keys[hud::kVolumeKey] = "101";
    EXPECT_FALSE(takeFrom(t, k, &step));
}

TEST(HudKeys, VolumeFirstThenBrightness) {
    nanolinux::hud::Tracker t;
    FakeKeys k;
    hud::Step step;
    EXPECT_FALSE(takeFrom(t, k, &step));
    k.keys[hud::kBrightnessKey] = "126";
    k.keys[hud::kBrightnessStepKey] = "1";
    k.keys[hud::kVolumeKey] = "70";
    k.keys[hud::kVolumeStepKey] = "1";
    ASSERT_TRUE(takeFrom(t, k, &step));
    EXPECT_TRUE(step.kind == hud::Step::Kind::Volume);
    EXPECT_EQ(step.value, 70);
    ASSERT_TRUE(takeFrom(t, k, &step));
    EXPECT_TRUE(step.kind == hud::Step::Kind::Brightness);
    EXPECT_EQ(step.value, 126);
    EXPECT_FALSE(takeFrom(t, k, &step));
}

TEST_F(LinuxHud, AnotherWritersStepsAreReportedOnce) {
    EXPECT_TRUE(hud::present());
    hud::Step step;
    sessionStep(hud::kVolumeKey, hud::kVolumeStepKey, "65");
    ASSERT_TRUE(compat_test::eventually([&] { return hud::take(&step); }));
    EXPECT_TRUE(step.kind == hud::Step::Kind::Volume);
    EXPECT_EQ(step.value, 65);
    EXPECT_FALSE(hud::take(&step));
    sessionStep(hud::kBrightnessKey, hud::kBrightnessStepKey, "126");
    ASSERT_TRUE(compat_test::eventually([&] { return hud::take(&step); }));
    EXPECT_TRUE(step.kind == hud::Step::Kind::Brightness);
    EXPECT_EQ(step.value, 126);
    EXPECT_FALSE(hud::take(&step));
}

TEST_F(LinuxHud, AStepAtTheLimitFromAnotherWriterIsAStep) {
    hud::Step step;
    sessionStep(hud::kVolumeKey, hud::kVolumeStepKey, "100");
    ASSERT_TRUE(compat_test::eventually([&] { return hud::take(&step); }));
    EXPECT_EQ(step.value, 100);
    // Volume Up at 100: the session rewrites "100", which moves no serial in this process; the
    // count does.
    sessionStep(hud::kVolumeKey, hud::kVolumeStepKey, "100");
    ASSERT_TRUE(compat_test::eventually([&] { return hud::take(&step); }));
    EXPECT_TRUE(step.kind == hud::Step::Kind::Volume);
    EXPECT_EQ(step.value, 100);
    // The same at brightness's floor.
    sessionStep(hud::kBrightnessKey, hud::kBrightnessStepKey, "1");
    ASSERT_TRUE(compat_test::eventually([&] { return hud::take(&step); }));
    sessionStep(hud::kBrightnessKey, hud::kBrightnessStepKey, "1");
    ASSERT_TRUE(compat_test::eventually([&] { return hud::take(&step); }));
    EXPECT_TRUE(step.kind == hud::Step::Kind::Brightness);
    EXPECT_EQ(step.value, 1);
    EXPECT_FALSE(hud::take(&step));
}

TEST_F(LinuxHud, OwnSetsAreStepsToo) {
    // The headless scenarios set the level alone in Nano's own process.
    hud::Step step;
    ASSERT_EQ(property_set(hud::kVolumeKey, "40"), 0);
    ASSERT_TRUE(hud::take(&step));
    EXPECT_EQ(step.value, 40);
    EXPECT_FALSE(hud::take(&step));
}
