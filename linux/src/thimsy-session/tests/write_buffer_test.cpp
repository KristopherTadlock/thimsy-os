// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The WriteBuffer module (modules/WriteBuffer.h; CU-W40-D8-6): Nano's request for the write buffer's
// size, applied to the fake root's /proc/sys/vm files by nano/NanoWriteBufferCap.h's rules (the range,
// half as the background part, the background part first when going down), and the answer Nano reads.
#include <string>

#include "NanoWriteBufferCap.h"
#include "gtest/gtest.h"
#include "modules/WriteBuffer.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;
using thimsy::session::writebuffer::Plan;
using thimsy::session::writebuffer::planFor;
namespace wb = android::writebuf;

TEST(WriteBufferPlan, GoingUpTheLimitGoesFirst) {
    const Plan p = planFor("16777216", wb::kIdleCap / 4);
    ASSERT_TRUE(p.ok());
    EXPECT_EQ(p.firstPath, wb::kDirtyBytes);
    EXPECT_EQ(p.firstValue, "16777216");
    EXPECT_EQ(p.secondPath, wb::kDirtyBackgroundBytes);
    EXPECT_EQ(p.secondValue, "8388608");
}

TEST(WriteBufferPlan, GoingDownTheBackgroundPartGoesFirst) {
    const Plan p = planFor("8388608", wb::kIdleCap);
    ASSERT_TRUE(p.ok());
    EXPECT_EQ(p.firstPath, wb::kDirtyBackgroundBytes);
    EXPECT_EQ(p.firstValue, "4194304");
    EXPECT_EQ(p.secondPath, wb::kDirtyBytes);
    EXPECT_EQ(p.secondValue, "8388608");
}

TEST(WriteBufferPlan, AnUnknownSizeNowIsTreatedAsGoingUp) {
    const Plan p = planFor("8388608", -1);
    ASSERT_TRUE(p.ok());
    EXPECT_EQ(p.firstPath, wb::kDirtyBytes);
}

TEST(WriteBufferPlan, OnlyASizeInRangeIsApplied) {
    EXPECT_FALSE(planFor("", -1).ok());
    EXPECT_FALSE(planFor("12M", -1).ok());
    EXPECT_FALSE(planFor("-1", -1).ok());
    EXPECT_FALSE(planFor(std::to_string(wb::kMinCap - 1), -1).ok());
    EXPECT_FALSE(planFor(std::to_string(wb::kMaxCap + 1), -1).ok());
    EXPECT_FALSE(planFor("99999999999999999999999", -1).ok());
    EXPECT_TRUE(planFor(std::to_string(wb::kMinCap), -1).ok());
    EXPECT_TRUE(planFor(std::to_string(wb::kMaxCap), -1).ok());
}

namespace {

// The two files as S00base leaves them at boot (the idle size).
void bootValues(Rig& rig) {
    rig.svc.write(wb::kDirtyBytes, "33554432\n");
    rig.svc.write(wb::kDirtyBackgroundBytes, "16777216\n");
}

std::string applied(Rig& rig) { return rig.svc.store().get(wb::kCapAppliedKey); }

}  // namespace

TEST(WriteBufferModule, NothingAskedChangesNothing) {
    Rig rig;
    bootValues(rig);
    rig.start(thimsy::session::makeWriteBufferModule());
    ASSERT_TRUE(rig.running("WriteBuffer"));
    EXPECT_EQ(rig.svc.read(wb::kDirtyBytes), "33554432\n");
    EXPECT_EQ(applied(rig), "");
}

TEST(WriteBufferModule, NanosRequestIsWrittenAndAnswered) {
    Rig rig;
    bootValues(rig);
    rig.start(thimsy::session::makeWriteBufferModule());
    rig.setKey(wb::kCapRequestKey, "8388608");
    EXPECT_EQ(rig.svc.read(wb::kDirtyBytes), "8388608");
    EXPECT_EQ(rig.svc.read(wb::kDirtyBackgroundBytes), "4194304");
    EXPECT_EQ(applied(rig), "8388608");
    rig.setKey(wb::kCapRequestKey, "33554432");
    EXPECT_EQ(rig.svc.read(wb::kDirtyBytes), "33554432");
    EXPECT_EQ(rig.svc.read(wb::kDirtyBackgroundBytes), "16777216");
    EXPECT_EQ(applied(rig), "33554432");
}

TEST(WriteBufferModule, ARequestStandingAtStartIsApplied) {
    // The session restarted while Nano had a size asked: applied again.
    Rig rig;
    bootValues(rig);
    rig.svc.store().set(wb::kCapRequestKey, "12582912");
    rig.start(thimsy::session::makeWriteBufferModule());
    EXPECT_EQ(rig.svc.read(wb::kDirtyBytes), "12582912");
    EXPECT_EQ(applied(rig), "12582912");
}

TEST(WriteBufferModule, ARefusedRequestLeavesTheFilesAlone) {
    Rig rig;
    bootValues(rig);
    rig.start(thimsy::session::makeWriteBufferModule());
    rig.setKey(wb::kCapRequestKey, "1048576");   // 1 MiB, under the range
    EXPECT_EQ(rig.svc.read(wb::kDirtyBytes), "33554432\n");
    EXPECT_EQ(applied(rig), "");
    EXPECT_TRUE(rig.svc.logged("refused"));
}

TEST(WriteBufferModule, AFailedWriteIsAnsweredAndLoggedOnce) {
    Rig rig;   // no /proc/sys/vm files: the writes fail
    rig.start(thimsy::session::makeWriteBufferModule());
    rig.setKey(wb::kCapRequestKey, "8388608");
    EXPECT_EQ(applied(rig), "error:8388608");
    rig.setKey(wb::kCapRequestKey, "12582912");
    EXPECT_EQ(applied(rig), "error:12582912");
    int told = 0;
    for (const std::string& l : rig.svc.logs) {
        if (l.find("cannot set") != std::string::npos) ++told;
    }
    EXPECT_EQ(told, 1);
    // Once the files are there again, it works and the next failure is told again.
    bootValues(rig);
    rig.setKey(wb::kCapRequestKey, "8388608");
    EXPECT_EQ(applied(rig), "8388608");
}

TEST(WriteBufferModule, TheSameSizeAskedAgainAfterAFailureIsTriedAgain) {
    // Nano's retry (nano/platform/linux/WriteBuffer.cpp) writes the size it still wants, the same
    // value: it must reach the module, or one failed write is final until the size changes.
    Rig rig;   // no /proc/sys/vm files: the writes fail
    rig.start(thimsy::session::makeWriteBufferModule());
    rig.setKey(wb::kCapRequestKey, "8388608");
    ASSERT_EQ(applied(rig), "error:8388608");
    rig.setKey(wb::kCapRequestKey, "8388608");   // still failing: asked for again each time
    EXPECT_EQ(applied(rig), "error:8388608");
    bootValues(rig);
    rig.setKey(wb::kCapRequestKey, "8388608");
    EXPECT_EQ(rig.svc.read(wb::kDirtyBytes), "8388608");
    EXPECT_EQ(rig.svc.read(wb::kDirtyBackgroundBytes), "4194304");
    EXPECT_EQ(applied(rig), "8388608");
    // Applied: a write of the same value is no news again.
    rig.svc.write(wb::kDirtyBytes, "33554432\n");
    rig.setKey(wb::kCapRequestKey, "8388608");
    EXPECT_EQ(rig.svc.read(wb::kDirtyBytes), "33554432\n");
}
