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
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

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

std::vector<Disc> parsePlaylist(const std::string& text, const std::string& m3uPath) {
    std::vector<Disc> out;
    const std::string folder = folderOf(m3uPath);
    size_t p = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;   // a UTF-8 byte order mark (Notepad)
    while (p < text.size() && out.size() < kMaxDiscs) {
        size_t q = text.find('\n', p);
        if (q == std::string::npos) q = text.size();
        const std::string line = trim(text.substr(p, q - p));
        p = q + 1;
        if (line.empty() || line[0] == '#') continue;
        Disc d;
        d.line = line;
        d.corePath = line[0] == '/' ? line : folder + "/" + line;
        std::string rel = line;
        for (char& c : rel) if (c == '\\') c = '/';   // a playlist made on Windows
        d.path = folded(rel[0] == '/' ? rel : folder + "/" + rel);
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

std::string saveFolder(const SaveDir& in, const std::string& contentPath) {
    auto trimSlash = [](std::string d) {
        while (d.size() > 1 && d.back() == '/') d.pop_back();
        return d;
    };
    const std::string contentFolder = folderOf(contentPath);
    std::string dir = in.savefileDirectory == "default" ? in.defaultDir : in.savefileDirectory;
    // Saving in the content's folder overrides the other save folder settings, sorting included.
    if (dir.empty() || in.inContentDir) return trimSlash(contentFolder);
    if (dir[0] != '/') return std::string();   // ":/saves", "~/...": relative to RetroArch itself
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
    const std::string seen = v.getString("image_path");
    if (seen.empty()) return want.corePath;
    for (const Disc& d : discs) {
        if (d.line.empty() || d.line[0] == '/') continue;
        const std::string tail = "/" + d.line;
        if (seen == d.corePath) return want.corePath;
        if (seen.size() > tail.size() && seen.compare(seen.size() - tail.size(), tail.size(), tail) == 0)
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

std::string recordKey(const std::string& m3uPath) {
    std::string p = m3uPath;
    if (startsWith(p, "/sdcard/")) p = "/data/media/0/" + p.substr(8);
    else if (startsWith(p, "/storage/emulated/0/")) p = "/data/media/0/" + p.substr(20);
    else if (startsWith(p, "/mnt/media_rw/")) p = "/storage/" + p.substr(14);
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
        return out;
    }
    return out;
}

int recordedDisc(const std::string& recordText, const std::string& m3uPath) {
    return recordedEntry(recordText, m3uPath).disc;
}

std::string withDisc(const std::string& recordText, const std::string& m3uPath, int index, long long time) {
    njson::Value root;
    if (recordText.empty() || !njson::parse(recordText, &root) || !root.isObject()) root = njson::Value::makeObject();
    njson::Value& discs = root.set("discs");
    if (!discs.isArray()) discs = njson::Value::makeArray();
    const std::string key = recordKey(m3uPath);
    std::vector<njson::Value> kept;
    for (auto& e : discs.arr)
        if (e.isObject() && !e.getString("m3u").empty() && e.getString("m3u") != key) kept.push_back(std::move(e));
    njson::Value e = njson::Value::makeObject();
    e.set("m3u") = njson::Value::makeString(key);
    e.set("disc") = njson::Value::makeNumber(index < 0 ? 0 : index);
    if (time > 0) e.set("time") = njson::Value::makeNumber((double)time);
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

bool writeRecord(const std::string& recordFile, const std::string& m3uPath, int index, long long time) {
    std::string text;
    readSmall(recordFile, kMaxSmallFile, &text);   // none yet, or unreadable: a new record
    const std::string next = withDisc(text, m3uPath, index, time < 0 ? (long long)::time(nullptr) : time);
    const std::string tmp = recordFile + ".tmp";
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    const bool ok = write(fd, next.data(), next.size()) == (ssize_t)next.size() && fsync(fd) == 0;
    close(fd);
    if (!ok || rename(tmp.c_str(), recordFile.c_str()) != 0) {
        unlink(tmp.c_str());
        return false;
    }
    return true;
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
