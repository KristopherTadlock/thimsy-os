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

// RetroArch's folders and the rewrite of its config files when they move (NanoMenuPS3Folder.cpp).
// No Android UI code, so host tests can use it.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace android {
namespace nanora {

using PathMap = std::vector<std::pair<std::string, std::string>>;

inline constexpr const char* kRaPkgData = "/data/user/0/com.retroarch.aarch64";
inline constexpr const char* kRaDefSd = "/storage/emulated/0/RetroArch";
inline constexpr const char* kRaDefCfgDir = "/storage/emulated/0/Android/data/com.retroarch.aarch64/files";
inline constexpr const char* kRaDefThumbs = "/storage/emulated/0/RetroArch/thumbnails";
// The default config as root reaches it without FUSE.
inline constexpr const char* kRaDefCfgRaw = "/data/media/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg";

// A part of RetroArch's folder at location `loc` ("" = its defaults); part "" = the folder itself.
std::string raPart(const std::string& loc, const char* part);
std::string raCfgDir(const std::string& loc);   // the folder holding retroarch.cfg
// The folder settings every RetroArch config gets for location `loc`.
PathMap raDirKeys(const std::string& loc);
// The folder settings a move from `from` to `to` writes (box art stays on internal storage).
PathMap raMoveKeys(const std::string& from, const std::string& to);
// Old path prefix -> new, longest first.
PathMap raPrefixMap(const std::string& from, const std::string& to);
// Rewrites a config or shader preset in place: every setting's path under an old prefix moves to the new
// one, and (forceKeys) the folder settings are set. Lines are taken as RetroArch reads them, a hand-edited
// one (indented, without quotes) too; comments stay as they are. A path matches in any of Android's spellings of
// the same storage folder (/sdcard, /storage/self/primary, /data/media/0, /mnt/media_rw/<vol>), in
// any letter case (storage is case-insensitive), and is written in the /storage form apps use.
// The file keeps its owner, group and mode. 0 (also when nothing changed), or the errno: ENOENT for
// a missing file (created from forceKeys alone when `create`), ELOOP for a link in the file's place
// or its folder's, EINVAL for anything but a file, EFBIG for one over 16 MiB, ECANCELED when the file
// changed while the new one was written (RetroArch saved it) or went: it stays as saved. ELOOP too for a path
// that leads into Nano's own places (NanoSharedFiles.h), here and for all that write, make or remove below.
int raRewriteFileEx(const std::string& path, const PathMap& map, const PathMap* forceKeys, bool create = false);
bool raRewriteFile(const std::string& path, const PathMap& map, const PathMap* forceKeys);
// For tests: asked before each step of raRewriteTree on a file or folder; the errno it returns makes the
// step fail (0: it goes on).
enum class RaTreeStep : uint8_t {
    kListed,   // the end of a folder's listing
    kRead,     // a file is read
    kWrite,    // its new text is put in its place
};
using RaTreeFail = std::function<int(RaTreeStep step, const std::string& path)>;
// Every config, preset, core options file and playlist (its content paths) under dir. 0, or the errno when
// the drive is full or fails, or a file was saved again each time it was rewritten (ECANCELED): it may still
// name the old folder, so the caller must not go on as if all had moved. *left (when given) gets every file
// or folder that stays as it was, with the reason. These are no error: a file that could never be rewritten
// (over 16 MiB), and one that cannot be read and did not come from `from`, the folder dir was copied from
// (not there, or a file of another size there). Without `from` every one that cannot be read is an error.
int raRewriteTree(const std::string& dir, const PathMap& map, std::vector<std::string>* left = nullptr,
                  const std::string& from = std::string(), const RaTreeFail& fail = nullptr);
// The keys of a config that still name a folder the map moves, and (forceKeys) the folder settings
// that are missing, empty or "default". Empty once raRewriteFileEx has run with the same arguments.
std::vector<std::string> raStaleKeys(const std::string& text, const PathMap& map, const PathMap* forceKeys);
// The same for a file: 0, or the errno of reading it (as raRewriteFileEx).
int raStaleKeysIn(const std::string& path, const PathMap& map, const PathMap* forceKeys, std::vector<std::string>* keys);
// A config whose folder settings still point at RetroArch's internal folders (a session that could
// not read it saved RetroArch's defaults there, say) pointed at `dir` again. 0 or the errno; *fixed
// gets the keys that were stale.
int raHealConfig(const std::string& path, const std::string& dir, std::vector<std::string>* fixed);
// The first few, for a log line.
std::string raJoin(const std::vector<std::string>& v);
// RetroArch's folder copied from one place to another ("": its defaults), before the originals go.
struct RaFolderMove {
    std::string from, to;
    std::string def;      // RetroArch's default config
    bool inUse = false;   // RetroArch uses `to` already (Overwrite on SD Card, files that join it later)
};
// Points everything of RetroArch's at `to`: the trees of overrides, presets and playlists, the config there and
// the default one. false: not all could be, and the move must not go on. The trees come first, so that then
// nothing else has changed; with inUse the configs do, as RetroArch goes on with them whatever this returns.
// *notes gets lines for the log.
bool raRewriteMoved(const RaFolderMove& m, std::vector<std::string>* notes, const RaTreeFail& fail = nullptr);
// A setting's line, as RetroArch's own reader takes it (libretro-common's config_file.c): blanks before the
// key, the value in quotes up to the next quote or without them up to the next blank or #, what follows it
// ignored. A line that starts with # is a comment, but for #reference and #include, which name a file: their
// key is "". Of two lines with one key RetroArch keeps the first.
struct CfgLine {
    std::string key;
    size_t keyEnd = 0;
    size_t begin = 0, end = 0;   // the value, without its quotes
    bool quoted = false;
};
// The line l (without its line end) read into *c; false for a comment and anything else that sets nothing.
bool cfgLine(const std::string& l, CfgLine* c);
// The line with another value, in the form RetroArch writes.
std::string cfgLineWith(const std::string& l, const CfgLine& c, const std::string& value);
// Rewrites a text file in place as raRewriteFileEx does (same checks, owner, group and mode kept):
// edit changes the text and returns whether it did. 0 or the errno.
int raEditFile(const std::string& path, const std::function<bool(std::string*)>& edit);
// Gives a root-owned config in RetroArch's own folder back to the folder's owner. true when changed.
bool raRepairOwner(const std::string& path);
// A whole file Nano owns (arcade_controls_plan.md §6.2), written as raEditFile writes (no link
// followed, replaced only once complete, a new file with its folder's owner): `may` is asked first
// with whether the file is there and its text, and nothing is written when it says no (ECANCELED), nor
// when the file changed after that (the emulator saved it: ECANCELED; one made meanwhile: EEXIST).
// 0 or the errno. The caller holds kRaConfigLock. `durable` false skips the file's own fsync: for a
// batch the caller flushes once afterwards (writeMultitapOnce), where one fsync per file would hold the
// lock for minutes on a card.
int raReplaceFile(const std::string& path, const std::string& text,
                  const std::function<bool(bool exists, const std::string& current)>& may, bool durable = true);
// Deletes the file when `may` says yes to its text (ECANCELED otherwise); ENOENT when it is not there,
// EINVAL for anything but a regular file. The caller holds kRaConfigLock.
int raRemoveFileIf(const std::string& path, const std::function<bool(const std::string& current)>& may);
// Makes the folder `path` when its parent is there, with the parent's owner, group and mode (as
// RetroArch would have made it); 0 when it is there already. ENOTDIR for anything else in its place.
int raMakeDirLike(const std::string& path);

// Held by everything that rewrites RetroArch's configs (these and the hotkey provisioning,
// NanoHotkeys.cpp), across the home and overlay processes. Not held when the lock file cannot be
// opened (host tests).
inline constexpr const char* kRaConfigLock = "/data/system/gammaos-hotkeys.lock";
// Held by the one provisioning run, of the home and overlay processes', that writes the multitap table,
// from its first pass to its last: kRaConfigLock is let go between the passes (nanohotkeys::provision).
inline constexpr const char* kMultitapLock = "/data/system/gammaos-multitap.lock";
// kRaConfigLock's open file `fd` locked, waited for up to waitMs (polled); false when it stayed busy.
bool raLockWithin(int fd, int waitMs);
class RaConfigLock {
  public:
    RaConfigLock();   // waits as long as it takes: never on the render or input thread
    // Waits up to waitMs; busy() when another run still held it then (the caller writes nothing).
    explicit RaConfigLock(int waitMs, const char* path = kRaConfigLock);
    bool busy() const { return mBusy; }
    ~RaConfigLock();
    RaConfigLock(const RaConfigLock&) = delete;
    RaConfigLock& operator=(const RaConfigLock&) = delete;

  private:
    int mFd = -1;
    bool mBusy = false;
};

// Set by a move that put RetroArch's folder on the card, cleared once a RetroArch session after it
// left both configs pointing there (NanoMenu::retroarchHealStart).
inline constexpr const char* kRaHealPendingProp = "persist.gammaos.retroarch.heal_pending";
inline constexpr const char* kRaHealMtimeProp = "persist.gammaos.retroarch.heal_mtime";   // the configs' newest mtime then

inline constexpr const char* kRaDirProp = "persist.gammaos.retroarch.dir";   // "" = RetroArch's defaults
// The folder whose retroarch.cfg Nano last found there (as root), "" when none: system_server
// cannot look on the card itself.
inline constexpr const char* kRaCfgDirProp = "sys.gammaos.retroarch.cfg_dir";
// The volume's mount point as apps see it ("/storage/<vol>", "/storage/emulated"), "" when dir is
// not under /storage (nothing to wait for).
std::string raVolumeRoot(const std::string& dir);
// Whether a /proc/self/mounts listing has a mount at exactly `root`.
bool raMountListed(const std::string& mounts, const std::string& root);
// The retroarch.cfg every launch passes for folder setting `dir`, Nano's and RootWindowContainer's
// from the home screen alike (NanoRetroArchConfig.java mirrors these three): dir/retroarch.cfg
// while the folder's volume is mounted and the file is there, else the default config.
std::string raLaunchConfig(const std::string& dir, bool volumeMounted, bool cfgThere);
// raLaunchConfig checked now, as root and never through FUSE (storage may be mounting): this
// process's mount table and the file at its raw path. *verifiedDir (when given) gets dir when the
// config there is the one, else "".
std::string raLaunchConfigNow(const std::string& dir, std::string* verifiedDir);
// Where the cards and drives are mounted, as root reaches them without FUSE.
inline constexpr const char* kRaVolumes = "/mnt/media_rw/";
// A /storage path as root reaches it without FUSE: /storage/emulated/0 is /data/media/0, a drive's
// /storage/<vol> is kRaVolumes<vol>. Other paths are returned as they are.
std::string raRawPath(const std::string& p);

// ---- D1: libretro MAME's per-game button profiles, turned on once (arcade_controls_plan.md §6.3) ----

inline constexpr const char* kMameProfilesKey = "mame_buttons_profiles";
// RetroArch writes every option's value into the core's .opt when the core closes, so on an install
// where MAME has run once "disabled" is there already and can't be told from "never chosen": the
// release that ships D1 overwrites it once. The text with mame_buttons_profiles = "disabled" made
// "enabled"; every other line, its order and its line ends kept. True when it changed.
bool mameProfilesOn(std::string* text);
// The core options file libretro MAME reads (MAME/MAME.opt) in the config folder a retroarch.cfg's
// text names (rgui_config_directory; defaultDir for "default" or none), as root reaches it: through
// raw (a path as RetroArch names it -> where Nano reaches it; the platform's, W37-arcade), else
// raRawPath.
std::string mameOptFor(const std::string& cfgText, const std::string& defaultDir);
std::string mameOptFor(const std::string& cfgText, const std::string& defaultDir,
                       const std::function<std::string(const std::string&)>& raw);
struct MameMigration {
    std::string defaultCfg;       // RetroArch's default retroarch.cfg, as root reaches it
    std::string launchCfg;        // the one its launches pass (raLaunchConfigNow), "" = the default
    std::string defaultDir = std::string(kRaDefSd) + "/config";   // a config folder set to "default"
    std::string sidecar;          // the ownership sidecar (NanoOwnedFiles.h kOwnedFile)
    bool retroarchRunning = false;   // it writes its options back when it closes
    // The config folder a config names -> as root reaches it (mameOptFor); unset: raRawPath.
    std::function<std::string(const std::string&)> raw;
};
enum class MameMigrated : uint8_t {
    kDone,          // ran now: every MAME.opt there is enabled (changed lists the ones written)
    kAlreadyDone,   // recorded before: never again, so a player who turned profiles off keeps that
    kRetroArchRuns, // not now: tried at the next provision
    kNoFile,        // no MAME.opt yet (MAME never ran; a new image's payload has one): tried again
    kFailed,        // a file could not be written (a card that is out, say): tried again
};
// The migration on MAME/MAME.opt in the config folder of the default config and of the launch
// config (on the card when RetroArch's folder is there), through raEditFile; recorded in the
// sidecar once at least one file was there and none failed. With a config that is there but cannot be
// read (it may name another folder) nothing is written (kFailed). A per-game or folder .opt is never
// touched. The caller holds kRaConfigLock.
MameMigrated migrateMameProfiles(const MameMigration& m, std::vector<std::string>* changed);

// The names in dir (never through a link) that are folders (dirs) or plain files ending in suffix.
// *complete turns false when dir is there but could not be read to its end.
std::vector<std::string> raListed(const std::string& dir, bool dirs, const std::string& suffix, bool* complete);
// Whether dir, as root reaches it, is on a card or drive that is not mounted now. Nothing is mounted on a
// folder of kRaVolumes that is on the same file system as kRaVolumes itself.
bool raOnAbsentVolume(const std::string& dir);

// ---- RetroArch's menu on L1 + R1 + Start + Select, once (Android; DECISIONS.md CU-ARCD-RA-MENU-3) ----

// The configs Thimsy shipped until 2026-12-27 have Select as RetroArch's hotkey button
// (input_enable_hotkey_btn 109). RetroArch stops reading the pad a moment after that button goes down, so a
// menu combo with Select in it does not open the menu. So the combo goes to 3 only together with that button
// and every pad hotkey it guards: without it each of them would fire on its own button in a game. It is
// one decision for a whole config, and all or nothing. It is made only where
//  - the hotkey button is the shipped one,
//  - every other pad hotkey (raPadHotkey) has its shipped value, the trigger axis Nano put it on, or none,
//  - the menu combo is the shipped L3 + R3 (2), or the Hold Start (7) Nano made of it, and
//  - no override (<config folder>/<core>/*.cfg) binds a pad hotkey: it counts on the same hotkey button.
// Anything else is a setup of the user's own, left as it is.
// A hotkey that is off is "nul", but for kRaBlockedHotkeys, which get kRaNoButton: RetroArch takes a "nul" hotkey
// from the controller's autoconfig profile, and those bring two of its own that would then act in a game, on one
// button (74 of the 225 profiles in Thimsy's RetroArch give the pad's menu button, or L2, L3 or R3, to
// the menu; one gives L3 to fast forward). The shipped setup's own values kept them out before.
// Either way the config gets kRaMenuSetKey in the same write, and is never looked at again: every later
// choice of the user's stays. RetroArch keeps a setting it does not know when it saves its config, and the
// mark goes wherever the file goes (its folder moved to a card or back, a card put into another device),
// which a record by path would not. New installs have the mark from the image (scripts/ra_menu_combo.py).
inline constexpr const char* kRaMenuSetKey = "thimsy_menu_combo_set";
// A key code no controller sends (Android's end at a few hundred) and no hat: a hotkey on it never acts.
inline constexpr const char* kRaNoButton = "1000";
inline constexpr const char* kRaBlockedHotkeys[] = {"input_menu_toggle_btn", "input_toggle_fast_forward_btn"};

// A setting that puts one of RetroArch's own hotkeys (its hotkey button too) on a pad's button or axis or on
// a mouse button: input_<name>_btn, _axis or _mbtn, but no player's bind.
bool raPadHotkey(const std::string& key);

enum class RaMenu : uint8_t {
    kSet,           // changed now, and marked
    kKept,          // a setup of the user's own: marked, nothing else changed
    kAlreadyDone,   // marked before
    kNoFile,        // not there: tried again (a card that is out gets its turn when it is back)
    kWaits,         // it, or an override, cannot be seen or written now (its config folder is on a card that
                    // is out): nothing changed, tried again
};
// cfg: a retroarch.cfg as root reaches it. defaultDir and raw: as raConfigDirFor. nanosSeven: Nano has moved a
// menu combo to 7 (hkcombo::kRaComboMovedProp). Not while RetroArch runs: it writes its config when it
// closes. The caller holds kRaConfigLock.
RaMenu raMenuComboOnce(const std::string& cfg, const std::string& defaultDir,
                       const std::function<std::string(const std::string&)>& raw, bool nanosSeven);

// ---- W40-D2d: the core options a platform sets (CU-CORES-4) ----

// One core's option values, written under the ifUnset rule: a key the file has, whatever its value,
// is the user's (or RetroArch's own record of the core's default) and stays.
struct CoreOptions {
    std::string library;   // the core's library_name: its folder and file under the config folder
    std::vector<std::pair<std::string, std::string>> options;   // key, value
};
// The config folder a retroarch.cfg's text names (rgui_config_directory; defaultDir for "default" or
// none), as root reaches it: through raw, else raRawPath. mameOptFor and coreOptFor build on it.
std::string raConfigDirFor(const std::string& cfgText, const std::string& defaultDir,
                           const std::function<std::string(const std::string&)>& raw);
// The options file RetroArch reads for the core `library` when started with the config file cfgPath
// (as root reaches it) whose text is cfgText: <dir>/<library>/<library>.opt in that folder. When the
// text turns global_core_options on, RetroArch's one global file instead, which is not in the config
// folder: the text's core_options_path when set (through raw; "" unless absolute), else
// retroarch-core-options.cfg beside cfgPath (RetroArch resolves it against its config file). A game's
// own .opt and its folder's are the player's and never written. "" for a library name that is no
// file name. (The button map's and the arcade remap's readers still look for the global file in the
// config folder, as on nano-144.)
std::string coreOptFor(const std::string& cfgText, const std::string& cfgPath, const std::string& defaultDir,
                       const std::string& library, const std::function<std::string(const std::string&)>& raw);
// coreOptFor for each of the configs (as root reaches them; "" skipped), each read for its folders (a
// config not there yet names defaultDir), each file once.
std::vector<std::string> coreOptFiles(const std::vector<std::string>& configs, const std::string& defaultDir,
                                      const std::string& library,
                                      const std::function<std::string(const std::string&)>& raw);

// ---- player_slots_plan.md section 15.1.3 (Q12): per-game multitap files, written once ----
//
// The shipped table (mods/retroarch-multitap/games.json, generated from libretro-database's users
// field) names, per 3+ player game and core, the remap keys (input_libretro_device_pN) and/or core
// options that plug in the adapter. Nano writes each game's file once and only where no file
// exists yet: config/remaps/<core>/<game>.rmp and/or config/<core>/<game>.opt, holding those
// keys merged over the user's core-level keys so the game file does not shadow them
// (NanoRaConfig.cpp multitapText; a folder-level file is still shadowed, a known limit).
// A user's own game file is never touched or merged into (a zero-length one counts as none: the
// batch is flushed once at its end, so a power loss can leave one), and a file the user deletes
// stays deleted: one migration per table hash and config folder records the run, so nothing is
// written per launch or per connection, and a new table writes only its new games' files. The
// files are written without a fsync each (a card would hold the config lock for minutes) and the
// folders flushed once before the run is recorded. The whole table is some 1400 files, each a
// synchronous folder write on a FAT or exFAT card, and a launch of a multi-disc game needs the
// same lock: the caller has it written in passes of maxFiles and lets the lock go between them
// (nanohotkeys::raMultitapInPasses).
inline constexpr const char* kMultitapTable = "/system/etc/gammapad/retroarch-multitap.json";
struct Multitap {
    std::string table = kMultitapTable;   // the shipped table
    std::string raConfig;                 // retroarch.cfg launches pass ("" = defaults); read as root reads it (raRawPath)
    std::string defaultCfgDir = std::string(kRaDefSd) + "/config";
    std::string sidecar;                  // the ownership sidecar (NanoOwnedFiles.h kOwnedFile)
    bool retroarchRunning = false;        // it writes its settings when it closes
    int maxFiles = 0;                     // files one call may write (kPart when more are left); 0 = all
    int maxMs = 0;                        // and for how long it writes: at least one file, then none is begun
                                          // past it (kPart too; the flush comes on top); 0 = no limit
    // The memo of "recorded as of these files' state" (NanoRaConfig.cpp) trusts only files not changed
    // for this many seconds; a test sets 0 (it cannot age a file's ctime).
    int memoQuietSeconds = 2;
    // A path as RetroArch's settings name it -> where Nano reads and writes it (nanohotkeys::RaFiles::raw):
    // unset is raRawPath, the firmware's. Linux's opens "~/", as RetroArch saves its folders there, and a
    // folder named so is the same one as its default (one record, not two).
    std::function<std::string(const std::string&)> raw;
};
enum class MultitapRan : uint8_t {
    kDone,        // ran now (written counts the files made); recorded
    kAlreadyDone, // this table and folder recorded before: nothing written
    kRunning,     // RetroArch is running: tried at the next provision
    kRemapsOff,   // auto_remaps_enable=false or game_specific_options=false: the user's setting
                  // wins; not recorded, so turning it back on gets the files
    kNoTable,     // no readable table: nothing to do
    kFailed,      // a file could not be written, or the sidecar cannot be read (nothing is written
                  // then): tried again (existing files are skipped)
    kPart,        // maxFiles (or maxMs' worth) written and recorded, more are left: call again (it reads everything
                  // afresh, so the lock may be let go in between)
};
// The caller holds kRaConfigLock.
MultitapRan writeMultitapOnce(const Multitap& m, int* written, std::string* why);
// How many times writeMultitapOnce has read the table in full (and hashed it) in this process: what
// the "already done" memo saves, observable by a test.
uint64_t multitapTableReads();

}  // namespace nanora
}  // namespace android
