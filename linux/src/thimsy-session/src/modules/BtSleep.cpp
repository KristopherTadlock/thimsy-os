// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Bluetooth across a sleep (BtSleep.h).
#include "modules/BtSleep.h"

#include <stdio.h>

#include <string>
#include <utility>

namespace thimsy {
namespace session {

namespace {

constexpr const char* kHasBluetooth = "ro.thimsy.device.bluetooth";
constexpr const char* kEnabled = "persist.thimsy.bluetooth.enabled";
constexpr const char* kAgentReady = "sys.thimsy.btagent.ready";
constexpr const char* kResume = "sys.thimsy.bt.resume";
constexpr const char* kBluetoothdPid = "/run/bluetoothd.pid";
constexpr const char* kAgentPid = "/run/thimsy-btagent.pid";   // D35bluetooth's
constexpr const char* kToolsLog = "/run/thimsy/log/session-tools.log";

// The first line of a small file, without its newline; "" when it can't be read.
std::string firstLine(const std::string& path) {
    FILE* f = fopen(path.c_str(), "re");
    if (!f) return "";
    char buf[64] = {};
    const bool ok = fgets(buf, sizeof buf, f) != nullptr;
    fclose(f);
    if (!ok) return "";
    std::string s = buf;
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}

// The pidfile names a live process with this comm, as D35bluetooth's pid_of checks.
bool aliveAs(Context& ctx, const char* pidFile, const char* comm) {
    const pid_t pid = readPidFile(ctx.path(pidFile));
    if (pid <= 0) return false;
    return firstLine(ctx.path("/proc/" + std::to_string(pid) + "/comm")) == comm;
}

}  // namespace

BtSleepModule::BtSleepModule(RunFn run) : run_(std::move(run)) {
    if (!run_) run_ = [](const SpawnSpec& spec, int timeoutMs) { return runWait(spec, timeoutMs); };
}

void BtSleepModule::declare(Declarations& d) {
    d.sleepStep(SleepPhase::PreSuspend, kPreRank, kStepOff).sleepStep(SleepPhase::PostWake, kPostRank, kStepOn);
}

// As D35bluetooth's own test: the device has Bluetooth, the switch is on, and bluetoothd runs (its
// pidfile names a process whose comm is bluetoothd). Files and keys only: nothing is started.
bool BtSleepModule::bluetoothRuns(Context& ctx) const {
    if (ctx.store().get(kHasBluetooth) != "true" || ctx.store().get(kEnabled) != "1") return false;
    return aliveAs(ctx, kBluetoothdPid, "bluetoothd");
}

// The agent clears sys.thimsy.btagent.ready only on a clean exit; killed (D35bluetooth's stop sends
// KILL after 2 s) or crashed, the key stays 1. So the agent must also be alive by its pidfile.
bool BtSleepModule::agentRuns(Context& ctx) const {
    return ctx.store().get(kAgentReady) == "1" && aliveAs(ctx, kAgentPid, "thimsy-btagent");
}

SpawnSpec BtSleepModule::bluetoothctl(Context& ctx, const char* a, const char* b) const {
    SpawnSpec s;
    s.argv = {ctx.tool("bluetoothctl"), a, b};
    // As the session's other children: the root and the tools for --fake-hw runs.
    const std::string root = ctx.path("");
    if (!root.empty()) s.env.push_back("THIMSY_ROOT=" + root);
    s.logFile = ctx.path(kToolsLog);
    return s;
}

void BtSleepModule::onSleepStep(Context& ctx, SleepPhase phase, const std::string& id) {
    if (phase == SleepPhase::PreSuspend && id == kStepOff) {
        off_ = false;
        if (!bluetoothRuns(ctx)) return;
        // Bounded: the device waits for this step (kPowerOffTimeoutMs, under a second).
        const int status = run_(bluetoothctl(ctx, "power", "off"), kPowerOffTimeoutMs);
        off_ = true;   // even when it failed: the wake powers on either way
        ctx.log(status == 0 ? "Bluetooth controller off for the sleep"
                            : "bluetoothctl power off: exit " + std::to_string(status) + "; sleeping anyway");
        return;
    }
    if (phase == SleepPhase::PostWake && id == kStepOn) {
        if (!off_) return;
        off_ = false;
        if (ctx.store().get(kEnabled) != "1") return;   // turned off meanwhile
        if (agentRuns(ctx)) {
            // The agent powers on and reconnects on its own time; the value only has to change.
            ctx.store().set(kResume, std::to_string(static_cast<long long>(ctx.now())));
            ctx.log("Bluetooth: the pairing agent powers the controller on and reconnects the pads");
            return;
        }
        Context* c = &ctx;
        const pid_t pid = ctx.spawn(bluetoothctl(ctx, "power", "on"), [c](pid_t, int st) {
            if (exitCodeOf(st) != 0) c->log("bluetoothctl power on: exit " + std::to_string(exitCodeOf(st)));
        });
        ctx.log(pid > 0 ? "Bluetooth controller on (no pairing agent: no reconnect)"
                        : "Bluetooth controller: bluetoothctl power on could not start");
    }
}

std::unique_ptr<Module> makeBtSleepModule() {
    return std::unique_ptr<Module>(new BtSleepModule());
}

}  // namespace session
}  // namespace thimsy
