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
#include <map>
#include <set>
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
// Whether a folder's name is in one of those groups ("gbc", "MegaDrive"; not "Hacks").
bool isSystemFolder(const std::string& folder);

// The catalog platform the folder auto-add makes of a ROM folder: the platform named like the folder,
// else the first (in platformIds order) of its romFolderAliases. platformIds are lowercase; the
// result indexes them, -1 when none matches.
int platformForFolder(const std::string& folder, const std::vector<std::string>& platformIds);

// platformForFolder for the folder auto-add, which also knows names no alias group has: PS and FC of
// handheld cards, ES-DE's amiga600, amiga1200 and mark3, and its cps (any CP System board: Arcade). They
// are not in the groups because a system scans its whole group by itself: the games of a player's own
// system for such a folder would then be listed twice.
int autoAddPlatform(const std::string& folder, const std::vector<std::string>& platformIds);

// Folder names Nano's own systems scanned as another's through test 27 (Satellaview, Sufami Turbo and
// Super Game Boy games as SNES ones, 64DD as N64, Neo Geo CD as Neo Geo, SuperGrafx as TurboGrafx-16,
// ZX81 as ZX Spectrum) and add-ons without a system of their own then, each now in an alias group of
// its own (its own catalog platform's), with the names of those groups.
const std::vector<std::string>& splitOffFolders();

// True when the folder holds a game: ES-DE's rule that a folder is a system only when it does. That is a
// file with one of ownExts, its platform's types (comma-separated, dotted: ".sfc,.bs", any case), directly
// or up to two folders down (psx/USA/Game/Game.cue), or one of moreExts or a common ROM archive (.zip,
// .7z, .chd) directly or one folder down. Deeper, those are as often a game's own data
// (ports/<port>/data/x.bin), and a system made for them stays in the list. Bounded (200 folders, 8800
// names), as the folder can be large or on a network; run on a worker.
bool folderHasRom(const std::string& path, const std::string& ownExts, const std::string& moreExts = std::string());

// Two comma-separated lists of file types as one: a's, then those of b it does not have.
std::string mergeExts(const std::string& a, const std::string& b);

// The file types that make a ROM folder the auto-add knows (platformForFolder) a system: the common ones,
// and platformExts, those of the folder's own platform (".wua" of a Wii U folder), which the common ones
// lack for many. Broad, so only for folderHasRom's moreExts: a system made for a folder that holds
// nothing it lists stays in the list with no games.
std::string autoAddExts(const std::string& platformExts);

// Every drive vold has mounted (a folder in mediaRw, /mnt/media_rw) is mounted for apps too: its
// /storage/<vol> is a mount point in mounts (/proc/self/mounts' text). The apps' mount can come
// seconds after the raw one, and until then the drive's folders are not seen under /storage. A drive
// is a folder named like a volume (hex digits and '-', vold's UUID names) or one something is mounted
// on; any other bare folder is a mount point the vendor's init makes and never fills (the RG Cube's
// usbdisk) and is not waited for (drives52).
bool drivesServed(const std::string& mediaRw, const std::string& mounts);
// The first drive drivesServed waits for ("" when none), for the log.
std::string driveNotServed(const std::string& mediaRw, const std::string& mounts);

// Where the network shares are mounted.
inline constexpr char kShares[] = "/mnt/shares/";

// What of the storage apps see is mounted now: the mount points right under /storage and the network
// shares under /mnt/shares, from /proc/self/mounts' text. An empty folder under /storage (Linux keeps one
// for each drive it has seen) is none, and no server is asked.
std::set<std::string> storageRoots(const std::string& mounts);
// Something has come since before that a media library is to be scanned for: a card or a drive (every one's
// media folders are scanned), or a share one of the library's own folders is on.
bool storageCame(const std::set<std::string>& before, const std::set<std::string>& now,
                 const std::vector<std::string>& folders);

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

// The system that has the ROM folder path already, as an index into systems: the one that chose it, else
// the one named like it (its id or its own folder's name), any case; -1 when none. Paths are compared as
// written.
int systemOfFolder(const std::vector<SysCore>& systems, const std::string& path);

// The system the folder auto-add gives the ROM folder path of the catalog platform platformId to, as an
// index into systems; -1 when a new one is to be made. The platform's own, else one whose folder group has
// the folder or the platform, else a second system of the platform ("psx_2", left alone by its first) that
// lists this very folder. A player's list of several platforms' folders is none of these: the platform gets
// its own system beside it. A folder only autoAddPlatform knows (PS) goes to systemOfFolder's first, so a
// system the player made for one keeps it.
int autoAddExisting(const std::vector<SysCore>& systems, const std::string& path, const std::string& platformId);

// The id, and ROM folder, of the system made of a catalog platform: the platform's id in lowercase, '-'
// kept ("trs-80" is the folder's name), anything else but letters and digits as '_' (a player's own catalog
// may have any id, and this one is a folder's name and part of a property's). Never empty.
std::string catalogSystemId(const std::string& platformId);

// The id a new system gets: id, or when a system has it already (taken, the ids of all) id_2, id_3, ...: the
// first none has. '-' and '_' count as one, so a TRS-80 added beside one stored as trs_80 is a second system
// (trs-80_2) like any platform's, not another for the same folder that a card's view would show in its place.
std::string uniqueSystemId(const std::string& id, const std::vector<std::string>& taken);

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

// The image's default emulator for a system (OA-38's store entry): a RetroArch
// core, or an app package with its intent template. NanoMenu's store
// (nano_emu_defaults.json, mEmuDefaults) holds these.
struct ImageDefault {
    std::string coreSo;
    std::string package;
    std::string intent;
};

// The default stored for a system: by its ROM folder, else by its id (the
// store's keys, OA-38), else, for either in turn, under the name the emulator
// catalog calls by it ("wonderswan" for "ws": esdesys::emuCatalogPlatformOf), so
// a system the catalog made has its image default too, else the first system's for
// a second one of a platform ("psx_2"); defaults.end() when there is none. The one
// lookup takeImageDefaults, NanoMenu::emuDefaultFields and imageDefaultPlayer make,
// so a seeded system, one adopted from a card and one Nano adds by itself find the
// same default.
std::map<std::string, ImageDefault>::const_iterator findImageDefault(
    const std::map<std::string, ImageDefault>& defaults, const std::string& romDir, const std::string& id);

// A seeded system's launch fields, as takeImageDefaults rewrites them.
struct SeededLaunch {
    std::string id;
    std::string romDir;
    bool libretro = true;   // launchType is libretro-core (else custom-package)
    std::string coreSo;
    std::string packageName;
    std::string launchPkg;
    std::string launchIntent;
    std::string launchArgs;
};

// An image default as launch fields: a core, or an app with its intent. The other kind's fields and the
// extra arguments (they belong to the emulator that was there) are cleared. The one place that writes
// them, for takeImageDefaults and NanoMenu::emuDefaultFields.
void applyImageDefault(const ImageDefault& d, SeededLaunch* out);

// parity-02: seeded systems start with the image's default emulator, not the
// seed file's player (Android's list seeds GBA with gpsp where Linux's light
// default is mgba). Each system with a default (findImageDefault) takes its launch fields and clears launchArgs; a
// system with no default is unchanged (systemsWithoutEmuOff then disables it
// here). The caller runs this only when the platform has defaults of its own,
// so Android keeps the seed's fields exactly.
void takeImageDefaults(std::vector<SeededLaunch>* systems,
                       const std::map<std::string, ImageDefault>& defaults);

// The defaults an image's own systems give (its nano_systems.json, or Nano's built-in table): each
// system's app with its intent, else its core, by its ROM folder, else its id. A system with neither
// gives none; the first of two with one name counts.
std::map<std::string, ImageDefault> imageDefaultsOf(const std::vector<SeededLaunch>& systems);

// One of a platform's players in Nano's emulator catalog (ps3xmb/daijishou), as it launches.
struct Player {
    std::string name;   // the catalog's player name ("RetroArch 64 - mednafen_wswan", "SwanEmu")
    bool libretro = false;
    std::string coreSo;
    std::string package;
};

// How the emulator picker shows a player: "RetroArch 64 - mgba" -> "mgba (RetroArch)".
std::string playerLabel(const std::string& name);

// One player of one platform in Nano's emulator catalog (the Daijishou platform files), as they have it.
struct CatalogEntry {
    std::string platform;       // platform display name ("Sony - PlayStation 2")
    std::string platformId;     // platform uniqueId ("ps2") -> conventional rom folder
    std::string player;         // player display name ("Aethersx2")
    std::string amArgs;         // amStartArguments (whitespace-normalized)
    std::string playerRegex;    // player acceptedFilenameRegex
    std::string platformRegex;  // platform acceptedFilenameRegex
};

// Adds the players of one of the catalog's files (a Daijishou platform's JSON), in its order. The platform's
// name is "" where the file has none: the caller has the words for it. No state of its own, so several
// threads may read files at a time. A file that is no such JSON adds nothing.
void addCatalogFile(const std::string& text, std::vector<CatalogEntry>* out);

// Puts an emulator the user added (nanoplat::OwnEmulator, whose fields these are) in the catalog under its
// own name, for one system: name, the package that starts it ("emu:<id>"), the Android packages it stands
// for, the system's ES-DE folder name and the file types it opens (".nds,.zip", "" when it does not say:
// the platform's then). The catalog's own row of an app it stands for is that program here, so it takes the
// name and keeps its launch, which systems and games hold; else it gets a row. A system the catalog does
// not know is a new platform.
void addOwnEmulator(std::vector<CatalogEntry>* catalog, const std::string& name, const std::string& package,
                    const std::vector<std::string>& packages, const std::string& system, const std::string& exts);

// The file types of a catalog player's games (".cue,.chd"), from the two acceptedFilenameRegex: the
// player's first (?:a|b) group, without the types the platform's closing (?<!a|b) leaves out. Daijisho
// lists a file only when both allow it: a PlayStation game's .bin tracks are not games beside its .cue,
// though DuckStation opens a .bin. The player's own when that leaves none; "" when it names none.
// scripts/nano_systems.py does the same.
std::string catalogExts(const std::string& playerRegex, const std::string& platformRegex);

// Whether the .dat files in a system's folders are games: those of a system that opens Infocom's story
// files (.dat, .z1, .z3). Elsewhere a .dat is a list or saved data beside the games (Atomiswave's and
// NAOMI's emulators open one too), and the ROM scan passes it over. exts: the system's types (".dat").
bool datFilesAreGames(const std::set<std::string>& exts);

// Whether two launches start the same emulator: the same core, or the same app (whatever its intent).
bool sameEmulator(const SeededLaunch& a, const SeededLaunch& b);

// The launch a Recently Played entry starts with: the game's own emulator (own) when it has one, else
// its system's as it is now, else what was recorded when the game was played. system is null when the
// entry's system is not known or has no emulator for it here; one that names no emulator counts as null.
const SeededLaunch& recentLaunch(const SeededLaunch& recorded, const SeededLaunch* system, const SeededLaunch* own);

// The one of rows (a platform's players in the picker, as launches) that own, a system's launch, uses:
// the same emulator started the same way (DuckStation and DuckStation (Legacy) are one app with two
// intents), else the first with the same emulator (an intent edited by hand); -1 when none is.
int activeRow(const std::vector<SeededLaunch>& rows, const SeededLaunch& own);

// The player of a catalog platform (`uid`, its id) that is its image default, as an index into
// players; -1 when there is no default or it is not among them. The default is findImageDefault's,
// else that of a system whose ROM folder the auto-add makes this platform of (platformForFolder).
int imageDefaultPlayer(const std::map<std::string, ImageDefault>& defaults, const std::string& uid,
                       const std::vector<Player>& players);

// The player a system Nano adds by itself starts with, on every platform (PARITY.md PA-313, the
// owner's decision of 2026-12-22): of the platform's players that can run here, in the picker's order
// (playerChoices), its image default, else the first; -1 when none can run.
int autoAddPlayer(const std::map<std::string, ImageDefault>& defaults, const std::string& uid,
                  const std::vector<Player>& ready);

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

// The view is computed whenever nano_systems.json is loaded (NanoMenu::systemsView), never stored: the
// file keeps the card's systems and this device's own as they are, and a card never changes this
// device's own (OA-56: not at adoption, not at any later card). A card's systems list never has them.

// Whether this device's own system and a card's system are one system, so that the view shows one
// entry, not two. OA-60 (owner): they are when they are the same platform: both ROM folders map to one
// catalog platform (samePlatform: an auto-added system, or one made from the emulator catalog, always
// names one), or they share a ROM folder name (sameRomDir, without regard to ASCII case), whatever
// their ids. Then the view shows one entry: the card's, with its name and icon and this device's
// emulator (its launch fields, OA-46), which scans this device's folders the card's does not as well
// (XmbSystem::deviceSources, from foldersNotScanned), so the games from both are listed once. Anything
// else is a different system, shown apart (deviceOnlyViewIds, deviceOnlyViewNames).
bool deviceOnlyIsCards(bool samePlatform, bool sameRomDir);

// The card's system whose entry shows this device's own system ownId (OA-60), as an index into
// cardIds (the card's systems' ids, in the view's order): of those same marks as one system with it
// (deviceOnlyIsCards; same is cardIds' size), the one with ownId, else the first. -1 when none is.
int shownByCard(const std::string& ownId, const std::vector<std::string>& cardIds, const std::vector<bool>& same);

// Those of folders (in order, each once) that scanned, a system's scan folders, does not have. Folders
// are compared as written, with a trailing '/' left out.
std::vector<std::string> foldersNotScanned(const std::vector<std::string>& folders,
                                           const std::vector<std::string>& scanned);

// Whether path is folder or inside it (a trailing '/' on either does not count). False for an empty
// folder.
bool inFolder(const std::string& path, const std::string& folder);

// One system of nano_systems.json, as NanoMenu::systemsView hands it to deviceOnlyViewIds.
struct LocalSystem {
    std::string id;
    bool deviceOnly = false;
    bool cards = false;   // device-only and one system with a card's, whose entry shows it (shownByCard)
};

// The ids the view shows this device's own systems under. local is nano_systems.json's systems as
// stored (the card's and this device's own), cardIds the card's systems' ids. Each device-only system
// is shown, as (its index into local, the id the view shows it under), except one a card's system is
// (cards): the card's entry shows it. One whose id a card system, or a device-only
// system shown before it, also has gets a view id by nano_makeUniqueSystem's suffix scheme (id_2,
// id_3, ...: the first no system in local and no card system has), so both show and neither takes the
// other's fields. Only the view's: nano_systems.json keeps its own id (XmbSystem::storedId), and its
// romDir, folders and imported icon are its own and stay so. In local's order.
std::vector<std::pair<size_t, std::string>> deviceOnlyViewIds(const std::vector<LocalSystem>& local,
                                                              const std::vector<std::string>& cardIds);

// The display name of a system the view shows under another id: name as it is when no other system has
// it (taken, compared without regard to ASCII case); else name followed by " 2", " 3", ...: the first
// none has. Only the view's, like the id (XmbSystem::storedName).
std::string distinctName(const std::string& name, const std::vector<std::string>& taken);

// OA-60: the names the view shows this device's own systems under, those deviceOnlyViewIds shows, in
// that order (ownNames, their stored names). A different system with the name of one the view shows
// before it (cardNames, the card's systems', then the ones given here so far) gets a number after it
// (distinctName: "New System 2"), only in the view: the stored name is unchanged.
std::vector<std::string> deviceOnlyViewNames(const std::vector<std::string>& cardNames,
                                             const std::vector<std::string>& ownNames);

// Whether one of refs (systems' iconRefs) names the file path ("file:<path>", gsIconFileSelect's form).
bool iconFileUsed(const std::string& path, const std::vector<std::string>& refs);

// The file an icon imported for the system with id goes to in dir: <dir>/<id>.png, else <id>_2.png,
// <id>_3.png, ...: the first none of refs (the other systems' iconRefs, this device's own systems the
// view does not show among them) names. So a card's system never overwrites the imported icon of this
// device's own system with its id (OA-56), whatever the view shows.
std::string iconFileFor(const std::string& dir, const std::string& id, const std::vector<std::string>& refs);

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
