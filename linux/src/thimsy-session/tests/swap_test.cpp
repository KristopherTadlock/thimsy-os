// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Swap module (modules/Swap.h): when it runs thimsy-swap and with what, and what it does at a
// sleep, an eject, a launch and a change of the setting. thimsy-swap itself: rust/crates/thimsy-swap; the marks
// and times: swap_plan_test.
#include <signal.h>

#include <string>
#include <utility>
#include <vector>

#include "NanoSwapPlan.h"
#include "core/UsbGadget.h"
#include "gtest/gtest.h"
#include "modules/Swap.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;
using namespace thimsy::session::swapfile;

namespace {

constexpr int64_t kM = 1024 * 1024;
constexpr int64_t kG = 1024 * kM;

struct LaunchStandIn : Module {
    explicit LaunchStandIn(bool* open) : open_(open) {}
    const char* name() const override { return "Launch"; }
    bool launchOpen(Context&) override { return *open_; }
    bool* open_;
};

struct SwapRig {
    FakeServices svc;
    std::unique_ptr<ModuleHost> host;
    bool open = false;          // a launch is open
    int64_t total = 200 * kG, free = 100 * kG;
    std::vector<int> signals;
    bool endsInTime = true;
    std::vector<std::string> ran;    // what was waited for
    std::string releaseSays;

    SwapRig() {
        memory(1500);
        svc.clock = 5000 * 1000;   // awake for 5000 s, and 2000 s asleep before
        uptime();
        volumes("mounted");
        svc.write(kMarker, "");
    }
    ~SwapRig() {
        if (host) host->stop();
    }
    void memory(int64_t availMb) {
        svc.write("/proc/meminfo", "MemTotal:        2097152 kB\nMemFree:  1 kB\nMemAvailable:    " +
                                       std::to_string(availMb * 1024) + " kB\n");
    }
    void uptime() { svc.write("/proc/uptime", std::to_string(svc.clock / 1000 + 2000) + ".25 100.00\n"); }
    void volumes(const std::string& state) {
        svc.write(usb::kVolumesJson, "{\"volumes\":[{\"id\":\"g1\",\"state\":\"" + state +
                                         "\",\"boot_disk\":true,\"read_only\":false,\"fs\":\"exfat\","
                                         "\"path\":\"/storage/games-external\"}]}");
    }
    void start(bool ready = true) {
        SwapHooks h;
        h.signal = [this](pid_t, int sig) { signals.push_back(sig); };
        h.wait = [this](pid_t, int, int* status) {
            *status = 0;
            return endsInTime;
        };
        h.run = [this](const SpawnSpec& s, int) {
            ran.push_back(s.argv.back());
            svc.write(kResult, releaseSays);
            return releaseSays.compare(0, 2, "ok") == 0 ? 0 : 1;
        };
        h.space = [this](const std::string&, int64_t* t, int64_t* f) {
            *t = total;
            *f = free;
            return true;
        };
        std::vector<std::unique_ptr<Module>> mods;
        mods.push_back(makeSwapModule(std::move(h)));
        mods.push_back(std::unique_ptr<Module>(new LaunchStandIn(&open)));
        host.reset(new ModuleHost(std::move(mods)));
        host->start(svc);
        if (ready) set(kReadyKey, "1");
    }
    void set(const std::string& key, const std::string& value) {
        svc.store().set(key, value);
        if (key.compare(0, 8, "persist.") == 0) {
            host->persistChanged();
        } else {
            host->keyChanged(key);
        }
    }
    void after(Ms ms) {
        svc.clock += ms;
        uptime();
        host->tick();
    }
    void sleepStep(SleepPhase phase) {
        for (const ModuleStep& s : host->sleepSteps()) {
            if (s.phase == phase) host->runSleepStep(s.hook);
        }
    }
    size_t jobs() const { return svc.spawned.size(); }
    std::string last() const { return jobs() == 0 ? "" : svc.spawnedArgs().back(); }
    static std::string line(int64_t file, int64_t used, int64_t stored, int64_t wrote, const std::string& why = "") {
        return std::string("ok state=") + (file > 0 ? "card" : "memory") + " backing=1 size=" + std::to_string(2 * kG) +
               " file=" + std::to_string(file) + " used=" + std::to_string(used) + " stored=" + std::to_string(stored) +
               " mem=1 wrote=" + std::to_string(wrote) + (why.empty() ? "" : " why=" + why) + "\n";
    }
    void done(const std::string& said, int code = 0) {
        svc.write(kResult, said);
        ASSERT_TRUE(svc.finish(jobs() - 1, code));
    }
    // Compressed memory is on and the drive has its folder; at rest, no file.
    void placed() {
        start();
        ASSERT_EQ(last(), "status");
        done(line(0, 0, 0, 0));
        after(0);
        ASSERT_EQ(last(), "place /storage/games-external");
        done(line(0, 0, 0, 0));
        after(0);
        ASSERT_EQ(jobs(), 2u);
    }
    // And a file of 256 MB, 200 MB of it in use.
    void withFile() {
        placed();
        memory(100);
        after(30000);
        ASSERT_EQ(last().substr(0, 6), "write ");
        memory(1500);
        done(line(256 * kM, 200 * kM, 600 * kM, 200 * kM));
        after(1000);
        ASSERT_EQ(jobs(), 3u);
    }
};

}  // namespace

// The setting has one name, in the module and in the plan that Nano's row uses.
TEST(Swap, TheSettingIsThePlansSetting) {
    EXPECT_STREQ(swapfile::kSettingKey, android::swapplan::kSettingKey);
}

TEST(Swap, NothingRunsBeforeCompressedMemoryIsThere) {
    SwapRig r;
    r.memory(50);
    r.start(false);
    r.after(60000);
    EXPECT_EQ(r.jobs(), 0u);
}

TEST(Swap, ASessionThatFollowsAnotherAsksHowThingsStand) {
    SwapRig r;
    r.svc.store().set(kReadyKey, "1");
    r.start(false);
    EXPECT_EQ(r.last(), "status");
}

TEST(Swap, WithEnoughMemoryThereIsAFolderAndNoFile) {
    SwapRig r;
    r.placed();
    for (int i = 0; i < 20; ++i) r.after(30000);
    EXPECT_EQ(r.jobs(), 2u);
    EXPECT_EQ(r.svc.store().get(kStateKey), "memory");
    EXPECT_EQ(r.svc.store().get(kInUseKey), "0");
    EXPECT_EQ(r.svc.read("/proc/sys/vm/swappiness"), "");   // no such file in this root: not made
}

TEST(Swap, SwappinessFollowsTheMemory) {
    SwapRig r;
    r.svc.write("/proc/sys/vm/swappiness", "60\n");
    r.placed();
    EXPECT_EQ(r.svc.read("/proc/sys/vm/swappiness"), "10\n");
    r.memory(400);
    r.after(30000);
    EXPECT_EQ(r.svc.read("/proc/sys/vm/swappiness"), "100\n");
}

TEST(Swap, ShortOnceIsNotYetAReasonShortTwiceIs) {
    SwapRig r;
    r.placed();
    r.memory(200);   // under 256 MB, not under 128
    r.after(30000);
    EXPECT_EQ(r.jobs(), 2u);
    r.after(30000);
    ASSERT_EQ(r.jobs(), 3u);
    EXPECT_EQ(r.last().substr(0, 6), "write ");
}

TEST(Swap, TheOrderHasTheHoursBudgetAndTheAges) {
    SwapRig r;
    r.placed();
    r.memory(100);
    r.after(30000);
    // Awake for less than four hours: no page is that old. When the 2000 s asleep
    // were is not known, so they are asked for on top, but not where the looks since then answer it.
    EXPECT_EQ(r.last(), "write " + std::to_string(2 * kG) + " " + std::to_string(4 * kG) + " 0,5600,3800,2600,2120,10");
    // What was written counts for the next order.
    r.done(SwapRig::line(256 * kM, 200 * kM, 600 * kM, 200 * kM));
    r.after(1000);
    EXPECT_EQ(r.last().find("write " + std::to_string(2 * kG - 200 * kM) + " "), 0u);
    EXPECT_EQ(r.svc.store().get(kStateKey), "card");
    EXPECT_EQ(r.svc.store().get(kInUseKey), "256");
}

TEST(Swap, OneJobAtATime) {
    SwapRig r;
    r.placed();
    r.memory(20);
    r.after(30000);
    for (int i = 0; i < 10; ++i) r.after(1000);
    EXPECT_EQ(r.jobs(), 3u);
}

TEST(Swap, ANearlyFullDriveIsNotWrittenTo) {
    SwapRig r;
    r.placed();
    r.free = 9 * kG;   // under 5 % of 200
    r.memory(20);
    for (int i = 0; i < 40; ++i) r.after(1000);
    EXPECT_EQ(r.jobs(), 2u);
}

TEST(Swap, WhenTheDriveFillsUpTheFileGivesBack) {
    SwapRig r;
    r.withFile();
    r.open = true;   // also while a game runs
    r.free = 9 * kG;
    r.after(30000);
    EXPECT_EQ(r.last(), "trim short");
}

TEST(Swap, AtHomeTheFileIsReadBackAndGoes) {
    SwapRig r;
    r.withFile();
    r.open = true;
    for (int i = 0; i < 30; ++i) r.after(30000);
    EXPECT_EQ(r.jobs(), 3u) << r.last();   // never with a game open
    r.open = false;
    for (int i = 0; i < 3 && r.jobs() == 3; ++i) r.after(30000);
    ASSERT_EQ(r.last(), "trim");
    r.done(SwapRig::line(256 * kM, 40 * kM, 300 * kM, 0));   // most of it was freed with the game
    for (int i = 0; i < 4; ++i) r.after(30000);
    EXPECT_EQ(r.last(), "fold");
}

TEST(Swap, ALaunchEndsAReadBack) {
    SwapRig r;
    r.withFile();
    r.after(60000);
    ASSERT_EQ(r.last(), "trim");
    r.done(SwapRig::line(256 * kM, 40 * kM, 300 * kM, 0));
    for (int i = 0; i < 4 && r.last() != "fold"; ++i) r.after(30000);
    ASSERT_EQ(r.last(), "fold");
    r.host->launchScreen("");
    EXPECT_EQ(r.signals, (std::vector<int>{SIGTERM}));
}

// Ended for a launch, it did what it was told: no error is shown, and the game that comes up can have
// memory freed for it at once.
TEST(Swap, AReadBackALaunchEndedIsNoFailure) {
    SwapRig r;
    r.withFile();
    r.after(60000);
    r.done(SwapRig::line(256 * kM, 40 * kM, 300 * kM, 0));
    for (int i = 0; i < 4 && r.last() != "fold"; ++i) r.after(30000);
    ASSERT_EQ(r.last(), "fold");
    r.host->launchScreen("");
    r.open = true;
    r.done("error state=card backing=1 size=2147483648 file=268435456 used=1 stored=1 mem=1 wrote=0"
           " why=swapoff: Interrupted system call\n", 1);
    EXPECT_EQ(r.svc.store().get(kStateKey), "card");
    r.memory(100);
    r.after(5000);
    r.after(5000);
    EXPECT_EQ(r.last().substr(0, 6), "write ");
}

// swapoff worked and what comes after it did not: without this there would be no swap area until the
// next start of the device.
TEST(Swap, CompressedMemoryThatWentIsStartedAgain) {
    SwapRig r;
    r.withFile();
    r.after(60000);
    r.done("error state=off backing=0 size=0 file=0 used=0 stored=0 mem=0 wrote=0 why=resetting zram: busy\n", 1);
    r.after(30000);
    ASSERT_EQ(r.last(), "start");
    r.done("error state=off backing=0 size=0 file=0 used=0 stored=0 mem=0 wrote=0 why=resetting zram: busy\n", 1);
    const size_t n = r.jobs();
    for (int i = 0; i < 8; ++i) r.after(30000);
    EXPECT_EQ(r.jobs(), n);   // not at every look
    for (int i = 0; i < 4 && r.jobs() == n; ++i) r.after(30000);
    ASSERT_EQ(r.last(), "start");
    r.done(SwapRig::line(0, 0, 0, 0));
    EXPECT_EQ(r.svc.store().get(kStateKey), "memory");
}

TEST(Swap, AJobThatWasKilledIsAskedAbout) {
    SwapRig r;
    r.withFile();
    r.after(60000);
    ASSERT_EQ(r.last(), "trim");
    r.done("", 1);
    r.after(30000);
    ASSERT_EQ(r.last(), "status");
    r.done("ok state=off backing=0 size=0 file=0 used=0 stored=0 mem=0 wrote=0\n");
    r.after(0);
    EXPECT_EQ(r.last(), "start");
}

TEST(Swap, AFirstQuestionWithoutAnAnswerIsAskedAgain) {
    SwapRig r;
    r.start();
    ASSERT_EQ(r.last(), "status");
    r.done("", 1);
    for (int i = 0; i < 12 && r.jobs() == 1; ++i) r.after(30000);
    EXPECT_EQ(r.jobs(), 2u);
    EXPECT_EQ(r.last(), "status");
}

// The file of a power cut goes also when the card is not used any more, and is looked for once.
TEST(Swap, AFileAPowerCutLeftGoesAlsoWithTheSettingOff) {
    SwapRig r;
    r.svc.store().set(android::swapplan::kSettingKey, "0");
    r.svc.write("/storage/games-external/.thimsy-swap/pages", "x");
    r.start();
    r.done(SwapRig::line(0, 0, 0, 0));
    r.after(0);
    ASSERT_EQ(r.last(), "place /storage/games-external");
    r.done(SwapRig::line(0, 0, 0, 0));
    r.after(0);
    ASSERT_EQ(r.last(), "release");
    r.done(SwapRig::line(0, 0, 0, 0));
    for (int i = 0; i < 20; ++i) r.after(30000);
    EXPECT_EQ(r.jobs(), 3u);
}

// A session that comes back finds a file that is in use and takes it over.
TEST(Swap, ASessionThatComesBackTakesTheFileOver) {
    SwapRig r;
    r.svc.store().set(kReadyKey, "1");
    r.start(false);
    r.done(SwapRig::line(256 * kM, 200 * kM, 600 * kM, 0));
    r.after(0);
    EXPECT_EQ(r.last(), "place /storage/games-external");
}

// An error of the file system makes the drive read-only while the file is in use.
TEST(Swap, ADriveThatWentReadOnlyWithTheFileIsNotLetGoUnasked) {
    SwapRig r;
    r.withFile();
    std::string text = r.svc.read(usb::kVolumesJson);
    const std::string was = "\"read_only\":false";
    text.replace(text.find(was), was.size(), "\"read_only\":true");
    r.svc.write(usb::kVolumesJson, text);
    r.set(usb::kVolumesSerialKey, "2");
    r.memory(20);
    for (int i = 0; i < 40; ++i) r.after(1000);
    EXPECT_EQ(r.jobs(), 3u);   // nothing more is written
    r.open = true;
    EXPECT_EQ(r.host->releaseDrive("g1"), kEjectRefused);
}

TEST(Swap, OffLeavesCompressedMemoryAndNoFile) {
    SwapRig r;
    r.withFile();
    r.open = true;
    r.set(android::swapplan::kSettingKey, "0");
    EXPECT_EQ(r.jobs(), 3u);   // the game may need all there is
    r.open = false;
    r.after(30000);
    ASSERT_EQ(r.last(), "release");
    r.done(SwapRig::line(0, 0, 600 * kM, 0));
    EXPECT_EQ(r.svc.store().get(kStateKey), "memory");
    r.memory(20);
    for (int i = 0; i < 40; ++i) r.after(1000);
    EXPECT_EQ(r.jobs(), 4u);
    r.set(android::swapplan::kSettingKey, "auto");
    EXPECT_EQ(r.last(), "place /storage/games-external");
}

// An update writes the old and the new system on the same drive.
TEST(Swap, AnUpdateGetsTheFilesRoom) {
    SwapRig r;
    r.withFile();
    r.set("sys.thimsy.update.state", "checking");
    ASSERT_EQ(r.last(), "release");
    r.done(SwapRig::line(0, 0, 600 * kM, 0));
    r.set("sys.thimsy.update.state", "writing");
    r.memory(20);   // compressed memory alone meanwhile
    for (int i = 0; i < 40; ++i) r.after(1000);
    EXPECT_EQ(r.jobs(), 4u);
    r.set("sys.thimsy.update.state", "failed:io");
    EXPECT_EQ(r.last(), "place /storage/games-external");
}

TEST(Swap, AnUpdateUnderAGameKeepsTheFileAsItIs) {
    SwapRig r;
    r.withFile();
    r.open = true;
    r.set("sys.thimsy.update.state", "writing");
    r.memory(20);
    for (int i = 0; i < 40; ++i) r.after(1000);
    EXPECT_EQ(r.jobs(), 3u);
    r.open = false;
    r.after(30000);
    EXPECT_EQ(r.last(), "release");
}

TEST(Swap, AnOldSizeMeansAutomatic) {
    SwapRig r;
    r.svc.store().set(android::swapplan::kSettingKey, "2048");
    r.placed();
}

TEST(Swap, AnImageWithoutTheMarkerUsesNoCard) {
    SwapRig r;
    remove((r.svc.root() + kMarker).c_str());
    r.start();
    r.done(SwapRig::line(0, 0, 0, 0));
    r.memory(20);
    for (int i = 0; i < 40; ++i) r.after(1000);
    EXPECT_EQ(r.jobs(), 1u);
    r.set(kTestKey, "1");   // for a test on a device
    EXPECT_EQ(r.last(), "place /storage/games-external");
}

TEST(Swap, AKernelWithoutACardPathStaysWithMemory) {
    SwapRig r;
    r.start();
    r.done("ok state=memory backing=0 size=1 file=0 used=0 stored=0 mem=0 wrote=0 why=this kernel cannot\n");
    r.memory(20);
    for (int i = 0; i < 40; ++i) r.after(1000);
    EXPECT_EQ(r.jobs(), 1u);
    EXPECT_TRUE(r.svc.logged("this kernel cannot"));
}

TEST(Swap, AFailureIsSaidOnceAndTriedAgainLater) {
    SwapRig r;
    r.start();
    r.done(SwapRig::line(0, 0, 0, 0));
    r.after(0);
    const std::string bad = "error state=memory backing=1 size=2147483648 file=0 used=0 stored=0 mem=0 wrote=0"
                            " why=the folder can be reached: /x\n";
    r.done(bad, 1);
    EXPECT_EQ(r.svc.store().get(kStateKey), "error:the folder can be reached: /x");
    for (int i = 0; i < 8; ++i) r.after(30000);
    EXPECT_EQ(r.jobs(), 2u);
    for (int i = 0; i < 4; ++i) r.after(30000);
    ASSERT_EQ(r.jobs(), 3u);
    r.done(bad, 1);
    int said = 0;
    for (const std::string& l : r.svc.logs) said += l.find("can be reached") != std::string::npos;
    EXPECT_EQ(said, 1);
}

TEST(Swap, ASleepEndsTheJobAndNoLookComesBeforeTheWake) {
    SwapRig r;
    r.placed();
    r.memory(20);
    r.after(30000);
    ASSERT_EQ(r.jobs(), 3u);
    r.svc.write(kResult, SwapRig::line(256 * kM, 100 * kM, 600 * kM, 100 * kM));
    r.sleepStep(SleepPhase::PreSuspend);
    EXPECT_EQ(r.signals, (std::vector<int>{SIGTERM}));
    for (int i = 0; i < 10; ++i) r.after(1000);
    EXPECT_EQ(r.jobs(), 3u);
    r.sleepStep(SleepPhase::PostWake);
    r.after(1000);
    EXPECT_EQ(r.jobs(), 4u);
}

TEST(Swap, AJobThatDoesNotEndDoesNotHoldTheSleep) {
    SwapRig r;
    r.placed();
    r.memory(20);
    r.after(30000);
    r.endsInTime = false;
    r.sleepStep(SleepPhase::PreSuspend);
    EXPECT_TRUE(r.svc.logged("has not ended before the sleep"));
    r.sleepStep(SleepPhase::PostWake);
    r.after(1000);
    EXPECT_EQ(r.jobs(), 3u);   // still that one
    r.done(SwapRig::line(256 * kM, 100 * kM, 600 * kM, 100 * kM));
    r.after(1000);
    EXPECT_EQ(r.jobs(), 4u);
}

TEST(Swap, AnEjectLetsTheDriveGo) {
    SwapRig r;
    r.withFile();
    EXPECT_EQ(r.host->releaseDrive("another"), "");
    EXPECT_TRUE(r.ran.empty());
    r.releaseSays = SwapRig::line(0, 0, 600 * kM, 0);
    EXPECT_EQ(r.host->releaseDrive("g1"), "");
    EXPECT_EQ(r.ran, (std::vector<std::string>{"release"}));
    // Not taken again under the eject's hands.
    r.after(1000);
    EXPECT_EQ(r.jobs(), 3u);
    r.volumes("ejected");
    r.set(usb::kVolumesSerialKey, "2");
    r.volumes("mounted");
    r.after(60000);
    r.set(usb::kVolumesSerialKey, "3");
    EXPECT_EQ(r.last(), "place /storage/games-external");
}

TEST(Swap, AnEjectIsRefusedWhileAGameUsesTheFile) {
    SwapRig r;
    r.withFile();
    r.open = true;
    EXPECT_EQ(r.host->releaseDrive("g1"), kEjectRefused);
    EXPECT_TRUE(r.ran.empty());
}

TEST(Swap, AnEjectIsRefusedWhenItDoesNotFitBack) {
    SwapRig r;
    r.withFile();
    r.releaseSays = "error state=card backing=1 size=1 file=1 used=1 stored=1 mem=1 wrote=0 why=swapoff: no memory\n";
    EXPECT_EQ(r.host->releaseDrive("g1"), kEjectRefused);
    EXPECT_TRUE(r.svc.logged("swapoff: no memory"));
}

TEST(Swap, TheEndOfTheSessionStopsTheJob) {
    SwapRig r;
    r.placed();
    r.memory(20);
    r.after(30000);
    r.host->stop();
    r.host.reset();
    EXPECT_EQ(r.signals, (std::vector<int>{SIGTERM}));
}

TEST(Swap, TheResultLine) {
    Result x;
    ASSERT_TRUE(parseResult("ok state=card backing=1 size=8 file=7 used=6 stored=5 mem=4 wrote=3 why=a b=c d\n", &x));
    EXPECT_TRUE(x.ok && x.backing);
    EXPECT_EQ(x.state, "card");
    EXPECT_EQ(x.size, 8);
    EXPECT_EQ(x.file, 7);
    EXPECT_EQ(x.used, 6);
    EXPECT_EQ(x.stored, 5);
    EXPECT_EQ(x.mem, 4);
    EXPECT_EQ(x.wrote, 3);
    EXPECT_EQ(x.why, "a b=c d");
    EXPECT_FALSE(parseResult("", &x));
    EXPECT_FALSE(parseResult("usage: thimsy-swap", &x));
}
