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

// Linux's SetupInstall (parity-01; ../SetupInstall.cpp): the wizard's installing step waits
// for rcD's deferred-done breadcrumb and tails D60firstboot's step log; no Android setup.sh
// key is written and no command is run.

#include <stdio.h>

#include <string>

#include <cutils/properties.h>
#include <gtest/gtest.h>

#include "SetupInstall.h"
#include "ShellGate.h"
#include "compat_test_util.h"
#include "platform/seams/SetupInstall.h"

namespace {

void touch(const std::string& path) {
    FILE* f = fopen(path.c_str(), "w");
    ASSERT_NE(f, nullptr) << path;
    fclose(f);
}

std::string get(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

}  // namespace

TEST(LinuxSetupInstall, ReadyWhenTheDeferredWorkHasEnded) {
    compat_test::ScratchDir dir;
    nanolinux::SetupInstall install(dir.path());
    EXPECT_FALSE(install.ready());   // no deferred-done yet
    touch(dir / "deferred-start");
    EXPECT_FALSE(install.ready());   // started is not ended
    touch(dir / "deferred-done");
    EXPECT_TRUE(install.ready());
}

TEST(LinuxSetupInstall, DoneOnceStartedAndTheLogBesideTheBreadcrumbs) {
    compat_test::ScratchDir dir;
    nanolinux::SetupInstall install(dir.path());
    EXPECT_FALSE(install.done());
    install.start();
    EXPECT_TRUE(install.done());
    EXPECT_EQ(install.logPath(), dir / "setup.log");
    EXPECT_EQ(nanolinux::SetupInstall().logPath(), "/run/thimsy/boot/setup.log");
}

TEST(LinuxSetupInstall, TheSeamWritesNoAndroidKeyAndRunsNoCommand) {
    compat_test::ScratchDir dir;
    ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir)));
    const unsigned refusals = nanolinux::shellgate::refusalCount();
    nanoseam::setupinstall::reset();
    nanoseam::setupinstall::start();
    EXPECT_TRUE(nanoseam::setupinstall::done());
    nanoseam::setupinstall::markProvisioned();
    nanoseam::setupinstall::markProvisionedEarly();
    EXPECT_EQ(get("persist.gammaos.setupwizard_run"), "");
    EXPECT_EQ(get("persist.gammaos.setupwizard_done"), "");
    EXPECT_EQ(get("persist.gammaos.setupwizard_exit_code"), "");
    EXPECT_EQ(get("persist.sys.device_provisioned"), "");
    EXPECT_EQ(nanolinux::shellgate::refusalCount(), refusals);
}
