// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Perf: Quick Menu > Device > Performance Mode, the fixed performance mode and Battery Saver
// (FEATURE-GAPS S-4, S-22; linux/docs/session.md "Performance and Battery Saver"; DECISIONS.md
// CU-SESSION-SYS). Root runs the family hook's actions, which Nano (user nano) cannot:
//
//   perf:stock|max|powersave   the user's mode: the hook's perf-<mode>, and the mode is kept
//   perf:fixed-on|off          a game's fixed performance mode (sys.gammaos.nano.fixedperf, G9-13):
//                              fixedperf-on; off runs fixedperf-off, then the kept mode again. It ends
//                              with the program too: the menu that asked for it may be gone by then
//
// While Battery Saver is on (persist.thimsy.power.saver=1, Android's global low_power through
// SEAM-SYS's alias) the hook runs perf-powersave whatever the mode, and the mode comes back when it
// goes off. As on Android, Battery Saver turns off when a charger comes online (a power_supply
// uevent) and cannot be turned on while one is (PowerManagerService refuses low power mode while
// powered). The fixed mode wins over both while it is on.
//
// While a launched program starts (its process is there, its first frame is not, kStartBoostMs at most)
// the everyday mode "stock" runs perf-max: a start is seconds of work on one core after another, which
// schedutil answers late. "powersave", Battery Saver and the fixed mode are kept as they are
// (CU-ARCD-JOEY64-4).
//
// The action in force is published as sys.thimsy.perf.action, the mode as sys.thimsy.perf.mode and
// the fixed mode as sys.thimsy.perf.fixed. The boot keeps the hook's "boot" clocks until the menu's
// first frame is on the screen (sys.thimsy.nano.menu_shown=1, which Nano's display raises), and no
// longer than 30 s after Nano first started; then the mode applies. A request or Battery Saver before
// that applies at once, and so does a session that starts again after the menu showed. The charge
// screen keeps the boot clocks: Nano has not started. Each wake applies the mode again (a post-wake
// sleep step), as Android's nanoRestorePerfClock does.
//
// Hook runs are children, one at a time, in order; a newer profile replaces a profile still
// waiting. Nothing runs per frame: the module acts on a request, a key change, a power_supply
// uevent or a wake.
#pragma once

#include <memory>
#include <set>
#include <string>

#include "core/Module.h"
#include "io/Sysfs.h"

namespace thimsy {
namespace session {
namespace perf {

constexpr const char* kModeKey = "sys.thimsy.perf.mode";        // stock, max or powersave
constexpr const char* kActionKey = "sys.thimsy.perf.action";    // the hook action in force
constexpr const char* kFixedKey = "sys.thimsy.perf.fixed";      // "1" while the fixed mode is on
constexpr const char* kSaverKey = "persist.thimsy.power.saver"; // Battery Saver ("1" on)
// The user's mode as Nano keeps it on both builds; the mode a fresh boot starts from.
constexpr const char* kUserModeKey = "persist.gammaos.performance_mode";
constexpr const char* kMenuShownKey = "sys.thimsy.nano.menu_shown";    // Nano's display: "1", once a boot
constexpr const char* kFirstFrameKey = "sys.thimsy.nano.first_frame";  // "0" as the session starts Nano
constexpr Ms kStartOverMs = 30000;
constexpr const char* kGamePidKey = "sys.thimsy.game.pid";      // Launch: the program's process
constexpr const char* kGameDrawnKey = "sys.thimsy.game.drawn";  // the stage: set at its first frame
// A program whose first frame nobody reports gets the full clocks no longer than this.
constexpr Ms kStartBoostMs = 30000;

struct State {
    std::string mode = "stock";
    bool fixed = false;
    bool saver = false;
    bool starting = false;   // a program was started and has not drawn yet
};

// stock, max or powersave (Android's setclock_<mode>.sh names).
bool validMode(const std::string& mode);
// The hook action for a state: fixedperf-on while fixed, else perf-powersave while the saver is on,
// else perf-<mode>, with perf-max for stock while a program starts.
std::string actionFor(const State& s);
// The actions a hook lists on its "# thimsy-hook-actions:" header line (linux/docs/init.md), in
// its first 64 lines; empty when it has none.
std::set<std::string> hookActions(const std::string& hookText);
// True when a supply under /sys/class/power_supply that is not a battery reads online=1 (Mains,
// USB, USB-C ...): outside power, as Android's "powered".
bool chargerOnline(const Sysfs& sysfs);

}  // namespace perf

std::unique_ptr<Module> makePerfModule();

}  // namespace session
}  // namespace thimsy
