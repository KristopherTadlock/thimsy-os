// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Doze module (DOZE's docked doze; W40-D7d; DECISIONS.md CU-W40-D7-4; controls.md Q9): docked to
// a TV on outside power, a sleep is a doze, so a controller's button can wake the device, as
// nano-144's DockWake does (OWNER_DECISIONS_43 fix-nanousb-5, fix-nanousb-6 and fix-review3-1,
// written again from their text: "when docked, any controller input or the power button wakes it";
// on battery or undocked nothing changes). I5: no code from Nano.
//
//   - docked: a TV or monitor reads connected (DisplayRoute's sys.thimsy.display.hdmi, or .docked),
//     as nano-144's dockedNow() is a USB-C dock or a DisplayPort monitor, whatever the display mode;
//   - while docked on outside power, the module holds a doze (its doze reason), as nano-144's
//     nano_dock wakelock keeps the SoC up: the screen goes off and the game stops, nothing suspends.
//     Undocking or unplugging while dozing lets the doze go, and the sleep completes (the suspend);
//   - while the device dozes for it, sys.thimsy.dock.idle is "1" (else "0"): padd arms its dock wake
//     on it while a game is in front and at the home, except while Nano's own sleep loop holds the
//     screen off (sys.gammaos.nano.screenoff), which wakes on a button through its Dock seam
//     (nano/platform/seams/Dock.h);
//   - its request "wake" ends the doze with the screen on (Services::wakeScreen), as the power key
//     does. padd asks it for a button under a game and at the home; Nano's
//     sys.gammaos.nano.dowake asks it from its own sleep loop (controlkeys.d/dock-wake.inc).
//     Outside a doze it does nothing and answers ok.
//
// nano-144 also wakes a sleeping Cube when a monitor or dock is plugged in. Linux cannot: undocked,
// the device suspends, and a TV's hot-plug is not a wakeup source here (a Phase 0 check per family).
// device.json power.dock_wake false turns the module off.
#pragma once

#include <memory>
#include <string>

#include "core/Module.h"

namespace thimsy {
namespace session {

// The rule, pure. docked: a TV or monitor connected; powered: outside power; sleeping: the session's
// sys.thimsy.power.state is "sleeping".
struct DockDoze {
    static bool holds(bool docked, bool powered) { return docked && powered; }
    static bool idle(bool docked, bool powered, bool sleeping) { return sleeping && holds(docked, powered); }
};

std::unique_ptr<Module> makeDozeModule();

}  // namespace session
}  // namespace thimsy
