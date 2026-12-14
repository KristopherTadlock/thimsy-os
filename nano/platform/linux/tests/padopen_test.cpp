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

// Linux's PadOpen (CU-W40-D5-9; ../PadOpen.cpp, ../PadOpenKey.h): the home takes the app padd's
// Launch App asked for from sys.thimsy.padd.open once, clears the key, and starts nothing for a
// request older than kPadOpenFreshMs, malformed, or from the future. A waiting request is seen
// without taking it, and the home's readiness is asked only then.

#include <string>

#include <gtest/gtest.h>

#include <cutils/properties.h>

#include "compat_test_util.h"
#include "platform/linux/PadOpenKey.h"
#include "platform/seams/PadOpen.h"
#include "thimsy/padd_protocol.h"

using compat_test::ScratchDir;
namespace pp = thimsy::padd;

namespace {

class LinuxPadOpen : public ::testing::Test {
 protected:
    ScratchDir dir;
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
    }
    static std::string key() {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get(pp::kPadOpenKey, v, "");
        return v;
    }
};

}  // namespace

TEST_F(LinuxPadOpen, TakesAFreshRequestOnce) {
    EXPECT_FALSE(nanoseam::padopen::take());
    const long long now = nanolinux::padopen::monotonicMs();
    ASSERT_EQ(property_set(pp::kPadOpenKey, pp::padOpenValue(now, "ppsspp").c_str()), 0);
    std::optional<std::string> id = nanoseam::padopen::take();
    ASSERT_TRUE(id);
    EXPECT_EQ(*id, "ppsspp");
    EXPECT_EQ(key(), "");
    EXPECT_FALSE(nanoseam::padopen::take());
}

TEST_F(LinuxPadOpen, AStaleOrBadRequestIsClearedAndStartsNothing) {
    const long long now = nanolinux::padopen::monotonicMs();
    for (const std::string& v : {pp::padOpenValue(now - pp::kPadOpenFreshMs - 1, "ppsspp"), std::string("garbage"),
                                 pp::padOpenValue(now, "Bad Id"), pp::padOpenValue(now + 5000, "ppsspp")}) {
        ASSERT_EQ(property_set(pp::kPadOpenKey, v.c_str()), 0) << v;
        EXPECT_FALSE(nanoseam::padopen::take()) << v;
        EXPECT_EQ(key(), "") << v;
    }
}

// A request waiting is seen without taking it (stack review round 2, M4), a stale one too: take()
// is what clears it.
TEST_F(LinuxPadOpen, PendingReadsTheKeyAndLeavesIt) {
    EXPECT_FALSE(nanoseam::padopen::pending());
    const long long now = nanolinux::padopen::monotonicMs();
    const std::string fresh = pp::padOpenValue(now, "ppsspp");
    ASSERT_EQ(property_set(pp::kPadOpenKey, fresh.c_str()), 0);
    EXPECT_TRUE(nanoseam::padopen::pending());
    EXPECT_TRUE(nanoseam::padopen::pending());
    EXPECT_EQ(key(), fresh);
    EXPECT_EQ(nanoseam::padopen::take().value_or(""), "ppsspp");
    EXPECT_FALSE(nanoseam::padopen::pending());

    const std::string stale = pp::padOpenValue(now - pp::kPadOpenFreshMs - 1, "ppsspp");
    ASSERT_EQ(property_set(pp::kPadOpenKey, stale.c_str()), 0);
    EXPECT_TRUE(nanoseam::padopen::pending());
    EXPECT_EQ(key(), stale);
    EXPECT_FALSE(nanoseam::padopen::take());
    EXPECT_FALSE(nanoseam::padopen::pending());
}

// The home's tick (NanoMenu::padOpenTick): whether it could start an app is asked only while a
// request waits, because asking uses up a launch's one-time waits (isLaunchReady); a home that is
// not ready leaves the request where it is.
TEST_F(LinuxPadOpen, TheHomeIsAskedOnlyWithARequestWaiting) {
    int asked = 0;
    bool ready = false;
    auto home = [&]() { asked++; return ready; };
    EXPECT_FALSE(nanoseam::padopen::takeWhenReady(home));
    EXPECT_FALSE(nanoseam::padopen::takeWhenReady(home));
    EXPECT_EQ(asked, 0);   // the idle home: nothing asked

    const std::string v = pp::padOpenValue(nanolinux::padopen::monotonicMs(), "retroarch");
    ASSERT_EQ(property_set(pp::kPadOpenKey, v.c_str()), 0);
    EXPECT_FALSE(nanoseam::padopen::takeWhenReady(home));
    EXPECT_EQ(asked, 1);
    EXPECT_EQ(key(), v);   // not ready: it waits (and goes stale in take() if that lasts)

    ready = true;
    EXPECT_EQ(nanoseam::padopen::takeWhenReady(home).value_or(""), "retroarch");
    EXPECT_EQ(asked, 2);
    EXPECT_EQ(key(), "");
    EXPECT_FALSE(nanoseam::padopen::takeWhenReady(home));
    EXPECT_EQ(asked, 2);
}

TEST(PadOpenRule, Accept) {
    using nanolinux::padopen::accept;
    EXPECT_EQ(accept("100000 retroarch", 100000).value_or(""), "retroarch");
    EXPECT_EQ(accept("100000 retroarch", 100000 + pp::kPadOpenFreshMs).value_or(""), "retroarch");
    EXPECT_FALSE(accept("100000 retroarch", 100000 + pp::kPadOpenFreshMs + 1));
    EXPECT_EQ(accept("100500 retroarch", 100000).value_or(""), "retroarch");   // within a second ahead
    EXPECT_FALSE(accept("101001 retroarch", 100000));
    EXPECT_FALSE(accept("", 100000));
}
