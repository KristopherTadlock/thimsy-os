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

// Linux's SetupInstall (parity-01; ../SetupInstall.cpp): the wizard's installing step is ready
// once rcD has begun the deferred work and done once the boot's first drive scan has happened (the
// session's deferred-done key; rcD's breadcrumb alone does not count) and D61ports has ended, well or
// not (CU-PM-READY-14), given up kDeferredGiveUpSec after deferred-start or after start(); it tails
// D60firstboot's step log; no Android setup.sh key is written and no command is run.

#include <stdio.h>

#include <memory>
#include <string>
#include <utility>

#include <cutils/properties.h>
#include <gtest/gtest.h>

#include "BootMarks.h"
#include "SetupInstall.h"
#include "ShellGate.h"
#include "compat_test_util.h"
#include "platform/seams/SetupInstall.h"

namespace {

using nanoseam::setupinstall::Result;

void writeFile(const std::string& path, const char* text) {
    FILE* f = fopen(path.c_str(), "w");
    ASSERT_NE(f, nullptr) << path;
    fputs(text, f);
    fclose(f);
}

std::string get(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

// A SetupInstall over `dir` with a clock and a session key the test sets.
struct Rig {
    explicit Rig(const std::string& dir) {
        nanolinux::SetupInstallOptions o;
        o.bootDir = dir;
        o.uptime = [this] { return now; };
        o.sessionDeferredDone = [this] { return sessionDone; };
        install.reset(new nanolinux::SetupInstall(std::move(o)));
    }
    double now = 20;
    bool sessionDone = false;
    std::unique_ptr<nanolinux::SetupInstall> install;
};

}  // namespace

TEST(LinuxSetupInstall, ReadyOnceTheDeferredWorkHasBegun) {
    compat_test::ScratchDir dir;
    Rig rig(dir.path());
    EXPECT_FALSE(rig.install->ready());   // the folder, but rcD has not begun
    writeFile(dir / "deferred-start", "12.50\n");
    EXPECT_TRUE(rig.install->ready());    // begun, not ended: the page tails the step lines
    writeFile(dir / "deferred-done", "40.00\n");
    EXPECT_TRUE(rig.install->ready());
}

TEST(LinuxSetupInstall, ReadyAtOnceWithoutTheBreadcrumbsFolder) {
    compat_test::ScratchDir dir;
    Rig rig(dir / "missing");             // no init of Thimsy's writes breadcrumbs here
    EXPECT_TRUE(rig.install->ready());
    rig.install->start();
    EXPECT_EQ(rig.install->result(), Result::Done);
}

TEST(LinuxSetupInstall, DoneWaitsForTheFirstScanNotForStart) {
    compat_test::ScratchDir dir;
    Rig rig(dir.path());
    writeFile(dir / "deferred-start", "12.50\n");
    EXPECT_EQ(rig.install->result(), Result::Running);    // not started
    rig.install->start();
    EXPECT_EQ(rig.install->result(), Result::Running);    // only deferred-start: D60firstboot may still be copying
    rig.now = 12.5 + 200;                 // past the wizard's 120 s cap, short of the give-up
    EXPECT_EQ(rig.install->result(), Result::Running);
    rig.sessionDone = true;               // the session reaped rcD and read its uevents
    EXPECT_EQ(rig.install->result(), Result::Running);    // PortMaster is being prepared
    writeFile(dir / "ports-done", "45.00\n");
    EXPECT_EQ(rig.install->result(), Result::Done);
}

// CU-PM-READY-14: D61ports ends after rcD, so its mark alone is not the end either, and one that hangs is
// given up on from start(), not at once because rcD began long ago.
TEST(LinuxSetupInstall, PortMastersWorkIsWaitedForAndGivenUpOn) {
    compat_test::ScratchDir dir;
    Rig rig(dir.path());
    writeFile(dir / "deferred-start", "12.50\n");
    writeFile(dir / "deferred-done", "40.00\n");
    writeFile(dir / "ports-done", "45.00\n");
    rig.install->start();
    EXPECT_EQ(rig.install->result(), Result::Running);    // the session has not read its uevents
    ASSERT_EQ(remove((dir / "ports-done").c_str()), 0);
    rig.sessionDone = true;
    rig.now = 1000;                       // the user took long over the pages before
    rig.install->start();
    EXPECT_EQ(rig.install->result(), Result::Running);
    rig.now = 1000 + nanolinux::kDeferredGiveUpSec;
    EXPECT_EQ(rig.install->result(), Result::Running);
    rig.now = 1000 + nanolinux::kDeferredGiveUpSec + 0.5;
    EXPECT_EQ(rig.install->result(), Result::GaveUp);     // the user may go on
    writeFile(dir / "ports-done", "1400.00\n");
    EXPECT_EQ(rig.install->result(), Result::Done);
}

TEST(LinuxSetupInstall, TheBreadcrumbAloneIsNotDone) {
    compat_test::ScratchDir dir;
    Rig rig(dir.path());
    writeFile(dir / "deferred-start", "12.50\n");
    rig.install->start();
    EXPECT_EQ(rig.install->result(), Result::Running);
    writeFile(dir / "deferred-done", "40.00\n");
    writeFile(dir / "ports-done", "41.00\n");
    EXPECT_EQ(rig.install->result(), Result::Running);    // rcD ended; the session may not have read its uevents
    rig.sessionDone = true;
    EXPECT_EQ(rig.install->result(), Result::Done);
}

TEST(LinuxSetupInstall, GivesUpWhenTheSessionNeverSaysSo) {
    compat_test::ScratchDir dir;
    Rig rig(dir.path());
    writeFile(dir / "deferred-done", "40.00\n");
    rig.now = 50;
    rig.install->start();
    rig.now = 50 + nanolinux::kDeferredGiveUpSec;
    EXPECT_EQ(rig.install->result(), Result::Running);
    rig.now = 50 + nanolinux::kDeferredGiveUpSec + 0.5;   // a session that died before reaping rcD
    EXPECT_EQ(rig.install->result(), Result::GaveUp);
}

TEST(LinuxSetupInstall, GivesUpOnAStuckDeferredRun) {
    compat_test::ScratchDir dir;
    Rig rig(dir.path());
    writeFile(dir / "deferred-start", "12.50\n");
    rig.install->start();
    rig.now = 12.5 + nanolinux::kDeferredGiveUpSec;
    EXPECT_EQ(rig.install->result(), Result::Running);
    rig.now = 12.5 + nanolinux::kDeferredGiveUpSec + 0.5;   // killed, or hung in a script
    EXPECT_EQ(rig.install->result(), Result::GaveUp);
    rig.now = 330;
    writeFile(dir / "deferred-done", "330.00\n");   // it ended after all, while the user waited
    EXPECT_EQ(rig.install->result(), Result::GaveUp);
    rig.sessionDone = true;               // PortMaster is still being prepared: the user may go on all the same
    EXPECT_EQ(rig.install->result(), Result::GaveUp);
    writeFile(dir / "ports-done", "340.00\n");
    EXPECT_EQ(rig.install->result(), Result::Done);
    ASSERT_EQ(remove((dir / "ports-done").c_str()), 0);
    rig.install->start();                 // another installing step waits anew
    EXPECT_EQ(rig.install->result(), Result::Running);
}

TEST(LinuxSetupInstall, GivesUpWhenTheDeferredRunNeverBegins) {
    compat_test::ScratchDir dir;
    Rig rig(dir.path());
    EXPECT_FALSE(rig.install->ready());   // the wizard's 120 s cap runs out, then starts anyway
    rig.now = 140;
    rig.install->start();
    rig.now = 140 + nanolinux::kDeferredGiveUpSec;
    EXPECT_EQ(rig.install->result(), Result::Running);
    rig.now = 140 + nanolinux::kDeferredGiveUpSec + 0.5;
    EXPECT_EQ(rig.install->result(), Result::GaveUp);
}

TEST(LinuxSetupInstall, ResetForgetsAnEarlierStart) {
    compat_test::ScratchDir dir;
    Rig rig(dir.path());
    rig.sessionDone = true;
    writeFile(dir / "ports-done", "45.00\n");
    rig.install->start();
    EXPECT_EQ(rig.install->result(), Result::Done);
    rig.install->reset();
    EXPECT_EQ(rig.install->result(), Result::Running);    // a second installing step waits for its own start()
    rig.install->start();
    EXPECT_EQ(rig.install->result(), Result::Done);
}

TEST(LinuxSetupInstall, TheLogBesideTheBreadcrumbs) {
    compat_test::ScratchDir dir;
    Rig rig(dir.path());
    EXPECT_EQ(rig.install->logPath(), dir / "setup.log");
    EXPECT_EQ(nanolinux::SetupInstall().logPath(), "/run/thimsy/boot/setup.log");
}

TEST(LinuxSetupInstall, TheSessionKeyIsReadThroughThePropertyStore) {
    compat_test::ScratchDir dir;
    ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir)));
    compat_test::ScratchDir boot;
    writeFile(boot / "deferred-start", "12.50\n");
    writeFile(boot / "ports-done", "45.00\n");
    nanolinux::SetupInstallOptions o;
    o.bootDir = boot.path();
    o.uptime = [] { return 20.0; };
    nanolinux::SetupInstall install(std::move(o));
    install.start();
    EXPECT_EQ(install.result(), Result::Running);
    property_set("sys.thimsy.boot.deferred_done", "0");
    EXPECT_EQ(install.result(), Result::Running);
    property_set("sys.thimsy.boot.deferred_done", "1");
    EXPECT_EQ(install.result(), Result::Done);
}

TEST(LinuxSetupInstall, TheSeamWritesNoAndroidKeyAndRunsNoCommand) {
    compat_test::ScratchDir dir;
    ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir)));
    const unsigned refusals = nanolinux::shellgate::refusalCount();
    nanoseam::setupinstall::reset();
    EXPECT_EQ(nanoseam::setupinstall::result(), Result::Running);   // nothing started yet
    nanoseam::setupinstall::start();
    (void)nanoseam::setupinstall::result();   // the image's folder: any answer, by the host
    EXPECT_TRUE(nanoseam::setupinstall::markProvisioned());
    nanoseam::setupinstall::markProvisionedEarly();
    nanoseam::setupinstall::reset();
    EXPECT_EQ(nanoseam::setupinstall::result(), Result::Running);
    EXPECT_EQ(nanoseam::setupinstall::logPath(), "/run/thimsy/boot/setup.log");
    EXPECT_TRUE(nanoseam::setupinstall::scanGamesAhead());   // CU-SETUP-WORK-1
    EXPECT_EQ(get("persist.gammaos.setupwizard_run"), "");
    EXPECT_EQ(get("persist.gammaos.setupwizard_done"), "");
    EXPECT_EQ(get("persist.gammaos.setupwizard_exit_code"), "");
    EXPECT_EQ(get("persist.sys.device_provisioned"), "");
    EXPECT_EQ(nanolinux::shellgate::refusalCount(), refusals);
}
