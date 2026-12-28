// A pad's buttons by position: the evdev code its kernel driver sends for each button and the Android
// keycode Android's key layouts give that button. One table per code family, so the places that name
// a button by setting agree: standardPadSpec (NanoButtonMap.cpp) builds every pad with no device-table
// entry from the gamepad.rst table, Linux's thimsy-padd resolves the hotkey and Button Map settings
// against its devices' keys with it (docs/linux/controls.md 6), and Nano (NanoAbxy.h) reads every
// pad's codes as the gamepad.rst positions with it. A setting then names the same button in padd as
// in Nano's menus on Linux, and the same button as Android's keycode does on Android (the top one for
// BUTTON_Y), whatever driver the pad has (OA-76 Q10). Header only and plain C++ (no kernel headers:
// the codes are written as numbers, as NanoHotkeyCombo.h writes them).
//
// The families, each checked against the driver's source and Android 14's key layouts, which name
// keycodes by position (nano/test/fixtures/padcodes/drivers.json; tools/nano-tree/tests/test_padcodes.py):
//   - Standard: the kernel's Documentation/input/gamepad.rst. The top button is BTN_NORTH (307, the
//     code BTN_X also has), the left BTN_WEST (308, BTN_Y). hid-playstation (DualSense, DualShock 4),
//     hid-nintendo (Switch Pro, Joy-Con), hid-sony (DualShock 3), padd's Thimsy Gamepad and every pad
//     not named below. AOSP's layouts for these pads (Vendor_054c_Product_0ce6.kl,
//     Vendor_057e_Product_2009.kl) give 307 BUTTON_Y and 308 BUTTON_X.
//   - XInput: xpad (every Xbox, Xbox 360 and third-party XInput pad over USB), the Xbox pads over
//     Bluetooth (hid-microsoft, which remaps no button, or hid-generic) and most pads with no driver of
//     their own (hid-generic: the exceptions are hidGenericCodes'): BTN_A..BTN_Y by the Xbox
//     print, so the left button (X) is 307 and the top (Y) 308, crossed against gamepad.rst. AOSP's
//     Generic.kl and Vendor_045e_Product_028e.kl give 307 BUTTON_X and 308 BUTTON_Y; gammapad's virtual
//     pad (045e:0b13, read through Generic.kl) is the same family. Some Bluetooth firmware sends View
//     and Xbox as KEY_BACK (158) and KEY_HOMEPAGE (172) (Vendor_045e_Product_02fd.kl).
//   - XboxBtLegacy: the Xbox One S pad's first Bluetooth firmware (045e:02e0, hid-generic), one code
//     lower from the left button on: X 306, Y 307, LB 308, RB 309, View 310, Menu 311, the stick
//     clicks 312 and 313, Xbox KEY_MENU (139) (Vendor_045e_Product_02e0.kl).
//   - NintendoPrint: 8BitDo's SN30 Pro in Android (D-input) mode (2dc8:6101, hid-generic): BTN_A..BTN_Y by
//     its Nintendo print, so the right button (A) is 304, the bottom (B) 305, the top (X) 307 and the left
//     (Y) 308; Home 306 (Vendor_2dc8_Product_6101.kl).
//   - DirectInput: the buttons numbered from the left one round to the top, then the shoulders (most
//     PlayStation and Switch pads of other makers, hid-generic: kDirectInputPads; the Logitech F710 with its
//     switch on D): left 304, bottom 305, right 306, top 307, L1 308 to R3 315, Home 316
//     (Vendor_0f0d_Product_00c1.kl, Vendor_1532_Product_1009.kl, Vendor_046d_Product_c219.kl). It is a
//     DualShock 4's own order: one with ABS_RX and ABS_RY has its triggers there and its right stick on ABS_Z
//     and ABS_RZ (Vendor_2e95_Product_7725.kl; thimsy-padd's mergedRoutes).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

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

// ---- code families (OA-76 Q10) ----

// Which codes a pad sends for its positions. The numbers are stable: thimsy-padd sends them to Nano in
// the tap's pad record (thimsy/padd_protocol.h), 0 being the gamepad.rst default.
enum class PadCodes : uint8_t { Standard = 0, XInput = 1, XboxBtLegacy = 2, NintendoPrint = 3, DirectInput = 4 };
inline constexpr int kPadCodesCount = 5;

struct FamilyButton {
    Phys phys;
    int evdev;  // what the pad sends; -1: no key (a trigger that is only an axis)
    int alt;    // another code some firmware sends for it; -1: none
};

// In kStandardButtons' order, one row per position.
inline constexpr FamilyButton kXInputButtons[] = {
    {Phys::South, 304, -1}, {Phys::East, 305, -1}, {Phys::North, 308, -1}, {Phys::West, 307, -1},
    {Phys::L1, 310, -1},    {Phys::R1, 311, -1},   {Phys::L2, 312, -1},    {Phys::R2, 313, -1},
    {Phys::L3, 317, -1},    {Phys::R3, 318, -1},   {Phys::Start, 315, -1}, {Phys::Select, 314, 158},
    {Phys::Home, 316, 172},
};
inline constexpr FamilyButton kXboxBtLegacyButtons[] = {
    {Phys::South, 304, -1}, {Phys::East, 305, -1}, {Phys::North, 307, -1}, {Phys::West, 306, -1},
    {Phys::L1, 308, -1},    {Phys::R1, 309, -1},   {Phys::L2, -1, -1},     {Phys::R2, -1, -1},
    {Phys::L3, 312, -1},    {Phys::R3, 313, -1},   {Phys::Start, 311, -1}, {Phys::Select, 310, -1},
    {Phys::Home, 139, -1},
};
inline constexpr FamilyButton kNintendoPrintButtons[] = {
    {Phys::South, 305, -1}, {Phys::East, 304, -1}, {Phys::North, 307, -1}, {Phys::West, 308, -1},
    {Phys::L1, 310, -1},    {Phys::R1, 311, -1},   {Phys::L2, 312, -1},    {Phys::R2, 313, -1},
    {Phys::L3, 317, -1},    {Phys::R3, 318, -1},   {Phys::Start, 315, -1}, {Phys::Select, 314, -1},
    {Phys::Home, 306, -1},
};
inline constexpr FamilyButton kDirectInputButtons[] = {
    {Phys::South, 305, -1}, {Phys::East, 306, -1}, {Phys::North, 307, -1}, {Phys::West, 304, -1},
    {Phys::L1, 308, -1},    {Phys::R1, 309, -1},   {Phys::L2, 310, -1},    {Phys::R2, 311, -1},
    {Phys::L3, 314, -1},    {Phys::R3, 315, -1},   {Phys::Start, 313, -1}, {Phys::Select, 312, -1},
    {Phys::Home, 316, -1},
};
inline constexpr int kFamilyButtonCount = 13;
static_assert(sizeof(kStandardButtons) / sizeof(kStandardButtons[0]) == kFamilyButtonCount, "a row a position");
static_assert(sizeof(kXInputButtons) / sizeof(kXInputButtons[0]) == kFamilyButtonCount, "a row a position");
static_assert(sizeof(kXboxBtLegacyButtons) / sizeof(kXboxBtLegacyButtons[0]) == kFamilyButtonCount,
              "a row a position");
static_assert(sizeof(kNintendoPrintButtons) / sizeof(kNintendoPrintButtons[0]) == kFamilyButtonCount,
              "a row a position");
static_assert(sizeof(kDirectInputButtons) / sizeof(kDirectInputButtons[0]) == kFamilyButtonCount,
              "a row a position");

// Row i of a family's table (0 <= i < kFamilyButtonCount); Standard's is kStandardButtons'.
inline FamilyButton familyButton(PadCodes codes, int i) {
    switch (codes) {
        case PadCodes::XInput: return kXInputButtons[i];
        case PadCodes::XboxBtLegacy: return kXboxBtLegacyButtons[i];
        case PadCodes::NintendoPrint: return kNintendoPrintButtons[i];
        case PadCodes::DirectInput: return kDirectInputButtons[i];
        case PadCodes::Standard: break;
    }
    return {kStandardButtons[i].phys, kStandardButtons[i].evdev, -1};
}

// The family a number names (the tap's pad record); Standard for any other number.
inline PadCodes padCodesFromNumber(int n) {
    return n > 0 && n < kPadCodesCount ? (PadCodes)n : PadCodes::Standard;
}

// The token a phys "thimsy-padd/p<N>/<token>/..." says a family with; "" for Standard, which carries none.
// thimsy-padd's players' devices are "thimsy-padd/p<N>" and Standard, whatever pad is behind them; an older
// padd's copy of a pad kept that pad's codes, and knew only the first three families.
inline const char* padCodesToken(PadCodes codes) {
    switch (codes) {
        case PadCodes::XInput: return "x";
        case PadCodes::XboxBtLegacy: return "l";
        case PadCodes::NintendoPrint:
        case PadCodes::DirectInput:
        case PadCodes::Standard: break;
    }
    return "";
}

// The family a device's phys says, when it says one: gammapad's player devices ("gammapad-virtual:p<N>",
// "gammapad-virtual" before the player slots, which Generic.kl reads as XInput) or a thimsy-padd device ("thimsy-padd/p<N>": Standard, or the family
// whose token follows the number). False for any other phys.
inline bool padCodesFromPhys(std::string_view phys, PadCodes* out) {
    if (phys == "gammapad-virtual" || phys.substr(0, 18) == "gammapad-virtual:p") {
        *out = PadCodes::XInput;
        return true;
    }
    constexpr std::string_view kPrefix = "thimsy-padd/p";
    if (phys.substr(0, kPrefix.size()) != kPrefix) return false;
    std::string_view rest = phys.substr(kPrefix.size());
    size_t digits = 0;
    while (digits < rest.size() && rest[digits] >= '0' && rest[digits] <= '9') ++digits;
    if (digits == 0) return false;
    rest = rest.substr(digits);
    *out = PadCodes::Standard;
    for (PadCodes c : {PadCodes::XInput, PadCodes::XboxBtLegacy}) {
        const std::string_view tok = padCodesToken(c);
        if (rest.size() > tok.size() && rest[0] == '/' && rest.substr(1, tok.size()) == tok &&
            (rest.size() == tok.size() + 1 || rest[tok.size() + 1] == '/')) {
            *out = c;
        }
    }
    return true;
}

// The pads hid-generic drives that number their buttons in DirectInput's order: vendor << 16 | product, in
// order. Made by tools/nano-tree/directinput_pads.py on 2026-12-28, not by the build, from the Linux lines of
// SDL_GameControllerDB (PPSSPP 1.19.2's copy, of 2025-06-15) and AOSP 14's key layouts, without the ids a
// driver of Linux 7.3.5 that our image builds claims. Each id's own line is in
// nano/test/fixtures/padcodes/directinput.txt. A pad that calls itself a joystick sends codes from 288 on, which
// no family has, so its entry changes nothing. Read when a pad is plugged in, never for an event.
inline constexpr uint32_t kDirectInputPads[] = {
    0x00791800, 0x00791830, 0x007918d2, 0x04284001, 0x044fd007, 0x044fd008, 0x044fd009, 0x044fd00e,
    0x046dc219, 0x046dcad1, 0x046dcad2, 0x047d4005, 0x06a3f518, 0x06a3f620, 0x06a3f622, 0x06a3f623,
    0x07383250, 0x07383384, 0x07383480, 0x07385266, 0x07388250, 0x07388384, 0x07388480, 0x07388818,
    0x07388838, 0x0c120e10, 0x0c120e20, 0x0c120e21, 0x0c120ef7, 0x0c121e10, 0x0e6f0109, 0x0e6f011e,
    0x0e6f0128, 0x0e6f0130, 0x0e6f0180, 0x0e6f0181, 0x0e6f0184, 0x0e6f0187, 0x0e6f0188, 0x0e6f0203,
    0x0e6f0207, 0x0e6f0214, 0x0e8f310d, 0x0e8f3114, 0x0f0d0009, 0x0f0d0010, 0x0f0d0011, 0x0f0d0022,
    0x0f0d004d, 0x0f0d005e, 0x0f0d005f, 0x0f0d0066, 0x0f0d006a, 0x0f0d006b, 0x0f0d006e, 0x0f0d0084,
    0x0f0d0085, 0x0f0d0087, 0x0f0d0088, 0x0f0d0092, 0x0f0d00c1, 0x0f0d00ee, 0x11c04001, 0x11c05503,
    0x12bdc003, 0x146b0902, 0x146b0d01, 0x146b0d13, 0x15320401, 0x15320402, 0x15321000, 0x15321004,
    0x15321007, 0x15321008, 0x15321009, 0x1532100a, 0x1532100b, 0x15321100, 0x187c0600, 0x1a340836,
    0x1f4f0008, 0x20bc5656, 0x20d6792a, 0x20d6a710, 0x20d6a711, 0x20d6a712, 0x20d6a713, 0x20d6a714,
    0x20d6ca6d, 0x21850102, 0x25f083c1, 0x25f083c2, 0x2c222000, 0x2c222300, 0x2c222302, 0x2c222500,
    0x2c222502, 0x2e957725, 0x62dda715, 0x62dda716, 0x75450104,
};

inline bool isDirectInputPad(int vendor, int product) {
    const uint32_t id = ((uint32_t)vendor << 16) | (uint32_t)product;
    for (const uint32_t pad : kDirectInputPads)
        if (pad == id) return true;
    return false;
}

// The family of a pad hid-generic drives. hid-input.c gives its button n the code 303 + n, so the maker's
// numbering decides. Most number them as Android's Generic.kl reads them (bottom 1, right 2, left 4, top 5:
// 304, 305, 307, 308), which is XInput. The exceptions:
//   - the pads in DirectInput's order (kDirectInputPads);
//   - 8BitDo's SN30 Pro, by AOSP's layout;
//   - 8BitDo's others, which number by their print, and it prints both Nintendo's letters and Xbox's: the
//     Ultimate 2C over Bluetooth (301b) has Xbox's, and the Cube reads it through Generic.kl, so it is taken
//     as XInput; the rest are read as gamepad.rst says until one is read (controls.md check C-5);
//   - Sony's and Nintendo's, which have drivers of their own and orders of their own without them.
inline PadCodes hidGenericCodes(int vendor, int product) {
    switch (vendor) {
        case 0x2dc8:
            if (product == 0x6101) return PadCodes::NintendoPrint;
            return product == 0x301b ? PadCodes::XInput : PadCodes::Standard;
        case 0x054c:
        case 0x057e: return PadCodes::Standard;
        default: return isDirectInputPad(vendor, product) ? PadCodes::DirectInput : PadCodes::XInput;
    }
}

// A pad with a driver that leaves its buttons as hid-input.c numbers them, so the maker's numbering decides as
// for hid-generic. By id, for the drivers' other pads have not been read: the Logitech F710 with its switch on D
// (hid-lg.c only adds rumble), a Betop pad in BFM mode and the GameSir G3w (hid-betopff.c, the same), Samsung's
// GamePad (hid-samsung.c gives button n the same code itself).
inline bool numberedByItsMaker(std::string_view driver, int vendor, int product) {
    return (driver == "logitech" && vendor == 0x046d && product == 0xc219) ||
           (driver == "betop" && vendor == 0x20bc && product == 0x5500) ||
           (driver == "samsung" && vendor == 0x04e8 && product == 0xa000);
}

// A pad's family from what its node reports: bus (not used yet; kept so a rule can need it), vendor
// and product (EVIOCGID), the kernel driver bound to its HID device or USB interface (the basename of
// <the input device>/device/driver in sysfs; "" when unknown) and its phys (EVIOCGPHYS). In order:
// a phys that names a family (padCodesFromPhys: padd's devices, gammapad's virtual pad); the driver
// xpad (Xbox and third-party XInput pads over USB); 045e:02e0 (the Xbox One S pad's first Bluetooth
// firmware); any other Microsoft pad (vendor 0x045e: hid-microsoft or hid-generic over Bluetooth, an
// unknown driver) or a pad hid-microsoft drives (its driver name is "microsoft"); a pad hid-generic
// drives, or one whose driver numbers it no other way (numberedByItsMaker), by its ids (hidGenericCodes).
// Otherwise Standard (hid-playstation, hid-nintendo, hid-sony, a built-in pad, anything unknown, whose
// codes are then read as gamepad.rst says).
inline PadCodes padCodesFor(int bus, int vendor, int product, std::string_view driver, std::string_view phys) {
    (void)bus;
    PadCodes fromPhys = PadCodes::Standard;
    if (padCodesFromPhys(phys, &fromPhys)) return fromPhys;
    if (driver == "xpad") return PadCodes::XInput;
    if (vendor == 0x045e && product == 0x02e0) return PadCodes::XboxBtLegacy;
    if (vendor == 0x045e || driver == "microsoft") return PadCodes::XInput;
    if (driver == "hid-generic" || numberedByItsMaker(driver, vendor, product)) return hidGenericCodes(vendor, product);
    return PadCodes::Standard;
}

// The position a code is on a pad of the family (an alternative code too); kCount for any other code.
inline Phys physOf(PadCodes codes, int evdev) {
    if (evdev < 0) return Phys::kCount;
    for (int i = 0; i < kFamilyButtonCount; ++i) {
        const FamilyButton b = familyButton(codes, i);
        if (b.evdev == evdev || b.alt == evdev) return b.phys;
    }
    return Phys::kCount;
}

// The code the family sends for a position (its main one); -1 for a position with no key.
inline int evdevOf(PadCodes codes, Phys p) {
    for (int i = 0; i < kFamilyButtonCount; ++i) {
        const FamilyButton b = familyButton(codes, i);
        if (b.phys == p) return b.evdev;
    }
    return -1;
}

// A face button of the family (bottom, right, top or left).
inline bool isFaceCode(PadCodes codes, int evdev) {
    const Phys p = physOf(codes, evdev);
    return p == Phys::South || p == Phys::East || p == Phys::North || p == Phys::West;
}

// ABXY Swap on a pad of the family: a face code becomes the code of the position it swaps with
// (bottom with right, top with left), so an Xbox One S pad on its first Bluetooth firmware swaps 306
// with 307 and leaves 308 (its LB) alone; any other code is unchanged. On Standard and XInput pads it
// is the same exchange, 304 with 305 and 307 with 308.
inline int swappedCode(PadCodes codes, int evdev) {
    if (!isFaceCode(codes, evdev)) return evdev;
    const int to = evdevOf(codes, swappedPhys(physOf(codes, evdev)));
    return to >= 0 ? to : evdev;
}

// A code of the family as a gamepad.rst pad sends that position: 307 from an xpad pad (its left
// button) is 308 (BTN_WEST). With alts, an alternative code too (KEY_BACK becomes BTN_SELECT);
// without, only the family's main codes change, so a key that means something off a pad (KEY_BACK in
// Nano's menus) is left as sent. A code the family does not send is unchanged.
inline int toStandard(PadCodes codes, int evdev, bool alts = false) {
    if (codes == PadCodes::Standard || evdev < 0) return evdev;
    for (int i = 0; i < kFamilyButtonCount; ++i) {
        const FamilyButton b = familyButton(codes, i);
        if (b.evdev == evdev || (alts && b.alt == evdev)) {
            const int to = standardEvdevOf(b.phys);
            return to >= 0 ? to : evdev;
        }
    }
    return evdev;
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
