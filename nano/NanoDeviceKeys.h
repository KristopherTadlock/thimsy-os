// The device's function button (the Anbernic button on the RG Cube) and Back button, from the
// per-device table /system/etc/gammaos/device_keys.json (HOTKEYS.md, Devices). Nano
// read the keys as evdev codes; PhoneWindowManager reads the same table through ThimsyDeviceKeys.java,
// which resolves it the same way.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "NanoDeviceKeysRules.h"
#include "NanoDpadAxis.h"
#include "NanoHotkeyCombo.h"

namespace android {
namespace devkeys {

constexpr const char* kTablePath = "/system/etc/gammaos/device_keys.json";

struct Key {
    std::string label;
    int linuxCode = -1;       // evdev code, -1 when the entry gives only an Android keycode
    std::string android;      // Android keycode name without KEYCODE_ (F10, BUTTON_MODE)
    bool gamepadOnly = false; // PhoneWindowManager: only from a gamepad source (a keyboard's F10 stays)
    std::string prompt;       // the name printed on the button, where label is not one ("Anbernic / Home")
};

struct Map {
    std::string id = "builtin";
    std::string name;
    std::vector<Key> function;
    std::vector<Key> back;
    // The Back button doubles as the function button (a device with no function button): pressed
    // with another button it is a chord, tapped on its own it is still Back.
    bool sharedBack = false;
    // The built-in controller has L3 and R3 (stick clicks): "stick_clicks": false says it has not,
    // and the L3 + R3 hotkey combo is then not offered.
    bool stickClicks = true;
    // The built-in controller's sticks: "sticks": a list of "left" and "right" ([] for none). A table entry that
    // does not say counts as both, and D-pad Acts As is then not offered (NanoDpadAxis.h). On Linux from
    // device.json, by thimsy-prop.
    dpadaxis::Sticks sticks;

    bool isFunction(int linuxCode) const;
    bool isBack(int linuxCode) const;
    // A key that makes a chord while held: the function button, or Back where it doubles as one.
    bool isModifier(int linuxCode) const { return isFunction(linuxCode) || (sharedBack && isBack(linuxCode)); }
    std::vector<int> modifierCodes() const;
    // A function key whose hold is the way Home (functionIsHome): Android's HOME (an "android": "HOME"
    // entry), which can't be handed to an app, or any function key where the device has no Back button.
    // It stays the system's whatever Toolbox says: a tap opens the Quick Menu and the hold goes Home.
    bool isHomeFunction(int linuxCode) const;
    bool hasHomeFunction() const;   // Toolbox can't give this device's function button back to apps
    // How long that hold is: 3 s, or 2 s with no Back button.
    long functionHoldMs() const { return devkeys::functionHoldMs(!back.empty()); }
    // The button's name in hotkey prompts ("%s + R1"): the first function key's prompt or label, or
    // Back's where Back doubles as the function button, since the chords are made with it there.
    std::string functionPrompt() const;
};

// Back's release (backRelease, BackRelease, kSharedBackTapMs, kSharedBackMenuMs), the function
// button's tap and hold (functionRelease, functionHold, functionHoldMs) and whether the button is the
// system's (functionToSystem) are in NanoDeviceKeysRules.h, which thimsy-padd shares on Linux.

// A text that names the function button's 3 s hold, in any language (each names it with the digit, once;
// i18n_check holds them to that), with the seconds this device holds it for.
inline std::string withHoldSeconds(std::string text, long holdMs) {
    const size_t at = text.find('3');
    if (at != std::string::npos) text.replace(at, 1, std::to_string(holdMs / 1000));
    return text;
}

// Kiosk Mode takes Start's ES-DE menu away, which leaves the Quick Menu, raised by the function
// button, as the way to every setting. So it holds only while the button opens the Quick Menu
// (functionToSystem), whatever its property says; the Toolbox switch turned off turns it off, and
// Kiosk Mode turned on turns the switch back on.
inline bool kioskInEffect(bool kiosk, bool buttonOpensQuickMenu) { return kiosk && buttonOpensQuickMenu; }
inline bool kioskAfterSwitch(bool switchOn, bool kiosk) { return switchOn && kiosk; }
inline bool switchAfterKiosk(bool kiosk, bool switchOn) { return kiosk || switchOn; }

// The keys with no table: the RG Cube's (F10 from its pad, the gamepad mode button, Back).
Map builtin();

// The keys with no table where thimsy-prop has written what device.json declares (Linux, whose padd
// sends the function button as BTN_MODE): ro.thimsy.device.function_label, the name printed on it, and
// ro.thimsy.device.function_only, "1" with no Back button. With neither set (Android) this is builtin().
// ro.thimsy.device.stick_clicks "0": the pad has no L3 or no R3, so L3 + R3 is not offered as the hotkey combo.
Map fromDeviceProps(const std::function<std::string(const std::string&)>& prop);

// Picks the table entry for this device. prop returns a system property's value ("" when unset).
// Malformed JSON gives builtin().
Map resolve(const std::string& json, const std::function<std::string(const std::string&)>& prop);

// This device's keys, read once: from kTablePath, else fromDeviceProps.
const Map& current();

inline bool isFunctionCode(int code) { return current().isFunction(code); }
inline bool isModifierCode(int code) { return current().isModifier(code); }
inline bool isHomeFunctionCode(int code) { return current().isHomeFunction(code); }
inline std::string functionPrompt() { return current().functionPrompt(); }

// The hotkey combo in effect now (NanoHotkeyCombo.h): persist.gammaos.hotkeys.combo, read on each
// call, with the old Start + Select Hotkeys switch while it is unset, and this device's stick clicks.
hkcombo::Combo hotkeyCombo();
// The combo's name in texts ("L3 + R3"), "" when it is off.
inline std::string comboPrompt() { return hotkeyCombo().label(); }

}  // namespace devkeys
}  // namespace android
