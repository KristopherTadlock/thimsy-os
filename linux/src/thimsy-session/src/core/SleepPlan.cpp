// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/SleepPlan.h"

#include <signal.h>

#include <algorithm>
#include <climits>
#include <sstream>

namespace thimsy {
namespace session {
namespace {

// The words of a sysfs choice file, brackets removed: "s2idle [deep]" -> {s2idle, deep}.
std::vector<std::string> words(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    std::string w;
    while (in >> w) {
        if (w.size() >= 2 && w.front() == '[' && w.back() == ']') w = w.substr(1, w.size() - 2);
        out.push_back(w);
    }
    return out;
}

bool offers(const std::string& text, const std::string& word) {
    for (const std::string& w : words(text)) {
        if (w == word) return true;
    }
    return false;
}

Step prop(const char* key, const char* value) {
    Step s(StepKind::SetProp, key, value);
    return s;
}

// A step and where it goes: by rank, then (module steps only) by the rank the module asked for.
struct Ranked {
    int rank;
    int sub;
    Step step;
};

// The built-in steps (ascending ranks) with the phase's module steps put in by rank (SleepPlan.h).
// last: the rank of the step nothing may follow.
std::vector<Step> withModules(std::vector<Ranked> list, const std::vector<ModuleStep>& mods, SleepPhase phase,
                              int last) {
    for (const ModuleStep& m : mods) {
        if (m.phase != phase) continue;
        Step s(StepKind::Module, m.module, m.id);
        s.hook = m.hook;
        list.push_back(Ranked{m.rank >= last ? last - 1 : m.rank, m.rank, s});
    }
    std::stable_sort(list.begin(), list.end(), [](const Ranked& a, const Ranked& b) {
        return a.rank != b.rank ? a.rank < b.rank : a.sub < b.sub;
    });
    std::vector<Step> out;
    out.reserve(list.size());
    for (Ranked& r : list) out.push_back(std::move(r.step));
    return out;
}

}  // namespace

std::string chooseMemSleep(const std::string& offered, const std::string& preferred) {
    std::string want = preferred.empty() ? "deep" : preferred;
    if (offers(offered, want)) return want;
    if (offers(offered, "s2idle")) return "s2idle";
    return "";
}

std::string preferredMemSleep(const std::string& device, const std::string& test, bool devImage) {
    if (devImage && (test == "deep" || test == "s2idle" || test == "shallow" || test == kNoSuspend)) return test;
    return device;
}

std::string withoutDeep(const std::string& offered, const std::string& preferred) {
    return chooseMemSleep(offered, preferred) == "deep" ? "s2idle" : preferred;
}

std::string chooseState(const std::string& offered) {
    if (offers(offered, "mem")) return "mem";
    if (offers(offered, "freeze")) return "freeze";
    return "";
}

SleepPlan planSleep(const SleepContext& ctx) {
    using namespace sleeprank;
    std::vector<Ranked> sleep;
    auto add = [](std::vector<Ranked>* list, int rank, Step s) {
        list->push_back(Ranked{rank, INT_MIN, std::move(s)});
    };
    add(&sleep, kPowerState, prop("sys.thimsy.power.state", "sleeping"));
    if (ctx.gamePgid > 0) {
        Step s(StepKind::SignalGroup);
        s.pgid = ctx.gamePgid;
        s.signal = SIGSTOP;
        add(&sleep, kStopGame, s);
    }
    if (ctx.wifiRunning) add(&sleep, kWifi, Step(StepKind::Script, "D30net", "stop"));
    if (ctx.hasBacklight) add(&sleep, kBacklight, Step(StepKind::BacklightOff));
    add(&sleep, kSync, Step(StepKind::Sync));
    if (ctx.hasFamilyHook) add(&sleep, kFamilyHook, Step(StepKind::Hook, "", "sleep-pre"));
    std::string mode = chooseMemSleep(ctx.memSleepOffered, ctx.preferredMemSleep);
    if (!mode.empty()) add(&sleep, kMemSleep, Step(StepKind::WriteSysfs, kMemSleepFile, mode));
    std::string state = chooseState(ctx.stateOffered);
    if (!state.empty()) add(&sleep, kSuspend, Step(StepKind::Suspend, "/sys/power/state", state));

    std::vector<Ranked> wake;
    if (ctx.hasBacklight) add(&wake, kWakeBacklight, Step(StepKind::BacklightRestore));
    if (ctx.hasFamilyHook) add(&wake, kWakeFamilyHook, Step(StepKind::Hook, "", "sleep-post"));
    if (ctx.gamePgid > 0) {
        Step s(StepKind::SignalGroup);
        s.pgid = ctx.gamePgid;
        s.signal = SIGCONT;
        add(&wake, kWakeGame, s);
    }
    if (ctx.wifiRunning) add(&wake, kWakeWifi, Step(StepKind::Script, "D30net", "follow"));
    add(&wake, kWakePowerState, prop("sys.thimsy.power.state", "awake"));

    SleepPlan p;
    p.sleep = withModules(std::move(sleep), ctx.moduleSteps, SleepPhase::PreSuspend, kSuspend);
    p.wake = withModules(std::move(wake), ctx.moduleSteps, SleepPhase::PostWake, kWakePowerState);
    return p;
}

DozePlan planDoze(const SleepContext& ctx) {
    DozePlan d;
    d.doze.push_back(prop("sys.thimsy.power.state", "sleeping"));
    if (ctx.gamePgid > 0) {
        Step s(StepKind::SignalGroup);
        s.pgid = ctx.gamePgid;
        s.signal = SIGSTOP;
        d.doze.push_back(s);
    }
    if (ctx.hasBacklight) d.doze.push_back(Step(StepKind::BacklightOff));

    if (ctx.hasBacklight) d.wake.push_back(Step(StepKind::BacklightRestore));
    if (ctx.gamePgid > 0) {
        Step s(StepKind::SignalGroup);
        s.pgid = ctx.gamePgid;
        s.signal = SIGCONT;
        d.wake.push_back(s);
    }
    d.wake.push_back(prop("sys.thimsy.power.state", "awake"));
    return d;
}

namespace {

SleepPlan withoutTheDoze(SleepPlan p) {
    std::vector<Step> rest;
    for (const Step& s : p.sleep) {
        const bool done = (s.kind == StepKind::SetProp && s.target == "sys.thimsy.power.state") ||
                          (s.kind == StepKind::SignalGroup && s.signal == SIGSTOP) ||
                          s.kind == StepKind::BacklightOff;
        if (!done) rest.push_back(s);
    }
    p.sleep = rest;
    return p;
}

}  // namespace

SleepPlan planSleepAfterDoze(const SleepContext& ctx) { return withoutTheDoze(planSleep(ctx)); }

bool sleepsWithoutSuspend(const SleepContext& ctx) { return ctx.preferredMemSleep == kNoSuspend; }

SleepPlan planScreenOff(const SleepContext& ctx) {
    SleepPlan p = planSleep(ctx);
    std::vector<Step> held;
    for (Step& s : p.sleep) {
        if (s.kind == StepKind::Suspend || (s.kind == StepKind::WriteSysfs && s.target == kMemSleepFile))
            continue;
        if (s.kind == StepKind::Hook) {   // sleep-pre only readies the suspend
            if (!ctx.hookSavesPower) continue;
            s.value = "perf-powersave";
        }
        // Right after the power state. Before a suspend the screen waits for Wi-Fi to stop, about 2 s; a
        // second, impatient tap in that time would wake a device that hears every tap.
        const bool off = s.kind == StepKind::BacklightOff && !held.empty();
        held.insert(off ? held.begin() + 1 : held.end(), std::move(s));
    }
    p.sleep = std::move(held);
    return p;
}

SleepPlan planScreenOffAfterDoze(const SleepContext& ctx) { return withoutTheDoze(planScreenOff(ctx)); }

std::string describe(const Step& s) {
    switch (s.kind) {
        case StepKind::SetProp: return "set " + s.target + "=" + s.value;
        case StepKind::SignalGroup:
            return "signal group " + std::to_string(s.pgid) + " " +
                   (s.signal == SIGSTOP ? "STOP" : s.signal == SIGCONT ? "CONT" : std::to_string(s.signal));
        case StepKind::Script: return "script " + s.target + " " + s.value;
        case StepKind::Hook: return "hook " + s.value;
        case StepKind::BacklightOff: return "backlight off";
        case StepKind::BacklightRestore: return "backlight restore";
        case StepKind::Sync: return "sync";
        case StepKind::WriteSysfs: return "write " + s.target + " " + s.value;
        case StepKind::Suspend: return "suspend " + s.target + " " + s.value;
        case StepKind::Module: return "module " + s.target + " " + s.value;
    }
    return "?";
}

}  // namespace session
}  // namespace thimsy
