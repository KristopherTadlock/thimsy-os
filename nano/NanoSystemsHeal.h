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

// The game systems Nano falls back to, and the repair of a systems config that holds them where the
// build ships other cores (NanoMenuXmb.cpp); the systems and picks the card's files keep, and the lock
// both Nano processes take around the picks file they both write. No Android or NanoMenu
// dependencies, so host tests can use it.
#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace android {
namespace njson {
class Value;
}  // namespace njson
namespace nanosys {

// The build's game systems, which first-boot setup copies to /data/system/nano_systems.json. Only
// some builds have it; without it Nano's own table is the default.
inline constexpr const char* kBundledSystems = "/system/etc/gammaos/nano_systems.json";

// Equivalent ROM folder names across nano / Daijishou / ES-DE / RetroArch, so a system's ROMs are
// found regardless of which folder-naming convention the user organized by. ES-DE for example uses
// "megadrive" for Genesis and "n3ds" for 3DS. Returns romDir as given plus the other names of its
// group in lowercase. (Folder list from retrogamecorps/ES-DE-Directories + the libretro/Daijishou
// conventions.)
std::vector<std::string> romFolderAliases(const std::string& romDir);

// The catalog platform the folder auto-add makes of a ROM folder: the platform named like the folder,
// else the first (in platformIds order) of its romFolderAliases. platformIds are lowercase; the
// result indexes them, -1 when none matches.
int platformForFolder(const std::string& folder, const std::vector<std::string>& platformIds);

// Folder names Nano's own systems scanned as another's through test 27 (Satellaview, Sufami Turbo and
// Super Game Boy games as SNES ones, 64DD as N64, Neo Geo CD as Neo Geo, SuperGrafx as TurboGrafx-16,
// ZX81 as ZX Spectrum) and add-ons without a system of their own then, each now in an alias group of
// its own (its own catalog platform's), with the names of those groups.
const std::vector<std::string>& splitOffFolders();

// True when the folder holds, directly or one folder down, a file with one of acceptExts
// (comma-separated, dotted: ".sfc,.bs", any case) or a common ROM archive (.zip, .7z, .chd). Bounded,
// so a large or networked folder cannot stall: ES-DE's rule that a folder is a system only when it
// holds games.
bool folderHasRom(const std::string& path, const std::string& acceptExts);

// Every drive vold has mounted (a folder in mediaRw, /mnt/media_rw) is mounted for apps too: its
// /storage/<vol> is a mount point in mounts (/proc/self/mounts' text). The apps' mount can come
// seconds after the raw one, and until then the drive's folders are not seen under /storage.
bool drivesServed(const std::string& mediaRw, const std::string& mounts);

// A split-off folder right under a ROM root, and its catalog platform (platformForFolder).
struct FoundFolder {
    std::string name;
    std::string path;
    int platform = -1;
};

// The split-off folders (any case) right under roots whose platform is in platformIds and which hold
// its games (folderHasRom with extsFor(platform)).
std::vector<FoundFolder> findSplitOffFolders(const std::vector<std::string>& roots,
                                             const std::vector<std::string>& platformIds,
                                             const std::function<std::string(int)>& extsFor);

// What the repair needs to know of a system.
struct SysCore {
    std::string id;
    std::string romDir;
    std::string shortname;
    bool builtin = false;
    bool libretro = false;   // a RetroArch core launch (else an app's)
    std::string coreSo;
    std::string package;                // the app it starts (not libretro)
    std::vector<std::string> folders;   // the folders it scans, when chosen (absolute paths)
};

// Two systems for the same games: the same id, folders of one alias group (romFolderAliases of the
// id or the folder, so a system the emulator catalog made keeps matching: "coleco" is ColecoVision,
// "tgcd" TurboGrafx-CD), the same ES-DE system (esdesys::esdePlatformSystemName: "3ds" is n3ds), a
// chosen folder named like the other's, or chosen folders one inside the other.
bool sameSystem(const SysCore& a, const SysCore& b);

struct CoreRepair {
    size_t index;         // into the systems given
    std::string coreSo;   // the build's core for it
};

// Nano's own table names cores a build need not ship (Nestopia for NES, Gambatte for Game Boy, where
// Thimsy ships Mesen and SameBoy). A Nano that started before setup copied the build's config held
// that table, and anything it saved then replaced the build's config with it. A built-in system
// still on its core from Nano's table (builtinCores: id -> core), with that core not installed, gets
// the build's core for the same system, when that one is installed. coreInstalled is asked only
// about the cores of such systems.
std::vector<CoreRepair> staleCoreRepairs(const std::vector<SysCore>& systems, const std::vector<SysCore>& bundled,
                                         const std::vector<std::pair<std::string, std::string>>& builtinCores,
                                         const std::function<bool(const std::string&)>& coreInstalled);

// The build's built-in systems that no system is the same as (sameSystem), as indexes into bundled.
std::vector<size_t> missingBundledSystems(const std::vector<SysCore>& systems, const std::vector<SysCore>& bundled);

struct SplitAdd {
    int platform;                       // into the platformIds given
    std::vector<std::string> folders;   // its found folders, each a scan source
};

// The systems the split-off folders heal adds: one per platform of found, with its folders that no
// system scans already (sameSystem with a system of the platform choosing the folder: one of the same
// platform, one that chose the folder or a folder around it). Platforms in order of first appearance.
std::vector<SplitAdd> splitFolderAdds(const std::vector<SysCore>& systems, const std::vector<FoundFolder>& found,
                                      const std::vector<std::string>& platformIds);

// One of a platform's players in Nano's emulator catalog (ps3xmb/daijishou), as it launches.
struct Player {
    std::string name;   // the catalog's player name ("RetroArch 64 - mednafen_wswan", "SwanEmu")
    bool libretro = false;
    std::string coreSo;
    std::string package;
};

// How the emulator picker shows a player: "RetroArch 64 - mgba" -> "mgba (RetroArch)".
std::string playerLabel(const std::string& name);

// A platform's players in the emulator picker's order: those that run (all of them, *noneReady set,
// when none does), RetroArch cores first, then by label (case-insensitive).
std::vector<size_t> playerChoices(const std::vector<Player>& players, const std::function<bool(const Player&)>& runs,
                                  bool* noneReady);

// A system the emulator catalog made (not built in) that starts one of its platform's players, which
// cannot run here (its core is not in RetroArch's cores, its app is not installed): the player it
// gets, the first in playerChoices order that runs, as an index into players. -1 for any other system,
// and when no player runs. coreInstalled is false for every core before the user is unlocked, so the
// caller waits for that first.
int playerRepair(const SysCore& system, const std::vector<Player>& players,
                 const std::function<bool(const std::string&)>& coreInstalled,
                 const std::function<bool(const std::string&)>& packageInstalled);

// The first of players that runs, in playerChoices order, as an index into players; -1 when none
// runs. playerRepair's pick, and (OA-38) what a launch of a system the emulator catalog made starts
// when its emulator cannot run here and it has no image default that can, for that launch only.
int firstPlayerThatRuns(const std::vector<Player>& players,
                        const std::function<bool(const std::string&)>& coreInstalled,
                        const std::function<bool(const std::string&)>& packageInstalled);

// OA-46 (per_device_config_plan.md 2.3): the launch fields of a system in the card's nano/systems.json
// (launchType, coreSo, package, launchArgs, intentTemplate) are per device, so a writer keeps the
// card's as it read them. *mine, one system's entry as this device writes it, takes them from card,
// the card's entry for the same system: each one card has, copied as it is; each one it lacks, left
// out of *mine. Every other field stays this device's, in its place. Nothing when either is no object.
void keepCardLaunchFields(njson::Value* mine, const njson::Value& card);

// OA-56's one view of this device's systems and the card's. A system made while no card was in use is
// this device's own (deviceOnly) and is never written into a card's systems list; the view shows it
// beside the card's. The systems that go into the card's lists (nano/systems.json and
// custom_systems/es_systems.xml): all but this device's own, as indexes into deviceOnly (each
// system's flag, in order), in order.
std::vector<size_t> cardSystems(const std::vector<bool>& deviceOnly);

// Whether this device's own system is the same system as the card's with its id (OA-56), so that the
// view shows one system, not two. It is when both ROM folders name one catalog platform (samePlatform:
// an auto-added system, or one made from the emulator catalog, always names one), or when both have
// one ROM folder (sameRomDir) and this device's scans no folder the card's does not (unscanned, from
// foldersNotScanned). Then the card's entry is used for display and this device keeps only its own
// launch fields (OA-46), and its folders the card's does not scan stay this device's
// (XmbSystem::deviceSources), so none of its games leaves the view. Anything else (two devices' "New
// System", each with folders of its own) is a different system, kept apart (deviceOnlyKept).
bool deviceOnlyIsCards(bool samePlatform, bool sameRomDir, const std::vector<std::string>& unscanned);

// Those of folders (in order, each once) that scanned, a system's scan folders, does not have. Folders
// are compared as written, with a trailing '/' left out.
std::vector<std::string> foldersNotScanned(const std::vector<std::string>& folders,
                                           const std::vector<std::string>& scanned);

// Whether path is folder or inside it (a trailing '/' on either does not count). False for an empty
// folder.
bool inFolder(const std::string& path, const std::string& folder);

// One of this device's systems, as esdeStoreAdoptSystems hands it to deviceOnlyKept.
struct LocalSystem {
    std::string id;
    bool deviceOnly = false;
    bool cards = false;   // device-only and the same system as the card's with its id (deviceOnlyIsCards)
};

// When Nano takes the card's list (esdeStoreAdoptSystems), local is this device's systems and cardIds
// the ids it takes from the card. Every device-only system is kept, to be shown after the card's, as
// (its index into local, the id it keeps), except one that is the card's system with its id (cards):
// the card's entry shows it. One whose id the card also has and that is a different system gets a
// fresh id by nano_makeUniqueSystem's suffix scheme (id_2, id_3, ...: the first that neither the card
// nor this device has), so both show and neither takes the other's fields. Only the id is chosen
// here: esdeStoreAdoptSystems also gives it its own romDir (the new id, as nano_makeUniqueSystem
// sets romDir = id) when a card system has its romDir, because Recently Played finds a game's system
// by romDir first (recentSystemIndex); a distinct name (distinctName); and its imported icon under
// the new id (renamedIconPath). Any other system the card lacks was the card's, and is left out as
// the card's list no longer has it. In local's order.
std::vector<std::pair<size_t, std::string>> deviceOnlyKept(const std::vector<LocalSystem>& local,
                                                           const std::vector<std::string>& cardIds);

// The display name of a system kept apart under a fresh id: name as it is when no other system has it
// (taken, compared without regard to ASCII case); else name followed by " 2", " 3", ...: the first
// none has.
std::string distinctName(const std::string& name, const std::vector<std::string>& taken);

// Where the imported icon of a system renamed from oldId to newId moves: iconRef
// "file:<dir>/<oldId>.png" (gsIconFileSelect's) gives "<dir>/<newId>.png"; any other iconRef gives ""
// (nothing to move). gsRemoveSystem and gsIconFileSelect use <id>.png, so the card's system with the
// old id never removes or overwrites a moved icon.
std::string renamedIconPath(const std::string& iconRef, const std::string& oldId, const std::string& newId);

// OA-55 Q5's one-time import of ES-DE's labels, made gamelist by gamelist so that one which cannot be
// read does not keep it waiting for ever. The first pass reads every gamelist (retryOnly false); what
// a pass reads is imported, and the gamelists it could not read are kept (retry: their ES-DE system
// folders) and are the only ones the next passes read. The import is over once a pass leaves none.
struct LabelImport {
    bool retryOnly = false;
    std::vector<std::string> retry;   // the folders left to read (labelImportAfter's: sorted, each once)
};

// Whether a pass made in state reads the gamelist of the ES-DE system folder folder.
bool labelImportReads(const LabelImport& state, const std::string& folder);

// The state after a pass made in state that could not read the gamelists of the folders unreadable.
// A folder the pass did not read is not kept (it was imported before). *done (when given) is set when
// none is left: the import is over.
LabelImport labelImportAfter(const LabelImport& state, const std::vector<std::string>& unreadable, bool* done);

// An exclusive lock on the file at path (flock; the file is made, mode 0600, when missing), waited
// for and held while the object lives. The two Nano processes (the home and the overlay) take it
// around a load-change-save of a file they both write, so neither loses the other's change (OA-46's
// game picks, nano_game_emulators.json). Not reentrant: a second FileLock on the same path waits for
// the first, in this process too. held() is false when the lock file cannot be opened or locked; the
// caller goes on without it (and says so in its log). The lock file belongs to the uid that made it
// (root today) and only that uid can open it (0600, so no app can hold the lock); when Nano moves to
// Android's system uid (OA-31), that move has to chown or remove the old lock file, and Nano's
// SELinux domain needs the lock permission on it.
class FileLock {
public:
    explicit FileLock(const std::string& path);
    ~FileLock();
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    bool held() const { return mHeld; }

private:
    int mFd = -1;
    bool mHeld = false;
};

}  // namespace nanosys
}  // namespace android
