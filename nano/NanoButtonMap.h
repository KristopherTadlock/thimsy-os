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

// The button map (button_map_overlay_plan.md): which button of the pad in hand presses which button
// of the console being emulated. This file is the pure core: the pad model (physical button -> what
// an app or Nano receives, through gammapad and ABXY Swap), the context (what the chord is over),
// the art catalogue, and build(), which turns an emulator's bindings into labelled rows. The
// per-emulator readers are in NanoButtonMapReaders.cpp. No Android dependency: host-tested.
//
// User-visible text leaves this module in English, as the keys NanoI18n translates; the caller runs
// it through trDyn when it draws (uiStrings() lists every one).
#pragma once

#include <array>
#include <cstdint>
#include "NanoSlots.h"
#include "NanoBrowserPad.h"
#include "NanoDpadAxis.h"
#include <cstdlib>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace android {
namespace bmap {

// ---- the pad in hand ----

// A physical control, by position. The face buttons are where they sit, not what they print.
enum class Phys : uint8_t {
    South, East, North, West, L1, R1, L2, R2, L3, R3, Start, Select, Home,
    DUp, DDown, DLeft, DRight,
    LUp, LDown, LLeft, LRight,
    RUp, RDown, RLeft, RRight,
    kCount
};
constexpr int kPhysCount = (int)Phys::kCount;
const char* physId(Phys p);                          // "south", "l1", "dpad_up", "lstick_left" ...
bool physFromId(const std::string& id, Phys* out);
bool physIsDpad(Phys p);
bool physIsLStick(Phys p);
bool physIsRStick(Phys p);

// What a reader says an emulator binds, in the space the emulator reads it.
struct Input {
    enum Kind : uint8_t {
        kNone,
        kKey,     // Android keycode (what an app receives)
        kAxis,    // Android axis id, with dir +1 / -1
        kEvKey,   // Linux evdev key code (what Nano reads)
        kEvAbs,   // Linux evdev ABS code, with dir
        kOther,   // bound to something no pad sends (a keyboard key, a mouse): text says what
    };
    Kind kind = kNone;
    int code = 0;
    int dir = 0;
    std::string text;   // kOther only

    static Input key(int c) { Input i; i.kind = kKey; i.code = c; return i; }
    static Input axis(int c, int d) { Input i; i.kind = kAxis; i.code = c; i.dir = d; return i; }
    static Input evKey(int c) { Input i; i.kind = kEvKey; i.code = c; return i; }
    static Input evAbs(int c, int d) { Input i; i.kind = kEvAbs; i.code = c; i.dir = d; return i; }
    static Input other(const std::string& t) { Input i; i.kind = kOther; i.text = t; return i; }
    bool none() const { return kind == kNone; }
    bool operator==(const Input& o) const {
        return kind == o.kind && code == o.code && dir == o.dir && text == o.text;
    }
};

// Android constants used by the readers and the pad model.
namespace akey {
enum : int {
    kBack = 4, kDpadUp = 19, kDpadDown = 20, kDpadLeft = 21, kDpadRight = 22, kDpadCenter = 23,
    kEnter = 66, kEscape = 111,
    kButtonA = 96, kButtonB = 97, kButtonC = 98, kButtonX = 99, kButtonY = 100, kButtonZ = 101,
    kL1 = 102, kR1 = 103, kL2 = 104, kR2 = 105, kThumbL = 106, kThumbR = 107,
    kStart = 108, kSelect = 109, kMode = 110,
};
}
namespace aaxis {
enum : int { kX = 0, kY = 1, kZ = 11, kRX = 12, kRY = 13, kRZ = 14, kHatX = 15, kHatY = 16,
             kLTrigger = 17, kRTrigger = 18, kGas = 22, kBrake = 23 };
}
// Android keycode name (without KEYCODE_) <-> number, for the names settings and props store.
int keycodeFromName(const std::string& name);        // "BUTTON_A" -> 96, "F2" -> 132; 0 when unknown
std::string keycodeName(int keycode);                // the reverse; "" when unknown
std::string keyboardKeyText(int keycode);            // "F2", "Space", "Esc"; "" when not a keyboard key

// The device that pressed the chord: sys.gammaos.nano.bmap_dev, or EVIOCGID / EVIOCGNAME.
struct DeviceId {
    int vendor = 0, product = 0;
    std::string name, descriptor;
};
// A USB or Bluetooth id's hex digits, all of S; -1 when it is anything else.
inline int parseHex(const std::string& s) {
    if (s.empty() || s.size() > 8) return -1;
    char* end = nullptr;
    const long v = strtol(s.c_str(), &end, 16);
    return end && *end == '\0' && v >= 0 ? (int)v : -1;
}
// "<vendor hex>:<product hex>:<descriptor>:<name>" (the name may hold ':'). False when malformed. Inline, as
// Linux's ButtonMapPaths.cpp reads the same key without this unit's readers.
inline bool parseDeviceId(const std::string& s, DeviceId* out) {
    // vendor:product:descriptor:name; the name is the rest and may hold ':'.
    const size_t a = s.find(':');
    if (a == std::string::npos) return false;
    const size_t b = s.find(':', a + 1);
    if (b == std::string::npos) return false;
    const size_t c = s.find(':', b + 1);
    DeviceId d;
    d.vendor = parseHex(s.substr(0, a));
    d.product = parseHex(s.substr(a + 1, b - a - 1));
    if (d.vendor < 0 || d.product < 0 || d.vendor > 0xffff || d.product > 0xffff) return false;
    if (c == std::string::npos) {
        d.descriptor = s.substr(b + 1);
    } else {
        d.descriptor = s.substr(b + 1, c - b - 1);
        d.name = s.substr(c + 1);
    }
    if (d.name.size() > 256 || d.descriptor.size() > 128) return false;
    *out = d;
    return true;
}

// gammapad's settings, read once per open (persist.gammaos.gamepad.*, init.svc.gammapad).
struct GamepadState {
    bool running = false;            // init.svc.gammapad == running
    bool swap = false;               // abxy_swap
    std::string remap;               // remap_btn: "from:to,..." Linux codes, after the swap
    // The slot identity, fixed (padmerge56 Q3): slot N is "Thimsy Player N"
    // at 045e:0b13. The old device_vid/device_pid/device_name properties are
    // not read any more.
    int vid = 0x045e, pid = 0x0b13;
    std::string name = "Thimsy Player 1";
    bool merge = true, hideSource = true;  // merge: Merge Controllers (NanoPadMerge.h's keys, OA-77)
    // The virtual device has the BTN_TL2 / BTN_TR2 key (virtualPadTriggerKeys: digital_triggers != 0, the
    // old behaviour; the identity is fixed now, so it never decides; NanoMenuButtonMap probes the
    // node's real key bits). Off by default: like a real Xbox pad, the triggers reach apps only as the
    // LTRIGGER/BRAKE and RTRIGGER/GAS axes.
    bool l2Key = false, r2Key = false;
    // With gammapad stopped, the platform's hotkeys still take L2 and R2 from a pad whose triggers are
    // axes only (nanoseam::axisTriggerHotkeys: Linux's padd does, Android has nothing that would).
    // That is also the platform where padd stands in front of every pad with no gammapad running: games
    // get its buttons after ABXY Swap and Button Remap, and its hotkeys go by position after the swap.
    bool axisHotkeys = false;
};

// Whether gammapad gives the virtual device BTN_TL2 / BTN_TR2, from what it reads when it makes it:
// persist.gammaos.gamepad.digital_triggers as GetIntProperty(..., 0) != 0 (so "2" is on and "true" is
// off), and the identity: only the default 045e:0b13 drops them. Every slot has that identity (the
// old device_vid / device_pid properties are retired, padmerge56 Q3), so GamepadState always passes it.
bool virtualPadTriggerKeys(const std::string& digitalTriggers, int vid, int pid);

// One physical pad as its maker built it, from the device table (the other half of HOTKEYS.md,
// Devices) or from the Linux gamepad convention for a pad with no entry. Nothing here knows any
// particular handheld: the caller says which pad it is.
struct PadSpec {
    std::string id, name, drawing;   // drawing: "" for none
    int vendor = 0, product = 0;
    bool motionSensor = false;       // "motionSensor": the handheld has a gyroscope apps can read
    struct Button {
        Phys phys = Phys::South;
        std::string label;           // as printed: "B", "Cross", "L1"
        int evdev = -1;              // the raw evdev code
        int android = 0;             // the Android keycode its key layout gives (gammapad off)
        int gammapadLinux = -1;      // the code gammapad's key layout makes of it (-1: = evdev)
    };
    std::vector<Button> buttons;
    struct Axis {                    // a stick axis, the hat, a trigger
        Phys neg = Phys::kCount, pos = Phys::kCount;   // kCount: that half sends nothing
        int evdev = -1;              // ABS code
        int android = -1;            // Android axis id (its key layout)
        std::string posLabel;        // printed name of the positive half (a trigger: "LT")
    };
    std::vector<Axis> axes;
};
// {"id","name","drawing","vendor":"484b","product":"1101","buttons":[{"phys":"south","label":"B",
//  "linux":305,"android":"BUTTON_A"}],"axes":[{"neg":"dpad_left","pos":"dpad_right","linux":16,
//  "android":"HAT_X"}]}. False when it does not parse or has no buttons.
bool padSpecFromJson(const std::string& json, PadSpec* out);
// A pad that follows the Linux gamepad convention (BTN_SOUTH is the bottom button, Android's layouts
// by position), labelled as its maker prints it: Xbox (045e), PlayStation (054c), Switch Pro (057e),
// else generic ("Bottom", "Right" ...).
PadSpec standardPadSpec(const DeviceId& dev);

// The pad as an app (Android keycodes and axes) and as Nano (evdev) receive it now. A trigger with an
// axis and no key still sends BTN_TL2 / BTN_TR2 in the evdev space: Nano makes that key from the axis
// itself (NanoTriggerKeys.h, 50% press, 37.5% release).
struct PadModel {
    std::string id, name, drawing;
    bool motionSensor = false;       // PadSpec.motionSensor
    bool viaGammapad = false;
    bool axisHotkeys = false;        // GamepadState.axisHotkeys
    bool swapped = false;            // gammapad swapped this pad's face buttons (Nano undoes the swap)
    // Linux: thimsy-padd's device with the handheld's own Nintendo print in hand (padModelForPadd). The
    // codes here are the ones apps get, while Nano reads its bottom and right buttons by their print.
    bool readByPrint = false;
    // The emulator of the map gets these four buttons by that print, as an Xbox pad's (givenByPrint).
    bool givenByPrint = false;
    // D-pad Acts As (NanoDpadAxis.h), the built-in pad's only: the device's sticks (both: not offered, no hotkey
    // rows) and the mode in use.
    dpadaxis::Sticks sticks;
    dpadaxis::Mode dpadAxis = dpadaxis::Mode::Dpad;
    dpadaxis::Faces faces = dpadaxis::Faces::Diamond;   // where its four face buttons lie (device.json's face_layout)
    std::array<std::string, kPhysCount> label{};   // printed names ("" when the pad lacks it)
    std::array<bool, kPhysCount> present{};
    std::vector<std::pair<Input, Phys>> sends;     // every Input the pad can send -> its button

    std::vector<Phys> physFor(const Input& in) const;   // every button that sends it (may be none)
    bool has(Phys p) const { return present[(int)p]; }
    // What p sends in a space (kKey, kAxis, kEvKey, kEvAbs); kNone when it sends none there.
    Input input(Phys p, Input::Kind space) const;
    std::string labelOf(Phys p) const;           // printed label, else a generic name
};
// The pad in hand. source: the physical pad (with gammapad on, the pad merged into the virtual
// one). With gammapad running, its face buttons are given by position (the built-in pad's are by
// print, so they are swapped; builtIn false: another pad's already are, so they are not) and swapped
// again by ABXY Swap, then go through remap_btn and reach apps through the virtual device's layout
// (Generic.kl); stopped, the swap does nothing. The kEvKey codes are what Nano's menus read
// (nanoabxy::unswap): the bottom and right buttons by the pad's own print, so an Xbox pad's bottom button
// is BTN_A and the built-in pad's BTN_B; the top and left ones by position, BTN_NORTH and BTN_WEST.
PadModel padModel(const PadSpec& source, const GamepadState& gp, bool builtIn = true);

// The chord's button for the device: the Android keycode PhoneWindowManager sees, and the evdev
// code Nano reads. 0 when the pad has no bottom button.
int southKeycode(const PadModel& m);
int southEvdev(const PadModel& m);

// The physical button a setting names: FACE_SOUTH/EAST/NORTH/WEST by position, a BUTTON_* (or
// other keycode name) by what sends it on this pad. BUTTON_L2 / BUTTON_R2 name the triggers on a pad
// whose triggers are axes only (PhoneWindowManager's hotkeys get them from gammapad's Thimsy Trigger
// Keys device). kCount when none.
Phys settingButton(const std::string& value, const PadModel& m);
// Two settings name the same physical button (FACE_SOUTH and BUTTON_A collide with gammapad off).
bool sameButton(const std::string& a, const std::string& b, const PadModel& m);
// Button Map Button at start: if a hotkey already holds its button, the first free face button
// (south, east, north, west). Returns the value to store; *log says what moved ("" when nothing).
std::string migrateButtonMap(const std::string& current, const std::vector<std::string>& hotkeys,
                             const PadModel& m, std::string* log);

// ---- when the chord opens the map ----

enum class Trigger : uint8_t {
    kFunctionSouth,      // Anbernic (the device's function button) + the bottom button
    kComboSouth,         // Start + Select, or the hotkey combo, + the bottom button
};
enum class Where : uint8_t {
    kNanoMenus,          // Nano's own menus, any theme, the overlay raised as the launcher
    kOverGame,           // over a running game or app (PhoneWindowManager)
};
// Decided 2026-11-13: Anbernic + bottom works everywhere; the hotkey combo (or Start + Select) +
// bottom only in Nano's menus (in a game it is a common in-game combination).
bool triggerOpens(Trigger t, Where w);
// The map over a game is the Quick Menu's kind of overlay: it blocks the game's input and, as the
// Quick Menu does, pauses the game (OA-71; the overlay's one hold, NanoOverlayPause.h). Gammapad is
// never turned on for it.
constexpr bool kPausesGame = true;
constexpr bool kBlocksGameInput = true;
constexpr bool kTurnsOnGammapad = false;

// The browser list is always shown; when gammapad's BrowserMode is not running it is greyed with
// one line saying what to turn on.
enum class BrowserState : uint8_t { kActive, kNeedsControllerEnable, kBindingsOff };
// always: the platform's own pad service runs Browser Mode with no Controller Enable to turn on
// (ReaderPaths::browserPadAlways).
BrowserState browserState(bool gammapadRunning, bool bindingsEnabled, bool always = false);
const char* browserHint(BrowserState s);   // "" when active

// ---- the art and data ----

struct Anchor {
    std::string id, name, kind, side;   // side: "w", "e", "n", "s"
    float x = 0, y = 0, r = 0;          // centre and radius, viewBox units
    float lx = 0, ly = 0;               // the art's label point
};
struct Drawing {
    std::string id, file;               // file relative to the art folder ("svg/snes.svg")
    float vb[4] = {0, 0, 1000, 1000};   // viewBox
    float labelBounds[4] = {0, 0, 1000, 1000};
    float aspect = 1.0f;
    bool dynamicLabels = false;         // keyboards: label only the mapped keys
    std::vector<Anchor> anchors;
    std::map<std::string, std::string> aliases;   // btn-l3 -> stick-l
    const Anchor* find(const std::string& id) const;   // aliases followed
};
struct SystemArt {
    std::string name, drawing, alt;
    std::map<std::string, std::string> names;   // anchor id -> the name this console prints
};
// A RetroArch core's RetroPad -> console table (retropad.json).
struct CoreMap {
    std::string core, library;          // .so basename, its library_name (config folder names)
    std::vector<std::string> systems;   // Nano system ids it plays; the first is its default
    std::string drawing;
    bool perGame = false;               // fbneo, MAME: the game names its own buttons
    // RetroPad id ("b", "a", "l2", "lstick", "rstick" ...) -> console button: an anchor id, else text.
    std::map<std::string, std::string> map;
    std::map<std::string, std::string> notes;
    struct Variant {
        int device = -1;                          // input_libretro_device_p1, -1 any
        std::string option, value;                // a core option, "" any
        std::string drawing;                      // "" keeps the core's
        std::map<std::string, std::string> map;   // overrides ("" removes)
        std::string note;
    };
    std::vector<Variant> variants;
    std::vector<std::string> optionKeys;          // core options the variants read
};
struct BrowserRow {
    std::string control;      // "BTN_A", "BTN_TL", "LSTICK", "DPAD", "START", "SELECT+BTN_TL" ...
    std::string action;       // English
    std::string cursorAction; // in cursor mode, "" = same
    std::string noBookmarks;  // the action in a browser without bookmarks (Linux's Cog), "" = same; a row
                              // with this one only is that browser's alone
    std::set<std::string> layouts;   // browserpad::name of the layouts that have the row, empty = all
};
struct Catalog {
    std::map<std::string, Drawing> drawings;
    std::map<std::string, SystemArt> systems;     // Nano systems and Daijishou platforms
    std::map<std::string, CoreMap> cores;
    std::vector<BrowserRow> browser;
    std::string browserBookmarkCtrlB;             // package prefix that bookmarks with Ctrl+B
    const Drawing* drawing(const std::string& id) const;
    const CoreMap* core(const std::string& core) const;
};
// controllers.json (the art), retropad.json and browser.json. False when controllers.json does not
// parse; the other two may be empty.
bool loadCatalog(const std::string& controllersJson, const std::string& retropadJson,
                 const std::string& browserJson, Catalog* out);
// The same from the installed folders (/data/system/nano_xmb/... checked first on the device).
bool loadCatalogFrom(const std::string& artDir, const std::string& dataDir, Catalog* out);

// ---- context ----

struct ProfileRef {   // a hotkey profile: id and packages (mods/hotkeys/*.json)
    std::string id;
    std::vector<std::string> packages;
};
struct ContextInputs {
    Where where = Where::kNanoMenus;
    Trigger trigger = Trigger::kFunctionSouth;
    // In Nano's menus: what has focus.
    enum Focus : uint8_t { kFocusNone, kFocusSystem, kFocusGame, kFocusRecent, kFocusAppRow, kFocusOther };
    Focus focus = kFocusNone;
    std::string systemId;      // romDir ("snes"); "androidgames" is the Android apps playlist
    std::string coreSo;        // the player's RetroArch core .so (path or basename), "" for an app
    std::string launchPkg;     // the player's app
    std::string romPath;
    std::string appPkg;        // a row in Applications
    // Over an app.
    std::string fgPkg;
    std::string launchCore, launchRom, launchSystem, launchGame;   // sys.gammaos.nano.launch_*
    std::string launchApp;     // sys.gammaos.nano.launch_app: the app Nano launched last
    bool historyNewer = false; // content_history.lpl's newest entry is newer than the launch
    std::string historyCore, historyPath;
    // Both.
    std::string browserPkgs;   // persist.gammaos.gamepad.browser_pkgs ("" = the platform default)
    // That default: "" is gammapad's (Brave, Fulguris); a platform that lists its browsers itself
    // (Emulators::browsers, Linux) passes their packages, comma-separated, and their names.
    std::string defaultBrowserPkgs;
    std::map<std::string, std::string> browserLabels;   // package -> the name the platform lists
    bool browserTabs = true;         // Cap::BrowserTabs: false greys the tab rows (CU-BROWSER)
    bool browserNoBookmarks = false; // Linux's Cog: Select greyed "Not in this browser", Y its own action
    std::vector<ProfileRef> profiles;
    // The system whose games are PortMaster ports (ReaderPaths::portsSystem): a game of it with no
    // profile is emulator "portmaster". "" (Android): none is.
    std::string portsSystem;
};
struct Context {
    enum Kind : uint8_t { kNone, kGame, kBrowser };
    Kind kind = kNone;
    std::string systemId;     // "" when unknown; a second system of a platform ("psx_2") is the first
    std::string emulator;     // hotkey profile id: "retroarch", "ppsspp", "dolphin" ..., "" for an
                              // app with none (its console's drawing, no reader)
    std::string package;
    std::string core;         // RetroArch core basename ("snes9x"), else ""
    std::string romPath;
    std::string browserPkg;
    // Over an app Nano did not launch (or launched with no record of the game): the game it plays is
    // not known, only the emulator (Dolphin then shows Wii Remote 1, with the GameCube pad a view).
    bool gameUnknown = false;
    // The ROM's own system for its labels' key (wiibmap53, NanoButtonLabels.h gameKey): the game list's
    // folder (romDir) it was launched or opened from, so Game Options and the running game agree. A
    // multi-system core's drawing system (systemId: the core's first system once RetroArch's history is
    // newer than the launch, "genesis" for a Game Gear game) is not the game's. "" = systemId.
    std::string keySystem;
    std::string browserLabel;   // the platform's name for browserPkg ("" = Brave/Fulguris by package)
    bool browserTabs = true;
    bool browserNoBookmarks = false;
};
Context resolveContext(const ContextInputs& in, const Catalog& cat);
// Whether two ROM paths name the same file as RetroArch and Nano write them: /sdcard, /storage/self/primary
// and the lists' /data/media/0 are /storage/emulated/0, a card's /mnt/media_rw/X is /storage/X, and an
// archive member ("x.zip#a.bin") is its archive.
bool sameRomPath(const std::string& a, const std::string& b);
// Whether the Quick Menu over what has focus gets its "Button Map" row (wiibmap53): a game (Nano's
// launch with its package in front), an emulator's app (a profile names its package),
// or a browser the map covers (browserPkgs and defaultBrowserPkgs as in ContextInputs). Not over other
// apps, where the map only says "Nothing to map here".
bool quickMenuMapRow(bool focusIsGame, const std::string& fgPkg, const std::vector<ProfileRef>& profiles,
                     const std::string& browserPkgs, const std::string& defaultBrowserPkgs = std::string());
// A system id as the catalogue knows it: itself, else the first of its ROM-folder aliases it has
// (systems made from the emulator catalogue are named by its platform, "ws", or by their folder,
// "gamecube"). "" when it knows none.
std::string knownSystem(const Catalog& cat, const std::string& systemId);
// The core's own id for a system (one of cm.systems, by the same aliases); "" when it plays none.
std::string coreSystem(const CoreMap& cm, const std::string& systemId);
// The nearest folder above the file at path that is(name) takes, its name in lowercase; "" for none.
std::string nearestFolder(const std::string& path, const std::function<bool(const std::string&)>& is);
std::string coreFromSo(const std::string& soPath);   // ".../snes9x_libretro_android.so" -> "snes9x"
bool packageMatches(const std::string& entry, const std::string& pkg);   // gammapad's rule (NanoPackageMatch.h)
bool isBrowserPackage(const std::string& list, const std::string& pkg,
                      const std::string& defaults = std::string());
std::string defaultSystemFor(const std::string& emulator);   // ppsspp -> psp ...
// RetroArch's content_history.lpl: its newest entry. False when malformed or empty.
struct HistoryEntry { std::string path, corePath, coreName; };
bool parseContentHistory(const std::string& json, HistoryEntry* newest);

// ---- what the overlay shows ----

struct Row {
    std::string consoleId;    // anchor id, "anchor:dir" for one direction of a stick, or "" (text)
    std::string consoleName;  // English generic names, console prints as is
    std::vector<Phys> phys;   // physical buttons on the pad in hand
    std::string offPad;       // bound to what this pad does not have ("Keyboard F2")
    std::string keys;         // a chord, as its buttons' labels ("Select + L1"); "" = phys
    std::string note;
    bool dim = false;         // shown greyed: bound to what this handheld lacks (a motion sensor), or the
                              // action is not on this device or browser (CU-BROWSER)
    // Per-game labels (wiibmap53, NanoButtonLabels.h): the row's stable id (never shown: a Dolphin key
    // "Buttons/A", "Shake", an arcade "button2", else the anchor id or "name:<English name>"), other ids
    // that are the same control ("Classic/Triggers/L-Analog"), Thimsy's shipped label for it (an arcade
    // game's button name, a Wii game's action) and the user's own. The user's wins.
    std::string control;
    std::vector<std::string> aliases;
    std::string labelDefault;
    std::string labelUser;
    bool labelTranslatable = false;   // labelDefault is looked up in the user's language (an arcade name)
    const std::string& label() const { return labelUser.empty() ? labelDefault : labelUser; }
    bool unbound() const { return phys.empty() && offPad.empty(); }
};
// Another view of the same game (Dolphin's GameCube pad in a Wii game that has it plugged in): the
// panel's view button goes through the main drawing, these, then the table.
struct MapView {
    std::string title;        // English ("GameCube pad"): the view button's word for it
    std::string drawing;
    std::vector<Row> rows;
    std::vector<std::string> headerNotes;
};
struct HotkeyRow {
    std::string keys;         // "Anbernic + R1", "Select + R2"
    std::string action;       // English
};
enum class Source : uint8_t { kConfig, kDefaults, kUnknown, kNotMapped };
struct MapResult {
    Context ctx;
    std::string console;       // system id shown
    std::string consoleName;   // "SNES"
    std::string emulatorName;  // "RetroArch Snes9x"
    std::string drawing;       // drawing id, "" = table only
    std::vector<Row> rows;
    Source source = Source::kUnknown;
    std::string notMappedWhere;   // kNotMapped: where to map ("Settings > GameCube Input")
    std::vector<std::string> notes;
    // Lines under the badge (arcade_controls_plan.md §7.4, §7.6): the game's stick and panel notes
    // ("4-way stick", "Needs a keyboard"), the coin hint, the other players' note. English keys.
    std::vector<std::string> headerNotes;
    std::vector<HotkeyRow> hotkeys;
    std::vector<MapView> views;   // more views ("" none)
    std::string padName;
    bool browserGreyed = false;
    std::string browserHint;
    // Per-game labels (wiibmap53): the game's key in the labels file ("" not known: nothing to edit),
    // whether the user can change them here, and why not (English; "" when they can).
    std::string gameKey;
    bool labelsEditable = false;
    std::string labelsWhyNot;
};
// The label of a row's physical buttons on the pad in hand ("B", "D-pad", "B / L1"); "—" unbound.
std::string physLabel(const std::vector<Phys>& phys, const PadModel& m);
// What the row says for "Your controller": its chord, its buttons, what it is bound to off the pad, or "—".
std::string rowKeys(const Row& row, const PadModel& m);

// Where the readers find the emulators' files on this platform (nanoseam::buttonMapPaths fills it,
// nano/platform/seams/ButtonMapPaths.h; docs/linux/DECISIONS.md CU-BMAP). Every field left empty or
// unset means Android's places and spaces, the readers' own constants: the firmware's fill leaves it so.
struct ReaderPaths {
    // Paths are read as they are named: no Android storage mapping (/storage/emulated/0 at
    // /data/media/0, a card's /storage/<id> at /mnt/media_rw/<id>) and no Move Emulator Files links
    // (Linux, where /storage is the data partition).
    bool plainPaths = false;
    // ---- RetroArch ----
    std::string raLaunchConfig;   // the retroarch.cfg the launches pass ("": NanoMenu::retroarchConfigFile)
    std::string raConfigDir;      // rgui_config_directory "default" ("": Android's RetroArch/config)
    // The autoconfig folder RetroArch reads ("": joypad_autoconfig_dir, "default" Android's app
    // folder). Set, it wins over retroarch.cfg's joypad_autoconfig_dir: the platform's launches pass
    // it in an append config (Linux: padd's /run/thimsy/input/autoconfig, CU-BMAP-2).
    std::string raAutoconfigDir;
    // The joypad driver the platform's launches set ("": retroarch.cfg's input_joypad_driver, else
    // "android"). Set, it wins over retroarch.cfg's, as raAutoconfigDir does.
    std::string raJoypadDriver;
    std::string raCoreDir;        // the cores the launches load ("": Android's app folder)
    std::string raCoreSuffix;     // a core's file name after its name ("": "_libretro_android.so")
    // Whether that core file is installed, where the file system alone cannot say (Linux: a core on the games
    // drive is mounted for a launch only); unset: the file is looked for.
    std::function<bool(const std::string&)> raCoreThere;
    std::string raSavesDir;       // savefile_directory "default" ("": Android's RetroArch/saves)
    std::string raHistory;        // content_history.lpl when playlist_directory is "default"
    // A folder with one file per core, named as the core, whose first word is the upstream commit the
    // installed core was built from. With raCoreSuffix set, the "Made for an earlier version of this
    // core" note compares it with the arcade table's #upstream commit (the table's #soSize is
    // Android's build); a core with no such file gets no note.
    std::string raCoreCommitDir;
    // A path as RetroArch's settings name it ("~/.config/retroarch/config") -> the file; unset: as is.
    std::function<std::string(const std::string&)> raRaw;
    // The pad RetroArch's udev driver and SDL's joystick read as player 1 (Thimsy Gamepad): its keys
    // and absolute axes, each in ascending code order. The udev driver and SDL number buttons and
    // axes from them (padd's core/Mappings.h), so a config's "3" names a key only through this list.
    std::vector<int> padKeys, padAbs;
    // That pad's identity, for RetroArch's autoconfig match; unset (Android): the pad in hand.
    DeviceId padDev;
    // ---- the standalones ----
    // They read pads through SDL's game controller, whose buttons are positions (padd's SDL mapping
    // names BTN_SOUTH "a"); false: Android's key codes and axes.
    bool sdlPads = false;
    std::string ppssppMemstick;   // PPSSPP's memory stick ("": Android's)
    std::string scummvmIni;       // ScummVM's settings file ("": the Android app's)
    // The handheld has no stick, so ScummVM's D-pad moves its pointer too (gpl/patches/scummvm 0001).
    bool scummvmDpadPointer = false;
    std::string yabasanshiro2Keymap;  // YabaSanshiro 2's keymap_v2.json (its Linux frontend, SDL
                                      // button names); "": the Android app's keymap and codes
    std::string flycastHome;      // Flycast's config folder (emu.cfg, mappings/); "": the Android app's
    // A second Flycast mappings folder read after the user's (the package's system mappings);
    // "": none.
    std::string flycastSystemMappings;
    std::string m64Cfg;           // Mupen64Plus' mupen64plus.cfg ("": not this emulator's Linux build)
    std::string m64DataDir;       // its shared data folder (InputAutoCfg.ini)
    // SeedlessDS's data folder, which holds shared_prefs/keymap.xml and seedless_config.xml ("": the
    // Android app's /data/data/com.seedlessds.app; Linux: its definition's config.home, parity-17).
    std::string seedlessData;
    // With SeedlessDS's _AnalogTriggers on, a trigger whose key code (104/105) has a DS key or a
    // function is only that, and L/R while its code has neither (its Linux program). false: the
    // Android app, whose trigger axes always press L/R (DECISIONS.md CU-SEEDLESS-LINUX-4).
    bool seedlessBoundTriggerIsNoShoulder = false;
    // Joey64's files folder, which holds controls/ (all.json, games/, hotkeys.json); "": the Android
    // app's /data/data/com.joeysretro.joey64/files. Its files carry Android key codes on both builds
    // (the fork's shared core), so readJoey64 is one reader that ignores sdlPads (CU-JOEY64-LINUX-3).
    std::string joey64Files;
    // hakuX's files folder, which holds controllers.json; "": the Android app's. Its Linux build names
    // SDL's buttons and axes there, where Android's names key codes (CU-HAKUX-LINUX-3).
    std::string hakuxFiles;
    // ---- the browser ----
    // Browser Mode is thimsy-padd's: it runs whenever Controller Bindings is on (there is no Controller
    // Enable), and it reads the buttons by position after ABXY Swap. false: gammapad's.
    bool browserPadAlways = false;
    // The handheld whose own A, B, X and Y thimsy-padd gives by their print to every program but RetroArch
    // (the RG ARC on Linux, CU-ARCD-LABELS-1; core/PadClass.h's facesByPrint). false: by position.
    bool facesByPrint = false;
    // The system whose games are PortMaster ports, each a launch script with its .gptk ("": none).
    std::string portsSystem;
};

// Readers are declared in NanoButtonMapReaders.h; build() calls the one for ctx.emulator.
struct ReaderEnv {
    std::string root;                                          // "" on the device
    DeviceId dev;                                              // the pad in hand
    std::function<std::string(const std::string&)> prop;       // system properties ("" unset)
    // The retroarch.cfg the launches pass (NanoMenu::retroarchConfigFile, on the card when RetroArch's
    // folder is there); "" for RetroArch's default.
    std::string raConfig;
    // The arcade cores' per-game tables (NanoButtonMapArcade.h): Nano's first of
    // /data/system/nano_xmb/buttonmap/arcade and /system/etc/nano_xmb/buttonmap/arcade; "" for no
    // arcade layer. A real path, not under root.
    std::string arcadeDir;
    // Pads that are players of their own now (Nano counts the connected pads; gammapad's Merge
    // Controllers makes them one); 0 when unknown. Two or more add the arcade panel's
    // note that each pad's Select and Start are its player's Coin and Start.
    int players = 0;
    // The handheld's own controller has L3 and R3 (devkeys::Map::stickClicks): the hotkey combo's rule.
    bool stickClicks = true;
    // Whether the remap file at devicePath with this text is Thimsy's own (its record in the
    // ownership sidecar, NanoOwnedFiles.h, still matches: nanoarcade::ownsRemap, with `settings` the
    // game's RetroArch settings as layered, retroarch.cfg and its overrides); unset: none is.
    std::function<bool(const std::string& devicePath, const std::string& text,
                       const std::map<std::string, std::string>& settings)>
        ownedRemap;
    // This platform's places for the emulators' files; default: Android's.
    ReaderPaths paths;
    // Per-game labels (wiibmap53, NanoButtonLabels.h): the user's labels of a game key (unset: none),
    // whether Nano can write them now, and why not
    // (English: the library's card is out). wiiDataDir: Thimsy's Wii table (games.json and profiles/,
    // dolwii::kDataDir on the device; "" reads no shipped Wii actions).
    std::function<std::map<std::string, std::string>(const std::string& gameKey)> labelsFor;
    bool labelsWritable = false;
    std::string labelsWhyNot;
    std::string wiiDataDir;
    std::string prop_(const std::string& k) const { return prop ? prop(k) : std::string(); }
};
// Whether the emulator of ctx, or the browser, gets the pad in hand's A, B, X and Y by their print:
// PadModel::givenByPrint, for build and chordRows.
bool givenByPrint(const ReaderPaths& paths, const Context& ctx, const PadModel& pad);
// The buttons of PAD that a control of browser.json is ("BTN_A", "DPAD" ...); false when PAD has none.
bool browserPhys(const ReaderEnv& env, const PadModel& pad, const std::string& control, std::vector<Phys>* out);
// The hint of the browser controls (browserpad::hint, translated) with the names printed on PAD's buttons.
std::string browserHintText(const char* text, const ReaderEnv& env, const PadModel& pad);
MapResult build(const ReaderEnv& env, const Context& ctx, const PadModel& pad, const Catalog& cat);

// The universal and fixed chords for the hotkeys section, then a row for each Button Combo Map combo (its
// action is the button the game gets). actions: the profile's action -> driver
// ("none" leaves it out). functionLabel: the device's function button ("Anbernic"). tapIsBack: the
// button is Back doubling as the function button, whose tap stays Back and whose 1 s hold opens the
// Quick Menu (devkeys::backRelease); a caller whose Back tap opens its own menu passes false.
// emulatorName: the profile's name, for the row of L1 + R1 + Start + Select ("Dolphin Menu"), where the
// profile's "menu" action is a key Thimsy sends. RetroArch's own setting has its row from its reader.
std::vector<HotkeyRow> chordRows(const std::map<std::string, std::string>& actions,
                                 const ReaderEnv& env, const PadModel& pad,
                                 const std::string& functionLabel, bool tapIsBack = false,
                                 const std::string& emulatorName = std::string());
// A profile's "menu" action with this driver is what Thimsy's L1 + R1 + Start + Select sends: a key.
bool menuDriverIsKey(const std::string& driver);
std::map<std::string, std::string> profileActions(const std::string& profileJson);

// ---- what Nano and PhoneWindowManager feed in (phases 3-5) ----

// The handheld's own pads (ps3xmb/buttonmap/pads.json, {"pads": [<padSpecFromJson object>...]}).
// The first is the built-in pad, the one gammapad's virtual device stands for.
std::vector<PadSpec> padSpecsFromJson(const std::string& json);
std::vector<PadSpec> loadPadSpecsFrom(const std::string& dataDir);   // <dataDir>/pads.json
// gammapad's settings from the properties (persist.gammaos.gamepad.*, init.svc.gammapad); prop
// returns "" for an unset property. Numbers as gammapad reads them (decimal or 0x hex).
GamepadState gamepadStateFrom(const std::function<std::string(const std::string&)>& prop);
// The pad that sent an event: the built-in pad by its own codes (gammapad grabs it while running),
// gammapad's virtual device as the built-in pad through gammapad (swap, remap_btn, Generic.kl), any
// other pad by the Linux convention and its own labels, one with a name and no id (0000:0000) too. An
// unknown device (no bmap_dev: no id and no name) is the built-in pad as apps see it now.
// The chords (Button Map, Switch Screen) take their wanted code from this model, not
// from padModelForSlot: nanoabxy::modelCode names every pad's face buttons by position in the built-in
// pad's codes, whichever of the slot's members pressed. For thimsy-padd's device, which has codes of its own,
// they take paddButtonEvdev's.
PadModel padModelFor(const DeviceId& dev, const std::vector<PadSpec>& specs, const GamepadState& gp);

// padmerge56 (section 12): "Thimsy Player N" -> N (1..16), else 0; and
// whether dev is that slot device (the name at the fixed identity).
int slotFromDeviceName(const std::string& name);
bool isSlotDevice(const DeviceId& dev);

// The pad model of a slot, from its members in the slots file: the member
// whose id is lastMemberId when it is one of them (slot 1's two members are
// told apart by the MSC_SERIAL tag of the last event, section 12:
// slotMemberByTag), else an
// external member (the pad in hand), else the built-in controls (specs[0]).
// ABXY Swap applies to player 1 only. No member: padModelFor's fallback.
PadModel padModelForSlot(int player, const nanoslots::Slots& slots,
                         const std::vector<PadSpec>& specs, const GamepadState& gp,
                         int lastMemberId = -1);
// The member of a slot a source tag stands for (nanoabxy::sourceTag): 2 an
// external member (two of them on one number cannot be told apart: the
// first), 1 or 0 (no face button yet) the built-in controls. -1: none.
int slotMemberByTag(const nanoslots::Slots& slots, int player, int tag);

// Linux: which player's device of thimsy-padd's dev is ("Thimsy Gamepad" 1, "Thimsy Player <N>" 2 to 16, at
// 5448:0001); 0 for any other device.
int paddPlayerOf(const DeviceId& dev);
// Player 1's device of thimsy-padd, as bmap_dev and its node name it.
DeviceId paddPlayerOne();
// Which of player 1's pads thimsy-padd says pressed the chord: bmap_dev's descriptor is "ext" for an external
// pad and "builtin" for the handheld's own controls (the slots file's words). As a source tag (slotMemberByTag):
// 2, 1, or 0 for any other device or word. The word is taken off dev: a padd device has no descriptor, and
// the readers compare it with the one an emulator saved.
int takePaddTag(DeviceId* dev);
// Its pad model: the codes are the device's own (padModelFor: one layout, whatever pad is behind it); the
// names on the buttons and the drawing are the external member's in hand, picked as padModelForSlot
// picks it (lastMemberId; slotMemberByTag). The built-in controls, or player 1's device with no external
// pad: padModelFor's, with the names printed gives (the handheld's button that sends a gamepad.rst code ->
// what is printed on it, "" for one it does not know; nanoseam::builtInButtonLabel).
PadModel padModelForPadd(const DeviceId& dev, const nanoslots::Slots& slots,
                         const std::vector<PadSpec>& specs, const GamepadState& gp,
                         int lastMemberId = -1, const std::function<std::string(int)>& printed = nullptr);

// Players with a member connected (standby/idle slots and waiting pads do
// not count), from the slots file.
int playersFromSlots(const nanoslots::Slots& slots);
// How many players the connected pads make (ReaderEnv.players): with gammapad running and Merge
// Controllers on they are its one virtual pad; otherwise each pad is a player, gammapad's virtual
// device (its vid:pid) not counted beside the pads it stands for.
int playersFrom(const std::vector<DeviceId>& gamepads, const GamepadState& gp);

// The codes a Button Map Button value arrives as from this pad: an Android keycode for
// PhoneWindowManager (ThimsyDeviceKeys.buttonMapKeycode is the same), an evdev code for Nano.
// FACE_* is by position; a keycode name is that keycode, and for evdev the code of the
// button sending it. 0 when the setting is NONE or (evdev) the pad lacks the button.
int buttonMapKeycode(const std::string& setting, const PadModel& m);
int buttonMapEvdev(const std::string& setting, const PadModel& m);
// The evdev code for thimsy-padd's device of player 1 (m: its padModelFor), which sends a button after ABXY
// Swap and Button Remap at Nano's home too: the code sent, with the swap undone as nanoabxy::unswap undoes
// it. So the button is the one at that position whatever the remap, as padd takes it over a game.
int paddButtonEvdev(const std::string& setting, const PadModel& m, const GamepadState& gp);

// Two hotkeys can't share a button (Settings > Gamepad Settings > Hotkeys). rows: every button row's
// current value; the Button Map row holds FACE_* or BUTTON_* and the hotkey rows Android keycode
// names, compared as the physical buttons they are (FACE_SOUTH is BUTTON_A with gammapad off).
// Setting rows[row] to value: the rows that held the same button and the value each takes now, the
// changed row's old button in that row's own words (a FACE_* becomes the keycode it sends, a face
// keycode its FACE_*). A button the Button Map row can't take (a D-pad direction) leaves it the first
// face button no hotkey holds. Two rows on one button (a hotkey on the right button, then ABXY Swap
// switched on: it is the bottom one now, the Button Map's) never both move to the same button: the
// hotkey takes the old one and the Button Map row a free face button.
struct ButtonRow { std::string value; bool buttonMap = false; };
std::vector<std::pair<int, std::string>> takeButton(const std::vector<ButtonRow>& rows, int row,
                                                    const std::string& value, const PadModel& m);

// What has focus in Nano's menus (any theme), as plain values the caller reads off its menu.
struct MenuFocus {
    bool modal = false;           // a dialog, option menu, keyboard, viewer or player is over the menu
    bool atCategories = false;    // DSi / Minima: the category carousel itself has the focus
    enum Item : uint8_t { kNoItem, kSystem, kGame, kRecent, kApp, kOther };
    Item item = kNoItem;
    std::string systemId;         // the item's system (a game's, a recent entry's): its romDir
    std::string coreSo, launchPkg;   // the system's player, or the recent entry's
    std::string romPath;
    bool gameEmu = false;         // Game Options > Emulator set for this game: these replace the system's
    std::string gameCoreSo, gamePkg;
    std::string appPkg;           // kApp: the row's package
};
// The context inputs for a chord in the menus; trigger is the chord pressed.
ContextInputs menuContextInputs(const MenuFocus& f, Trigger trigger);

// Over an app (the overlay raised by qs_summon=3): what the caller read from the properties and
// RetroArch's content_history.lpl. launchTime and historyMtime are seconds since the epoch, 0 unknown.
struct OverAppState {
    std::string fgPkg;
    std::string launchCore, launchRom, launchSystem, launchGame;   // sys.gammaos.nano.launch_*
    std::string launchApp;        // sys.gammaos.nano.launch_app
    int64_t launchTime = 0;       // sys.gammaos.nano.launch_time
    std::string historyJson;      // "" when unreadable
    int64_t historyMtime = 0;
};
// The launch fields from the properties: the game record setLaunchGame keeps for the app Nano
// launched last (launch_system, launch_game, launch_game_core), else, with no record (a Quick
// Resume boot), launch_core and launch_rom. gameFile: the text of the file setLaunchGame writes
// for a ROM path too long for launch_game (NanoMenuUtils.h kLaunchGameFile), taken only when its
// first line is this launch's launch_time.
void launchStateFrom(const std::function<std::string(const std::string&)>& prop, OverAppState* s,
                     const std::string& gameFile = std::string());
// RetroArch writes content_history.lpl when content loads, so an entry at least as new as Nano's
// launch (or any entry, for RetroArch started outside Nano) names the core running now.
ContextInputs overAppContextInputs(const OverAppState& s);
constexpr const char* kContentHistoryPath =
    "/storage/emulated/0/RetroArch/playlists/builtin/content_history.lpl";

// The text the panel shows, in the user's language. tr is trDyn: only the strings uiStrings() lists
// are looked up (a console's printed "A" or "L2" is never a key), and composed text is
// translated by its parts: "Core remap: Snes9x.rmp" through "Core remap: %s", "Select + L1" and
// "D-pad / Left stick" part by part. Text no key matches is returned as it is.
using Translator = std::function<const char*(const char*)>;
std::string translate(const std::string& english, const Translator& tr);
// Only the direction of a control's English name, as the language says it in the whole name: "Up" for
// "Right D-pad Up" (a chip that stands at the D-pad's arrow). From the English name, as a translation need
// not have a space before the direction. "" for a name with none.
std::string directionWord(const std::string& english, const Translator& tr);

// Every English string this module and NanoButtonMapArt can show, for the translation pass.
const std::vector<const char*>& uiStrings();

}  // namespace bmap
}  // namespace android
