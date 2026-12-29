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

// What a power hold the platform reports (nanoplat::Power::takePowerHold, parity plan item 5) does,
// at the home and over a game. Pure: no property read and no platform call, so the host unit tests
// run it as it is (test/unit/NanoPowerHold_test.cpp). NanoMenuInput.cpp's pollInput asks
// homePowerMenu, NanoMenuOverlay.cpp's overlayPoll asks overlayAction and carries the answer out.
//
// The rules are Android's: PhoneWindowManager toggles the overlay over an app on a power hold, and
// on the overlay or wallpaper home it sends the "powermenu" nav hook, which opens Quick Menu > Power
// when the menu is on screen. On Android the firmware's Power never reports a hold (PhoneWindowManager
// does this work), so these run only where a platform's power owner reports one (Linux's session).
#pragma once

#include <string>

namespace android {
namespace powerhold {

// What the overlay does with a taken hold.
enum class OverlayAct {
    None,       // nothing: no hold, a shutdown under way, or a pop-up / no menu on the home
    Raise,      // not shown: raise as a power hold (show_overlay with no summon code)
    Hide,       // shown over a game: hide whatever overlay is up and resume the game
    PowerMenu,  // shown as the home (the wallpaper): Quick Menu > Power, as at the home
};

// taken: the platform reported a new hold this poll. shutdown: the platform's shutdown is under way
// (the hold is dropped, the game is being let go). shown: the overlay is up. wallpaper: it is up as
// the home, no game behind it. promptUp: a Nano pop-up is up (a hold is dropped, as scripted nav is).
// menuOn: the XMB menu is on screen (mPs3Xmb; false on the setup wizard and the boot screens).
inline OverlayAct overlayAction(bool taken, bool shutdown, bool shown, bool wallpaper, bool promptUp,
                                bool menuOn) {
    if (!taken || shutdown) return OverlayAct::None;
    if (!shown) return OverlayAct::Raise;
    if (wallpaper) return (!promptUp && menuOn) ? OverlayAct::PowerMenu : OverlayAct::None;
    return OverlayAct::Hide;
}

// Whether a raise over an app opens the Quick Menu itself. summon: qs_summon's code (1: the function
// button). powerRaise: raised by a power hold (overlaypause::RaiseKind::PowerHold), which has no code.
// The XMB only needs its first category selected for that; in an ES-DE theme, Minima or the DSi theme
// the Quick Menu is a level of its own, and a power hold over a game showed the game list instead.
// goingHome: raised by the way home (sys.gammaos.nano.go_home), which has no code either: the home comes
// up, not the Quick Menu for one frame first (CU-ARCD-17).
inline bool raiseOpensQuickMenu(int summon, bool powerRaise, bool wallpaper, bool goingHome) {
    return !wallpaper && !goingHome && (summon == 1 || (summon == 0 && powerRaise));
}

// Whether the home opens Quick Menu > Power on a taken hold. overlayMode: this Nano is the overlay
// (overlayAction answers there, and pollInput does not take the hold, so the overlay's poll gets it).
inline bool homePowerMenu(bool taken, bool overlayMode, bool promptUp, bool menuOn) {
    return taken && !overlayMode && !promptUp && menuOn;
}

// Whether a process is RetroArch, by its own name: CMDLINE is what /proc/<pid>/cmdline starts with, up
// to the first NUL. The Android app (each of its packages, "<package>" or "<package>:<process>") or
// Linux's program; not a command that only names the package among its arguments (cmd, am), which made a
// shutdown wait for an exit and arm Quick Resume for a game that had ended.
inline bool isRetroArchProcess(const char* cmdline) {
    const std::string name = cmdline;
    static const std::string kPkg = "com.retroarch";
    if (name.compare(0, kPkg.size(), kPkg) == 0)
        return name.size() == kPkg.size() || name[kPkg.size()] == '.' || name[kPkg.size()] == ':';
    return name.substr(name.rfind('/') + 1) == "retroarch";   // rfind's npos + 1 is 0
}

// What Nano's own shutdown (NanoMenuSystem.cpp's prepareShutdown, Quick Menu > Power) does about a
// running RetroArch game before the power action.
struct ShutdownExit {
    bool keepPrime = false;  // shutting_down=1, so the game's end does not clear its Quick Resume prime
    bool rearm = false;      // the running game's prime is armed again
    bool sendKey = false;    // the exit key is sent, and its save and quit waited for
};
// running: a RetroArch game runs. platformCloses: the power action closes it itself, with its save
// (Power::powerActionClosesGame; Linux), and no exit key could reach it. restart: a reboot or a power
// off (the next boot resumes), not safe mode or the like. quickResume: the switch and the Cap.
inline ShutdownExit shutdownExit(bool running, bool platformCloses, bool restart, bool quickResume) {
    ShutdownExit e;
    if (!running) return e;
    e.keepPrime = true;
    e.rearm = restart && quickResume;
    e.sendKey = !platformCloses;
    return e;
}

}  // namespace powerhold
}  // namespace android
