/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// thimsy-pad-shell (padshell/PadShell.h; PADD-ACTIONS, W40-D5c, CU-W40-D5-10): Run Shell Command
// through the shell gate. A command the gate refuses ends with 127 and is counted; a setprop is
// routed; an allow-listed shape runs under sh with its own exit code; no command is 2.
#include "padshell/PadShell.h"

#include <unistd.h>

#include <map>
#include <string>
#include <vector>

#include "ShellGate.h"
#include "gtest/gtest.h"

using namespace nanolinux;

namespace {

class PadShellTest : public ::testing::Test {
 protected:
    void SetUp() override {
        shellgate::resetForTests();
        shellgate::Routes r;
        r.setProperty = [this](const std::string& k, const std::string& v) {
            sets.push_back(k + "=" + v);
            return true;
        };
        r.getProperty = [](const std::string&, const std::string& def) { return def; };
        shellgate::setRoutes(r);
    }
    void TearDown() override { shellgate::resetForTests(); }

    std::vector<std::string> sets;
};

}  // namespace

TEST_F(PadShellTest, ARefusedCommandEndsWith127AndRunsNothing) {
    const unsigned before = shellgate::refusalCount();
    EXPECT_EQ(padshell::run("touch /tmp/thimsy-pad-shell-test-should-not-exist"), 127);
    EXPECT_EQ(shellgate::refusalCount(), before + 1);
    EXPECT_NE(access("/tmp/thimsy-pad-shell-test-should-not-exist", F_OK), 0);
    EXPECT_EQ(padshell::run("date; reboot"), 127);
}

TEST_F(PadShellTest, ASetpropIsRouted) {
    EXPECT_EQ(padshell::run("setprop persist.gammaos.gamepad.invert_left 1"), 0);
    ASSERT_EQ(sets.size(), 1u);
    EXPECT_EQ(sets[0], "persist.gammaos.gamepad.invert_left=1");
}

TEST_F(PadShellTest, AnAllowedShapeRunsWithItsOwnCode) {
    EXPECT_EQ(padshell::run("TZ=UTC date -d @0 +%z"), 0);
}

TEST_F(PadShellTest, NoCommandIsTwo) {
    EXPECT_EQ(padshell::run(""), 2);
    EXPECT_EQ(padshell::run(nullptr), 2);
}
