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

// Who has focus when an overlay is raised (PLAN.md section 2.0, D13): Nano's own menus, an app, a
// game, or the drastic-nano DS player (a native process, no package). The answer drives the Close
// Game / Close App row and its label, the confirmation dialog, what is suspended and what is closed,
// and the CPU Quick Menu (nano-rescue), so all of them agree.
//
// Nano's launch flag (sys.gammaos.nano.app_launched + launched_pkg) only knows the apps Nano itself
// started. The app really in front is sys.gammaos.gamepad.fg_pkg, which system_server publishes on
// every task change (GammapadVibrationBridge): a browser a game opened, or an app that came up from
// outside Nano's launcher (a USB-attach intent, a notification action, adb), counts too.
//
// No Android code here: the overlay, nano-rescue and the host tests share it.
#pragma once

#include <string>

namespace android {
namespace nanofocus {

enum class FocusKind {
    None,        // Nano's menus have focus (the home, or the overlay up as the launcher)
    App,         // an app (anything that is not this launch's game)
    Game,        // the package this launch's ROM runs in, while it has focus
    NativeGame,  // a drastic-nano session (no package; closed and frozen by pid)
};

struct FocusInputs {
    std::string fgPkg;        // sys.gammaos.gamepad.fg_pkg
    bool drasticSession = false;   // sys.gammaos.drastic_nano.session
    bool nanoShownAsHome = false;  // the overlay was already up as the launcher when the summon came
    bool coldBootHome = false;     // not the overlay instance: the DRM home is in front
    std::string launchedPkg;  // sys.gammaos.nano.launched_pkg (informational: the app Nano started)
    std::string romHostPkg;   // the package this launch's ROM runs in (launch_app while a ROM launch)
    bool romLaunch = false;   // gameOnMonitor()'s ROM signals: launch_game, launch_rom, this launch's game file
};

struct Focus {
    FocusKind kind = FocusKind::None;
    std::string pkg;   // the package to suspend and close (empty for None and NativeGame)

    bool any() const { return kind != FocusKind::None; }
    bool game() const { return kind == FocusKind::Game || kind == FocusKind::NativeGame; }
    bool operator==(const Focus& o) const { return kind == o.kind && pkg == o.pkg; }
};

// A package that is never "an app with focus": the framework, SystemUI, the Android launcher
// (Trebuchet, which crash-loops in Nano mode), and ShaderControl, which hosts the Nano Keyboard and
// NanoPauseActivity (a transparent activity Nano itself puts in front). A name without a dot is not a
// real package (a stale or garbled property).
inline bool isSystemPkg(const std::string& pkg) {
    if (pkg.empty() || pkg.find('.') == std::string::npos) return true;
    static const char* const kSystem[] = {
        "android", "com.android.systemui", "com.android.launcher3", "com.gammaos.shadercontrol",
    };
    for (const char* s : kSystem)
        if (pkg == s) return true;
    return false;
}

// Rules, in order (PLAN.md section 2.0):
//   1. the cold-boot home, or the overlay already up as the launcher: Nano's menus have focus;
//   2. a drastic-nano session: the native game;
//   3. no focused package, or one of the system's: nothing;
//   4. a ROM launch whose own package has focus: the game; any other package: an app (a browser a
//      game opened, RetroArch opened from its own icon, an app Nano never started).
inline Focus resolve(const FocusInputs& in) {
    Focus f;
    if (in.coldBootHome || in.nanoShownAsHome) return f;
    if (in.drasticSession) {
        f.kind = FocusKind::NativeGame;
        return f;
    }
    if (isSystemPkg(in.fgPkg)) return f;
    f.pkg = in.fgPkg;
    f.kind = (in.romLaunch && !in.romHostPkg.empty() && in.fgPkg == in.romHostPkg) ? FocusKind::Game
                                                                                  : FocusKind::App;
    return f;
}

}  // namespace nanofocus
}  // namespace android
