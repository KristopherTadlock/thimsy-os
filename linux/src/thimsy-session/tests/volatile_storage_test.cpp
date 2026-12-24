// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The VolatileStorage module (modules/VolatileStorage.h): the storage_volatile notice, once, after
// Nano's first frame, on a boot whose /storage is S00base's tmpfs, and nothing on any other.
#include <string>

#include "gtest/gtest.h"
#include "modules/Battery.h"
#include "modules/VolatileStorage.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;

namespace {

const char kTmpfs[] = "/dev/root / erofs ro 0 0\ntmpfs /storage tmpfs rw,nosuid,nodev 0 0\n";
const char kToastPath[] = "/storage/.config/thimsy/data/system/nano_prompt/toast.json";

}  // namespace

TEST(VolatileStorage, SaysOnceThatNothingIsKept) {
    Rig rig;
    ASSERT_TRUE(rig.svc.write("/proc/mounts", kTmpfs));
    rig.start(makeVolatileStorageModule());
    ASSERT_TRUE(rig.running("VolatileStorage"));
    rig.setKey(volatilestorage::kFirstFrameKey, "0");
    rig.advance(60000);
    EXPECT_EQ(rig.svc.store().get(kToastKey), "");   // Nano has not drawn: it would take it for an old one
    rig.setKey(volatilestorage::kFirstFrameKey, "1");
    EXPECT_EQ(rig.svc.store().get(kToastKey), "");
    rig.advance(volatilestorage::kDelayMs);
    EXPECT_EQ(rig.svc.store().get(kToastKey), "1");
    EXPECT_EQ(rig.svc.read(kToastPath), noticeJson(1, "storage_volatile", "", 10000));
    // Nano comes back from a game: not said again.
    rig.setKey(volatilestorage::kFirstFrameKey, "0");
    rig.setKey(volatilestorage::kFirstFrameKey, "1");
    rig.advance(60000);
    EXPECT_EQ(rig.svc.store().get(kToastKey), "1");
}

TEST(VolatileStorage, ASessionStartedAgainDoesNotRepeatIt) {
    Rig rig;
    ASSERT_TRUE(rig.svc.write("/proc/mounts", kTmpfs));
    rig.svc.store().set(volatilestorage::kFirstFrameKey, "1");
    rig.start(makeVolatileStorageModule());
    rig.setKey(volatilestorage::kFirstFrameKey, "0");
    rig.setKey(volatilestorage::kFirstFrameKey, "1");
    rig.advance(60000);
    EXPECT_EQ(rig.svc.store().get(kToastKey), "");
}

TEST(VolatileStorage, NothingWithTheDataPartitionMounted) {
    Rig rig;
    ASSERT_TRUE(rig.svc.write("/proc/mounts", "/dev/mmcblk1p4 /storage ext4 rw,noatime 0 0\n"
                                              "tmpfs /storage/x tmpfs rw 0 0\n"));
    rig.start(makeVolatileStorageModule());
    rig.setKey(volatilestorage::kFirstFrameKey, "1");
    rig.advance(60000);
    EXPECT_EQ(rig.svc.store().get(kToastKey), "");
}
