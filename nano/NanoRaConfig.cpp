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

#include "NanoRaConfig.h"

#include "NanoJson.h"
#include "NanoOwnedFiles.h"
#include "NanoSharedFiles.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <time.h>

#include <algorithm>
#include <atomic>
#include <initializer_list>
#include <map>
#include <mutex>
#include <set>

namespace android {
namespace nanora {

namespace {
// The folders RetroArch keeps in its app folder (never copied into it: files written there by
// nano would not belong to RetroArch).
const char* const kRaAppParts[] = {"shaders", "overlays", "filters", "autoconfig"};
}  // namespace

std::string raPart(const std::string& loc, const char* part) {
    if (loc.empty()) return *part ? std::string(kRaPkgData) + "/" + part : std::string(kRaDefSd);
    return *part ? loc + "/" + part : loc;
}

std::string raCfgDir(const std::string& loc) { return loc.empty() ? std::string(kRaDefCfgDir) : loc; }

PathMap raDirKeys(const std::string& loc) {
    const std::string sd = raPart(loc, "");
    return {
        {"system_directory", sd + "/system"},          {"savefile_directory", sd + "/saves"},
        {"savestate_directory", sd + "/states"},       {"screenshot_directory", sd + "/screenshots"},
        {"recording_output_directory", sd + "/recordings"}, {"recording_config_directory", sd + "/records_config"},
        {"rgui_config_directory", sd + "/config"},     {"input_remapping_directory", sd + "/config/remaps"},
        {"cheat_database_path", sd + "/cheats"},       {"playlist_directory", sd + "/playlists"},
        {"thumbnails_directory", sd + "/thumbnails"},  {"core_assets_directory", sd + "/downloads"},
        {"log_dir", sd + "/logs"},                     {"cache_directory", sd + "/temp"},
        {"content_favorites_path", sd + "/playlists/builtin/content_favorites.lpl"},
        {"content_history_path", sd + "/playlists/builtin/content_history.lpl"},
        {"content_image_history_path", sd + "/playlists/builtin/content_image_history.lpl"},
        {"content_music_history_path", sd + "/playlists/builtin/content_music_history.lpl"},
        {"content_video_history_path", sd + "/playlists/builtin/content_video_history.lpl"},
        {"video_shader_dir", raPart("", "shaders")},  {"overlay_directory", raPart("", "overlays")},
        {"osk_overlay_directory", raPart("", "overlays") + "/keyboards"},
        {"audio_filter_dir", raPart("", "filters") + "/audio"},
        {"video_filter_dir", raPart("", "filters") + "/video"},
        {"joypad_autoconfig_dir", raPart("", "autoconfig")},
    };
}

PathMap raMoveKeys(const std::string& from, const std::string& to) {
    PathMap keys = raDirKeys(to);
    if (from.empty())
        for (auto& k : keys) if (k.first == "thumbnails_directory") k.second = kRaDefThumbs;
    return keys;
}

// For every path in a config or shader preset (an overlay or shader picked from the old folder).
PathMap raPrefixMap(const std::string& from, const std::string& to) {
    PathMap m;
    for (const char* part : kRaAppParts) {
        // The app folder's paths stay. An earlier version's T/shaders moves with T; back to the
        // defaults it lands in the RetroArch folder (RetroArch/shaders), not the app folder.
        if (from.empty()) break;
        m.push_back({raPart(from, part), to.empty() ? std::string(kRaDefSd) + "/" + part : raPart(to, part)});
    }
    if (from.empty()) m.push_back({kRaDefThumbs, kRaDefThumbs});   // stays on internal storage (retroarchMovePairs)
    m.push_back({raPart(from, ""), raPart(to, "")});
    std::sort(m.begin(), m.end(), [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });
    return m;
}

namespace {

// Bigger than any real config, preset or playlist by far; a file over it is not RetroArch's to rewrite.
constexpr off_t kRaMaxCfgBytes = 16 << 20;
// Deeper than any core/game/preset layout.
constexpr int kRaMaxTreeDepth = 16;

// The folder holding `path`, opened without following a link in its place; *name gets the file name.
int openParent(const std::string& path, std::string* name) {
    const size_t slash = path.find_last_of('/');
    if (slash == std::string::npos || slash + 1 == path.size()) {
        errno = EINVAL;
        return -1;
    }
    *name = path.substr(slash + 1);
    const std::string dir = slash == 0 ? std::string("/") : path.substr(0, slash);
    return open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
}

bool writeAll(int fd, const std::string& text) {
    for (size_t off = 0; off < text.size();) {
        const ssize_t n = write(fd, text.data() + off, text.size() - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        off += (size_t)n;
    }
    return true;
}

// The file `name` in dfd, whole: 0 or the errno. *st gets what was read.
int readAt(int dfd, const std::string& name, std::string* text, struct stat* st) {
    const int in = openat(dfd, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (in < 0) return errno;
    int err = 0;
    if (fstat(in, st) != 0) err = errno;
    else if (!S_ISREG(st->st_mode)) err = EINVAL;
    else if (st->st_size > kRaMaxCfgBytes) err = EFBIG;
    if (err) {
        close(in);
        return err;
    }
    text->clear();
    text->reserve((size_t)st->st_size);
    char buf[16384];
    for (;;) {
        const ssize_t n = read(in, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) err = errno;
        if (n <= 0) break;
        text->append(buf, (size_t)n);
        if ((off_t)text->size() > kRaMaxCfgBytes) { err = EFBIG; break; }   // grew while read
    }
    close(in);
    return err;
}

// openParent for a file or folder that is written, made or removed. Whoever can write RetroArch's config
// chooses the folders in it, and its folders may hold links: none of them leads into Nano's own places
// (NanoSharedFiles.h: Linux's settings store and /run; Android has none there). ELOOP then.
int openParentToWrite(const std::string& path, std::string* name) {
    const int dfd = openParent(path, name);
    if (dfd < 0) return -1;
    std::string real = nanoshared::realPathOf(dfd);
    if (real != "/") real += '/';
    if (!nanoshared::isPrivate(real + *name)) return dfd;
    close(dfd);
    errno = ELOOP;
    return -1;
}

// text put in the file's place, with the owner and mode of `old` (the file itself, or for a fresh one its
// folder): the old file stays until the new one is complete on disk.
// durable false: no fsync of the file (a batch of files is flushed once by the caller, as the multitap
// writer does); the rename still replaces the old text only with a complete new file.
// was: the text the new one was made from ("" for a fresh one). The file is read once more just before the
// rename, and one the app saved meanwhile stays as it is (ECANCELED): writing and flushing the new one takes
// a while on a card, and an app that was only half through saving when it was read is seen here too.
int putAt(int dfd, const std::string& name, const std::string& text, const struct stat& old, bool fresh, bool durable,
          const std::string& was) {
    const std::string tmp = name + ".nanotmp";
    unlinkat(dfd, tmp.c_str(), 0);
    const int fd = openat(dfd, tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return errno;
    bool ok = writeAll(fd, text);
    // Root's new file (umask 077) would lock RetroArch out of the config in its own folder: it would
    // start with its defaults and fail to save. Only what differs is set: on a card every file has
    // the same owner and mode, which cannot be changed.
    struct stat st;
    ok = ok && fstat(fd, &st) == 0;
    if (ok && (st.st_uid != old.st_uid || st.st_gid != old.st_gid) && fchown(fd, old.st_uid, old.st_gid) != 0) ok = false;
    if (ok && (st.st_mode & 0777) != (old.st_mode & 0777) && fchmod(fd, old.st_mode & 0777) != 0) ok = false;
    if (ok && durable && fsync(fd) != 0) ok = false;   // last: its owner and mode are on disk with it
    int err = ok ? 0 : (errno ? errno : EIO);
    if (close(fd) != 0 && !err) err = errno ? errno : EIO;
    struct stat now;
    std::string cur;
    if (!err && !fresh) {
        const int again = readAt(dfd, name, &cur, &now);
        if (again && again != ENOENT) err = again;   // a drive that fails is not a file saved meanwhile
        else if (again || cur != was) err = ECANCELED;
    }
    if (!err && fresh && fstatat(dfd, name.c_str(), &now, AT_SYMLINK_NOFOLLOW) == 0) err = EEXIST;   // made meanwhile
    if (!err && renameat(dfd, tmp.c_str(), dfd, name.c_str()) != 0) err = errno;
    if (err) unlinkat(dfd, tmp.c_str(), 0);
    return err;
}

// Root runs this in folders RetroArch (and the cores it downloads) can write: nothing in dfd is
// followed through a link and a FIFO cannot stall it. A missing file is made (`create`) with the
// folder's owner.
int editAt(int dfd, const std::string& name, const std::function<bool(std::string*)>& edit, bool create) {
    std::string text;
    struct stat old;
    const int err = readAt(dfd, name, &text, &old);
    const bool fresh = err == ENOENT && create;
    if (fresh) {
        if (fstat(dfd, &old) != 0) return errno;
        old.st_mode = S_IFREG | 0660;
        text.clear();
    } else if (err) {
        return err;
    }
    const std::string was = text;
    if (!edit(&text) && !fresh) return 0;
    return putAt(dfd, name, text, old, fresh, true, was);
}

// Android's other spellings of a storage folder, as the /storage path apps use.
std::string storageSpelling(const std::string& p) {
    static const char* const kPrimary[] = {"/sdcard", "/storage/self/primary", "/data/media/0", "/mnt/sdcard"};
    for (const char* a : kPrimary) {
        const size_t n = strlen(a);
        if (p.compare(0, n, a) == 0 && (p.size() == n || p[n] == '/')) return "/storage/emulated/0" + p.substr(n);
    }
    static const std::string kRaw = kRaVolumes;
    if (p.compare(0, kRaw.size(), kRaw) == 0 && p.size() > kRaw.size()) return "/storage/" + p.substr(kRaw.size());
    return p;
}

// v is prefix or inside it; storage paths in any letter case.
bool underPrefix(const std::string& v, const std::string& prefix) {
    if (prefix.empty() || v.size() < prefix.size()) return false;
    const bool storage = prefix.compare(0, 9, "/storage/") == 0;
    if (storage ? strncasecmp(v.c_str(), prefix.c_str(), prefix.size()) != 0 : v.compare(0, prefix.size(), prefix) != 0)
        return false;
    return v.size() == prefix.size() || v[prefix.size()] == '/';
}

// The map entry v falls under, -1 when none; *out gets v's new value. An entry that keeps its folder
// (box art) leaves v exactly as it was.
int mapValue(const std::string& v, const PathMap& map, std::string* out) {
    if (v.empty() || v == "default") return -1;
    const std::string c = storageSpelling(v);
    for (size_t i = 0; i < map.size(); i++) {
        const std::string from = storageSpelling(map[i].first);
        if (!underPrefix(c, from)) continue;
        *out = map[i].first == map[i].second ? v : map[i].second + c.substr(from.size());
        return (int)i;
    }
    return -1;
}

bool movesFolder(const PathMap& map, int i) { return i >= 0 && map[(size_t)i].first != map[(size_t)i].second; }

}  // namespace

bool cfgLine(const std::string& l, CfgLine* c) {
    auto blank = [&l](size_t i) { return l[i] == ' ' || l[i] == '\t'; };
    size_t i = 0;
    while (i < l.size() && blank(i)) i++;
    const size_t start = i;
    while (i < l.size() && !blank(i) && l[i] != '=') i++;
    if (i == start) return false;
    c->key = l.substr(start, i - start);
    c->keyEnd = i;
    while (i < l.size() && blank(i)) i++;
    if (c->key[0] == '#') {
        if (c->key != "#reference" && c->key != "#include") return false;
        c->key.clear();
    } else {
        if (i == l.size() || l[i] != '=') return false;
        i++;
        while (i < l.size() && blank(i)) i++;
    }
    c->quoted = i < l.size() && l[i] == '"';
    if (c->quoted) i++;
    c->begin = i;
    while (i < l.size() && (c->quoted ? l[i] != '"' : !blank(i) && l[i] != '#')) i++;
    c->end = i;
    return true;
}

std::string cfgLineWith(const std::string& l, const CfgLine& c, const std::string& value) {
    const size_t rest = c.quoted && c.end < l.size() ? c.end + 1 : c.end;
    return l.substr(0, c.keyEnd) + (c.key.empty() ? " \"" : " = \"") + value + "\"" + l.substr(rest);
}

namespace {

// A playlist's `"key": "value",` line whose value is a content path: where the value starts and
// ends. RetroArch's JSON writer leaves '/' unescaped, so a path is compared as it is.
bool lplPathLine(const std::string& l, size_t* q1, size_t* q2) {
    const size_t k1 = l.find('"');
    if (k1 == std::string::npos || l.find_first_not_of(" \t") != k1) return false;
    const size_t k2 = l.find('"', k1 + 1);
    if (k2 == std::string::npos) return false;
    const std::string key = l.substr(k1 + 1, k2 - k1 - 1);
    if (key != "path" && key != "scan_content_dir" && key != "scan_dat_file_path") return false;
    const size_t colon = l.find_first_not_of(" \t", k2 + 1);
    if (colon == std::string::npos || l[colon] != ':') return false;
    *q1 = l.find_first_not_of(" \t", colon + 1);
    *q2 = l.rfind('"');
    return *q1 != std::string::npos && l[*q1] == '"' && *q2 > *q1;
}

// One config's text rewritten (see raRewriteFileEx); playlist: only its content paths. true when changed.
bool rewriteText(std::string* text, const PathMap& map, const PathMap* forceKeys, bool playlist) {
    std::set<std::string> seen;
    bool changed = false;
    std::string out;
    out.reserve(text->size() + 4096);
    for (size_t pos = 0; pos < text->size();) {
        size_t eol = text->find('\n', pos);
        const bool lastLine = eol == std::string::npos;
        if (lastLine) eol = text->size();
        std::string l = text->substr(pos, eol - pos);
        pos = eol + 1;
        bool cr = false;
        while (!l.empty() && l.back() == '\r') { l.pop_back(); cr = true; }
        std::string nl = l, nv;
        size_t q1 = 0, q2 = 0;
        CfgLine c;
        if (playlist) {
            if (lplPathLine(l, &q1, &q2) && mapValue(l.substr(q1 + 1, q2 - q1 - 1), map, &nv) >= 0)
                nl = l.substr(0, q1 + 1) + nv + l.substr(q2);
        } else if (cfgLine(l, &c)) {
            const std::string was = l.substr(c.begin, c.end - c.begin);
            std::string v = mapValue(was, map, &nv) >= 0 ? nv : was;
            if (forceKeys && !c.key.empty()) {   // an empty folder setting gets the new folder; the user's own paths stay
                for (const auto& fk : *forceKeys)
                    if (c.key == fk.first) { seen.insert(c.key); if (v.empty() || v == "default") v = fk.second; }   // "default": RetroArch's folder, the one moved
            }
            if (v != was) nl = cfgLineWith(l, c, v);
        }
        if (nl != l) { l = nl; changed = true; }
        out += l;
        if (cr) out += '\r';
        if (!lastLine || playlist) out += '\n';
    }
    if (!playlist && !out.empty() && out.back() != '\n') out += '\n';
    if (forceKeys)
        for (const auto& fk : *forceKeys)
            if (!seen.count(fk.first)) { out += fk.first + " = \"" + fk.second + "\"\n"; changed = true; }
    if (changed) text->swap(out);
    return changed;
}

bool extIs(const char* name, std::initializer_list<const char*> exts) {
    const char* ext = strrchr(name, '.');
    if (!ext) return false;
    for (const char* e : exts) if (!strcasecmp(ext, e)) return true;
    return false;
}

// One raRewriteTree, and what it could not do.
struct TreeRun {
    const PathMap& map;
    const RaTreeFail& fail;
    std::string dir, from;   // the folder rewritten, and where it was copied from ("": not said)
    std::vector<std::string>* files = nullptr;
    int err = 0;   // the first error the caller must not go on after

    int failed(RaTreeStep step, const std::string& path) const { return fail ? fail(step, path) : 0; }
    // path stays as it was. stops: such an error leaves something of the move itself behind.
    void add(const std::string& path, int e, bool stops) {
        if (e == 0 || e == ENOENT) return;   // gone meanwhile: nothing is left behind
        if (!err && stops && (e == ENOSPC || e == EDQUOT || e == EIO || e == EROFS || e == ECANCELED)) err = e;
        if (files) files->push_back(path + " (" + strerror(e) + ")");
    }
    // path cannot be read: it stops the move only when it came with it. What the drive had before, RetroArch
    // cannot read either, and it would stop every later try too. st: the file, nullptr for a folder.
    void unread(const std::string& path, int e, const struct stat* st) {
        bool came = true;
        struct stat was;
        if (!from.empty()) {
            if (lstat((from + path.substr(dir.size())).c_str(), &was) != 0) came = errno != ENOENT && errno != ENOTDIR;
            else if (st) came = S_ISREG(was.st_mode) && was.st_size == st->st_size;
        }
        add(path, e, came);
    }
};

// A file of the tree. One saved while its new text was written is read and rewritten again.
void rewriteTreeFile(int dfd, const std::string& name, const std::string& path, const struct stat& st, bool playlist,
                     TreeRun* run) {
    int err = 0;
    for (int tries = 0; tries < 3; tries++) {
        std::string text;
        struct stat old;
        err = run->failed(RaTreeStep::kRead, path);
        if (!err) err = readAt(dfd, name, &text, &old);
        if (err && tries == 0) return run->unread(path, err, &st);
        if (err) break;
        const std::string was = text;
        if (!rewriteText(&text, run->map, nullptr, playlist)) return;
        err = run->failed(RaTreeStep::kWrite, path);
        if (!err) err = putAt(dfd, name, text, old, false, true, was);
        if (err != ECANCELED) break;
    }
    run->add(path, err, true);
}

// dfd is closed. dir: its path.
void rewriteTreeAt(int dfd, const std::string& dir, int depth, TreeRun* run) {
    DIR* d = fdopendir(dfd);
    if (!d) {
        run->unread(dir, errno, nullptr);
        close(dfd);
        return;
    }
    for (;;) {
        errno = 0;
        const dirent* e = readdir(d);
        if (!e) {   // the end, or a listing that broke off: what follows in the folder is not known
            int err = errno;
            if (!err) err = run->failed(RaTreeStep::kListed, dir);
            if (err) run->unread(dir, err, nullptr);
            break;
        }
        const std::string name = e->d_name, path = dir + "/" + name;
        // A game's own file may start with a dot (".hack - Infection Part 1 (USA).cfg"); "._" is what a Mac leaves.
        if (name == "." || name == ".." || name.compare(0, 2, "._") == 0) continue;
        struct stat st;
        if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
            run->unread(path, errno, nullptr);
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            if (name[0] == '.' || depth >= kRaMaxTreeDepth) continue;
            const int sub = openat(dirfd(d), e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (sub >= 0) rewriteTreeAt(sub, path, depth + 1, run);
            else run->unread(path, errno, nullptr);
            continue;
        }
        if (!S_ISREG(st.st_mode)) continue;   // never written through a link
        const bool playlist = extIs(e->d_name, {".lpl"});
        if (playlist || extIs(e->d_name, {".cfg", ".opt", ".slangp", ".glslp", ".cgp"}))
            rewriteTreeFile(dirfd(d), name, path, st, playlist, run);
    }
    closedir(d);
}

}  // namespace

RaConfigLock::RaConfigLock() {
    mFd = open(kRaConfigLock, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (mFd >= 0 && flock(mFd, LOCK_EX) != 0) {
        close(mFd);
        mFd = -1;
    }
}

bool raLockWithin(int fd, int waitMs) {
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        if (flock(fd, LOCK_EX | LOCK_NB) == 0) return true;
        if (errno != EWOULDBLOCK && errno != EINTR) return false;
        struct timespec t1;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        const long ms = (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
        if (ms >= waitMs) return false;
        usleep(20000);
    }
}

RaConfigLock::RaConfigLock(int waitMs, const char* path) {
    mFd = open(path, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (mFd >= 0 && !raLockWithin(mFd, waitMs)) {
        close(mFd);
        mFd = -1;
        mBusy = true;
    }
}

RaConfigLock::~RaConfigLock() {
    if (mFd >= 0) close(mFd);   // releases the lock
}

int raEditFile(const std::string& path, const std::function<bool(std::string*)>& edit) {
    std::string name;
    const int dfd = openParentToWrite(path, &name);
    if (dfd < 0) return errno;
    const int err = editAt(dfd, name, edit, false);
    close(dfd);
    return err;
}

int raReplaceFile(const std::string& path, const std::string& text,
                  const std::function<bool(bool exists, const std::string& current)>& may, bool durable) {
    std::string name, cur;
    const int dfd = openParentToWrite(path, &name);
    if (dfd < 0) return errno;
    struct stat st;
    int err = readAt(dfd, name, &cur, &st);
    if (err && err != ENOENT) {
        close(dfd);
        return err;
    }
    const bool fresh = err != 0;
    if (!may(!fresh, fresh ? std::string() : cur)) {
        close(dfd);
        return ECANCELED;
    }
    err = 0;
    if (fresh) {
        if (fstat(dfd, &st) != 0) err = errno;
        st.st_mode = S_IFREG | 0660;
    }
    if (!err && (fresh || cur != text)) err = putAt(dfd, name, text, st, fresh, durable, cur);
    close(dfd);
    return err;
}

int raRemoveFileIf(const std::string& path, const std::function<bool(const std::string& current)>& may) {
    std::string name, cur;
    const int dfd = openParentToWrite(path, &name);
    if (dfd < 0) return errno;
    struct stat st;
    int err = readAt(dfd, name, &cur, &st);
    if (!err && !may(cur)) err = ECANCELED;
    if (!err && unlinkat(dfd, name.c_str(), 0) != 0) err = errno;
    close(dfd);
    return err;
}

int raMakeDirLike(const std::string& path) {
    std::string name;
    const int pfd = openParentToWrite(path, &name);
    if (pfd < 0) return errno;
    struct stat parent, now;
    int err = 0;
    if (fstat(pfd, &parent) != 0) {
        err = errno;
    } else if (fstatat(pfd, name.c_str(), &now, AT_SYMLINK_NOFOLLOW) == 0) {
        err = S_ISDIR(now.st_mode) ? 0 : ENOTDIR;
    } else if (mkdirat(pfd, name.c_str(), parent.st_mode & 0777) != 0) {
        err = errno == EEXIST ? 0 : errno;
    } else {
        const int fd = openat(pfd, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) {
            err = errno;
        } else {
            // Root's new folder would lock RetroArch out of it: the parent's owner and mode, as for files.
            struct stat st;
            if (fstat(fd, &st) == 0) {
                if ((st.st_uid != parent.st_uid || st.st_gid != parent.st_gid) && fchown(fd, parent.st_uid, parent.st_gid) != 0)
                    err = errno;
                // The set-group-ID bit the kernel gave it stays: Android's shared storage has it on every
                // folder, and it puts the files an app makes there in the group media_rw.
                if (!err && (st.st_mode & 0777) != (parent.st_mode & 0777) &&
                    fchmod(fd, (parent.st_mode & 0777) | (st.st_mode & S_ISGID)) != 0)
                    err = errno;
            }
            close(fd);
        }
    }
    close(pfd);
    return err;
}

int raRewriteFileEx(const std::string& path, const PathMap& map, const PathMap* forceKeys, bool create) {
    RaConfigLock lock;
    std::string name;
    const int dfd = openParentToWrite(path, &name);
    if (dfd < 0) return errno;
    const int err = editAt(dfd, name, [&](std::string* t) { return rewriteText(t, map, forceKeys, false); }, create);
    close(dfd);
    return err;
}

bool raRewriteFile(const std::string& path, const PathMap& map, const PathMap* forceKeys) {
    return raRewriteFileEx(path, map, forceKeys) == 0;
}

int raRewriteTree(const std::string& dir, const PathMap& map, std::vector<std::string>* left, const std::string& from,
                  const RaTreeFail& fail) {
    if (left) left->clear();
    TreeRun run{map, fail, dir, from, left, 0};
    RaConfigLock lock;
    const int dfd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dfd >= 0) rewriteTreeAt(dfd, dir, 0, &run);
    else run.unread(dir, errno, nullptr);
    return run.err;
}

std::string raJoin(const std::vector<std::string>& v) {
    std::string out;
    for (size_t i = 0; i < v.size() && i < 8; i++) out += (i ? ", " : "") + v[i];
    if (v.size() > 8) out += ", ...";
    return out;
}

bool raRewriteMoved(const RaFolderMove& m, std::vector<std::string>* notes, const RaTreeFail& fail) {
    const PathMap map = raPrefixMap(m.from, m.to);
    const PathMap keys = raMoveKeys(m.from, m.to);
    const std::string cfg = raCfgDir(m.to) + "/retroarch.cfg";
    auto stale = [&](const std::string& f) {
        std::vector<std::string> keysLeft;
        const int err = raStaleKeysIn(f, map, &keys, &keysLeft);
        if (err) notes->push_back("reading " + f + " back: " + strerror(err));
        else if (!keysLeft.empty()) notes->push_back(f + " still names the old folders (" + raJoin(keysLeft) + ")");
        return err || !keysLeft.empty();
    };
    // Per-core and per-game overrides, core options, shader presets, and playlists of content kept in
    // RetroArch's folder.
    auto trees = [&]() {
        for (const char* part : {"/config", "/playlists"}) {
            std::vector<std::string> left;
            const int err = raRewriteTree(raPart(m.to, "") + part, map, &left, raPart(m.from, "") + part, fail);
            if (!left.empty()) notes->push_back("not rewritten: " + raJoin(left));
            if (err) return false;
        }
        return true;
    };
    // First, while nothing else has changed: on a full or failing card some would still name the old folders,
    // whose files go after this (a game's saves among them), and the move is called off.
    if (!m.inUse && !trees()) return false;
    // The new location's config (made from the folder settings when RetroArch never had one), read
    // back before anything else changes.
    int err = raRewriteFileEx(cfg, map, &keys, true);
    if (err) {
        notes->push_back("rewriting " + cfg + ": " + strerror(err));
        return false;   // the other configs keep the old folders too
    }
    if (stale(cfg)) return false;
    // The default one, which RetroArch opens when started from its icon and other frontends pass. None
    // yet is fine: RetroArch makes it on its first start and the heal (retroarchHealStart) points it.
    if (!m.to.empty()) {
        err = raRewriteFileEx(m.def, map, &keys);
        if (err && err != ENOENT) {
            notes->push_back("rewriting " + m.def + ": " + strerror(err));
            return false;
        }
        if (!err && stale(m.def)) {
            raRewriteFileEx(m.def, raPrefixMap(m.to, m.from), nullptr);   // the move is called off: back to the old folders
            return false;
        }
    }
    return !m.inUse || trees();
}

std::vector<std::string> raStaleKeys(const std::string& text, const PathMap& map, const PathMap* forceKeys) {
    std::vector<std::string> stale;
    std::set<std::string> seen;
    for (size_t pos = 0; pos < text.size();) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string l = text.substr(pos, eol - pos);
        pos = eol + 1;
        while (!l.empty() && l.back() == '\r') l.pop_back();
        std::string nv;
        CfgLine c;
        if (!cfgLine(l, &c) || c.key.empty()) continue;
        const std::string& key = c.key;
        const std::string v = l.substr(c.begin, c.end - c.begin);
        bool bad = movesFolder(map, mapValue(v, map, &nv));
        if (forceKeys)
            for (const auto& fk : *forceKeys)
                if (key == fk.first) { seen.insert(key); bad = bad || v.empty() || v == "default"; }
        if (bad && std::find(stale.begin(), stale.end(), key) == stale.end()) stale.push_back(key);
    }
    if (forceKeys)
        for (const auto& fk : *forceKeys)
            if (!seen.count(fk.first)) stale.push_back(fk.first);
    return stale;
}

int raStaleKeysIn(const std::string& path, const PathMap& map, const PathMap* forceKeys, std::vector<std::string>* keys) {
    keys->clear();
    std::string name, text;
    const int dfd = openParent(path, &name);
    if (dfd < 0) return errno;
    struct stat st;
    const int err = readAt(dfd, name, &text, &st);
    close(dfd);
    if (!err) *keys = raStaleKeys(text, map, forceKeys);
    return err;
}

int raHealConfig(const std::string& path, const std::string& dir, std::vector<std::string>* fixed) {
    const PathMap map = raPrefixMap("", dir);
    const PathMap keys = raMoveKeys("", dir);
    const int err = raStaleKeysIn(path, map, &keys, fixed);
    if (err || fixed->empty()) return err;
    return raRewriteFileEx(path, map, &keys);
}

bool raRepairOwner(const std::string& path) {
    std::string name;
    const int dfd = openParent(path, &name);
    if (dfd < 0) return false;
    struct stat dir, st;
    if (fstat(dfd, &dir) != 0 || dir.st_uid == 0) {
        close(dfd);
        return false;
    }
    const int fd = openat(dfd, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    close(dfd);
    if (fd < 0) return false;
    bool changed = false;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == 0 && st.st_nlink == 1
        && fchown(fd, dir.st_uid, dir.st_gid) == 0) {
        changed = true;
        if ((st.st_mode & 0600) != 0600) (void)fchmod(fd, (st.st_mode & 0777) | 0600);
    }
    close(fd);
    return changed;
}

std::string raVolumeRoot(const std::string& dir) {
    static const std::string kStorage = "/storage/";
    if (dir.compare(0, kStorage.size(), kStorage) != 0) return std::string();
    const size_t end = dir.find('/', kStorage.size());
    const std::string vol = dir.substr(kStorage.size(), end == std::string::npos ? std::string::npos : end - kStorage.size());
    if (vol.empty()) return std::string();
    // /storage/emulated/0 and its /storage/self/primary link are one FUSE mount.
    return kStorage + (vol == "self" ? "emulated" : vol);
}

bool raMountListed(const std::string& mounts, const std::string& root) {
    if (root.empty()) return false;
    size_t pos = 0;
    while (pos < mounts.size()) {
        size_t eol = mounts.find('\n', pos);
        if (eol == std::string::npos) eol = mounts.size();
        // "<source> <mount point> <type> ...": roots never hold the spaces /proc escapes.
        const size_t a = mounts.find(' ', pos);
        if (a != std::string::npos && a < eol) {
            size_t b = mounts.find(' ', a + 1);
            if (b == std::string::npos || b > eol) b = eol;
            if (b - a - 1 == root.size() && mounts.compare(a + 1, root.size(), root) == 0) return true;
        }
        pos = eol + 1;
    }
    return false;
}

std::string raLaunchConfig(const std::string& dir, bool volumeMounted, bool cfgThere) {
    if (!dir.empty() && dir[0] == '/' && volumeMounted && cfgThere) return dir + "/retroarch.cfg";
    return std::string(kRaDefCfgDir) + "/retroarch.cfg";
}

std::string raRawPath(const std::string& p) {
    const std::string emu = "/storage/emulated/0";
    if (p == emu || p.compare(0, emu.size() + 1, emu + "/") == 0) return "/data/media/0" + p.substr(emu.size());
    if (p.compare(0, 9, "/storage/") == 0 && p.compare(0, 14, "/storage/self/") != 0) return kRaVolumes + p.substr(9);
    return p;
}

std::string raLaunchConfigNow(const std::string& dir, std::string* verifiedDir) {
    const std::string root = raVolumeRoot(dir);
    bool mounted = root.empty();
    if (!mounted) {
        std::string mounts;
        const int fd = open("/proc/self/mounts", O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            char buf[4096];
            ssize_t n;
            while ((n = read(fd, buf, sizeof(buf))) > 0) mounts.append(buf, (size_t)n);
            close(fd);
        }
        mounted = raMountListed(mounts, root);
    }
    const bool there = mounted && !dir.empty() && dir[0] == '/'
                       && access((raRawPath(dir) + "/retroarch.cfg").c_str(), R_OK) == 0;
    if (verifiedDir) *verifiedDir = there ? dir : std::string();
    return raLaunchConfig(dir, mounted, there);
}

bool mameProfilesOn(std::string* text) {
    auto trim = [](const std::string& s) {
        const size_t a = s.find_first_not_of(" \t");
        if (a == std::string::npos) return std::string();
        return s.substr(a, s.find_last_not_of(" \t") - a + 1);
    };
    bool changed = false;
    std::string out;
    out.reserve(text->size() + 8);
    for (size_t pos = 0; pos < text->size();) {
        size_t eol = text->find('\n', pos);
        const bool hasEnd = eol != std::string::npos;
        if (!hasEnd) eol = text->size();
        const std::string line = text->substr(pos, eol - pos);
        pos = hasEnd ? eol + 1 : eol;
        const bool cr = !line.empty() && line.back() == '\r';
        std::string body = cr ? line.substr(0, line.size() - 1) : line;
        const size_t eq = body.find('=');
        if (eq != std::string::npos) {
            const std::string key = trim(body.substr(0, eq));
            std::string value = trim(body.substr(eq + 1));
            if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
            if (key == kMameProfilesKey && value == "disabled") {
                body = std::string(kMameProfilesKey) + " = \"enabled\"";
                changed = true;
            }
        }
        out += body;
        if (cr) out += '\r';
        if (hasEnd) out += '\n';
    }
    if (changed) *text = out;
    return changed;
}

std::string mameOptFor(const std::string& cfgText, const std::string& defaultDir) {
    return mameOptFor(cfgText, defaultDir, nullptr);
}

namespace {

// The value of `want` in a retroarch.cfg's text ("" when it has none): of the first line naming it, the one
// RetroArch keeps when there are two.
std::string cfgValueOf(const std::string& cfgText, const std::string& want) {
    for (size_t pos = 0; pos < cfgText.size();) {
        size_t eol = cfgText.find('\n', pos);
        if (eol == std::string::npos) eol = cfgText.size();
        std::string l = cfgText.substr(pos, eol - pos);
        pos = eol + 1;
        while (!l.empty() && l.back() == '\r') l.pop_back();
        CfgLine c;
        if (cfgLine(l, &c) && c.key == want) return l.substr(c.begin, c.end - c.begin);
    }
    return std::string();
}

// A name RetroArch uses as a folder and file name under its config folder: no '/', no control
// character, not "." or "..".
bool safeFileName(const std::string& n) {
    if (n.empty() || n.size() > 128 || n == "." || n == "..") return false;
    for (unsigned char c : n)
        if (c == '/' || c < 0x20 || c == 0x7f) return false;
    return true;
}

}  // namespace

std::string raConfigDirFor(const std::string& cfgText, const std::string& defaultDir,
                           const std::function<std::string(const std::string&)>& raw) {
    std::string dir = cfgValueOf(cfgText, "rgui_config_directory");
    if (dir.empty() || dir == "default") dir = defaultDir;
    while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
    return raw ? raw(dir) : raRawPath(dir);
}

std::string mameOptFor(const std::string& cfgText, const std::string& defaultDir,
                       const std::function<std::string(const std::string&)>& raw) {
    return raConfigDirFor(cfgText, defaultDir, raw) + "/MAME/MAME.opt";
}

std::string coreOptFor(const std::string& cfgText, const std::string& cfgPath, const std::string& defaultDir,
                       const std::string& library, const std::function<std::string(const std::string&)>& raw) {
    if (!safeFileName(library)) return std::string();
    if (cfgValueOf(cfgText, "global_core_options") == "true") {
        // RetroArch's one global options file is not in the config folder: it is core_options_path
        // when that is set, else retroarch-core-options.cfg beside the config file RetroArch was
        // started with (runloop.c's core options path: resolved against RARCH_PATH_CONFIG).
        const std::string set = cfgValueOf(cfgText, "core_options_path");
        if (!set.empty()) {
            const std::string file = raw ? raw(set) : raRawPath(set);
            return !file.empty() && file[0] == '/' && file.back() != '/' ? file : std::string();
        }
        const size_t slash = cfgPath.rfind('/');
        if (slash == std::string::npos) return std::string();
        return cfgPath.substr(0, slash) + "/retroarch-core-options.cfg";
    }
    const std::string dir = raConfigDirFor(cfgText, defaultDir, raw);
    return dir + "/" + library + "/" + library + ".opt";
}

std::vector<std::string> coreOptFiles(const std::vector<std::string>& configs, const std::string& defaultDir,
                                      const std::string& library,
                                      const std::function<std::string(const std::string&)>& raw) {
    std::vector<std::string> out;
    for (const std::string& cfg : configs) {
        if (cfg.empty()) continue;
        std::string name, text;
        struct stat st;
        const int dfd = openParent(cfg, &name);
        if (dfd >= 0) {
            if (readAt(dfd, name, &text, &st)) text.clear();   // no config yet: RetroArch's defaults
            close(dfd);
        }
        const std::string opt = coreOptFor(text, cfg, defaultDir, library, raw);
        if (!opt.empty() && std::find(out.begin(), out.end(), opt) == out.end()) out.push_back(opt);
    }
    return out;
}

MameMigrated migrateMameProfiles(const MameMigration& m, std::vector<std::string>* changed) {
    if (nanoowned::migrationDone(m.sidecar, nanoowned::kMameProfilesD1)) return MameMigrated::kAlreadyDone;
    if (m.retroarchRunning) return MameMigrated::kRetroArchRuns;
    std::vector<std::string> opts;
    for (const std::string& cfg : {m.defaultCfg, m.launchCfg}) {
        if (cfg.empty()) continue;
        std::string name, text;
        struct stat st;
        const int dfd = openParent(cfg, &name);
        const int err = dfd < 0 ? errno : readAt(dfd, name, &text, &st);
        if (dfd >= 0) close(dfd);
        if (err) {   // none yet: RetroArch's own folder settings are its defaults
            // One that is there and cannot be read (a card pulled out just now) may name another folder:
            // nothing is written or recorded without it.
            if (err != ENOENT && err != ENOTDIR) return MameMigrated::kFailed;
            continue;
        }
        const std::string opt = mameOptFor(text, m.defaultDir, m.raw);
        if (std::find(opts.begin(), opts.end(), opt) == opts.end()) opts.push_back(opt);
    }
    bool any = false, failed = false;
    std::vector<std::string> written;
    for (const auto& opt : opts) {
        bool did = false;
        const int err = raEditFile(opt, [&](std::string* t) {
            did = mameProfilesOn(t);
            return did;
        });
        if (err == ENOENT) continue;
        if (err) {
            failed = true;
            continue;
        }
        any = true;
        if (did) written.push_back(opt);
    }
    if (changed) *changed = written;
    if (failed) return MameMigrated::kFailed;
    if (!any) return MameMigrated::kNoFile;
    if (!nanoowned::recordMigration(m.sidecar, nanoowned::kMameProfilesD1, written)) return MameMigrated::kFailed;
    return MameMigrated::kDone;
}

std::vector<std::string> raListed(const std::string& dir, bool dirs, const std::string& suffix, bool* complete) {
    constexpr size_t kMaxListed = 4096;   // files taken from one folder
    std::vector<std::string> out;
    DIR* d = opendir(dir.c_str());
    if (!d) {
        if (errno != ENOENT && errno != ENOTDIR) *complete = false;
        return out;
    }
    for (;;) {
        errno = 0;
        const dirent* e = readdir(d);
        if (!e) {
            if (errno) *complete = false;
            break;
        }
        const std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        if (!dirs && (n.size() <= suffix.size() || n.compare(n.size() - suffix.size(), suffix.size(), suffix) != 0)) continue;
        struct stat st;
        if (lstat((dir + "/" + n).c_str(), &st) != 0) continue;
        if (dirs ? !S_ISDIR(st.st_mode) : !S_ISREG(st.st_mode)) continue;
        out.push_back(dir + "/" + n);
        if (out.size() >= kMaxListed) break;
    }
    closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

bool raOnAbsentVolume(const std::string& dir) {
    static const std::string kVolumes = kRaVolumes;
    if (dir.compare(0, kVolumes.size(), kVolumes) != 0) return false;
    const std::string volume = dir.substr(0, dir.find('/', kVolumes.size()));
    struct stat st, above;
    return lstat(volume.c_str(), &st) != 0 || lstat(kVolumes.c_str(), &above) != 0 || st.st_dev == above.st_dev;
}

bool raPadHotkey(const std::string& key) {
    if (key.compare(0, 6, "input_") != 0 || key.compare(0, 12, "input_player") == 0) return false;
    for (const std::string& end : {std::string("_btn"), std::string("_axis"), std::string("_mbtn")})
        if (key.size() > end.size() && key.compare(key.size() - end.size(), end.size(), end) == 0) return true;
    return false;
}

namespace {

const char kRaMenuComboKey[] = "input_menu_toggle_gamepad_combo";
const char kRaHotkeyButtonKey[] = "input_enable_hotkey_btn";

// The pad hotkeys of the configs Thimsy shipped until 2026-12-27 (Android's key codes and RetroArch's axes).
// Save and load state are on the trigger keys, or on the axes NanoTriggerPins moved them to.
// scripts/ra_menu_combo.py has the same table (tests/unit/test_ra_menu_combo.py).
const struct {
    const char* key;
    const char* value;
} kRaShippedHotkeys[] = {
    {"input_enable_hotkey_btn", "109"},       // Select
    {"input_toggle_fast_forward_btn", "103"}, // R1
    {"input_rewind_btn", "97"},               // the right face button
    {"input_save_state_btn", "105"},          // R2
    {"input_save_state_axis", "+7"},
    {"input_load_state_btn", "104"},          // L2
    {"input_load_state_axis", "+6"},
    {"input_toggle_slowmotion_btn", "102"},   // L1
    {"input_toggle_statistics_btn", "96"},    // the bottom face button
    {"input_fps_toggle_btn", "99"},           // the left face button
    {"input_screenshot_btn", "100"},          // the top face button
    {"input_shader_toggle_btn", "107"},       // R3
    {"input_shader_next_axis", "+2"},         // the right stick
    {"input_shader_prev_axis", "-2"},
    {"input_menu_toggle_btn", "189"},         // BUTTON_2 and BUTTON_3: ordinary buttons on a pad Android has
    {"input_exit_emulator_btn", "190"},       // no layout for
};

bool shippedHotkey(const std::string& key, const std::string& value) {
    for (const auto& h : kRaShippedHotkeys)
        if (key == h.key && value == h.value) return true;
    return false;
}

// Each setting of a config as RetroArch reads it: the first line with its key. pos: where the line starts;
// value: "" for "nul" too, which is how RetroArch writes a bind that is not set.
void eachSetting(const std::string& text,
                 const std::function<void(size_t pos, const std::string& line, const CfgLine& c, const std::string& value)>& fn) {
    std::set<std::string> seen;
    for (size_t pos = 0; pos < text.size();) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string l = text.substr(pos, eol - pos);
        while (!l.empty() && l.back() == '\r') l.pop_back();
        CfgLine c;
        if (cfgLine(l, &c) && !c.key.empty() && seen.insert(c.key).second) {
            const std::string v = l.substr(c.begin, c.end - c.begin);
            fn(pos, l, c, v == "nul" ? std::string() : v);
        }
        pos = eol + 1;
    }
}

// Whether an override in the config folder dir binds a pad hotkey. *complete turns false when not all of them
// could be read.
bool overridesBindHotkeys(const std::string& dir, bool* complete) {
    bool found = false;
    for (const std::string& core : raListed(dir, true, std::string(), complete)) {
        for (const std::string& f : raListed(core, false, ".cfg", complete)) {
            const int err = raEditFile(f, [&found](std::string* t) {
                eachSetting(*t, [&found](size_t, const std::string&, const CfgLine& c, const std::string& v) {
                    found = found || (raPadHotkey(c.key) && !v.empty());
                });
                return false;
            });
            if (err && err != ENOENT) *complete = false;
        }
    }
    return found;
}

}  // namespace

RaMenu raMenuComboOnce(const std::string& cfg, const std::string& defaultDir,
                       const std::function<std::string(const std::string&)>& raw, bool nanosSeven) {
    RaMenu ran = RaMenu::kWaits;
    const int err = raEditFile(cfg, [&](std::string* t) {
        struct Change {
            size_t pos, size;
            std::string line;
        };
        std::vector<Change> changes;
        std::set<std::string> blocked(std::begin(kRaBlockedHotkeys), std::end(kRaBlockedHotkeys));   // the ones with no line
        std::string combo, button;
        bool marked = false, shipped = true;
        eachSetting(*t, [&](size_t pos, const std::string& l, const CfgLine& c, const std::string& v) {
            if (c.key == kRaMenuSetKey) {
                marked = true;
            } else if (c.key == kRaMenuComboKey) {
                combo = v;
                changes.push_back({pos, l.size(), cfgLineWith(l, c, "3")});
            } else if (raPadHotkey(c.key)) {
                if (c.key == kRaHotkeyButtonKey) button = v;
                shipped = shipped && (v.empty() || shippedHotkey(c.key, v));
                const bool block = blocked.erase(c.key) > 0;
                if (block || !v.empty()) changes.push_back({pos, l.size(), cfgLineWith(l, c, block ? kRaNoButton : "nul")});
            }
        });
        if (marked) {
            ran = RaMenu::kAlreadyDone;
            return false;
        }
        shipped = shipped && !button.empty() && (combo == "2" || (combo == "7" && nanosSeven));
        if (shipped) {
            const std::string dir = raConfigDirFor(*t, defaultDir, raw);
            bool complete = !raOnAbsentVolume(dir);
            const bool bound = complete && overridesBindHotkeys(dir, &complete);
            if (!bound && !complete) return false;
            shipped = !bound;
        }
        if (shipped)
            for (auto c = changes.rbegin(); c != changes.rend(); ++c) t->replace(c->pos, c->size, c->line);
        if (!t->empty() && t->back() != '\n') *t += '\n';
        if (shipped)
            for (const std::string& key : blocked) *t += key + " = \"" + kRaNoButton + "\"\n";
        *t += std::string(kRaMenuSetKey) + " = \"true\"\n";
        ran = shipped ? RaMenu::kSet : RaMenu::kKept;
        return true;
    });
    if (err == ENOENT || err == ENOTDIR) return RaMenu::kNoFile;
    return err ? RaMenu::kWaits : ran;
}


namespace {

// A table name that may become a file or folder name: no separator, no parent, no control.
bool multitapSafeName(const std::string& s) {
    if (s.empty() || s == "." || s == ".." || s.front() == '.') return false;
    for (char c : s)
        if (c == '/' || c == '\\' || (unsigned char)c < 0x20) return false;
    return true;
}
bool multitapSafeKey(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s)
        if (!isalnum((unsigned char)c) && c != '_') return false;
    return true;
}
bool multitapSafeValue(const std::string& s) {
    for (char c : s)
        if (c == '"' || c == '\n' || c == '\r') return false;
    return true;
}
std::string trimSlash(std::string s) {
    while (s.size() > 1 && s.back() == '/') s.pop_back();
    return s;
}
// The game file's text: the adapter keys, merged over the keys the user
// already has at core level (`inherited`, the <core>.opt/.rmp beside it).
// RetroArch reads only the most specific file, so a game file holding
// only the adapter key would shadow every core-level option/remap for
// that game (review M5); copying those keys in (adapter wins on a clash,
// every other line kept as written) keeps them in effect. A folder-level
// file cannot be found from the table (its name is the content folder,
// which the table does not know), so it is still shadowed: a known limit
// (player_slots_plan.md 15.1.3).
std::string multitapText(const njson::Value& kv, const std::string& inherited) {
    std::string out = "# Thimsy: this game supports 3+ players; the multitap adapter, written once\n"
                      "# (player_slots_plan.md 15.1.3). Edit or delete freely: it is not rewritten.\n";
    std::set<std::string> adapterKeys;
    for (const auto& e : kv.obj) adapterKeys.insert(e.first);
    for (size_t pos = 0; pos < inherited.size();) {
        size_t eol = inherited.find('\n', pos);
        if (eol == std::string::npos) eol = inherited.size();
        std::string l = inherited.substr(pos, eol - pos);
        pos = eol + 1;
        while (!l.empty() && l.back() == '\r') l.pop_back();
        CfgLine c;
        if (cfgLine(l, &c) && adapterKeys.count(c.key)) continue;   // the adapter value below wins
        if (!l.empty()) out += l + "\n";
    }
    std::vector<std::pair<std::string, std::string>> rows;
    for (const auto& e : kv.obj) rows.emplace_back(e.first, e.second.str);
    std::sort(rows.begin(), rows.end());
    for (const auto& e : rows) out += e.first + " = \"" + e.second + "\"\n";
    return out;
}
// The core-level file beside the game file ("" when there is none, or the
// game file would be the core file itself).
std::string multitapInherited(const std::string& folder, const std::string& core,
                              const std::string& game, const char* ext) {
    if (game == core) return "";
    std::string text, name;
    struct stat st;
    const int dfd = openParent(folder + "/" + core + ext, &name);
    if (dfd < 0) return "";
    const int err = readAt(dfd, name, &text, &st);
    close(dfd);
    return err ? "" : text;
}

// What a failed write means for the batch (review NR-3). One row that cannot be written must not stop
// the rest, and a name the folder's file system cannot hold (the shipped table has "You Don't Know
// Jack: Mock 2 (USA)" on a FAT or exFAT card, EINVAL) or a link or folder in a game file's place is not
// worth another try at every home start.
enum class RowFate : uint8_t {
    kForever,   // this folder can never hold the file: skipped, and the run is recorded without it
    kRetry,     // may pass later (a permission): skipped, the run is not recorded and is tried again
    kFatal,     // the folder or volume fails every row (no space, read-only, I/O): the run stops
};
RowFate rowFateOf(int err) {
    switch (err) {
        case EINVAL: case ENAMETOOLONG: case ELOOP: case EISDIR: case ENOTDIR: case EFBIG: case EEXIST:
        case EILSEQ:
            return RowFate::kForever;
        case EACCES: case EPERM: case EBUSY: case ETXTBSY:
            return RowFate::kRetry;
        default:
            return RowFate::kFatal;
    }
}

// The folder identity of a multitap record id "ra-multitap-<table hash>-<folder hash>[-part]": the
// second hash, "" for an id that does not have one. Files are recorded as the relative paths
// cfg/<core>/<game>.opt and remap/<core>/<game>.rmp, which say nothing of the folders: whose folders
// they are is the record's (review NR-2).
std::string multitapRecordFolder(const std::string& id) {
    std::vector<std::string> part;
    size_t pos = 0;
    for (;;) {
        const size_t dash = id.find('-', pos);
        part.push_back(id.substr(pos, dash == std::string::npos ? std::string::npos : dash - pos));
        if (dash == std::string::npos) break;
        pos = dash + 1;
    }
    return part.size() >= 4 && part[0] == "ra" && part[1] == "multitap" ? part[3] : std::string();
}

// ---- the "already done" memo ----
// Provisioning runs on every launch and the table is some 376 KB: reading and SHA-256ing it only to
// find the run recorded is wasted work each time. The answer "this table, this retroarch.cfg and this
// sidecar: recorded" is kept in memory (never on disk), keyed by what the three files look like to
// stat (device, inode, size, mtime and ctime in nanoseconds, or absent) and the paths and the default
// folder. Any change to one of them, a replaced table (an update), a deleted or rewritten sidecar, an
// edited config, makes the key differ and the full check runs again, so a memo can never skip a write
// that a changed input needs. Taken before the files are read, so a change in between only costs one
// more full check. A file touched less than Multitap::memoQuietSeconds ago is not trusted (its
// timestamps may not move again for a change made in the same clock tick): no memo is kept for it.
std::atomic<uint64_t> gTableReads{0};
std::mutex gMemoMutex;
std::string gMemoKey;   // the one key the last full check found recorded; "" none

// One file's look as text. False (*ok) when it is neither there nor absent (an error stat cannot
// explain: nothing is memoised) or too recently touched.
std::string fileLook(const std::string& rawPath, const time_t now, const int quiet, bool* ok) {
    std::string name;
    const int dfd = openParent(rawPath, &name);
    if (dfd < 0) {
        if (errno != ENOENT && errno != ENOTDIR) *ok = false;
        return "absent-dir";
    }
    struct stat st;
    const int rc = fstatat(dfd, name.c_str(), &st, AT_SYMLINK_NOFOLLOW);
    const int err = errno;
    close(dfd);
    if (rc != 0) {
        if (err != ENOENT) *ok = false;
        return "absent";
    }
    if (!S_ISREG(st.st_mode)) *ok = false;
    if (now - st.st_mtim.tv_sec < quiet || now - st.st_ctim.tv_sec < quiet) *ok = false;
    char buf[160];
    snprintf(buf, sizeof(buf), "%llu:%llu:%lld:%lld.%09ld:%lld.%09ld", (unsigned long long)st.st_dev,
             (unsigned long long)st.st_ino, (long long)st.st_size, (long long)st.st_mtim.tv_sec,
             (long)st.st_mtim.tv_nsec, (long long)st.st_ctim.tv_sec, (long)st.st_ctim.tv_nsec);
    return buf;
}

// Where Nano reads and writes a path of RetroArch's settings (Multitap::raw).
std::string rawPath(const Multitap& m, const std::string& p) { return m.raw ? m.raw(p) : raRawPath(p); }

// The memo key for `m`; "" when one cannot be trusted.
std::string multitapMemoKey(const Multitap& m) {
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return "";
    bool ok = true;
    const int q = m.memoQuietSeconds;
    std::string key = m.table + "|" + fileLook(rawPath(m, m.table), ts.tv_sec, q, &ok) + "|" + m.raConfig + "|";
    if (!m.raConfig.empty()) key += fileLook(rawPath(m, m.raConfig), ts.tv_sec, q, &ok);
    key += "|" + m.defaultCfgDir + "|" + m.sidecar + "|" + fileLook(m.sidecar, ts.tv_sec, q, &ok);
    return ok ? key : std::string();
}

bool multitapMemoHit(const std::string& key) {
    if (key.empty()) return false;
    std::lock_guard<std::mutex> lock(gMemoMutex);
    return key == gMemoKey;
}

void multitapMemoSet(const std::string& key) {
    std::lock_guard<std::mutex> lock(gMemoMutex);
    gMemoKey = key;
}

}  // namespace

uint64_t multitapTableReads() { return gTableReads.load(); }

MultitapRan writeMultitapOnce(const Multitap& m, int* written, std::string* why) {
    if (written) *written = 0;
    auto say = [&](const std::string& s) { if (why) *why = s; };
    if (m.retroarchRunning) return MultitapRan::kRunning;
    // Recorded as of these files' state before: nothing to read or hash (the memo above).
    const std::string memoKey = multitapMemoKey(m);
    if (multitapMemoHit(memoKey)) return MultitapRan::kAlreadyDone;
    std::string table;
    {
        gTableReads++;
        std::string name;
        struct stat st;
        const int dfd = openParent(rawPath(m, m.table), &name);
        const int err = dfd < 0 ? errno : readAt(dfd, name, &table, &st);
        if (dfd >= 0) close(dfd);
        if (err || table.size() > (4u << 20)) {
            say(m.table + ": not readable");
            return MultitapRan::kNoTable;
        }
    }
    std::string cfgText;
    if (!m.raConfig.empty()) {
        std::string name;
        struct stat st;
        // The launch config as root reads it (the card's or the app's folder, not through FUSE), as
        // the hotkey and trigger-pin steps open it; opened as it is, a card's config reads as absent
        // and the files would land in the defaults' folders with the user's switches ignored.
        const int dfd = openParent(rawPath(m, m.raConfig), &name);
        if (dfd >= 0) {
            readAt(dfd, name, &cfgText, &st);   // absent: RetroArch's defaults
            close(dfd);
        }
    }
    if (cfgValueOf(cfgText, "auto_remaps_enable") == "false" ||
        cfgValueOf(cfgText, "game_specific_options") == "false") {
        say("RetroArch's per-game remap/options files are off");
        return MultitapRan::kRemapsOff;
    }
    std::string cfgDir = cfgValueOf(cfgText, "rgui_config_directory");
    if (cfgDir.empty() || cfgDir == "default") cfgDir = m.defaultCfgDir;
    std::string remapDir = cfgValueOf(cfgText, "input_remapping_directory");
    if (remapDir.empty() || remapDir == "default") remapDir = trimSlash(cfgDir) + "/remaps";
    cfgDir = trimSlash(cfgDir);
    remapDir = trimSlash(remapDir);
    // "~/..." names the folder it opens: RetroArch on Linux saves its default folders so.
    if (cfgDir[0] == '~') cfgDir = rawPath(m, cfgDir);
    if (remapDir[0] == '~') remapDir = rawPath(m, remapDir);
    const std::string folderHash = nanoowned::sha256Hex(cfgDir + "|" + remapDir).substr(0, 16);
    const std::string id = "ra-multitap-" + nanoowned::sha256Hex(table).substr(0, 16) + "-" + folderHash;
    bool sidecarUsable = true;
    if (nanoowned::migrationDone(m.sidecar, id, &sidecarUsable)) {
        // Remembered only when the sidecar really records it, not when it merely cannot be read.
        if (sidecarUsable && !memoKey.empty()) multitapMemoSet(memoKey);
        return MultitapRan::kAlreadyDone;
    }
    njson::Value v;
    const njson::Value* games = nullptr;
    if (!njson::parse(table, &v) || !v.isObject() || !(games = v.find("games")) || !games->isArray()) {
        say(m.table + ": not the multitap table");
        return MultitapRan::kNoTable;
    }
    int made = 0;
    int unsafe = 0;
    std::set<std::string> folders;
    // Files an earlier table wrote into THIS config folder: deleted ones stay deleted (the header in
    // each file promises it). Recorded relative to the two folders, so which folders is the record's:
    // its id's second hash. A run against another folder (RetroArch's folder moved, or on a card that
    // was not mounted yet when the home first provisioned: the launch config then names the default
    // folders) is a different set of files, and must write its own (review NR-2). Records of an older
    // build hold bare relative paths too: the id attributes them the same way, no migration needed.
    std::set<std::string> earlier;
    // This folder's records: the one written now lists all their files, so they go with that write
    // (each holds some 90 KB of the 1 MiB sidecar, which every other Nano record shares).
    std::vector<std::string> superseded;
    {
        // Fails closed: a sidecar that cannot be read now (it was a moment ago, or an earlier
        // table's record is damaged) must not read as "nothing written before", or the files the
        // user deleted would come back. Nothing is written; the next pass looks again.
        std::vector<nanoowned::MigrationRecord> before;
        if (!nanoowned::migrationRecords(m.sidecar, "ra-multitap-", &before)) {
            say(m.sidecar + ": cannot be read, no multitap file written");
            return MultitapRan::kFailed;
        }
        for (const auto& rec : before) {
            if (multitapRecordFolder(rec.id) != folderHash) continue;
            earlier.insert(rec.files.begin(), rec.files.end());
            superseded.push_back(rec.id);
        }
    }
    std::vector<std::string> recorded(earlier.begin(), earlier.end());
    int skippedForever = 0, skippedRetry = 0;
    std::string firstSkipped;
    int fatalErr = 0;
    std::string fatalPath;
    bool more = false;   // stopped at m.maxFiles or m.maxMs with rows left
    struct timespec begun = {};
    clock_gettime(CLOCK_MONOTONIC, &begun);
    // Asked only once a file was written, so every call gets further.
    auto timeUp = [&]() {
        struct timespec now = {};
        clock_gettime(CLOCK_MONOTONIC, &now);
        return (now.tv_sec - begun.tv_sec) * 1000LL + (now.tv_nsec - begun.tv_nsec) / 1000000 >= m.maxMs;
    };
    std::map<std::string, RowFate> badFolders;   // a folder that cannot be made: its rows are skipped, not tried one by one
    for (const auto& g : games->arr) {
        if (!g.isObject()) { unsafe++; continue; }
        const std::string core = g.getString("core"), game = g.getString("game");
        if (!multitapSafeName(core) || !multitapSafeName(game)) { unsafe++; continue; }
        for (int kind = 0; kind < 2; kind++) {
            const njson::Value* kv = g.find(kind ? "options" : "remap");
            if (!kv || !kv->isObject() || kv->obj.empty()) continue;
            bool safe = true;
            for (const auto& e : kv->obj)
                safe = safe && multitapSafeKey(e.first) && e.second.isString() &&
                       multitapSafeValue(e.second.str);
            if (!safe) { unsafe++; continue; }
            const std::string rel = (kind ? "cfg/" : "remap/") + core + "/" + game +
                                    (kind ? ".opt" : ".rmp");
            if (earlier.count(rel)) continue;   // written once; deleted stays deleted
            if ((m.maxFiles > 0 && made >= m.maxFiles) || (m.maxMs > 0 && made > 0 && timeUp())) { more = true; break; }
            const std::string folder = rawPath(m, (kind ? cfgDir : remapDir) + "/" + core);
            const std::string parent = rawPath(m, kind ? cfgDir : remapDir);
            const std::string path = folder + "/" + game + (kind ? ".opt" : ".rmp");
            // A folder that failed for an earlier row of this core fails for the rest of it.
            auto bad = badFolders.find(folder);
            if (bad == badFolders.end()) bad = badFolders.find(parent);
            if (bad != badFolders.end()) {
                (bad->second == RowFate::kForever ? skippedForever : skippedRetry)++;
                continue;
            }
            int err = 0;
            std::string failed = path;   // what err is about
            if (!folders.count(parent)) {
                err = raMakeDirLike(parent);
                if (!err) folders.insert(parent);
                else failed = parent;
            }
            if (!err && !folders.count(folder)) {
                err = raMakeDirLike(folder);
                if (!err) folders.insert(folder);
                else failed = folder;
            }
            // Only where there is no file. A zero-length one counts as none: a file written here
            // whose data a power loss dropped (the batch is flushed once, below, not per file)
            // would otherwise shadow the user's core-level options and remaps with nothing.
            if (!err)
                err = raReplaceFile(
                        path,
                        multitapText(*kv, multitapInherited(folder, core, game,
                                                            kind ? ".opt" : ".rmp")),
                        [](bool exists, const std::string& current) { return !exists || current.empty(); },
                        false);
            if (err == ECANCELED) continue;   // the user's file (or Thimsy's from an earlier run)
            if (err) {
                const RowFate fate = rowFateOf(err);
                if (fate == RowFate::kFatal) {
                    fatalErr = err;
                    fatalPath = failed;
                    break;
                }
                if (failed != path) badFolders[failed] = fate;
                (fate == RowFate::kForever ? skippedForever : skippedRetry)++;
                if (firstSkipped.empty()) firstSkipped = failed + " (" + std::to_string(err) + ")";
                continue;
            }
            made++;
            recorded.push_back(rel);
        }
        if (fatalErr || more) break;
    }
    if (written) *written = made;
    // The batch's one flush, before it is recorded: a record of files a power loss then took would
    // never be looked at again. A folder that cannot be flushed is not an error (the files are whole;
    // only their data may be late), and syncfs flushes the whole volume the folder is on.
    for (const std::string& parent : folders) {
        const int fd = open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) continue;
        syncfs(fd);
        close(fd);
    }
    // A run that stopped or skipped a row it may be able to write later is not recorded as done: what it
    // did write is recorded as a partial record of this folder (so a file the user deletes before the
    // next pass stays deleted: `earlier` takes it), and the next pass writes what is left (existing
    // files are skipped). A shipped table with rows the writer cannot write at all (unsafe) is a build
    // bug: also not recorded, so it is retried and reported rather than silently dropped forever.
    // Each pass writes files the record then holds, so passes end; one that cannot record stops them.
    if (more) {
        if (nanoowned::recordMigration(m.sidecar, id + "-part", recorded, superseded)) return MultitapRan::kPart;
        say("the multitap run could not be recorded");
        return MultitapRan::kFailed;
    }
    if (fatalErr || unsafe > 0 || skippedRetry > 0) {
        if (made > 0) nanoowned::recordMigration(m.sidecar, id + "-part", recorded, superseded);
        if (fatalErr) say(fatalPath + ": could not be written (" + std::to_string(fatalErr) + ")");
        else if (unsafe > 0) say(m.table + ": " + std::to_string(unsafe) + " unsafe multitap rows");
        else say(std::to_string(skippedRetry) + " multitap file(s) could not be written yet, first " + firstSkipped);
        return MultitapRan::kFailed;
    }
    if (!nanoowned::recordMigration(m.sidecar, id, recorded, superseded)) {
        say("the multitap run could not be recorded");
        return MultitapRan::kFailed;
    }
    // Rows this folder can never hold (a FAT or exFAT card does not take "You Don't Know Jack: Mock 2
    // (USA)"): left out, the run recorded, so it is not tried again at every home start.
    if (skippedForever > 0)
        say(std::to_string(skippedForever) + " multitap file(s) this folder cannot hold were left out, first " +
            firstSkipped);
    return MultitapRan::kDone;
}


}  // namespace nanora
}  // namespace android
