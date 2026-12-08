// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Swap module (modules/Swap.h): a change of persist.gammaos.swap.size_mb runs "D15swap start",
// one run at a time, with one more run when the key changed during it; the start of the session
// runs nothing (rcD's D15swap does at boot). (D15swap itself is tested in linux/tests.)
#include <string>

#include "gtest/gtest.h"
#include "modules/Swap.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;

TEST(Swap, StartRunsNothing) {
    Rig rig;
    rig.svc.store().set(swapfile::kSizeKey, "512");
    rig.start(makeSwapModule());
    ASSERT_TRUE(rig.running("Swap"));
    EXPECT_TRUE(rig.svc.spawned.empty());
}

TEST(Swap, AChangeRunsD15swapOnceAtATime) {
    Rig rig;
    rig.start(makeSwapModule());
    rig.setKey(swapfile::kSizeKey, "512");
    ASSERT_EQ(rig.svc.spawned.size(), 1u);
    EXPECT_EQ(rig.svc.spawned[0].argv,
              (std::vector<std::string>{rig.svc.root() + "/etc/init.d/deferred/D15swap", "start"}));
    EXPECT_EQ(rig.svc.spawned[0].logFile, rig.svc.root() + "/run/thimsy/log/deferred.log");
    // Two changes during the run: one more run afterwards (D15swap reads the key itself).
    rig.setKey(swapfile::kSizeKey, "1024");
    rig.setKey(swapfile::kSizeKey, "256");
    EXPECT_EQ(rig.svc.spawned.size(), 1u);
    rig.svc.store().set(swapfile::kStateKey, "on");   // as D15swap publishes it
    ASSERT_TRUE(rig.svc.finish(0, 0));
    EXPECT_TRUE(rig.svc.logged("D15swap: on"));
    EXPECT_EQ(rig.svc.spawned.size(), 2u);
    ASSERT_TRUE(rig.svc.finish(1, 0));
    EXPECT_EQ(rig.svc.spawned.size(), 2u);
    // Off: the same script; its failure is logged with the state it left.
    rig.setKey(swapfile::kSizeKey, "0");
    rig.svc.store().set(swapfile::kStateKey, "error:not enough space");
    ASSERT_TRUE(rig.svc.finish(2, 1));
    EXPECT_TRUE(rig.svc.logged("D15swap: error:not enough space (exit 1)"));
    EXPECT_TRUE(rig.svc.logged("Virtual Memory 0 MB"));
}

TEST(Swap, AScriptThatCannotStartIsLogged) {
    Rig rig;
    rig.start(makeSwapModule());
    rig.svc.failSpawn = true;
    rig.setKey(swapfile::kSizeKey, "512");
    EXPECT_TRUE(rig.svc.logged("could not run D15swap"));
    rig.svc.failSpawn = false;
    rig.setKey(swapfile::kSizeKey, "256");
    EXPECT_EQ(rig.svc.spawned.size(), 1u);
}
