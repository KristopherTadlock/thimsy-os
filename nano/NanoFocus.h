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
// outside Nano's launcher (a USB-attach intent, a notification action, adb), counts too. With no task
// left (the last app exited: Nano's home is a layer, not an activity) it is empty.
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

// The package fg_pkg stands for. Before system_server first publishes it (fgPublished: the property
// exists) the app Nano launched stands in; once published, empty means no app is in front, whatever
// Nano's launch flag still says.
inline std::string frontPkg(const std::string& fgPkg, bool fgPublished, bool appLaunched,
                            const std::string& launchApp) {
    if (fgPkg.empty() && !fgPublished && appLaunched) return launchApp;
    return fgPkg;
}

// Whether lowering the overlay shows an app or game (PLAN.md section 2.0). Nano never hides itself to
// return to an app that is not there: up as Nano's home there is none, and over an app that has gone
// (no task left, or Nano's launch over and the app no longer in front) the overlay stays up as the
// home instead.
struct ReturnInputs {
    bool asLauncher = false;          // the overlay is up as Nano's home (the wallpaper), not over an app
    bool appLaunched = false;         // sys.gammaos.nano.app_launched
    bool drasticSession = false;      // sys.gammaos.drastic_nano.session: drastic-nano's own layer
    bool pspClockStandalone = false;  // the PSP clock summoned by itself, which may have no app under it
    std::string raisePkg;             // the app the overlay was raised over (its Focus), or empty
    std::string fgPkg;                // sys.gammaos.gamepad.fg_pkg
    bool fgPublished = false;         // the property exists (system_server has published it)
};

// ShaderControl's NanoPauseActivity, which Nano puts in front of the game under the PSP clock: the game
// is still there beneath it.
constexpr const char* kNanoPausePkg = "com.gammaos.shadercontrol";

inline bool appToReturnTo(const ReturnInputs& in) {
    if (in.asLauncher) return false;
    if (in.drasticSession || in.pspClockStandalone) return true;
    if (in.fgPublished && in.fgPkg.empty()) return false;   // no task left at all
    if (in.appLaunched) return true;
    if (!in.raisePkg.empty() && (in.fgPkg == in.raisePkg || in.fgPkg == kNanoPausePkg)) return true;
    return !isSystemPkg(in.fgPkg);   // another app came up under the menu
}

}  // namespace nanofocus
}  // namespace android
