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
    std::string line;    // the playlist's line, as written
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

// ---- RetroArch's disc index file (.ldci) ----

// The folder RetroArch saves a content's files in, which holds its disc index file too
// (runloop_path_set_redirect): savefile_directory, the content's folder when that is empty or
// savefiles_in_content_dir is on, then the content folder's name when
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
// spelling, as RetroArch and the core named it.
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
};
Recorded recordedEntry(const std::string& recordText, const std::string& m3uPath);
// The disc recorded for m3uPath in the record's text; -1 when none.
int recordedDisc(const std::string& recordText, const std::string& m3uPath);
// The record's text with m3uPath's disc set to index, recorded at `time` (most recent last, at most
// kMaxRecords).
constexpr size_t kMaxRecords = 500;
std::string withDisc(const std::string& recordText, const std::string& m3uPath, int index, long long time = 0);
// The same on the file at recordFile: read, and written whole (a temporary file renamed over it).
// writeRecord records the time now unless given one.
Recorded readRecordEntry(const std::string& recordFile, const std::string& m3uPath);
int readRecord(const std::string& recordFile, const std::string& m3uPath);
bool writeRecord(const std::string& recordFile, const std::string& m3uPath, int index, long long time = -1);

// The disc the chooser starts on: whichever of RetroArch's disc index file (ldciIndex, written at
// ldciTime) and Nano's record entry is newer, RetroArch's on a tie or when the entry has no time;
// else the first disc. An index past the playlist counts as none. RetroArch's file changes only in
// its own sessions of the playlist, Nano's record on every launch from the chooser (a disc handed to
// a standalone emulator too), so neither always has the last disc played.
int preselect(int ldciIndex, long long ldciTime, const Recorded& recorded, size_t discs);

}  // namespace nanodiscs
}  // namespace android
