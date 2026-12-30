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

// The text of an .m3u or .m3u8 playlist: what it lists, and the player's changes to it. The file is the
// player's, and other programs may read it, so a change touches only the entry it is about: comments,
// entries Nano does not show (a file that is missing, a stream), the way paths are written, line ends and
// the byte order mark stay. No file is opened here (NanoM3uFile.h does that). The code is Rust:
// rust/crates/nano-core/src/m3u.rs; what moves Nano's own playlists about is here.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "NanoFfiCall.h"
#include "platform/seams/StorageNames.h"

namespace android {
namespace nanom3u {

// One change to a playlist, by full path. Making one again that is in the file already changes nothing.
struct Edit {
    // Make: a playlist made in Nano, whose file is not there yet (NanoM3uFile.h makes it); no change else.
    enum class Kind { Add = 0, Remove = 1, Move = 2, Make = 3 };
    Kind kind = Kind::Add;
    std::string file;
    std::string other;   // Move: the entry it changes places with
    int dir = 0;         // Move: -1, file comes before other; 1, after it
    uint64_t seq = 0;    // the caller's count of its changes
};
template <class W>
void wire(W& w, Edit& e) { w(e.kind, e.file, e.other, e.dir, e.seq); }

// The platform's names of the storage that a path can be on, for Rust.
struct StorageNames {
    std::vector<std::string> internal;
    std::string volumes, volumesRaw;
};
template <class W>
void wire(W& w, StorageNames& n) { w(n.internal, n.volumes, n.volumesRaw); }
inline StorageNames storageNames() {
    const nanoseam::storage::Names& n = nanoseam::storage::names();
    return {{n.internalWithSelf.begin(), n.internalWithSelf.end()}, n.volumes, n.volumesRaw};
}

// A path without "//", "/./" and "/../", as the library names its files.
inline std::string cleanPath(const std::string& p) {
    return nanoffi::call<std::string>(nano_ffi_m3u_clean_path, p);
}

// The folder of a full path, with its last slash.
inline std::string folderOf(const std::string& path) { return path.substr(0, path.rfind('/') + 1); }

// The card, drive, share or internal storage a full path is on: paths within one may be relative.
inline std::string storageOf(const std::string& path) {
    return nanoffi::call<std::string>(nano_ffi_m3u_storage_of, storageNames(), path);
}

class Playlist {
public:
    // path: the playlist's own full path; its entries are relative to its folder.
    Playlist(const std::string& text, const std::string& path)
        : mRust(nano_ffi_m3u_new, nano_ffi_m3u_free, nullptr, text, path, storageNames()) {}

    // The full path of each entry in the file's order, whether there is such a file or not.
    std::vector<std::string> entries() const {
        return mRust.call<std::vector<std::string>>(nano_ffi_m3u_entries);
    }

    // Makes the change. false: a name this format cannot hold (one with a line break). An entry to remove
    // or move that is not there any more is no failure.
    bool apply(const Edit& e) { return mRust.call<bool>(nano_ffi_m3u_apply, e); }

    // Makes the changes one after another and gives the ones the file cannot hold: a song whose name it
    // cannot, and the moves that name such a song. They are over when that song is removed again.
    std::vector<Edit> applyAll(const std::vector<Edit>& edits) {
        return mRust.call<std::vector<Edit>>(nano_ffi_m3u_apply_all, edits);
    }

    std::string text() const { return mRust.call<std::string>(nano_ffi_m3u_text); }

private:
    nanoffi::Object mRust;
};

// Shows the changes a file cannot hold (applyAll) over the list of its entries. The songs it does not have
// go to their places; the file's own keep their order.
inline void layOver(std::vector<std::string>* files, const std::vector<Edit>& left) {
    if (!left.empty()) *files = nanoffi::call<std::vector<std::string>>(nano_ffi_m3u_lay_over, *files, left);
}

// How far one playlist's file has the changes made to it.
struct Written {
    uint64_t upTo = 0;            // the last change it was written with
    std::vector<uint64_t> left;   // the ones up to there that it cannot hold
    bool failed = false;          // the last try left it as it was

    // Takes out the changes that are in the file.
    void dropWritten(std::vector<Edit>* edits) const {
        edits->erase(std::remove_if(edits->begin(), edits->end(), [this](const Edit& e) {
            return e.seq <= upTo && std::find(left.begin(), left.end(), e.seq) == left.end();
        }), edits->end());
    }
    // A try to write these (not none), with writeEdits' answer.
    void tried(const std::vector<Edit>& edits, int err, const std::vector<Edit>& notHeld) {
        failed = err != 0;
        if (failed) return;
        upTo = std::max(upTo, edits.back().seq);
        left.clear();
        for (const Edit& e : notHeld) left.push_back(e.seq);
    }
};

// Takes over into the playlist what its file has now. True when it has more than the playlist knew.
// Several changes can wait behind one slow write; the turns that then find nothing to do say nothing
// about the file, so the last real try counts.
template <typename P>
bool settle(P* p, const Written& w) {
    const size_t before = p->unsaved.size();
    w.dropWritten(&p->unsaved);
    p->saveFailed = !p->unsaved.empty() && (w.failed || !w.left.empty());
    if (p->unsaved.empty()) p->saveTold = false;
    return p->unsaved.size() != before;
}

// Puts what a scan found in the .m3u files in the place of the playlists it is to replace. Kept as they
// are: the ones made in Nano, one the player changed since the scan began (scanSeq, as Edit::seq counts),
// and one whose file is away with changes it could not take. One deleted since then (deleted: path and
// count) stays away, though the scan read its file. True when the outcome is not just what the scan found.
// P is NanoMenu::MusicPlaylist.
template <typename P>
bool mergeScan(std::vector<P>* now, std::vector<P> found, uint64_t scanSeq,
               const std::map<std::string, uint64_t>& deleted) {
    std::vector<std::tuple<std::string, bool, uint64_t>> known;
    for (const P& p : *now) known.emplace_back(p.m3uPath, !p.unsaved.empty(), p.editSeq);
    std::vector<std::string> paths;
    for (const P& p : found) paths.push_back(p.m3uPath);
    const std::vector<std::pair<std::string, uint64_t>> gone(deleted.begin(), deleted.end());
    // Each playlist's place in *now or in found, and of one in found the place in *now of what it replaces.
    using Merged = std::vector<std::tuple<int, int, int>>;
    const auto [places, differs] =
            nanoffi::call<std::pair<Merged, bool>>(nano_ffi_m3u_merge_scan, known, paths, scanSeq, gone);
    std::vector<P> merged;
    for (const auto& [kept, isFound, was] : places) {
        if (kept >= 0) {
            merged.push_back(std::move((*now)[(size_t)kept]));
            continue;
        }
        merged.push_back(std::move(found[(size_t)isFound]));
        if (was < 0) continue;
        P& before = (*now)[(size_t)was];
        merged.back().unsaved = std::move(before.unsaved);
        merged.back().saveFailed = before.saveFailed;
        merged.back().saveTold = before.saveTold;
    }
    *now = std::move(merged);
    return differs;
}

// ---- The playlists made in Nano (LIBRARY-FORMAT.md 4.22) ----

// Their folder on a card. Everything in it is a playlist, also one whose songs are all on another device.
constexpr const char* kCardFolder = "Thimsy/playlists/";

inline bool inCardFolder(const std::string& path) {
    return nanoffi::call<bool>(nano_ffi_m3u_in_card_folder, path);
}

// The name as a file on any card can have it: exFAT and FAT forbid some characters and a dot or space at the
// end, and no scan reads a name that begins with a dot. Cut to maxBytes between two characters.
inline std::string fileNameFor(const std::string& name, size_t maxBytes = 120) {
    return nanoffi::call<std::string>(nano_ffi_m3u_file_name_for, name, maxBytes);
}

// Names on a card that differ only in case are one file.
inline bool sameFileName(const std::string& a, const std::string& b) {
    return nanoffi::call<bool>(nano_ffi_m3u_same_file_name, a, b);
}

// Gives the playlist made in Nano the file folder/name.m3u8, which its unsaved changes make with its songs.
template <typename P>
void giveFile(P* p, const std::string& folder, const std::string& name, uint64_t* seq) {
    p->name = name;
    p->m3uPath = folder + name + ".m3u8";
    Edit make;
    make.kind = Edit::Kind::Make;
    make.seq = ++*seq;
    p->unsaved.assign(1, make);
    for (const std::string& f : p->files) {
        Edit e;
        e.file = f;
        e.seq = ++*seq;
        p->unsaved.push_back(e);
    }
    p->editSeq = *seq;
}

// Playlists kept on the device until now go to folder, which was scanned: where the card has one of that name
// it stays, and the device's becomes "<name> (<device>)" (OA-64 A29). One the card has with all of its songs
// is there already, from a move that a power cut kept Nano from noting. True when anything changed.
template <typename P>
bool moveToFolder(std::vector<P>* lists, const std::string& folder, const std::string& device, uint64_t* seq) {
    const auto onDevice = [](const P& p) { return p.m3uPath.empty(); };
    if (std::none_of(lists->begin(), lists->end(), onDevice)) return false;
    std::vector<std::tuple<std::string, std::string, std::vector<std::string>>> known;
    for (const P& p : *lists) known.emplace_back(p.m3uPath, p.name, p.files);
    // One for each that is on the device: its name in the folder, or none when it goes.
    const auto names = nanoffi::call<std::vector<std::optional<std::string>>>(nano_ffi_m3u_names_in_folder, known,
                                                                              folder, device);
    std::vector<P> left;
    size_t at = 0;
    for (P& p : *lists) {
        if (onDevice(p)) {
            const std::optional<std::string>& name = names[at++];
            if (!name) continue;
            giveFile(&p, folder, *name, seq);
        }
        left.push_back(std::move(p));
    }
    *lists = std::move(left);
    return true;
}

}  // namespace nanom3u
}  // namespace android
