// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The FactoryReset module (modules/FactoryReset.h): factory-reset writes the flag S00base acts on
// and asks for the reboot; it refuses an argument and a /storage that is not the data partition;
// a flag still there at start is reported. (S00base's erase is tested in linux/tests.)
#include <unistd.h>

#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "modules/FactoryReset.h"
#include "session_sys_fake.h"
#include "thimsy/atomic_file.h"

using namespace sessionsys_test;

TEST(FactoryResetRules, MountType) {
    const std::string mounts =
        "/dev/root / erofs ro,relatime 0 0\n"
        "tmpfs /run tmpfs rw,nosuid,nodev 0 0\n"
        "/dev/mmcblk1p4 /storage ext4 rw,noatime 0 0\n"
        "/dev/mmcblk1p6 /storage/9602-C755 exfat rw 0 0\n";
    EXPECT_EQ(factoryreset::mountType(mounts, "/storage"), "ext4");
    EXPECT_EQ(factoryreset::mountType(mounts, "/run"), "tmpfs");
    EXPECT_EQ(factoryreset::mountType(mounts, "/data"), "");
    // A later mount on the same point hides the earlier one.
    EXPECT_EQ(factoryreset::mountType(mounts + "tmpfs /storage tmpfs rw 0 0\n", "/storage"), "tmpfs");
    EXPECT_EQ(factoryreset::mountType("", "/storage"), "");
}

TEST(FactoryReset, WritesTheFlagAndReboots) {
    Rig rig;
    ASSERT_TRUE(rig.svc.write("/proc/mounts", "/dev/mmcblk1p4 /storage ext4 rw,noatime 0 0\n"));
    ASSERT_TRUE(rig.svc.write("/storage/.config/thimsy/keep", "x\n"));
    rig.start(makeFactoryResetModule());
    ASSERT_TRUE(rig.running("FactoryReset"));
    EXPECT_FALSE(rig.svc.exists(factoryreset::kFlag));
    EXPECT_EQ(rig.ask("9:factory-reset"), "ok");
    EXPECT_EQ(rig.svc.read(factoryreset::kFlag), "erase-2\n");   // S00base's RESET_ORDER
    EXPECT_EQ(rig.svc.requests, (std::vector<std::string>{"reboot"}));
    // The session erases nothing itself: S00base does, at the next boot.
    EXPECT_EQ(rig.svc.read("/storage/.config/thimsy/keep"), "x\n");
    EXPECT_TRUE(rig.svc.logged("kmsg FactoryReset: factory reset requested"));
}

// A full data partition: the file cannot be written (here its temp file goes before the rename), a link
// still can.
TEST(FactoryReset, AFullDataPartitionTakesTheOrderAsALink) {
    Rig rig;
    ASSERT_TRUE(rig.svc.write("/proc/mounts", "/dev/mmcblk1p4 /storage ext4 rw,noatime 0 0\n"));
    ASSERT_TRUE(rig.svc.write("/storage/.config/thimsy/keep", "x\n"));
    rig.start(makeFactoryResetModule());
    setAtomicWriteTestHook([](const char* temp) { ::unlink(temp); });
    const std::string first = rig.ask("9:factory-reset");
    const std::string again = rig.ask("10:factory-reset");   // over the link that is there
    setAtomicWriteTestHook(nullptr);
    EXPECT_EQ(first, "ok");
    EXPECT_EQ(again, "ok");
    char target[32] = {};
    const std::string flag = rig.svc.root() + factoryreset::kFlag;
    ASSERT_GT(::readlink(flag.c_str(), target, sizeof target - 1), 0);
    EXPECT_STREQ(target, "erase-2");   // S00base's RESET_ORDER
    EXPECT_EQ(rig.svc.requests, (std::vector<std::string>{"reboot", "reboot"}));
}

TEST(FactoryReset, RefusesWithoutTheDataPartition) {
    Rig rig;
    ASSERT_TRUE(rig.svc.write("/proc/mounts", "tmpfs /storage tmpfs rw,nosuid,nodev 0 0\n"));
    rig.start(makeFactoryResetModule());
    EXPECT_EQ(rig.ask("1:factory-reset"), "error:the data partition is not mounted");
    EXPECT_FALSE(rig.svc.exists(factoryreset::kFlag));
    EXPECT_TRUE(rig.svc.requests.empty());
    // Nothing mounted on /storage at all.
    ASSERT_TRUE(rig.svc.write("/proc/mounts", "/dev/root / erofs ro 0 0\n"));
    EXPECT_EQ(rig.ask("2:factory-reset"), "error:the data partition is not mounted");
}

TEST(FactoryReset, RefusesAnArgument) {
    Rig rig;
    rig.start(makeFactoryResetModule());
    EXPECT_EQ(rig.ask("factory-reset:now"), "error:factory-reset takes no argument");
    EXPECT_FALSE(rig.svc.exists(factoryreset::kFlag));
    EXPECT_EQ(rig.ask("factory-resets"), "parse:unknown request 'factory-resets'");
}

TEST(FactoryReset, AFlagLeftAtStartIsReported) {
    Rig rig;
    ASSERT_TRUE(rig.svc.write(factoryreset::kFlag, factoryreset::kOrder));
    rig.start(makeFactoryResetModule());
    EXPECT_TRUE(rig.svc.logged("S00base did not erase the settings"));
    EXPECT_TRUE(rig.svc.exists(factoryreset::kFlag));   // S00base's to act on or drop
}
