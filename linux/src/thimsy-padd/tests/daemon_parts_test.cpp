// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The daemon's decisions that need no kernel: when it looks for nodes again (core/ScanPlan.h), the
// rights a hidden node is given back with (core/NodeAccess.h) and a grabbed keyboard's held keys
// (core/HeldKeys.h).
#include <linux/input.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "core/HeldKeys.h"
#include "core/NodeAccess.h"
#include "core/ScanPlan.h"
#include "gtest/gtest.h"
#include "padd_test_util.h"
#include "thimsy/atomic_file.h"

using namespace padd;
using padd_test::Strings;
using padd_test::fmt;

namespace {
constexpr int64_t kSec = 1000 * 1000000LL;
constexpr gid_t kInput = 104;
constexpr gid_t kNoGroup = static_cast<gid_t>(-1);
}  // namespace

TEST(ScanPlan, AReplugUnderTheSameNumberIsSeen) {
    // Both changes wait when padd runs: the new node's scan skips the number, then the old node is
    // found gone.
    ScanPlan p;
    p.scanning();
    p.gone();
    EXPECT_TRUE(p.due());
    p.scanning();
    EXPECT_FALSE(p.due());  // one scan, not one each turn
}

TEST(ScanPlan, AScanAfterTheNodeWentIsEnough) {
    ScanPlan p;
    p.gone();
    p.scanning();
    EXPECT_FALSE(p.due());
}

TEST(ScanPlan, ANodeThatFailsIsLeftAloneForASecond) {
    ScanPlan p;
    EXPECT_EQ(p.nextNs(), -1);
    p.failed("event5", 10 * kSec);
    EXPECT_FALSE(p.due());  // no scan at once, which would open it, fail again and spin
    EXPECT_TRUE(p.waits("event5"));
    EXPECT_FALSE(p.waits("event6"));
    EXPECT_EQ(p.nextNs(), 11 * kSec);
    p.expire(11 * kSec - 1);
    EXPECT_TRUE(p.waits("event5"));
    p.expire(11 * kSec);
    EXPECT_FALSE(p.waits("event5"));
    EXPECT_EQ(p.nextNs(), -1);
}

TEST(ScanPlan, TheEarliestWaitIsNext) {
    ScanPlan p;
    p.failed("event7", 3 * kSec);
    p.failed("event2", 2 * kSec);
    EXPECT_EQ(p.nextNs(), 3 * kSec);
    p.expire(3 * kSec);
    EXPECT_FALSE(p.waits("event2"));
    EXPECT_TRUE(p.waits("event7"));
    EXPECT_EQ(p.nextNs(), 4 * kSec);
}

TEST(NodeAccess, TheKernelsRightsBecomeThePolicys) {
    // A pad plugged in later: padd hid the node before the session's policy reached it.
    const NodeAccess a = givenBack({0600, 0, 0}, kInput);
    EXPECT_EQ(a.mode, 0640u);   // to read: a game must not press its buttons
    EXPECT_EQ(a.uid, 0u);
    EXPECT_EQ(a.gid, kInput);
    // A node an earlier padd had hidden was never seen: the same.
    EXPECT_EQ(givenBack(NodeAccess(), kInput).gid, kInput);
}

TEST(NodeAccess, RightsSomeoneSetAreKept) {
    const NodeAccess policy = givenBack({0640, 0, kInput}, kInput);
    EXPECT_EQ(policy.mode, 0640u);
    EXPECT_EQ(policy.gid, kInput);
    const NodeAccess other = givenBack({0640, 5, 6}, kInput);
    EXPECT_EQ(other.mode, 0640u);
    EXPECT_EQ(other.uid, 5u);
    EXPECT_EQ(other.gid, 6u);
}

TEST(NodeAccess, WithoutTheGroupTheNodeStaysRoots) {
    const NodeAccess a = givenBack({0600, 0, 0}, kNoGroup);
    EXPECT_EQ(a.mode, 0600u);
    EXPECT_EQ(a.gid, 0u);
}

TEST(NodeAccess, IsTheImagesNodePolicy) {
    std::string conf;
    const std::string path = padd_test::linuxDir() + "/board/common/rootfs-overlay/etc/mdev.d/nano.conf";
    ASSERT_TRUE(thimsy::readFile(path, &conf)) << path;
    char line[96];
    snprintf(line, sizeof line, "\ninput/event[0-9]+ root:%s %04o\n", kInputNodeGroup,
             static_cast<unsigned>(kInputNodeMode));
    EXPECT_NE(conf.find(line), std::string::npos) << line;
}

TEST(HeldKeys, AKeyboardUnpluggedWithKeysHeldLetsThemGo) {
    HeldKeys h;
    h.sent({Dev::Tap, EV_KEY, KEY_DOWN, 1});
    h.sent({Dev::Tap, EV_SYN, SYN_REPORT, 0});
    h.sent({Dev::Tap, EV_KEY, KEY_DOWN, 2});  // its repeat: still down, once
    h.sent({Dev::Tap, EV_KEY, KEY_ENTER, 1});
    // In code order: Enter is 28, Down 108.
    EXPECT_EQ(fmt(h.letGo()), (Strings{"tap KEY_ENTER 0", "tap KEY_DOWN 0", "tap SYN_REPORT 0"}));
    EXPECT_TRUE(h.letGo().empty());  // once
}

TEST(HeldKeys, KeysLetGoAlreadyAreNotSentAgain) {
    HeldKeys h;
    EXPECT_TRUE(h.letGo().empty());
    h.sent({Dev::Tap, EV_KEY, KEY_ENTER, 1});
    h.sent({Dev::Tap, EV_KEY, KEY_ENTER, 0});
    EXPECT_TRUE(h.letGo().empty());
}
