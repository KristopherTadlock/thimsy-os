// Universal hotkeys (HOTKEYS.md in the project): the emulator profiles PhoneWindowManager's
// ThimsyHotkeyController reads. Nano lists them in Settings and applies their "provision" rules, which
// bind the keys a profile sends in the emulator's own settings files.
#pragma once

#include <functional>
#include <set>
#include <string>
#include <vector>

#include "NanoJson.h"
#include "NanoRaConfig.h"

namespace android {
namespace nanohotkeys {

struct Profile {
    std::string id;
    std::string name;
    std::vector<std::string> packages;
    njson::Value json;
};

// The profiles in dirs, in order: a later folder's file with the same id replaces an earlier one's.
std::vector<Profile> loadProfilesFrom(const std::vector<std::string>& dirs);
// The built-in profiles, with a user file of the same id replacing a built-in one: loadProfilesFrom
// the platform's folders (nano/platform/seams/HotkeyPaths.h; NanoHotkeysRun.cpp).
std::vector<Profile> loadProfiles();

// RetroArch's settings files as this platform's launches use them (nanoplat::RetroArchFiles).
struct RaFiles {
    bool ready = true;            // RetroArch's settings folder is there; false: none of RetroArch's
                                  // files is written (the arcade remap, the menu combo, D1)
    std::string defaultCfg;       // RetroArch's default retroarch.cfg, as its settings name paths
    std::string defaultCfgDir;    // the config folder that rgui_config_directory "default" names
    std::string launchCfg;        // the retroarch.cfg a launch passes now ("" for defaultCfg)
    // A path as RetroArch's settings name it -> where Nano reads and writes it (Android: past FUSE,
    // nanora::raRawPath; Linux: "~/" is the game's HOME). Unset: as it is.
    std::function<std::string(const std::string&)> raw;
};

// What a rule may depend on besides its file.
struct ProvisionState {
    // The hotkey combo in effect is L3 + R3 with Universal Hotkeys on (hkcombo::raComboActive). A rule
    // marked "stickClicks" (the DS and 3DS apps' L3 Swap Screens and R3 Cycle Layout, dslayout53-8, CU-ARCD-21)
    // binds nothing then, and the binds Nano made with it are taken off again: the game sees both stick
    // clicks at every combo chord, which would also swap and cycle the screens. They come back when the
    // combo changes or Universal Hotkeys goes off. (SeedlessDS's also wait for a layout they work in: the
    // rule's "while", NanoProvisionFile.h.)
    bool comboOnSticks = false;
    // Controller Enable (persist.gammaos.gamepad.enable; on where unset, a stored Off kept):
    // with it off there are no Thimsy Player slot devices, so the player-binding rules
    // (nanoprovision::playerRule) write and record nothing -- turning it on later
    // provisions them then, instead of binding emulators to devices that do not exist
    // (PR #145 review, thread 19). Hotkey and other rules run as usual. Nano's own switches
    // start that run at once (writeSettingValue, PE-4); one flipped in LineageParts or TvSettings
    // is picked up at the next home start.
    bool controllerEnable = true;
    // Nano has moved RetroArch's menu combo in a config file (hkcombo::kRaComboMovedProp): a "7" there may
    // be Nano's own, which the rule that brings Thimsy's default replaces (nanoprovision::kRaMovedDefault).
    bool raComboMoved = false;
    // The ownership sidecar (NanoOwnedFiles.h) where the binds a "stickClicks" rule made are recorded,
    // under "<file>#l3r3" (owner "l3r3-binds"): only those are ever taken off. Empty: none recorded,
    // none taken off.
    std::string sidecar;
    // A "requires" file is read raw (nanora::raRawPath), not through shared storage's FUSE, which may
    // still be mounting at a launch (owner54-6). false where the Android emulators' files are not
    // (Host::androidSteps): Linux has no FUSE layer and its /storage is the real folder, which
    // raRawPath would send to /mnt/media_rw (CU-SYNC56-3).
    bool rawRequires = true;
};

// What provision, arcadeRemap and raComboSync act on (W37-arcade). This file is built into the unit
// tests, which have no platform (docs/linux/IMPLEMENTATION.md B.6), so the platform's part comes in
// as a parameter: NanoHotkeysRun.cpp's provision, arcadeRemap and raComboSync fill it from
// nanoplat::Launcher (runningEmulators, retroarchFiles). The rest is Nano's own files (nanoHost()).
struct Host {
    // The emulators with a process (one still closing too), by Nano's id: an Android package
    // ("com.retroarch.aarch64" for RetroArch on every platform). Unset: none.
    std::function<std::set<std::string>()> running;
    // RetroArch's files, read with the RetroArch config lock held. Unset: not ready.
    std::function<RaFiles()> files;
    std::string lock;                     // the RetroArch config lock (nanora::kRaConfigLock)
    std::vector<std::string> arcadeDirs;  // the arcade tables: the first that has the core's table, else the last
    std::string choicesFile;              // Game Options > Arcade Layout (nanoarcade::kChoicesFile)
    std::string sidecar;                  // the ownership sidecar (nanoowned::kOwnedFile)
    std::vector<std::string> profileDirs; // the hotkey profiles' folders (loadProfilesFrom)
    // The core options this platform sets for this device (W40-D2d, CU-CORES-4: Linux's from the
    // emulator definitions' core_options), written ifUnset by provision. Unset: none (Android).
    std::function<std::vector<nanora::CoreOptions>()> coreOptions;
    // The L3/R3 screen keys' state (provisionState on the firmware); unset: provisionState().
    std::function<ProvisionState()> state;
    // The Android emulators' own files are here (trigger pins, Dolphin Wii layouts, the /proc
    // running scan): the firmware. Linux's emulators are packages, not Android apps (CU-SYNC54).
    bool androidSteps = false;
    // The roots the launch-time run is kept to (provisionBeforeLaunchWith; the HotkeyPaths seam's
    // hotkeyLaunchRoots(), SYNC54 slice 3): kAppDataRoot in nanoHost(), Linux's config homes there.
    std::vector<std::string> launchRoots;
    // The emulators the platform's launcher knows to be running, added to the launch-time run's
    // running set (the seam's hotkeyRunningEmulators()). Unset: none.
    std::function<std::set<std::string>()> launchRunning;
    // Thimsy's shaders shipped in the image (shaderImage) and the folder the emulators' shader rules name
    // (shaderFolder), copied file by file where missing before the rules run (owner54-6). Empty: no copy
    // (Linux, whose rules name the RetroArch package's files; the HotkeyPaths seam's hotkeyShaderCopy).
    std::string shaderImage;
    std::string shaderFolder;
};
// A Host with Nano's own files: the lock, the arcade tables in /data/system/nano_xmb (to try a table
// on a device) then /system/etc/nano_xmb, the choices file, the sidecar and Android's hotkey profile
// folders (NanoHotkeysRun.cpp puts the platform's in their place). running and files unset.
Host nanoHost();

// Applies every profile's provision rules, except for the profiles of skipPkg (the app running now,
// which may write its settings back when it exits). Edits files that already exist; a rule with a
// "template" also makes its file when it is missing (and with "mkdir" the folders it needs inside
// the app's own folder), as the app would write it. Runs first, with Universal Hotkeys on or off, D1's
// MAME profiles and the platform's core options (Host::coreOptions), while RetroArch's settings folder is
// there, and the move of the emulators' L2/R2 key pins to the trigger axes (NanoTriggerPins.h); and after
// the rules RetroArch's menu on L1 + R1 + Start + Select, once (Android: nanora::raMenuComboOnce; on Linux it
// is one of the rules), then raComboSync, both also with them off. A profile whose app is being launched
// (launchMarkCovers) is left to the launch. provision() is provisionWith the platform's Host (NanoHotkeysRun.cpp).
void provision(const std::string& skipPkg);
void provisionWith(const Host& host, const std::string& skipPkg);

// The app-private folder the launch-time run is kept to on Android: /data/data/<package>/...
// (local storage, the folders Nano can make). Shared storage (FUSE) and the card are left to
// the background run. The platform's roots are the HotkeyPaths seam's hotkeyLaunchRoots()
// (Linux: where the definitions' config homes are; SYNC54 slice 3), which
// provisionBeforeLaunch passes; this constant is the Android default LaunchInputs carries.
inline constexpr const char* kAppDataRoot = "/data/data/";

// The profiles a launch of `pkg` provisions (provisionBeforeLaunch): the ones that name pkg and
// have a rule on a file under one of appRoots, unless one of their packages has a process (an app kept
// running writes its settings when it closes). The fallback profile ("*") names no app of its own.
std::vector<const Profile*> launchProfiles(const std::vector<Profile>& profiles, const std::string& pkg,
                                           const std::set<std::string>& running,
                                           const std::vector<std::string>& appRoots = {kAppDataRoot});

// The state now: the combo and Universal Hotkeys' properties and the device's stick clicks, as
// raComboSync reads them, Controller Enable, and the sidecar at nanoowned::kOwnedFile.
ProvisionState provisionState();

// What the launch-time run reads from the device, passed in so the host tests can run it.
struct LaunchInputs {
    std::string lockPath;         // the provisioning lock (nanora::kRaConfigLock on the device)
    int waitMs = 1000;            // how long a busy lock is waited for
    bool hotkeysOn = true;        // Universal Hotkeys on (off: only the rules marked "always")
    bool kept = false;            // a kept app (Keep in background): it may still be running
    std::vector<std::string> appRoots = {kAppDataRoot};
    std::function<std::set<std::string>()> running;   // the packages with a process, read under the lock
    // The L3/R3 screen keys' state (provisionState on the device), read only when rules run; unset:
    // ProvisionState() (no combo on the sticks, nothing recorded).
    std::function<ProvisionState()> state;
    long long nowMs = 0;          // CLOCK_BOOTTIME in ms, for the launch mark
};
enum class LaunchRun {
    kNoRules,   // no profile of pkg has a rule (nothing done, no mark)
    kKept,      // a kept app: left to the background run (it may be running)
    kBusy,      // the lock stayed busy for waitMs: left to the run holding it
    kRunning,   // the app has a process
    kDone,      // its rules were run
};
LaunchRun provisionForLaunch(const std::vector<Profile>& profiles, const std::string& pkg, const LaunchInputs& in);

// How long a launch step that no provisioning run makes up for (Dolphin's, the arcade remap, the DS and 3DS screen
// layout: nanodsl::beforeLaunch) waits for the config lock: longer than one pass of the multitap table
// (raMultitapInPasses), which may be running for minutes after an update, so it gets it in a gap. No longer
// than this: a launch must not hang on a run that does.
inline constexpr int kLaunchLockWaitMs = 1000;

// The launch mark (property kLaunchMarkProp, "<pkg> <boottime ms>"): set by a launch of an app with
// rules, so a background provisioning run (provision) that began before the launch does not edit
// that app's files while it starts (the app would undo the edits, or delete a file its first-start
// updates can't read). It counts for kLaunchMarkMs. Every step of the run treats the app as running
// meanwhile, the one-time ones too (MAME's profiles, the trigger pins, Dolphin's).
inline constexpr const char* kLaunchMarkProp = "sys.gammaos.nano.hotkeys_launch";
inline constexpr long long kLaunchMarkMs = 10000;
bool launchMarkCovers(const std::string& mark, const Profile& p, long long nowMs);

// Just before Nano starts `pkg` (its settings synced from the card first): the launched app's own
// provision rules on its private files only (hotkeyLaunchRoots: /data/data/ on Android,
// the config homes on Linux), so a first game right after an install or a Clear
// Data already has its hotkeys (WatermelonDS, SeedlessDS and others make their key files late or
// only on demand). A busy lock is waited for up to a second; nothing when the app has a
// process or is a kept app (`kept`, Nano's own sign, as a process list can miss a process named
// otherwise); no work for an app without rules. Logs the time it took (a warning from 50 ms).
// provisionBeforeLaunch() is provisionBeforeLaunchWith the platform's Host (NanoHotkeysRun.cpp): its
// profile folders, launchRoots, androidSteps (the /proc scan) and launchRunning.
void provisionBeforeLaunch(const std::string& pkg, bool kept = false);
void provisionBeforeLaunchWith(const Host& host, const std::string& pkg, bool kept);

// An app's settings file as provisioning reads one (Azahar's SharedPreferences for its user folder
// too): no link followed on the way or at the file, a plain file of one link, at most
// appdef::kMaxSettingsFile (16 MB). false, and `out` empty, otherwise (bmapsize56 review: root once
// read Azahar's preferences with no bound, through any link). The reading is NanoProvisionFile's.
bool readSettingsFile(const std::string& path, std::string* out);

// Thimsy's per-game arcade remap (NanoArcadeRemap.h, arcade_controls_plan.md §6.2), just before Nano
// launches RetroArch with corePath (".../fbneo_libretro_android.so"; only its file name counts) and
// romPath: under the RetroArch config lock (waited for up to a second; one still busy leaves it to the
// next launch), never while RetroArch runs, never over the player's own remap files, and nothing while
// RetroArch's settings folder is not there. Any other core does nothing. arcadeRemap() is
// arcadeRemapWith the platform's Host (NanoHotkeysRun.cpp).
void arcadeRemap(const std::string& corePath, const std::string& romPath);
void arcadeRemapWith(const Host& host, const std::string& corePath, const std::string& romPath);

// Thimsy's Wii Remote layouts for Dolphin (NanoDolphinWii.h), just before Nano launches Dolphin: as
// provisioning runs them, under the config lock (waited for up to a second); while Dolphin has a process only
// the profiles and game files. romPath and systemId (the ROM folder) name the game, whose disc id
// the Wii Remote 1 leak repair watches for at the next run; "" when the launch is no game's.
// dolphinWiiBeforeLaunch() is dolphinWiiBeforeLaunchWith the platform's Host (NanoHotkeysRun.cpp):
// nothing where the Android emulators' files are not (Host::androidSteps).
void dolphinWiiBeforeLaunch(const std::string& romPath = std::string(), const std::string& systemId = std::string());
void dolphinWiiBeforeLaunchWith(const Host& host, const std::string& romPath, const std::string& systemId);

// RetroArch's own menu combo follows the hotkey combo (NanoHotkeyCombo.h raComboPass: Hold Start instead
// of L3 + R3 while the hotkey combo is L3 + R3), in its default config and the one its launches pass. Not while
// RetroArch runs: it writes its settings when it closes, and the next run moves them again.
// raComboSync() is raComboSyncWith the platform's Host (NanoHotkeysRun.cpp).
void raComboSync();
void raComboSyncWith(const Host& host);

// The files a provision rule naming `path` edits: path, and for RetroArch's default config
// (defaultCfg) also raConfig, the one its launches pass (on the card when its folder is there), when
// that is another. Without defaultCfg: Android's (nanora::kRaDefCfgDir's retroarch.cfg).
std::vector<std::string> ruleFiles(const std::string& path, const std::string& raConfig);
std::vector<std::string> ruleFiles(const std::string& path, const std::string& raConfig, const std::string& defaultCfg);

// Where Move Emulator Files to microSD put the folders the rules name by their default place:
// PPSSPP's memory stick and Flycast's home folder. "" = not known (left at the default).
struct MovedFolders {
    std::string ppssppMemstick;
    std::string flycastHome;
};
MovedFolders movedFolders();   // read from the emulators' settings
// A rule's file in the folder its emulator now uses.
std::string relocatedFile(const std::string& path, const MovedFolders& moved);
// path with a link on its way (Dolphin's folders after the move) replaced by where it points, when
// `allowed` accepts that place; never through any other link. "" when the path holds a link that is
// not allowed (or a chain longer than a few links).
std::string throughMoveLinks(const std::string& path, const std::function<bool(const std::string&)>& allowed);
// throughMoveLinks for a folder that may itself be the link: the move links Dolphin's Config and
// GameSettings, not a folder above them. throughMoveLinks looks only at the folders ABOVE a path's
// last name (a settings file is never a link), so for these it gave the link back, and the steps
// that want a real folder passed it by without a word (test 57: slots56 never ran on a moved Dolphin).
std::string folderThroughMoveLinks(const std::string& dir, const std::function<bool(const std::string&)>& allowed);
// A folder Move Emulator Files made: <volume>/emulator_config/<emulator>/... on a card or drive, as
// /storage/<volume> or the card's own mount /mnt/media_rw/<volume>.
bool isCardEmulatorFolder(const std::string& path);

// A rule file path with its variables expanded (${sdcard}, ${azahar},
// ${flycast}, ${ra_autoconfig}); "" for an unknown variable or ${azahar}
// with no user folder yet, so the rule waits and never writes a literal
// ${...} path. Exposed for the host tests.
std::string expandProvisionPath(const std::string& path);

// One provision rule on the settings file at `path` (nanoprovision::provisionFile, NanoProvisionFile.h).
// A rule Nano does not understand (unknown mode/format/variable, malformed values/defaults/players/slots;
// nanoprovision::validRule) is refused whole: no folder, template or record is made.
void provisionFile(const std::string& path, const njson::Value& rule, const ProvisionState& st = ProvisionState());

// The microSD settings sync (NanoMenu::emuSettingsSync) putting the card's copy `text` in the place of the
// app's settings file `path`; `write` does it and says whether it went through. The player bindings are
// recorded as done for a path, whatever the file then holds, so a copy from before the player slots (it
// names none of them) would leave players 2 and up unbound for good: their records on that file are dropped
// with it, and the next provisioning run or launch fills them in again, only where the copy has none or the
// app's default. A copy that names a slot is newer: what it leaves unbound is the user's choice, and its
// records stay, as do all plain "once" ones. False, with nothing written or dropped, when the provisioning
// lock stayed busy for waitMs (tried again at the next sync), or when `write` failed.
bool restoreSettings(const std::string& path, const std::string& text, const std::function<bool()>& write,
                     const ProvisionState& st, int waitMs = 1000);

}  // namespace nanohotkeys
}  // namespace android
