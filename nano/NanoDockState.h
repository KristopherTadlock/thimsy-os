/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// What Nano holds about the screens (Dual Screen, which screen is the monitor), worked out afresh from the
// displays that are there now (dockwake52, owner build 51 finding: a dock removed while the device slept
// left Nano in Dual Screen with no menu). Nothing here remembers the last answer: followDisplay0 asks it
// each time it looks, so a display that went while Nano was not looking (asleep, parked behind a game) or
// whose removal reached SurfaceFlinger late is dealt with at the next look. Pure, so host tests can use it.
#pragma once

#include "NanoDisplayTarget.h"

namespace android {
namespace nanodock {

struct Screens {
    bool targetMonitor = false;   // the target (display 0, where the main screen is) is the monitor
    bool dual = false;            // a second screen exists: Nano draws its second-screen surfaces on it
    int secondIndex = -1;         // its display, an index into the displays
    bool secondIsMonitor = false; // it is the monitor (the built-in screen is the main screen)
    bool monitorSecond = false;   // the monitor is beside the built-in screen as the main screen
    bool keepDual = false;        // leave Dual Screen as it is: the panel is blank for a moment around sleep
    bool monitorGone = false;     // a monitor that is unplugged is still listed (Choice::ghost)
};

// The screens for a choice (nanodisplay::choose over the live displays). dualOn: Nano holds Dual Screen
// now. blankIsSecond: the panel blanked beside the monitor is the one Nano's second screen is on; the
// panel blanks before the monitor around sleep and Dual Screen stays on then (it turns on only once the
// panel shows something, but turns off only when the monitor or the panel is really gone).
inline Screens derive(const nanodisplay::Choice& c, bool panelIsMain, bool dualOn, bool blankIsSecond) {
    Screens s;
    s.targetMonitor = c.monitor;
    s.monitorGone = c.ghost;
    const nanodisplay::SecondScreen sec = nanodisplay::secondScreen(c, panelIsMain);
    s.secondIndex = sec.index;
    s.dual = sec.index >= 0;
    s.secondIsMonitor = s.dual && sec.monitor;
    s.monitorSecond = c.secondMonitor >= 0;
    s.keepDual = dualOn && c.monitor && c.second < 0 && c.blankSecond >= 0 && blankIsSecond;
    return s;
}

// Dual Screen was on and is over, with nothing keeping it: the surfaces on the second screen go, the UI
// comes back to the main screen, and what was on the second screen (an app opened there, the menu over a
// game, a game moved to it) goes or comes back. Not while the second screen is only blank around sleep.
inline bool secondScreenGone(bool dualOn, const Screens& now) {
    return dualOn && !now.dual && !now.keepDual;
}

// The same ghost on a platform whose displays are named by another process (Linux: thimsy-session
// names the output and the second screen, and supplies the DRM facts; SYNC54 slice 6). The dock
// removed while the device slept leaves the monitor still named at the wake, before the session's
// hotplug settle re-reads the connectors: a named monitor whose connector the facts say is not
// connected is a ghost, and Nano is on the built-in screen alone until the session names a real
// one. Facts not known (the session has not published them) never make a ghost: the named screen
// stands, as before.
struct WakeFacts {
    bool known = false;             // the platform published its connector facts
    bool monitorNamed = false;      // a monitor is named as the main or the second screen
    bool monitorConnected = false;  // its connector reads connected in those facts
};
inline bool ghostMonitor(const WakeFacts& f) {
    return f.known && f.monitorNamed && !f.monitorConnected;
}
// On a ghost, Dual Screen is over and the panel is the main screen, whatever was named.
inline bool singleScreenOnWake(const WakeFacts& f) { return ghostMonitor(f); }

}  // namespace nanodock
}  // namespace android
