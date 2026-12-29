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

// DS and 3DS screen profiles (dslayout53, ds_layouts_plan.md "Build 53: screen profiles"). One shared
// description of the layouts for WatermelonDS, SeedlessDS and Azahar:
//  - five arrangements (Single, Stacked, Stacked Big + Little, Side by Side, Side by Side Big +
//    Little), a separate Swap Top and Bottom, "Auto" (the big + little arrangement for the
//    screen's shape) and "Emulator's own" (Nano writes nothing);
//  - the geometry: pure maths on the window's width and height and the console's screen sizes (DS
//    256x192 + 256x192, 3DS 400x240 + 320x240), done once per launch, never per frame;
//  - the choice per system and per game (/data/system/nano_screen_layouts.json);
//  - each app's settings text for a profile (WatermelonDS layouts.json entries, one exact-pixel
//    variant per size Thimsy can run at; SeedlessDS's own layouts, or its six screen nudges for the
//    stacked ones it does not have; Azahar's own presets with one proportion, or a Custom layout where
//    its presets cannot fill the screen);
//  - the launch step (run), which writes them only while the app holds what Nano last wrote, records
//    every write in the ownership sidecar (NanoOwnedFiles.h, owner "ds-layouts") and stands down
//    when the user changed the layout inside the app, until the user picks again in Nano.
// No Android dependency: host-tested (test/unit/NanoDsLayout_test.cpp), and shared with the Linux
// build through nanoplat (OA-4; TODO.md "dslayout53 Linux").
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "NanoJson.h"

namespace android {
namespace nanodsl {

inline constexpr const char* kOwner = "ds-layouts";                      // the sidecar's owner name
inline constexpr const char* kChoicesFile = "/data/system/nano_screen_layouts.json";
// Of the geometry and the layout set. Recorded in the sidecar for diagnosis only: what Nano rewrites
// follows the value and hash checks of run() (a key or Thimsy layout still Nano's, or one Nano's
// formula gives), so a bump on its own rewrites nothing.
inline constexpr int kVersion = 1;
inline constexpr const char* kMelonPkg = "me.magnum.melondualds";
inline constexpr long long kMelonVersionCode = 41;   // WatermelonDS 0.8.0.rc3, the only one written to
inline constexpr const char* kSeedlessPkg = "com.seedlessds.app";
// SeedlessDS 1.0.1 (the shipped APK, sha256 33052ab1...): the nudge maths is its DsGlView's; 1.0.4
// (115) changed its layout system (Q11), so another version is left alone.
inline constexpr long long kSeedlessVersionCode = 111;
inline constexpr const char* kAzaharPkg = "org.azahar_emu.azahar";
// The versionCode of `pkg` in what Android's "cmd package list packages --show-versioncode <pkg>" printed
// ("package:<name> versionCode:<n>", a line for every package whose name contains <pkg>); -1 not listed.
long long listedVersionCode(const std::string& listing, const std::string& pkg);
inline constexpr const char* kDataDir = "/system/etc/nano_ds_layouts";   // mods/ds-layouts
// Thimsy's sharp-bilinear shader in WatermelonDS (video_filtering=retroarch): on unless this is "0"
// (owner54-6).
inline constexpr const char* kMelonShaderProp = "persist.gammaos.ds.melon_sharp";
// "1": Azahar in OpenGL ES with Thimsy's sharp-bilinear post-processing shader (dslayout53-5, Q12).
inline constexpr const char* kAzaharShaderProp = "persist.gammaos.ds.azahar_sharp";
// "1": SeedlessDS's own Dual Screen preset in Dual Screen (one screen per display). Off until device
// test T7 shows the monitor carries no FLAG_PRESENTATION (Q15): until then both screens on the monitor.
inline constexpr const char* kSeedlessDualProp = "persist.gammaos.ds.seedless_dual";

enum class Console : uint8_t { kDs, k3ds };
enum class Profile : uint8_t { kAuto, kSingle, kStacked, kStackedBL, kSide, kSideBL, kOwn };
// The display mode the app runs in. Mirror shows the panel's picture on the monitor: for the app it
// is the panel alone (handheld).
enum class Mode : uint8_t { kHandheld, kDocked, kDual };

const char* profileId(Profile p);                      // "auto", "single", "stacked", "stacked_bl", ...
bool profileFrom(const std::string& id, Profile* out);  // false: unknown id
const char* profileLabel(Profile p);                   // "Auto", "Single Screen", ... (translated by the menu)
Profile nextProfile(Profile p);                        // the menu's cycle, Auto ... Emulator's own, Auto

struct Size {
    int w = 0, h = 0;
    bool operator==(const Size& o) const { return w == o.w && h == o.h; }
    bool operator<(const Size& o) const { return w != o.w ? w < o.w : h < o.h; }
};
Size screenSize(Console c, bool top);   // DS 256x192 both; 3DS top 400x240, bottom 320x240

struct RectF {
    double x = 0, y = 0, w = 0, h = 0;
};
struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    bool operator==(const Rect& o) const { return x == o.x && y == o.y && w == o.w && h == o.h; }
};

// The smallest little screen of a big + little arrangement, as a fraction of the big screen's scale
// (Q2): 1/3. Larger screens fill exactly at that ratio on square and 16:9 windows.
inline constexpr double kMinK = 1.0 / 3.0;

struct Geometry {
    Profile profile = Profile::kSingle;   // resolved: never Auto or Emulator's own
    bool swap = false;                    // the bottom screen is the first (big, upper or left) one
    bool showTop = true, showBottom = true;
    RectF top, bottom;                    // window pixels; a screen not shown is all 0
    double scale = 0;                     // the first screen's pixels per console pixel
    double k = 1;                         // the second screen's scale over the first's
};
// The big + little arrangement for the window's shape, the same for the DS and the 3DS (owner 2026-12-28,
// CU-DS-SIDE-DEFAULT): side by side from 5:4 on (4:3, 3:2, 16:10, 16:9), stacked on a narrower window (the
// square, 10:9, 8:7, portrait).
Profile autoProfile(int w, int h);
// The rule before that one: whichever gave the bigger first screen, so 4:3 stacked, and 3:2 for the 3DS.
// Only to know the files Nano wrote with it.
Profile autoProfileBefore(Console c, bool swap, int w, int h);
// The layout of a profile (Auto resolved first; Emulator's own is treated as Single) in a w x h window:
// everything centred in the space left over, no gap, no integer scaling, the screens' shape kept.
Geometry layout(Console c, Profile p, bool swap, int w, int h);
// Whole pixels: x, y, w and h rounded, then kept inside the window.
Rect pixels(const RectF& r, int w, int h);

// ---- the choice: per system, per game ----

struct Choice {
    bool hasProfile = false;   // a game: false is "System Default"
    Profile profile = Profile::kAuto;
    bool hasSwap = false;
    bool swap = false;
    long long picked = 0;      // the counter when the user last chose it in Nano (0 never)
};
struct Choices {
    std::map<std::string, Choice> systems;   // "nds", "3ds"
    std::map<std::string, Choice> games;     // romKey(); one set back to System Default holds its pick alone
    std::set<std::string> kept;              // packages that stood down: the user changed the layout in them
    long long counter = 0;                   // the last "picked" given
    // Games with their own layout in WatermelonDS (its game settings, or what R3 saved during the game),
    // as seen at the game's last launch: romKey() -> that layout's id. It wins over Nano's choice there.
    std::map<std::string, std::string> melonGames;
};
std::string systemKey(Console c);                  // "nds" / "3ds"
std::string romKey(const std::string& romPath);    // as Game Options > Emulator keys a game
bool parseChoices(const std::string& text, Choices* out);   // false: not this format (out left empty)
std::string choicesText(const Choices& c);
// Missing or unreadable: empty. unreadable, when given: whether a file is there that is not known (it
// cannot be read, or is not this format), which a caller must not save over by itself.
Choices loadChoices(const std::string& path, bool* unreadable = nullptr);
bool saveChoices(const std::string& path, const Choices& c);   // atomic, mode 0600

struct Resolved {
    Profile profile = Profile::kAuto;   // may be Auto or Emulator's own
    bool swap = false;
    long long picked = 0;                // the later of the game's and the system's pick
    bool fromGame = false;
};
// game > system > Auto (swap: game > system > off).
Resolved resolve(const Choices& c, Console con, const std::string& romKey);

// The menu (Game Options and the system's editor). Each change bumps the counter, records it as the
// entry's pick and clears "kept" for the console's apps (a choice in Nano is explicit). A game's pick,
// back to System Default too, is that game's alone: another game's launch still keeps a layout the user
// changed in the app.
enum class Item : uint8_t { kLayout, kSwap };
void cycleSystem(Choices* c, Console con, Item item);
void cycleGame(Choices* c, Console con, const std::string& romKey, Item item);
std::string systemValue(const Choices& c, Console con, Item item);   // "Auto", "Off", ...
std::string gameValue(const Choices& c, Console con, const std::string& romKey, Item item);   // "System Default", ...
// A game with its own layout in WatermelonDS (Choices::melonGames): what it is, in the menu's words
// ("Side by Side", "On", "Emulator's Own" for a layout of the user's). False when it has none.
bool melonGameValue(const Choices& c, const std::string& romKey, Item item, std::string* value);
// The packages of a console's apps (WatermelonDS and SeedlessDS for the DS, Azahar for the 3DS).
std::vector<std::string> consolePackages(Console con);
Console consoleOf(const std::string& pkg, bool* known);

// ---- what the app sees ----

struct Screens {
    Mode mode = Mode::kHandheld;
    Size main;     // the window on display 0 (the app's display)
    Size second;   // Dual: the other display; else 0x0
    Size panel;    // the device's own screen, as apps see it (landscape on a portrait-native panel)
    // Dual with Main Screen = Built-in Screen: the panel is display 0 (main), the monitor the second.
    bool panelMain = false;
    // A device with two built-in screens (AYN Thor class): Dual-like, one console screen per screen,
    // main = the first panel, second = the other panel.
    bool secondBuiltIn = false;
};
// Every window size of the GammaOS devices in Thimsy's catalog and the monitor modes (design 1.3):
// the sizes another device's Nano may have written for, when the card brings its files over.
std::vector<Size> knownSizes();

// ---- WatermelonDS: files/layouts.json and its preferences ----

// The fixed id of the Thimsy layout of a profile (Single ... Side by Side Big + Little, and Auto: a
// layout whose every variant holds the arrangement Auto picks for that variant's own size, so a dock
// or undock during a game changes the arrangement too), and of its " (Swapped)" twin.
std::string melonLayoutId(Profile p, bool swap);
bool isMelonThimsyId(const std::string& id);
// The profile and swap of a Thimsy layout id; false for any other id.
bool melonIdProfile(const std::string& id, Profile* p, bool* swap);
// WatermelonDS's files/rom_data.json (a list of RomDto: fileName, uri, config.layoutId): the game at
// romPath's own layout id ("" none). The entry is the one whose uri is that file (a SAF document of the
// tree, file://), else the only one with its file name whose uri cannot be read as a path. False when the
// game is not listed.
bool melonGameLayout(const std::string& romDataJson, const std::string& romPath, std::string* layoutId);
inline constexpr const char* kMelonDefaultId = "00000000-0000-0000-0000-000000000000";
// The monitor sizes Thimsy offers (README "Output Resolution"): 720p, 1080p, 1440p, 4K.
std::vector<Size> monitorSizes();
// The sizes a layout gets a variant for: every size Thimsy can run at (the panel, each monitor size,
// and the size seen now), so a dock or undock during a game finds its variant without Nano.
struct MelonSizes {
    Size panel;                                  // written both as BUILT_IN and EXTERNAL (its name decides)
    std::vector<Size> single;                    // one display
    std::vector<std::pair<Size, Size>> dual;     // Dual Screen: main (display 0), second
};
MelonSizes melonSizes(const Screens& s);
// One Thimsy layout (a LayoutConfigurationDto), every variant of `sizes`. Profile Auto: each
// single-display variant has the arrangement autoProfile picks for its size.
njson::Value melonLayout(Console c, Profile p, bool swap, const MelonSizes& sizes);
// Whether a layouts.json entry with a Thimsy id is exactly what Nano's formula gives: the layout's
// own fields, and every variant's screens as Nano lays them out for that variant's size and
// displays, whatever sizes it has (a card from another device, or an older Nano's sizes).
bool melonEntryIsNanos(Console c, const njson::Value& entry);
// The SHA-256 of an entry's canonical form (members sorted, nulls dropped, numbers as Nano writes
// them): the same for Nano's text and for Gson's rewrite of it, which orders members by the class
// and leaves nulls out.
std::string entryHash(const njson::Value& entry);
// The top-level elements of a JSON array, each as its exact text. False when text is no array.
bool arrayElements(const std::string& text, std::vector<std::string>* out);
struct MelonMerge {
    std::string text;
    std::map<std::string, std::string> written;   // Thimsy id -> hash of what is there now
    std::vector<std::string> kept;                // Thimsy ids the user edited: left as they are
};
// Puts Thimsy's entries into layouts.json text ("" = no file yet): every other entry's text exactly as
// it was; a Thimsy entry replaced only while it still has the hash Nano recorded (owned), or when
// `nanos` says it is still Nano's formula (melonEntryIsNanos), or when it is already exactly what
// Nano would write. False (nothing to write) when the text is not a JSON array of objects.
bool melonMerge(const std::string& existing, const std::vector<njson::Value>& entries,
                const std::map<std::string, std::string>& owned, MelonMerge* out,
                const std::function<bool(const njson::Value&)>& nanos = nullptr);
// Whether an entry is one WatermelonDS can load (enum names in its casing, the DTOs it needs).
bool melonEntryValid(const njson::Value& entry, std::string* why);

// ---- SharedPreferences text ----

struct Pref {
    std::string name, type, value;   // type: string, boolean, int, long, float
};
// The value and type of `name` ("" type when not there).
bool prefGet(const std::string& xml, const std::string& name, std::string* value, std::string* type = nullptr);
// Sets each, keeping every other line; false when the text has no </map>. Type "set": a string set,
// its members joined by ',' in value (one <string> line each, as Android writes it); prefGet gives a
// set's members sorted and joined the same way (setValue).
bool prefSet(std::string* xml, const std::vector<Pref>& prefs);
// Takes a pref out (a set's whole block); false when it is not there.
bool prefErase(std::string* xml, const std::string& name);
std::string setValue(std::vector<std::string> items);   // sorted, duplicates dropped, joined by ','
std::string emptyPrefs();   // what Android writes for an empty file

// ---- SeedlessDS ----

struct Nudge {
    double scale = 1, offx = 0, offy = 0;
};
struct SeedlessNudges {
    Nudge top, bot;
};
// SeedlessDS's own maths (DsGlView.kt fitAspect, xform, rawRects with _DefaultLayout 0).
RectF seedlessBase(bool right, int w, int h);
RectF seedlessXform(const RectF& r, int w, int h, const Nudge& n);
// Whether a profile needs Nano's nudges: Stacked and Stacked Big + Little, which SeedlessDS does not have.
// The others are its own layouts with its own _ScreenSwap and no nudge (CU-DS-SIDE-DEFAULT): Side by Side is
// _DefaultLayout 0 exactly, Side by Side Big + Little is 1 (its big screen 72% of the width, the little one
// in the bottom right corner), Single is _SingleScreen. Its L3 (swap) and R3 (swap layouts 1 and 2) then do
// what they say; over nudges they push the screens off the display, so mods/hotkeys/seedlessds.json binds
// them only while ctrl_layout.xml holds none ("while").
bool seedlessMoved(Profile p);
// The nudges that move the two base rects of layout 0 onto the geometry's rects (the top screen in
// the left one: _ScreenSwap stays false, swap is done by the targets). A profile that is not
// seedlessMoved: identity. before: as Nano wrote it until CU-DS-SIDE-DEFAULT, every profile but Single
// nudged over layout 0 (only to know those files).
SeedlessNudges seedlessNudges(const Geometry& g, int w, int h, bool before = false);
// seedless_config keys for a geometry and mode; ctrl_layout keys for nudges.
// rotation: _RotationMode (Places::seedlessRotation). before: as for seedlessNudges.
std::vector<Pref> seedlessConfig(const Geometry& g, Mode mode, bool swap, int rotation = 1, bool before = false);
std::vector<Pref> seedlessCtrl(const SeedlessNudges& n);
inline std::string seedlessCtrlFile(const std::string& seedlessData) { return seedlessData + "/shared_prefs/ctrl_layout.xml"; }
// Java's String.hashCode of a UTF-8 string (over its UTF-16 units).
int32_t javaHash(const std::string& utf8);
// The global settings file SeedlessDS reads: seedless_config.xml, or seedless_config__<hash>.xml
// when profiles.xml's _current names another profile.
std::string seedlessConfigName(const std::string& profilesXml);
// The game's own settings file (pg[__<hash>]_<hash of the ROM's name without extension>.xml).
std::string seedlessPerGameName(const std::string& profilesXml, const std::string& romPath);
// Whether a per-game file (_HasPerGame) sets the layout itself: then it is the user's, kept.
bool seedlessPerGameLayout(const std::string& pgXml);
// Whether the global settings hold a layout the user set in SeedlessDS before Nano ever wrote
// (Q13): Screen layout not 0 or 1, single screen, swap, or a Dual screen preset. Files that Nano's formula
// explains (brought by a card from another device) are asked about first. What cannot be told: a 1 (Side by
// Side Big + Little) the user set, from build 43's; it is taken over. Nor whose an exact copy of what Nano
// would write is, which changes nothing.
bool seedlessOwnLayout(const std::string& configXml);

// ---- Azahar (config/config.ini [Layout] [Renderer]; SwapScreens in its preferences) ----

struct IniKey {
    std::string section, key, value;
};
struct AzaharPlan {
    std::vector<IniKey> ini;
    bool swapScreens = false;    // EmulationMenuSettings_SwapScreens
    bool custom = false;         // a Custom layout (its presets cannot fill this window)
    double proportion = 0;       // large_screen_proportion written (0 none)
    // A profile that is not big + little: Auto's big + little position and proportion here, for R3's
    // Large Screen stop (azaharCycle). Not layout keys: a value the user set in Azahar stays theirs.
    std::vector<IniKey> beside;
};
AzaharPlan azaharPlan(const Geometry& g, Mode mode, int w, int h);
// Azahar's minimum window for a preset (GetMinimumSizeFromLayout): a window below it is cut off.
Size azaharMinimum(int layoutOption, bool swap, double proportion);
// [section] key: the value ("" when not there; *found says).
std::string iniGet(const std::string& text, const std::string& section, const std::string& key, bool* found = nullptr);
// Sets it (the line replaced, or added at the end of the section, or the section added).
void iniSet(std::string* text, const std::string& section, const std::string& key, const std::string& value);
// Azahar's post-processing shader keys ([Renderer]), for the sharp-bilinear option (OpenGL only).
std::vector<IniKey> azaharShaderKeys(bool on);

// ---- the live keys (owner 2026-12-16, OWNER_DECISIONS_45.md dslayout53-8) ----
// L3 swaps the screens and R3 goes to the next profile, in each app's own settings: provisioning binds
// them (mods/hotkeys, "stickClicks", never over the user's binds, not while the hotkey combo is L3 + R3);
// the launch step sets what R3 goes through.
// WatermelonDS: its Cycle Layout goes through input_cycle_layout_ids in layouts.json's order: the five
// arrangements' Thimsy layouts with the swap in use (Single, Stacked, Stacked Big + Little, Side by
// Side, Side by Side Big + Little; Auto is not a stop, it is one of the two big + little ones). In
// Dual Screen every profile is one screen per display, so the list holds only kMelonNoCycleId, an id no
// layout has: WatermelonDS then has no layout to go to, so R3 changes nothing and saves nothing, also in
// a game with its own layout. As setValue gives a set.
inline constexpr const char* kMelonNoCycleId = "7468696d-7379-4473-9000-000000000099";
std::string melonCycleValue(bool swap, Mode mode);
// SeedlessDS: Swap Screens (s_4) and swap layouts 1 and 2 (s_5), only while one of its own layouts is in use
// (seedlessMoved). It saves what they did; Nano then leaves its layout alone until a pick in Nano.
// Azahar: the stops of its Cycle Layout (layouts_to_cycle, in its order) for this window, in Thimsy's
// order: Single (1), Stacked (0), the big + little one (2: the big + little profile chosen, else Auto's
// arrangement here, whose position and proportion azaharPlan writes beside), Side by Side (3). A stop
// whose preset would be cut off here is left out, unless it is the one in use (then Custom, 5). Dual
// Screen: Single (1) alone. A portrait window or Emulator's Own: none.
struct AzaharStop {
    int option = 1;                       // layout_option
    Profile profile = Profile::kSingle;   // what it is in Nano's choice (Auto for Auto's big + little)
};
std::vector<AzaharStop> azaharCycle(Profile chosen, bool swap, Mode mode, int w, int h);
std::string azaharCycleText(const std::vector<AzaharStop>& stops);   // as Azahar writes it: "1, 0, 2, 3"
std::string azaharCycleMap(const std::vector<AzaharStop>& stops);    // the sidecar's: "1=single,0=stacked,..."
// Azahar saves what its Cycle Layout (R3) and Swap Screens (L3) did: layout_option in config.ini, the
// swap in its preferences. At the next launch, a file where only those differ from what Nano wrote, the
// layout on one of the stops Nano gave it, with no pick in Nano since of the game's or the 3DS system's
// choice (a pick for another game or for the DS does not count), is the user's choice: it becomes
// Nano's choice where the profile and the swap came from (the game's, else the 3DS system's), and the
// launch writes it as Nano's. Anything else the user changed in Azahar stands Nano down as before.
bool azaharAdopt(const std::string& sidecar, const std::string& ini, const std::string& prefs,
                 const std::function<bool(const std::string&, std::string*)>& read, Choices* c, std::string* note);

// ---- the launch step ----

struct Io {
    // Reads a file; false when it is not there or cannot be read.
    std::function<bool(const std::string& path, std::string* out)> read;
    // Rewrites a file that is there (owner and mode kept); errno, 0 when written.
    std::function<int(const std::string& path, const std::string& text)> write;
    // Writes a file that may be new (with its folder's owner); errno.
    std::function<int(const std::string& path, const std::string& text)> create;
    // Whether a folder is there.
    std::function<bool(const std::string& path)> isDir;
    // Makes a folder and the missing ones above it (with their parent's owner); errno.
    std::function<int(const std::string& path)> mkdirs;
    // After the run: what was written gets the app's own file labels (the firmware's restorecon;
    // unset on Linux and the host, whose files have no labels to fix).
    std::function<void(const std::vector<std::string>& written)> relabel;
};
struct Places {
    std::string pkg;          // the app being launched
    std::string romPath;      // the game ("" none)
    Screens screens;
    std::string choicesFile = kChoicesFile;
    std::string sidecar;      // nanoowned::kOwnedFile
    std::set<std::string> running;
    long long melonVersion = -1;   // its versionCode (-1 not known)
    long long seedlessVersion = -1;
    std::string melonData = "/data/data/me.magnum.melondualds";
    std::string seedlessData = "/data/data/com.seedlessds.app";
    std::string azaharData = "/data/data/org.azahar_emu.azahar";
    std::string azaharUser;   // its user folder as root reaches it ("" not set up)
    std::string dataDir = kDataDir;   // the shaders
    bool melonShader = false;   // kMelonShaderProp
    bool azaharShader = false;  // kAzaharShaderProp
    bool seedlessDual = false;  // kSeedlessDualProp
    // SeedlessDS's _RotationMode: 1 (landscape) for the Android app, whose request the system's own
    // Screen Orientation overrides; 0 (none) where the program turns its picture inside the window the
    // system has already turned (Linux, CU-SEEDLESS-LINUX-9).
    int seedlessRotation = 1;
    Io io;
};
enum class Ran : uint8_t {
    kWritten,      // the profile is in the app's settings
    kUnchanged,    // they already were
    kOwn,          // Emulator's own: nothing written
    kKept,         // the user changed the layout in the app: Nano stood down
    kRunning,      // the app has a process: nothing written
    kNotSetUp,     // the app's settings are not there yet (never opened), or another version
    kFailed,
    kNotDs,        // not one of the three apps
};
struct Result {
    Ran ran = Ran::kNotDs;
    Geometry geometry;
    std::vector<std::string> written, notes;
};
Result run(const Places& p);
const char* ranName(Ran r);

}  // namespace nanodsl
}  // namespace android
