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
// the byte order mark stay. No file is opened here (NanoM3uFile.h does that).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "platform/seams/StorageNames.h"

namespace android {
namespace nanom3u {

// One change to a playlist, by full path. Making one again that is in the file already changes nothing.
struct Edit {
    enum class Kind { Add = 0, Remove = 1, Move = 2 };
    Kind kind = Kind::Add;
    std::string file;
    std::string other;   // Move: the entry it changes places with
    int dir = 0;         // Move: -1, file comes before other; 1, after it
    uint64_t seq = 0;    // the caller's count of its changes
};

// A path without "//", "/./" and "/../", as the library names its files.
inline std::string cleanPath(const std::string& p) {
    std::vector<std::string> parts;
    for (size_t at = 0; at <= p.size();) {
        size_t end = p.find('/', at);
        if (end == std::string::npos) end = p.size();
        const std::string part = p.substr(at, end - at);
        if (part == "..") {
            if (!parts.empty()) parts.pop_back();
        } else if (!part.empty() && part != ".") {
            parts.push_back(part);
        }
        at = end + 1;
    }
    std::string out;
    for (const auto& part : parts) out += "/" + part;
    return out.empty() ? "/" : out;
}

// The folder of a full path, with its last slash.
inline std::string folderOf(const std::string& path) { return path.substr(0, path.rfind('/') + 1); }

// The card, drive, share or internal storage a full path is on: paths within one may be relative.
inline std::string storageOf(const std::string& path) {
    const nanoseam::storage::Names& n = nanoseam::storage::names();
    const auto in = [&path](const std::string& dir) { return path.compare(0, dir.size(), dir) == 0; };
    for (const char* dir : n.internalWithSelf) if (in(dir)) return dir;
    // A card is <volumes><id>. What is mounted raw, cards and shares, is a folder in one of the folders
    // of the first one's parent. Anywhere else the first folder counts.
    const std::string raw = n.volumesRaw;
    int parts = in(raw.substr(0, raw.find('/', 1) + 1)) ? 3 : in(n.volumes) ? 2 : 1;
    size_t end = 0;
    for (; parts > 0 && end != std::string::npos; parts--) end = path.find('/', end + 1);
    return path.substr(0, end);
}

class Playlist {
public:
    // path: the playlist's own full path; its entries are relative to its folder.
    Playlist(const std::string& text, const std::string& path) : mDir(folderOf(path)) {
        size_t at = 0;
        if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) {
            mBom = true;
            at = 3;
        }
        while (at < text.size()) {
            size_t nl = text.find('\n', at);
            if (nl == std::string::npos) {
                mLines.push_back({text.substr(at), std::string()});
                mLastHasEol = false;
                break;
            }
            const size_t end = nl > at && text[nl - 1] == '\r' ? nl - 1 : nl;
            mLines.push_back({text.substr(at, end - at), text.substr(end, nl + 1 - end)});
            if (mLines.size() == 1) mEol = mLines[0].eol;
            at = nl + 1;
        }
    }

    // The full path of each entry in the file's order, whether there is such a file or not.
    std::vector<std::string> entries() const {
        std::vector<std::string> out;
        for (const auto& l : mLines) if (isEntry(l.text)) out.push_back(entryPath(l.text));
        return out;
    }

    // Makes the change. false: a name this format cannot hold (one with a line break). An entry to remove
    // or move that is not there any more is no failure.
    bool apply(const Edit& e) {
        const size_t at = find(e.file, 0, 1);
        if (e.kind == Edit::Kind::Add) return at != kNone || add(e.file);
        if (at == kNone) return true;
        if (e.kind == Edit::Kind::Remove) {
            for (size_t i = at; i != kNone; i = find(e.file, 0, 1)) remove(i);
            return true;
        }
        // On the right side already: nothing to do.
        const size_t with = e.dir < 0 ? find(e.other, at, -1) : find(e.other, at, 1);
        if (with != kNone && with != at) swap(at < with ? at : with, at < with ? with : at);
        return true;
    }

    // Makes the changes one after another and gives the ones the file cannot hold: a song whose name it
    // cannot, and the moves that name such a song. They are over when that song is removed again.
    std::vector<Edit> applyAll(const std::vector<Edit>& edits) {
        std::vector<Edit> left;
        for (const Edit& e : edits) {
            const bool held = apply(e);
            if (e.kind == Edit::Kind::Remove)
                left.erase(std::remove_if(left.begin(), left.end(), [&e](const Edit& l) {
                    return l.file == e.file || (l.kind == Edit::Kind::Move && l.other == e.file);
                }), left.end());
            else if (!held || (e.kind == Edit::Kind::Move && (isAdded(left, e.file) || isAdded(left, e.other))))
                left.push_back(e);
        }
        return left;
    }

    // Whether these changes add the song.
    static bool isAdded(const std::vector<Edit>& edits, const std::string& file) {
        return std::any_of(edits.begin(), edits.end(),
                           [&file](const Edit& e) { return e.kind == Edit::Kind::Add && e.file == file; });
    }

    std::string text() const {
        std::string out = mBom ? "\xEF\xBB\xBF" : "";
        // Without a line it would be an empty file, which no scan takes for a playlist.
        if (mLines.empty()) return out + "#EXTM3U" + mEol;
        for (size_t i = 0; i < mLines.size(); i++) {
            const bool last = i + 1 == mLines.size();
            out += mLines[i].text;
            if (last && !mLastHasEol) break;
            out += mLines[i].eol.empty() ? mEol : mLines[i].eol;
        }
        return out;
    }

private:
    struct Line { std::string text, eol; };
    static constexpr size_t kNone = (size_t)-1;

    static std::string trimmed(const std::string& s) {
        const size_t b = s.find_first_not_of(" \t\r");
        return b == std::string::npos ? std::string() : s.substr(b, s.find_last_not_of(" \t\r") + 1 - b);
    }
    static bool isEntry(const std::string& line) {
        const std::string s = trimmed(line);
        return !s.empty() && s[0] != '#';
    }
    // A line that says something about the next entry, and goes where that goes.
    static bool isAbout(const std::string& line) {
        const std::string s = trimmed(line);
        return s.compare(0, 7, "#EXTINF") == 0 || s.compare(0, 10, "#EXTVLCOPT") == 0;
    }
    std::string entryPath(const std::string& line) const {
        std::string s = trimmed(line);
        if (s.find("://") != std::string::npos) return s;   // a stream
        for (auto& c : s) if (c == '\\') c = '/';           // written on Windows
        return cleanPath(s[0] == '/' ? s : mDir + s);
    }

    // The nearest entry of this file from line `from` on, that one included, downwards or upwards.
    size_t find(const std::string& file, size_t from, int dir) const {
        for (size_t i = from; i < mLines.size(); i += (size_t)dir)   // past 0 it wraps, and ends
            if (isEntry(mLines[i].text) && entryPath(mLines[i].text) == file) return i;
        return kNone;
    }

    // The entry's line and the ones about it, which stand between the entry before and it.
    std::vector<bool> block(size_t entry) const {
        std::vector<bool> in(mLines.size(), false);
        in[entry] = true;
        for (size_t i = entry; i > 0 && !isEntry(mLines[i - 1].text); i--)
            if (isAbout(mLines[i - 1].text)) in[i - 1] = true;
        return in;
    }
    std::vector<Line> pick(const std::vector<bool>& in) const {
        std::vector<Line> out;
        for (size_t i = 0; i < mLines.size(); i++) if (in[i]) out.push_back(mLines[i]);
        return out;
    }

    void remove(size_t entry) {
        std::vector<bool> in = block(entry);
        in.flip();
        mLines = pick(in);
    }
    void swap(size_t a, size_t b) {
        const std::vector<bool> inA = block(a), inB = block(b);
        const std::vector<Line> linesA = pick(inA), linesB = pick(inB);
        std::vector<Line> out;
        for (size_t i = 0; i < mLines.size(); i++) {
            if (i == a) out.insert(out.end(), linesB.begin(), linesB.end());
            else if (i == b) out.insert(out.end(), linesA.begin(), linesA.end());
            else if (!inA[i] && !inB[i]) out.push_back(mLines[i]);
        }
        mLines.swap(out);
    }

    // At the end, written as the file writes its other entries: from its own folder, unless they are all
    // full paths or the file is on another storage, and with their slashes.
    bool add(const std::string& file) {
        bool full = false, relative = false, slash = false, back = false;
        for (const auto& l : mLines) {
            const std::string s = trimmed(l.text);
            if (!isEntry(s) || s.find("://") != std::string::npos) continue;
            (s[0] == '/' ? full : relative) = true;
            slash = slash || s.find('/') != std::string::npos;
            back = back || s.find('\\') != std::string::npos;
        }
        std::string s = file;
        if ((relative || !full) && storageOf(file) == storageOf(mDir)) {
            size_t same = 0;   // the folders both have
            for (size_t i = 0; i < mDir.size() && i < file.size() && mDir[i] == file[i]; i++)
                if (mDir[i] == '/') same = i + 1;
            s.clear();
            for (size_t i = same; i < mDir.size(); i++) if (mDir[i] == '/') s += "../";
            s += file.substr(same);
            if (s[0] == '#' || s[0] == ' ' || s[0] == '\t') s = "./" + s;
            if (back && !slash) for (auto& c : s) if (c == '/') c = '\\';
        }
        if (s.find_first_of("\r\n") != std::string::npos || !isEntry(s) || entryPath(s) != file) return false;
        mLines.push_back({s, std::string()});
        return true;
    }

    std::string mDir;
    std::vector<Line> mLines;
    std::string mEol = "\n";     // the first line's
    bool mBom = false;
    bool mLastHasEol = true;
};

// Shows the changes a file cannot hold (applyAll) over the list of its entries. The songs it does not have
// go to their places; the file's own keep their order.
inline void layOver(std::vector<std::string>* files, const std::vector<Edit>& left) {
    for (const Edit& e : left) {
        const auto at = std::find(files->begin(), files->end(), e.file);
        if (e.kind == Edit::Kind::Add) {
            if (at == files->end()) files->push_back(e.file);
            continue;
        }
        const auto with = std::find(files->begin(), files->end(), e.other);
        if (at == files->end() || with == files->end() || at == with || (e.dir < 0) == (at < with)) continue;
        // On the wrong side: the one the file does not have moves past the other.
        const bool own = Playlist::isAdded(left, e.file);
        const std::string song = own ? e.file : e.other, past = own ? e.other : e.file;
        const bool before = own == (e.dir < 0);
        files->erase(own ? at : with);
        files->insert(std::find(files->begin(), files->end(), past) + (before ? 0 : 1), song);
    }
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
    std::vector<P> merged, before;
    for (auto& p : *now) (p.m3uPath.empty() ? merged : before).push_back(std::move(p));
    bool differs = false;
    for (auto& p : found) {
        const auto gone = deleted.find(p.m3uPath);
        if (gone != deleted.end() && gone->second > scanSeq) {
            differs = true;
            continue;
        }
        const auto was = std::find_if(before.begin(), before.end(),
                                      [&p](const P& b) { return b.m3uPath == p.m3uPath; });
        if (was != before.end()) {
            if (was->editSeq > scanSeq) {
                p = std::move(*was);
                differs = true;
            } else {
                p.unsaved = std::move(was->unsaved);
                p.saveFailed = was->saveFailed;
                p.saveTold = was->saveTold;
            }
            before.erase(was);
        }
        merged.push_back(std::move(p));
    }
    for (auto& p : before) {
        if (p.unsaved.empty() && p.editSeq <= scanSeq) continue;
        merged.push_back(std::move(p));
        differs = true;
    }
    *now = std::move(merged);
    return differs;
}

}  // namespace nanom3u
}  // namespace android
