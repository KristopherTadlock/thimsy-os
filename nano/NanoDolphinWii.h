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

// Thimsy's Wii Remote layouts for Dolphin (wiictl53). Dolphin binds no Wii Remote button on Android
// ([Wiimote1] in WiimoteNew.ini has only the pad's name, its motion-sensor lines, the extension and
// rumble), so a Wii game ignores the pad and the button map has nothing to show. This step, run in
// Nano's provisioning and before a Dolphin launch:
//  - writes Thimsy's Wii Remote profiles (Config/Profiles/Wiimote/Thimsy *.ini, from
//    /system/etc/nano_dolphin_wii, which mods/dolphin-wii installs), the pad's name filled in;
//  - points each game of the table (games.json) at its profile with a 3-letter GameSettings file
//    ("[Controls] WiimoteProfile1 = Thimsy Classic", and for a Classic Controller game
//    "[Core] SIDevice0 = 0", the GameCube pad unplugged for that game only), while the Nano setting
//    "Wii Layouts" (persist.gammaos.dolphin.wii_layouts) is on;
//  - fills Wii Remote 1 with the Thimsy Nunchuk layout, once, and only when it binds nothing (the
//    default for every Wii game not in the table): its pad name, rumble and other lines that are no
//    layout's are kept, from then on too, its extension becomes the Nunchuk (an unbound remote's
//    extension is no choice of the user's), and its motion-sensor lines are dropped only where they
//    are Dolphin's own default text. Again only when WiimoteNew.ini itself is gone;
//  - puts that layout back when Dolphin saved a game's Thimsy profile over it (its settings screen,
//    opened during a game, saves the loaded profile into Wii Remote 1): only the profile of the game
//    Nano launched last (Places.launchId3, recorded at the launch), once; any other change of Wii
//    Remote 1 is the user's from then on, never touched again. A Wii Remote 1 still as Thimsy filled
//    it gets a later version of the layout;
//  - takes Thimsy's lines out of a game's <ID6>.ini (Dolphin copies the 3-letter file's lines there
//    when its per-game settings are saved: "WiimoteProfile1 = Thimsy <name>" and, for a Classic
//    game, "PadType0 = 0") when the switch is off or that profile is gone, never another line. With the
//    switch off a copy of the layout an earlier version of the table gave the game goes too;
//  - takes the 3-letter file it wrote for a game away when the table no longer has a layout for it.
// It changes only what is Thimsy's: a profile or game file is replaced or deleted only while its text
// is one Thimsy wrote (its record in the ownership sidecar, NanoOwnedFiles.h, or a hash of a version
// Thimsy shipped, games.json "history"). A file the user deleted is not written again (its record
// says so), and a game file whose profile is gone is deleted with it, so Dolphin never stops at
// "Selected controller profile does not exist". A user's <ID6>.ini always wins over the 3-letter file.
// A profile that cannot be written now (a card error) never costs its games their files. While
// Dolphin has a process only the profiles and the 3-letter files are done (Dolphin reads them when a
// game starts and never writes them); WiimoteNew.ini and the <ID6>.ini files, which Dolphin writes,
// wait for the next run (the leak repair's record of the launched game does not: it is Nano's own
// file). The sidecar is read once a run (not once a file). Both Config
// folders, through Move Emulator Files' links to the card (owner decision wiictl53-card: unlike
// gpudef-dolphin-3, Thimsy adds its own files there too). No Android dependency: host-tested.
#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace android {
namespace dolwii {

inline constexpr const char* kOwner = "dolphin-wii";          // the sidecar's owner of every record
inline constexpr const char* kMarker = "# Thimsy profile v1";
inline constexpr const char* kGameMarker = "# Thimsy game settings v1";
inline constexpr const char* kPadToken = "@PAD@";
inline constexpr const char* kDataDir = "/system/etc/nano_dolphin_wii";
inline constexpr const char* kSwitchProp = "persist.gammaos.dolphin.wii_layouts";   // "0" off, else on
inline constexpr const char* kPackage = "org.dolphinemu.dolphinemu";
inline constexpr const char* kPackageMmjr = "org.dolphinemu.mmjr";   // uses the same dolphin-emu folder
inline constexpr const char* kDefaultProfile = "Thimsy Nunchuk";
// The migration id of the Wii Remote 1 fill: this prefix and the Config folder.
inline constexpr const char* kFillId = "dolphin-wii-default-v1:";
// The slots56 Device-line migration id: this prefix and the Config folder.
inline constexpr const char* kSlots56Id = "slots56-dolphin:";

struct Profile {
    std::string name;   // "Thimsy Nunchuk" (the file is <name>.ini)
    std::string text;   // with kPadToken for the pad's name, LF line ends
};
struct Game {
    std::string id3, profile;   // profile "default": no file (Wii Remote 1)
    std::string others;         // the layout of players 2-4 where theirs differs (Mario Galaxy's
                                // Co-Star), "" for the same as player 1
    int sidevice0 = -1;         // >= 0: [Core] SIDevice0 for that game
    bool dpad = false;          // games.json "dpad": "dpad": the shipped layout plays on the Wii Remote's (or
                                // Classic Controller's) D-pad, so a device with no left stick keeps the D-pad
    std::string title;
    // The profile player n's Wii Remote takes: others for 2-4 when set, as "<name> P<n>".
    std::string playerProfile(int n) const;
};
struct Shipped {                // games.json "history": every version Thimsy shipped
    std::string name;           // "Thimsy Nunchuk.ini", "GameSettings/RMC.ini"
    int version = 0;
    std::string sha256;
};
struct Data {
    std::vector<Profile> profiles;
    std::vector<Game> games;
    std::vector<Shipped> history;
    const Profile* profile(const std::string& name) const;
};
// games.json and the profiles it lists (dir/<file>). False when games.json does not parse, a listed
// profile is missing, or a profile lacks the marker or [Profile].
bool loadData(const std::string& dir, Data* out, std::string* why = nullptr);
bool parseGames(const std::string& json, Data* out);
// Whether a launch of the disc (isWii, id6) by package keeps the D-pad a D-pad by its shipped layout: a Wii
// disc, in Dolphin or MMJR, with Wii Layouts on (layoutsOn: kSwitchProp), of a game the table marks.
bool shipsDpad(const Data& d, const std::string& package, bool layoutsOn, bool isWii, const std::string& id6);

// ---- texts ----

// What a profile file holds for the pad.
std::string profileText(const Profile& p, const std::string& padName);
// Player N's copy of a profile (padmerge56 section 15.3): "Thimsy <name> P<N>" for N > 1, bound to
// Android/<N>/Thimsy Player <N>, its rumble the slot's own unqualified `Motor 0` (no Device Sensors
// IMU lines: players 2-4 have no motion). Player 1 is profileText with padName.
std::string profileNameFor(const Profile& p, int player);
std::string profileTextFor(const Profile& p, int player, const std::string& padName);
// A game's 3-letter file.
std::string gameText(const Game& g);
// The text a hash is taken over: LF line ends, a last line end, and the name in a Device line
// "Android/<n>/<name>" put back as kPadToken, whatever the name (padName is no longer needed for
// that; kept for the callers). So a Thimsy profile written for any pad name, the pad's earlier name
// too (persist.gammaos.gamepad.device_name changed), hashes as shipped.
std::string normalized(const std::string& text, const std::string& padName);
// SHA-256 of normalized(text) (lower-case hex).
std::string textHash(const std::string& text, const std::string& padName);
// Whether h is a version Thimsy shipped of name ("Thimsy Nunchuk.ini", "GameSettings/RMC.ini").
bool shippedHash(const Data& d, const std::string& name, const std::string& h);

// key = value lines of one INI section, in order ("" values kept); absent section: empty. A section the
// file has twice, or in another letter case, is one, as Dolphin reads it.
std::vector<std::pair<std::string, std::string>> sectionLines(const std::string& text, const std::string& section);
// A profile's [Profile] lines.
std::vector<std::pair<std::string, std::string>> profileLines(const Profile& p, const std::string& padName);

// Whether [Wiimote1] binds anything: a non-empty value under Buttons/, D-Pad/, IR/, Shake/, Swing/,
// Tilt/, Nunchuk/, Classic/ or Hotkeys/ (Dolphin's own lines, the motion sensors and rumble, are not
// a bind).
bool wiimoteBound(const std::string& iniText);
// Whether a [Wiimote1]'s binds are a profile's: the binds, the extension and how the remote is held. The
// other lines (Device, Source, rumble, the IMU motion lines, battery) stay the user's and do not count; a
// setting a profile sets to Dolphin's default, False, None or 0, may be absent, as Dolphin saves it so.
bool sameBinds(const std::vector<std::pair<std::string, std::string>>& section,
               const std::vector<std::pair<std::string, std::string>>& profile);
// Dolphin's default text of an IMU line on Android (WiimoteEmu.cpp LoadDefaults): the 12 lines the
// fill drops. "" for any other key.
std::string imuDefault(const std::string& key);
// The fill (section 3 of the design): text gets [Wiimote1] with the Nunchuk body; *written gets the
// keys and values added. False (text unchanged) when [Wiimote1] binds something.
bool fillWiimote1(std::string* text, const Profile& nunchuk, const std::string& padName,
                  std::vector<std::pair<std::string, std::string>>* written);
// [Wiimote1]'s binds replaced by the Nunchuk body, the user's lines kept as they are. After a leak:
// leaked is the game profile's lines, whose rumble is not the user's, and before the lines Wii Remote 1
// had, from which the user's come back.
void restoreWiimote1(std::string* text, const Profile& nunchuk, const std::string& padName,
                     const std::vector<std::pair<std::string, std::string>>& leaked = {},
                     const std::vector<std::pair<std::string, std::string>>& before = {});
// A copy Dolphin made of a game's 3-letter lines in its <ID6>.ini: [Controls] WiimoteProfile1..4
// (profile and its P2-P4 copies) taken out, and when sidevice0 >= 0 (a Classic game) [Controls]
// PadType0..3 and [Core] SIDevice0..3 of that value with them. False (text unchanged) when the
// file does not name profile.
// The invariant behind it (section 15.3): a GameSettings file naming WiimoteProfile1 must name
// WiimoteProfile2..4 too, or Dolphin's IniFile::Load leaves remotes 2-4 empty. completeProfiles
// adds the missing lines to a user's file (profile P2..P4, copies the run makes first); it never
// changes a line that is there. False when nothing was missing.
// others: the layout of players 2-4 when it is not profile (Game::others), "" for the same.
bool dropCopiedLines(std::string* text, const std::string& profile, int sidevice0,
                     const std::string& others = std::string());
bool completeProfiles(std::string* text, const std::string& profile,
                      const std::string& others = std::string());
// A file whose four lines are the ones Thimsy wrote before the game had a layout of its own for players
// 2-4 (profile, profile P2..P4): others P2..P4 now. False (text unchanged) when any of the four is
// another: one the user chose stays.
bool moveToOthers(std::string* text, const std::string& profile, const std::string& others);
// The profile a game file names for Wii Remote 1 ([Controls] WiimoteProfile1), "" for none.
std::string gameProfile1(const std::string& text);
// A user's own Wii Remote profile as player N's copy (slots56, section 15.3: "a user profile -> a PN
// copy of it with the Device changed"): its Device line is Android/N/Thimsy Player N (added under
// [Profile] when it has none), every other line as it is. A text with no [Profile] is returned as it is.
std::string userProfileCopy(const std::string& text, int player);
// slots56 Device-line migration (section 18): Android/1/<oldName> becomes
// Android/1/Thimsy Player 1, qualified tokens (`Android/1/<oldName>:...`) included. Only controller
// number 1: Android/2/<oldName> and up is a real pad of that name bound to another port, and stays. Hotkeys.ini
// is never passed here (req 10). False when nothing named the old pad.
bool migrateDeviceLines(std::string* text, const std::string& oldName);

// ---- the run; the caller holds nanora::kRaConfigLock ----

struct Root {
    std::string config;         // Dolphin's Config folder, as root reaches it (through Move's links)
    std::string gameSettings;   // its GameSettings folder, the same way
    // The same folders before Move Emulator Files' links ("" or the same: not moved). The records of the
    // files written there before a move count for the moved folder (review58-5: a profile the user
    // deleted is not written again on the card).
    std::string configBefore;
    std::string gameSettingsBefore;
};
struct Places {
    std::vector<Root> roots;
    Data data;
    std::string padName = "Thimsy Player 1";             // player 1's slot device
    std::string oldPadName;                              // persist.gammaos.gamepad.device_name (slots56)
    // Controller Enable. Off: there is no slot device, and Android/1/<oldPadName> is a real pad of that
    // name. A Config folder slots56 has not done yet then keeps oldPadName everywhere (Thimsy's profiles
    // and Wii Remote 1 too) and slots56 neither writes nor records, so it runs once the setting is on.
    bool controllerEnable = true;
    std::string sidecar;                                 // nanoowned::kOwnedFile
    std::set<std::string> running;                       // packages with a process
    bool gameLayouts = true;                             // kSwitchProp
    // The game Nano is about to launch in Dolphin (the first 3 letters of its disc id; "" for a run
    // that is no launch, or a game whose id is unknown): the leak repair watches for its table
    // profile in Wii Remote 1 at the next run.
    std::string launchId3;
};
enum class Ran : uint8_t { kDone, kRunning, kNoData };
struct Result {
    Ran ran = Ran::kDone;
    std::vector<std::string> written, removed, notes;
};
Result run(const Places& p);

}  // namespace dolwii
}  // namespace android
