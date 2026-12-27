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
//     game opened the card itself), and the route is applied when the game ends. A game that is only
//     starting holds it too, on the screen it was asked for (Module::onLaunchScreen). An unplug during a
//     game is the stage's to handle (STAGE-2's ladder reads .hdmi "0" with .docked "1").
//   - Nano reads .output at each start and shows there (its Linux Display, Display.h), and while it
//     runs at its home it follows a new .output in place: it splashes again on the named connector and
//     lays its home out at the new size, as Android moves its home to the monitor in the same process
//     (CU-W40-D7-3, replacing CU-DISP-OUT-3's restart). It writes what it shows
//     (sys.thimsy.display.shown); the module asks nothing of it.
//   - With device.json outputs.poll_ms, the connectors are also read at that rate, for a device whose
//     HDMI sends no HOTPLUG uevent on card0. TODO(Phase 0, DISP-OUT): `udevadm monitor -k -s drm` on
//     each ARC while plugging a TV; if nothing comes, set poll_ms (2000) in its device.json.
// Nothing runs per frame: the module wakes only for a drm uevent, a watched key, its settle timer
// and, only where device.json asks for it, the poll.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/DisplayRoute.h"
#include "core/Module.h"

namespace thimsy {
namespace session {

std::unique_ptr<Module> makeDisplayRouteModule();

class Sysfs;
// device.json's outputs.external, in its order (a malformed connector name left out, and logged
// when logLeftOut). The DualScreen module reads the same list.
std::vector<DisplayOutputSpec> listedOutputs(Context& ctx, bool logLeftOut);
// Every connector of /sys/class/drm by name, true while its status reads connected (two cards with
// one name: connected if either is).
std::map<std::string, bool> connectedConnectors(const Sysfs& sysfs);

}  // namespace session
}  // namespace thimsy
