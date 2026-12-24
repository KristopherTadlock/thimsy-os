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

// The ownership sidecar (controller_layout_plan.md §11, arcade_controls_plan.md §6.2): what Nano
// wrote into emulators' settings on its own, so it changes only what is still its own and does a
// one-time change only once. It records one-time migrations (D1: MAME's button profiles turned on
// once) and the files Nano wrote whole (phase 5: Thimsy's per-game arcade remaps): each file's
// path, the keys it set, their values and the SHA-256 of what it wrote. Nano changes or deletes such
// a file only while it is still its own: the text still has that hash, or (for the arcade remaps,
// which RetroArch saves again on every exit, NanoArcadeRemap.h) it still sets those values and
// nothing more; a file the player saved over is theirs.
// No Android dependency: host-tested.
//
// The file: {"version": 1, "migrations": {"<id>": {"files": ["<path>", ...]}},
// "files": {"<path>": {"owner": "<who>", "keys": ["<key>", ...], "values": {"<key>": "<value>"},
// "sha256": "<hex>"}}}. Members it does not know are kept as they are. A sidecar that is there but
// cannot be read (a link, larger than kMaxSidecar, not JSON) is never replaced: every writer below
// returns false, so a bad read cannot lose the migrations and records it holds.
#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace android {
namespace nanoowned {

inline constexpr const char* kOwnedFile = "/data/system/nano_pads_owned.json";
// D1 (arcade_controls_plan.md §6.3): mame_buttons_profiles "disabled" made "enabled" once.
inline constexpr const char* kMameProfilesD1 = "mame_buttons_profiles_d1";
constexpr size_t kMaxSidecar = 1u << 20;   // a write that would make it larger is refused
constexpr size_t kMaxFiles = 4096;   // records kept; a sidecar with more takes no new ones

// Whether the migration `id` is recorded in the sidecar at `path`. A missing file records none; one
// that is there but cannot be read (or whose "migrations" member is not an object) counts as recording
// it (a one-time change is not repeated on a guess); *usable, when given, says whether the sidecar
// could be read (false for that case, so a caller can tell "recorded" from "cannot tell").
bool migrationDone(const std::string& path, const std::string& id, bool* usable = nullptr);
// Records the migration `id` and the files it changed. The file is replaced atomically (written
// beside it, then renamed), mode 0600. False when it could not be written, or the sidecar is there
// but cannot be read (it is left as it is). The records named in `superseded` are removed in the
// same write (the multitap writer's older records of a folder, whose files the new one lists).
bool recordMigration(const std::string& path, const std::string& id, const std::vector<std::string>& files,
                     const std::vector<std::string>& superseded = {});
// Appends to *out every file recorded by a migration whose id starts with `prefix` (the multitap
// writer's earlier tables: what Thimsy wrote once stays the user's to delete). Fails closed: false,
// with *out left empty, when the sidecar is there but cannot be read, its "migrations" member is not
// an object, or a migration of that prefix has no usable list of files, because an empty answer
// there would read as "nothing was written before" and the caller would write it all again. A
// missing sidecar is not an error: true, nothing recorded.
bool migrationFiles(const std::string& path, const std::string& prefix, std::vector<std::string>* out);
// The same records one by one (the migration id with its files), for a caller that attributes a record's
// files by its id (the multitap writer's per-folder record, review NR-2). Fails closed as migrationFiles.
struct MigrationRecord {
    std::string id;
    std::vector<std::string> files;
};
bool migrationRecords(const std::string& path, const std::string& prefix, std::vector<MigrationRecord>* out);

// ---- files Nano wrote whole ----

struct FileRecord {
    std::string file;                // the path as the emulator's settings name it (/storage/...)
    std::string owner;               // what wrote it ("arcade-remap")
    std::vector<std::string> keys;   // the settings it set
    std::map<std::string, std::string> values;   // each key's value as written ("" none recorded)
    std::string sha256;              // of the whole text written, lower-case hex
};
// The record for `file`; false when there is none.
bool fileRecord(const std::string& sidecar, const std::string& file, FileRecord* out);
// Every record (of `owner`, when given), sorted by file.
std::vector<FileRecord> fileRecords(const std::string& sidecar, const std::string& owner = std::string());
// Adds or replaces the record for r.file. False when the sidecar could not be written (or would grow
// past kMaxSidecar), cannot be read, or holds kMaxFiles records already.
bool recordFile(const std::string& sidecar, const FileRecord& r);
// The same for many files in one write of the sidecar: all of them, or none when it answers false.
bool recordFiles(const std::string& sidecar, const std::vector<FileRecord>& rs);
// Drops the record for `file` (nothing to do: true; a sidecar that cannot be read: false).
bool forgetFile(const std::string& sidecar, const std::string& file);
// Whether text is what Nano wrote to `file`: its record's hash. The test every change or deletion
// of an owned file passes first (the arcade remaps add a test by meaning, nanoarcade::ownsRemap).
bool ownsText(const std::string& sidecar, const std::string& file, const std::string& text);

// SHA-256 of data, lower-case hex (FIPS 180-4; self-contained, so the Linux build
// need no crypto library).
std::string sha256Hex(const std::string& data);

}  // namespace nanoowned
}  // namespace android
