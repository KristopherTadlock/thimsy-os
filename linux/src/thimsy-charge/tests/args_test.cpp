// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-charge's command line (core/Args.h), as thimsy-session's Charge module writes it.
#include <string>
#include <vector>

#include "core/Args.h"
#include "gtest/gtest.h"

using namespace thimsy::charge;

namespace {

bool parse(const std::vector<std::string>& argv, Args* a, std::string* err) {
    std::vector<std::string> full = {"thimsy-charge"};
    full.insert(full.end(), argv.begin(), argv.end());
    return parseArgs(full, a, err);
}

}  // namespace

TEST(Args, Defaults) {
    Args a;
    std::string err;
    ASSERT_TRUE(parse({}, &a, &err));
    EXPECT_EQ(a.rotation, 0);
    EXPECT_EQ(a.powerKey, "");
    EXPECT_EQ(a.card, "");
    EXPECT_EQ(a.config.holdMs, 2000);
    EXPECT_EQ(a.config.unplugMs, 10000);
    EXPECT_EQ(a.config.pollMs, 30000);
    EXPECT_FALSE(a.config.suspend);
    EXPECT_EQ(kExitBoot, 0);
    EXPECT_EQ(kExitPowerOff, 3);
}

TEST(Args, TheSessionsLine) {
    Args a;
    std::string err;
    ASSERT_TRUE(parse({"--rotation", "90", "--power-key", "rk805 pwrkey", "--suspend"}, &a, &err)) << err;
    EXPECT_EQ(a.rotation, 90);
    EXPECT_EQ(a.powerKey, "rk805 pwrkey");
    EXPECT_TRUE(a.config.suspend);
    ASSERT_TRUE(parse({"--card", "/dev/dri/card1", "--screen-ms", "5000", "--hold-ms", "3000", "--unplug-ms", "100",
                       "--poll-ms", "60000"},
                      &a, &err))
        << err;
    EXPECT_EQ(a.card, "/dev/dri/card1");
    EXPECT_EQ(a.config.screenOnMs, 5000);
    EXPECT_EQ(a.config.holdMs, 3000);
    EXPECT_EQ(a.config.unplugMs, 100);
    EXPECT_EQ(a.config.pollMs, 60000);
}

TEST(Args, Refusals) {
    Args a;
    std::string err;
    EXPECT_FALSE(parse({"--rotation", "45"}, &a, &err));
    EXPECT_NE(err.find("--rotation"), std::string::npos);
    EXPECT_FALSE(parse({"--rotation", "360"}, &a, &err));
    EXPECT_FALSE(parse({"--rotation", "-90"}, &a, &err));
    EXPECT_FALSE(parse({"--rotation"}, &a, &err));
    EXPECT_EQ(err, "--rotation needs a value");
    EXPECT_FALSE(parse({"--hold-ms", "50"}, &a, &err));
    EXPECT_FALSE(parse({"--hold-ms", "2s"}, &a, &err));
    EXPECT_FALSE(parse({"--bogus"}, &a, &err));
    EXPECT_EQ(err, "unknown option '--bogus'");
    EXPECT_FALSE(parse({"extra"}, &a, &err));
}
