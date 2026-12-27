// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include <linux/input-event-codes.h>
#include <signal.h>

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
        "signal group 1234 STOP",
        "script D30net stop",
        "backlight off",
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

// The ARCs' device.json says s2idle (deep did not wake on the first unit). The family hook asks for
// deep, so the session's own write comes after it and right before the suspend.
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
    EXPECT_EQ(preferredMemSleep("", "", true), "");                   // deep, by chooseMemSleep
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
        "signal group 1234 STOP",
        "backlight off",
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
    whole.insert(whole.begin() + 2, "script D30net stop");  // Wi-Fi stops after the game, before the backlight
    std::vector<std::string> rest = lines(p.sleep);
    whole.insert(whole.end(), rest.begin() + 1, rest.end());
    EXPECT_EQ(whole, lines(planSleep(full()).sleep));
}
