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

// The File Explorer's rules that keep a player's files safe (NanoMenuFileExplorer.cpp), without the menu:
// which rows are a whole drive, where a paste goes or why it does not, and deletes on a network share. No
// Android headers, so the host tests run them.
#pragma once

#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "NanoAppFiles.h"  // sdCanon, sdUnder

namespace android {
namespace fexp {

inline std::string baseName(const std::string& p) {
    const size_t sl = p.find_last_of('/');
    return sl == std::string::npos ? p : p.substr(sl + 1);
}
inline std::string parentDir(const std::string& p) {
    const size_t sl = p.find_last_of('/');
    if (sl == std::string::npos) return "";
    return sl == 0 ? std::string("/") : p.substr(0, sl);
}
// Without doubling the slash at the root ("/" + "x" -> "/x").
inline std::string join(const std::string& dir, const std::string& name) {
    return (dir == "/" ? dir : dir + "/") + name;
}

// A folder that holds a whole drive, or several: the internal storage, a card, a network share, what they
// are mounted in, and the folders of the root. Never moved, renamed or deleted: Nano is root on Android,
// and nothing would be left of the drive. By its path alone, so a share that does not answer costs nothing.
inline bool isDriveTop(const std::string& path) {
    std::vector<std::string> parts;
    for (size_t a = 0; a < path.size();) {
        const size_t b = std::min(path.find('/', a), path.size());
        if (b > a) parts.push_back(path.substr(a, b - a));
        a = b + 1;
    }
    const size_t n = parts.size();
    if (n <= 1) return true;                                             // /, /storage, /data, /sdcard
    if (parts[0] == "storage")                                           // <card>, emulated/0, self/primary
        return n == 2 || (n == 3 && (parts[1] == "emulated" || parts[1] == "self"));
    if (parts[0] == "data") return parts[1] == "media" && n <= 3;        // media/0
    if (parts[0] == "mnt") {
        if (n == 2) return true;
        if (parts[1] == "media_rw" || parts[1] == "shares") return n == 3;
        return n <= 4 || (n == 5 && parts[3] == "emulated");             // Android's other views: user/0/<card>, user/0/emulated/0
    }
    return false;
}

// A folder that only holds drives (/storage, /mnt/shares). On Android it is in memory: what is pasted there
// is gone after a restart, and a Move would have deleted the original. Nor is it copied: the drive the
// copy goes to is in it, often by another mount (/storage/<share> for /mnt/shares/<share>), and the copy
// would copy itself until that drive is full. Each drive can be copied by itself.
inline bool holdsDrives(const std::string& dir) { return isDriveTop(join(dir, "x")); }

// The Android folder of a drive, or data in it: emulators keep saves and settings there, so the question
// before a delete says so. By its path alone, as isDriveTop.
inline bool isAndroidFolder(const std::string& path) {
    const std::string up = parentDir(path);
    if (strcasecmp(baseName(path).c_str(), "Android") == 0) return isDriveTop(up);
    return strcasecmp(baseName(path).c_str(), "data") == 0 && strcasecmp(baseName(up).c_str(), "Android") == 0
           && isDriveTop(parentDir(up));
}

// Internal storage's. Nano takes it for that storage being mounted (isLaunchReady), and no game starts
// without it. The player may delete, rename or move it like any other folder: it is made again after that.
inline constexpr const char* kAndroidFolder = "/storage/emulated/0/Android";

// A folder that is there now, and is to be there after an operation too.
class KeptFolder {
public:
    explicit KeptFolder(const char* dir) : mDir(dir), mHad(lstat(dir, &mWas) == 0 && S_ISDIR(mWas.st_mode)) {}
    // Gone since: made again, empty, for the same owner and with the same mode (where the drive has them).
    // Never in the place of something else, nor where there was none before (the storage not mounted yet).
    // false: it is not there.
    bool keep() const {
        struct stat st;
        if (!mHad) return false;
        if (lstat(mDir, &st) == 0) return S_ISDIR(st.st_mode);
        if (errno != ENOENT || mkdir(mDir, 0775) != 0) return false;
        chmod(mDir, mWas.st_mode & 07777);
        if (lchown(mDir, mWas.st_uid, mWas.st_gid) != 0) errno = 0;   // as the drive has it then
        return true;
    }
private:
    const char* const mDir;
    struct stat mWas = {};
    const bool mHad;
};

// The progress window of a copy, a move or a delete, which opens by itself while the player may be pressing
// buttons for what is below it. Times: uptimeMillis; shownMs 0: it did not open that way.
// Not for what is over sooner, as it would only flash up:
inline bool progressDue(int64_t startedMs, int64_t nowMs) { return nowMs - startedMs >= 700; }
// The same for one whose work ends right after it opened.
inline bool progressMayEnd(int64_t shownMs, int64_t nowMs) { return shownMs == 0 || nowMs - shownMs >= 700; }
// The window is gone: whether the player closed it, which cancels. Not when Nano put it away itself with the
// explorer below it (the Power menu, the Quick Menu over a game), nor by a press so soon after it opened that
// it was not for it.
inline bool progressCloseMeant(bool onExplorer, int64_t shownMs, int64_t nowMs) {
    return onExplorer && (shownMs == 0 || nowMs - shownMs >= 500);
}

// A folder whatever its spelling: a share is at /mnt/shares/<name> and, for apps, at /storage/<name>.
struct FolderId {
    dev_t dev = 0;
    ino_t ino = 0;
    bool operator==(const FolderId& o) const { return dev == o.dev && ino == o.ino; }
};
using IdOf = std::function<bool(const std::string& dir, FolderId* out)>;   // false: not a folder, or not known
inline bool folderId(const std::string& dir, FolderId* out) {
    struct stat st;
    if (stat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_ino == 0) return false;
    out->dev = st.st_dev;
    out->ino = st.st_ino;
    return true;
}
// dir, or a folder above it, is the folder `id`. dir has no links in it (realpath).
inline bool inFolder(std::string dir, const FolderId& id, const IdOf& idOf) {
    while (!dir.empty() && dir[0] == '/') {
        FolderId at;
        if (idOf(dir, &at) && at == id) return true;
        if (dir == "/") break;
        dir = parentDir(dir);
    }
    return false;
}

// dst, or with " copy" / " copy N" before its extension while something has the name (a link to nothing
// too), so a paste never lands on another file. Empty when none is free.
inline std::string freeName(const std::string& dst) {
    struct stat st;
    if (lstat(dst.c_str(), &st) != 0) return dst;
    const std::string base = baseName(dst);
    std::string stem = base, ext;
    const size_t dot = base.find_last_of('.');
    if (dot != std::string::npos && dot != 0) { stem = base.substr(0, dot); ext = base.substr(dot); }
    for (int i = 1; i < 1000; i++) {
        char suf[24];
        if (i == 1) snprintf(suf, sizeof(suf), " copy");
        else        snprintf(suf, sizeof(suf), " copy %d", i);
        const std::string cand = join(parentDir(dst), stem + suf + ext);
        if (lstat(cand.c_str(), &st) != 0) return cand;
    }
    return std::string();
}

enum class Paste {
    Ok,
    Gone,         // the source is not there any more
    NotHere,      // to a folder that only holds drives, or such a folder itself
    SameFolder,   // a move to the folder it is in
    IntoItself,   // a folder into itself or below itself: the copy would copy itself until the drive is full
    NoName,
};
// Where a copy or move of src to the folder dir goes (*dst). Asks the drives, so never on the render thread.
// Folders are compared by their real path and by what they are: internal storage, a card or a share is
// reached through several paths, and through links.
inline Paste planPaste(const std::string& src, const std::string& dir, bool move, std::string* dst,
                       const IdOf& idOf = folderId) {
    struct stat st;
    if (holdsDrives(dir)) return Paste::NotHere;
    if (lstat(src.c_str(), &st) != 0) return Paste::Gone;
    const std::string from = parentDir(src), here = sdCanon(dir);
    if (move) {
        FolderId a, b;
        if (here == sdCanon(from) || (idOf(from, &a) && idOf(dir, &b) && a == b)) return Paste::SameFolder;
    }
    if (S_ISDIR(st.st_mode)) {   // a link is copied as a link, so it may go anywhere
        if (holdsDrives(src)) return Paste::NotHere;
        if (sdUnder(here, sdCanon(src))) return Paste::IntoItself;
        char buf[PATH_MAX];
        const std::string real = realpath(dir.c_str(), buf) ? std::string(buf) : dir;
        FolderId id;
        if (idOf(src, &id) && (inFolder(real, id, idOf) || inFolder(here, id, idOf))) return Paste::IntoItself;
    }
    *dst = freeName(join(dir, baseName(src)));
    return dst->empty() ? Paste::NoName : Paste::Ok;
}

// Files deleted on a network share by a worker, as the server may not answer. Starting a game and an edit
// of the share wait for it, as for any file operation, but not for ever: it is given up once no file has
// gone for kShareDeleteStuckMs.
constexpr int64_t kShareDeleteStuckMs = 30000;
struct ShareDelete {
    std::vector<std::string> paths;      // set, with goneMs, before the worker starts
    std::atomic<int64_t> goneMs{0};      // when a file last went (at first: when it started)
    std::atomic<bool> stop{false};       // given up: the files not begun stay
    std::atomic<bool> done{false};
    bool ok = false;                     // every file went; written before done
    std::vector<std::string> gone;       // the ones that went; the same
};
inline void runShareDelete(ShareDelete* job, const std::function<bool(const std::string&)>& remove,
                           const std::function<int64_t()>& nowMs) {
    bool ok = true;
    for (const std::string& p : job->paths) {
        if (job->stop.load()) { ok = false; break; }
        if (!remove(p)) { ok = false; continue; }
        job->goneMs.store(nowMs());
        job->gone.push_back(p);
    }
    job->ok = ok;
    job->done.store(true, std::memory_order_release);
}
// A copy, move or delete with a share in it is given up only once it was cancelled (cancelMs, 0: not) and
// nothing was copied, deleted or taken back (aliveMs: when that last was) for as long.
inline bool cancelStuck(int64_t cancelMs, int64_t aliveMs, int64_t nowMs) {
    return cancelMs != 0 && nowMs - std::max(cancelMs, aliveMs) >= kShareDeleteStuckMs;
}
// A file to delete that is not there although its folder is (another computer was first): that is what the
// player asked for. With the folder gone too the share is not there, and nothing was deleted.
inline bool goneAlready(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) != 0 && errno == ENOENT && stat(parentDir(path).c_str(), &st) == 0;
}
inline bool shareDeleteStuck(const ShareDelete& job, int64_t nowMs) {
    return nowMs - job.goneMs.load() >= kShareDeleteStuckMs;
}

}  // namespace fexp
}  // namespace android
