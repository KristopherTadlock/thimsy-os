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

#define LOG_TAG "ThimsyPackIns"

#include "PackInsFiles.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <utility>
#include <vector>

#include <log/log.h>

#include "NanoAtomicFile.h"
#include "NanoJson.h"
#include "NanoProvisionFile.h"
#include "NanoScummvmList.h"

namespace nanolinux {
namespace packins {

namespace {

namespace njson = android::njson;
using nanoseam::packins::Row;
using nanoseam::packins::Work;

const char kGamesMark[] = "@GAMES@/";   // nano-index.json's name for the drive (scripts/bundled_roms.py)
constexpr size_t kPiece = 256 * 1024;
constexpr size_t kSyncEvery = (size_t)4 << 20;   // so a stop never waits for much
constexpr off_t kMaxText = (off_t)16 << 20;

bool stopping(const Options& o) { return o.stop && o.stop(); }

bool there(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0;
}

bool isDir(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::string parentOf(const std::string& path) { return path.substr(0, path.find_last_of('/')); }
std::string nameOf(const std::string& path) { return path.substr(path.find_last_of('/') + 1); }

// name without its last extension; the drive's names compare without case (exFAT).
std::string stemOf(const std::string& name) {
    const size_t dot = name.find_last_of('.');
    return dot == std::string::npos || dot == 0 ? name : name.substr(0, dot);
}
bool sameName(const std::string& a, const std::string& b) { return strcasecmp(a.c_str(), b.c_str()) == 0; }
bool startsWith(const std::string& s, const std::string& head) {
    return s.size() >= head.size() && strncasecmp(s.c_str(), head.c_str(), head.size()) == 0;
}

std::vector<std::string> namesIn(const std::string& dir) {
    std::vector<std::string> out;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) {
            const std::string name = e->d_name;
            if (name != "." && name != "..") out.push_back(name);
        }
        closedir(d);
    }
    std::sort(out.begin(), out.end());
    return out;
}

// The plain files under root/rel (rel itself when it is one), as paths below root.
void filesUnder(const std::string& root, const std::string& rel, std::vector<std::string>* out) {
    struct stat st;
    if (lstat((root + "/" + rel).c_str(), &st) != 0) return;
    if (S_ISREG(st.st_mode)) out->push_back(rel);
    if (!S_ISDIR(st.st_mode)) return;
    for (const std::string& name : namesIn(root + "/" + rel)) filesUnder(root, rel + "/" + name, out);
}

// 1 read, 0 not there, -1 there and not readable (or no file, or far too large).
int readText(const std::string& path, std::string* out) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    struct stat st;
    out->clear();
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size <= kMaxText;
    char buf[16384];
    while (ok) {
        const ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        ok = n >= 0;
        if (n <= 0) break;
        out->append(buf, (size_t)n);
    }
    close(fd);
    return ok ? 1 : -1;
}

struct Game {
    std::string file;     // under ROMs/, as "gb/Big2Small.gb"
    Row row;              // its details, box and fan as the drive would name them
    std::string listed;   // the row's file when that is not under ROMs/ (a ScummVM game); "" else
};

std::string text(const njson::Value& item, const char* key) { return item.getString(key); }

std::vector<Game> gamesOf(const Options& o) {
    std::vector<Game> games;
    std::string json;
    njson::Value doc;
    if (readText(o.source + "/nano-index.json", &json) != 1 || !njson::parse(json, &doc)) return games;
    const njson::Value* items = doc.find("items");
    if (!items || !items->isArray()) return games;
    const std::string mark = kGamesMark, roms = mark + "ROMs/";
    auto onDrive = [&](const std::string& p) {
        return p.compare(0, mark.size(), mark) == 0 ? o.drive + "/" + p.substr(mark.size()) : std::string();
    };
    std::vector<std::string> others;
    for (const njson::Value& item : items->arr) {
        const std::string rom = text(item, "rom");
        if (rom.compare(0, roms.size(), roms) != 0) {
            others.push_back(rom);
            continue;
        }
        Game g;
        g.file = rom.substr(roms.size());
        if (g.file.find('/') == std::string::npos || g.file.find("..") != std::string::npos ||
            g.file.find('\n') != std::string::npos)
            continue;
        g.row.rom = onDrive(rom);
        g.row.title = text(item, "title");
        g.row.synopsis = text(item, "desc");
        g.row.genre = text(item, "genre");
        g.row.players = text(item, "players");
        g.row.releaseDate = text(item, "date");
        g.row.developer = text(item, "dev");
        g.row.publisher = text(item, "pub");
        g.row.box = onDrive(text(item, "box"));
        g.row.fan = onDrive(text(item, "fan"));
        games.push_back(g);
    }
    // The other name of a ScummVM game: Nano's own file for it, <...>/scummvm/<title>.scummvm.
    if (!o.scummvmList.empty())
        for (Game& g : games)
            for (const std::string& rom : others)
                if (startsWith(g.file, "scummvm/") && parentOf(rom) == o.scummvmList &&
                    sameName(stemOf(nameOf(rom)), g.row.title))
                    g.listed = rom;
    return games;
}

// The game's name in its system's folder: its own folder's when it has one, else its file's without the
// extension. Its files and pictures are that name, or that name, a dot and more.
struct Place {
    std::string system, name;
};
Place placeOf(const Game& g) {
    const size_t a = g.file.find('/'), b = g.file.find('/', a + 1);
    Place p;
    p.system = g.file.substr(0, a);
    p.name = b == std::string::npos ? stemOf(g.file.substr(a + 1)) : g.file.substr(a + 1, b - a - 1);
    return p;
}

// What of the game is under root, below ROMs/<system> and ES-DE/downloaded_media/<system>/<kind>.
std::vector<std::string> romFiles(const std::string& root, const Place& p) {
    std::vector<std::string> out;
    const std::string dir = "ROMs/" + p.system;
    for (const std::string& name : namesIn(root + "/" + dir))
        if (sameName(name, p.name) || startsWith(name, p.name + ".")) filesUnder(root, dir + "/" + name, &out);
    return out;
}
std::vector<std::string> mediaFiles(const std::string& root, const Place& p) {
    std::vector<std::string> out;
    const std::string media = "ES-DE/downloaded_media/" + p.system;
    for (const std::string& kind : namesIn(root + "/" + media))
        for (const std::string& name : namesIn(root + "/" + media + "/" + kind))
            if (sameName(name, p.name) || startsWith(name, p.name + "."))
                filesUnder(root, media + "/" + kind + "/" + name, &out);
    return out;
}

// Whether this system has the game to give. A system whose programs are on the games drive has the index alone:
// its games were in the image's bundle, which only a new drive is filled from (linux/docs/programs.md 2).
bool given(const Options& o, const Game& g) {
    struct stat st;
    return lstat((o.source + "/ROMs/" + g.file).c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

// The picture at path, or the same one with another extension (a scrape's), as the drive has it: "" for none.
std::string pictureAt(const std::string& path) {
    if (path.empty() || there(path)) return path;
    const std::string dir = parentOf(path), stem = stemOf(nameOf(path));
    for (const std::string& name : namesIn(dir))
        if (sameName(stemOf(name), stem) && !isDir(dir + "/" + name)) return dir + "/" + name;
    return std::string();
}

// ---- the record ----

using Record = std::map<std::string, std::string>;   // file -> state

std::string recordPath(const Options& o) { return o.drive + "/ES-DE/nano/pack-ins.txt"; }

bool readRecord(const Options& o, Record* out) {
    std::string all;
    const int got = readText(recordPath(o), &all);
    if (got < 0) {
        ALOGW("%s cannot be read: nothing is copied", recordPath(o).c_str());
        return false;
    }
    for (size_t at = 0; at < all.size();) {
        const size_t end = std::min(all.find('\n', at), all.size());
        const std::string line = all.substr(at, end - at);
        at = end + 1;
        const size_t sp = line.find(' ');
        const std::string state = line.substr(0, sp);
        if (sp != std::string::npos && (state == "new" || state == "list" || state == "art" || state == "ok"))
            (*out)[line.substr(sp + 1)] = state;
    }
    return true;
}

// The temporary files a cut or a stop left of an earlier writing of name (atomicfile::openTemp's names).
void dropLeftovers(const std::string& dir, const std::string& name) {
    const std::string head = "." + name + ".";
    for (const std::string& n : namesIn(dir))
        if (n.size() > head.size() + 4 && n.compare(0, head.size(), head) == 0 &&
            n.compare(n.size() - 4, 4, ".tmp") == 0)
            unlink((dir + "/" + n).c_str());
}

bool writeRecord(const Options& o, const Record& record) {
    std::string all = "# The pack-in games this library has met (Thimsy). One marked ok is never copied here again.\n";
    for (const auto& r : record) all += r.second + " " + r.first + "\n";
    if (o.before) o.before("record", recordPath(o));
    const std::string dir = parentOf(recordPath(o));
    dropLeftovers(dir, nameOf(recordPath(o)));
    if ((mkdir(dir.c_str(), 0775) != 0 && errno != EEXIST) ||
        !android::atomicfile::writeFile(recordPath(o), all, 0644, android::atomicfile::Sync::Folder)) {
        ALOGW("%s cannot be written: %s", recordPath(o).c_str(), strerror(errno));
        return false;
    }
    return true;
}

// ---- copying ----

enum class Copied { Yes, Stopped, Failed };

bool makeParents(const std::string& drive, const std::string& rel) {
    for (size_t at = rel.find('/'); at != std::string::npos; at = rel.find('/', at + 1))
        if (mkdir((drive + "/" + rel.substr(0, at)).c_str(), 0775) != 0 && errno != EEXIST) return false;
    return true;
}

Copied copyOne(const Options& o, const std::string& rel) {
    const std::string to = o.drive + "/" + rel;
    if (there(to)) return Copied::Yes;
    auto failed = [&](const char* what) {
        ALOGW("%s: %s: %s", to.c_str(), what, strerror(errno));
        return Copied::Failed;
    };
    if (!makeParents(o.drive, rel)) return failed("its folder cannot be made");
    const int in = open((o.source + "/" + rel).c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (in < 0) return failed("the image's copy cannot be read");
    std::string tmp;
    if (o.before) o.before("copy", to);
    const int out = android::atomicfile::openTemp(to, &tmp);
    if (out < 0) {
        const Copied c = failed("cannot be made");
        close(in);
        return c;
    }
    std::string buf(kPiece, '\0');
    size_t unsynced = 0;
    int err = 0;
    bool stopped = false;
    while (err == 0) {
        if ((stopped = stopping(o))) break;
        const ssize_t got = read(in, &buf[0], buf.size());
        if (got == 0) break;
        if (got < 0) {
            if (errno != EINTR) err = errno;
            continue;
        }
        for (ssize_t off = 0; err == 0 && off < got;) {
            const ssize_t n = write(out, buf.data() + off, (size_t)(got - off));
            if (n > 0) off += n;
            else if (n == 0) err = EIO;
            else if (errno != EINTR) err = errno;
        }
        unsynced += (size_t)got;
        if (err == 0 && unsynced >= kSyncEvery) {
            unsynced = 0;
            if (fdatasync(out) != 0) err = errno;
        }
    }
    close(in);
    (void)fchmod(out, 0644);   // refused on exFAT, which has no modes
    if (err == 0 && !stopped && fsync(out) != 0) err = errno;
    if (close(out) != 0 && err == 0) err = errno;
    if (err == 0 && !stopped) {
        if (o.before) o.before("rename", to);
        if (there(to)) stopped = true;   // someone else's now, and never written over
        else if (rename(tmp.c_str(), to.c_str()) != 0) err = errno;
    }
    if (err == 0 && !stopped) return Copied::Yes;
    unlink(tmp.c_str());
    if (stopped) return Copied::Stopped;
    errno = err;
    return failed("not copied");
}

uint64_t sizeOf(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 ? (uint64_t)st.st_size : 0;
}

uint64_t roomOn(const Options& o) {
    if (o.room) return o.room(o.drive);
    struct statvfs st;
    return statvfs(o.drive.c_str(), &st) == 0 ? (uint64_t)st.f_bavail * st.f_frsize : 0;
}

// What the drive lacks of the game, in the order it is copied: its own file last. `all`: its files too, not
// only pictures. A picture the drive has under another extension is the player's, and stays the only one.
std::vector<std::string> missing(const Options& o, const Game& g, bool all) {
    const Place p = placeOf(g);
    std::vector<std::string> out;
    for (const std::string& rel : mediaFiles(o.source, p))
        if (pictureAt(o.drive + "/" + rel).empty()) out.push_back(rel);
    if (!all) return out;
    const std::string own = "ROMs/" + g.file;
    for (const std::string& rel : romFiles(o.source, p))
        if (rel != own && !there(o.drive + "/" + rel)) out.push_back(rel);
    if (!there(o.drive + "/" + own)) out.push_back(own);
    return out;
}

}  // namespace

Work bringGames(const Options& o) {
    Work work;
    const std::vector<Game> games = gamesOf(o);
    if (games.empty() || o.drive.empty() || !isDir(o.drive + "/ES-DE")) return work;
    Record record;
    if (!readRecord(o, &record)) return work;
    const Record had = record;

    // What a cut left of a copy under way, before the room is asked for: it may be what fills the drive.
    for (const Game& g : games) {
        const auto r = had.find(g.file);
        if (r == had.end() || r->second == "ok") continue;
        const Place p = placeOf(g);
        for (const auto& files : {mediaFiles(o.source, p), romFiles(o.source, p)})
            for (const std::string& rel : files) dropLeftovers(o.drive + "/" + parentOf(rel), nameOf(rel));
    }

    // What each game that is not done is to this library.
    std::map<std::string, std::vector<std::string>> copies;   // file -> what is missing
    uint64_t room = roomOn(o), noRoomFor = 0;
    auto fits = [&](const Game& g, bool all) {
        std::vector<std::string> files = missing(o, g, all);
        uint64_t size = 0;
        for (const std::string& rel : files) size += sizeOf(o.source + "/" + rel);
        if (size != 0 && size + o.reserve > room) return false;
        room -= size;
        copies[g.file] = std::move(files);
        return true;
    };
    for (const Game& g : games) {
        const auto r = record.find(g.file);
        const std::string state = r == record.end() ? std::string() : r->second;
        if (state == "ok") continue;
        const bool have = given(o, g);
        if (state == "new") {
            if (have && !fits(g, true)) noRoomFor++;
        } else if (there(g.row.rom)) {
            if (have && !fits(g, false)) noRoomFor++;   // it is listed without its pictures, which come later
            if (state.empty()) record[g.file] = "list";
        } else if (!state.empty()) {   // "list" or "art": it was whole, so the player deleted it since
            record[g.file] = "ok";
        } else if (!romFiles(o.drive, placeOf(g)).empty() || !mediaFiles(o.drive, placeOf(g)).empty()) {
            record[g.file] = "ok";
            ALOGI("%s was here and was deleted: it stays away", g.file.c_str());
        } else if (!have) {
            continue;   // no line: a later system that has it finds it new
        } else if (fits(g, true)) {
            record[g.file] = "new";
        } else {
            noRoomFor++;
        }
    }
    if (noRoomFor != 0) ALOGW("no room on %s for %d pack-in games or their pictures", o.drive.c_str(), (int)noRoomFor);
    // Before the first file: a cut then finds "new" and goes on, instead of taking half a game for a deleted one.
    if (record != had && !writeRecord(o, record)) return work;

    bool stopped = false;
    for (const Game& g : games) {
        const auto files = copies.find(g.file);
        if (files == copies.end() || stopped) continue;
        const std::string state = record[g.file];
        bool playable = true, changed = files->second.empty();   // empty: the player gave it its last picture
        for (const std::string& rel : files->second) {
            const Copied c = copyOne(o, rel);
            changed = changed || c == Copied::Yes;
            stopped = c == Copied::Stopped;
            // Its own file comes last, and only after all the game needs. A picture may fail: it comes later.
            playable = !stopped && (c == Copied::Yes || rel.compare(0, 5, "ROMs/") != 0);
            if (!playable) break;
        }
        if (state == "new" ? !playable : state != "art" || !changed) continue;
        record[g.file] = "list";   // an "art" one again, for the pictures it has now
        if (state == "new") {
            work.rescan = true;
            ALOGI("%s: the drive never had it, and has it now", g.file.c_str());
        }
        if (!writeRecord(o, record)) break;
    }
    for (const Game& g : games) {
        const auto r = record.find(g.file);
        if (r == record.end() || r->second != "list") continue;
        Row row = g.row;
        row.box = pictureAt(row.box);
        row.fan = pictureAt(row.fan);
        if (!g.listed.empty()) row.rom = g.listed;
        work.rows.push_back(std::move(row));
    }
    return work;
}

void rowsListed(const Options& o) {
    Record record;
    if (!readRecord(o, &record)) return;
    std::map<std::string, Game> games;
    for (Game& g : gamesOf(o)) games.emplace(g.file, g);
    bool changed = false;
    for (auto& r : record) {
        if (r.second != "list") continue;
        const auto g = games.find(r.first);
        const bool owed = g != games.end() && there(g->second.row.rom) &&
                          (!given(o, g->second) || !missing(o, g->second, false).empty());
        r.second = owed ? "art" : "ok";   // no room for a picture, it failed, or none to give: tried again later
        changed = true;
    }
    if (changed) (void)writeRecord(o, record);
}

Work bring(const Options& o, const std::string& storeDir, const std::function<bool()>& scummvmRuns) {
    Work work;
    if (o.drive.empty()) return work;
    if (storeDir == o.drive + "/ES-DE") work = bringGames(o);
    if (!stopping(o) && !(scummvmRuns && scummvmRuns())) work.rescan = listSky(o) || work.rescan;
    return work;
}

// ---- ScummVM ----

namespace {

// Android's section, letter for letter but for the path (mods/46-scummvm-game.sh; linux/tests/test_packins.py
// compares them), and the version of the packaged ScummVM.
const char kSkyVersion[] = "2026.3.0";
const char* const kSky[][2] = {
    {"description", "Beneath a Steel Sky (CD/DOS/English)"},
    {"engineid", "sky"},
    {"gameid", "sky"},
    {"extra", "CD"},
    {"language", "en"},
    {"platform", "pc"},
};

// The value of `key` in `section`, both without case as ScummVM reads them; *found: the section is there.
std::string iniValue(const std::string& ini, const char* section, const char* key, bool* found) {
    bool in = false;
    std::string value;
    for (std::string line : android::nanoprovision::toLines(ini)) {
        line = android::nanoprovision::trim(line);
        if (line.compare(0, 3, "\xEF\xBB\xBF") == 0) line = line.substr(3);
        if (!line.empty() && line[0] == '[') {
            in = sameName(line.substr(0, line.find(']')), std::string("[") + section);
            *found = *found || in;
            continue;
        }
        const size_t eq = line.find('=');
        if (in && eq != std::string::npos && sameName(android::nanoprovision::trim(line.substr(0, eq)), key))
            value = android::nanoprovision::trim(line.substr(eq + 1));
    }
    return value;
}

std::string withoutSlash(std::string path) {
    while (path.size() > 1 && path.back() == '/') path.pop_back();
    return path;
}

bool skyFilesIn(const std::string& dir) { return there(dir + "/sky.dsk") && there(dir + "/sky.dnr"); }

}  // namespace

std::string skyFolder(const Options& o) { return o.drive + "/ROMs/scummvm/Beneath a Steel Sky"; }

bool listSky(const Options& o) {
    const std::string dir = skyFolder(o);
    if (o.scummvmIni.empty() || o.drive.empty() || !skyFilesIn(dir)) return false;
    std::string ini, mark;
    const int have = readText(o.scummvmIni, &ini);
    const int marked = readText(o.marker, &mark);
    if (have < 0 || marked < 0) return false;
    bool sky = false, own = false;
    const std::string path = withoutSlash(iniValue(ini, "sky", "path", &sky));
    (void)iniValue(ini, "scummvm", "", &own);
    mark = withoutSlash(mark.substr(0, mark.find('\n')));

    std::vector<njson::Value> rules;
    if (sky) {
        // Ours, at a drive that is gone: it follows. Any other is the player's.
        if (marked == 1 && path == mark && path != dir && !skyFilesIn(path))
            rules.push_back(android::nanoprovision::iniSetRule("sky", {{"path", dir}}));
    } else {
        bool listed = marked == 1 && have == 1;   // it was added once, and the player removed it
        for (const auto& g : android::nanoscummvm::parseGames(ini)) listed = listed || g.gameid == "sky";
        if (!listed) {
            // As ScummVM writes it itself. A file without its own section is not whole to Nano's list.
            if (!own) rules.push_back(android::nanoprovision::iniSetRule("scummvm", {{"versioninfo", kSkyVersion}}));
            std::vector<std::pair<std::string, std::string>> values;
            for (const auto& kv : kSky) values.emplace_back(kv[0], kv[1]);
            values.emplace_back("path", dir);
            rules.push_back(android::nanoprovision::iniSetRule("sky", values));
        }
    }
    if (rules.empty() && marked == 1) return false;
    if (!rules.empty()) {
        if (o.before) o.before("ini", o.scummvmIni);
        if (!android::nanoprovision::provisionFileLocked(o.lockPath, o.scummvmIni, rules)) {
            ALOGW("%s cannot be written: Beneath a Steel Sky is not in ScummVM's list", o.scummvmIni.c_str());
            return false;
        }
        ALOGI("Beneath a Steel Sky is in ScummVM's list, from %s", dir.c_str());
    }
    // After the ini: a cut in between finds the section there, and only the mark is missing. A section of the
    // player's own is marked too, with no path: it is never changed.
    if (o.before) o.before("marker", o.marker);
    (void)mkdir(parentOf(o.marker).c_str(), 0755);
    if (!android::atomicfile::writeFile(o.marker, (rules.empty() && path != dir ? std::string("-") : dir) + "\n", 0644,
                                        android::atomicfile::Sync::Folder))
        ALOGW("%s cannot be written: %s", o.marker.c_str(), strerror(errno));
    return !rules.empty();
}

}  // namespace packins
}  // namespace nanolinux
