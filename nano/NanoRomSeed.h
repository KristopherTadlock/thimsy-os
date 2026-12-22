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

// Each emulator's own "ROM folder(s)" setting seeded with the system folders Nano already knows (item
// romseed49). When the ROMs folder of ES-DE changes, or the ES-DE card's systems are imported, an
// emulator that plays a system gets that system's folder in its own list, so opening it directly (its
// game list, its per-game settings) shows the games with nothing added by hand.
//
// Only ever added to: a folder the user already named in an emulator stays, in its place, and a single
// folder setting (RetroArch's file browser start folder, Azahar's game folder) is written only while
// it is empty. An emulator that is running is not touched (it writes its settings back when it
// closes: tried again later), a file that does not parse as expected is left alone with a reason, and
// the file is copied once to Nano Backup before its first edit.
//
// No Android UI code, so host tests can use it (NanoMenuRomSeed.cpp runs it on the device).
#pragma once

#include <functional>
#include <set>
#include <string>
#include <vector>

namespace android {
namespace nanoromseed {

inline constexpr const char* kRetroarchPkg = "com.retroarch.aarch64";
inline constexpr const char* kFlycastPkg = "com.flycast.emulator";
inline constexpr const char* kFlycastCfgName = "emu.cfg";   // in Flycast's home folder
inline constexpr const char* kPpssppPkg = "org.ppsspp.ppsspp";
inline constexpr const char* kPpssppIniRel = "/PSP/SYSTEM/ppsspp.ini";   // below its memory stick
// M64Plus FZ: no folder setting; its library file is written instead (NanoM64Library, romseed53-3).
inline constexpr const char* kM64Pkg = "org.mupen64plusae.v3.fzurita";
// romseed53-7: SeedlessDS's library file and YabaSanshiro 2's settings, both made by Nano when the app has none yet.
inline constexpr const char* kSeedlessPkg = "com.seedlessds.app";
inline constexpr const char* kYaba2Pkg = "org.devmiyax.yabasanshioro2";
// YabaSanshiro 2's versionCode (1.20.55's app/build.gradle; Thimsy's builds keep it): its version note's value.
inline constexpr int kYaba2VersionCode = 372;
// A settings file with nothing in it, as Android writes one: what Nano starts from when it makes the file.
inline constexpr const char* kEmptyPrefs = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n</map>\n";

// A folder on user storage: the volume ("primary" or a card's uuid) and the path below its root.
struct Folder {
    std::string volume;
    std::string rel;   // "Roms/Sony Playstation 2", no leading or trailing slash
    bool operator==(const Folder& o) const { return volume == o.volume && rel == o.rel; }
};

// A path as Nano lists it (/data/media/0, /sdcard, /storage/emulated/0, /storage/self/primary, or
// /storage/<uuid> and /mnt/media_rw/<uuid>) below the volume's root. False for a volume's root, for
// any other place, and for the folders system_server never gives an app (Android, DCIM, Pictures,
// Movies, Recordings, Documents, Nano Backup; names with : | \ or control characters, . and ..).
bool folderOf(const std::string& path, Folder* out);
// The folder as apps see it: /storage/emulated/0/<rel>, /storage/<uuid>/<rel>.
std::string folderPath(const Folder& f);
// As Uri.toString() writes DocumentsContract.buildTreeDocumentUri's: what the folder picker gives an app.
std::string folderUri(const Folder& f);
// The same folder in any spelling (a tree URI, or a path as folderOf reads it) gives the same key, case
// and slashes at the ends ignored; any other text gives itself (lower case, trimmed).
std::string sameFolderKey(const std::string& value);

// One enabled system of Nano's and the folders it scans that exist (NanoMenu::buildScanCandidates).
struct SystemFolders {
    std::string system;
    std::string pkg;   // the player: the system's launch package, kRetroarchPkg for a core
    std::vector<std::string> dirs;
    // The folder to make when none of dirs is there (a fresh install); "" = never made. The caller sets it
    // only for a system whose player is installed and that has no folder of the user's own choosing.
    std::string makeDir;
};

// What to seed one emulator with: folders (for RetroArch, the one start folder).
struct Seed {
    std::string pkg;
    std::vector<Folder> folders;
};

// The volume a path is on ("primary" or a card's uuid), as folderOf reads the volume; the rest of the
// path is not checked (a volume's root, or ".." in it, still gives its volume). "" for any other place.
std::string volumeOf(const std::string& path);

// romlib52: SystemFolders::makeDir for a system that has no folder yet (a fresh install): romDir in the
// ROM folder found (romsRoot; "" = none found, then ROMs on internal storage), or "" for none. Only
// when that folder is on the volume of the ROM folder ES-DE is set to (configuredRoot) and the volume
// is mounted: a card that holds the ROMs but is out or not mounted yet, or a ROM folder found in its
// place on another volume, gets nothing made there. Nor a folder in done (sameFolderKey keys: the
// folders offered to the emulator, and those Nano made before, so one the user deleted stays deleted).
// Nor for a system whose folder is in done on any volume, under any of its folder names (aliases: romDir
// and the other names of its group the user did not remove; a done key's last part, lower case): with
// no ES-DE, or ES-DE set to internal storage, a library on a card that is out or mounts late still gets
// no internal folder in its place.
std::string makeDirFor(const std::string& romsRoot, const std::string& configuredRoot, const std::string& romDir,
                       const std::function<bool(const std::string& volume)>& mounted,
                       const std::set<std::string>& done, const std::vector<std::string>& aliases = {});

// Whether an emulator has a writer.
bool hasWriter(const std::string& pkg);

// romseed53-1 (owner 2026-12-16): the emulators a system's folders go to. The player first (when it has a
// writer), then every other emulator with a writer that can play the system: its own table, matched against
// any of the system's names (Nano's id, its ROM folder, ES-DE's name; any case), and RetroArch when one of
// its cores can play it (retroarchCan: the caller asks ES-DE's table). Each once. The caller keeps only the
// installed ones. A standalone emulator offered for a mixed folder (Flycast for arcade or MAME) is not in
// the table: only the systems it was made for.
std::vector<std::string> seedersFor(const std::vector<std::string>& names, const std::string& player, bool retroarchCan);

// The seeds: per emulator, the system folders of the systems it plays that are on a mounted volume,
// exist and can be given (folderOf), each once (case ignored): those in ES-DE's ROM folder (romsRoot) first,
// then internal storage, then the cards by volume (a single setting, PPSSPP's CurrentDirectory or Azahar's
// game_path, takes the first: the folder ES-DE plays the games from, not an empty internal default, romseed53). A system with a makeDir and no folder there gets that folder made first (make answers whether it
// is there now; no make = none is made). RetroArch gets one folder instead: romsRoot when it holds one of its systems' folders, else
// the folder they all share, else nothing. Emulators with no writer are left out.
std::vector<Seed> plan(const std::string& romsRoot, const std::vector<SystemFolders>& systems,
                       const std::function<bool(const std::string& volume)>& mounted,
                       const std::function<bool(const std::string& path)>& exists,
                       const std::function<bool(const std::string& path)>& make = nullptr);

// ---- the writers: a settings text in, the text with the folders merged in out ----

enum class Result {
    kUnchanged,   // everything is there already (or a single setting holds the user's value)
    kMerged,      // *text has the folders
    kSkip,        // not edited: *why says why (a file that is not what it should be)
};
// values: the folders as the setting spells them (folderUri, or folderPath for RetroArch).
// ARMSX2: ARMSX2.xml's romsDirs, a JSON list of tree URIs inside one <string>.
Result mergeArmsx2(std::string* text, const std::vector<std::string>& values, std::string* why);
// Dolphin.ini [General] ISOPaths (the count) and ISOPath0.. (one folder each).
Result mergeDolphin(std::string* text, const std::vector<std::string>& values, std::string* why);
// retroarch.cfg rgui_browser_directory (the file browser's start folder), only while it is empty or "default": values[0].
Result mergeRetroarch(std::string* text, const std::vector<std::string>& values, std::string* why);
// Azahar's game_path (one tree URI), only while it is empty: values[0].
Result mergeAzahar(std::string* text, const std::vector<std::string>& values, std::string* why);
// PPSSPP's ppsspp.ini (in <memory stick>/PSP/SYSTEM; plain paths: Nano gives it all-files access):
// [PinnedPaths] gets the missing folders as Path<n> (each once in any spelling; the section is added at
// the end when there is none), and [General] CurrentDirectory (the folder its Games tab opens at) is set
// to values[0] only while it is empty or one of PPSSPP's own default places (the memory stick or its
// PSP folder, internal storage's root or its PSP folder): a folder the player browsed to stays. The
// memory stick is the ini file's (iniPath: "<stick>/PSP/SYSTEM/ppsspp.ini", raw or /storage spelling;
// "" = not known). A byte order mark, CRLF and every other line stay. Two [General] or [PinnedPaths]
// sections are left alone.
Result mergePpssppAt(std::string* text, const std::vector<std::string>& values, const std::string& iniPath,
                     std::string* why);
Result mergePpsspp(std::string* text, const std::vector<std::string>& values, std::string* why);
// Flycast's emu.cfg, [config] Dreamcast.ContentPath (its game folders, split by ';'), only while it is empty or
// missing: the folders joined with ';' (plain paths). One that holds a ';' or a quote is not listed.
// Every other line, and a path the player set, stays. No [config] section: one is added at the end.
Result mergeFlycast(std::string* text, const std::vector<std::string>& values, std::string* why);
// WatermelonDS's rom_search_dirs (a key of upstream melonDS-android) and SeedlessDS's folders: a <set> of
// <string> tree URIs, made when the file has none. SeedlessDS 1.0.1 (RomLibrary.kt): rom_library.xml's string set
// "folders", each Uri.toString() of a tree its folder picker gave (taken as a persisted read/write grant); every
// other key has a default. It lists the game files directly in each folder (not in subfolders), read again each
// time its library screen opens (romseed53-7: read in its source; before, the set was edited only when there).
Result mergeWatermelon(std::string* text, const std::vector<std::string>& values, std::string* why);
Result mergeSeedless(std::string* text, const std::vector<std::string>& values, std::string* why);
// romseed53-7: YabaSanshiro 2's game folders, pref_game_directory in its default settings file
// (org.devmiyax.yabasanshioro2_preferences.xml; GameDirectoryManager, YabauseStorage.generateGameDB): one
// <string>, the folders split by ';' (plain paths or tree URIs; the app writes a ';' after each). The missing
// folders are added at the end, each once in any spelling; every folder there stays, in its place. A folder
// holding a ';' cannot be listed and is left out. Missing: made with the folders (the app then still scans its own
// default games folder, which it always adds). The app scans its folders (subfolders too) each time its list
// opens, by path with All files access.
Result mergeYaba2(std::string* text, const std::vector<std::string>& values, std::string* why);
// romseed53-7: YabaSanshiro 2's app_metadata.xml: <int name="last_version_code"> set to code only while it is 0 or
// missing (kUnchanged otherwise). At its first start with no note, a default settings file that holds anything is
// taken for an upgrade from its old release and every setting is reset (PreferencesManager.
// performVersionMigrationIfNeeded), the folders Nano wrote included: the note is written before them.
Result mergeVersionNote(std::string* text, int code, std::string* why);
// Joey64's launcher_settings.preferences_pb (an androidx DataStore, a protobuf): the string set rom_folders, one
// tree URI each. Every other setting is copied as it was; a file that is not a settings file is left alone.
Result mergeJoey64(std::string* text, const std::vector<std::string>& values, std::string* why);
// The same file's string set `key`: mergeJoey64 is key "rom_folders" (Android's tree URIs); Linux's Joey64 reads
// its own key, "rom_folders_linux", absolute paths (the fork's per-platform value rule, item 4 section 7: a
// folder reference is written only by its platform and kept by the other). CU-JOEY64-LINUX-5.
Result mergeJoey64Key(std::string* text, const std::vector<std::string>& values, const std::string& key,
                      std::string* why);
Result mergeJoey64Linux(std::string* text, const std::vector<std::string>& values, std::string* why);

// Where each writer's file is, is the platform's (Env::fileOf): the Android paths are the firmware's
// EmulatorPaths (romSeedSettingsFile, CU-W40-C1), RetroArch's config the menu's.
struct Writer {
    const char* pkg;
    bool needsGrant;      // reads its folders only through a grant (as if picked in the folder picker)
    bool shared;          // the file is on shared storage (not in the app's own /data/data folder)
    bool uri;             // the folders are tree URIs (else plain paths)
    Result (*merge)(std::string*, const std::vector<std::string>&, std::string*);
    // When set, used instead of merge: it also gets the file's path (PPSSPP's memory stick is the ini's).
    Result (*mergeAt)(std::string*, const std::vector<std::string>&, const std::string& file, std::string*) = nullptr;
    // Holds one value, written only while it is empty (RetroArch's start folder, Azahar's game_path, Flycast's
    // ContentPath): only the folders the file then names count as offered (romseed53 review: a folder it never
    // got, because the setting held a value, stays open for later).
    bool single = false;
    // romseed53-3: the emulator has no folder setting; its game library is written (Env::library), after its
    // folders are granted. merge is not used.
    bool library = false;
    // romseed53-7: the app reads a missing file as empty (never opened, or its data cleared): when Env::absent says
    // it is not there, Nano makes it (kEmptyPrefs and the folders). The app's state is new then, so every folder
    // is offered again (what Nano offered an earlier install went with its data).
    bool create = false;
    // romseed53-7: a version note (a settings file, as root reaches it) set to versionCode before the file is
    // written, while it is 0 or missing (mergeVersionNote; YabaSanshiro 2's app_metadata.xml).
    // Where it is, is the platform's (Env::versionNoteOf; SYNC54 slice 2).
    bool versionNote = false;
    int versionCode = 0;
    // CU-JOEY64-LINUX-5: the writer's form where the platform gives the emulator plain folders
    // (Env::plainFolders; the EmulatorPaths seam's romSeedPlainFolders): no grant, plain paths, the file
    // edited in place (as a shared file is) and this merge. Joey64 on Linux: its DataStore's
    // rom_folders_linux. nullptr: the writer has one form.
    Result (*mergePlain)(std::string*, const std::vector<std::string>&, std::string*) = nullptr;
};
const std::vector<Writer>& writers();
// The writer for pkg as this platform uses it: its plain form (Writer::mergePlain) when plainFolders says the
// platform hands pkg plain folders, else the table's row. nullptr when pkg has no writer. *scratch holds a
// plain form.
const Writer* writerFor(const std::string& pkg, const std::function<bool(const std::string&)>& plainFolders,
                        Writer* scratch);
inline constexpr size_t kMaxFileSize = 16u << 20;

// RetroArch's settings file that its writer edits, from the platform's RetroArch files
// (nanoplat::RetroArchFiles): the retroarch.cfg the next launch passes (launchConfig; "" names the
// default config), where Nano reaches it (raw; unset: as it is). "" while RetroArch's settings folder
// is not there (ready false): the seed waits, as for a file not made yet. The firmware's files give
// the path NanoMenuRomSeed.cpp read before (raRawPath of raLaunchConfigNow); Linux's give
// /storage/.config/retroarch/retroarch.cfg (C2).
std::string retroarchSeedFile(bool ready, const std::string& defaultConfig, const std::string& launchConfig,
                              const std::function<std::string(const std::string&)>& raw);

enum class Outcome {
    kSeeded,         // edited
    kUnchanged,      // it has them already
    kNotInstalled,
    kSkipped,        // left alone for a reason that will not change by itself (see note)
    kLater,          // running, no settings file yet, a grant or the write failed: try again
};
struct Report {
    std::string pkg;
    Outcome outcome = Outcome::kUnchanged;
    std::string note;
    std::string file;   // a further file of the emulator (Env::moreFilesOf); "" for its own one
};
// On the device: sdReadPrefs / sdReadFile, sdWriteAppFile / raEditFile, sdUriGrant, packageRunning
// (NanoMenuRomSeed.cpp).
struct Env {
    std::function<bool(const std::string& pkg)> installed;
    std::function<bool(const std::string& pkg)> running;
    // The file as it is: false when it is not there (or cannot be read).
    std::function<bool(const std::string& path, bool shared, std::string* out)> read;
    // The file replaced by `updated` only while it still holds `original`; original "" = made, only while the
    // file is still not there (Writer::create).
    std::function<bool(const std::string& path, bool shared, const std::string& original,
                       const std::string& updated)>
        write;
    // romseed53-7: the file is surely not there (no file and no Android backup of it; a file that cannot be read is
    // not "absent"). Optional: without it no file is made.
    std::function<bool(const std::string& path, bool shared)> absent;
    // A copy of the file before Nano's first edit of it (kept once); false = no copy, no edit.
    std::function<bool(const std::string& pkg, const std::string& path, const std::string& text)> backup;
    std::function<bool(const std::string& pkg, const Folder&)> grant;   // answered "ok"
    // The emulator's settings file this writer edits (the EmulatorPaths seam for a fixed file;
    // RetroArch's config and Flycast's emu.cfg are found by the caller): "" when there is none
    // (not on this platform, or not made yet).
    std::function<std::string(const std::string& pkg)> fileOf;
    // A writer's version note file (Writer::versionNote; the EmulatorPaths seam's
    // romSeedVersionNoteFile): "" when this platform has none, and then a writer that needs
    // one is left for later rather than written without it. Optional: without it, likewise.
    std::function<std::string(const std::string& pkg)> versionNoteOf;
    // romseed53: more files of such a writer, each seeded on its own (RetroArch: the config its launches pass
    // when that is not the default one fileOf gives). Optional. A file here keeps its own record, under
    // "<pkg>@<file>", so a folder offered to one config is still offered to the other.
    std::function<std::vector<std::string>(const std::string& pkg)> moreFilesOf;
    // Nano's own record (outside the emulator's files) of the folders it offered an emulator, as
    // sameFolderKey keys. A folder in it is not added again, so one the user removed stays removed.
    // Both optional (no record = every run offers everything).
    std::function<std::set<std::string>(const std::string& pkg)> offered;
    std::function<void(const std::string& pkg, const std::vector<std::string>& keys)> noteOffered;
    // romseed53: the folders the emulator holds a persisted grant for now (sameFolderKey keys; on the device
    // read from system_server's urigrants.xml, persistedGrants). A folder offered before and still listed in the
    // settings but not granted (the emulator reinstalled or its data cleared, which drops its grants, and its
    // settings restored from the card) is given again. Optional: without it a folder offered before is taken as
    // given.
    std::function<std::set<std::string>(const std::string& pkg)> grantedOf;
    // romseed53-3: a library writer's run (M64Plus FZ's romInfoCache.cfg, nanom64::syncLibrary) over the
    // seed's folders, granted to it first. Optional: without it such a writer is left alone (kSkipped).
    std::function<Report(const Seed& seed)> library;
    // CU-JOEY64-LINUX-5: true when this platform gives pkg plain folders (no grant, paths) and a writer with
    // a plain form uses it (Writer::mergePlain; the EmulatorPaths seam's romSeedPlainFolders). Optional:
    // without it every writer is the table's row (the firmware).
    std::function<bool(const std::string& pkg)> plainFolders;
};

// romseed53 (review): the folders pkg holds a persisted read grant for, as system_server keeps them in
// /data/system/urigrants.xml (UriGrantsManagerService.writeGrantedUriPermissions: Android's binary XML, "ABX",
// or text XML): the sameFolderKey keys of the <uri-grant> uri of every grant with targetPkg == pkg, user 0
// and read access (modeFlags bit 1). "" (no file) = no grants. False for anything that is neither format.
bool persistedGrants(const std::string& file, const std::string& pkg, std::set<std::string>* keys);

// Seeds every emulator of `seeds` that has a writer. One Report each.
std::vector<Report> sync(const Env& env, const std::vector<Seed>& seeds);
inline constexpr const char* kNoSettingsYet = "no settings file yet";   // a kLater Report's note
// Every emulator is done for now (nothing is waiting for a later try).
bool allSettled(const std::vector<Report>& reports);
// romseed53 (review): the same, but an emulator that is no system's player (players) and only has no settings
// file yet does not hold the run open: one never opened (SeedlessDS beside WatermelonDS, PPSSPP beside a core)
// would otherwise keep every home start seeding and polling. The caller runs again once that file is there.
bool allSettled(const std::vector<Report>& reports, const std::set<std::string>& players);
// The emulators of reports that are no player and wait only for their settings file (looked at by the caller).
std::set<std::string> awaitingSettings(const std::vector<Report>& reports, const std::set<std::string>& players);

}  // namespace nanoromseed
}  // namespace android
