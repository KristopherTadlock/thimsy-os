// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include <linux/input-event-codes.h>
#include <signal.h>

#include <algorithm>
#include <string>
#include <vector>

#include "core/KeyMachine.h"
#include "core/SleepPlan.h"
#include "gtest/gtest.h"

using namespace thimsy::session;

namespace {

std::vector<std::string> lines(const std::vector<Step>& steps) {
    std::vector<std::string> out;
    for (const Step& s : steps) out.push_back(describe(s));
    return out;
}

SleepContext full() {
    SleepContext c;
    c.gamePgid = 1234;
    c.wifiRunning = true;
    c.hasFamilyHook = true;
    c.hasBacklight = true;
    c.memSleepOffered = "s2idle [deep]";
    c.stateOffered = "freeze mem disk";
    return c;
}

}  // namespace

TEST(SleepPlan, EverythingInOrder) {
    SleepPlan p = planSleep(full());
    std::vector<std::string> want = {
        "set sys.thimsy.power.state=sleeping",
        "backlight off",   // at once: Wi-Fi alone takes about 2 s to stop
        "signal group 1234 STOP",
        "script D30net stop",
        "sync",
        "hook sleep-pre",
        "write /sys/power/mem_sleep deep",
        "suspend /sys/power/state mem",
    };
    EXPECT_EQ(lines(p.sleep), want);
    std::vector<std::string> wake = {
        "backlight restore",   // before the hook, which may be slow
        "hook sleep-post",
        "signal group 1234 CONT",
        "script D30net follow",
        "set sys.thimsy.power.state=awake",
    };
    EXPECT_EQ(lines(p.wake), wake);
}

TEST(SleepPlan, NothingRunningNothingToStop) {
    SleepContext c;
    c.memSleepOffered = "s2idle";
    c.stateOffered = "freeze";
    SleepPlan p = planSleep(c);
    std::vector<std::string> want = {
        "set sys.thimsy.power.state=sleeping",
        "sync",
        "write /sys/power/mem_sleep s2idle",
        "suspend /sys/power/state freeze",
    };
    EXPECT_EQ(lines(p.sleep), want);
    EXPECT_EQ(lines(p.wake), std::vector<std::string>{"set sys.thimsy.power.state=awake"});
}

// A suspend the kernel refuses: five tries, the last of a deep sleep in s2idle, and none after a try that
// took very long.
TEST(SleepPlan, ARefusedSuspendIsTriedAgain) {
    for (int refused : {1, 2, 3}) {
        EXPECT_EQ(afterRefusal(refused, refused * 1100, true), AfterRefusal::TryAgain) << refused;
        EXPECT_EQ(afterRefusal(refused, refused * 1100, false), AfterRefusal::TryAgain) << refused;
    }
    EXPECT_EQ(afterRefusal(4, 4400, true), AfterRefusal::TryS2idle);
    EXPECT_EQ(afterRefusal(4, 4400, false), AfterRefusal::TryAgain);
    EXPECT_EQ(afterRefusal(5, 5500, true), AfterRefusal::GiveUp);
    EXPECT_EQ(afterRefusal(5, 5500, false), AfterRefusal::GiveUp);
    EXPECT_EQ(afterRefusal(1, 20000, true), AfterRefusal::GiveUp);   // tasks that do not freeze
}

TEST(SleepPlan, ChoosesTheModes) {
    EXPECT_EQ(chooseMemSleep("s2idle [deep]", ""), "deep");
    EXPECT_EQ(chooseMemSleep("[s2idle] deep", "deep"), "deep");
    EXPECT_EQ(chooseMemSleep("[s2idle] shallow deep", "shallow"), "shallow");
    EXPECT_EQ(chooseMemSleep("[s2idle]", "deep"), "s2idle");
    EXPECT_EQ(chooseMemSleep("", "deep"), "");
    EXPECT_EQ(chooseState("freeze mem disk"), "mem");
    EXPECT_EQ(chooseState("freeze"), "freeze");
    EXPECT_EQ(chooseState(""), "");
}

// A device.json that says s2idle (the ARC-S; the way back from deep). The family hook asks for deep, so the
// session's own write comes after it and right before the suspend.
TEST(SleepPlan, S2idleFromDeviceJsonIsTheLastWordOnMemSleep) {
    SleepContext c = full();
    c.preferredMemSleep = "s2idle";
    const std::vector<std::string> l = lines(planSleep(c).sleep);
    ASSERT_GE(l.size(), 3u);
    EXPECT_EQ(l[l.size() - 3], "hook sleep-pre");
    EXPECT_EQ(l[l.size() - 2], "write /sys/power/mem_sleep s2idle");
    EXPECT_EQ(l[l.size() - 1], "suspend /sys/power/state mem");
}

TEST(SleepPlan, OnlyADevelopmentImageTakesTheTestMode) {
    EXPECT_EQ(preferredMemSleep("s2idle", "deep", true), "deep");
    EXPECT_EQ(preferredMemSleep("s2idle", "deep", false), "s2idle");
    EXPECT_EQ(preferredMemSleep("s2idle", "", true), "s2idle");
    EXPECT_EQ(preferredMemSleep("s2idle", "disk", true), "s2idle");   // no mode of ours
    EXPECT_EQ(preferredMemSleep("none", "s2idle", true), "s2idle");   // a real suspend, to test it
    EXPECT_EQ(preferredMemSleep("none", "s2idle", false), "none");
    EXPECT_EQ(preferredMemSleep("s2idle", "none", true), "none");
    EXPECT_EQ(preferredMemSleep("", "", true), "");                   // deep, by chooseMemSleep
}

// After a deep sleep that did not wake (io/DeepSleepGuard.h): s2idle wherever it would have been deep,
// the family hook's deep included, and no other mode changes.
TEST(SleepPlan, WithoutDeepTheSleepIsS2idle) {
    EXPECT_EQ(withoutDeep("[s2idle] deep", "deep"), "s2idle");
    EXPECT_EQ(withoutDeep("[s2idle] deep", ""), "s2idle");   // no mode in device.json is deep
    EXPECT_EQ(withoutDeep("[s2idle] deep", "s2idle"), "s2idle");
    EXPECT_EQ(withoutDeep("[s2idle] shallow deep", "shallow"), "shallow");
    EXPECT_EQ(withoutDeep("[s2idle] deep", kNoSuspend), kNoSuspend);
    EXPECT_EQ(withoutDeep("[s2idle]", "deep"), "deep");      // not offered: s2idle by chooseMemSleep
    SleepContext c = full();
    c.preferredMemSleep = withoutDeep(c.memSleepOffered, "deep");
    const std::vector<std::string> l = lines(planSleep(c).sleep);
    ASSERT_GE(l.size(), 2u);
    EXPECT_EQ(l[l.size() - 2], "write /sys/power/mem_sleep s2idle");
}

// power.mem_sleep "none" (the ARCs): the whole sleep, but the kernel is asked for nothing.
TEST(SleepPlan, NoneTurnsEverythingOffWithoutASuspend) {
    SleepContext c = full();
    c.preferredMemSleep = "none";
    c.hookSavesPower = true;
    ASSERT_TRUE(sleepsWithoutSuspend(c));
    EXPECT_FALSE(sleepsWithoutSuspend(full()));
    SleepPlan p = planScreenOff(c);
    std::vector<std::string> want = {
        "set sys.thimsy.power.state=sleeping",
        "backlight off",
        "signal group 1234 STOP",
        "script D30net stop",
        "sync",
        "hook perf-powersave",
    };
    EXPECT_EQ(lines(p.sleep), want);
    EXPECT_EQ(lines(p.wake), lines(planSleep(c).wake));   // the whole wake

    c.hookSavesPower = false;   // a family without the profile
    want.pop_back();
    EXPECT_EQ(lines(planScreenOff(c).sleep), want);
}

TEST(SleepPlan, NoneRunsTheModulesStepsAsASuspendDoes) {
    SleepContext c = full();
    c.preferredMemSleep = "none";
    ModuleStep m;
    m.phase = SleepPhase::PreSuspend;
    m.rank = 210;
    m.module = "Launch";
    m.id = "freeze";
    ModuleStep w = m;
    w.phase = SleepPhase::PostWake;
    w.rank = 310;
    w.id = "thaw";
    c.moduleSteps = {m, w};
    const std::vector<std::string> s = lines(planScreenOff(c).sleep), k = lines(planScreenOff(c).wake);
    EXPECT_EQ(std::count(s.begin(), s.end(), "module Launch freeze"), 1);
    EXPECT_EQ(std::count(k.begin(), k.end(), "module Launch thaw"), 1);
}

// A scrape, or a dock's power, that held a doze ends: the rest of that sleep, still no suspend.
TEST(SleepPlan, NoneAfterADoze) {
    SleepContext c = full();
    c.preferredMemSleep = "none";
    c.hookSavesPower = true;
    std::vector<std::string> want = {"script D30net stop", "sync", "hook perf-powersave"};
    EXPECT_EQ(lines(planScreenOffAfterDoze(c).sleep), want);
}

// The press that asked for a sleep without a suspend is over with it, however late its release is
// read; the next press wakes, at once.
TEST(KeyMachineScreenOff, ThePressThatBeganItNeverWakesAndTheNextOneDoes) {
    KeyMachine km;
    KeyContext ctx;
    ctx.nanoRunning = true;
    auto power = [&](int value, Ms at) {
        KeyEvent e;
        e.type = EV_KEY;
        e.code = KEY_POWER;
        e.value = value;
        e.time = at;
        return km.onEvent(e, ctx);
    };
    // Nano's home asks for the sleep on the press; the release comes while the steps run.
    EXPECT_TRUE(power(1, 5000).empty());
    km.noteScreenOff(5050);
    EXPECT_TRUE(km.onTick(9000, ctx).empty());   // no long press out of it either
    EXPECT_TRUE(power(0, 5200).empty());
    // A press read late, from before the screen went off.
    EXPECT_TRUE(power(1, 5040).empty());
    EXPECT_TRUE(power(0, 5090).empty());
    // A new tap, 0.3 s after the screen went off.
    EXPECT_TRUE(power(1, 5350).empty());
    EXPECT_EQ(power(0, 5450), std::vector<KeyAction>{KeyAction::Sleep});   // the session wakes on it
}

// PlugWake's check decides whether a wake stays dark, so it alone is before the backlight.
TEST(SleepPlan, ADarkWakeIsDecidedBeforeTheBacklight) {
    SleepContext c = full();
    ModuleStep m;
    m.phase = SleepPhase::PostWake;
    m.rank = 150;
    m.module = "PlugWake";
    m.id = "plug-check";
    c.moduleSteps = {m};
    const std::vector<std::string> l = lines(planSleep(c).wake);
    ASSERT_GE(l.size(), 3u);
    EXPECT_EQ(l[0], "module PlugWake plug-check");
    EXPECT_EQ(l[1], "backlight restore");
    EXPECT_EQ(l[2], "hook sleep-post");
}

TEST(SleepPlan, AKernelWithoutSleepStatesGetsNoSuspendStep) {
    SleepContext c = full();
    c.stateOffered = "";
    c.memSleepOffered = "";
    SleepPlan p = planSleep(c);
    for (const Step& s : p.sleep) {
        EXPECT_NE(s.kind, StepKind::Suspend);
        EXPECT_NE(s.kind, StepKind::WriteSysfs);
    }
}

// The lid closes while a game runs: the key machine asks for sleep, and the plan stops the game's
// group before the device sleeps and continues it after it wakes.
TEST(SleepPlan, LidClosingDuringAGame) {
    KeyMachine km;
    KeyContext ctx;
    ctx.nanoRunning = true;
    ctx.gameRunning = true;
    KeyEvent e;
    e.type = EV_SW;
    e.code = SW_LID;
    e.value = 1;
    e.time = 5000;
    std::vector<KeyAction> a = km.onEvent(e, ctx);
    ASSERT_EQ(a.size(), 1u);
    ASSERT_EQ(a[0], KeyAction::Sleep);

    SleepContext c;
    c.gamePgid = 4242;
    c.memSleepOffered = "s2idle [deep]";
    c.stateOffered = "mem";
    SleepPlan p = planSleep(c);
    int stopAt = -1, suspendAt = -1;
    for (size_t i = 0; i < p.sleep.size(); ++i) {
        if (p.sleep[i].kind == StepKind::SignalGroup) {
            EXPECT_EQ(p.sleep[i].pgid, 4242);
            EXPECT_EQ(p.sleep[i].signal, SIGSTOP);
            stopAt = static_cast<int>(i);
        }
        if (p.sleep[i].kind == StepKind::Suspend) suspendAt = static_cast<int>(i);
    }
    ASSERT_GE(stopAt, 0);
    ASSERT_GT(suspendAt, stopAt);
    bool cont = false;
    for (const Step& s : p.wake) {
        if (s.kind == StepKind::SignalGroup && s.pgid == 4242 && s.signal == SIGCONT) cont = true;
    }
    EXPECT_TRUE(cont);
    // Reopening the lid asks for no sleep step (the kernel wakes the device), only LidOpen, which
    // wakes a doze (KeyMachine.h).
    e.value = 0;
    EXPECT_EQ(km.onEvent(e, ctx), std::vector<KeyAction>{KeyAction::LidOpen});
}

// The doze (W37-screen): a sleep while the scraper runs turns the screen off and stops the game, but
// keeps Wi-Fi up and does not suspend; Power undoes exactly that.
TEST(SleepPlan, DozeKeepsWifiAndDoesNotSuspend) {
    DozePlan d = planDoze(full());
    std::vector<std::string> doze = {
        "set sys.thimsy.power.state=sleeping",
        "backlight off",
        "signal group 1234 STOP",
    };
    EXPECT_EQ(lines(d.doze), doze);
    std::vector<std::string> wake = {
        "backlight restore",
        "signal group 1234 CONT",
        "set sys.thimsy.power.state=awake",
    };
    EXPECT_EQ(lines(d.wake), wake);
}

TEST(SleepPlan, DozeWithNothingRunning) {
    SleepContext c;
    DozePlan d = planDoze(c);
    EXPECT_EQ(lines(d.doze), std::vector<std::string>{"set sys.thimsy.power.state=sleeping"});
    EXPECT_EQ(lines(d.wake), std::vector<std::string>{"set sys.thimsy.power.state=awake"});
}

// The scraper ended while dozing: the rest of the sleep, then the full wake.
TEST(SleepPlan, AfterTheDozeTheRestOfTheSleep) {
    SleepPlan p = planSleepAfterDoze(full());
    std::vector<std::string> want = {
        "script D30net stop",
        "sync",
        "hook sleep-pre",
        "write /sys/power/mem_sleep deep",
        "suspend /sys/power/state mem",
    };
    EXPECT_EQ(lines(p.sleep), want);
    EXPECT_EQ(lines(p.wake), lines(planSleep(full()).wake));
    // Together, the doze and the rest are the whole sleep, in its order.
    std::vector<std::string> whole = lines(planDoze(full()).doze);
    std::vector<std::string> rest = lines(p.sleep);
    whole.insert(whole.end(), rest.begin(), rest.end());
    EXPECT_EQ(whole, lines(planSleep(full()).sleep));
}
