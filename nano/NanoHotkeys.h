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
};
// A Host with Nano's own files: the lock, the arcade tables in /data/system/nano_xmb (to try a table
// on a device) then /system/etc/nano_xmb, the choices file, the sidecar and Android's hotkey profile
// folders (NanoHotkeysRun.cpp puts the platform's in their place). running and files unset.
Host nanoHost();

// Applies every profile's provision rules, except for the profiles of skipPkg (the app running now,
// which may write its settings back when it exits) and of the emulators that run. Only edits files
// that already exist. Runs raComboSync first, with Universal Hotkeys on or off, D1's MAME profiles
// and the platform's core options (Host::coreOptions), while RetroArch's settings folder is there. provision() is provisionWith the platform's
// Host (NanoHotkeysRun.cpp).
void provision(const std::string& skipPkg);
void provisionWith(const Host& host, const std::string& skipPkg);

// Thimsy's per-game arcade remap (NanoArcadeRemap.h, arcade_controls_plan.md §6.2), just before Nano
// launches RetroArch with corePath (".../fbneo_libretro_android.so"; only its file name counts) and
// romPath: under the RetroArch config lock (not waited for: a busy lock leaves it to the next
// launch), never while RetroArch runs, never over the player's own remap files, and nothing while
// RetroArch's settings folder is not there. Any other core does nothing. arcadeRemap() is
// arcadeRemapWith the platform's Host (NanoHotkeysRun.cpp).
void arcadeRemap(const std::string& corePath, const std::string& romPath);
void arcadeRemapWith(const Host& host, const std::string& corePath, const std::string& romPath);

// RetroArch's own menu combo follows the hotkey combo (NanoHotkeyCombo.h raComboPass: Hold Start
// while the hotkey combo is L3 + R3), in its default config and the one its launches pass. Not while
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
// A folder Move Emulator Files made: <volume>/emulator_config/<emulator>/... on a card or drive, as
// /storage/<volume> or the card's own mount /mnt/media_rw/<volume>.
bool isCardEmulatorFolder(const std::string& path);

// One provision rule on the settings file at `path` (nanoprovision::provisionFile, NanoProvisionFile.h).
void provisionFile(const std::string& path, const njson::Value& rule);

}  // namespace nanohotkeys
}  // namespace android
