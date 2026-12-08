// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// BtSleep: Bluetooth across a sleep (BT-AGENT; linux/docs/session.md "BtSleep", linux/docs/bluetooth.md).
// Android's stack turns the controller off for a suspend and back on after it, and the pads the
// user registered come back. On Linux nothing did: the controller stayed powered through the
// suspend (its UART link may not survive it, and a powered controller can wake the device), and
// nothing reconnected a pad that waits for the host.
//
// Before the suspend (after Wi-Fi stops, rank kPreRank): when Bluetooth runs (device.json has it,
// persist.thimsy.bluetooth.enabled is 1 and bluetoothd is alive by its pidfile and /proc comm, as
// D35bluetooth checks), the module notes it and runs `bluetoothctl power off`, waiting at most
// kPowerOffTimeoutMs (the rule: a sleep step stays under a second). With Bluetooth off it does
// nothing at all: no process is started.
// After the wake (after Wi-Fi, rank kPostRank): only when it powered the controller off, it asks the
// pairing agent (sys.thimsy.btagent.ready=1 and alive by /run/thimsy-btagent.pid and its comm) to
// power it on and connect the paired, trusted input devices (sys.thimsy.bt.resume; the agent bounds
// it: 4 devices, 8 s each, 40 s in all), or, with no live agent, starts `bluetoothctl power on`
// without waiting.
//
// The doze runs no sleep step (core/SleepPlan.h), so Bluetooth stays on while the screen is off for
// a scrape, as on Android.
#pragma once

#include <sys/types.h>

#include <functional>
#include <memory>
#include <string>

#include "core/Module.h"
#include "core/SleepPlan.h"
#include "io/Proc.h"

namespace thimsy {
namespace session {

class BtSleepModule : public Module {
 public:
    // Starts the program and waits up to timeoutMs (io/Proc.h's runWait by default; tests give theirs).
    using RunFn = std::function<int(const SpawnSpec& spec, int timeoutMs)>;

    static constexpr int kPreRank = sleeprank::kWifi + 50;       // after Wi-Fi, before the backlight
    static constexpr int kPostRank = sleeprank::kWakeWifi + 50;  // after Wi-Fi comes back
    static constexpr int kPowerOffTimeoutMs = 900;
    static constexpr const char* kStepOff = "bt-off";
    static constexpr const char* kStepOn = "bt-on";

    explicit BtSleepModule(RunFn run = nullptr);

    const char* name() const override { return "BtSleep"; }
    void declare(Declarations& d) override;
    void onSleepStep(Context& ctx, SleepPhase phase, const std::string& id) override;

    // True between a sleep that powered the controller off and the wake that powers it on.
    bool poweredOff() const { return off_; }

 private:
    bool bluetoothRuns(Context& ctx) const;
    bool agentRuns(Context& ctx) const;
    SpawnSpec bluetoothctl(Context& ctx, const char* a, const char* b) const;

    RunFn run_;
    bool off_ = false;
};

std::unique_ptr<Module> makeBtSleepModule();

}  // namespace session
}  // namespace thimsy
