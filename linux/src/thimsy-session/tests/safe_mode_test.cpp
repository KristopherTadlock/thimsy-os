// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The SafeMode module (modules/SafeMode.h): reboot:safe stores the one-boot flag and asks for the
// reboot; the next start moves it to sys.thimsy.safe_mode=1 (REG-SESSION's shared key) and clears
// it, so the boot after is normal; a respawned session keeps the run key; the built-in reboot is
// untouched.
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "modules/SafeMode.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;

TEST(SafeMode, RebootSafeStoresTheFlagAndReboots) {
    Rig rig;
    rig.start(makeSafeModeModule());
    ASSERT_TRUE(rig.running("SafeMode"));
    EXPECT_EQ(rig.svc.store().get(safemode::kKey), "");
    EXPECT_EQ(rig.ask("12:reboot:safe"), "ok");
    EXPECT_EQ(rig.svc.store().get(safemode::kNextKey), "1");
    EXPECT_EQ(rig.svc.requests, (std::vector<std::string>{"reboot"}));
    EXPECT_EQ(rig.svc.store().get(safemode::kKey), "");   // not this boot
    // The built-in reboot is not the module's, and other bodies under it are refused.
    EXPECT_EQ(rig.ask("reboot"), "builtin:reboot");
    EXPECT_EQ(rig.ask("reboot:safely"), "parse:reboot takes no argument");
    EXPECT_EQ(rig.ask("reboot:safe:x"), "error:reboot:safe takes no argument");
}

TEST(SafeMode, TheNextBootIsSafeAndTheOneAfterIsNot) {
    {
        Rig rig;   // the boot after reboot:safe
        rig.svc.store().set(safemode::kNextKey, "1");
        rig.start(makeSafeModeModule());
        EXPECT_EQ(rig.svc.store().get(safemode::kKey), "1");
        EXPECT_EQ(rig.svc.store().get(safemode::kNextKey), "");
        EXPECT_TRUE(rig.svc.logged("kmsg SafeMode: safe mode"));
    }
    {
        Rig rig;   // the boot after that: /run is empty, the flag is gone
        rig.start(makeSafeModeModule());
        EXPECT_EQ(rig.svc.store().get(safemode::kKey), "");
    }
}

TEST(SafeMode, ARespawnedSessionKeepsIt) {
    Rig rig;
    rig.svc.store().set(safemode::kKey, "1");   // the run key the first session wrote
    rig.start(makeSafeModeModule());
    EXPECT_EQ(rig.svc.store().get(safemode::kKey), "1");
    EXPECT_TRUE(rig.svc.logged("safe mode (this boot)"));
}
