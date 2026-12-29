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

// Multi-disc games: an .m3u playlist's discs, the disc a launch starts on, and where it is kept.
// RetroArch keeps the disc it last ran in a disc index file (<save folder>/<content name>.ldci) and
// starts on it again; Nano keeps its own record for every other launch. Pure helpers, no Android
// dependencies, host-tested (test/unit/NanoDiscs_test.cpp).
#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace android {
namespace nanodiscs {

// Whether a game file is a playlist of discs: .m3u or .m3u8, in any case.
bool isPlaylist(const std::string& path);

// Whether a comma separated extension list (".cue,.m3u", "cue, M3U") has path's extension.
bool extsAccept(const std::string& exts, const std::string& path);

struct Disc {
    // The disc's file: the line resolved against the playlist's folder ("./" and "../" folded),
    // with the playlist's own path prefix (/sdcard/..., /storage/<vol>/...); an absolute line as it is.
    std::string path;
    // The line as RetroArch's cores join it: "<playlist folder>/<line>", or the line when absolute.
    // RetroArch's disc index file names a disc by this path.
    std::string corePath;
    std::string line;    // the playlist's line, '\' as '/'
    std::string label;   // its file name without the extension
};

// The discs of a playlist's text, in order. A UTF-8 byte order mark, CR LF line ends, blank lines,
// # lines (comments, #EXTM3U) and spaces around a line are skipped; '\' is read as '/'.
std::vector<Disc> parsePlaylist(const std::string& text, const std::string& m3uPath);
// The same for the file at m3uPath (none past 256 KB, the first 99 discs), resolved against
// resolveAs when given: the playlist as the emulator is handed it (/sdcard/...), read where Nano
// reaches it (/data/media/0/...).
std::vector<Disc> readPlaylist(const std::string& m3uPath, const std::string& resolveAs = std::string());

// A disc's label: its file name without the extension.
std::string discLabel(const std::string& path);

// Whether a disc's line is a file's name and no more, so that a file that is not there is a missing disc.
// Some cores (Amiga, C64) take more in a line, "Game 2.adf|Save disk" or "Game.zip#disk2.adf": whether
// those are there only the core can tell. Any other # is part of the name ("Game #2.chd").
bool namesAFile(const Disc& disc);

// ---- RetroArch's disc index file (.ldci) ----

// The folder RetroArch saves a content's files in, which holds its disc index file too
// (runloop_path_set_redirect): savefile_directory, the content's folder when that is empty or
// savefiles_in_content_dir is on, then, below either, the content folder's name when
// sort_savefiles_by_content_enable, then the core's library name when sort_savefiles_enable.
struct SaveDir {
    std::string savefileDirectory = "default";   // retroarch.cfg's value; "default" = defaultDir
    std::string defaultDir;                      // RetroArch's default save folder
    bool sortByCore = true;                      // sort_savefiles_enable
    bool sortByContent = false;                  // sort_savefiles_by_content_enable
    bool inContentDir = false;                   // savefiles_in_content_dir
    std::string library;                         // the core's library_name ("Beetle PSX HW")
};
// Reads those settings from retroarch.cfg's text into *out (a setting it lacks keeps its default).
void readSaveSettings(const std::string& cfgText, SaveDir* out);
// Whether the save folder is the content's own, before any sorting.
bool besideContent(const SaveDir& in);
// The save folder for a content; "" when it cannot be known (a folder RetroArch reads relative to
// itself, or sorting by core with no library name).
std::string saveFolder(const SaveDir& in, const std::string& contentPath);
// <saveFolder>/<content file name without its extension>.ldci; "" when saveFolder is "".
std::string ldciPath(const std::string& saveFolder, const std::string& contentPath);
// The file's text: {"image_index": <0-based>, "image_path": "<the disc's corePath>"}.
std::string ldciText(int index, const std::string& imagePath);
// The image_path to write for disc `index` of discs (parsed for the path RetroArch is handed): its
// corePath, or, when RetroArch's own disc index file (ldciText, from a game it ran) names one of these
// discs under another spelling of their folder (/storage/emulated/0/... for /sdcard/...), that
// spelling, as RetroArch and the core named it. A file that names another place (the game was moved
// with it) changes nothing.
std::string ldciImagePath(const std::string& ldciText, const std::vector<Disc>& discs, int index);
// The 0-based disc index in a disc index file's text; -1 when it is not one.
int ldciIndex(const std::string& text);
// A disc index file to write (the launcher writes it under RetroArch's config lock): where root
// reaches it ("" = none), the playlist's discs as the core names them (readPlaylist with resolveAs),
// and the disc to start on.
struct LdciWrite {
    std::string path;
    std::vector<Disc> discs;
    int disc = -1;
    // The playlist's auto save state (the resume point), and what the launch needs to settle it
    // (NanoMenu::discSettle): the playlist (as the record keys it), the disc that state is believed
    // to be on (-1 unknown), and when the disc index file was last written by Nano (to tell a rewrite
    // by RetroArch; writtenNs: its modification time in nanoseconds, as a rewrite within the same
    // second shows: RetroArch's close can follow Nano's write that closely). statePath "" = no state
    // to settle.
    std::string m3u;
    std::string statePath;
    int stateDisc = -1;
    long long writtenTime = -1;
    long long writtenNs = -1;
    int ldciIndex = -1;        // what the disc index file said before Nano wrote it, and its time
    long long ldciTime = -1;   // (stateDiscNow; as the game under the overlay left it once that has closed)
    // Whether RetroArch sorts saves or states into folders: the record then has an entry for the state file
    // itself. savedDisc and savedTime: that entry's disc, and the state's modification time then.
    bool sorted = false;
    int savedDisc = -1;
    long long savedTime = -1;
    // A state on no known disc goes to a free place (swapState): when sorted, and after it until a launch without
    // sorting has recorded its state again. As shipped there is one place, whose state the next one replaces.
    bool keepUnknown = false;
    int sortedFolders = 0;     // how many of path's last folders are RetroArch's sorting
    // For a sorted state with no entry yet, by the playlist's, which an older Nano made: when that was, and whether
    // that Nano looked for the state where it is (it did not look below the game's folder).
    long long lastLaunch = -1;
    bool olderKnewState = false;
    // The record before writeRecord first wrote it for this launch, and as it wrote it then. For a launch over a
    // game it writes twice, and only the second time, with that game closed, is it known what that game saved.
    std::string record, written;
};
// ldciIndex of the file at path; -1 when there is none. *time (when given): when the file was last
// written, in seconds since the epoch (-1 when there is none).
int readLdci(const std::string& path, long long* time = nullptr);

// ---- Nano's own record of the disc each playlist last started on ----

// A playlist's key in the record: the path with the internal storage's spellings made one
// (/sdcard, /storage/emulated/0 -> /data/media/0) and a card's raw mount as apps see it
// (/mnt/media_rw/<vol> -> /storage/<vol>).
std::string recordKey(const std::string& m3uPath);
// A playlist's entry in the record: its disc (-1 when none) and when it was recorded, in seconds
// since the epoch (0 when the entry has no time).
struct Recorded {
    int disc = -1;
    long long time = 0;
    // The disc the playlist's auto save state is believed to be on (-1: not known), and the disc index
    // file's modification time (seconds) Nano measured right after its own last write of it (0: none).
    // A later change of that file's time is RetroArch writing it: a disc change or a close.
    int stateDisc = -1;
    long long ldciTime = 0;
    // A sorted state's entry only: the disc index file ldciTime is about (recordKey), the state's time (-1: none).
    std::string ldci;
    long long stateTime = -1;
    // The playlist's entry only ("so"): it says nothing of the state since a launch with sorting on.
    bool wasSorted = false;
};
// Where RetroArch sorts saves or states, each state file has an entry of its own: "m3u" is the state's path,
// "disc" the disc it is on, "st" its time, "lp" and "lt" the disc index file Nano last wrote for it and that
// file's time. The playlist's entry then has the disc picked only. An older Nano never looks such an entry up,
// and keeps it.
Recorded recordedEntry(const std::string& recordText, const std::string& m3uPath);
// The disc recorded for m3uPath in the record's text; -1 when none.
int recordedDisc(const std::string& recordText, const std::string& m3uPath);
// The record's text with m3uPath's disc set to index, recorded at `time` (most recent last, at most
// kMaxRecords).
constexpr size_t kMaxRecords = 500;
// stateDisc and ldciTime (kKeep: leave what the entry has) set the state disc and the disc index file's time.
constexpr long long kKeep = -2;
// w (with a stateDisc and ldciTime): the launch they are about. When it is sorted they go into its state's own
// entry (none for a disc that is not known). Another state's entry with this disc index file keeps the disc that
// file told before this launch wrote it, and names it no more; it goes when that disc is not known.
std::string withDisc(const std::string& recordText, const std::string& m3uPath, int index, long long time = 0,
                     int stateDisc = (int)kKeep, long long ldciTime = kKeep, const LdciWrite* w = nullptr);
// The same on the file at recordFile: read, and written whole (a temporary file renamed over it).
// writeRecord records the time now unless given one. A second call with the same w starts from the record as it
// was before the first, unless something else has written it since.
Recorded readRecordEntry(const std::string& recordFile, const std::string& m3uPath);
int readRecord(const std::string& recordFile, const std::string& m3uPath);
bool writeRecord(const std::string& recordFile, const std::string& m3uPath, int index, long long time = -1,
                 int stateDisc = (int)kKeep, long long ldciTime = kKeep, LdciWrite* w = nullptr);

// The disc the chooser starts on: whichever of RetroArch's disc index file (ldciIndex, written at
// ldciTime) and Nano's record entry is newer, RetroArch's on a tie or when the entry has no time;
// else the first disc. An index past the playlist counts as none. RetroArch's file changes only in
// its own sessions of the playlist, Nano's record on every launch from the chooser (a disc handed to
// a standalone emulator too), so neither always has the last disc played.
int preselect(int ldciIndex, long long ldciTime, const Recorded& recorded, size_t discs);

// ---- The playlist's resume point (RetroArch's auto save state) against the disc chosen ----
//
// With savestate_auto_load on, RetroArch loads "<content name>.state.auto" after the disc index file
// has put the core on the chosen disc, and a state puts back the disc that was in the drive when it
// was made: picking disc 2 would start disc 1. So a pick that differs from the disc the state is on
// starts that disc fresh: the state file is put aside (renamed, never deleted) as
// "<name>.nano-disc<N>.state.auto", and picking that disc again puts it back. One resume point is
// kept per disc (an older one for the same disc is replaced). A state whose disc is not known is
// put aside as "<name>.nano-prev.state.auto" and never put back (a later one replaces it).

// The state folder settings of retroarch.cfg into *out (savestate_directory, sort_savestates_enable,
// sort_savestates_by_content_enable, savestates_in_content_dir), for saveFolder. The caller gives
// the default folder and, when sorting by core, the library name; sortByCore starts false (RetroArch's default).
void readStateSettings(const std::string& cfgText, SaveDir* out);
// <folder>/<content name without its extension>.state.auto; "" when folder or name is empty.
std::string statePath(const std::string& folder, const std::string& contentPath);
// The auto state's place for a disc put aside: disc >= 0 is disc N+1's, -1 the unknown one. "" for an
// autoPath that does not end in ".state.auto".
std::string stashPath(const std::string& autoPath, int disc);

// The disc the auto state is believed to be on, from Nano's record entry and the disc index file as it
// is now (index and time, as readLdci). The file's index when RetroArch rewrote it after Nano's write
// (the time is later than the one Nano measured: the game it ran ended on that disc); else what Nano
// recorded for the state; -1 (unknown) when nothing is recorded. An entry without a recorded state
// disc is never guessed from file times: the SwanStation core does not keep RetroArch's disc index
// file on the disc it really runs, so a state newer than that file proves nothing (a disc 1 session
// was once taken for disc 2's). Unknown is always safe: the state is put aside, never resumed.
int stateDiscOf(const Recorded& recorded, int ldciIndex, long long ldciTime);
// The disc w's state is believed to be on before a launch, by the playlist's entry; when sorted, by the state's
// own, and -1 when that is about another disc index file (another core's). Without one, by the playlist's where the
// file times prove it. Fills in w's times, ldciIndex and savedDisc.
int stateDiscNow(const std::string& recordFile, LdciWrite* w);
// The same once the game has closed, before the state is moved: stateDisc as shipped. When sorted, a state not
// saved since its entry was made is on the entry's disc whatever was played since, and a disc index file
// written (ldciTime) well after the state says nothing about it: another core or a session that saved none.
int settledStateDisc(const LdciWrite& w, int stateDisc, long long ldciTime);

// ---- Reading the disc a state was really made on ----
//
// RetroArch states (RZIP: "#RZIPv", 1, "#", chunk size u32, total size u64 at 8 and 12, then from 20
// repeated [u32 compressed length][zlib stream]) hold the core's own memory, and a PS1 core keeps the
// path of the disc image it runs in it (the playlist's path near the start,
// the disc file's later: both seen within the first 4.4 MB of an 11.5 MB state). So the state says which of the playlist's
// discs it was made on, whatever the disc index file or Nano's record say. Cheap and bounded: at most
// kStateScanBytes read and inflated and at most kStateScanMillis spent (a cut scan only finds less: unknown), and only when a state exists.
constexpr size_t kStateScanBytes = 5u << 20;
constexpr long long kStateScanMillis = 400;   // the playlist session's disc path sits ~4.4 MB in; generous for the H700, runs at a picker launch/close only
// The first kStateScanBytes of a state file's content: RZIP chunks inflated as far as they are good
// (a corrupt or cut chunk ends it), or the file's own first bytes when it is not RZIP.
std::string stateContent(const std::string& fileBytes);
// The 0-based disc of discs that content names: the one disc whose file name (the last part of a
// path-like string, after a '/') appears. -1 (unknown) when none does, when the discs it names differ,
// or when two discs share the name. The playlist's own path names no disc and counts for nothing.
int stateContentDisc(const std::string& content, const std::vector<Disc>& discs);
// The same for the state file at path (reads at most kStateScanBytes of it); -1 when it cannot be read.
int stateFileDisc(const std::string& path, const std::vector<Disc>& discs);

enum class StateStep { None, Resume, RestoreOwn, StashThenFresh, StashThenRestore };
// What to do with the state for a pick: autoExists, the disc it is on (-1 unknown), the chosen disc
// and whether that disc has a state put aside.
StateStep planState(bool autoExists, int stateDisc, int chosen, bool chosenStashed);
// Does it on autoPath (and its ".png" thumbnail when there is one): renames only, but that the thumbnail
// of a state that is replaced goes with it. stashedAs: the
// disc the old state went to (-1 unknown, -2 nothing put aside). ok false when a rename failed (then
// nothing is lost; the state may still be where it was).
// With discs given, the states are read first (stateFileDisc): the auto state's real disc replaces
// stateDisc (stateUsed tells which was taken; realDisc is -1 when nothing could be read), and a state put
// aside for the chosen disc that verifiably holds another disc is not restored: it is relabelled to
// that disc's own place, or to the unknown one when that place is taken (relabelledTo: that disc,
// -1 the unknown one, -2 none).
// keepUnknown (LdciWrite's): a state on no known disc goes to a free "<name>.nano-prev<N>.state.auto",
// so it never replaces another one.
struct StateSwap {
    StateStep step = StateStep::None;
    bool ok = true;
    bool restored = false;
    int stashedAs = -2;
    int realDisc = -1;       // the auto state's disc as its content says (-1: not read or not known)
    int stateUsed = -1;      // the disc the auto state was taken to be on in the end
    int relabelledTo = -2;   // the chosen disc's put aside state, found to hold another disc
};
StateSwap swapState(const std::string& autoPath, int stateDisc, int chosen,
                    const std::vector<Disc>* discs = nullptr, bool keepUnknown = false);

// ---- The disc picker as a touch list (every theme) ----

// A row of the picker as tall as a fingertip needs, in screen pixels, for a w x h screen: 1/8 of the
// shorter side, which is about 9 mm (a comfortable ~48 dp touch target) on the Cube's 720 x 720 panel
// (taken as about 3.95 inch; the panel's real density is not read anywhere in Nano), at least 44 px
// on a small screen and at most 112 px on a big external one. Every theme draws and hit-tests its
// rows at least this tall for the picker, so a finger can pick one and the rows are apart.
inline float pickerRowPitch(int w, int h) {
    const float unit = (float)std::min(w, h);
    return std::max(44.0f, std::min(112.0f, unit * 0.125f));
}
// The first of `visible` rows shown of n, the selection `sel` in the middle where it can be: what
// a list that follows its selection (a key or a drag) draws.
inline int pickerFirstRow(int n, int sel, int visible) {
    if (visible < 1) visible = 1;
    if (n <= visible) return 0;
    return std::max(0, std::min(sel - visible / 2, n - visible));
}
// How many rows of pitch fit in room (pixels), at least min.
inline int pickerVisibleRows(float room, float pitch, int min = 1) {
    return std::max(min, pitch > 0.0f ? (int)(room / pitch) : min);
}

}  // namespace nanodiscs
}  // namespace android
