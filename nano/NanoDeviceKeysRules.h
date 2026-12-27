// The function button's tap and hold (HOTKEYS.md, Devices): what a press of it does when let go, and
// what holding it on its own does; Back's release; whether the button is the system's. Header only and plain C++, with none of NanoDeviceKeys.cpp's table
// reading, so Nano, the host tests and Linux's thimsy-padd (its hotkey layer,
// docs/linux/controls.md 6) share one copy; ThimsyDeviceKeys.java (PhoneWindowManager) follows the
// same rules, held to the same cases (test/fixtures/devkeys/cases.json, function_release,
// function_hold and back_release). NanoDeviceKeys.h includes it. backRelease and functionToSystem
// moved here from NanoDeviceKeys.h (CU-W40-C4-1), so padd no longer writes them again.
#pragma once

namespace android {
namespace devkeys {

// The hold on its own that quits (or goes Home where the key is Android's HOME); a press let go
// sooner opens the Quick Menu. functionHoldMs, below, is this device's.
constexpr long kFunctionHoldMs = 3000;
// The recovery hold: the function button (or Back) held this long always gives the pad back.
constexpr long kRecoveryHoldMs = 10000;

// Holding the function button is the way Home: the key is Android's HOME, or the device has no Back
// button, whose own 3 s hold is the way Home elsewhere (NanoBackHold.h). Decided from the buttons the
// device declares, never its name. It is the `home` of the rules below.
inline bool functionIsHome(bool androidHome, bool hasBack) { return androidHome || !hasBack; }

// How long the function button is held on its own on this device: 2 s with no Back button, where it is
// the one way Home (the owner, 2026-12-26, after the RG ARC-D's second run); 3 s with one, as Back's
// own hold. Every Android device has a Back button, so ThimsyDeviceKeys.java knows only the 3 s.
constexpr long kLoneFunctionHoldMs = 2000;
inline long functionHoldMs(bool hasBack) { return hasBack ? kFunctionHoldMs : kLoneFunctionHoldMs; }

// What the function button does when let go after heldMs (used: another key went down while it
// was held), over an app or a native game. A press shorter than the hold (holdMs: functionHoldMs)
// opens the Quick Menu, and with Universal Hotkeys off, where a non-HOME key has no hold, anything
// short of the 10 s recovery hold does. ThimsyDeviceKeys.functionRelease is the same, at 3 s.
enum class FunctionRelease { Nothing, QuickMenu };
inline FunctionRelease functionRelease(bool home, bool hotkeys, bool used, long heldMs,
                                       long holdMs = kFunctionHoldMs) {
    if (used || heldMs < 0) return FunctionRelease::Nothing;
    const long limit = home || hotkeys ? holdMs : kRecoveryHoldMs;
    return heldMs < limit ? FunctionRelease::QuickMenu : FunctionRelease::Nothing;
}

// What the function button held on its own for functionHoldMs does: Home where that is the way Home
// (functionIsHome), Universal Hotkeys or not, so Home is always reachable; else the hold to quit, with hotkeys on.
// ThimsyDeviceKeys.functionHold is the same.
enum class FunctionHold { Nothing, Quit, Home };
inline FunctionHold functionHold(bool home, bool hotkeys) {
    if (home) return FunctionHold::Home;
    return hotkeys ? FunctionHold::Quit : FunctionHold::Nothing;
}

// What a Back key does when it is let go (it acts on release, never on press). used: another key
// went down while it was held. Where Back doubles as the function button, a tap is Back, a hold of
// 1 to 3 s the Quick Menu, and a longer hold was the hold to quit; elsewhere anything short of the
// 10 s recovery hold is Back. ThimsyDeviceKeys.backRelease is the same.
enum class BackRelease { Nothing, Back, QuickMenu };
constexpr long kSharedBackTapMs = 1000;
constexpr long kSharedBackMenuMs = 3000;
inline BackRelease backRelease(bool sharedBack, bool used, long heldMs) {
    if (used || heldMs < 0) return BackRelease::Nothing;
    if (sharedBack) {
        if (heldMs < kSharedBackTapMs) return BackRelease::Back;
        return heldMs < kSharedBackMenuMs ? BackRelease::QuickMenu : BackRelease::Nothing;
    }
    return heldMs < kRecoveryHoldMs ? BackRelease::Back : BackRelease::Nothing;
}

// The function button is the system's rather than the app's: Toolbox's "Anbernic Button Opens Quick
// Menu" is on (switchOn), or it is the way Home (functionIsHome), which can't be given to an app.
inline bool functionToSystem(bool home, bool switchOn) { return home || switchOn; }

}  // namespace devkeys
}  // namespace android
