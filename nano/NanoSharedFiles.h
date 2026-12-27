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

// Files Nano writes, reads and moves in folders that other programs may write too: the games folder,
// a chosen Boxart Folder, an ES-DE folder. Whoever can write there can leave a link under the name
// Nano is about to use, or in a folder's place, so that Nano's own rights carry the write somewhere
// else (ROOT-ORDERS-8). So here:
//   - a new file is made under a temporary name that is removed first and never opened if it is there
//     (O_EXCL), and takes the real name by a rename, which replaces a link and does not follow it. The
//     name is this call's own, as NanoAtomicFile.h's (".<name>.<pid>-<n>.tmp"), so two homes or two
//     threads that save one file at once do not write into one file;
//   - a folder reached through a link is used, as Move to SD card leaves links on purpose, unless the
//     link leads into Nano's and the system's own places (privateRoots) and the path did not say so.
//     The folder is held open, so what was checked is what is written;
//   - only a regular file is read, and none of Nano's own through somebody's link.
// The private places are Linux's (platform/seams/PrivatePlaces.h); on Android no path is under them and
// only the first rule acts. A file in a folder that is only Nano's goes through NanoAtomicFile.h.
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <string>
#include <vector>

#include "platform/seams/PrivatePlaces.h"

namespace nanoshared {

inline std::vector<std::string>& privateRoots() {   // tests add their own
    static std::vector<std::string> roots = nanoseam::privateplaces::roots();
    return roots;
}

inline bool isUnder(const std::string& path, const std::string& root) {
    return path.compare(0, root.size(), root) == 0 && (path.size() == root.size() || path[root.size()] == '/');
}

inline bool isPrivate(const std::string& path) {
    for (const std::string& r : privateRoots()) {
        if (isUnder(path, r)) return true;
    }
    return false;
}

// Whether a path that was asked for may lead to `real`: one that names a private place itself, or
// Nano's own tree (a link into the settings store on Linux) but for internal storage's place in it.
inline bool mayLeadTo(const std::string& asked, const std::string& real) {
    if (!isPrivate(real)) return true;
    if (asked.find("/../") != std::string::npos) return false;
    return isPrivate(asked) || (isUnder(asked, nanoseam::privateplaces::ownTree()) &&
                                !isUnder(asked, nanoseam::privateplaces::sharedInOwnTree()));
}

// Where an open descriptor really is; "" when the kernel does not say.
inline std::string realPathOf(int fd) {
    char name[32], buf[PATH_MAX];
    snprintf(name, sizeof name, "/proc/self/fd/%d", fd);
    const ssize_t n = readlink(name, buf, sizeof buf);
    return n <= 0 || static_cast<size_t>(n) >= sizeof buf ? std::string() : std::string(buf, static_cast<size_t>(n));
}

inline bool checkOpened(const std::string& asked, int* fd) {
    const std::string real = realPathOf(*fd);
    if (!real.empty() && mayLeadTo(asked, real)) return true;
    close(*fd);
    *fd = -1;
    errno = ELOOP;
    return false;
}

// The folder, to use its names through (O_PATH). -1 with errno; ELOOP: a link leads out of bounds.
inline int openFolder(const std::string& dir) {
    int fd = open(dir.c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC);
    if (fd >= 0) checkOpened(dir, &fd);
    return fd;
}

// A regular file to read. -1 with errno; ELOOP as above, EINVAL: something else (a FIFO, a folder).
inline int openRead(const std::string& path) {
    int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        errno = EINVAL;
        return -1;
    }
    checkOpened(path, &fd);
    return fd;
}

inline std::string folderOf(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? "." : slash == 0 ? "/" : path.substr(0, slash);
}
inline std::string nameOf(const std::string& path) { return path.substr(path.find_last_of('/') + 1); }

// A new file under the name itself; what has the name now is removed first. -1 with errno.
inline int createNew(const std::string& path, mode_t mode) {
    const int dir = openFolder(folderOf(path));
    if (dir < 0) return -1;
    unlinkat(dir, nameOf(path).c_str(), 0);
    const int fd = openat(dir, nameOf(path).c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
    const int err = errno;
    close(dir);
    errno = err;
    return fd;
}

// Whether what is written in this folder stays out of Nano's own places; false with errno.
inline bool mayWriteIn(const std::string& dir) {
    const int fd = openFolder(dir);
    if (fd < 0) return false;
    close(fd);
    return true;
}

// A name in the same folder that no other call has: the folder scans and the emulator sync skip it.
inline std::string ownTempName(const std::string& name) {
    static std::atomic<unsigned> counter{0};
    return "." + name + "." + std::to_string(static_cast<long>(getpid())) + "-" + std::to_string(counter.fetch_add(1)) +
           ".tmp";
}

// A file that takes the place of `path` once it is whole. Until commit() the old one stays; without
// it nothing is left behind. With a suffix it is made as `path` + suffix, for one whose growing file
// is looked at; else under this call's own name.
class NewFile {
 public:
    explicit NewFile(const std::string& path, mode_t mode = 0600, const std::string& suffix = std::string())
        : name_(nameOf(path)), tmp_(suffix.empty() ? ownTempName(name_) : name_ + suffix) {
        if (name_.empty()) {
            errno = EISDIR;
            return;
        }
        dir_ = openFolder(folderOf(path));
        if (dir_ < 0) return;
        unlinkat(dir_, tmp_.c_str(), 0);   // an earlier try's, or whatever somebody left there
        fd_ = openat(dir_, tmp_.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
        made_ = fd_ >= 0;
        if (made_) (void)fchmod(fd_, mode);   // whatever the umask; a FAT card has no modes, which is no failure
    }
    ~NewFile() {
        const int err = errno;
        if (fd_ >= 0) close(fd_);
        if (made_) unlinkat(dir_, tmp_.c_str(), 0);
        if (dir_ >= 0) close(dir_);
        errno = err;
    }
    NewFile(const NewFile&) = delete;
    NewFile& operator=(const NewFile&) = delete;

    bool ok() const { return fd_ >= 0; }
    int fd() const { return fd_; }

    bool write(const void* data, size_t size) {
        const char* p = static_cast<const char*>(data);
        while (size > 0) {
            const ssize_t n = ::write(fd_, p, size);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return false;
            p += n;
            size -= static_cast<size_t>(n);
        }
        return true;
    }
    bool write(const std::string& text) { return write(text.data(), text.size()); }

    // sync: on the disk before it takes the name. syncFolder: and the new name too, once this returns
    // (a power off, or a card pulled out, right after).
    bool commit(bool sync, bool syncFolder = false) {
        if (fd_ < 0) return false;
        bool good = !sync || fsync(fd_) == 0;
        good = close(fd_) == 0 && good;
        fd_ = -1;
        if (!good || renameat(dir_, tmp_.c_str(), dir_, name_.c_str()) != 0) return false;
        made_ = false;
        if (syncFolder) {
            const int folder = openat(dir_, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);   // dir_ is O_PATH
            if (folder >= 0) {
                (void)fsync(folder);
                close(folder);
            }
        }
        return true;
    }

 private:
    std::string name_, tmp_;
    int dir_ = -1;
    int fd_ = -1;
    bool made_ = false;
};

// The whole text as `path`. The folder must be there.
inline bool replaceFile(const std::string& path, const std::string& text, mode_t mode, bool sync,
                        bool syncFolder = false) {
    NewFile f(path, mode);
    return f.ok() && f.write(text) && f.commit(sync, syncFolder);
}

inline bool copyFile(const std::string& src, const std::string& dst, mode_t mode = 0600) {
    const int in = openRead(src);
    if (in < 0) return false;
    NewFile out(dst, mode);
    bool good = out.ok();
    std::vector<char> buf(128 * 1024);
    while (good) {
        const ssize_t n = read(in, buf.data(), buf.size());
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) good = false;
        if (n <= 0) break;
        good = out.write(buf.data(), static_cast<size_t>(n));
    }
    close(in);
    return good && out.commit(true);
}

// A rename on one file system, else a copy; the source stays whole on any failure.
inline bool moveFile(const std::string& src, const std::string& dst) {
    const int from = openFolder(folderOf(src));
    if (from < 0) return false;
    const int to = openFolder(folderOf(dst));
    if (to < 0) {
        close(from);
        return false;
    }
    bool good = renameat(from, nameOf(src).c_str(), to, nameOf(dst).c_str()) == 0;
    if (!good && errno == EXDEV) {
        good = copyFile(src, dst);
        if (good) unlinkat(from, nameOf(src).c_str(), 0);
    }
    const int err = errno;
    close(from);
    close(to);
    errno = err;
    return good;
}

}  // namespace nanoshared
