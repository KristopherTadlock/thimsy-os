// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Charge module (CHARGE-SCREEN; FEATURE-GAPS Y-10; DECISIONS.md CU-CHARGE-SCREEN): charging while
// off. When a charger switched the device on, U-Boot's boot.cmd adds thimsy.boot_reason=charger to
// the command line (patch 0900 in gpl/board/rk3566/uboot/patches/) and S00base records it as
// sys.thimsy.boot.reason. Then, instead of Nano and the deferred services, the session shows the
// charge screen, thimsy-charge (linux/src/thimsy-charge/), as Android's off-mode charger shows its
// battery:
//
//   start     at the session's start, before Nano: the module holds Nano (Context::holdNanoForLaunch;
//             the supervisor then spawns no Nano at all, CU-CHARGE-SCREEN-3) and starts thimsy-charge
//             with the device's facts (device.json's panel.rotation and power.key.match.name).
//   boot      thimsy-charge exits 0 after Power is held 2 s (Android's charger): the hold ends and
//             the session starts Nano as on any boot, without a restart; Nano's first frame then
//             runs the deferred services. The same when thimsy-charge fails or dies (it could not
//             show the screen: the device boots as it did without the feature).
//   poweroff  thimsy-charge exits 3 when the charger stayed out 10 s (Android's charger): the
//             session's orderly power-off.
//
// sys.thimsy.charge.state says where it is ("charging", "boot", "poweroff"), so a session that
// starts again in the same boot (a crash) does not show the charge screen a second time once it
// ended; while it was still charging, the new session stops the old screen (its pid is in
// /run/thimsy/charge.pid) and starts its own. Nothing runs on any other boot: the module reads one
// key at its start and does nothing more.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "core/Module.h"

namespace thimsy {
namespace session {

extern const char kKeyBootReason[];    // sys.thimsy.boot.reason, S00base's record
extern const char kKeyChargeState[];   // sys.thimsy.charge.state
extern const char kChargePidFile[];    // /run/thimsy/charge.pid
extern const char kChargeTool[];       // /usr/bin/thimsy-charge

// thimsy-charge's exit codes (rust/crates/thimsy-charge/src/core/args.rs, EXIT_BOOT and EXIT_POWER_OFF;
// the same numbers, written again here: two programs).
constexpr int kChargeExitBoot = 0;
constexpr int kChargeExitPowerOff = 3;

// Suspend between the screen's refreshes (thimsy-charge --suspend). Off until Phase 0 shows on an ARC
// that the RK817 keeps charging in suspend and that the RTC alarm and the power key wake it
// (TODO.md, "Catch-up CHARGE-SCREEN"); until then the program sleeps in poll() with the panel off.
constexpr bool kChargeSuspend = false;

// How the charge screen ended, from its wait status.
enum class ChargeEnd { Boot, PowerOff };
ChargeEnd chargeEndFor(int waitStatus);

// thimsy-charge's command line for this device: --rotation from panel.rotation (0, 90, 180 or 270
// only), --power-key from power.key.match.name, --suspend when asked.
std::vector<std::string> chargeArgv(const std::string& tool, const json::Value& device, bool suspend);

std::unique_ptr<Module> makeChargeModule();

}  // namespace session
}  // namespace thimsy
