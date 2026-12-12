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
};

// What to seed one emulator with: folders (for RetroArch, the one start folder).
struct Seed {
    std::string pkg;
    std::vector<Folder> folders;
};

// Whether an emulator has a writer.
bool hasWriter(const std::string& pkg);

// The seeds: per emulator, the system folders of the systems it plays that are on a mounted volume,
// exist and can be given (folderOf), each once (case ignored), internal storage first then the cards by
// volume. RetroArch gets one folder instead: romsRoot when it holds one of its systems' folders, else
// the folder they all share, else nothing. Emulators with no writer are left out.
std::vector<Seed> plan(const std::string& romsRoot, const std::vector<SystemFolders>& systems,
                       const std::function<bool(const std::string& volume)>& mounted,
                       const std::function<bool(const std::string& path)>& exists);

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
// WatermelonDS's rom_search_dirs (a key of upstream melonDS-android) and SeedlessDS's folders (key not
// checked against its source: edited only when the file already has it): a <set> of <string> tree URIs.
Result mergeWatermelon(std::string* text, const std::vector<std::string>& values, std::string* why);
Result mergeSeedless(std::string* text, const std::vector<std::string>& values, std::string* why);

// Where each writer's file is, is the platform's (Env::fileOf): the Android paths are the firmware's
// EmulatorPaths (romSeedSettingsFile, CU-W40-C1), RetroArch's config the menu's.
struct Writer {
    const char* pkg;
    bool needsGrant;      // reads its folders only through a grant (as if picked in the folder picker)
    bool shared;          // the file is on shared storage (not in the app's own /data/data folder)
    bool uri;             // the folders are tree URIs (else plain paths)
    Result (*merge)(std::string*, const std::vector<std::string>&, std::string*);
};
const std::vector<Writer>& writers();
inline constexpr size_t kMaxFileSize = 16u << 20;

// RetroArch's settings file that its writer edits, from the platform's RetroArch files
// (nanoplat::RetroArchFiles): the retroarch.cfg the next launch passes (launchConfig; "" names the
// default config), where Nano reaches it (raw; unset: as it is). "" while RetroArch's settings folder
// is not there (ready false): the seed waits, as for a file not made yet. The firmware's files give
// the path NanoMenuRomSeed.cpp read before (raRawPath of raLaunchConfigNow); Linux's give
// /storage/.config/retroarch/retroarch.cfg (C2).
std::string retroarchSeedFile(bool ready, const std::string& defaultConfig, const std::string& launchConfig,
                              const std::function<std::string(const std::string&)>& raw);

// On the device: sdReadPrefs / sdReadFile, sdWriteAppFile / raEditFile, sdUriGrant, packageRunning
// (NanoMenuRomSeed.cpp).
struct Env {
    std::function<bool(const std::string& pkg)> installed;
    std::function<bool(const std::string& pkg)> running;
    // The file as it is: false when it is not there (or cannot be read).
    std::function<bool(const std::string& path, bool shared, std::string* out)> read;
    // The file replaced by `updated` only while it still holds `original`.
    std::function<bool(const std::string& path, bool shared, const std::string& original,
                       const std::string& updated)>
        write;
    // A copy of the file before Nano's first edit of it (kept once); false = no copy, no edit.
    std::function<bool(const std::string& pkg, const std::string& path, const std::string& text)> backup;
    std::function<bool(const std::string& pkg, const Folder&)> grant;   // answered "ok"
    // The emulator's settings file this writer edits: "" when there is none (not on this platform, or
    // RetroArch's config not found).
    std::function<std::string(const std::string& pkg)> fileOf;
    // Nano's own record (outside the emulator's files) of the folders it offered an emulator, as
    // sameFolderKey keys. A folder in it is not added again, so one the user removed stays removed.
    // Both optional (no record = every run offers everything).
    std::function<std::set<std::string>(const std::string& pkg)> offered;
    std::function<void(const std::string& pkg, const std::vector<std::string>& keys)> noteOffered;
};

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
};
// Seeds every emulator of `seeds` that has a writer. One Report each.
std::vector<Report> sync(const Env& env, const std::vector<Seed>& seeds);
// Every emulator is done for now (nothing is waiting for a later try).
bool allSettled(const std::vector<Report>& reports);

}  // namespace nanoromseed
}  // namespace android
