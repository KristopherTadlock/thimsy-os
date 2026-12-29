// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The SleepNotice module (modules/SleepNotice.h): one banner at the start that found out that a deep
// sleep did not wake, and none at any other.
#include "gtest/gtest.h"
#include "modules/Battery.h"
#include "modules/SleepNotice.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;

namespace {
const char kToastPath[] = "/storage/.config/thimsy/data/system/nano_prompt/toast.json";
}

TEST(SleepNotice, SaysOnceThatTheDeviceDidNotWake) {
    Rig rig;
    rig.svc.store().set(sleepnotice::kDeepFailedKey, "1");
    rig.start(makeSleepNoticeModule());
    EXPECT_EQ(rig.svc.store().get(kToastKey), "1");
    EXPECT_EQ(rig.svc.read(kToastPath), noticeJson(1, "deep_sleep_failed", "", 10000));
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
    EXPECT_EQ(rig.svc.store().get(kToastKey), "");
}
