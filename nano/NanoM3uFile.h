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

// Reads the player's .m3u playlists and writes changes into them. Never on the render thread: the file may
// be on a slow card or on a network share.
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

#include "NanoM3u.h"
#include "NanoSharedFiles.h"

namespace android {
namespace nanom3u {

constexpr off_t kMaxFile = (off_t)8 << 20;

// The whole file, with what it was (*st) and where it really is (*real). 0 or the errno.
inline int readFile(const std::string& path, std::string* text, struct stat* st, std::string* real) {
    const int fd = nanoshared::openRead(path);
    if (fd < 0) return errno;
    int err = 0;
    text->clear();
    if (fstat(fd, st) != 0) err = errno;
    else if (st->st_size > kMaxFile) err = EFBIG;
    char buf[16384];
    while (err == 0) {
        const ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) err = errno;
        if (n <= 0) break;
        text->append(buf, (size_t)n);
        if ((off_t)text->size() > kMaxFile) err = EFBIG;
    }
    *real = nanoshared::realPathOf(fd);
    close(fd);
    return err;
}

// The mode of a file whose owner or group could not be kept: who had the old one as its owner or through
// its group reads and writes the new one through its group, or else as anybody.
inline mode_t modeWithout(mode_t was, bool ownerKept, bool groupKept) {
    const mode_t lost = (ownerKept ? 0u : (was >> 6) & 06u) | (groupKept ? 0u : (was >> 3) & 06u);
    return (was & 0777) | (groupKept ? lost << 3 : lost);
}

// Whether something is mounted at dir: an empty folder for a card that is out is on the device itself.
inline bool isMounted(const std::string& dir) {
    struct stat at, above;
    return stat(dir.c_str(), &at) == 0 && stat((dir + "/..").c_str(), &above) == 0 && at.st_dev != above.st_dev;
}

// The file of a playlist made in Nano, in its folder on the card (kCardFolder), with these changes. Only the two
// folders below the card itself are made. 0 or the errno.
inline int makeFile(const std::string& path, const std::vector<Edit>& edits, std::vector<Edit>* left,
                    const std::function<bool(const std::string&)>& mounted = isMounted) {
    const std::string dir = folderOf(path), folder = kCardFolder;
    if (!inCardFolder(path)) return ENOENT;
    const std::string card = dir.substr(0, dir.size() - folder.size() - 1);
    if (!mounted(card)) return ENXIO;
    for (size_t at = 0; at < folder.size(); at++) {
        if (folder[at] != '/') continue;
        const std::string made = card + "/" + folder.substr(0, at);
        struct stat st;
        if (mkdir(made.c_str(), 0775) != 0 && errno != EEXIST) return errno;
        if (lstat(made.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return ENOTDIR;   // a link leads elsewhere
    }
    Playlist list("#EXTM3U\n", path);
    *left = list.applyAll(edits);
    return nanoshared::replaceFile(path, list.text(), 0664, true, true) ? 0 : (errno != 0 ? errno : EIO);
}

// Makes the changes in the file as it is now, not as the last scan saw it. The old file stays until the
// new one is whole and on the disk; the new one has its owner and mode, and a link to a playlist stays a
// link. 0, also when there was nothing to change, or the errno, with the file as it was. *left: the
// changes the file cannot hold, which do not keep the others out of it. beforeCheck is for the tests:
// what another program does while the new file goes to the disk. A file that is not there is made only for a
// playlist made in Nano (Edit::Kind::Make), never one that was deleted; mounted is for the tests too.
inline int writeEdits(const std::string& path, const std::vector<Edit>& edits, std::vector<Edit>* left,
                      const std::function<void()>& beforeCheck = nullptr,
                      const std::function<bool(const std::string&)>& mounted = isMounted) {
    for (int tries = 0; tries < 3; tries++) {
        std::string text, real;
        struct stat was = {};
        if (const int err = readFile(path, &text, &was, &real)) {
            const bool make = err == ENOENT && std::any_of(edits.begin(), edits.end(), [](const Edit& e) {
                return e.kind == Edit::Kind::Make;
            });
            return make ? makeFile(path, edits, left, mounted) : err;
        }
        if (real.empty()) return EIO;
        Playlist list(text, path);
        *left = list.applyAll(edits);
        const std::string now = list.text();
        if (now == text) return 0;

        nanoshared::NewFile f(real, was.st_mode & 0777);
        if (!f.ok()) return errno;
        struct stat made;
        if (fstat(f.fd(), &made) != 0) return errno;
        // Another owner would lock out the program that made the playlist. Without root (Linux) no file can
        // be given away, and an NFS share shows the server's owners: the mode lets the old one in then.
        if ((made.st_uid != was.st_uid || made.st_gid != was.st_gid) && fchown(f.fd(), was.st_uid, was.st_gid) != 0) {
            if (errno != EPERM || geteuid() == 0) return errno;
            const bool group = made.st_gid == was.st_gid || fchown(f.fd(), (uid_t)-1, was.st_gid) == 0;
            if (fchmod(f.fd(), modeWithout(was.st_mode, made.st_uid == was.st_uid, group)) != 0) return errno;
        }
        // To the disk before the look at the old file: on a slow card or a share that takes seconds, and
        // only the rename may come between the look and the new file.
        if (!f.write(now) || fsync(f.fd()) != 0) return errno != 0 ? errno : EIO;
        if (beforeCheck) beforeCheck();
        struct stat cur;
        if (stat(real.c_str(), &cur) != 0) return errno;   // deleted meanwhile: it stays deleted
        if (cur.st_size != was.st_size || cur.st_mtim.tv_sec != was.st_mtim.tv_sec ||
            cur.st_mtim.tv_nsec != was.st_mtim.tv_nsec)
            continue;   // another program wrote it meanwhile: its changes count too
        return f.commit(false, true) ? 0 : (errno != 0 ? errno : EIO);
    }
    return EBUSY;
}

// Deletes the playlist's file for good, never a folder. 0 when it is gone, or the errno.
inline int removeFile(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return errno == ENOENT ? 0 : errno;
    if (S_ISDIR(st.st_mode)) return EISDIR;
    return (unlink(path.c_str()) == 0 || errno == ENOENT) ? 0 : errno;
}

}  // namespace nanom3u
}  // namespace android
