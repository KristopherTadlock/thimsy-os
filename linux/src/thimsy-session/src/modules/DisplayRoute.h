// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The DisplayRoute module (DISP-OUT; FEATURE-GAPS D-2, D-10; DECISIONS.md CU-DISP-OUT; linux/docs/
// session.md "Docked output"): the HDMI hotplug watch and where Nano shows.
//
//   - It hears drm uevents (HOTPLUG=1, a connector added or removed), waits for them to settle
//     (kDisplaySettleMs, or device.json outputs.settle_ms) and reads every
//     /sys/class/drm/card<N>-<connector>/status; also when persist.gammaos.display.mode or Nano's ask
//     for the panel (sys.thimsy.display.panel_notice) changes. core/DisplayRoute.h decides.
//   - It publishes sys.thimsy.display.hdmi and .external at once, and .docked and .output when the
//     route changes, except while a game runs: a plug-in during a game keeps the game's output (the
//     game opened the card itself), and the route is applied when the game ends. An unplug during a
//     game is the stage's to handle (STAGE-2's ladder reads .hdmi "0" with .docked "1").
//   - Nano reads .output at each start and shows there (its Linux Display, Display.h), then writes
//     what it shows (sys.thimsy.display.shown). When that differs from the route while Nano runs at
//     its home, awake, the module asks the session to start Nano again (restart-nano), once per
//     output: Nano lays its home out at the screen's size when it starts, so a new screen is a new
//     Nano (CU-DISP-OUT-3). Nano's "shown" counts only while its display is up
//     (sys.gammaos.nano.drm_active "1"): at a launch Nano stops its display first.
//   - With device.json outputs.poll_ms, the connectors are also read at that rate, for a device whose
//     HDMI sends no HOTPLUG uevent on card0. TODO(Phase 0, DISP-OUT): `udevadm monitor -k -s drm` on
//     each ARC while plugging a TV; if nothing comes, set poll_ms (2000) in its device.json.
// Nothing runs per frame: the module wakes only for a drm uevent, a watched key, its settle timer
// and, only where device.json asks for it, the poll.
#pragma once

#include <memory>

#include "core/DisplayRoute.h"
#include "core/Module.h"

namespace thimsy {
namespace session {

std::unique_ptr<Module> makeDisplayRouteModule();

}  // namespace session
}  // namespace thimsy
