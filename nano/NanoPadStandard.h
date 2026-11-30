// A pad that follows the Linux gamepad convention (the kernel's gamepad.rst), by position: the evdev
// code it sends for each button and the Android keycode Android's key layouts give that button. One
// table, so the places that name a button by setting agree: standardPadSpec (NanoButtonMap.cpp)
// builds every pad with no device-table entry from it, and Linux's thimsy-padd resolves the hotkey and
// Button Map settings against its devices' keys with it (docs/linux/controls.md 6). A setting then
// names the same button in padd as in Nano's menus on Linux, and the same button as Android's
// keycode does on Android (the top one for BUTTON_Y). Header only and plain C++ (no kernel headers:
// the codes are written as numbers, as NanoHotkeyCombo.h writes them).
#pragma once

#include <string>

#include "NanoButtonMap.h"

namespace android {
namespace bmap {

struct StandardButton {
    Phys phys;
    int evdev;         // what the pad sends (BTN_NORTH is the same code as BTN_X: 307)
    int keycode;       // what Android's layouts make of it, by position: the top button is BUTTON_Y
    const char* name;  // the keycode's name (without KEYCODE_), as the settings store it
    bool key;          // a key on a standard pad; its L2 and R2 are triggers (ABS_Z, ABS_RZ) instead,
                       // though a pad may send them as keys too (thimsy-padd's built-in pad does)
};

// In standardPadSpec's order.
inline constexpr StandardButton kStandardButtons[] = {
    {Phys::South, 304, akey::kButtonA, "BUTTON_A", true},
    {Phys::East, 305, akey::kButtonB, "BUTTON_B", true},
    {Phys::North, 307, akey::kButtonY, "BUTTON_Y", true},
    {Phys::West, 308, akey::kButtonX, "BUTTON_X", true},
    {Phys::L1, 310, akey::kL1, "BUTTON_L1", true},
    {Phys::R1, 311, akey::kR1, "BUTTON_R1", true},
    {Phys::L2, 312, akey::kL2, "BUTTON_L2", false},
    {Phys::R2, 313, akey::kR2, "BUTTON_R2", false},
    {Phys::L3, 317, akey::kThumbL, "BUTTON_THUMBL", true},
    {Phys::R3, 318, akey::kThumbR, "BUTTON_THUMBR", true},
    {Phys::Start, 315, akey::kStart, "BUTTON_START", true},
    {Phys::Select, 314, akey::kSelect, "BUTTON_SELECT", true},
    {Phys::Home, 316, akey::kMode, "BUTTON_MODE", true},
};

// The position of a key a standard pad sends (L2 and R2 sent as keys too); kCount for any other code.
inline Phys standardPhysOf(int evdev) {
    for (const StandardButton& b : kStandardButtons)
        if (b.evdev == evdev) return b.phys;
    return Phys::kCount;
}

// The evdev code of a position on a standard pad (L2 and R2 as keys); -1 for one with no key (the
// d-pad and the sticks are axes).
inline int standardEvdevOf(Phys p) {
    for (const StandardButton& b : kStandardButtons)
        if (b.phys == p) return b.evdev;
    return -1;
}

// ABXY Swap by position: bottom with right, top with left; any other position unchanged.
inline Phys swappedPhys(Phys p) {
    switch (p) {
        case Phys::South: return Phys::East;
        case Phys::East: return Phys::South;
        case Phys::North: return Phys::West;
        case Phys::West: return Phys::North;
        default: return p;
    }
}

// The position a hotkey or Button Map setting names on a standard pad, as settingButton names it on
// standardPadSpec's model: FACE_SOUTH, FACE_EAST, FACE_NORTH, FACE_WEST by position; a keycode name
// (KEYCODE_ allowed) by the button that sends it, L2 and R2 as keys. kCount for NONE, the d-pad (a
// hat, never a key) and anything no button sends.
inline Phys standardSettingButton(const std::string& value) {
    static const struct {
        const char* name;
        Phys phys;
    } kFace[] = {{"FACE_SOUTH", Phys::South}, {"FACE_EAST", Phys::East}, {"FACE_NORTH", Phys::North},
                 {"FACE_WEST", Phys::West}};
    for (const auto& f : kFace)
        if (value == f.name) return f.phys;
    const std::string name = value.compare(0, 8, "KEYCODE_") == 0 ? value.substr(8) : value;
    for (const StandardButton& b : kStandardButtons)
        if (name == b.name) return b.phys;
    return Phys::kCount;
}

}  // namespace bmap
}  // namespace android
