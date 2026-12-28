// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The BootEnd module (modules/BootEnd.h): Nano's page faults at the menu's first frame, once a boot.
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "modules/BootEnd.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;

namespace {

// Nano's line as Linux writes it; the tenth number after the name is the major faults.
const std::string kStat = "266 (thimsy-nano) S 201 266 266 0 -1 4194560 9000 12 345 6 80 40 0 0 20 0 21 0 150 0\n";

class BootEndTest : public testing::Test {
 protected:
    void SetUp() override {
        ASSERT_TRUE(rig.svc.write("/run/thimsy/nano.pid", "266\n"));
        ASSERT_TRUE(rig.svc.write("/proc/266/stat", kStat));
    }
    void start() { rig.start(makeBootEndModule()); }
    void menuShown(const char* value = "1") { rig.setKey(bootend::kMenuShownKey, value); }
    int said(const std::string& what) const {
        int n = 0;
        for (const std::string& l : rig.svc.logs) n += l.find(what) != std::string::npos;
        return n;
    }

    Rig rig;
};

}  // namespace

TEST(BootEndRules, MajorFaults) {
    EXPECT_EQ(bootend::majorFaults(kStat), 345);
    EXPECT_EQ(bootend::majorFaults("9 (a b) c) R 1 2 3 4 5 6 7 8 0"), 0);   // brackets in the name
    EXPECT_EQ(bootend::majorFaults("9 (nano) R 1 2 3"), -1);                 // cut short
    EXPECT_EQ(bootend::majorFaults("9 (nano) R 1 2 3 4 5 6 7 8 x"), -1);
    EXPECT_EQ(bootend::majorFaults(""), -1);
}

TEST_F(BootEndTest, SaysNanosFaultsOnceAtTheMenu) {
    start();
    menuShown("0");
    EXPECT_EQ(said("the menu is on the screen"), 0);
    menuShown();
    EXPECT_EQ(said("the menu is on the screen; Nano waited for the card 345 times"), 1);
    menuShown("0");
    menuShown();
    EXPECT_EQ(said("the menu is on the screen"), 1);
}

TEST_F(BootEndTest, ANanoThatHasGoneIsNoNumber) {
    start();
    ASSERT_TRUE(rig.svc.write("/run/thimsy/nano.pid", "267\n"));
    menuShown();
    EXPECT_EQ(said("waited for the card"), 0);
    EXPECT_EQ(said("the menu is on the screen"), 1);
}

TEST_F(BootEndTest, ASessionStartedAgainSaysNothing) {
    rig.svc.store().set(bootend::kMenuShownKey, "1");
    start();
    menuShown("0");
    menuShown();
    EXPECT_EQ(said("the menu is on the screen"), 0);
}
