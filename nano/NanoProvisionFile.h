// Provisioning an emulator's settings file: the rule formats Nano writes into another program's
// settings (ini, retroarch_cfg, flycast_mapping, xml_prefs, melonds_mapper), and the safe way to
// open, read and replace such a file. The hotkey profiles' "provision" rules (NanoHotkeys.cpp) and
// Linux's per-launch rotation settings (W40-D2e, nano/platform/linux/Launcher.cpp) share it, so both
// write a file the same way. Shared on every platform; no platform call.
#pragma once

#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "NanoJson.h"

namespace android {
namespace nanoprovision {

// An emulator's settings file, which may sit in an app's own folder: nano runs as root, so the
// app must not be able to steer it elsewhere. The folder is opened once, a step at a time with no
// links followed, and everything after is done relative to that open folder; the file must be a
// plain file with one link and a sane size.
struct Target {
    std::string path;            // for the log
    std::string name;            // the file's name in the folder
    int dfd = -1;                // the folder
    struct stat dirSt = {};
    struct stat readSt = {};     // the file as read, to see whether the emulator wrote it meanwhile
    bool haveRead = false;
    // writeLines also waits until the new file's name is on the disk: a "once" setting's record is there
    // already, and a power cut in between would leave the setting recorded and never made.
    bool syncFolder = false;
    Target() = default;
    Target(const Target&) = delete;
    Target& operator=(const Target&) = delete;
    ~Target() { if (dfd >= 0) close(dfd); }
};

// A sane size: an app's settings file as Nano reads one anywhere (NanoAppFiles.h appdef::kMaxSettingsFile,
// 16 MB; NanoHotkeys.cpp holds the two equal with a static_assert, so this header needs no NanoAppFiles.h
// and Linux's launcher links no more for it). A SharedPreferences file or ini can hold the app's library or
// recent list, past the 1 MB this was before bmapsize56 (its rules then left the file alone).
constexpr off_t kMaxSettingsFile = (off_t)16 << 20;

// Opens the folder of `path` without following any link on the way. false when it does not exist
// (the emulator has not been set up) or is reached through a link.
bool openTarget(const std::string& path, Target* t);
// Reads the file (a plain file with one link, at most kMaxSettingsFile), remembering what it read.
bool readTarget(Target& t, std::string* out);
// Replaces the file through a temporary one in the same open folder. The new file belongs to the
// folder's owner, with the old file's permission bits (rw only; 0660 for a new file). `fresh`: a
// new file; otherwise nothing is written if the emulator changed the file since it was read. false, with
// the old file as it was, also when a full or failing disk kept the new one from its owner or label.
bool writeLines(Target& t, const std::vector<std::string>& lines, bool fresh = false);
// The text's lines, without their line ends.
std::vector<std::string> toLines(const std::string& text);
// s without leading and trailing blanks, tabs and carriage returns.
std::string trim(const std::string& s);
// A rule's value as text: a string, or a number or true/false written without quotes.
std::string valueText(const njson::Value& v);

// One provision rule on the settings file at `path`: "format" ini (the default; "section", then
// key = value), retroarch_cfg (key = "value", no sections), flycast_mapping, xml_prefs,
// melonds_mapper, json_keys (a JSON object's top-level string keys, "once" and "onceIfDefault" only) or,
// all three "onceIfDefault" only, ini_section, json_players and json_slots (the players' bindings);
// "mode" add (the default), append, ifUnset, set, once or onceIfDefault; "values". A missing file is the emulator's to create,
// unless the rule brings a "template" (made only when its folder exists). Nothing is done when the
// folder is missing or reached through a link.
// true when the file now holds what the rule asks (written, or it already did); false when nothing
// could be done: the folder or the file is missing or reached through a link, the file is not a
// plain single-link file of a sane size, it changed while being written, the write failed, or the
// format is unknown.
bool provisionFile(const std::string& path, const njson::Value& rule);

// What a rule may depend on besides its file (nano-144 builds 52-54, CU-SYNC54).
struct RuleState {
    bool comboOnSticks = false;   // the hotkey combo is L3 + R3 with Universal Hotkeys on
    // Controller Enable (persist.gammaos.gamepad.enable): off, the player-binding rules (playerRule)
    // write and record nothing (nanohotkeys::ProvisionState has the reason).
    bool controllerEnable = true;
    bool raComboMoved = false;    // hkcombo::kRaComboMovedProp: a RetroArch config may hold Nano's own "7"
    std::string sidecar;          // where "stickClicks" binds and "once" settings are recorded (NanoOwnedFiles.h)
    std::function<std::string(const std::string&)> expandPath;   // a "requires" file path
};
// provisionFile with a state: also "mkdir" (make the file's folder, with a template),
// "requires" (apply only once another file has a line; not yet counts as applied) and
// "stickClicks"/"freeKey" binds (taken off while the combo is on the sticks, or when the
// user bound the same key elsewhere).
//
// "while" (CU-DS-SIDE-DEFAULT; "stickClicks" rules only): {"file", "values"}, numbers in another of the
// app's preference files, in the same folder. While one of them is there with another value, the rule does
// as while the combo is on the sticks: it binds nothing and takes Nano's own binds off. A value or a file
// that is missing stands in nobody's way. SeedlessDS: no moved screens in ctrl_layout.xml.
//
// "once" (owner54-6, nano-144 8a0ad128; ini, retroarch_cfg, xml_prefs and json_keys): each key is
// set once whatever it holds, recorded in the sidecar under "<file>#once" (owner "settings-once")
// before the file is written, and never set again, so a value the user picks later, or a key the
// app removes when its option is turned off, stays. "onceFile": the "template" is made once, also
// recorded (as "@file") when the file was there already, so one the user deletes stays gone. A
// settled once rule does not even read its "requires" file. What provisionFile returns for them:
//   - true, nothing done: every key (or the file) set once already; no sidecar (nothing is set
//     without a record, by design); "requires" not met yet;
//   - false: the record could not be written (nothing is written then), or the write or the
//     template failed (the record is put back as it was, so the next run tries again).
//   - for a player rule also true, nothing done and nothing recorded: controllerEnable off.
// A missing file never clears a record (at boot app data and storage may not be mounted yet).
// "onceIfDefault" (player_slots_plan.md section 15): as "once", but written only where the key is
// missing, empty or still one of the rule's "defaults" for it; the user's value is recorded and kept.
// A default of kPadIdsDefault stands for every "vid:pid name" (RetroArch's reserved devices as Thimsy's own
// Linux launcher wrote them at each start before the players had devices of their own): a value that names
// one physical pad, which no game sees any more. A name alone is the user's and stays.
// "onlyDefaults": true (ini): only a value that is still a listed default is written. A missing section or
// key is left to the emulator and an empty value is the user's: PPSSPP reads a [ControlMapping] that lacks
// a button as that button unbound.
constexpr const char* kPadIdsDefault = "<vid:pid name>";
// A default of kRaMovedDefault stands for RetroArch's menu combo as Nano itself moved it off the hotkey
// combo's buttons (hkcombo::kRaComboMoved, while RuleState::raComboMoved): Nano's value, not the user's.
// The same value without the marker is the user's and stays.
constexpr const char* kRaMovedDefault = "<7 moved by Nano>";
bool provisionFile(const std::string& path, const njson::Value& rule, const RuleState& st);

// Whether every ${...} of a rule's path is one Nano knows (${sdcard}, ${azahar}, ${flycast},
// ${ra_autoconfig}), closed.
bool knownPathVars(const std::string& path);
// Whether a hotkey profile's rule is one Nano understands whole (nanohotkeys::provisionFile refuses
// any other before a folder, file or record is made). Not asked for a rule built in code (iniSetRule),
// which names no "file".
bool validRule(const njson::Value& rule);
// A rule that binds an emulator's players to the Thimsy Player devices. RetroArch's menu combo is written
// once the same way ("onceIfDefault") and is none: it needs no slot device.
bool playerRule(const njson::Value& rule);
// Whether a settings file's text names a Thimsy Player device, by name or by Android's descriptor.
bool namesSlot(const std::string& text);
// The "<file>#once" record's keys, those keys without the player bindings' (withoutPlayerKeys), and the
// record put back to `done` (nanohotkeys::restoreSettings, which re-opens the player bindings of a file the
// microSD sync replaces with an older copy).
std::set<std::string> onceDone(const RuleState& st, const std::string& path);
std::set<std::string> withoutPlayerKeys(const std::set<std::string>& done);
void onceRestore(const RuleState& st, const std::string& path, const std::set<std::string>& done);

// An ini rule that sets each of `values` in `section` (mode set), and makes the file with only the
// section's header when it is missing.
njson::Value iniSetRule(const std::string& section,
                        const std::vector<std::pair<std::string, std::string>>& values);

// provisionFile with each of `rules` on `path`, holding the flock on `lockPath` (the one lock
// every provisioning run takes, nanora::kRaConfigLock), so it never writes a file while another
// run writes it. true only when the lock was taken and every rule ended applied (provisionFile's
// true); a rule that fails does not stop the ones after it. `locked`, when given, says whether the
// lock was taken: false means nothing was tried.
// The folders provisioning never makes, whatever a rule's "mkdir" says: an app's own folder is
// Android's to make (true for /data/data, /data/user/<n>, /data/user_de/<n> and the ones above
// them). Declared here, where it is defined (NanoProvisionFile.cpp); it was nanohotkeys' before
// the file layer split out (CU-SYNC54).
bool isAppDataRoot(const std::string& dir);

bool provisionFileLocked(const std::string& lockPath, const std::string& path,
                         const std::vector<njson::Value>& rules, bool* locked = nullptr);

}  // namespace nanoprovision
}  // namespace android
