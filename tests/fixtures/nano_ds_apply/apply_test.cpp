// nanodsl::beforeLaunch (NanoDsLayoutApply.cpp as shipped) and the config lock provisioning holds. The
// model's launch step (run, host-tested in NanoDsLayout_test.cpp) is faked: what counts here is whether it
// is reached, and with the lock held.
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include <cutils/properties.h>
#include <gtest/gtest.h>

#include "NanoDsLayout.h"
#include "NanoDsLayoutApply.h"
#include "NanoDsLayoutIo.h"
#include "NanoHotkeys.h"
#include "NanoRaConfig.h"
#include "platform/seams/EmulatorPaths.h"

namespace {
int gRuns = 0;
bool gLocked = false;   // the config lock was held at the last run
std::vector<std::string> gWritten;      // what the faked step says it wrote
std::vector<std::string> gProvisioned;  // the apps whose hotkey rules ran after it
bool gProvisionLocked = false;          // ...while the lock was still held (they take it themselves)
std::string gRom;       // the game the last run was for

bool lockHeld() {
    const int fd = open(android::nanora::kRaConfigLock, O_RDWR | O_CLOEXEC);
    if (fd < 0) return false;
    const bool held = flock(fd, LOCK_EX | LOCK_NB) != 0;
    close(fd);
    return held;
}

int openLock() {
    const char* work = getenv("THIMSY_WORK");
    snprintf(android::nanora::kRaConfigLock, sizeof android::nanora::kRaConfigLock, "%s/config.lock", work ? work : ".");
    gRuns = 0;
    gLocked = gProvisionLocked = false;
    gWritten.clear();
    gProvisioned.clear();
    return open(android::nanora::kRaConfigLock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
}

long launchMs(const std::string& pkg) {
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    android::nanodsl::beforeLaunch(pkg);
    clock_gettime(CLOCK_MONOTONIC, &b);
    return (long)((b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000);
}
}  // namespace

namespace android {
namespace nanodsl {
Console consoleOf(const std::string& pkg, bool* known) {
    *known = pkg == kMelonPkg || pkg == kSeedlessPkg || pkg == kAzaharPkg;
    return pkg == kAzaharPkg ? Console::k3ds : Console::kDs;
}
Result run(const Places& p) {
    ++gRuns;
    gRom = p.romPath;
    gLocked = lockHeld();
    Result r;
    r.ran = Ran::kWritten;
    r.written = gWritten;
    return r;
}
// NanoDsLayoutIo.cpp's: read only for a launched game named in the file beside the property (none here).
bool readFile(const std::string&, std::string*) { return false; }
const char* ranName(Ran) { return "written"; }
const char* profileId(Profile) { return "single"; }
}  // namespace nanodsl
namespace nanohotkeys {
void provisionBeforeLaunch(const std::string& pkg, bool) {
    gProvisioned.push_back(pkg);
    gProvisionLocked = lockHeld();
}
}  // namespace nanohotkeys
}  // namespace android

// The platform's places: it has an Io, so the step runs (none would mean "not on this platform").
void nanoseam::dsLayoutPlaces(const std::string&, android::nanodsl::Places* p) {
    p->io.read = [](const std::string&, std::string*) { return false; };
}

// A pass of the multitap table with its flush, longer than the 200 ms the step used to wait.
TEST(DsApply, WaitsForAMultitapPass) {
    for (const char* pkg : {android::nanodsl::kMelonPkg, android::nanodsl::kAzaharPkg}) {
        const int fd = openLock();
        ASSERT_GE(fd, 0);
        ASSERT_EQ(0, flock(fd, LOCK_EX));
        std::atomic<bool> passDone{false};
        std::thread pass([&] {
            usleep(450000);
            passDone = true;
            flock(fd, LOCK_UN);
        });
        launchMs(pkg);
        EXPECT_TRUE(passDone.load());   // it waited for the pass
        EXPECT_EQ(1, gRuns);
        EXPECT_TRUE(gLocked);
        pass.join();
        EXPECT_FALSE(lockHeld());   // and let go
        close(fd);
    }
}

// A run that never lets go: the launch goes on, without the layout.
TEST(DsApply, DoesNotWaitWithoutEnd) {
    const int fd = openLock();
    ASSERT_GE(fd, 0);
    ASSERT_EQ(0, flock(fd, LOCK_EX));
    alarm(60);   // an endless wait ends here, as a failure
    EXPECT_LT(launchMs(android::nanodsl::kSeedlessPkg), 5000);
    alarm(0);
    EXPECT_EQ(0, gRuns);
    close(fd);
}

// An app without screen profiles does not wait for the lock at all.
TEST(DsApply, OtherAppsDoNotWait) {
    const int fd = openLock();
    ASSERT_GE(fd, 0);
    ASSERT_EQ(0, flock(fd, LOCK_EX));
    EXPECT_LT(launchMs("com.retroarch.aarch64"), 500);
    EXPECT_EQ(0, gRuns);
    close(fd);
}

// CU-DS-SIDE-DEFAULT: SeedlessDS's L3 and R3 depend on whether Nano moved its screens, so its hotkey rules
// run once more, with the lock free again, when the step wrote that file; else and for the others not.
TEST(DsApply, SeedlessDsRulesFollowTheMoves) {
    const std::string dir = "/data/data/com.seedlessds.app/shared_prefs/";
    const struct {
        const char* pkg;
        std::vector<std::string> wrote;
        size_t runs;
    } cases[] = {{android::nanodsl::kSeedlessPkg, {dir + "seedless_config.xml", dir + "ctrl_layout.xml"}, 1},
                 {android::nanodsl::kSeedlessPkg, {dir + "seedless_config.xml"}, 0},
                 {android::nanodsl::kSeedlessPkg, {}, 0},
                 {android::nanodsl::kMelonPkg, {"/data/data/me.magnum.melondualds/files/layouts.json"}, 0}};
    for (const auto& c : cases) {
        const int fd = openLock();
        ASSERT_GE(fd, 0);
        close(fd);
        gWritten = c.wrote;
        launchMs(c.pkg);
        EXPECT_EQ(1, gRuns);
        ASSERT_EQ(c.runs, gProvisioned.size());
        for (const auto& pkg : gProvisioned) EXPECT_EQ(std::string(c.pkg), pkg);
        EXPECT_FALSE(gProvisionLocked);
    }
}

// An emulator opened beside a game (the RG DS's Control Center, the second screen): launch_game is the other
// screen's game, whose own layout must not be used or recorded for this app.
TEST(DsApply, AnAppOpenedBesideAGameTakesNoGame) {
    const int fd = openLock();
    ASSERT_GE(fd, 0);
    property_set("sys.gammaos.nano.launch_game", "/storage/emulated/0/ROMs/nds/a.nds");
    android::nanodsl::beforeLaunch(android::nanodsl::kSeedlessPkg);
    EXPECT_EQ("/storage/emulated/0/ROMs/nds/a.nds", gRom);
    android::nanodsl::beforeLaunch(android::nanodsl::kSeedlessPkg, false);
    EXPECT_EQ("", gRom);
    EXPECT_EQ(2, gRuns);
    property_set("sys.gammaos.nano.launch_game", "");
    close(fd);
}
