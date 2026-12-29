// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The SleepNotice module (modules/SleepNotice.h): one banner at the start that found out that a deep
// sleep did not wake, until Nano has shown it, and none at any other start.
#include "gtest/gtest.h"
#include "modules/Battery.h"
#include "modules/SleepNotice.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;

namespace {
const char kToastPath[] = "/storage/.config/thimsy/data/system/nano_prompt/toast.json";

std::string ours(long long gen) { return noticeJson(gen, "deep_sleep_failed", "", 10000); }
}  // namespace

TEST(SleepNotice, SaysOnceThatTheDeviceDidNotWake) {
    Rig rig;
    rig.svc.store().set(sleepnotice::kDeepFailedKey, "1");
    rig.start(makeSleepNoticeModule());
    EXPECT_EQ(rig.svc.store().get(kToastKey), "1");
    EXPECT_EQ(rig.svc.read(kToastPath), ours(1));
    EXPECT_EQ(rig.svc.store().get(sleepnotice::kDeepFailedKey), "1");   // no home has looked
    for (int i = 0; i < 10; ++i) rig.advance(sleepnotice::kAgainMs);
    EXPECT_EQ(rig.svc.store().get(kToastKey), "1");   // it waits, and is not written again
    rig.setKey(sleepnotice::kShownKey, "1");
    EXPECT_EQ(rig.svc.store().get(sleepnotice::kDeepFailedKey), "told");
    rig.svc.store().set(kToastKey, "2");   // a later banner
    for (int i = 0; i < 10; ++i) rig.advance(sleepnotice::kAgainMs);
    EXPECT_EQ(rig.svc.store().get(kToastKey), "2");
}

// The battery ran low in the hang, or the card is full: that notice came before the home was up.
TEST(SleepNotice, AnotherNoticeInItsPlaceDoesNotLoseIt) {
    Rig rig;
    rig.svc.store().set(sleepnotice::kDeepFailedKey, "1");
    rig.start(makeSleepNoticeModule());
    rig.svc.store().set(kToastKey, "2");
    rig.setKey(sleepnotice::kShownKey, "2");   // storage_low, say
    EXPECT_EQ(rig.svc.store().get(sleepnotice::kDeepFailedKey), "1");
    rig.advance(sleepnotice::kAgainMs - 1);
    EXPECT_EQ(rig.svc.store().get(kToastKey), "2");   // its time to be read
    rig.advance(1);
    EXPECT_EQ(rig.svc.store().get(kToastKey), "3");
    EXPECT_EQ(rig.svc.read(kToastPath), ours(3));
    rig.setKey(sleepnotice::kShownKey, "3");
    EXPECT_EQ(rig.svc.store().get(sleepnotice::kDeepFailedKey), "told");
}

TEST(SleepNotice, ASessionStartedAgainDoesNotRepeatIt) {
    Rig rig;
    rig.svc.store().set(sleepnotice::kDeepFailedKey, "told");
    rig.start(makeSleepNoticeModule());
    EXPECT_EQ(rig.svc.store().get(kToastKey), "");
}

TEST(SleepNotice, NothingAtAnOrdinaryStart) {
    Rig rig;
    rig.start(makeSleepNoticeModule());
    rig.setKey(sleepnotice::kShownKey, "1");
    rig.advance(sleepnotice::kAgainMs);
    EXPECT_EQ(rig.svc.store().get(kToastKey), "");
    EXPECT_EQ(rig.svc.store().get(sleepnotice::kDeepFailedKey), "");
}
