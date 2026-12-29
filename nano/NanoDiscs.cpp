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

#include "NanoDiscs.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

#include <map>

#include "NanoAtomicFile.h"
#include "NanoJson.h"

namespace android {
namespace nanodiscs {

namespace {

constexpr size_t kMaxPlaylist = 256u << 10;   // a larger .m3u is not a playlist of discs
constexpr size_t kMaxDiscs = 99;
constexpr size_t kMaxSmallFile = 1u << 20;   // an .ldci or the record past this is not read

bool startsWith(const std::string& s, const char* prefix) {
    return s.compare(0, strlen(prefix), prefix) == 0;
}

std::string lower(std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

std::string extOf(const std::string& path) {
    const size_t slash = path.find_last_of('/'), dot = path.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return std::string();
    return lower(path.substr(dot + 1));
}

std::string baseName(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string stem(const std::string& path) {
    std::string name = baseName(path);
    const size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) name.erase(dot);
    return name;
}

std::string folderOf(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) b++;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) e--;
    return s.substr(b, e - b);
}

// "." and ".." folded and doubled '/' made one; ".." never climbs above the root.
std::string folded(const std::string& path) {
    const bool absolute = !path.empty() && path[0] == '/';
    std::vector<std::string> parts;
    size_t p = 0;
    while (p <= path.size()) {
        size_t q = path.find('/', p);
        if (q == std::string::npos) q = path.size();
        const std::string part = path.substr(p, q - p);
        if (part == "..") {
            if (!parts.empty() && parts.back() != "..") parts.pop_back();
            else if (!absolute) parts.push_back(part);
        } else if (!part.empty() && part != ".") {
            parts.push_back(part);
        }
        p = q + 1;
    }
    std::string out = absolute ? "/" : "";
    for (size_t i = 0; i < parts.size(); i++) out += (i ? "/" : "") + parts[i];
    return out;
}

bool readSmall(const std::string& path, size_t cap, std::string* out) {
    out->clear();
    // O_NONBLOCK: a FIFO in place of the file never holds up a launch.
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || (size_t)st.st_size > cap) {
        close(fd);
        return false;
    }
    char buf[8192];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        out->append(buf, (size_t)n);
        if (out->size() > cap) break;
    }
    close(fd);
    return n == 0;
}

}  // namespace

bool isPlaylist(const std::string& path) {
    const std::string ext = extOf(path);
    return ext == "m3u" || ext == "m3u8";
}

bool extsAccept(const std::string& exts, const std::string& path) {
    const std::string ext = extOf(path);
    if (ext.empty()) return false;
    size_t p = 0;
    while (p <= exts.size()) {
        size_t q = exts.find(',', p);
        if (q == std::string::npos) q = exts.size();
        std::string one = lower(trim(exts.substr(p, q - p)));
        if (!one.empty() && one[0] == '.') one.erase(0, 1);
        if (one == ext) return true;
        p = q + 1;
    }
    return false;
}

std::string discLabel(const std::string& path) {
    return stem(path);
}

bool namesAFile(const Disc& disc) {
    if (disc.line.find('|') != std::string::npos) return false;
    // A file's name may hold a # ("Game #2.chd"): only one right after an archive's extension splits the
    // line, as RetroArch reads it.
    for (size_t at = disc.line.find('#'); at != std::string::npos; at = disc.line.find('#', at + 1)) {
        const std::string ext = extOf(disc.line.substr(0, at));
        if (ext == "zip" || ext == "7z" || ext == "apk") return false;
    }
    return true;
}

std::vector<Disc> parsePlaylist(const std::string& text, const std::string& m3uPath) {
    std::vector<Disc> out;
    const std::string folder = folderOf(m3uPath);
    size_t p = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;   // a UTF-8 byte order mark (Notepad)
    while (p < text.size() && out.size() < kMaxDiscs) {
        size_t q = text.find('\n', p);
        if (q == std::string::npos) q = text.size();
        std::string line = trim(text.substr(p, q - p));
        p = q + 1;
        if (line.empty() || line[0] == '#') continue;
        std::replace(line.begin(), line.end(), '\\', '/');   // a playlist made on Windows
        Disc d;
        d.line = line;
        d.corePath = line[0] == '/' ? line : folder + "/" + line;
        d.path = folded(d.corePath);
        d.label = discLabel(d.path);
        if (d.label.empty()) continue;
        out.push_back(std::move(d));
    }
    return out;
}

std::vector<Disc> readPlaylist(const std::string& m3uPath, const std::string& resolveAs) {
    std::string text;
    if (!isPlaylist(m3uPath) || !readSmall(m3uPath, kMaxPlaylist, &text)) return {};
    return parsePlaylist(text, resolveAs.empty() ? m3uPath : resolveAs);
}

// ---- RetroArch's disc index file ----

void readSaveSettings(const std::string& cfgText, SaveDir* out) {
    size_t p = 0;
    while (p < cfgText.size()) {
        size_t q = cfgText.find('\n', p);
        if (q == std::string::npos) q = cfgText.size();
        const std::string line = trim(cfgText.substr(p, q - p));
        p = q + 1;
        const size_t eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        std::string value = trim(line.substr(eq + 1));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
        if (key == "savefile_directory") out->savefileDirectory = value;
        else if (key == "sort_savefiles_enable") out->sortByCore = value == "true";
        else if (key == "sort_savefiles_by_content_enable") out->sortByContent = value == "true";
        else if (key == "savefiles_in_content_dir") out->inContentDir = value == "true";
    }
}

bool besideContent(const SaveDir& in) {
    return in.inContentDir || (in.savefileDirectory == "default" ? in.defaultDir : in.savefileDirectory).empty();
}

std::string saveFolder(const SaveDir& in, const std::string& contentPath) {
    auto trimSlash = [](std::string d) {
        while (d.size() > 1 && d.back() == '/') d.pop_back();
        return d;
    };
    const std::string contentFolder = folderOf(contentPath);
    std::string dir = in.savefileDirectory == "default" ? in.defaultDir : in.savefileDirectory;
    // The content's folder replaces the directory only: RetroArch 1.22.2 sorts below it too
    // (arcade_controls_plan.md, docs/linux/DECISIONS.md CU-FIRST-IMAGE-3).
    if (besideContent(in)) dir = contentFolder;
    else if (dir[0] != '/') return std::string();   // ":/saves", "~/...": relative to RetroArch itself
    if (dir.empty()) return dir;
    dir = trimSlash(dir);
    if (in.sortByContent) {
        const std::string name = baseName(contentFolder);
        if (!name.empty()) dir += "/" + name;
    }
    if (in.sortByCore) {
        if (in.library.empty()) return std::string();
        dir += "/" + in.library;
    }
    return dir;
}

void readStateSettings(const std::string& cfgText, SaveDir* out) {
    size_t p = 0;
    while (p < cfgText.size()) {
        size_t q = cfgText.find('\n', p);
        if (q == std::string::npos) q = cfgText.size();
        const std::string line = trim(cfgText.substr(p, q - p));
        p = q + 1;
        const size_t eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        std::string value = trim(line.substr(eq + 1));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
        if (key == "savestate_directory") out->savefileDirectory = value;
        else if (key == "sort_savestates_enable") out->sortByCore = value == "true";
        else if (key == "sort_savestates_by_content_enable") out->sortByContent = value == "true";
        else if (key == "savestates_in_content_dir") out->inContentDir = value == "true";
    }
}

std::string statePath(const std::string& folder, const std::string& contentPath) {
    const std::string name = stem(contentPath);
    if (folder.empty() || name.empty()) return std::string();
    return folder + "/" + name + ".state.auto";
}

std::string stashPath(const std::string& autoPath, int disc) {
    static const std::string kSuffix = ".state.auto";
    if (autoPath.size() <= kSuffix.size() ||
        autoPath.compare(autoPath.size() - kSuffix.size(), kSuffix.size(), kSuffix) != 0)
        return std::string();
    // ".auto" stays last: the game list scan skips ".auto" and ".state*" files, any other ending would
    // show up as a game.
    return autoPath.substr(0, autoPath.size() - kSuffix.size()) +
           (disc >= 0 ? ".nano-disc" + std::to_string(disc + 1) : std::string(".nano-prev")) + kSuffix;
}

int stateDiscOf(const Recorded& recorded, int ldciIndex, long long ldciTime) {
    // No recorded state disc (an entry from before it was kept, or a state seen with none recorded): not
    // known. Never guessed from the state's age against the disc index file's (see the header).
    if (recorded.stateDisc < 0) return -1;
    if (ldciIndex >= 0 && recorded.ldciTime > 0 && ldciTime > recorded.ldciTime) return ldciIndex;
    return recorded.stateDisc;
}

static long long fileTime(const std::string& path) {   // in seconds; -1: not there
    struct stat st;
    return stat(path.c_str(), &st) == 0 ? (long long)st.st_mtime : -1;
}

// RetroArch writes its disc index file and the auto state as it closes, in either order, within these seconds.
constexpr long long kSameClose = 10;

int stateDiscNow(const std::string& recordFile, LdciWrite* w) {
    const int idx = w->ldciIndex = readLdci(w->path, &w->ldciTime);
    const Recorded playlist = readRecordEntry(recordFile, w->m3u);
    w->keepUnknown = w->sorted || playlist.wasSorted;
    if (!w->sorted) return stateDiscOf(playlist, idx, w->ldciTime);
    Recorded r = readRecordEntry(recordFile, w->statePath);
    w->savedDisc = r.stateDisc = r.disc;
    w->savedTime = r.stateTime;
    // No entry yet, and an older Nano's for the playlist: that Nano's last launch was on the disc its file still
    // names, or RetroArch wrote file and state at one close. Only for a state saved since that launch.
    const long long lt = playlist.ldciTime, saved = fileTime(w->statePath);
    if (r.disc < 0 && playlist.stateDisc >= 0 && lt > 0 && saved > w->lastLaunch) {
        if (w->ldciTime == lt && w->olderKnewState && idx == playlist.stateDisc) return idx;
        if (w->ldciTime > lt && saved <= w->ldciTime + kSameClose) return idx;
    }
    return r.ldci == recordKey(w->path) ? stateDiscOf(r, idx, w->ldciTime) : -1;
}

int settledStateDisc(const LdciWrite& w, int stateDisc, long long ldciTime) {
    if (!w.sorted) return stateDisc;
    const long long saved = fileTime(w.statePath);
    if (saved == w.savedTime) return w.savedDisc;
    return ldciTime > saved + kSameClose ? -1 : stateDisc;
}

// ---- The disc a state was really made on ----

namespace {

uint32_t le32(const unsigned char* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

long long nowMillis() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

}  // namespace

std::string stateContent(const std::string& file) {
    const unsigned char* d = (const unsigned char*)file.data();
    const size_t n = file.size();
    if (n < 20 || memcmp(d, "#RZIPv", 6) != 0 || d[6] != 1 || d[7] != '#')
        return file.substr(0, kStateScanBytes);   // not RZIP: the file as it is
    std::string out;
    const long long deadline = nowMillis() + kStateScanMillis;
    size_t pos = 20;
    unsigned char buf[32768];
    while (pos + 4 <= n && out.size() < kStateScanBytes && nowMillis() < deadline) {
        const size_t clen = le32(d + pos);
        pos += 4;
        if (clen == 0) break;
        const size_t avail = std::min(clen, n - pos);   // a cut last chunk: what there is
        z_stream zs;
        memset(&zs, 0, sizeof(zs));
        if (inflateInit(&zs) != Z_OK) break;
        zs.next_in = const_cast<unsigned char*>(d + pos);
        zs.avail_in = (uInt)avail;
        int rc;
        do {
            zs.next_out = buf;
            zs.avail_out = sizeof(buf);
            rc = inflate(&zs, Z_NO_FLUSH);
            const size_t got = sizeof(buf) - zs.avail_out;
            out.append((const char*)buf, std::min(got, kStateScanBytes - out.size()));
        } while (rc == Z_OK && out.size() < kStateScanBytes);
        inflateEnd(&zs);
        if (rc != Z_STREAM_END || avail < clen) break;   // corrupt, cut or enough: what was inflated stands
        pos += avail;
    }
    return out;
}

int stateContentDisc(const std::string& content, const std::vector<Disc>& discs) {
    std::map<std::string, int> byName;   // a disc's file name -> its index, -2 when two share it
    for (size_t i = 0; i < discs.size(); i++) {
        const std::string name = lower(baseName(discs[i].path));
        if (name.empty()) continue;
        auto it = byName.find(name);
        if (it == byName.end()) byName[name] = (int)i;
        else it->second = -2;
    }
    // Only a run as long as some disc's name is looked up: most runs of binary data are not.
    std::vector<bool> nameLen(4097, false);
    for (const auto& kv : byName) if (kv.first.size() < nameLen.size()) nameLen[kv.first.size()] = true;
    int found = -1;
    const size_t n = content.size();
    size_t i = 0;
    while (i < n) {
        const unsigned char c = (unsigned char)content[i];
        if (c < 0x20 || c == 0x7f) { i++; continue; }
        // A run of text bytes (UTF-8 names included) ends at a control byte such as the string's NUL.
        size_t j = i, slash = std::string::npos;
        while (j < n) {
            const unsigned char x = (unsigned char)content[j];
            if (x < 0x20 || x == 0x7f) break;
            if (x == '/') slash = j;
            j++;
        }
        if (slash != std::string::npos && j - slash - 1 < nameLen.size() && nameLen[j - slash - 1]) {
            const auto it = byName.find(lower(content.substr(slash + 1, j - slash - 1)));
            if (it != byName.end()) {
                if (it->second < 0) return -1;   // two discs of one name: cannot tell
                if (found >= 0 && found != it->second) return -1;   // two discs named: cannot tell
                found = it->second;
            }
        }
        i = j;
    }
    return found;
}

int stateFileDisc(const std::string& path, const std::vector<Disc>& discs) {
    if (path.empty() || discs.empty()) return -1;
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        close(fd);
        return -1;
    }
    std::string bytes;
    char buf[32768];
    ssize_t r;
    while (bytes.size() < kStateScanBytes && (r = read(fd, buf, std::min(sizeof(buf), kStateScanBytes - bytes.size()))) > 0)
        bytes.append(buf, (size_t)r);
    close(fd);
    return stateContentDisc(stateContent(bytes), discs);
}

StateStep planState(bool autoExists, int stateDisc, int chosen, bool chosenStashed) {
    if (!autoExists) return chosenStashed ? StateStep::RestoreOwn : StateStep::None;
    if (stateDisc >= 0 && stateDisc == chosen) return StateStep::Resume;
    return chosenStashed ? StateStep::StashThenRestore : StateStep::StashThenFresh;
}

static bool fileExists(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

// Renames from -> to, and the thumbnail beside it when there is one. The state first: a failure
// leaves the thumbnail alone. With none to move, a thumbnail left at the new place goes: it showed the
// state that was replaced there.
static bool moveState(const std::string& from, const std::string& to) {
    if (rename(from.c_str(), to.c_str()) != 0) return false;
    const std::string png = from + ".png", toPng = to + ".png";
    if (!fileExists(png) || rename(png.c_str(), toPng.c_str()) != 0) unlink(toPng.c_str());
    return true;
}

// A free unknown place for a state that has to leave its place: "<name>.nano-prev<N>.state.auto", N 2..99
// (".auto" last, as stashPath's); "" when none is free. Never put back, like ".nano-prev".
static std::string freePrevPath(const std::string& autoPath) {
    static const std::string kSuffix = ".state.auto";
    const std::string prev = stashPath(autoPath, -1);
    if (prev.empty()) return std::string();
    const std::string base = prev.substr(0, prev.size() - kSuffix.size());
    for (int n = 2; n < 100; n++) {
        const std::string p = base + std::to_string(n) + kSuffix;
        if (!fileExists(p)) return p;
    }
    return std::string();
}

StateSwap swapState(const std::string& autoPath, int stateDisc, int chosen, const std::vector<Disc>* discs,
                    bool keepUnknown) {
    StateSwap r;
    const std::string own = stashPath(autoPath, chosen);
    if (autoPath.empty() || own.empty() || chosen < 0) return r;
    // What the states really hold, where that can be read: it replaces what the record said.
    if (discs && fileExists(autoPath)) {
        r.realDisc = stateFileDisc(autoPath, *discs);
        if (r.realDisc >= 0) stateDisc = r.realDisc;
    }
    // The put aside state of the chosen disc must hold that disc: one that verifiably holds another (a
    // state wrongly named before) is kept under the disc it holds, or as the unknown one when that
    // place is taken, and the chosen disc starts fresh. Never onto a place that is in use, and never onto
    // the place the current state is about to be put aside to: when no such place is free, the state stays
    // where it is (not restored), so nothing is overwritten.
    bool ownUsable = fileExists(own);
    if (discs && ownUsable) {
        const int held = stateFileDisc(own, *discs);
        if (held >= 0 && held != chosen) {
            ownUsable = false;
            const bool autoStashes = fileExists(autoPath) && stateDisc != chosen;
            const std::string autoDest = autoStashes ? stashPath(autoPath, stateDisc) : std::string();
            const std::string right = stashPath(autoPath, held);
            const std::string prev = stashPath(autoPath, -1);
            const bool rightFree = !right.empty() && !fileExists(right) && right != autoDest;
            const bool prevFree = !prev.empty() && !fileExists(prev) && prev != autoDest;
            if (rightFree || prevFree) {
                if (!moveState(own, rightFree ? right : prev)) {
                    // review50: the step is still said, so a resume point of another disc that is left in
                    // place counts as not set aside (the caller then never launches over it).
                    r.step = planState(fileExists(autoPath), stateDisc, chosen, false);
                    r.ok = false;
                    return r;
                }
                r.relabelledTo = rightFree ? held : -1;
            }
        }
    }
    r.stateUsed = stateDisc;
    r.step = planState(fileExists(autoPath), stateDisc, chosen, ownUsable);
    if (r.step == StateStep::StashThenFresh || r.step == StateStep::StashThenRestore) {
        const std::string dest = keepUnknown && stateDisc < 0 ? freePrevPath(autoPath)
                                                              : stashPath(autoPath, stateDisc);   // -1: the unknown one
        if (dest.empty()) { errno = EEXIST; r.ok = false; return r; }
        // review50: the place may hold a state that verifiably holds another disc (one relabelled to the
        // unknown place by an earlier pick, or one wrongly named): the rename would replace it, losing a
        // real resume point. It is moved out of the way first, to the place of the disc it holds or else
        // to a free numbered unknown place; only a state of the same disc, or one that names nothing, is
        // replaced (an older one for the same disc, as before).
        if (discs && fileExists(dest)) {
            const int there = stateFileDisc(dest, *discs);
            if (there >= 0 && there != stateDisc) {
                std::string to = stashPath(autoPath, there);
                if (to == dest || fileExists(to)) to = freePrevPath(autoPath);
                if (to.empty()) { errno = EEXIST; r.ok = false; return r; }
                if (!moveState(dest, to)) { r.ok = false; return r; }
                // It held the chosen disc and went to that disc's free place: it is the chosen disc's state
                // now, and is put back below (the disc resumes), as a stash of that disc would be.
                if (to == own) r.step = StateStep::StashThenRestore;
            }
        }
        if (!moveState(autoPath, dest)) { r.ok = false; return r; }
        r.stashedAs = stateDisc >= 0 ? stateDisc : -1;
    }
    if (r.step == StateStep::RestoreOwn || r.step == StateStep::StashThenRestore) {
        if (!moveState(own, autoPath)) r.ok = false;
        else r.restored = true;
    }
    return r;
}

std::string ldciPath(const std::string& folder, const std::string& contentPath) {
    const std::string name = stem(contentPath);
    if (folder.empty() || name.empty()) return std::string();
    return folder + "/" + name + ".ldci";
}

std::string ldciText(int index, const std::string& imagePath) {
    return "{\n  \"image_index\": " + std::to_string(index < 0 ? 0 : index) + ",\n  \"image_path\": " +
           njson::serialize(njson::Value::makeString(imagePath), false) + "\n}\n";
}

std::string ldciImagePath(const std::string& ldciText, const std::vector<Disc>& discs, int index) {
    if (index < 0 || index >= (int)discs.size()) return std::string();
    const Disc& want = discs[index];
    njson::Value v;
    if (want.line.empty() || want.line[0] == '/' || !njson::parse(ldciText, &v) || !v.isObject()) return want.corePath;
    std::string seen = v.getString("image_path");
    if (seen.empty()) return want.corePath;
    std::replace(seen.begin(), seen.end(), '\\', '/');   // as the playlist's lines; an older Nano wrote it
    for (const Disc& d : discs) {
        if (d.line.empty() || d.line[0] == '/') continue;
        const std::string tail = "/" + d.line;
        if (seen == d.corePath) return want.corePath;
        // The same file under another name of its storage only: a disc index file that came along when the
        // game was moved (internal storage to a card) names the old place, and a core that is given a path
        // that is not its disc's starts on disc 1.
        if (seen.size() > tail.size() && seen.compare(seen.size() - tail.size(), tail.size(), tail) == 0 &&
            recordKey(seen) == recordKey(d.corePath))
            return seen.substr(0, seen.size() - tail.size()) + "/" + want.line;
    }
    return want.corePath;
}

int ldciIndex(const std::string& text) {
    njson::Value v;
    if (!njson::parse(text, &v) || !v.isObject()) return -1;
    const njson::Value* i = v.find("image_index");
    if (!i || !i->isNumber()) return -1;
    const int n = i->asInt(-1);
    return n < 0 ? -1 : n;
}

int readLdci(const std::string& path, long long* time) {
    if (time) *time = -1;
    std::string text;
    if (path.empty() || !readSmall(path, kMaxSmallFile, &text)) return -1;
    struct stat st;
    if (time && stat(path.c_str(), &st) == 0) *time = (long long)st.st_mtime;
    return ldciIndex(text);
}

// ---- Nano's own record ----

// A card as apps see it, and as root reaches it.
constexpr char kCards[] = "/storage/", kRawCards[] = "/mnt/media_rw/";

std::string recordKey(const std::string& m3uPath) {
    std::string p = m3uPath;
    if (startsWith(p, "/sdcard/")) p = "/data/media/0/" + p.substr(8);
    else if (startsWith(p, "/storage/emulated/0/")) p = "/data/media/0/" + p.substr(20);
    else if (startsWith(p, kRawCards)) p = kCards + p.substr(sizeof(kRawCards) - 1);
    return folded(p);
}

Recorded recordedEntry(const std::string& recordText, const std::string& m3uPath) {
    Recorded out;
    njson::Value root;
    if (recordText.empty() || !njson::parse(recordText, &root)) return out;
    const njson::Value* discs = root.find("discs");
    if (!discs || !discs->isArray()) return out;
    const std::string key = recordKey(m3uPath);
    for (const auto& e : discs->arr) {
        if (!e.isObject() || e.getString("m3u") != key) continue;
        const int n = e.getInt("disc", -1);
        if (n < 0) return out;
        out.disc = n;
        const njson::Value* t = e.find("time");
        if (t && t->isNumber() && t->num > 0 && t->num < 1e15) out.time = (long long)t->num;
        out.stateDisc = e.getInt("sd", -1);
        out.wasSorted = e.getInt("so", 0) == 1;
        const njson::Value* lt = e.find("lt");
        if (lt && lt->isNumber() && lt->num > 0 && lt->num < 1e15) out.ldciTime = (long long)lt->num;
        const njson::Value* st = e.find("st");
        if (st && st->isNumber() && st->num > 0 && st->num < 1e15) out.stateTime = (long long)st->num;
        out.ldci = e.getString("lp");
        return out;
    }
    return out;
}

int recordedDisc(const std::string& recordText, const std::string& m3uPath) {
    return recordedEntry(recordText, m3uPath).disc;
}

// A sorted state's entry (see Recorded).
static njson::Value stateEntry(const std::string& key, int disc, long long time, const std::string& ldci,
                               long long ldciTime) {
    njson::Value s = njson::Value::makeObject();
    s.set("m3u") = njson::Value::makeString(key);
    s.set("disc") = njson::Value::makeNumber(disc);
    if (ldciTime > 0) s.set("lt") = njson::Value::makeNumber((double)ldciTime);
    if (time > 0) s.set("st") = njson::Value::makeNumber((double)time);
    s.set("lp") = njson::Value::makeString(ldci);
    return s;
}

std::string withDisc(const std::string& recordText, const std::string& m3uPath, int index, long long time,
                     int stateDisc, long long ldciTime, const LdciWrite* w) {
    njson::Value root;
    if (recordText.empty() || !njson::parse(recordText, &root) || !root.isObject()) root = njson::Value::makeObject();
    njson::Value& discs = root.set("discs");
    if (!discs.isArray()) discs = njson::Value::makeArray();
    const std::string key = recordKey(m3uPath);
    std::vector<njson::Value> kept;
    int sd = stateDisc;
    long long lt = ldciTime;
    bool unknown = w && (w->sorted || w->keepUnknown);
    for (auto& e : discs.arr)   // what the entry has now, for what is to be kept
        if (e.isObject() && e.getString("m3u") == key) {
            if (sd == (int)kKeep) sd = e.getInt("sd", -1);
            const njson::Value* o = e.find("lt");
            if (lt == kKeep) lt = o && o->isNumber() ? (long long)o->num : 0;
            if (!w) unknown = e.getInt("so", 0) == 1;
        }
    if (sd == (int)kKeep) sd = -1;
    if (lt == kKeep) lt = 0;
    const std::string state = w ? recordKey(w->statePath) : std::string(), ldci = w ? recordKey(w->path) : std::string();
    for (auto& e : discs.arr) {
        if (!e.isObject() || e.getString("m3u").empty() || e.getString("m3u") == key) continue;
        if (w && e.getString("m3u") == state) continue;   // made anew below
        if (w && !ldci.empty() && e.getString("lp") == ldci) {
            // Another state's (another core's): the disc index file just written says nothing about it from now
            // on, so its entry keeps what that file said of it before.
            const std::string other = e.getString("m3u");
            Recorded r = recordedEntry(recordText, other);
            LdciWrite o;
            o.sorted = true;
            o.statePath = startsWith(other, kCards) && startsWith(w->statePath, kRawCards)
                                  ? kRawCards + other.substr(sizeof(kCards) - 1) : other;   // recordKey's, undone
            o.savedDisc = r.stateDisc = r.disc;
            o.savedTime = r.stateTime;
            const int on = w->ldciTime > 0
                    ? settledStateDisc(o, stateDiscOf(r, w->ldciIndex, w->ldciTime), w->ldciTime) : -1;
            if (on < 0) continue;
            e = stateEntry(other, on, fileTime(o.statePath), "", 0);
        }
        kept.push_back(std::move(e));
    }
    if (w && w->sorted) {
        if (sd >= 0 && !state.empty()) kept.push_back(stateEntry(state, sd, fileTime(w->statePath), ldci, lt));
        sd = -1;
        lt = 0;
    }
    njson::Value e = njson::Value::makeObject();
    e.set("m3u") = njson::Value::makeString(key);
    e.set("disc") = njson::Value::makeNumber(index < 0 ? 0 : index);
    if (time > 0) e.set("time") = njson::Value::makeNumber((double)time);
    if (sd >= 0) e.set("sd") = njson::Value::makeNumber(sd);
    if (lt > 0) e.set("lt") = njson::Value::makeNumber((double)lt);
    if (unknown && sd < 0) e.set("so") = njson::Value::makeNumber(1);
    kept.push_back(std::move(e));
    if (kept.size() > kMaxRecords) kept.erase(kept.begin(), kept.begin() + (kept.size() - kMaxRecords));
    discs.arr = std::move(kept);
    return njson::serialize(root, true);
}

Recorded readRecordEntry(const std::string& recordFile, const std::string& m3uPath) {
    std::string text;
    if (!readSmall(recordFile, kMaxSmallFile, &text)) return Recorded();
    return recordedEntry(text, m3uPath);
}

int readRecord(const std::string& recordFile, const std::string& m3uPath) {
    return readRecordEntry(recordFile, m3uPath).disc;
}

bool writeRecord(const std::string& recordFile, const std::string& m3uPath, int index, long long time,
                 int stateDisc, long long ldciTime, LdciWrite* w) {
    std::string text;
    readSmall(recordFile, kMaxSmallFile, &text);   // none yet, or unreadable: a new record
    if (w && !w->written.empty() && text == w->written) text = w->record;
    else if (w) w->record = text;
    const std::string next = withDisc(text, m3uPath, index, time < 0 ? (long long)::time(nullptr) : time, stateDisc,
                                   ldciTime, w);
    if (w) w->written = next;
    return android::atomicfile::writeFile(recordFile, next, 0600);
}

int preselect(int ldci, long long ldciTime, const Recorded& recorded, size_t discs) {
    const bool haveLdci = ldci >= 0 && (size_t)ldci < discs;
    const bool haveRecord = recorded.disc >= 0 && (size_t)recorded.disc < discs;
    if (haveLdci && (!haveRecord || ldciTime >= recorded.time)) return ldci;
    if (haveRecord) return recorded.disc;
    return 0;
}

}  // namespace nanodiscs
}  // namespace android
