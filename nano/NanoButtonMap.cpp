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

#include "NanoButtonMap.h"

#include <linux/input-event-codes.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

#include "NanoButtonLabels.h"
#include "NanoButtonMapReaders.h"
#include "NanoEsdeSystemName.h"
#include "NanoHotkeyCombo.h"
#include "NanoJson.h"
#include "NanoPackageMatch.h"
#include "NanoPadMerge.h"
#include "NanoPadRemap.h"
#include "NanoPadStandard.h"
#include "NanoPadTransform.h"
#include "NanoSystemsHeal.h"

namespace android {
namespace bmap {

// ---- physical controls ----

namespace {

const char* const kPhysIds[kPhysCount] = {
    "south", "east", "north", "west", "l1", "r1", "l2", "r2", "l3", "r3", "start", "select", "home",
    "dpad_up", "dpad_down", "dpad_left", "dpad_right",
    "lstick_up", "lstick_down", "lstick_left", "lstick_right",
    "rstick_up", "rstick_down", "rstick_left", "rstick_right",
};

// Generic names for a control a pad does not label (and for the directions, which no pad prints).
const char* const kPhysGeneric[kPhysCount] = {
    "Bottom", "Right", "Top", "Left", "L1", "R1", "L2", "R2", "L3", "R3", "Start", "Select", "Home",
    "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right",
    "Left stick Up", "Left stick Down", "Left stick Left", "Left stick Right",
    "Right stick Up", "Right stick Down", "Right stick Left", "Right stick Right",
};

// Linux codes: the kernel's own macros. NanoButtonMap.h includes NanoSlots.h, which includes
// <linux/input.h>, so constants of the same names here would not compile.

// frameworks/base/data/keyboards/Generic.kl: what Android makes of the gammapad virtual device's codes.
int genericKl(int evdev) {
    switch (evdev) {
        case BTN_A: return akey::kButtonA;
        case BTN_B: return akey::kButtonB;
        case BTN_C: return akey::kButtonC;
        case BTN_X: return akey::kButtonX;
        case BTN_Y: return akey::kButtonY;
        case BTN_Z: return akey::kButtonZ;
        case BTN_TL: return akey::kL1;
        case BTN_TR: return akey::kR1;
        case BTN_TL2: return akey::kL2;
        case BTN_TR2: return akey::kR2;
        case BTN_SELECT: return akey::kSelect;
        case BTN_START: return akey::kStart;
        case BTN_MODE: return akey::kMode;
        case BTN_THUMBL: return akey::kThumbL;
        case BTN_THUMBR: return akey::kThumbR;
        case BTN_DPAD_UP: return akey::kDpadUp;
        case BTN_DPAD_DOWN: return akey::kDpadDown;
        case BTN_DPAD_LEFT: return akey::kDpadLeft;
        case BTN_DPAD_RIGHT: return akey::kDpadRight;
    }
    return 0;
}

struct KeyName { int code; const char* name; const char* text; };   // text: as a keyboard key, or null
const KeyName kKeyNames[] = {
    {3, "HOME", nullptr}, {4, "BACK", nullptr}, {19, "DPAD_UP", nullptr}, {20, "DPAD_DOWN", nullptr},
    {21, "DPAD_LEFT", nullptr}, {22, "DPAD_RIGHT", nullptr}, {23, "DPAD_CENTER", nullptr},
    {24, "VOLUME_UP", nullptr}, {25, "VOLUME_DOWN", nullptr}, {26, "POWER", nullptr},
    {7, "0", "0"}, {8, "1", "1"}, {9, "2", "2"}, {10, "3", "3"}, {11, "4", "4"}, {12, "5", "5"},
    {13, "6", "6"}, {14, "7", "7"}, {15, "8", "8"}, {16, "9", "9"},
    {29, "A", "A"}, {30, "B", "B"}, {31, "C", "C"}, {32, "D", "D"}, {33, "E", "E"}, {34, "F", "F"},
    {35, "G", "G"}, {36, "H", "H"}, {37, "I", "I"}, {38, "J", "J"}, {39, "K", "K"}, {40, "L", "L"},
    {41, "M", "M"}, {42, "N", "N"}, {43, "O", "O"}, {44, "P", "P"}, {45, "Q", "Q"}, {46, "R", "R"},
    {47, "S", "S"}, {48, "T", "T"}, {49, "U", "U"}, {50, "V", "V"}, {51, "W", "W"}, {52, "X", "X"},
    {53, "Y", "Y"}, {54, "Z", "Z"}, {55, "COMMA", ","}, {56, "PERIOD", "."}, {57, "ALT_LEFT", "Alt"},
    {58, "ALT_RIGHT", "Alt"}, {59, "SHIFT_LEFT", "Shift"}, {60, "SHIFT_RIGHT", "Shift"}, {61, "TAB", "Tab"},
    {62, "SPACE", "Space"}, {66, "ENTER", "Enter"}, {67, "DEL", "Backspace"}, {68, "GRAVE", "`"},
    {69, "MINUS", "-"}, {70, "EQUALS", "="}, {71, "LEFT_BRACKET", "["}, {72, "RIGHT_BRACKET", "]"},
    {73, "BACKSLASH", "\\"}, {74, "SEMICOLON", ";"}, {75, "APOSTROPHE", "'"}, {76, "SLASH", "/"},
    {82, "MENU", nullptr}, {92, "PAGE_UP", "Page Up"}, {93, "PAGE_DOWN", "Page Down"},
    {96, "BUTTON_A", nullptr}, {97, "BUTTON_B", nullptr}, {98, "BUTTON_C", nullptr}, {99, "BUTTON_X", nullptr},
    {100, "BUTTON_Y", nullptr}, {101, "BUTTON_Z", nullptr}, {102, "BUTTON_L1", nullptr}, {103, "BUTTON_R1", nullptr},
    {104, "BUTTON_L2", nullptr}, {105, "BUTTON_R2", nullptr}, {106, "BUTTON_THUMBL", nullptr},
    {107, "BUTTON_THUMBR", nullptr}, {108, "BUTTON_START", nullptr}, {109, "BUTTON_SELECT", nullptr},
    {110, "BUTTON_MODE", nullptr}, {111, "ESCAPE", "Esc"}, {112, "FORWARD_DEL", "Delete"},
    {113, "CTRL_LEFT", "Ctrl"}, {114, "CTRL_RIGHT", "Ctrl"}, {115, "CAPS_LOCK", "Caps Lock"},
    {131, "F1", "F1"}, {132, "F2", "F2"}, {133, "F3", "F3"}, {134, "F4", "F4"}, {135, "F5", "F5"},
    {136, "F6", "F6"}, {137, "F7", "F7"}, {138, "F8", "F8"}, {139, "F9", "F9"}, {140, "F10", "F10"},
    {141, "F11", "F11"}, {142, "F12", "F12"},
    {188, "BUTTON_1", nullptr}, {189, "BUTTON_2", nullptr}, {190, "BUTTON_3", nullptr}, {191, "BUTTON_4", nullptr},
    {192, "BUTTON_5", nullptr}, {193, "BUTTON_6", nullptr}, {194, "BUTTON_7", nullptr}, {195, "BUTTON_8", nullptr},
    {196, "BUTTON_9", nullptr}, {197, "BUTTON_10", nullptr}, {198, "BUTTON_11", nullptr}, {199, "BUTTON_12", nullptr},
    {200, "BUTTON_13", nullptr}, {201, "BUTTON_14", nullptr}, {202, "BUTTON_15", nullptr}, {203, "BUTTON_16", nullptr},
};

int axisFromName(const std::string& n) {
    static const std::pair<const char*, int> kAxes[] = {
        {"X", aaxis::kX}, {"Y", aaxis::kY}, {"Z", aaxis::kZ}, {"RX", aaxis::kRX}, {"RY", aaxis::kRY},
        {"RZ", aaxis::kRZ}, {"HAT_X", aaxis::kHatX}, {"HAT_Y", aaxis::kHatY}, {"LTRIGGER", aaxis::kLTrigger},
        {"RTRIGGER", aaxis::kRTrigger}, {"GAS", aaxis::kGas}, {"BRAKE", aaxis::kBrake},
    };
    for (const auto& a : kAxes) if (n == a.first) return a.second;
    char* end = nullptr;
    const long v = strtol(n.c_str(), &end, 0);
    return !n.empty() && end && *end == '\0' && v >= 0 && v < 64 ? (int)v : -1;
}

int jsonCode(const njson::Value* v, bool android) {
    if (!v) return -1;
    if (v->isNumber()) return v->asInt(-1);
    if (v->isString()) {
        if (android) {
            const int k = keycodeFromName(v->str);
            if (k) return k;
        }
        char* end = nullptr;
        const long n = strtol(v->str.c_str(), &end, 0);
        if (!v->str.empty() && end && *end == '\0') return (int)n;
    }
    return -1;
}

void addSend(PadModel* m, const Input& in, Phys p) {
    for (const auto& s : m->sends) if (s.first == in && s.second == p) return;
    m->sends.emplace_back(in, p);
}

// One half of an axis: its Android id and its ABS code (-1: none).
void addAxisSends(PadModel* m, int android, int evdev, int dir, Phys p) {
    if (android >= 0) addSend(m, Input::axis(android, dir), p);
    // Android's joystick mapper reports LTRIGGER as BRAKE too, and RTRIGGER as GAS.
    if (android == aaxis::kLTrigger) addSend(m, Input::axis(aaxis::kBrake, dir), p);
    if (android == aaxis::kRTrigger) addSend(m, Input::axis(aaxis::kGas, dir), p);
    if (evdev >= 0) addSend(m, Input::evAbs(evdev, dir), p);
}

}  // namespace

const char* physId(Phys p) { return (int)p < kPhysCount ? kPhysIds[(int)p] : ""; }

bool physFromId(const std::string& id, Phys* out) {
    for (int i = 0; i < kPhysCount; i++)
        if (id == kPhysIds[i]) { *out = (Phys)i; return true; }
    return false;
}

bool physIsDpad(Phys p) { return p >= Phys::DUp && p <= Phys::DRight; }
bool physIsLStick(Phys p) { return p >= Phys::LUp && p <= Phys::LRight; }
bool physIsRStick(Phys p) { return p >= Phys::RUp && p <= Phys::RRight; }

int keycodeFromName(const std::string& name) {
    std::string n = name;
    if (n.rfind("KEYCODE_", 0) == 0) n = n.substr(8);
    for (const auto& k : kKeyNames) if (n == k.name) return k.code;
    return 0;
}

std::string keycodeName(int keycode) {
    for (const auto& k : kKeyNames) if (k.code == keycode) return k.name;
    return std::string();
}

std::string keyboardKeyText(int keycode) {
    for (const auto& k : kKeyNames) if (k.code == keycode && k.text) return k.text;
    return std::string();
}

bool padSpecFromJson(const std::string& json, PadSpec* out) {
    njson::Value v;
    if (json.size() > (1u << 20) || !njson::parse(json, &v) || !v.isObject()) return false;
    PadSpec s;
    s.id = v.getString("id");
    s.name = v.getString("name");
    s.drawing = v.getString("drawing");
    s.vendor = std::max(0, parseHex(v.getString("vendor")));
    s.product = std::max(0, parseHex(v.getString("product")));
    s.motionSensor = v.getBool("motionSensor");
    if (const njson::Value* bs = v.find("buttons"); bs && bs->isArray()) {
        for (const auto& b : bs->arr) {
            PadSpec::Button btn;
            if (!b.isObject() || !physFromId(b.getString("phys"), &btn.phys)) continue;
            btn.label = b.getString("label");
            btn.evdev = jsonCode(b.find("linux"), false);
            btn.android = std::max(0, jsonCode(b.find("android"), true));
            btn.gammapadLinux = jsonCode(b.find("gammapad"), false);
            s.buttons.push_back(btn);
        }
    }
    if (const njson::Value* as = v.find("axes"); as && as->isArray()) {
        for (const auto& a : as->arr) {
            if (!a.isObject()) continue;
            PadSpec::Axis ax;
            Phys p;
            if (physFromId(a.getString("neg"), &p)) ax.neg = p;
            if (physFromId(a.getString("pos"), &p)) ax.pos = p;
            ax.evdev = jsonCode(a.find("linux"), false);
            const njson::Value* an = a.find("android");
            ax.android = an && an->isString() ? axisFromName(an->str) : jsonCode(an, false);
            ax.posLabel = a.getString("label");
            if (ax.neg == Phys::kCount && ax.pos == Phys::kCount) continue;
            s.axes.push_back(ax);
        }
    }
    if (s.buttons.empty()) return false;
    *out = std::move(s);
    return true;
}

PadSpec standardPadSpec(const DeviceId& dev) {
    PadSpec s;
    s.vendor = dev.vendor;
    s.product = dev.product;
    s.name = dev.name;
    const char* south = "Bottom";
    const char* east = "Right";
    const char* north = "Top";
    const char* west = "Left";
    std::string l1 = "L1", r1 = "R1", l2 = "L2", r2 = "R2", l3 = "L3", r3 = "R3", start = "Start", select = "Select";
    if (dev.vendor == 0x045e) {
        s.id = "xbox"; s.drawing = "xbox";
        south = "A"; east = "B"; north = "Y"; west = "X";
        l1 = "LB"; r1 = "RB"; l2 = "LT"; r2 = "RT"; l3 = "LS"; r3 = "RS"; start = "Menu"; select = "View";
    } else if (dev.vendor == 0x054c) {
        s.id = "playstation"; s.drawing = "dualshock";
        south = "Cross"; east = "Circle"; north = "Triangle"; west = "Square";
        start = "Options"; select = "Share";
    } else if (dev.vendor == 0x057e) {
        s.id = "switch_pro"; s.drawing = "switch";
        south = "B"; east = "A"; north = "X"; west = "Y";
        l1 = "L"; r1 = "R"; l2 = "ZL"; r2 = "ZR"; start = "+"; select = "-";
    } else {
        s.id = "generic";
    }
    auto labelOf = [&](Phys p) -> std::string {
        switch (p) {
            case Phys::South: return south;
            case Phys::East: return east;
            case Phys::North: return north;
            case Phys::West: return west;
            case Phys::L1: return l1;
            case Phys::R1: return r1;
            case Phys::L3: return l3;
            case Phys::R3: return r3;
            case Phys::Start: return start;
            case Phys::Select: return select;
            case Phys::Home: return "Home";
            default: return std::string();
        }
    };
    // The buttons by position (NanoPadStandard.h, which thimsy-padd shares on Linux): BTN_NORTH is
    // BTN_X, and Android's layouts say BUTTON_Y for it. L2 and R2 are keys as well as the trigger
    // axes below: hid-playstation sends both, hid-nintendo's ZL/ZR and thimsy-padd's Thimsy Gamepad
    // send keys, and a bind on BTN_TL2/BUTTON_L2 names the trigger. An Xbox pad's (xpad, hid-microsoft)
    // are the axes only (xboxpad52).
    for (const StandardButton& sb : kStandardButtons) {
        if (!sb.key && dev.vendor == 0x045e) continue;
        PadSpec::Button b;
        b.phys = sb.phys; b.evdev = sb.evdev; b.android = sb.keycode;
        b.label = sb.key ? labelOf(sb.phys) : (sb.phys == Phys::L2 ? l2 : r2);
        // gammapad reads the pad through Android's layouts, which say BUTTON_Y for the top button: it
        // sends BTN_Y for it, and BTN_X for the left one.
        if (sb.phys == Phys::North) b.gammapadLinux = BTN_Y;
        if (sb.phys == Phys::West) b.gammapadLinux = BTN_X;
        s.buttons.push_back(b);
    }
    auto axis = [&](Phys neg, Phys pos, int evdev, int android, const std::string& posLabel = std::string()) {
        PadSpec::Axis a;
        a.neg = neg; a.pos = pos; a.evdev = evdev; a.android = android; a.posLabel = posLabel;
        s.axes.push_back(a);
    };
    axis(Phys::DLeft, Phys::DRight, ABS_HAT0X, aaxis::kHatX);
    axis(Phys::DUp, Phys::DDown, ABS_HAT0Y, aaxis::kHatY);
    axis(Phys::LLeft, Phys::LRight, ABS_X, aaxis::kX);
    axis(Phys::LUp, Phys::LDown, ABS_Y, aaxis::kY);
    axis(Phys::RLeft, Phys::RRight, ABS_RX, aaxis::kZ);
    axis(Phys::RUp, Phys::RDown, ABS_RY, aaxis::kRZ);
    axis(Phys::kCount, Phys::L2, ABS_Z, aaxis::kLTrigger, l2);
    axis(Phys::kCount, Phys::R2, ABS_RZ, aaxis::kRTrigger, r2);
    return s;
}

// ---- the pad model ----

namespace {

int swapAbxy(int c) {   // A<->B, X<->Y, as gammapad's InputTransformer swaps them before remap_btn
    switch (c) {
        case BTN_A: return BTN_B;
        case BTN_B: return BTN_A;
        case BTN_X: return BTN_Y;
        case BTN_Y: return BTN_X;
    }
    return c;
}

// Button Remap's code for a button, by the rules gammapad and thimsy-padd read (padremap::parseRemap).
int remapCode(const std::string& remap, int c) {
    const std::map<int, int> rules = padremap::parseRemap(remap);
    const auto it = rules.find(c);
    return it != rules.end() && it->second > 0 && it->second < 0x300 ? it->second : c;
}

// The Android keycode apps get from a button of a pad behind Linux's thimsy-padd: ABXY Swap by position,
// which its hotkeys go by too (core/Chords.h).
int paddKeycode(const PadSpec::Button& b, bool swap) {
    const Phys seen = swap ? swappedPhys(b.phys) : b.phys;
    if (seen == b.phys) return b.android;
    for (const StandardButton& s : kStandardButtons)
        if (s.phys == seen) return s.keycode;
    return b.android;
}

// The virtual device's axes (PID 0b13 keeps its native layout, gammapad/README.md) and the Android
// axes Generic.kl gives them, by the role a source axis fills.
bool virtualAxis(Phys half, int* evdev, int* android) {
    switch (half) {
        case Phys::LLeft: case Phys::LRight: *evdev = ABS_X; *android = aaxis::kX; return true;
        case Phys::LUp: case Phys::LDown: *evdev = ABS_Y; *android = aaxis::kY; return true;
        case Phys::RLeft: case Phys::RRight: *evdev = ABS_Z; *android = aaxis::kZ; return true;
        case Phys::RUp: case Phys::RDown: *evdev = ABS_RZ; *android = aaxis::kRZ; return true;
        case Phys::DLeft: case Phys::DRight: *evdev = ABS_HAT0X; *android = aaxis::kHatX; return true;
        case Phys::DUp: case Phys::DDown: *evdev = ABS_HAT0Y; *android = aaxis::kHatY; return true;
        case Phys::L2: *evdev = ABS_BRAKE; *android = aaxis::kLTrigger; return true;
        case Phys::R2: *evdev = ABS_GAS; *android = aaxis::kRTrigger; return true;
        default: return false;
    }
}

}  // namespace

std::vector<Phys> PadModel::physFor(const Input& in) const {
    std::vector<Phys> out;
    for (const auto& s : sends)
        if (s.first == in && std::find(out.begin(), out.end(), s.second) == out.end()) out.push_back(s.second);
    return out;
}

Input PadModel::input(Phys p, Input::Kind space) const {
    for (const auto& s : sends)
        if (s.second == p && s.first.kind == space) return s.first;
    return Input();
}

std::string PadModel::labelOf(Phys p) const {
    if ((int)p >= kPhysCount) return std::string();
    if (!label[(int)p].empty()) return label[(int)p];
    return kPhysGeneric[(int)p];
}

PadModel padModel(const PadSpec& src, const GamepadState& gp, bool builtIn) {
    PadModel m;
    // Whether gammapad swaps this pad's face buttons (PadSlots.h abxySwapped): the built-in (Nintendo-layout)
    // pad's to give them by position, any pad's for ABXY Swap, so with both they stay as they are.
    const bool swapFace = gp.running && builtIn != gp.swap;
    m.id = src.id;
    m.name = src.name;
    m.drawing = src.drawing;
    m.motionSensor = src.motionSensor;
    m.viaGammapad = gp.running;
    m.axisHotkeys = gp.axisHotkeys;
    m.swapped = swapFace;
    for (const auto& b : src.buttons) {
        const int i = (int)b.phys;
        if (i >= kPhysCount) continue;
        m.present[i] = true;
        if (!b.label.empty()) m.label[i] = b.label;
        if (!gp.running) {
            const int k = gp.axisHotkeys ? paddKeycode(b, gp.swap) : b.android;
            if (k > 0) addSend(&m, Input::key(k), b.phys);
            if (b.evdev >= 0) addSend(&m, Input::evKey(b.evdev), b.phys);
            continue;
        }
        int c = b.gammapadLinux >= 0 ? b.gammapadLinux : b.evdev;
        if (c < 0) continue;
        // Nano undoes the swap as it reads them (NanoAbxy.h), and reads the top and left
        // buttons at their gamepad.rst codes on every pad: the built-in pad's own codes are those already,
        // an Xbox-layout pad's are the virtual pad's (XInput: 308 the top, 307 the left).
        if (swapFace) c = swapAbxy(c);
        c = remapCode(gp.remap, c);
        const int ev = swapFace ? swapAbxy(c) : c;
        addSend(&m, Input::evKey(builtIn ? ev : toStandard(PadCodes::XInput, ev)), b.phys);
        // The virtual device has no trigger keys unless digital_triggers is on: the code is never
        // sent to apps (Nano makes it from the axis, below).
        if ((c == BTN_TL2 && !gp.l2Key) || (c == BTN_TR2 && !gp.r2Key)) continue;
        if (const int k = genericKl(c)) addSend(&m, Input::key(k), b.phys);
    }
    for (const auto& a : src.axes) {
        for (int half = 0; half < 2; half++) {
            const Phys p = half ? a.pos : a.neg;
            const int dir = half ? 1 : -1;
            if ((int)p >= kPhysCount) continue;
            m.present[(int)p] = true;
            if (half && !a.posLabel.empty() && m.label[(int)p].empty()) m.label[(int)p] = a.posLabel;
            int evdev = a.evdev, android = a.android;
            if (gp.running && !virtualAxis(p, &evdev, &android)) continue;
            // A trigger reads 0 at rest: only its positive half exists on the device.
            addAxisSends(&m, android, evdev, dir, p);
        }
    }
    // A trigger with an axis and no key: Nano presses BTN_TL2 / BTN_TR2 from the axis
    // (NanoTriggerKeys.h), so in its space the trigger still sends the key.
    for (const auto& t : {std::make_pair(Phys::L2, (int)BTN_TL2), std::make_pair(Phys::R2, (int)BTN_TR2)}) {
        if (m.input(t.first, Input::kEvKey).kind == Input::kEvKey) continue;
        if (m.input(t.first, Input::kEvAbs).kind == Input::kEvAbs) addSend(&m, Input::evKey(t.second), t.first);
    }
    // Android turns an unhandled hat into D-pad keys, and Flycast, ARMSX2 and Vita3K do so
    // themselves, so a bind on 19-22 is the D-pad.
    static const std::pair<Phys, int> kDpadKeys[] = {
        {Phys::DUp, akey::kDpadUp}, {Phys::DDown, akey::kDpadDown},
        {Phys::DLeft, akey::kDpadLeft}, {Phys::DRight, akey::kDpadRight}};
    for (const auto& d : kDpadKeys)
        if (m.present[(int)d.first]) addSend(&m, Input::key(d.second), d.first);
    return m;
}

int southKeycode(const PadModel& m) {
    const Input in = m.input(Phys::South, Input::kKey);
    return in.kind == Input::kKey ? in.code : 0;
}

int southEvdev(const PadModel& m) {
    const Input in = m.input(Phys::South, Input::kEvKey);
    return in.kind == Input::kEvKey ? in.code : 0;
}

// The hotkey combo to show for the pad in hand: the one in effect, or Start + Select for a controller
// without L3 or R3, which has that one instead (hkcombo::startSelectToo).
static hkcombo::Combo comboFor(const ReaderEnv& env, const PadModel& pad) {
    const hkcombo::Combo c = hkcombo::resolve(env.prop_(hkcombo::kProp), env.prop_(hkcombo::kLegacyProp), env.stickClicks);
    return hkcombo::startSelectToo(c, !pad.has(Phys::L3) || !pad.has(Phys::R3)) ? hkcombo::startSelect() : c;
}

Phys settingButton(const std::string& value, const PadModel& m) {
    static const std::pair<const char*, Phys> kFace[] = {
        {"FACE_SOUTH", Phys::South}, {"FACE_EAST", Phys::East}, {"FACE_NORTH", Phys::North}, {"FACE_WEST", Phys::West}};
    for (const auto& f : kFace)
        if (value == f.first) return m.has(f.second) ? f.second : Phys::kCount;
    const int k = keycodeFromName(value);
    if (!k) return Phys::kCount;
    const std::vector<Phys> p = m.physFor(Input::key(k));
    if (!p.empty()) return p[0];
    // gammapad's virtual pad with its triggers as axes only: BUTTON_L2 / BUTTON_R2 are its triggers,
    // which gammapad's Thimsy Trigger Keys (for PhoneWindowManager's hotkeys) and Nano press at half
    // pull. On Android only there: an axes-only pad with gammapad off (an Xbox pad on xpad) never gets
    // key 104/105 to PhoneWindowManager and has no Trigger Keys device, so its L2/R2 hotkeys can't
    // happen. Linux's padd presses them for such a pad too (axisHotkeys).
    if (m.viaGammapad || m.axisHotkeys) {
        if (k == akey::kL2 && !m.physFor(Input::axis(aaxis::kLTrigger, 1)).empty()) return Phys::L2;
        if (k == akey::kR2 && !m.physFor(Input::axis(aaxis::kRTrigger, 1)).empty()) return Phys::R2;
    }
    return Phys::kCount;
}

bool sameButton(const std::string& a, const std::string& b, const PadModel& m) {
    const Phys pa = settingButton(a, m);
    return pa != Phys::kCount && pa == settingButton(b, m);
}

std::string migrateButtonMap(const std::string& current, const std::vector<std::string>& hotkeys,
                             const PadModel& m, std::string* log) {
    if (log) log->clear();
    const Phys cur = settingButton(current, m);
    if (cur == Phys::kCount) return current;
    auto taken = [&](Phys p, std::string* by) {
        for (const auto& h : hotkeys)
            if (settingButton(h, m) == p) { if (by) *by = h; return true; }
        return false;
    };
    std::string holder;
    if (!taken(cur, &holder)) return current;
    static const std::pair<Phys, const char*> kOrder[] = {
        {Phys::South, "FACE_SOUTH"}, {Phys::East, "FACE_EAST"}, {Phys::North, "FACE_NORTH"}, {Phys::West, "FACE_WEST"}};
    for (const auto& o : kOrder) {
        if (!m.has(o.first) || taken(o.first, nullptr)) continue;
        if (log) *log = "buttonmap: " + current + " is held by hotkey " + holder + ", using " + o.second;
        return o.second;
    }
    if (log) *log = "buttonmap: every face button is a hotkey, Button Map Button off";
    return "NONE";
}

// ---- when the chord opens ----

bool triggerOpens(Trigger t, Where w) {
    switch (t) {
        case Trigger::kFunctionSouth: return true;
        case Trigger::kComboSouth: return w == Where::kNanoMenus;
    }
    return false;
}

BrowserState browserState(bool gammapadRunning, bool bindingsEnabled, bool always) {
    if (!gammapadRunning && !always) return BrowserState::kNeedsControllerEnable;
    if (!bindingsEnabled) return BrowserState::kBindingsOff;
    return BrowserState::kActive;
}

const char* browserHint(BrowserState s) {
    switch (s) {
        case BrowserState::kNeedsControllerEnable:
            return "Browser controls need Controller Enable (Settings > Gamepad Settings)";
        case BrowserState::kBindingsOff:
            return "Controller Bindings is off (Quick Menu)";
        case BrowserState::kActive:
            break;
    }
    return "";
}

// ---- the catalogue ----

const Anchor* Drawing::find(const std::string& id) const {
    for (const auto& a : anchors) if (a.id == id) return &a;
    auto it = aliases.find(id);
    if (it != aliases.end())
        for (const auto& a : anchors) if (a.id == it->second) return &a;
    return nullptr;
}

const Drawing* Catalog::drawing(const std::string& id) const {
    auto it = drawings.find(id);
    return it == drawings.end() ? nullptr : &it->second;
}

const CoreMap* Catalog::core(const std::string& c) const {
    auto it = cores.find(c);
    return it == cores.end() ? nullptr : &it->second;
}

namespace {

void readBox(const njson::Value* v, float out[4]) {
    if (!v || !v->isArray() || v->arr.size() != 4) return;
    for (int i = 0; i < 4; i++) out[i] = (float)v->arr[i].asNumber(out[i]);
}

void readStringMap(const njson::Value* v, std::map<std::string, std::string>* out) {
    if (!v || !v->isObject()) return;
    for (const auto& kv : v->obj) if (kv.second.isString()) (*out)[kv.first] = kv.second.str;
}

void readSystems(const njson::Value* v, std::map<std::string, SystemArt>* out) {
    if (!v || !v->isObject()) return;
    for (const auto& kv : v->obj) {
        if (!kv.second.isObject() || out->count(kv.first)) continue;   // Nano's own systems first
        SystemArt s;
        s.name = kv.second.getString("name");
        s.drawing = kv.second.getString("drawing");
        s.alt = kv.second.getString("alt");
        readStringMap(kv.second.find("names"), &s.names);
        (*out)[kv.first] = s;
    }
}

bool readSmallFile(const std::string& path, std::string* out, size_t max) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (size_t)st.st_size <= max;
    if (ok) {
        out->resize((size_t)st.st_size);
        size_t got = 0;
        while (got < out->size()) {
            const ssize_t n = read(fd, &(*out)[got], out->size() - got);
            if (n <= 0) break;
            got += (size_t)n;
        }
        ok = got == out->size();
    }
    close(fd);
    return ok;
}

}  // namespace

bool loadCatalog(const std::string& controllersJson, const std::string& retropadJson,
                 const std::string& browserJson, Catalog* out) {
    Catalog cat;
    njson::Value art;
    if (!njson::parse(controllersJson, &art) || !art.isObject()) return false;
    if (const njson::Value* ds = art.find("drawings"); ds && ds->isObject()) {
        for (const auto& kv : ds->obj) {
            const njson::Value& d = kv.second;
            if (!d.isObject()) continue;
            Drawing dr;
            dr.id = kv.first;
            dr.file = d.getString("file");
            readBox(d.find("viewBox"), dr.vb);
            dr.labelBounds[0] = dr.vb[0]; dr.labelBounds[1] = dr.vb[1];
            dr.labelBounds[2] = dr.vb[0] + dr.vb[2]; dr.labelBounds[3] = dr.vb[1] + dr.vb[3];
            readBox(d.find("labelBounds"), dr.labelBounds);
            const njson::Value* asp = d.find("aspect");
            dr.aspect = asp ? (float)asp->asNumber(1.0) : 1.0f;
            dr.dynamicLabels = d.getString("labelMode") == "dynamic";
            readStringMap(d.find("aliases"), &dr.aliases);
            if (const njson::Value* as = d.find("anchors"); as && as->isArray()) {
                for (const auto& a : as->arr) {
                    if (!a.isObject()) continue;
                    Anchor an;
                    an.id = a.getString("id");
                    an.name = a.getString("name");
                    an.kind = a.getString("kind");
                    an.side = a.getString("side");
                    if (const njson::Value* x = a.find("x")) an.x = (float)x->asNumber();
                    if (const njson::Value* y = a.find("y")) an.y = (float)y->asNumber();
                    if (const njson::Value* r = a.find("r")) an.r = (float)r->asNumber();
                    const njson::Value* l = a.find("label");
                    if (l && l->isArray() && l->arr.size() == 2) {
                        an.lx = (float)l->arr[0].asNumber(an.x);
                        an.ly = (float)l->arr[1].asNumber(an.y);
                    } else {
                        an.lx = an.x; an.ly = an.y;
                    }
                    if (!an.id.empty()) dr.anchors.push_back(an);
                }
            }
            if (dr.vb[2] > 0 && dr.vb[3] > 0) cat.drawings[dr.id] = std::move(dr);
        }
    }
    readSystems(art.find("systems"), &cat.systems);
    readSystems(art.find("platforms"), &cat.systems);

    njson::Value rp;
    if (!retropadJson.empty() && njson::parse(retropadJson, &rp)) {
        if (const njson::Value* cs = rp.find("cores"); cs && cs->isObject()) {
            for (const auto& kv : cs->obj) {
                const njson::Value& c = kv.second;
                if (!c.isObject()) continue;
                CoreMap cm;
                cm.core = kv.first;
                cm.library = c.getString("library", kv.first);
                cm.drawing = c.getString("drawing");
                cm.perGame = c.getBool("perGame");
                if (const njson::Value* s = c.find("systems"); s && s->isArray())
                    for (const auto& x : s->arr) if (x.isString()) cm.systems.push_back(x.str);
                readStringMap(c.find("map"), &cm.map);
                readStringMap(c.find("notes"), &cm.notes);
                if (const njson::Value* ok = c.find("optionKeys"); ok && ok->isArray())
                    for (const auto& x : ok->arr) if (x.isString()) cm.optionKeys.push_back(x.str);
                if (const njson::Value* vs = c.find("variants"); vs && vs->isArray()) {
                    for (const auto& v : vs->arr) {
                        if (!v.isObject()) continue;
                        CoreMap::Variant var;
                        var.device = v.getInt("device", -1);
                        var.option = v.getString("option");
                        var.value = v.getString("value");
                        var.drawing = v.getString("drawing");
                        var.note = v.getString("note");
                        readStringMap(v.find("map"), &var.map);
                        if (const njson::Value* sy = v.find("system"); sy && sy->isArray()) {
                            // A system-scoped variant is one variant per system.
                            for (const auto& x : sy->arr) {
                                if (!x.isString()) continue;
                                CoreMap::Variant one = var;
                                one.option = "@system";
                                one.value = x.str;
                                cm.variants.push_back(one);
                            }
                            continue;
                        }
                        cm.variants.push_back(var);
                    }
                }
                cat.cores[cm.core] = std::move(cm);
            }
        }
    }

    njson::Value br;
    if (!browserJson.empty() && njson::parse(browserJson, &br)) {
        cat.browserBookmarkCtrlB = br.getString("bookmarkCtrlB");
        if (const njson::Value* rs = br.find("rows"); rs && rs->isArray()) {
            for (const auto& r : rs->arr) {
                if (!r.isObject()) continue;
                BrowserRow row;
                row.control = r.getString("control");
                row.action = r.getString("action");
                row.cursorAction = r.getString("cursor");
                row.noBookmarks = r.getString("noBookmarks");
                if (const njson::Value* ls = r.find("layouts"); ls && ls->isArray())
                    for (const auto& l : ls->arr) row.layouts.insert(l.str);
                if (!row.control.empty() && !(row.action.empty() && row.noBookmarks.empty())) cat.browser.push_back(row);
            }
        }
    }
    *out = std::move(cat);
    return true;
}

bool loadCatalogFrom(const std::string& artDir, const std::string& dataDir, Catalog* out) {
    std::string art, rp, br;
    if (!readSmallFile(artDir + "/controllers.json", &art, 4u << 20)) return false;
    readSmallFile(dataDir + "/retropad.json", &rp, 1u << 20);
    readSmallFile(dataDir + "/browser.json", &br, 256u << 10);
    return loadCatalog(art, rp, br, out);
}

// ---- context ----

std::string coreFromSo(const std::string& soPath) {
    std::string b = soPath.substr(soPath.find_last_of('/') + 1);
    for (const char* suf : {"_libretro_android.so", "_libretro.so", ".so"}) {
        const size_t n = strlen(suf);
        if (b.size() > n && b.compare(b.size() - n, n, suf) == 0) { b.resize(b.size() - n); break; }
    }
    return b;
}

bool packageMatches(const std::string& entry, const std::string& pkg) {
    return nanopkg::packageMatches(entry, pkg);   // the one copy, shared with the game pause
}

bool isBrowserPackage(const std::string& list, const std::string& pkg, const std::string& defaults) {
    if (pkg.empty()) return false;
    const std::string l = !list.empty() ? list
                          : !defaults.empty() ? defaults
                                              : "com.brave.browser,net.slions.fulguris.*";
    size_t i = 0;
    while (i <= l.size()) {
        size_t e = l.find(',', i);
        if (e == std::string::npos) e = l.size();
        std::string entry = l.substr(i, e - i);
        while (!entry.empty() && isspace((unsigned char)entry.back())) entry.pop_back();
        while (!entry.empty() && isspace((unsigned char)entry[0])) entry.erase(0, 1);
        if (packageMatches(entry, pkg)) return true;
        i = e + 1;
    }
    return false;
}

std::string defaultSystemFor(const std::string& emulator) {
    static const std::pair<const char*, const char*> kFirst[] = {
        {"ppsspp", "psp"}, {"dolphin", "gc"}, {"azahar", "n3ds"}, {"flycast", "dreamcast"}, {"armsx2", "ps2"},
        {"vita3k", "vita"}, {"watermelonds", "nds"}, {"seedlessds", "nds"},
        {"mupen64plus-fz", "n64"}, {"joey64", "n64"}, {"scummvm", "scummvm"}, {"hakux", "xbox"},
        {"portmaster", "ports"},
        {"yabasanshiro2", "saturn"},
    };
    for (const auto& f : kFirst) if (emulator == f.first) return f.second;
    return std::string();
}

namespace {

std::string emulatorForPackage(const std::vector<ProfileRef>& profiles, const std::string& pkg) {
    if (pkg.empty()) return std::string();
    for (const auto& p : profiles) {
        if (p.id == "fallback") continue;
        for (const auto& e : p.packages)
            if (e != "*" && packageMatches(e, pkg)) return p.id;
    }
    return std::string();
}

// The system the map draws for one Nano names: a second system of a platform ("psx_2") is drawn, and read
// by the readers, as the first. Its labels keep its own name (Context.keySystem).
std::string drawnSystem(const Catalog& cat, const std::string& systemId) {
    const std::string first = android::esdesys::secondSystemOf(systemId);
    return first.empty() || !knownSystem(cat, systemId).empty() || knownSystem(cat, first).empty() ? systemId : first;
}

}  // namespace

std::string knownSystem(const Catalog& cat, const std::string& systemId) {
    if (systemId.empty()) return std::string();
    for (const auto& a : nanosys::romFolderAliases(systemId))
        if (cat.systems.count(a)) return a;
    return std::string();
}

std::string coreSystem(const CoreMap& cm, const std::string& systemId) {
    if (systemId.empty()) return std::string();
    for (const auto& a : nanosys::romFolderAliases(systemId))
        if (std::find(cm.systems.begin(), cm.systems.end(), a) != cm.systems.end()) return a;
    return std::string();
}

std::string nearestFolder(const std::string& path, const std::function<bool(const std::string&)>& is) {
    size_t slash = path.find_last_of('/');
    while (slash != std::string::npos && slash > 0) {
        const size_t prev = path.find_last_of('/', slash - 1);
        if (prev == std::string::npos) break;
        std::string folder = path.substr(prev + 1, slash - prev - 1);
        for (char& ch : folder) ch = (char)tolower((unsigned char)ch);
        if (is(folder)) return folder;
        slash = prev;
    }
    return std::string();
}

Context resolveContext(const ContextInputs& in, const Catalog& cat) {
    Context c;
    c.browserTabs = in.browserTabs;
    c.browserNoBookmarks = in.browserNoBookmarks;
    if (!triggerOpens(in.trigger, in.where)) return c;
    const std::string focusSystem = drawnSystem(cat, in.systemId), launchSystem = drawnSystem(cat, in.launchSystem);
    if (in.where == Where::kNanoMenus) {
        if (in.focus == ContextInputs::kFocusAppRow) {
            if (isBrowserPackage(in.browserPkgs, in.appPkg, in.defaultBrowserPkgs)) {
                c.kind = Context::kBrowser;
                c.browserPkg = c.package = in.appPkg;
                auto it = in.browserLabels.find(in.appPkg);
                if (it != in.browserLabels.end()) c.browserLabel = it->second;
            }
            return c;
        }
        if (in.focus != ContextInputs::kFocusSystem && in.focus != ContextInputs::kFocusGame &&
            in.focus != ContextInputs::kFocusRecent)
            return c;
        if (in.systemId == "androidgames" || in.launchPkg == "org.thimsy.androidgames") return c;
        // A PortMaster port (Linux): each has its own controls file, so the system alone maps nothing.
        if (!in.portsSystem.empty() && in.systemId == in.portsSystem && in.coreSo.empty() &&
            emulatorForPackage(in.profiles, in.launchPkg).empty()) {
            if (in.focus == ContextInputs::kFocusSystem || in.romPath.empty()) return c;
            c.kind = Context::kGame;
            c.emulator = "portmaster";
            c.package = in.launchPkg;
            c.systemId = in.systemId;
            c.romPath = in.romPath;
            return c;
        }
        if (!in.coreSo.empty()) {
            c.emulator = "retroarch";
            c.package = "com.retroarch.aarch64";
            c.core = coreFromSo(in.coreSo);
        } else {
            c.emulator = emulatorForPackage(in.profiles, in.launchPkg);
            c.package = in.launchPkg;
        }
        // An app with no profile (an emulator catalogue player Thimsy doesn't ship) still plays a
        // console the catalogue draws.
        if (c.emulator.empty() && (c.package.empty() || knownSystem(cat, focusSystem).empty())) return Context();
        c.kind = Context::kGame;
        c.systemId = focusSystem;
        if (c.systemId.empty() && !c.core.empty())
            if (const CoreMap* cm = cat.core(c.core); cm && !cm->systems.empty()) c.systemId = cm->systems[0];
        if (c.systemId.empty()) c.systemId = defaultSystemFor(c.emulator);
        if (in.focus != ContextInputs::kFocusSystem) c.romPath = in.romPath;
        c.keySystem = in.systemId;   // the list's folder (wiibmap53: the labels' key)
        return c;
    }

    // A PortMaster port Nano launched (Linux): its launch script is the game, whatever runs it. Not under a
    // browser opened after the port: the launch record is still the port's.
    if (!in.portsSystem.empty() && in.launchSystem == in.portsSystem && !in.launchGame.empty() &&
        emulatorForPackage(in.profiles, in.fgPkg).empty() &&
        !isBrowserPackage(in.browserPkgs, in.fgPkg, in.defaultBrowserPkgs)) {
        c.kind = Context::kGame;
        c.emulator = "portmaster";
        c.package = in.fgPkg;
        c.systemId = in.launchSystem;
        c.romPath = in.launchGame;
        return c;
    }
    if (in.fgPkg.empty()) return c;
    if (isBrowserPackage(in.browserPkgs, in.fgPkg, in.defaultBrowserPkgs)) {
        c.kind = Context::kBrowser;
        c.browserPkg = c.package = in.fgPkg;
        auto it = in.browserLabels.find(in.fgPkg);
        if (it != in.browserLabels.end()) c.browserLabel = it->second;
        return c;
    }
    c.emulator = emulatorForPackage(in.profiles, in.fgPkg);
    c.kind = Context::kGame;
    c.package = in.fgPkg;
    if (c.emulator.empty()) {
        // Any other app gets nothing, unless it is the one Nano launched for a console it draws.
        if (in.fgPkg != in.launchApp || in.launchSystem == "androidgames" || knownSystem(cat, launchSystem).empty())
            return Context();
        c.systemId = launchSystem;
        c.keySystem = in.launchSystem;
        c.romPath = in.launchGame;
        return c;
    }
    if (c.emulator == "retroarch") {
        const bool hist = in.historyNewer && !in.historyCore.empty();
        c.core = coreFromSo(hist ? in.historyCore : in.launchCore);
        c.romPath = hist ? in.historyPath : in.launchRom;
        const CoreMap* cm = c.core.empty() ? nullptr : cat.core(c.core);
        if (!hist && !launchSystem.empty() && (!cm || !coreSystem(*cm, launchSystem).empty()))
            c.systemId = launchSystem;
        else if (cm && !cm->systems.empty())
            c.systemId = cm->systems[0];
        // The labels' key (wiibmap53): the game Nano launched keeps its list's folder, whether or not
        // RetroArch's history (written at every load) is newer; content RetroArch loaded itself, and a
        // launch with no list recorded (a Quick Resume boot into a game in a subfolder), has its folder's
        // name, which is the list's for a game in Nano's folders: the nearest one that names a system the
        // core plays ("gbc/Hacks/x.gbc" is "gbc"), else the game's own.
        if (!in.launchSystem.empty() && sameRomPath(c.romPath, in.launchRom)) {
            c.keySystem = in.launchSystem;
        } else {
            const std::string p = c.romPath.substr(0, c.romPath.find('#'));
            c.keySystem = nearestFolder(p, [&](const std::string& f) {
                return !(cm ? coreSystem(*cm, f) : knownSystem(cat, f)).empty();
            });
            if (c.keySystem.empty()) c.keySystem = nearestFolder(p, [](const std::string& f) { return !f.empty(); });
        }
        return c;
    }
    // Nano's launch record is this app's only when Nano launched it (or another package of the same
    // emulator); an app started outside Nano after a Nano launch of another game would get that
    // game's console and ROM.
    const std::string launched = emulatorForPackage(in.profiles, in.launchApp);
    if (in.fgPkg != in.launchApp && launched != c.emulator) {
        c.systemId = defaultSystemFor(c.emulator);
        c.gameUnknown = true;
        return c;
    }
    c.systemId = launchSystem.empty() ? defaultSystemFor(c.emulator) : launchSystem;
    c.keySystem = in.launchSystem;
    c.romPath = in.launchGame;
    c.gameUnknown = in.launchSystem.empty() && in.launchGame.empty();
    return c;
}

bool sameRomPath(const std::string& a, const std::string& b) {
    auto norm = [](const std::string& path) {
        const std::string p = labels::withoutMember(path), raw = rawPath(p);
        return raw.empty() ? p : raw;   // a /storage folder that is no card's: as it is written
    };
    return !a.empty() && !b.empty() && norm(a) == norm(b);
}

bool quickMenuMapRow(bool focusIsGame, const std::string& fgPkg, const std::vector<ProfileRef>& profiles,
                     const std::string& browserPkgs, const std::string& defaultBrowserPkgs) {
    if (focusIsGame) return true;
    if (fgPkg.empty()) return false;
    return !emulatorForPackage(profiles, fgPkg).empty() || isBrowserPackage(browserPkgs, fgPkg, defaultBrowserPkgs);
}

bool parseContentHistory(const std::string& json, HistoryEntry* newest) {
    njson::Value v;
    if (json.size() > (8u << 20) || !njson::parse(json, &v) || !v.isObject()) return false;
    const njson::Value* items = v.find("items");
    if (!items || !items->isArray() || items->arr.empty()) return false;
    const njson::Value& e = items->arr[0];   // RetroArch puts a new entry first
    if (!e.isObject()) return false;
    HistoryEntry h;
    h.path = e.getString("path");
    h.corePath = e.getString("core_path");
    h.coreName = e.getString("core_name");
    if (h.corePath.empty() || h.corePath == "DETECT") return false;
    *newest = h;
    return true;
}

// ---- rows ----

namespace {

struct DirOf { int group; int dir; };   // group 0 D-pad, 1 left stick, 2 right stick; dir 0 up 1 down 2 left 3 right
bool dirOf(Phys p, DirOf* out) {
    const int i = (int)p;
    if (physIsDpad(p)) { *out = {0, i - (int)Phys::DUp}; return true; }
    if (physIsLStick(p)) { *out = {1, i - (int)Phys::LUp}; return true; }
    if (physIsRStick(p)) { *out = {2, i - (int)Phys::RUp}; return true; }
    return false;
}

const char* const kGroupNames[3] = {"D-pad", "Left stick", "Right stick"};
const char* const kDirNames[4] = {"Up", "Down", "Left", "Right"};

}  // namespace

std::string rowKeys(const Row& row, const PadModel& m) {
    if (!row.keys.empty()) return row.keys;
    if (!row.phys.empty()) return physLabel(row.phys, m);
    if (!row.offPad.empty()) return row.offPad;
    return "\xE2\x80\x94";
}

std::string physLabel(const std::vector<Phys>& phys, const PadModel& m) {
    if (phys.empty()) return "\xE2\x80\x94";   // an em dash
    std::vector<Phys> sorted(phys);
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
    bool whole[3] = {false, false, false};
    for (int g = 0; g < 3; g++) {
        int n = 0;
        for (Phys p : sorted) { DirOf d; if (dirOf(p, &d) && d.group == g) n++; }
        whole[g] = n == 4;
    }
    std::string out;
    bool done[3] = {false, false, false};
    for (Phys p : sorted) {
        std::string part;
        DirOf d;
        if (dirOf(p, &d) && whole[d.group]) {
            if (done[d.group]) continue;
            done[d.group] = true;
            part = kGroupNames[d.group];
        } else {
            part = m.labelOf(p);
        }
        if (!out.empty()) out += " / ";
        out += part;
    }
    return out;
}

namespace {

// Text from an app's own file, cut to what a panel line can show (the layout's wrap is not linear
// in the length), at a character boundary, with an ellipsis.
std::string clipText(const std::string& t) {
    constexpr size_t kMax = 120;
    if (t.size() <= kMax) return t;
    size_t n = kMax;
    while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) n--;
    return t.substr(0, n) + "\xE2\x80\xA6";
}

std::string inputOffPadText(const Input& in) {
    switch (in.kind) {
        case Input::kOther: return in.text;
        case Input::kKey: {
            const std::string kb = keyboardKeyText(in.code);
            if (!kb.empty()) return "Keyboard " + kb;
            const std::string n = keycodeName(in.code);
            return n.empty() ? "Key " + std::to_string(in.code) : n;
        }
        case Input::kAxis:
            return "Axis " + std::to_string(in.code) + (in.dir < 0 ? "-" : "+");
        case Input::kEvKey:
            return "Key " + std::to_string(in.code);
        case Input::kEvAbs:
            return "Axis " + std::to_string(in.code) + (in.dir < 0 ? "-" : "+");
        case Input::kNone:
            break;
    }
    return std::string();
}

std::string anchorName(const std::string& id, const Drawing* dr, const SystemArt* sa, const std::string& fallback) {
    if (sa) {
        auto it = sa->names.find(id);
        if (it != sa->names.end()) return it->second;
    }
    if (dr)
        if (const Anchor* a = dr->find(id)) return a->name;
    return fallback.empty() ? id : fallback;
}

// A row's own text for its keys (a combination: "D-pad Up / L3 (toggle) + Left stick Up") for the whole
// d-pad or stick: direction dir's names read as their control's. The sticks first: a pad may call its
// d-pad's directions just "Up".
std::string wholeKeys(std::string keys, int dir, const PadModel& pad) {
    static const Phys kUp[3] = {Phys::DUp, Phys::LUp, Phys::RUp};
    for (int g : {1, 2, 0}) {
        const std::string one = pad.labelOf((Phys)((int)kUp[g] + dir)), all = kGroupNames[g];
        if (one.empty()) continue;
        for (size_t at = keys.find(one); at != std::string::npos; at = keys.find(one, at + all.size()))
            keys.replace(at, one.size(), all);
    }
    return keys;
}

// The four rows of one d-pad or stick, when each direction is pressed by the same group(s) of
// physical directions and has the same label (wiibmap53: a direction with an action of its own, Twilight
// Princess's Midna on D-pad Up, keeps its rows apart): one row on the whole control, whose label id is
// the group's ("D-Pad", "Nunchuk/Stick", "dpad", "stick-l"). Directions that differ in their keys but for
// the direction (a chord of its own each), note or greying keep their rows too: one row has room for one of
// each.
void collapseGroup(std::vector<Row>* rows, const std::string dirIds[4], const std::string& whole,
                   const std::string& wholeName, const PadModel& pad) {
    int at[4];
    for (int d = 0; d < 4; d++) {
        at[d] = -1;
        for (size_t i = 0; i < rows->size(); i++)
            if ((*rows)[i].consoleId == dirIds[d]) { at[d] = (int)i; break; }
        if (at[d] < 0) return;
    }
    int groups = -1;
    std::vector<Phys> all;
    std::string keys;
    for (int d = 0; d < 4; d++) {
        const Row& r = (*rows)[at[d]];
        if (r.phys.empty() || !r.offPad.empty()) return;
        const Row& up = (*rows)[at[0]];
        if (r.labelDefault != up.labelDefault || r.labelUser != up.labelUser) return;
        if (r.note != up.note || r.dim != up.dim) return;
        int g = 0;
        for (Phys p : r.phys) {
            DirOf o;
            if (!dirOf(p, &o) || o.dir != d) return;
            g |= 1 << o.group;
        }
        if (groups >= 0 && g != groups) return;
        groups = g;
        // Combinations (Thimsy Party's D-pad: the left stick too, while L3 has the remote sideways) fold
        // only when all four are the same but for the direction.
        const std::string k = wholeKeys(r.keys, d, pad);
        if (d > 0 && k != keys) return;
        keys = k;
        all.insert(all.end(), r.phys.begin(), r.phys.end());
    }
    Row merged = (*rows)[at[0]];
    merged.consoleId = whole;
    merged.consoleName = wholeName;
    merged.control = labels::groupOf(merged.control);
    for (auto& a : merged.aliases) a = labels::groupOf(a);
    merged.phys = all;
    merged.keys = keys;
    std::sort(merged.phys.begin(), merged.phys.end());
    std::vector<int> drop(at, at + 4);
    std::sort(drop.begin(), drop.end());
    (*rows)[drop[0]] = merged;
    for (int i = 3; i >= 1; i--) rows->erase(rows->begin() + drop[i]);
}

// The rows of a reader's binds on the drawing dr (nullptr: a table), in the drawing's order, a d-pad or
// stick whose four directions are its own four directions folded into one row.
std::vector<Row> makeRows(const std::vector<EmuBind>& binds, const Drawing* dr, const SystemArt* sa, const PadModel& pad,
                          const labels::LabelMap& user) {
    std::vector<Row> rows;
    for (const auto& b : binds) {
        Row row;
        row.consoleId = b.id;
        row.note = b.note;
        // Its label id and labels (wiibmap53): Thimsy's from the reader, the user's by the id, an alias,
        // then their group (a label on "D-Pad" names all four directions).
        row.control = !b.control.empty() ? b.control : !b.id.empty() ? b.id : "name:" + b.name;
        row.aliases = b.aliases;
        row.labelDefault = b.label;
        row.labelTranslatable = b.labelTranslatable;
        if (const std::string* u = labels::lookup(user, row.control, row.aliases)) row.labelUser = *u;
        if (b.id.empty()) {
            row.consoleName = b.name;
        } else {
            const size_t colon = b.id.find(':');
            if (colon == std::string::npos) {
                // A reader's own name for an anchor wins over the drawing's: the arcade layer's
                // game names ("Weak Punch" on btn-1). No other reader names an anchor.
                row.consoleName = b.name.empty() ? anchorName(b.id, dr, sa, b.id) : b.name;
            } else {
                const std::string base = b.id.substr(0, colon), dir = b.id.substr(colon + 1);
                std::string dn = dir;
                if (dir == "up") dn = kDirNames[0];
                else if (dir == "down") dn = kDirNames[1];
                else if (dir == "left") dn = kDirNames[2];
                else if (dir == "right") dn = kDirNames[3];
                row.consoleName = b.name.empty() ? anchorName(base, dr, sa, base) + " " + dn : b.name;
            }
        }
        row.consoleName = clipText(row.consoleName);   // a reader's name can be from the app's own file
        for (const auto& in : b.in) {
            const std::vector<Phys> ps = pad.physFor(in);
            for (Phys p : ps)
                if (std::find(row.phys.begin(), row.phys.end(), p) == row.phys.end()) row.phys.push_back(p);
            if (ps.empty() && !in.none() && row.offPad.empty()) row.offPad = clipText(inputOffPadText(in));
        }
        std::sort(row.phys.begin(), row.phys.end());
        if (!row.phys.empty()) row.offPad.clear();
        for (const auto& chord : b.chords) {
            std::string k;
            for (const auto& in : chord) {
                const std::vector<Phys> ps = pad.physFor(in);
                if (ps.empty()) { k.clear(); break; }
                k += (k.empty() ? "" : " + ") + pad.labelOf(ps[0]);
            }
            if (k.empty()) continue;
            if (!row.phys.empty() || !row.keys.empty()) k = (row.keys.empty() ? physLabel(row.phys, pad) : row.keys) + " / " + k;
            row.keys = k;
            row.offPad.clear();
        }
        // Parts held together, each part any of its inputs (a stick's four directions read as the stick),
        // a toggle marked: "R1 + Right stick", "B (toggle) + Right stick".
        for (const auto& combo : b.combos) {
            std::string k;
            for (const auto& part : combo) {
                std::vector<Phys> ps;
                for (const auto& in : part.any)
                    for (Phys p : pad.physFor(in))
                        if (std::find(ps.begin(), ps.end(), p) == ps.end()) ps.push_back(p);
                if (ps.empty()) { k.clear(); break; }
                std::string label = physLabel(ps, pad);
                if (part.toggle) label += " (toggle)";
                k += (k.empty() ? "" : " + ") + label;
            }
            if (k.empty()) continue;
            if (!row.phys.empty() || !row.keys.empty()) k = (row.keys.empty() ? physLabel(row.phys, pad) : row.keys) + " / " + k;
            row.keys = k;
            row.offPad.clear();
        }
        const bool chorded = !row.keys.empty();
        if (!b.keysFormat.empty() && !row.unbound()) {
            char buf[256];
            snprintf(buf, sizeof(buf), b.keysFormat.c_str(), rowKeys(row, pad).c_str());
            row.keys = clipText(buf);
        }
        // Bound to the handheld's motion sensor, which this one lacks: shown, greyed.
        for (const auto& in : b.in)
            if (in.kind == Input::kOther && in.text == "Motion sensor" && !pad.motionSensor && row.phys.empty() && !chorded) {
                row.dim = true;
                row.keys = "Needs a motion sensor";   // "Motion: Needs a motion sensor"
            }
        rows.push_back(row);
    }

    static const std::string kDpad[4] = {"dpad-up", "dpad-down", "dpad-left", "dpad-right"};
    static const std::string kLs[4] = {"stick-l:up", "stick-l:down", "stick-l:left", "stick-l:right"};
    static const std::string kRs[4] = {"stick-r:up", "stick-r:down", "stick-r:left", "stick-r:right"};
    if (!dr || dr->find("dpad")) collapseGroup(&rows, kDpad, "dpad", anchorName("dpad", dr, sa, "D-pad"), pad);
    collapseGroup(&rows, kLs, "stick-l", anchorName("stick-l", dr, sa, "Left stick"), pad);
    collapseGroup(&rows, kRs, "stick-r", anchorName("stick-r", dr, sa, "Right stick"), pad);

    // The drawing's own order (its anchors run around the controller), text rows after.
    auto order = [&](const Row& row) {
        if (!dr || row.consoleId.empty()) return 100000;
        const std::string base = row.consoleId.substr(0, row.consoleId.find(':'));
        for (size_t i = 0; i < dr->anchors.size(); i++)
            if (dr->anchors[i].id == base) return (int)i;
        if (const Anchor* a = dr->find(base))
            for (size_t i = 0; i < dr->anchors.size(); i++)
                if (&dr->anchors[i] == a) return (int)i;
        return 100000;
    };
    std::stable_sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) { return order(a) < order(b); });
    return rows;
}

// The pad with the codes a game gets from it, behind Linux's thimsy-padd. PadModel's evdev codes are the
// ones Nano reads, which undoes ABXY Swap for its own menus; Linux's emulators read what padd sends: the
// button after ABXY Swap (its Android keycode already is) and then Button Remap, whose codes are
// gammapad's (XInput's: 307 the left button, 308 the top one). givenByPrint: the four face buttons first give
// each other's (Merger::setPrinted).
PadModel asGamesSee(const PadModel& pad, const std::string& remap) {
    PadModel m = pad;
    m.sends.clear();
    for (const auto& s : pad.sends) {
        if (s.first.kind == Input::kEvKey && standardPhysOf(s.first.code) != Phys::kCount &&
            pad.input(s.second, Input::kKey).kind == Input::kKey)
            continue;   // given again below, from its keycode
        const StandardButton* button = nullptr;
        for (const StandardButton& b : kStandardButtons)
            if (s.first == Input::key(b.keycode)) button = &b;
        if (!button) {
            addSend(&m, s.first, s.second);
            continue;
        }
        const Phys p = pad.givenByPrint ? swappedPhys(s.second) : s.second;
        const int rule = evdevOf(PadCodes::XInput, button->phys);
        const int to = toStandard(PadCodes::XInput, remapCode(remap, rule));
        addSend(&m, Input::evKey(to), p);
        for (const StandardButton& b : kStandardButtons)
            if (b.evdev == to) addSend(&m, Input::key(b.keycode), p);
    }
    return m;
}

// The axes of the pad rules' code space (NanoPadTransform.h) and the controls that move them.
struct RuleAxis { int code; Phys neg, pos; };
const RuleAxis kRuleAxes[] = {
    {padxform::kAbsX, Phys::LLeft, Phys::LRight},     {padxform::kAbsY, Phys::LUp, Phys::LDown},
    {padxform::kAbsRX, Phys::RLeft, Phys::RRight},    {padxform::kAbsRY, Phys::RUp, Phys::RDown},
    {padxform::kAbsZ, Phys::kCount, Phys::L2},        {padxform::kAbsRZ, Phys::kCount, Phys::R2},
    {padxform::kAbsHat0X, Phys::DLeft, Phys::DRight}, {padxform::kAbsHat0Y, Phys::DUp, Phys::DDown},
};

// The axis a rule names on gammapad's virtual pad, in that space: its right stick is ABS_Z and ABS_RZ and
// its triggers ABS_BRAKE and ABS_GAS. ABS_RX and ABS_RY, the menu's Right Stick X and Y, are the right stick
// too (gammapad PadAxes.h ruleAxis).
int gammapadRuleAxis(int code) {
    switch (code) {
        case padxform::kAbsZ: return padxform::kAbsRX;
        case padxform::kAbsRZ: return padxform::kAbsRY;
        case padxform::kAbsBrake: return padxform::kAbsZ;
        case padxform::kAbsGas: return padxform::kAbsRZ;
    }
    return code;
}

// The right stick's own code on that pad, for a rule that names it ABS_RX or ABS_RY; -1 for any other. Of
// two Axis Remap or Axis to Button rules on the axis gammapad takes only the one with this code.
int gammapadOwnAxis(int code) {
    return code == padxform::kAbsRX ? padxform::kAbsZ : code == padxform::kAbsRY ? padxform::kAbsRZ : -1;
}

// Where D-pad Acts As pushes a stick while p alone is held (NanoDpadAxis.h): by position, as the pad services do.
padxform::Oriented orientedBy(Phys p, dpadaxis::Mode mode, dpadaxis::Faces faces) {
    padxform::Oriented o;
    int x = 0, y = 0;
    bool face = false;
    switch (p) {
        case Phys::DLeft: x = -1; break;
        case Phys::DRight: x = 1; break;
        case Phys::DUp: y = -1; break;
        case Phys::DDown: y = 1; break;
        case Phys::South: face = dpadaxis::faceDirection(BTN_SOUTH, faces, &x, &y); break;
        case Phys::East: face = dpadaxis::faceDirection(BTN_EAST, faces, &x, &y); break;
        case Phys::North: face = dpadaxis::faceDirection(BTN_NORTH, faces, &x, &y); break;
        case Phys::West: face = dpadaxis::faceDirection(BTN_WEST, faces, &x, &y); break;
        default: return o;
    }
    if (mode == dpadaxis::Mode::Dpad || (face && mode != dpadaxis::Mode::Both)) return o;
    if (face || mode == dpadaxis::Mode::Right) {
        o.rx = x;
        o.ry = y;
    } else {
        o.x = x;
        o.y = y;
    }
    return o;
}

// The pad as games get it through the pad settings that make one control give another: Analog to D-Pad,
// D-Pad to Analog, Axis Remap, Button to Trigger Axis, Axis to Button and the Passthrough Blacklist.
// Each control is pressed alone through the rules thimsy-padd and gammapad share (NanoPadTransform.h), and
// sends what the controls in the result send. pad has Button Remap already; a Button Combo Map leaves each
// of its buttons as it is (chordRows has a row for each combo), and an inverted or scaled stick is still that stick.
PadModel throughPadRules(const PadModel& pad, const ReaderEnv& env) {
    padxform::Config c = padxform::configFrom([&](const std::string& k) { return env.prop_(k); });
    c.invertLeft = c.invertRight = false;
    c.sensitivity = 0;
    c.remapButtons.clear();
    c.combos.clear();
    if (pad.viaGammapad) {
        std::map<int, int> axes;
        for (const auto& r : c.remapAxes)
            if (!c.remapAxes.count(gammapadOwnAxis(r.first)))
                axes[gammapadRuleAxis(r.first)] = gammapadRuleAxis(r.second);
        c.remapAxes = axes;
        for (auto& r : c.buttonAxes) r.axis = gammapadRuleAxis(r.axis);
        std::set<int> named;
        for (const auto& r : c.axisButtons) named.insert(r.axis);
        std::vector<padremap::AxisButton> buttons;
        for (auto r : c.axisButtons) {
            if (named.count(gammapadOwnAxis(r.axis))) continue;
            r.axis = gammapadRuleAxis(r.axis);
            buttons.push_back(r);
        }
        c.axisButtons = buttons;
    }
    // D-pad Acts As (CU-DPAD-AXIS) takes the built-in pad's d-pad, and with Both its face buttons, before these.
    const dpadaxis::Mode dpad = pad.dpadAxis;
    if (c.identity() && dpad == dpadaxis::Mode::Dpad) return pad;
    // gammapad's Axis to Button reads the pad's own axes only, never what Button to Trigger Axis sets: a trigger
    // and a button can change places (btn_axis 304:10 with axis_btn 10:304). thimsy-padd's reads both.
    padxform::Config forButtons = c;
    if (pad.viaGammapad) forButtons.axisButtons.clear();
    // A button that Button Remap made L2 or R2 is no trigger to the rules: it goes in as a stand-in for the key
    // (the code below 0) and becomes the key in the rules' own Button Remap step.
    c.remapButtons = forButtons.remapButtons = {{-BTN_TL2, BTN_TL2}, {-BTN_TR2, BTN_TR2}};
    // The buttons by gammapad's codes, which are Generic.kl's for the keycodes apps get on both builds.
    padxform::Caps caps;
    for (int code = BTN_A; code <= BTN_THUMBR; code++)
        if ((code != BTN_TL2 && code != BTN_TR2) || !pad.physFor(Input::key(genericKl(code))).empty())
            caps.keys.insert(code);
    // A trigger behind thimsy-padd is its key, also to the rules; gammapad's virtual pad has the axis.
    for (const RuleAxis& a : kRuleAxes)
        if (pad.viaGammapad || a.neg != Phys::kCount || !caps.keys.count(a.pos == Phys::L2 ? BTN_TL2 : BTN_TR2))
            caps.axes.insert(a.code);
    // What a control sends as an axis: all a direction does, and a trigger's pull (with the key Nano makes of it).
    const auto isAxisSend = [&](const std::pair<Input, Phys>& s) {
        if (s.second != Phys::L2 && s.second != Phys::R2)
            return physIsDpad(s.second) || physIsLStick(s.second) || physIsRStick(s.second);
        return s.first.kind == Input::kAxis || s.first.kind == Input::kEvAbs ||
               (s.first.kind == Input::kEvKey && pad.input(s.second, Input::kKey).none());
    };
    PadModel m = pad, more;   // more: what a control gives in another's place, after what each gives itself
    m.sends.clear();
    for (int i = 0; i < kPhysCount; i++) {
        const Phys p = (Phys)i;
        padxform::State in;
        bool axis = false;
        for (const auto& s : pad.sends) {
            if (s.second != p) continue;
            axis = axis || isAxisSend(s);
            for (int code : caps.keys)
                if (s.first == Input::key(genericKl(code)))
                    in.keys.insert((code == BTN_TL2 && p != Phys::L2) || (code == BTN_TR2 && p != Phys::R2) ? -code : code);
        }
        if (axis)
            for (const RuleAxis& a : kRuleAxes)
                if (caps.axes.count(a.code) && (p == a.neg || p == a.pos))
                    in.axes[a.code] = p == a.neg ? padxform::kNormMin : padxform::kNormMax;
        const padxform::Oriented stick = orientedBy(p, dpad, pad.faces);
        if (stick.any()) {
            in = padxform::State();
        }
        if (in.keys.empty() && in.axes.empty() && !stick.any()) {   // nothing the rules name
            for (const auto& s : pad.sends)
                if (s.second == p) addSend(&m, s.first, p);
            continue;
        }
        padxform::Pipeline rules;
        rules.setConfig(in.axes.empty() && !stick.any() ? forButtons : c);
        rules.setOriented(stick);
        const padxform::State out = rules.apply(in, 0, caps);
        for (int code : out.keys) {
            const bool own = in.keys.count(code) || in.keys.count(-code);
            const Input key = Input::key(genericKl(code));
            const std::vector<Phys> from = own ? std::vector<Phys>{p} : pad.physFor(key);
            const Input ev = from.empty() ? Input() : pad.input(from[0], Input::kEvKey);
            addSend(own ? &m : &more, key, p);
            addSend(own ? &m : &more, ev.none() ? Input::evKey(code) : ev, p);
            if ((code != BTN_TL2 && code != BTN_TR2) || caps.axes.count(code == BTN_TL2 ? padxform::kAbsZ : padxform::kAbsRZ))
                continue;
            // The trigger as a key: a reader may know it by its axis too.
            const Phys trigger = own ? p : code == BTN_TL2 ? Phys::L2 : Phys::R2;
            for (const auto& s : pad.sends)
                if (s.second == trigger && isAxisSend(s)) addSend(own ? &m : &more, s.first, p);
        }
        for (const RuleAxis& a : kRuleAxes) {
            const auto v = out.axes.find(a.code);
            if (v == out.axes.end() || v->second == 0) continue;
            const Phys q = v->second < 0 ? a.neg : a.pos;
            if (q == Phys::kCount) continue;
            bool sent = false;
            for (const auto& s : pad.sends) {
                if (s.second != q || !isAxisSend(s)) continue;
                addSend(q == p ? &m : &more, s.first, p);
                sent = true;
            }
            // gammapad's virtual pad has both sticks and triggers, whatever the handheld has; so has thimsy-padd's.
            int evdev = -1, android = -1;
            if (!sent && (pad.viaGammapad || stick.any()) && virtualAxis(q, &evdev, &android))
                addAxisSends(&more, android, evdev, v->second < 0 ? -1 : 1, p);
        }
    }
    for (const auto& s : more.sends) addSend(&m, s.first, s.second);
    return m;
}

}  // namespace

bool givenByPrint(const ReaderPaths& paths, const Context& ctx, const PadModel& pad) {
    return paths.facesByPrint && pad.readByPrint && ctx.emulator != "retroarch";
}

bool browserPhys(const ReaderEnv& env, const PadModel& pad, const std::string& c, std::vector<Phys>* out) {
    // thimsy-padd's Browser Mode knows buttons by position, whatever codes the pad in hand sends Nano
    // (browser.json's names are gammapad's, whose BTN_X is the left button and BTN_Y the top one).
    const bool byPosition = env.paths.browserPadAlways;
    // givenByPrint has the four change places once already: ABXY Swap over it puts them back.
    const bool faceSwap = byPosition && gamepadStateFrom([&](const std::string& k) { return env.prop_(k); }).swap !=
                                            pad.givenByPrint;
    static const std::pair<const char*, int> kEv[] = {
        {"BTN_A", BTN_A}, {"BTN_B", BTN_B}, {"BTN_X", BTN_X}, {"BTN_Y", BTN_Y}, {"BTN_TL", BTN_TL},
        {"BTN_TR", BTN_TR}, {"BTN_TL2", BTN_TL2}, {"BTN_TR2", BTN_TR2}, {"BTN_THUMBL", BTN_THUMBL},
        {"BTN_THUMBR", BTN_THUMBR}, {"BTN_START", BTN_START}, {"BTN_SELECT", BTN_SELECT}};
    if (c == "LSTICK") { for (Phys p : {Phys::LUp, Phys::LDown, Phys::LLeft, Phys::LRight}) out->push_back(p); return true; }
    if (c == "RSTICK") { for (Phys p : {Phys::RUp, Phys::RDown, Phys::RLeft, Phys::RRight}) out->push_back(p); return true; }
    if (c == "DPAD") { for (Phys p : {Phys::DUp, Phys::DDown, Phys::DLeft, Phys::DRight}) out->push_back(p); return true; }
    static const std::pair<const char*, Phys> kFace[] = {
        {"BTN_A", Phys::South}, {"BTN_B", Phys::East}, {"BTN_X", Phys::West}, {"BTN_Y", Phys::North}};
    for (const auto& e : kFace) {
        if (!byPosition || c != e.first) continue;
        const Phys p = faceSwap ? swappedPhys(e.second) : e.second;
        if (pad.has(p)) out->push_back(p);
        return pad.has(p);
    }
    for (const auto& e : kEv) {
        if (c != e.first) continue;
        // BrowserMode reads gammapad's codes, before Nano swaps them back.
        std::vector<Phys> ps = pad.physFor(Input::evKey(pad.swapped ? swapAbxy(e.second) : e.second));
        // The triggers reach BrowserMode as an axis or a button, whichever the pad has.
        if (ps.empty() && e.second == BTN_TL2) ps = {Phys::L2};
        if (ps.empty() && e.second == BTN_TR2) ps = {Phys::R2};
        out->insert(out->end(), ps.begin(), ps.end());
        return !ps.empty();
    }
    return false;
}

std::string browserHintText(const char* text, const ReaderEnv& env, const PadModel& pad) {
    std::string key[4];
    const char* const kControls[] = {"BTN_A", "BTN_SELECT", "BTN_TL2", "BTN_TR2"};
    for (int i = 0; i < 4; i++) {
        std::vector<Phys> ps;
        if (browserPhys(env, pad, kControls[i], &ps)) key[i] = physLabel(ps, pad);
    }
    char buf[512];
    snprintf(buf, sizeof(buf), text, key[0].c_str(), key[1].c_str(), key[2].c_str(), key[3].c_str());
    return buf;
}

MapResult build(const ReaderEnv& env, const Context& ctx, const PadModel& pad, const Catalog& cat) {
    MapResult r;
    r.ctx = ctx;
    r.padName = pad.name;
    if (ctx.kind == Context::kNone) return r;

    if (ctx.kind == Context::kBrowser) {
        r.console = "browser";
        r.consoleName = "Browser Controls";
        r.emulatorName = !ctx.browserLabel.empty()                            ? ctx.browserLabel
                         : ctx.browserPkg.rfind("net.slions.fulguris", 0) == 0 ? "Fulguris"
                         : ctx.browserPkg == "com.brave.browser"           ? "Brave"
                                                                           : ctx.browserPkg;
        r.source = Source::kConfig;
        // The layout of the pad in hand (CU-BROWSER-PADS); one with a stick missing opens in cursor mode.
        const browserpad::Layout layout = browserpad::layoutOf(pad.sticks);
        const bool cursorFirst = browserpad::startsInCursorMode(layout);
        for (const auto& b : cat.browser) {
            Row row;
            const bool own = ctx.browserNoBookmarks && !b.noBookmarks.empty();
            if (!own && b.action.empty()) continue;   // another browser's
            if (!b.layouts.empty() && !b.layouts.count(browserpad::name(layout))) continue;
            row.consoleName = own ? b.noBookmarks : b.action;
            if (!b.cursorAction.empty()) {
                row.note = (cursorFirst ? "Cursor mode off: " + row.consoleName : "Cursor mode: " + b.cursorAction);
                if (cursorFirst) row.consoleName = b.cursorAction;
            }
            // CU-BROWSER: on the low-memory device the tab rows do nothing; Cog has no bookmarks
            // on any Linux device. Greyed, with the reason, rather than hidden or lying.
            const bool tabRow = b.control == "BTN_TL" || b.control == "BTN_TR" ||
                                b.control == "BTN_THUMBL" || b.control == "BTN_THUMBR" ||
                                b.control == "BTN_SELECT+BTN_TL" || b.control == "BTN_SELECT+BTN_TR";
            const bool bookmarkRow = b.control == "BTN_Y" || b.control == "BTN_SELECT";
            const char* whyNot = nullptr;
            if (tabRow && !ctx.browserTabs) whyNot = "Not on this device";
            if (bookmarkRow && ctx.browserNoBookmarks && !own) whyNot = "Not in this browser";
            // "BTN_SELECT+BTN_TL": a chord; the row's buttons are its parts, in order.
            std::string rest = b.control;
            if (rest == "HOTKEY_COMBO") {   // the hotkey combo's buttons; no row when it is off
                const hkcombo::Combo combo = comboFor(env, pad);
                if (!combo.enabled) continue;
                rest = std::string(hkcombo::kButtons[combo.button[0]].evdev) + "+" + hkcombo::kButtons[combo.button[1]].evdev;
            }
            bool ok = true;
            std::vector<std::string> keys;
            while (!rest.empty()) {
                const size_t plus = rest.find('+');
                const std::string part = rest.substr(0, plus);
                std::vector<Phys> ps;
                if (!browserPhys(env, pad, part, &ps)) ok = false;
                keys.push_back(physLabel(ps, pad));
                row.phys.insert(row.phys.end(), ps.begin(), ps.end());
                rest = plus == std::string::npos ? std::string() : rest.substr(plus + 1);
            }
            if (!ok) continue;
            if (keys.size() > 1) {
                for (size_t i = 0; i < keys.size(); i++) row.keys += (i ? " + " : "") + keys[i];
            }
            if (whyNot) {   // in the buttons' place, as "Needs a motion sensor": the panel shows no note
                row.dim = true;
                row.keys = whyNot;
            }
            r.rows.push_back(row);
        }
        return r;
    }

    const ReadResult rr = readEmulator(env, ctx, cat);
    // What games get from the pad in hand, through the platform's pad service where one is at work.
    const bool padd = pad.axisHotkeys && !pad.viaGammapad;
    PadModel sent = padd ? asGamesSee(pad, env.prop_("persist.gammaos.gamepad.remap_btn")) : pad;
    if (padd || pad.viaGammapad) sent = throughPadRules(sent, env);
    // The game's labels (wiibmap53): its key, the user's labels (read once, by the reader when it
    // needed them), and whether they can be changed here.
    r.gameKey = !rr.gameKey.empty() ? rr.gameKey : labels::gameKey(env, ctx, &cat);
    labels::LabelMap user;
    if (sent.dpadAxis != dpadaxis::Mode::Dpad) r.headerNotes.push_back(dpadaxis::sentence(sent.dpadAxis, false));
    if (rr.userLabelsRead) user = rr.userLabels;
    else if (!r.gameKey.empty() && env.labelsFor) user = env.labelsFor(r.gameKey);
    r.labelsEditable = !r.gameKey.empty() && env.labelsWritable;
    r.labelsWhyNot = r.gameKey.empty() ? "Game not known: labels can't be set here" : r.labelsEditable ? "" : env.labelsWhyNot;
    r.console = rr.console.empty() ? ctx.systemId : rr.console;
    if (const std::string k = knownSystem(cat, r.console); !k.empty()) r.console = k;
    auto sit = cat.systems.find(r.console);
    const SystemArt* sa = sit == cat.systems.end() ? nullptr : &sit->second;
    r.consoleName = sa && !sa->name.empty() ? sa->name : r.console;
    r.drawing = rr.tableOnly ? std::string() : !rr.drawing.empty() ? rr.drawing : sa ? sa->drawing : std::string();
    const Drawing* dr = cat.drawing(r.drawing);
    if (!dr) r.drawing.clear();
    r.emulatorName = clipText(rr.emulatorName);
    r.source = rr.source;
    r.notMappedWhere = rr.notMappedWhere;
    for (const auto& n : rr.notes) r.notes.push_back(clipText(n));

    // Not mapped: every control of the drawing, unbound (dimmed, "—"), so the panel shows the
    // controller and what is still to be mapped rather than a bare drawing.
    if (rr.source == Source::kNotMapped && dr) {
        std::vector<EmuBind> anchors;
        for (const auto& a : dr->anchors) {
            if (a.kind == "dpad-dir") continue;   // the d-pad as one row
            EmuBind b;
            b.id = a.id;
            anchors.push_back(b);
        }
        r.rows = makeRows(anchors, dr, sa, sent, user);
    } else {
        r.rows = makeRows(rr.binds, dr, sa, sent, user);
    }
    for (const auto& v : rr.views) {
        MapView mv;
        mv.title = v.title;
        mv.drawing = v.drawing;
        auto vit = cat.systems.find(v.console);
        const SystemArt* vsa = vit == cat.systems.end() ? nullptr : &vit->second;
        const Drawing* vdr = cat.drawing(v.drawing);
        if (!vdr) mv.drawing.clear();
        mv.rows = makeRows(v.binds, vdr, vsa, sent, user);
        for (const auto& n : v.headerNotes) mv.headerNotes.push_back(clipText(n));
        r.views.push_back(mv);
    }

    // The header's lines (arcade_controls_plan.md §7.4, §7.6): the reader's, then for an arcade core
    // how to insert a coin and start (Select is the coin in all three cores), through the pad's own
    // labels, and, with more than one pad playing, that each pad is its own player.
    for (const auto& n : rr.headerNotes) r.headerNotes.push_back(clipText(n));
    if (rr.arcade) {
        const Row* coin = nullptr;
        const Row* start = nullptr;
        for (const char* id : {"btn-coin", "", "btn-select"})
            for (const auto& row : r.rows)
                if (!coin && row.consoleId == id && (*id || row.consoleName == "Coin")) coin = &row;
        for (const auto& row : r.rows)
            if (!start && (row.consoleId == "btn-start" || (row.consoleId.empty() && row.consoleName == "Start"))) start = &row;
        if (coin && start && !coin->phys.empty() && !start->phys.empty()) {
            char buf[256];
            snprintf(buf, sizeof(buf), "Insert a coin with %s, then press %s", physLabel(coin->phys, pad).c_str(),
                     physLabel(start->phys, pad).c_str());
            r.headerNotes.push_back(buf);
        }
        if (env.players >= 2)
            r.headerNotes.push_back("Each pad is its own player; its Select and Start are that player's Coin and Start");
    }

    for (const auto& h : rr.hotkeys) {
        std::string keys;
        bool ok = !h.chord.empty();
        for (const auto& in : h.chord) {
            const std::vector<Phys> ps = sent.physFor(in);
            if (ps.empty()) { ok = false; break; }   // a key the pad can't press is not shown
            keys += (keys.empty() ? "" : " + ") + pad.labelOf(ps[0]);
        }
        if (!ok) continue;
        if (h.hold) {
            char buf[160];
            snprintf(buf, sizeof(buf), "Hold %s", keys.c_str());
            keys = buf;
        }
        // Another input for the same action shares its row, as alternatives do in the controls.
        auto same = std::find_if(r.hotkeys.begin(), r.hotkeys.end(), [&](const HotkeyRow& x) { return x.action == h.action; });
        if (same == r.hotkeys.end()) r.hotkeys.push_back({keys, h.action});
        else if ((" / " + same->keys + " / ").find(" / " + keys + " / ") == std::string::npos) same->keys += " / " + keys;
    }
    return r;
}

std::map<std::string, std::string> profileActions(const std::string& profileJson) {
    std::map<std::string, std::string> out;
    njson::Value v;
    if (profileJson.size() > (1u << 20) || !njson::parse(profileJson, &v)) return out;
    if (const njson::Value* a = v.find("actions"); a && a->isObject())
        for (const auto& kv : a->obj)
            if (kv.second.isObject()) out[kv.first] = kv.second.getString("driver", "none");
    return out;
}

namespace {

// Button Combo Map (persist.gammaos.gamepad.combo_map): two buttons held together give the game a third.
// A row for each combo the pad in hand can press, "L3 + R3" and the button the game gets, by the names on
// the pad. Its codes are the pad rules' (XInput's), after ABXY Swap and Button Remap. Where a pad service
// is at work, and for player 1, as both services carry it out.
void comboRows(const ReaderEnv& env, const PadModel& pad, std::vector<HotkeyRow>* rows) {
    if ((!pad.viaGammapad && !pad.axisHotkeys) || slotFromDeviceName(env.dev.name) >= 2) return;
    const std::vector<padremap::Combo> combos = padremap::parseCombos(env.prop_(padxform::kComboMapKey));
    if (combos.empty()) return;
    const PadModel sent = pad.viaGammapad ? pad : asGamesSee(pad, env.prop_("persist.gammaos.gamepad.remap_btn"));
    // The button that gives code: its own one before one that Button Remap turned into it.
    auto buttonOf = [&](int code) {
        const std::vector<Phys> ps = sent.physFor(Input::key(genericKl(code)));
        const Phys own = standardPhysOf(toStandard(PadCodes::XInput, code));
        if (ps.empty()) return Phys::kCount;
        return std::find(ps.begin(), ps.end(), own) != ps.end() ? own : ps[0];
    };
    for (const padremap::Combo& c : combos) {
        const Phys a = buttonOf(c.first), b = buttonOf(c.second);
        if (a == Phys::kCount || b == Phys::kCount) continue;
        // The game gets the third button whether or not the pad has it (a trigger that is an axis, Home).
        Phys gives = buttonOf(c.emit);
        if (gives == Phys::kCount) gives = standardPhysOf(toStandard(PadCodes::XInput, c.emit));
        if (gives == Phys::kCount) continue;
        rows->push_back({pad.labelOf(a) + " + " + pad.labelOf(b), pad.labelOf(gives)});
    }
}

}  // namespace

bool menuDriverIsKey(const std::string& driver) {
    return driver.compare(0, 3, "key") == 0;   // key, key_toggle, key_hold, key_sequence
}

std::vector<HotkeyRow> chordRows(const std::map<std::string, std::string>& actions, const ReaderEnv& env,
                                 const PadModel& pad, const std::string& fn, bool tapIsBack,
                                 const std::string& emulatorName) {
    std::vector<HotkeyRow> rows;
    auto prop = [&](const char* k, const char* def) {
        const std::string v = env.prop_(k);
        return v.empty() ? std::string(def) : v;
    };
    auto on = [&](const char* k) { return hkcombo::boolValue(env.prop_(k), true); };   // as the hotkeys read them
    auto active = [&](const char* a) {
        auto it = actions.find(a);
        return it != actions.end() && it->second != "none";
    };
    if (on("persist.gammaos.hotkeys.enable")) {
        static const struct { const char* action; const char* prop; const char* def; const char* text; } kHot[] = {
            {"save_state", "persist.gammaos.hotkeys.save", "BUTTON_R1", "Save state"},
            {"load_state", "persist.gammaos.hotkeys.load", "BUTTON_L1", "Load state"},
            {"fast_forward", "persist.gammaos.hotkeys.fastforward", "BUTTON_R2", "Fast forward"},
            {"rewind", "persist.gammaos.hotkeys.rewind", "BUTTON_L2", "Rewind"},
            {"quit", "persist.gammaos.hotkeys.quit", "NONE", "Quit game"},
        };
        bool any = false;
        for (const auto& h : kHot) {
            if (!active(h.action)) continue;
            const Phys p = settingButton(prop(h.prop, h.def), pad);
            if (p == Phys::kCount) continue;
            rows.push_back({fn + " + " + pad.labelOf(p), h.text});
            any = true;
        }
        // The Disc Swap Button, by position like the Button Map Button.
        if (active("disc_next")) {
            const Phys p = settingButton(prop("persist.gammaos.hotkeys.disc", "FACE_WEST"), pad);
            if (p != Phys::kCount) {
                rows.push_back({fn + " + " + pad.labelOf(p), "Next disc"});
                any = true;
            }
        }
        // Whatever Hold to Quit says: that is the Quit Game Button's own 1 s.
        if (active("quit")) {
            char buf[160];
            snprintf(buf, sizeof(buf), "Hold %s for 3 s", fn.c_str());
            rows.push_back({buf, "Quit game"});
            any = true;
        }
        // D-pad Acts As, on a device that lacks a stick (the built-in pad's sticks are known only then).
        if (dpadaxis::offered(pad.sticks)) {
            static const struct { Phys p; dpadaxis::Mode mode; } kDirections[] = {
                {Phys::DLeft, dpadaxis::Mode::Left}, {Phys::DRight, dpadaxis::Mode::Right},
                {Phys::DUp, dpadaxis::Mode::Both}, {Phys::DDown, dpadaxis::Mode::Dpad}};
            for (const auto& d : kDirections)
                if (dpadaxis::allowed(d.mode, pad.sticks))
                    rows.push_back({fn + " + " + pad.labelOf(d.p), dpadaxis::sentence(d.mode, false)});
            any = true;
        }
        // The hotkey combo, named from the pad in hand. No row when it is off, the pad has neither pair, or Controller Bindings is off (the combo does nothing then).
        const hkcombo::Combo combo = comboFor(env, pad);
        if (any && combo.enabled && on("sys.gammaos.bindings.enabled")) {
            const Phys a = settingButton(hkcombo::kButtons[combo.button[0]].android, pad);
            const Phys b = settingButton(hkcombo::kButtons[combo.button[1]].android, pad);
            if (a != Phys::kCount && b != Phys::kCount)
                rows.push_back({pad.labelOf(a) + " + " + pad.labelOf(b), "Works in place of the function button for these"});
        }
        // L1 + R1 + Start + Select: the emulator's own menu, whatever the hotkey combo is.
        const auto menu = actions.find("menu");
        if (menu != actions.end() && menuDriverIsKey(menu->second) && !emulatorName.empty()
                && on("sys.gammaos.bindings.enabled")) {
            std::string keys;
            for (const char* b : {"BUTTON_L1", "BUTTON_R1", "BUTTON_START", "BUTTON_SELECT"}) {
                const Phys p = settingButton(b, pad);
                if (p == Phys::kCount) {   // the pad lacks one of them
                    keys.clear();
                    break;
                }
                keys += (keys.empty() ? "" : " + ") + pad.labelOf(p);
            }
            if (!keys.empty()) rows.push_back({keys, emulatorName + " Menu"});
        }
    }
    if (tapIsBack) {
        char buf[160];
        snprintf(buf, sizeof(buf), "Hold %s for 1 s", fn.c_str());
        rows.push_back({buf, "Quick Menu"});
    } else {
        rows.push_back({fn, "Quick Menu"});
    }
    rows.push_back({fn + " + " + pad.labelOf(Phys::Start), "Applications"});
    rows.push_back({fn + " + " + pad.labelOf(Phys::Select), "Shader on/off"});
    rows.push_back({fn + " + Volume", "Brightness"});
    const Phys bm = settingButton(prop("persist.gammaos.hotkeys.buttonmap", "FACE_SOUTH"), pad);
    if (bm != Phys::kCount) rows.push_back({fn + " + " + pad.labelOf(bm), "Button map"});
    comboRows(env, pad, &rows);
    return rows;
}

// ---- what Nano and PhoneWindowManager feed in ----

std::vector<PadSpec> padSpecsFromJson(const std::string& json) {
    std::vector<PadSpec> out;
    njson::Value v;
    if (json.size() > (1u << 20) || !njson::parse(json, &v) || !v.isObject()) return out;
    const njson::Value* pads = v.find("pads");
    if (!pads || !pads->isArray()) return out;
    for (const auto& p : pads->arr) {
        PadSpec s;
        if (p.isObject() && padSpecFromJson(njson::serialize(p), &s)) out.push_back(std::move(s));
    }
    return out;
}

std::vector<PadSpec> loadPadSpecsFrom(const std::string& dataDir) {
    std::string json;
    if (!readSmallFile(dataDir + "/pads.json", &json, 1u << 20)) return {};
    return padSpecsFromJson(json);
}

int slotFromDeviceName(const std::string& name) {
    const std::string prefix = "Thimsy Player ";
    if (name.compare(0, prefix.size(), prefix) != 0) return 0;
    const std::string rest = name.substr(prefix.size());
    if (rest.empty() || rest.size() > 2 || (rest.size() == 2 && rest[0] == '0')) return 0;
    int n = 0;
    for (char c : rest) {
        if (c < '0' || c > '9') return 0;
        n = n * 10 + (c - '0');
    }
    return n >= 1 && n <= 16 ? n : 0;
}

bool isSlotDevice(const DeviceId& dev) {
    return dev.vendor == 0x045e && dev.product == 0x0b13 && slotFromDeviceName(dev.name) != 0;
}

bool virtualPadTriggerKeys(const std::string& digitalTriggers, int vid, int pid) {
    // GetIntProperty(..., 0) != 0: a whole number in base 10, 16 (0x) or 8, else 0; "true" is 0, "2" is 1.
    bool digital = false;
    if (!digitalTriggers.empty()) {
        char* end = nullptr;
        errno = 0;
        const long long n = strtoll(digitalTriggers.c_str(), &end, 0);
        digital = errno == 0 && end != digitalTriggers.c_str() && *end == '\0' && n != 0;
    }
    // GamepadManager::readTriggerMode leaves the keys off only where Android's layout for the identity
    // takes the pad's trigger axes as its triggers (identityTriggersAreAxes). Nano cannot read the
    // device's key layouts, so, like Settings' GamepadTriggerTargets.padTriggerKeys, only the default
    // Xbox Wireless Controller (045e:0b13, Generic.kl) counts as axes only. That is the only identity
    // there is now (padmerge56 Q3: gammapad no longer reads device_vid / device_pid), so for a slot
    // the answer is digital_triggers alone; the identity arguments keep the rule whole for any other
    // caller (the Button Map is right through the node's key bits, NanoMenuButtonMap
    // probeVirtualTriggerKeys, the other callers through the settingButton fallback).
    return digital || vid != 0x045e || pid != 0x0b13;
}

GamepadState gamepadStateFrom(const std::function<std::string(const std::string&)>& prop) {
    GamepadState g;
    auto num = [&](const char* k, int def) {
        const std::string v = prop(k);
        if (v.empty()) return def;
        char* end = nullptr;
        const long n = strtol(v.c_str(), &end, 0);
        return end && *end == '\0' ? (int)n : def;
    };
    g.running = prop("init.svc.gammapad") == "running";
    const std::string swap = prop("persist.gammaos.gamepad.abxy_swap");
    g.swap = swap == "1" || swap == "true" || swap == "y" || swap == "yes" || swap == "on";
    g.remap = prop("persist.gammaos.gamepad.remap_btn");
    // Fixed slot identity (padmerge56 Q3); vid/pid/name keep their defaults.
    // Merge Controllers: the External Controllers sub-section's key, the older one until it is stored.
    g.merge = padmerge::mergeOn(prop);
    g.hideSource = num("persist.gammaos.gamepad.hide_source", 1) != 0;
    g.l2Key = g.r2Key = virtualPadTriggerKeys(prop("persist.gammaos.gamepad.digital_triggers"), g.vid, g.pid);
    return g;
}

PadModel padModelFor(const DeviceId& dev, const std::vector<PadSpec>& specs, const GamepadState& gp) {
    GamepadState off = gp;
    off.running = false;
    // A Bluetooth pad that tells no id is 0000:0000 with a name: a pad of its own, not the built-in one.
    const bool known = dev.vendor || dev.product || !dev.name.empty();
    // A slot device (or, for a caller with no name, the fixed identity while
    // gammapad runs): the built-in controls' model until padModelForSlot
    // resolves the slot's members. A raw pad that happens to share the
    // identity (an Xbox pad, named as itself) is its own model.
    if (known && gp.running && dev.vendor == gp.vid && dev.product == gp.pid && !specs.empty() &&
        (isSlotDevice(dev) || dev.name.empty()))
        return padModel(specs[0], gp);
    if (known) {
        for (const auto& s : specs)
            if (s.vendor == dev.vendor && s.product == dev.product) return padModel(s, off);
        PadSpec spec = standardPadSpec(dev);
        if (!dev.name.empty()) spec.name = dev.name;
        return padModel(spec, off);
    }
    if (specs.empty()) return padModel(standardPadSpec(dev), off);
    return padModel(specs[0], gp);
}

PadModel padModelForSlot(int player, const nanoslots::Slots& slots,
                         const std::vector<PadSpec>& specs, const GamepadState& gp,
                         int lastMemberId) {
    const std::vector<nanoslots::Member> members = nanoslots::membersOf(slots, player);
    if (members.empty() || specs.empty())
        return padModelFor(DeviceId{gp.vid, gp.pid, "Thimsy Player " + std::to_string(player), ""},
                           specs, gp);
    const nanoslots::Member* pick = nullptr;
    for (const auto& m : members)
        if (m.id == lastMemberId) pick = &m;
    if (!pick)
        for (const auto& m : members)
            if (!m.builtin) { pick = &m; break; }
    if (!pick) pick = &members.front();
    GamepadState state = gp;
    if (player >= 2) state.swap = false;   // ABXY Swap is player 1's only
    if (pick->builtin) return padModel(specs[0], state);
    for (const auto& s : specs)
        if (s.vendor == pick->vid && s.product == pick->pid) return padModel(s, state, false);
    DeviceId dev{pick->vid, pick->pid, pick->name, ""};
    PadSpec spec = standardPadSpec(dev);
    if (!pick->name.empty()) spec.name = pick->name;
    return padModel(spec, state, false);
}

int paddPlayerOf(const DeviceId& dev) {
    if (dev.vendor != 0x5448 || dev.product != 0x0001) return 0;
    return dev.name == "Thimsy Gamepad" ? 1 : slotFromDeviceName(dev.name);
}

DeviceId paddPlayerOne() {
    DeviceId dev;
    dev.vendor = 0x5448;
    dev.product = 0x0001;
    dev.name = "Thimsy Gamepad";
    return dev;
}

int takePaddTag(DeviceId* dev) {
    if (paddPlayerOf(*dev) == 0) return 0;
    const int tag = dev->descriptor == "ext" ? 2 : dev->descriptor == "builtin" ? 1 : 0;
    if (tag != 0) dev->descriptor.clear();
    return tag;
}

PadModel padModelForPadd(const DeviceId& dev, const nanoslots::Slots& slots,
                         const std::vector<PadSpec>& specs, const GamepadState& gp,
                         int lastMemberId, const std::function<std::string(int)>& printed) {
    PadModel m = padModelFor(dev, specs, gp);
    const std::vector<nanoslots::Member> members = nanoslots::membersOf(slots, paddPlayerOf(dev));
    const nanoslots::Member* pick = nullptr;
    for (const auto& it : members)
        if (it.id == lastMemberId) pick = &it;
    if (!pick)
        for (const auto& it : members)
            if (!it.builtin) { pick = &it; break; }
    if (!pick || pick->builtin) {
        if (!printed || (!pick && paddPlayerOf(dev) != 1)) return m;   // another player's device is no handheld's
        for (const StandardButton& b : kStandardButtons) {
            const std::string name = printed(b.evdev);
            if (!name.empty()) m.label[(int)b.phys] = name;
        }
        m.readByPrint = m.label[(int)Phys::South] == "B" && m.label[(int)Phys::East] == "A";
        return m;
    }
    const PadModel own = padModelFor(DeviceId{pick->vid, pick->pid, pick->name, ""}, specs, gp);
    m.id = own.id;
    m.name = own.name;
    m.drawing = own.drawing;
    for (int i = 0; i < kPhysCount; i++)
        if (!own.label[i].empty()) m.label[i] = own.label[i];
    return m;
}

int slotMemberByTag(const nanoslots::Slots& slots, int player, int tag) {
    for (const auto& m : nanoslots::membersOf(slots, player))
        if (m.builtin == (tag != 2)) return m.id;
    return -1;
}

int playersFromSlots(const nanoslots::Slots& slots) {
    return (int)nanoslots::playersWithMember(slots).size();
}


int buttonMapKeycode(const std::string& setting, const PadModel& m) {
    if (setting.rfind("FACE_", 0) != 0) return setting == "NONE" ? 0 : keycodeFromName(setting);
    const Phys p = settingButton(setting, m);
    if (p == Phys::kCount) return 0;
    const Input in = m.input(p, Input::kKey);
    return in.kind == Input::kKey ? in.code : 0;
}

int buttonMapEvdev(const std::string& setting, const PadModel& m) {
    const Phys p = settingButton(setting, m);
    if (p == Phys::kCount) return 0;
    const Input in = m.input(p, Input::kEvKey);
    return in.kind == Input::kEvKey ? in.code : 0;
}

int paddButtonEvdev(const std::string& setting, const PadModel& m, const GamepadState& gp) {
    const Phys p = settingButton(setting, m);
    const int rule = evdevOf(PadCodes::XInput, gp.swap ? swappedPhys(p) : p);   // Button Remap's code for it
    if (rule < 0) return buttonMapEvdev(setting, m);
    const int sent = toStandard(PadCodes::XInput, remapCode(gp.remap, rule));
    return gp.swap ? swapAbxy(sent) : sent;
}

namespace {

const std::pair<Phys, const char*> kFaceSettings[] = {
    {Phys::South, "FACE_SOUTH"}, {Phys::East, "FACE_EAST"}, {Phys::North, "FACE_NORTH"}, {Phys::West, "FACE_WEST"}};

// The Button Map row's options besides FACE_* (button_map_overlay_plan.md §1.2).
bool buttonMapTakesKeycode(const std::string& v) {
    static const char* const kOk[] = {"BUTTON_L1", "BUTTON_R1", "BUTTON_L2", "BUTTON_R2", "BUTTON_THUMBL", "BUTTON_THUMBR"};
    for (const char* k : kOk) if (v == k) return true;
    return false;
}

// value, which another row held, in the words of a row of the other kind; "" when it has none.
std::string inRowWords(const std::string& value, bool toButtonMap, const PadModel& m) {
    if (value == "NONE") return value;
    const Phys p = settingButton(value, m);
    if (toButtonMap) {
        if (value.rfind("FACE_", 0) == 0 || buttonMapTakesKeycode(value)) return value;
        for (const auto& f : kFaceSettings) if (f.first == p) return f.second;
        return std::string();
    }
    if (value.rfind("FACE_", 0) != 0) return value;
    if (p == Phys::kCount) return std::string();
    const Input in = m.input(p, Input::kKey);
    return in.kind == Input::kKey ? keycodeName(in.code) : std::string();
}

}  // namespace

std::vector<std::pair<int, std::string>> takeButton(const std::vector<ButtonRow>& rows, int row,
                                                    const std::string& value, const PadModel& m) {
    std::vector<std::pair<int, std::string>> out;
    if (row < 0 || row >= (int)rows.size() || value == "NONE") return out;
    const std::string old = rows[row].value;
    std::vector<ButtonRow> now = rows;   // the rows as they are once the change is made
    now[row].value = value;
    // The hotkeys first: ABXY Swap moves them (keycodes) and not the rows by position, so a hotkey and a
    // position row may have come to share a button. As at start (migrateButtonMap), the hotkey keeps it.
    for (const bool byPosition : {false, true}) {
        for (int i = 0; i < (int)rows.size(); i++) {
            if (i == row || rows[i].buttonMap != byPosition) continue;
            // Another row has v's button. A hotkey asks the hotkeys and the changed row only.
            auto held = [&](const std::string& v) {
                for (int j = 0; j < (int)now.size(); j++) {
                    if (j == i || (!byPosition && j != row && now[j].buttonMap)) continue;
                    if (sameButton(now[j].value, v, m)) return true;
                }
                return false;
            };
            const bool taken = sameButton(rows[i].value, value, m);
            // The changed row shared its old button with this one, and a hotkey was given it above.
            const bool left = byPosition && sameButton(rows[i].value, old, m) && held(rows[i].value);
            if (!taken && !left) continue;
            std::string give = inRowWords(old, byPosition, m);
            if (give.empty() || held(give)) give = "NONE";
            if (give == "NONE" && byPosition) {
                // The first face button no other row holds.
                for (const auto& f : kFaceSettings) {
                    if (!m.has(f.first) || held(f.second)) continue;
                    give = f.second;
                    break;
                }
            }
            now[i].value = give;
            out.push_back({i, give});
        }
    }
    return out;
}

ContextInputs menuContextInputs(const MenuFocus& f, Trigger trigger) {
    ContextInputs in;
    in.where = Where::kNanoMenus;
    in.trigger = trigger;
    if (f.modal || f.atCategories) return in;
    switch (f.item) {
        case MenuFocus::kSystem: in.focus = ContextInputs::kFocusSystem; break;
        case MenuFocus::kGame: in.focus = ContextInputs::kFocusGame; break;
        case MenuFocus::kRecent: in.focus = ContextInputs::kFocusRecent; break;
        case MenuFocus::kApp: in.focus = ContextInputs::kFocusAppRow; in.appPkg = f.appPkg; return in;
        case MenuFocus::kOther: in.focus = ContextInputs::kFocusOther; return in;
        case MenuFocus::kNoItem: return in;
    }
    in.systemId = f.systemId;
    in.coreSo = f.coreSo;
    in.launchPkg = f.launchPkg;
    if (f.item == MenuFocus::kGame && f.gameEmu) {
        in.coreSo = f.gameCoreSo;
        in.launchPkg = f.gamePkg;
    }
    if (f.item != MenuFocus::kSystem) in.romPath = f.romPath;
    return in;
}

void launchStateFrom(const std::function<std::string(const std::string&)>& prop, OverAppState* s,
                     const std::string& gameFile) {
    const std::string t = prop("sys.gammaos.nano.launch_time");
    s->launchSystem = prop("sys.gammaos.nano.launch_system");
    s->launchGame = prop("sys.gammaos.nano.launch_game");
    const size_t nl = gameFile.find('\n');
    if (s->launchGame.empty() && !t.empty() && nl != std::string::npos && gameFile.compare(0, nl, t) == 0)
        s->launchGame = gameFile.substr(nl + 1);
    s->launchCore = prop("sys.gammaos.nano.launch_game_core");
    s->launchApp = prop("sys.gammaos.nano.launch_app");
    s->launchRom = s->launchGame;
    if (s->launchSystem.empty() && s->launchGame.empty()) {
        s->launchCore = prop("sys.gammaos.nano.launch_core");
        s->launchRom = prop("sys.gammaos.nano.launch_rom");
    }
    char* end = nullptr;
    const long long v = t.empty() ? 0 : strtoll(t.c_str(), &end, 10);
    s->launchTime = end && *end == '\0' && v > 0 ? (int64_t)v : 0;
}

ContextInputs overAppContextInputs(const OverAppState& s) {
    ContextInputs in;
    in.where = Where::kOverGame;
    in.trigger = Trigger::kFunctionSouth;
    in.fgPkg = s.fgPkg;
    in.launchCore = s.launchCore;
    in.launchRom = s.launchRom;
    in.launchSystem = s.launchSystem;
    in.launchGame = s.launchGame;
    in.launchApp = s.launchApp;
    HistoryEntry h;
    if (!s.historyJson.empty() && parseContentHistory(s.historyJson, &h)) {
        const bool outsideNano = s.launchCore.empty();
        const bool newer = s.launchTime > 0 && s.historyMtime >= s.launchTime;
        if (outsideNano || newer) {
            in.historyNewer = true;
            in.historyCore = h.corePath;
            in.historyPath = h.path;
        }
    }
    return in;
}

int playersFrom(const std::vector<DeviceId>& gamepads, const GamepadState& gp) {
    if (gamepads.empty()) return 0;
    // Slot devices present: the players are the distinct slots (section
    // 12); a standby/idle slot has no device here and does not count.
    int slots = 0;
    bool seen[17] = {};
    for (const auto& d : gamepads)
        if (isSlotDevice(d)) {
            const int n = slotFromDeviceName(d.name);
            if (!seen[n]) { seen[n] = true; slots++; }
        }
    if (slots > 0) return slots;
    if (gp.running && gp.merge) return 1;
    int n = 0;
    for (const auto& d : gamepads)
        if (!(gp.running && d.vendor == gp.vid && d.product == gp.pid)) n++;
    return n;
}

// ---- translation ----

namespace {

bool isUiKey(const std::string& s) {
    static const std::set<std::string> keys = [] {
        std::set<std::string> k;
        for (const char* u : uiStrings()) k.insert(u);
        return k;
    }();
    return keys.count(s) != 0;
}

std::string trKey(const std::string& english, const Translator& tr) {
    if (!tr || !isUiKey(english)) return english;
    const char* t = tr(english.c_str());
    return t && *t ? std::string(t) : english;
}

// english matches a "...%s..." key (one or two %s): the key's translation with the arguments (each
// translated too). A translation may number its slots ("%2$s ... %1$s") to put them in its own order.
bool trFormat(const std::string& english, const Translator& tr, std::string* out) {
    size_t bestFixed = 0;
    std::string best;
    std::vector<std::string> bestArgs;
    for (const char* u : uiStrings()) {
        const std::string key = u;
        const size_t at = key.find("%s");
        if (at == std::string::npos) continue;
        const size_t at2 = key.find("%s", at + 2);
        if (key.find('%', (at2 == std::string::npos ? at : at2) + 2) != std::string::npos) continue;
        if (at2 != std::string::npos && key.find('%', at + 2) != at2) continue;
        const std::string pre = key.substr(0, at);
        const std::string post = key.substr((at2 == std::string::npos ? at : at2) + 2);
        const std::string mid = at2 == std::string::npos ? std::string() : key.substr(at + 2, at2 - at - 2);
        const size_t fixed = pre.size() + mid.size() + post.size();
        if (english.size() <= fixed + (at2 == std::string::npos ? 0 : 1)) continue;
        if (english.compare(0, pre.size(), pre) || english.compare(english.size() - post.size(), post.size(), post)) continue;
        std::vector<std::string> args;
        const size_t a0 = pre.size(), aEnd = english.size() - post.size();
        if (at2 == std::string::npos) {
            args.push_back(english.substr(a0, aEnd - a0));
        } else {
            const size_t m = mid.empty() ? std::string::npos : english.find(mid, a0 + 1);
            if (m == std::string::npos || m + mid.size() >= aEnd) continue;
            args.push_back(english.substr(a0, m - a0));
            args.push_back(english.substr(m + mid.size(), aEnd - m - mid.size()));
        }
        if (fixed < bestFixed || (best.size() && fixed == bestFixed)) continue;
        bestFixed = fixed;
        best = key;
        bestArgs = args;
    }
    if (best.empty()) return false;
    const char* t = tr ? tr(best.c_str()) : nullptr;
    std::string fmt = t && *t ? std::string(t) : best;
    for (size_t i = 0; i < bestArgs.size(); i++) {
        const std::string arg = translate(bestArgs[i], tr);
        const std::string numbered = "%" + std::to_string(i + 1) + "$s";
        size_t slot = fmt.find(numbered);
        size_t len = numbered.size();
        if (slot == std::string::npos) { slot = fmt.find("%s"); len = 2; }
        if (slot == std::string::npos) return false;
        fmt = fmt.substr(0, slot) + arg + fmt.substr(slot + len);
    }
    *out = fmt;
    return true;
}

// The drawings' sticks and D-pads (controllers.json) whose directions are no keys of their own. C-Stick is the
// printed name: only its direction is a word.
const char* const kDirected[] = {"Left D-pad", "Right D-pad", "Stick", "Circle Pad", "Analog nub", "Stick / disc",
                                 "C-Stick"};

bool isDirection(const std::string& word) { return isUiKey("Left stick " + word); }

// What the language puts after a name in "<name> Up": its word for the direction there, after a space or, in
// Japanese and Chinese, none.
std::string directionEnding(const std::string& name, const std::string& dir, const Translator& tr) {
    const std::string base = translate(name, tr), whole = translate(name + " " + dir, tr);
    if (whole.size() > base.size() && whole.compare(0, base.size(), base) == 0) return whole.substr(base.size());
    return " " + trKey(dir, tr);
}

// "Analog nub Up" (a drawing's name, or makeRows'): the name, then the ending of "Left stick Up".
bool trDirection(const std::string& english, const Translator& tr, std::string* out) {
    const size_t sp = english.rfind(' ');
    if (sp == std::string::npos) return false;
    const std::string name = english.substr(0, sp), dir = english.substr(sp + 1);
    if (std::find(std::begin(kDirected), std::end(kDirected), name) == std::end(kDirected)) return false;
    if (!isDirection(dir)) return false;
    *out = trKey(name, tr) + directionEnding("Left stick", dir, tr);
    return true;
}

}  // namespace

std::string translate(const std::string& english, const Translator& tr) {
    if (english.empty() || !tr) return english;
    if (isUiKey(english)) return trKey(english, tr);
    std::string out;
    if (trDirection(english, tr, &out)) return out;
    // Composed text: alternatives, then chords, then the badge's parts.
    for (const char* sep : {" \xC2\xB7 ", " / ", " + "}) {
        if (english.find(sep) == std::string::npos) continue;
        size_t i = 0;
        const size_t n = strlen(sep);
        while (true) {
            const size_t e = english.find(sep, i);
            out += translate(english.substr(i, e == std::string::npos ? std::string::npos : e - i), tr);
            if (e == std::string::npos) break;
            out += sep;
            i = e + n;
        }
        return out;
    }
    if (trFormat(english, tr, &out)) return out;
    return english;
}

std::string directionWord(const std::string& english, const Translator& tr) {
    const size_t sp = english.rfind(' ');
    const std::string dir = sp == std::string::npos ? english : english.substr(sp + 1);
    if (!isDirection(dir)) return std::string();
    if (sp == std::string::npos) return trKey(dir, tr);
    const std::string end = directionEnding(english.substr(0, sp), dir, tr);
    const size_t at = end.find_first_not_of(' ');
    return at == std::string::npos ? trKey(dir, tr) : end.substr(at);
}

const std::vector<const char*>& uiStrings() {
    static const std::vector<const char*> k = {
        // pad and rows
        "Bottom", "Right", "Top", "Left", "D-pad", "Left stick", "Right stick", "Up", "Down",
        "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right", "Left stick Up", "Left stick Down",
        "Left stick Left", "Left stick Right", "Right stick Up", "Right stick Down", "Right stick Left",
        "Right stick Right", "Home", "Keyboard %s", "Cursor mode: %s", "Cursor mode off: %s",
        // panel
        "Button Map", "Controls", "Hotkeys", "Browser Controls", "Console button", "Your controller",
        "Not mapped in %s", "Default mapping", "From your %s settings", "Per-game layout", "Close",
        "Table", "Drawing", "Page", "More", "Reading settings...",
        // the browser
        "Browser controls need Controller Enable (Settings > Gamepad Settings)",
        "Controller Bindings is off (Quick Menu)",
        "Enter", "Left click (hold to drag)", "Back", "Refresh", "Right click", "Bookmark this page", "Previous tab",
        "Next tab", "Right click (hold to drag)", "Close tab", "New tab", "Scroll", "Scroll up", "Scroll down",
        "Mouse cursor", "Arrow keys", "Move the cursor", "Address bar", "Bookmarks", "Cursor mode on/off", "Block ads on/off", "Mobile or desktop pages",
        "Passes through to the system (hotkeys, hold to quit)",
        // hotkeys
        "Save state", "Load state", "Fast forward", "Rewind", "Quit game", "Next disc", "Hold %s for 3 s", "Hold %s for 1 s", "Hold %s",
        "Works in place of the function button for these", "Quick Menu", "Applications", "Shader on/off",
        "Brightness", "Button map", "%s Menu",
        // the badge's notes, from the readers
        "Bound to %s", "Classic Controller binds not shown", "Core override: %s", "Folder override: %s",
        "Game override: %s", "Game profile: %s", "Game settings: %s", "Key map profile %s", "Macros not shown",
        "Joey64's controls file could not be read", "%s's settings file could not be read",
        "Mapping: %s", "No reader for %s",
        "Older mapping file (%s), defaults shown", "Pad profile: %s", "Profile: %s",
        "Profile %s not known, default profile shown", "Profile for this controller", "Profile for this model",
        "RetroPad layout (core not in the table)",
        "Settings file not readable by WatermelonDS, defaults shown",
        "Settings file not readable by YabaSanshiro 2, defaults shown", "3D pad mode not shown", "Left stick: %s mode",
        "Flycast's defaults for this pad", "This game may use its own mapping",
        "Right stick: %s mode", "This game may add its own keys", "Game remap: %s", "Folder remap: %s",
        "Core remap: %s", "Analog controller", "DualShock", "Buttons shifted clockwise (core option)", "Action",
        // the generic button names, and the readers' action and row names
        "Start", "Select", "Volume", "Hinge", "Another controller", "Move the pointer", "Left click", "Skip line",
        "Skip", "Game menu", "Pause", "Virtual keyboard", "Slow mouse", "Fast forward (hold)", "Pause menu",
        "Next state slot", "Previous state slot", "Reset", "Quit RetroArch", "Quit PPSSPP", "Quit Flycast",
        "RetroArch menu", "Flycast menu", "M64Plus menu", "hakuX menu", "ScummVM menu",
        "YabaSanshiro 2 menu", "Screenshot",
        "Close game", "Swap screens", "Next screen layout",
        // retropad.json's console controls and notes (printed letters and symbols stay as they are)
        "Previous audio mode", "Next audio mode", "(FDS) Next disk", "(FDS) Switch side", "(FDS) Disk side",
        "(FDS) Insert/eject", "(VS) Coin", "(VS) Coin 1", "(VS) Coin 2", "(Famicom) Microphone",
        "With RetroArch's fast-forward override only", "With the core's Turbo Enable option", "C-button mode (hold)",
        "Low battery", "6-button games", "6-button pad", "(ST-V) Test", "(ST-V) Service", "(ST-V) Coin",
        "Mode 2/6 switch", "Trigger", "Booster", "Left difficulty", "Right difficulty", "Left difficulty A",
        "Right difficulty A", "Left difficulty B", "Right difficulty B", "Color", "Black and white", "Keypad", "Mouse",
        "Rotate", "Turbo %s", "Solar sensor %s", "%s (hold R2)", "Fire %s", "Button %s",
        // the arcade layer (NanoButtonMapArcade): the badge's sources and the classes' words
        "MAME button profile", "Button profiles off (core option)", "Generic (game not in Thimsy's list)",
        "Light gun", "Steering wheel", "Spinner", "Trackball", "Twin stick", "Analog stick", "Needs a keyboard",
        "Not supported on a controller", "FinalBurn Neo's layout for this game",
        "Made for an earlier version of this core",
        // arcade: the games' frequent button names (ps3xmb/buttonmap/arcade_terms.txt, written by the
        // build repo's tools/arcade-inputs/merge.py terms; "Select", "Start", "Spinner", "Steering
        // wheel", "Trackball" and "Trigger" are listed above). Other names stay in English.
        "3x Kick", "3x Punch", "Accelerate", "Accelerator", "Attack", "Block", "Bomb", "Brake", "Brake Pedal",
        "Coin", "Fierce Punch", "Fire", "Forward Kick", "Gas Pedal", "Gear", "Gear Shift", "Guard", "Gun X", "Gun Y",
        "Jab", "Jab Punch", "Jump", "Kick", "Left/Right (Right Stick)", "Medium Kick", "Medium Punch", "Pedal",
        "Punch", "Reload", "Rotate Left", "Rotate Right", "Roundhouse Kick", "Run", "Service", "Short Kick", "Shot",
        "Special", "Stand", "Steering", "Stick", "Strong Kick", "Strong Punch", "Test", "Trackball X",
        "Trackball Y", "Up/Down (Right Stick)", "Weak Kick", "Weak Punch",
        // arcade phases 4 and 5: the panel's header notes, the drawings' new controls, the service
        // row, the badge's remap and MAME input sources
        "4-way stick", "2-way stick", "Spinner: left stick", "Aim: right stick",
        "Insert a coin with %s, then press %s",
        "Each pad is its own player; its Select and Start are that player's Coin and Start", "Throttle",
        "Service menu", "Thimsy's layout for this game", "From your remap file", "MAME input settings: %s",
        // build 44: the arcade terms used by 15 or more games of game classes (arcade_terms.txt, the
        // build repo's merge.py terms), after its CANON names
        "1st Gear", "2nd Gear", "3rd Gear", "4th Gear", "Aim Down", "Aim Up", "Aim X", "Aim Y", "Bet", "Block 2",
        "Blue", "Cancel", "Collect", "Deal", "Dial", "Face Left", "Face Right", "Foot Pedal", "Game Select",
        "Gear Down", "Gear Up", "Green", "Green Button", "Gun Trigger", "High Kick", "High Punch", "Hold",
        "Hook Left", "Hook Right", "Horn", "Hyperspace", "Lasers", "Left Stick Down", "Left Stick Fire",
        "Left Stick Thumb", "Left Stick Up", "Left/Right", "Low Kick", "Low Punch", "Machine Gun", "Magic",
        "Medium Attack", "Missile", "Nitro", "Paddle", "Pass", "Pick", "Play", "Red", "Red Button", "Reverse",
        "Right Stick Fire", "Right Stick Thumb", "Rotate (digital)", "Shift Down", "Shift Up", "Shoot",
        "Smart Bomb", "Special Weapon", "Stick X", "Stick Y", "Strong Attack", "Swing", "Throw", "Thrust", "Turbo",
        "Twist Left", "Twist Right", "Up/Down", "Use", "View 1", "View 2", "View 3", "View Change", "Vulcan",
        "Wailing", "Weak Attack", "Wheel",
        // build 44, plan §15.6: where the names come from (a header note), and the names of Thimsy's
        // own table (the build repo's tools/arcade-inputs/thimsy_names.tsv) not listed above
        "Button names from FinalBurn Neo", "Button names written by Thimsy",
        "Attack Left", "Attack Right", "Deflect", "Flap", "Force", "Grenade", "Heavy Kick", "Heavy Punch",
        "Heavy Slash", "Light Kick", "Light Punch", "Light Slash", "Loop", "Medium Slash", "Pepper", "Power-Up",
        "Smoke", "Taunt",
        // build 45: the arcade terms that reached 15 games with the cores of 2026-12-05
        // (arcade_terms.txt)
        "Boost", "VR1 (Red)", "VR2 (Blue)", "VR3 (Yellow)", "VR4 (Green)", "Weapon",
        // wiictl53: Dolphin's Wii Remote (its motions as rows, the extension and the way it is held),
        // the GameCube pad's view, and where to map an emulator that maps nothing ("Swing" is above)
        "Pointer", "Hide pointer", "Recenter pointer", "Shake", "Tilt", "Tilt modifier", "Nunchuk shake",
        "Nunchuk swing", "Nunchuk tilt", "Motion", "Motion sensor", "Needs a motion sensor", "Extension: %s",
        "Wii Remote held sideways", "Classic Controller", "Real Wii Remote (Bluetooth)", "GameCube pad",
        "Sideways on/off", "Upright on/off", "Sideways (hold)", "Upright (hold)", "Shown while %s held",
        "%s (toggle)", "Game not known: Dolphin's global settings shown", "Map it in %s",
        // wiibmap53: per-game labels (the "In game" column, edit mode and its box, why labels can't be
        // changed), the arcade rows' panel names, and a motion row split by what each part does
        "Edit labels", "Button labels", "In game", "For this game only", "Label for %s", "Reset all",
        "Reset all labels for this game?", "Done", "Default: %s", "Default: none", "Edit", "No", "Yes",
        "Game not known: labels can't be set here", "Put in the microSD card with your games to change labels",
        "Your labels file could not be read; nothing was changed", "Labels file is from a newer Thimsy; not changed",
        "The labels could not be saved", "In-game actions are for Thimsy's layout for this game",
        "Macro", "Analog control", "Extra button",
        // a browser row that does nothing here (CU-BROWSER)
        "Not on this device", "Not in this browser",
        // the first Xbox's two buttons known by their colour (controllers.json)
        "Black", "White",
        // the drawings' other names that are words, not print (controllers.json; tools/nano-tree/tests/
        // test_i18n.py lists the printed ones); with a direction, kDirected
        "Left D-pad", "Right D-pad", "Analog nub", "Circle Pad", "Touch screen", "Capture", "Left button", "Right button",
        "Upper left", "Upper right", "Lower left", "Lower right", "Upper fire", "Lower fire", "Left fire", "Right fire",
        "Left soft key", "Right soft key", "Select (centre)", "Stick / disc", "Wheel / middle",
        "Swing up", "Swing down", "Swing left", "Swing right", "Swing forward", "Swing back",
        "Tilt forward", "Tilt back", "Tilt left", "Tilt right",
        "Nunchuk swing up", "Nunchuk swing down", "Nunchuk swing left", "Nunchuk swing right",
        "Nunchuk swing forward", "Nunchuk swing back",
        "Nunchuk tilt forward", "Nunchuk tilt back", "Nunchuk tilt left", "Nunchuk tilt right",
    };
    return k;
}

}  // namespace bmap
}  // namespace android
