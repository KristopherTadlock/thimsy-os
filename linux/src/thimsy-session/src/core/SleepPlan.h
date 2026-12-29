// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Sleep and wake as an ordered list of steps (IMPLEMENTATION F.1, plan 5.2: the NextUI and
// FlipBase sequence). Pure: the context says what the device has; the loop runs the steps in
// order. The Suspend step is the write to /sys/power/state, which returns only after the device
// has woken; the wake steps follow it.
//
// Sleep: tell Nano (sys.thimsy.power.state=sleeping); backlight to 0, so the press is answered at once
// (the steps after it take up to about 3 s); SIGSTOP the game's process group; stop Wi-Fi (the deferred
// D30net script, when wpa_supplicant runs); sync; the family hook's sleep-pre; mem_sleep; state. A
// suspend the kernel refuses is tried again (afterRefusal below).
// Wake: backlight back first, so a slow or stuck hook never leaves the screen dark; the hook's
// sleep-post; SIGCONT the game; Wi-Fi again; tell Nano (awake). Wi-Fi again is D30net's follow, not its
// start: start waits up to 5 s for an interface, and a USB stick is off the bus for a moment after a wake
// (or was pulled meanwhile). The Wlan module asks again when the stick is back.
//
// The doze (W37-screen): a sleep asked for while the scraper runs. On Android the scraper holds the
// nano_scrape wakelock, so the screen goes off, the scrape goes on, and the device suspends once it
// ends. The doze is the sleep's start (tell Nano, SIGSTOP the game, backlight to 0) without Wi-Fi
// stopped and without the suspend. It ends one of two ways: the scraper exits, and the rest of the
// sleep runs (planSleepAfterDoze); or the power key wakes it (DozePlan::wake, the reverse). Session
// modules can hold a doze too (a doze reason, core/Module.h); the doze then ends when the scraper
// and every reason are gone.
//
// The sleep without a suspend (device.json's power.mem_sleep "none"): for a board that has not been
// seen to wake from a suspend. Everything the sleep does happens (the screen off, the game frozen,
// the shares, the radios, the module steps, sync), and in place of the hook's sleep-pre,
// mem_sleep and the suspend the hook caps the clocks (perf-powersave, where it offers it). The session
// then waits in its loop as in a doze, until Power, the lid or a module wakes it; the wake is the whole
// wake, and Perf's own step puts the user's clocks back. It draws more than a suspend, but the kernel
// never leaves the programs that light the screen again. Nano runs on too: sys.thimsy.power.held is
// "1" meanwhile, and Nano takes no input and draws nothing (NanoPlatform.h, Power::heldDark).
//
// Module steps (core/Module.h): a session module adds a step before the suspend (PreSuspend) or
// after the wake (PostWake) at a rank. Every built-in step has a rank (sleeprank below); a module
// step runs after the built-in steps of its rank or lower and before those of a higher rank, and
// module steps of one rank run in the order SleepContext lists them. A pre-suspend step never runs
// after the suspend (a rank of kSuspend or more runs just before it), and a post-wake step never
// runs after sys.thimsy.power.state=awake (a rank of kWakePowerState or more runs just before it).
// The doze runs no module step (the device does not suspend); a doze that ends in a sleep runs them
// all (planSleepAfterDoze). Without module steps the plans are exactly the built-in ones.
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "core/Types.h"

namespace thimsy {
namespace session {

// The ranks of the built-in steps. They leave gaps: modules place their steps between them.
namespace sleeprank {
// Before the suspend, in this order.
constexpr int kPowerState = 100;   // sys.thimsy.power.state=sleeping
constexpr int kBacklight = 110;    // backlight off
constexpr int kStopGame = 200;     // SIGSTOP to the game's group
constexpr int kWifi = 300;         // D30net stop
constexpr int kSync = 500;
constexpr int kFamilyHook = 600;   // the hook's sleep-pre
constexpr int kMemSleep = 700;     // /sys/power/mem_sleep
constexpr int kSuspend = 800;      // /sys/power/state; always the last step
// After the wake, in this order.
constexpr int kWakeBacklight = 200;    // backlight restore; only PlugWake's dark-wake check is before it
constexpr int kWakeFamilyHook = 210;   // the hook's sleep-post
constexpr int kWakeGame = 300;         // SIGCONT to the game's group
constexpr int kWakeWifi = 400;         // D30net follow
constexpr int kWakePowerState = 900;   // sys.thimsy.power.state=awake; always the last step
}  // namespace sleeprank

enum class SleepPhase { PreSuspend, PostWake };

// One module's step, as the module host lists them (core/Module.h).
struct ModuleStep {
    SleepPhase phase = SleepPhase::PreSuspend;
    int rank = 0;
    int hook = -1;        // the host's index of the step, handed back when it runs
    std::string module;   // the module's name, for the log
    std::string id;       // the module's name for the step, for the log
};

struct SleepContext {
    int gamePgid = 0;               // the running game's process group; 0 for none
    bool wifiRunning = false;       // /run/wpa_supplicant.pid names a live process
    bool hasFamilyHook = false;     // /usr/share/thimsy/family/<family>/hook exists
    bool hookSavesPower = false;    // its actions line lists perf-powersave
    bool hasBacklight = false;      // a /sys/class/backlight device exists
    std::string memSleepOffered;    // /sys/power/mem_sleep, e.g. "s2idle [deep]"; empty if absent
    std::string stateOffered;       // /sys/power/state, e.g. "freeze mem"; empty if absent
    std::string preferredMemSleep;  // device.json power.mem_sleep; empty means "deep", kNoSuspend none
    std::vector<ModuleStep> moduleSteps;   // the modules' steps (core/Module.h), in the host's order
};

enum class StepKind {
    SetProp,           // target = key, value
    SignalGroup,       // pgid, signal
    Script,            // target = a deferred script under /etc/init.d/deferred, value = start|stop
    Hook,              // value = the family hook's action
    BacklightOff,
    BacklightRestore,
    Sync,
    WriteSysfs,        // target = path under /sys, value
    Suspend,           // target = /sys/power/state, value = mem|freeze; blocks until wake
    Module,            // target = the module, value = its step id, hook = ModuleStep::hook
};

struct Step {
    Step(StepKind k, std::string t = {}, std::string v = {})
        : kind(k), target(std::move(t)), value(std::move(v)) {}
    StepKind kind;
    std::string target;
    std::string value;
    int pgid = 0;
    int signal = 0;
    int hook = -1;   // StepKind::Module only
};

struct SleepPlan {
    std::vector<Step> sleep;
    std::vector<Step> wake;
};

SleepPlan planSleep(const SleepContext& ctx);

struct DozePlan {
    std::vector<Step> doze;
    std::vector<Step> wake;
};

// The doze's steps, and the wake that undoes them.
DozePlan planDoze(const SleepContext& ctx);
// planSleep for a device that is dozing: its sleep without the steps the doze already ran (the
// power state, the game's STOP, the backlight off), and its full wake, so the backlight level the
// doze saved comes back.
SleepPlan planSleepAfterDoze(const SleepContext& ctx);

constexpr const char* kMemSleepFile = "/sys/power/mem_sleep";
// device.json's power.mem_sleep for a board that must not suspend.
constexpr const char* kNoSuspend = "none";
// Whether this sleep is the one without a suspend.
bool sleepsWithoutSuspend(const SleepContext& ctx);
// planSleep without the suspend (above).
SleepPlan planScreenOff(const SleepContext& ctx);
// The same for a device that is dozing already, as planSleepAfterDoze.
SleepPlan planScreenOffAfterDoze(const SleepContext& ctx);

// The mem_sleep mode to write: the preferred one ("deep" by default) if the kernel offers it, else
// "s2idle" if offered, else empty (leave the file alone).
std::string chooseMemSleep(const std::string& offered, const std::string& preferred);
// The preferred mode: device.json's power.mem_sleep, or on a development image kTestMemSleepKey's when
// it names a mode (or kNoSuspend), so a sleep state can be tried on a device without a new image. A release image
// never reads the key: a mode the device does not wake from must not be one setting away.
constexpr const char* kTestMemSleepKey = "persist.thimsy.power.mem_sleep";
std::string preferredMemSleep(const std::string& device, const std::string& test, bool devImage);
// The preferred mode once a deep sleep did not wake (io/DeepSleepGuard.h): "s2idle" where it would have
// been deep, else the mode as it is.
std::string withoutDeep(const std::string& offered, const std::string& preferred);
// A suspend the kernel refused: a driver was busy for a moment (the GPU with a frozen game's last job,
// a battery reading). Tried again with the screen dark, else one busy driver lights it again, maybe in
// a bag. The last try is in s2idle, which asks less of the firmware than deep. Never after a sleep
// that happened, and not once somebody wants the device up (Session::wantedUp). Given up, the screen stays
// off all the same (Session::stayDark).
constexpr int kSuspendTries = 5;
constexpr Ms kSuspendRetryMs = 1000;       // between two tries
constexpr Ms kSuspendGiveUpMs = 10000;     // a try that took this long (tasks that do not freeze: 20 s) is the last
enum class AfterRefusal { TryAgain, TryS2idle, GiveUp };
// refused: the tries so far; since: ms from the first one; deep: they were in deep.
AfterRefusal afterRefusal(int refused, Ms since, bool deep);

// "mem" if /sys/power/state offers it, else "freeze", else empty (the device can't sleep).
std::string chooseState(const std::string& offered);

// One line for the log, e.g. "signal group 1234 STOP", "write /sys/power/state mem",
// "module Perf restore".
std::string describe(const Step& s);

}  // namespace session
}  // namespace thimsy
