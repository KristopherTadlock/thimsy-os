// The function button's tap and hold (HOTKEYS.md, Devices): what a press of it does when let go, and
// what holding it on its own does. Header only and plain C++, with none of NanoDeviceKeys.cpp's table
// reading, so Nano, drastic-nano, the host tests and Linux's thimsy-padd (its hotkey layer,
// docs/linux/controls.md 6) share one copy; ThimsyDeviceKeys.java (PhoneWindowManager) follows the
// same rules, held to the same cases (test/fixtures/devkeys/cases.json, function_release and
// function_hold). NanoDeviceKeys.h includes it.
#pragma once

namespace android {
namespace devkeys {

// The hold on its own that quits (or goes Home where the key is Android's HOME); a press let go
// sooner opens the Quick Menu.
constexpr long kFunctionHoldMs = 3000;
// The recovery hold: the function button (or Back) held this long always gives the pad back.
constexpr long kRecoveryHoldMs = 10000;

// What the function button does when let go after heldMs (used: another key went down while it
// was held), over an app or in drastic-nano. A press shorter than the 3 s hold opens the Quick Menu,
// and with Universal Hotkeys off, where a non-HOME key has no hold, anything short of the 10 s
// recovery hold does. ThimsyDeviceKeys.functionRelease is the same.
enum class FunctionRelease { Nothing, QuickMenu };
inline FunctionRelease functionRelease(bool home, bool hotkeys, bool used, long heldMs) {
    if (used || heldMs < 0) return FunctionRelease::Nothing;
    const long limit = home || hotkeys ? kFunctionHoldMs : kRecoveryHoldMs;
    return heldMs < limit ? FunctionRelease::QuickMenu : FunctionRelease::Nothing;
}

// What the function button held on its own for kFunctionHoldMs does: Home where it is Android's HOME
// key, Universal Hotkeys or not, so Home is always reachable; else the hold to quit, with hotkeys on.
// ThimsyDeviceKeys.functionHold is the same.
enum class FunctionHold { Nothing, Quit, Home };
inline FunctionHold functionHold(bool home, bool hotkeys) {
    if (home) return FunctionHold::Home;
    return hotkeys ? FunctionHold::Quit : FunctionHold::Nothing;
}

}  // namespace devkeys
}  // namespace android
