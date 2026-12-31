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

// The Linux boot answers (Boot.h) on a scratch property store holding what made Android's decision
// end Nano (ARCHITECTURE-AUDIT.md defect 1): persist.bootanim.skip_nano not "0" and no
// ro.persistent_properties.ready. Nano still owns the screen, at once, and nothing waits.

#include "Boot.h"
#include "NanoPlatform.h"

#include <fcntl.h>
#include <unistd.h>

#include <chrono>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <cutils/properties.h>

#include "compat_test_util.h"
#include "lazy/LazyLib.h"

using compat_test::ScratchDir;
using Reader = nanoplat::Boot::SettingsReader;

namespace {

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "<unset>");
    return v;
}

int64_t elapsedMs(std::chrono::steady_clock::time_point since) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - since).count();
}

// The drives that are in, by id; nothing else of Volumes is asked.
class Drives : public nanoplat::Volumes {
 public:
    std::set<std::string> in;
    std::string cardRoot() override { return ""; }
    bool isSlot(const std::string&) override { return false; }
    bool present(const std::string& id) override { return in.count(id) > 0; }
    bool absent(const std::string& id) override { return !present(id); }
    std::vector<std::string> writableFolders(const std::string&, const std::string&) override { return {}; }
    std::string rawRoot(const std::string& id) override { return "/storage/" + id; }
    bool rawMounted(const std::string& id) override { return present(id); }
    bool slotVolumePresent() override { return false; }
    bool directMountOk(const std::string&) override { return false; }
};

// install() runs once a process: one platform for the tests that need get().
void installPlatform() {
    static const bool installed = [] {
        nanoplat::install(std::unique_ptr<nanoplat::Platform>(new nanoplat::Platform()));
        return true;
    }();
    (void)installed;
}

class LinuxBootTest : public ::testing::Test {
 protected:
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
        // Android's "boot to Android" choice, as a card carried over from Android might hold it.
        ASSERT_EQ(property_set("persist.bootanim.skip_nano", "1"), 0);
        ASSERT_EQ(prop("ro.persistent_properties.ready"), "<unset>");
        boot = nanolinux::boot::create();
        ASSERT_TRUE(boot != nullptr);
    }

    ScratchDir dir;
    std::unique_ptr<nanoplat::Boot> boot;
};

TEST_F(LinuxBootTest, NanoOwnsTheScreenAtOnce) {
    const auto t0 = std::chrono::steady_clock::now();
    EXPECT_TRUE(boot->nanoOwnsBootScreen());
    EXPECT_TRUE(boot->nanoOwnsBootScreen());   // every boot, every start
    EXPECT_LT(elapsedMs(t0), 500);             // the firmware's would wait 10 s here
    EXPECT_EQ(prop("ctl.start"), "<unset>");
}

TEST_F(LinuxBootTest, SettingsAreLoadedAndNothingWaits) {
    EXPECT_TRUE(boot->savedSettingsLoaded());
    const auto t0 = std::chrono::steady_clock::now();
    boot->awaitSavedSettings(Reader::QuickResumeCheck);   // the firmware's: up to 2 s
    boot->awaitSavedSettings(Reader::MenuSetup);          // the firmware's: up to 3 s
    EXPECT_LT(elapsedMs(t0), 500);
    EXPECT_EQ(prop("ro.persistent_properties.ready"), "<unset>");   // nothing is faked either
}

// The RG ARC-D's menu waited 1.4 s for the lock.
TEST_F(LinuxBootTest, ThePageLockDoesNotHoldTheMenu) {
    EXPECT_FALSE(boot->locksPagesBeforeMenu());
}

// With persist.gammaos.nano.lock_all the lock's thread first loads the libraries the start left out
// (lazylibs_test has each case).
TEST_F(LinuxBootTest, TheLateLockFindsTheLibrariesLoaded) {
    boot->loadBeforeLateLock();
    EXPECT_EQ(nanolinux::lazy::loadAll(), 0);
}

TEST_F(LinuxBootTest, SoundSystemNeedsNoService) {
    EXPECT_TRUE(boot->soundSystemReady());
}

TEST_F(LinuxBootTest, QuickResumeAnswers) {
    // parity-07: no preview; allowed only with the record of a saved power off; ready only after
    // boot_completed, and for a ROM on a removable volume only while that drive is present.
    EXPECT_FALSE(boot->quickResumePreview());
    EXPECT_FALSE(boot->quickResumeAllowed());
    property_set("persist.thimsy.qr.closed", "term");
    EXPECT_FALSE(boot->quickResumeAllowed());
    property_set("persist.thimsy.qr.closed", "graceful");   // an older image's: a clean exit, saved or not
    EXPECT_FALSE(boot->quickResumeAllowed());
    property_set("persist.thimsy.qr.closed", "saved");
    EXPECT_TRUE(boot->quickResumeAllowed());
    EXPECT_TRUE(boot->quickResumeStaysArmed());   // a game whose share is not there: the next start tries again
    EXPECT_FALSE(boot->quickResumeReady("/storage/emulated/0/ROMs/snes/a.smc"));
    property_set("sys.boot_completed", "1");
    EXPECT_TRUE(boot->quickResumeReady("/storage/emulated/0/ROMs/snes/a.smc"));
    EXPECT_TRUE(boot->quickResumeReady("/data/roms/a.smc"));
    // No Volumes installed: a removable volume is not ready.
    installPlatform();
    nanoplat::get().volumes.reset();
    EXPECT_FALSE(boot->quickResumeReady("/storage/AAAA-0001/ROMs/snes/a.smc"));
}

// The ROM's drive, by the shared rule for a path's volume (StorePaths.h volumeIdOf): both spellings of
// a drive's folder, a FAT and a UUID id; internal storage and a path elsewhere wait for none. Nor does a share here:
// Nano checks it itself (nanoshare::pathShare, shares_test).
TEST_F(LinuxBootTest, QuickResumeWaitsForTheRomsOwnDrive) {
    installPlatform();
    Drives* drives = new Drives;
    nanoplat::get().volumes.reset(drives);
    property_set("sys.boot_completed", "1");
    const std::string uuid = "0a1b2c3d-1111-2222-3333-444455556666";
    const std::vector<std::string> onDrives = {"/storage/1234-ABCD/ROMs/snes/a.smc", "/mnt/media_rw/1234-ABCD/ROMs/snes/a.smc",
                                               "/storage/" + uuid + "/ROMs/snes/a.smc"};
    for (const std::string& rom : onDrives) EXPECT_FALSE(boot->quickResumeReady(rom)) << rom;
    drives->in = {"9602-C755"};   // another drive
    for (const std::string& rom : onDrives) EXPECT_FALSE(boot->quickResumeReady(rom)) << rom;
    drives->in = {"1234-ABCD", uuid};
    for (const std::string& rom : onDrives) EXPECT_TRUE(boot->quickResumeReady(rom)) << rom;
    drives->in.clear();
    for (const char* rom : {"/storage/emulated/0/ROMs/a.smc", "/storage/self/primary/ROMs/a.smc",
                            "/mnt/shares/nas/ROMs/a.smc", "/data/roms/a.smc"})
        EXPECT_TRUE(boot->quickResumeReady(rom)) << rom;
    property_set("sys.boot_completed", "0");
    drives->in = {"1234-ABCD"};
    EXPECT_FALSE(boot->quickResumeReady("/storage/1234-ABCD/ROMs/snes/a.smc"));
    nanoplat::get().volumes.reset();
}

TEST_F(LinuxBootTest, QuickResumeStartingFlagsTheNextLaunch) {
    EXPECT_EQ(prop("sys.thimsy.launch.resume"), "<unset>");
    boot->quickResumeStarting();
    EXPECT_EQ(prop("sys.thimsy.launch.resume"), "1");   // Launcher.cpp reads and clears it
}

TEST_F(LinuxBootTest, HandOverTouchesNothingAndReturns) {
    int fds[2];
    ASSERT_EQ(pipe2(fds, O_CLOEXEC), 0);
    boot->handOverBootScreen(fds[0], false);   // returns: the process goes on
    boot->handOverBootScreen(-1, true);
    EXPECT_NE(fcntl(fds[0], F_GETFD), -1);     // the fd is still open
    EXPECT_EQ(prop("ctl.start"), "<unset>");   // no service start is asked for
    close(fds[0]);
    close(fds[1]);
}

}  // namespace
