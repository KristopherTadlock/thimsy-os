// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Perf module (modules/Perf.h): Performance Mode's perf:<mode> verbs and the fixed mode through
// the family hook, the hook's actions line, Battery Saver (on, off, refused and turned off by a
// charger, as on Android), the boot waiting for the menu (30 s at most), a respawn applying at once, the re-apply
// after a wake, and one hook run at a time with only the newest profile waiting.
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "modules/Perf.h"
#include "session_sys_fake.h"
#include "thimsy/uevent.h"

using namespace sessionsys_test;

namespace {

constexpr const char* kHook = "/usr/share/thimsy/family/rk3566/hook";
const std::string kHookText =
    "#!/bin/sh\n# The RK3566 family's hook.\n"
    "# thimsy-hook-actions: boot deferred sleep-pre sleep-post fixedperf-on fixedperf-off perf-stock perf-max "
    "perf-powersave\n"
    "rk3566_hook() { :; }\n";

// The hook actions each spawn ran (argv: sh, the hook, the action).
std::vector<std::string> actions(const FakeServices& s) {
    std::vector<std::string> out;
    for (const SpawnSpec& sp : s.spawned) out.push_back(sp.argv.size() == 3 ? sp.argv[2] : std::string("?"));
    return out;
}

Uevent supplyEvent() {
    Uevent ev;
    ev.action = "change";
    ev.subsystem = "power_supply";
    ev.devpath = "/devices/platform/rk817-charger/power_supply/usb";
    return ev;
}

class PerfTest : public testing::Test {
 protected:
    void SetUp() override {
        rig.svc.setFamily("rk3566");
        ASSERT_TRUE(rig.svc.write(kHook, kHookText));
        ASSERT_TRUE(rig.svc.write("/sys/class/power_supply/battery/type", "Battery\n"));
        ASSERT_TRUE(rig.svc.write("/sys/class/power_supply/battery/online", "1\n"));   // ignored: a battery
        ASSERT_TRUE(rig.svc.write("/sys/class/power_supply/usb/type", "USB\n"));
        ASSERT_TRUE(rig.svc.write("/sys/class/power_supply/usb/online", "0\n"));
    }
    void start() { rig.start(makePerfModule()); }
    void menuShown() { rig.svc.store().set(perf::kMenuShownKey, "1"); }
    std::string key(const char* k) { return rig.svc.store().get(k); }
    // Ends every hook run in turn (each end may start the next).
    void finishAll() {
        for (size_t i = 0; i < rig.svc.pids.size(); ++i) rig.svc.finish(i, 0);
    }

    Rig rig;
};

}  // namespace

TEST(PerfRules, ModesAndActions) {
    EXPECT_TRUE(perf::validMode("stock"));
    EXPECT_TRUE(perf::validMode("max"));
    EXPECT_TRUE(perf::validMode("powersave"));
    EXPECT_FALSE(perf::validMode("turbo"));
    EXPECT_FALSE(perf::validMode(""));
    perf::State s;
    EXPECT_EQ(perf::actionFor(s), "perf-stock");
    s.mode = "max";
    EXPECT_EQ(perf::actionFor(s), "perf-max");
    s.saver = true;
    EXPECT_EQ(perf::actionFor(s), "perf-powersave");   // the saver wins over the mode
    s.fixed = true;
    EXPECT_EQ(perf::actionFor(s), "fixedperf-on");     // the fixed mode wins over both
    s = perf::State();
    s.mode = "bogus";
    EXPECT_EQ(perf::actionFor(s), "perf-stock");
}

TEST(PerfRules, HookActionsLine) {
    const std::set<std::string> a = perf::hookActions(kHookText);
    EXPECT_EQ(a.count("perf-max"), 1u);
    EXPECT_EQ(a.count("perf-powersave"), 1u);
    EXPECT_EQ(a.count("fixedperf-on"), 1u);
    EXPECT_EQ(a.count("rk3566_hook()"), 0u);
    EXPECT_TRUE(perf::hookActions("#!/bin/sh\n# no actions line\n").empty());
    // Tabs and a CR are separators; only the header (64 lines) counts.
    EXPECT_EQ(perf::hookActions("# thimsy-hook-actions:\tperf-max\r\n").count("perf-max"), 1u);
    std::string late;
    for (int i = 0; i < 64; ++i) late += "#\n";
    late += "# thimsy-hook-actions: perf-max\n";
    EXPECT_TRUE(perf::hookActions(late).empty());
}

TEST(PerfRules, ChargerOnlineIgnoresBatteries) {
    FakeServices s;
    EXPECT_FALSE(perf::chargerOnline(s.sysfs()));   // no supplies at all
    ASSERT_TRUE(s.write("/sys/class/power_supply/battery/type", "Battery\n"));
    ASSERT_TRUE(s.write("/sys/class/power_supply/battery/online", "1\n"));
    EXPECT_FALSE(perf::chargerOnline(s.sysfs()));
    ASSERT_TRUE(s.write("/sys/class/power_supply/ac/type", "Mains\n"));
    ASSERT_TRUE(s.write("/sys/class/power_supply/ac/online", "0\n"));
    EXPECT_FALSE(perf::chargerOnline(s.sysfs()));
    ASSERT_TRUE(s.write("/sys/class/power_supply/ac/online", "1\n"));
    EXPECT_TRUE(perf::chargerOnline(s.sysfs()));
}

// The boot keeps the hook's full clocks until the menu's first frame, and applies the mode then.
TEST_F(PerfTest, TheBootHoldsTheFullClockUntilTheMenuShows) {
    rig.svc.store().set(perf::kUserModeKey, "max");   // Nano's key from the last boot
    start();
    ASSERT_TRUE(rig.running("Perf"));
    EXPECT_TRUE(rig.svc.spawned.empty());
    EXPECT_EQ(key(perf::kModeKey), "max");
    EXPECT_EQ(key(perf::kActionKey), "perf-max");
    EXPECT_EQ(key(perf::kFixedKey), "");
    rig.setKey(perf::kFirstFrameKey, "0");   // the session started Nano
    rig.setKey(perf::kFirstFrameKey, "1");   // Nano lit the screen
    rig.advance(5000);
    EXPECT_TRUE(rig.svc.spawned.empty());
    rig.setKey(perf::kMenuShownKey, "1");
    EXPECT_EQ(actions(rig.svc), (std::vector<std::string>{"perf-max"}));
    rig.advance(60000);            // no second run from the 30 s
    EXPECT_EQ(actions(rig.svc).size(), 1u);
}

TEST_F(PerfTest, AMenuThatNeverComesEndsTheFullClockAfterThirtySeconds) {
    start();
    rig.setKey(perf::kFirstFrameKey, "0");
    rig.advance(20000);
    rig.setKey(perf::kFirstFrameKey, "1");   // Nano's own frame does not start the time again
    rig.advance(9999);
    EXPECT_TRUE(rig.svc.spawned.empty());
    rig.advance(1);
    EXPECT_EQ(actions(rig.svc), (std::vector<std::string>{"perf-stock"}));
    EXPECT_TRUE(rig.svc.logged("no menu 30 s after Nano started"));
    finishAll();
    rig.setKey(perf::kMenuShownKey, "1");    // late after all: nothing more to do
    EXPECT_EQ(actions(rig.svc).size(), 1u);
}

TEST_F(PerfTest, TheChargeScreenKeepsTheFullClock) {
    start();                                  // Nano has not started: no time runs
    rig.advance(600000);
    EXPECT_TRUE(rig.svc.spawned.empty());
}

TEST_F(PerfTest, ASessionStartedAgainBeforeTheMenuCountsFromItsStart) {
    rig.svc.store().set(perf::kFirstFrameKey, "1");
    start();
    EXPECT_TRUE(rig.svc.spawned.empty());
    rig.advance(30000);
    EXPECT_EQ(actions(rig.svc), (std::vector<std::string>{"perf-stock"}));
}

TEST_F(PerfTest, AModeAskedForBeforeTheMenuAppliesAtOnceAndOnce) {
    start();
    rig.setKey(perf::kFirstFrameKey, "0");
    EXPECT_EQ(rig.ask("1:perf:powersave"), "ok");
    finishAll();
    rig.setKey(perf::kMenuShownKey, "1");
    rig.advance(60000);
    EXPECT_EQ(actions(rig.svc), (std::vector<std::string>{"perf-powersave"}));
}

TEST_F(PerfTest, RespawnAppliesAtOnceFromItsOwnKeys) {
    menuShown();
    rig.svc.store().set(perf::kModeKey, "powersave");   // published by the session before it died
    rig.svc.store().set(perf::kUserModeKey, "max");
    start();
    ASSERT_EQ(actions(rig.svc), (std::vector<std::string>{"perf-powersave"}));
    EXPECT_EQ(rig.svc.spawned[0].argv[0], "sh");
    EXPECT_EQ(rig.svc.spawned[0].argv[1], rig.svc.root() + kHook);
    EXPECT_EQ(rig.svc.spawned[0].logFile, rig.svc.root() + "/run/thimsy/log/session-tools.log");
}

TEST_F(PerfTest, ModeRequestsRunTheHookOneAtATime) {
    start();
    EXPECT_EQ(rig.ask("4:perf:powersave"), "ok");
    EXPECT_EQ(key(perf::kModeKey), "powersave");
    EXPECT_EQ(key(perf::kActionKey), "perf-powersave");
    // Two more while the first runs: only the newest profile waits.
    EXPECT_EQ(rig.ask("5:perf:max"), "ok");
    EXPECT_EQ(rig.ask("6:perf:stock"), "ok");
    EXPECT_EQ(actions(rig.svc), (std::vector<std::string>{"perf-powersave"}));
    ASSERT_TRUE(rig.svc.finish(0, 0));
    EXPECT_EQ(actions(rig.svc), (std::vector<std::string>{"perf-powersave", "perf-stock"}));
    ASSERT_TRUE(rig.svc.finish(1, 3));   // a failing hook is logged, and the next request still runs
    EXPECT_TRUE(rig.svc.logged("hook perf-stock exited 3"));
    EXPECT_EQ(rig.ask("perf:max"), "ok");
    EXPECT_EQ(actions(rig.svc).back(), "perf-max");
    EXPECT_EQ(key(perf::kModeKey), "max");
}

TEST_F(PerfTest, BadModesAreRefused) {
    start();
    EXPECT_EQ(rig.ask("1:perf:turbo"), "error:unknown performance mode 'turbo'");
    EXPECT_EQ(rig.ask("2:perf:"), "error:unknown performance mode ''");
    EXPECT_EQ(rig.ask("perf"), "parse:unknown request 'perf'");
    EXPECT_TRUE(rig.svc.spawned.empty());
    EXPECT_EQ(key(perf::kModeKey), "stock");
}

TEST_F(PerfTest, FixedModeRunsFixedperfThenTheModeAgain) {
    menuShown();
    rig.svc.store().set(perf::kUserModeKey, "powersave");
    start();
    finishAll();
    EXPECT_EQ(rig.ask("perf:fixed-on"), "ok");
    EXPECT_EQ(key(perf::kFixedKey), "1");
    EXPECT_EQ(key(perf::kActionKey), "fixedperf-on");
    finishAll();
    // A mode chosen while the fixed mode is on is kept, and the fixed clocks stay.
    EXPECT_EQ(rig.ask("perf:max"), "ok");
    EXPECT_EQ(key(perf::kActionKey), "fixedperf-on");
    finishAll();
    EXPECT_EQ(rig.ask("perf:fixed-off"), "ok");
    finishAll();
    EXPECT_EQ(actions(rig.svc),
              (std::vector<std::string>{"perf-powersave", "fixedperf-on", "fixedperf-on", "fixedperf-off", "perf-max"}));
    EXPECT_EQ(key(perf::kFixedKey), "");
    EXPECT_EQ(key(perf::kActionKey), "perf-max");
}

// Close Game in Nano's menu ends the menu with the game, so nobody lets the fixed mode go (CU-ARCD-SLEEP-9).
TEST_F(PerfTest, TheFixedModeEndsWithTheProgram) {
    menuShown();
    start();
    finishAll();
    rig.setKey(perf::kGamePidKey, "4711");
    rig.setKey(perf::kGameDrawnKey, "retroarch");
    finishAll();
    EXPECT_EQ(rig.ask("perf:fixed-on"), "ok");
    finishAll();
    rig.setKey(perf::kGamePidKey, "");
    finishAll();
    EXPECT_EQ(key(perf::kFixedKey), "");
    EXPECT_EQ(key(perf::kActionKey), "perf-stock");
    const std::vector<std::string> ran = actions(rig.svc);
    ASSERT_GE(ran.size(), 2u);
    EXPECT_EQ(ran[ran.size() - 2], "fixedperf-off");
    EXPECT_EQ(ran.back(), "perf-stock");
}

TEST_F(PerfTest, BatterySaverOverridesTheModeAndGivesItBack) {
    menuShown();
    start();
    finishAll();
    rig.setKey(perf::kSaverKey, "1");
    EXPECT_EQ(key(perf::kActionKey), "perf-powersave");
    finishAll();
    EXPECT_EQ(rig.ask("perf:max"), "ok");   // kept, not applied while the saver is on
    EXPECT_EQ(key(perf::kModeKey), "max");
    EXPECT_EQ(key(perf::kActionKey), "perf-powersave");
    finishAll();
    rig.setKey(perf::kSaverKey, "0");
    finishAll();
    EXPECT_EQ(actions(rig.svc), (std::vector<std::string>{"perf-stock", "perf-powersave", "perf-powersave", "perf-max"}));
    EXPECT_EQ(key(perf::kActionKey), "perf-max");
}

TEST_F(PerfTest, AChargerTurnsBatterySaverOff) {
    menuShown();
    start();
    finishAll();
    rig.setKey(perf::kSaverKey, "1");
    finishAll();
    // A battery's own event changes nothing.
    rig.host->uevent(supplyEvent());
    EXPECT_EQ(key(perf::kSaverKey), "1");
    // The charger comes online: off, as Android does when the device is powered.
    ASSERT_TRUE(rig.svc.write("/sys/class/power_supply/usb/online", "1\n"));
    rig.host->uevent(supplyEvent());
    EXPECT_EQ(key(perf::kSaverKey), "0");
    EXPECT_EQ(key(perf::kActionKey), "perf-stock");
    EXPECT_TRUE(rig.svc.logged("Battery Saver off: a charger came online"));
    rig.host->persistChanged();   // the session's watch sees the module's own write: nothing more
    finishAll();
    EXPECT_EQ(actions(rig.svc), (std::vector<std::string>{"perf-stock", "perf-powersave", "perf-stock"}));
    // Turned on while powered: refused, as Android's PowerManagerService refuses it.
    rig.setKey(perf::kSaverKey, "1");
    EXPECT_EQ(key(perf::kSaverKey), "0");
    EXPECT_EQ(key(perf::kActionKey), "perf-stock");
    EXPECT_EQ(actions(rig.svc).size(), 3u);
    rig.host->persistChanged();   // the watch sees the refusal's write
    // Unplugged: the saver may be turned on again.
    ASSERT_TRUE(rig.svc.write("/sys/class/power_supply/usb/online", "0\n"));
    rig.host->uevent(supplyEvent());
    rig.setKey(perf::kSaverKey, "1");
    EXPECT_EQ(key(perf::kActionKey), "perf-powersave");
}

TEST_F(PerfTest, SaverLeftOnWithAChargerAtBootIsTurnedOff) {
    rig.svc.store().set(perf::kSaverKey, "1");
    ASSERT_TRUE(rig.svc.write("/sys/class/power_supply/usb/online", "1\n"));
    start();
    EXPECT_EQ(key(perf::kSaverKey), "0");
    EXPECT_EQ(key(perf::kActionKey), "perf-stock");
}

TEST_F(PerfTest, AWakeAppliesTheModeAgain) {
    start();
    EXPECT_EQ(rig.ask("perf:max"), "ok");
    finishAll();
    rig.wake();
    EXPECT_EQ(actions(rig.svc), (std::vector<std::string>{"perf-max", "perf-max"}));
    // The step sits right after the hook's sleep-post.
    bool found = false;
    for (const ModuleStep& s : rig.host->sleepSteps()) {
        if (s.module == "Perf" && s.id == "reapply") {
            found = true;
            EXPECT_TRUE(s.phase == SleepPhase::PostWake);
            EXPECT_EQ(s.rank, sleeprank::kWakeFamilyHook + 10);
        }
    }
    EXPECT_TRUE(found);
}

TEST_F(PerfTest, AHookWithoutProfilesRunsOnlyTheFixedMode) {
    ASSERT_TRUE(rig.svc.write(kHook, "#!/bin/sh\n# an older hook\n"));
    start();
    EXPECT_EQ(key(perf::kActionKey), "");   // the hook's deferred action keeps its own default
    EXPECT_EQ(rig.ask("perf:max"), "error:the family hook has no perf-max");
    EXPECT_EQ(key(perf::kModeKey), "max");   // kept all the same
    EXPECT_EQ(rig.ask("perf:fixed-on"), "ok");
    EXPECT_EQ(actions(rig.svc), (std::vector<std::string>{"fixedperf-on"}));
    EXPECT_TRUE(rig.svc.logged("Performance Mode stays hidden"));
}

TEST_F(PerfTest, NoFamilyHookAtAll) {
    rig.svc.setFamily("");
    start();
    ASSERT_TRUE(rig.running("Perf"));
    EXPECT_EQ(rig.ask("perf:max"), "error:no family hook");
    EXPECT_EQ(key(perf::kModeKey), "max");   // kept all the same
    EXPECT_EQ(rig.ask("perf:fixed-on"), "error:no family hook");
    EXPECT_TRUE(rig.svc.spawned.empty());
}

TEST_F(PerfTest, AStartingProgramGetsTheFullClocksUntilItsFirstFrame) {
    start();
    rig.setKey(perf::kGamePidKey, "4711");
    EXPECT_EQ(key(perf::kActionKey), "perf-max");
    EXPECT_EQ(key(perf::kModeKey), "stock");   // the user's mode is not touched
    finishAll();
    rig.setKey(perf::kGameDrawnKey, "joey64");
    EXPECT_EQ(key(perf::kActionKey), "perf-stock");
    finishAll();
    EXPECT_EQ(actions(rig.svc), (std::vector<std::string>{"perf-max", "perf-stock"}));
    rig.advance(perf::kStartBoostMs);          // the timer went with it
    // The next program of a switch: the stage clears the frame, the session names the new process.
    rig.setKey(perf::kGameDrawnKey, "");
    rig.setKey(perf::kGamePidKey, "");
    EXPECT_EQ(key(perf::kActionKey), "perf-stock");
    rig.setKey(perf::kGamePidKey, "4712");
    EXPECT_EQ(key(perf::kActionKey), "perf-max");
}

// Quick Resume: the game starts before the menu ever shows, while the boot's clocks still hold.
TEST_F(PerfTest, AProgramBeforeTheMenuEndsTheBootsHold) {
    start();
    rig.setKey(perf::kFirstFrameKey, "0");
    rig.setKey(perf::kGamePidKey, "4711");
    EXPECT_EQ(key(perf::kActionKey), "perf-max");
    finishAll();
    rig.setKey(perf::kMenuShownKey, "1");      // Nano hands over
    rig.setKey(perf::kGameDrawnKey, "retroarch");
    finishAll();
    rig.advance(perf::kStartOverMs + perf::kStartBoostMs);   // neither timer is left
    EXPECT_EQ(actions(rig.svc), (std::vector<std::string>{"perf-max", "perf-stock"}));
}

TEST_F(PerfTest, AStartWithoutAFrameGivesTheClocksBack) {
    start();
    rig.setKey(perf::kGamePidKey, "4711");
    rig.setKey(perf::kGamePidKey, "");         // it ended
    EXPECT_EQ(key(perf::kActionKey), "perf-stock");
    rig.setKey(perf::kGamePidKey, "4712");
    rig.advance(perf::kStartBoostMs - 1);
    EXPECT_EQ(key(perf::kActionKey), "perf-max");
    rig.advance(1);                            // or nobody reports its frame
    EXPECT_EQ(key(perf::kActionKey), "perf-stock");
}

TEST_F(PerfTest, AStartLeavesEveryOtherModeAlone) {
    start();
    EXPECT_EQ(rig.ask("perf:powersave"), "ok");
    rig.setKey(perf::kGamePidKey, "4711");
    EXPECT_EQ(key(perf::kActionKey), "perf-powersave");
    EXPECT_EQ(rig.ask("perf:stock"), "ok");    // Nano's own request may come after the process
    EXPECT_EQ(key(perf::kActionKey), "perf-max");
    rig.setKey(perf::kSaverKey, "1");
    EXPECT_EQ(key(perf::kActionKey), "perf-powersave");
    rig.setKey(perf::kSaverKey, "0");
    EXPECT_EQ(rig.ask("perf:fixed-on"), "ok");
    EXPECT_EQ(key(perf::kActionKey), "fixedperf-on");
}

TEST_F(PerfTest, AFamilyWithoutPerfMaxStartsProgramsAsBefore) {
    ASSERT_TRUE(rig.svc.write(kHook, "#!/bin/sh\n# thimsy-hook-actions: perf-stock\n"));
    start();
    rig.setKey(perf::kGamePidKey, "4711");
    EXPECT_EQ(key(perf::kActionKey), "perf-stock");
    EXPECT_TRUE(rig.svc.spawned.empty());
}

TEST_F(PerfTest, AHookThatCannotStartDoesNotStall) {
    start();
    rig.svc.failSpawn = true;
    EXPECT_EQ(rig.ask("perf:max"), "ok");
    EXPECT_TRUE(rig.svc.logged("could not run the hook's perf-max"));
    rig.svc.failSpawn = false;
    EXPECT_EQ(rig.ask("perf:powersave"), "ok");
    EXPECT_EQ(actions(rig.svc), (std::vector<std::string>{"perf-powersave"}));
}
