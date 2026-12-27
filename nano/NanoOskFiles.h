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

// The keyboard bridge's text files (NanoMenuOverlay.cpp, overlayOskPoll): the field's text in, the
// typed text out and the live copy. The folder belongs to the program that asked for the keyboard, or
// is one it may write, so nothing in it is trusted: a name is opened without following a link and
// without waiting (a FIFO), only a regular file is read, up to a limit, and a file is written under a
// new name and renamed over the old one, so whatever stood there is replaced and never written
// through.
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

namespace nanoosk {

constexpr size_t kMaxTextBytes = 1u << 20;

inline int openFolder(const std::string& dir) {
    return dir.empty() ? -1 : open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
}

// False with errno (EINVAL: not a regular file; EFBIG: over kMaxTextBytes); *out is then empty.
inline bool readText(const std::string& dir, const char* name, std::string* out) {
    out->clear();
    const int d = openFolder(dir);
    if (d < 0) return false;
    const int fd = openat(d, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    int err = errno;
    close(d);
    if (fd < 0) {
        errno = err;
        return false;
    }
    struct stat st;
    err = 0;
    if (fstat(fd, &st) != 0) {
        err = errno;
    } else if (!S_ISREG(st.st_mode)) {
        err = EINVAL;
    }
    char buf[8192];
    while (err == 0) {
        const ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) err = errno;
        if (n <= 0) break;
        if (out->size() + static_cast<size_t>(n) > kMaxTextBytes) {
            err = EFBIG;
            break;
        }
        out->append(buf, static_cast<size_t>(n));
    }
    close(fd);
    if (err == 0) return true;
    out->clear();
    errno = err;
    return false;
}

// The text on disk before it returns, so a reader told of it finds it whole. A folder whose group
// gets its files (setgid: Linux's bridge, where the text may be a password) keeps them to that group;
// in any other the asking app reads a file that is not its own, so everyone may.
inline bool writeText(const std::string& dir, const char* name, const std::string& text) {
    const int d = openFolder(dir);
    if (d < 0) return false;
    struct stat st;
    const bool shared = fstat(d, &st) == 0 && (st.st_mode & S_ISGID) != 0;
    const std::string tmp = std::string(name) + ".tmp";
    int err = 0;
    unlinkat(d, tmp.c_str(), 0);   // what an earlier write or anyone else left
    const int fd = openat(d, tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        err = errno;
        close(d);
        errno = err;
        return false;
    }
    size_t at = 0;
    while (err == 0 && at < text.size()) {
        const ssize_t n = write(fd, text.data() + at, text.size() - at);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) {
            err = errno;
        } else {
            at += static_cast<size_t>(n);
        }
    }
    if (err == 0 && (fchmod(fd, shared ? 0640 : 0644) != 0 || fsync(fd) != 0)) err = errno;
    close(fd);
    if (err == 0 && renameat(d, tmp.c_str(), d, name) != 0) err = errno;
    if (err != 0) unlinkat(d, tmp.c_str(), 0);
    close(d);
    errno = err;
    return err == 0;
}

// The name itself goes, whatever it is; never what it points to.
inline void removeText(const std::string& dir, const char* name) {
    const int d = openFolder(dir);
    if (d < 0) return;
    unlinkat(d, name, 0);
    close(d);
}

// The field's text, read once: it may be a password, so the file is gone after this, read or not.
// errno is readText's.
inline bool takeText(const std::string& dir, const char* name, std::string* out) {
    const bool ok = readText(dir, name, out);
    const int err = errno;
    removeText(dir, name);
    errno = err;
    return ok;
}

}  // namespace nanoosk
