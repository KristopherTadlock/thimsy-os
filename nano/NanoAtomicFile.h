/*
 * Copyright (C) 2026 GammaOS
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

// Replacing a whole file safely, for every file Nano owns, on both builds: a temporary file in the same
// folder, synced, then renamed over the target, so a reader (the other Nano process too) and a power cut
// see the old file or the new one, never a part. Header only, plain POSIX, no platform call.
//
// The temporary file is this call's own (".<name>.<pid>-<n>.tmp", made new and never through a link), so
// the home and the overlay, or two threads, that save the same file at once do not write into one file.
// A leading dot and ".tmp" are what the folder scans and the emulator sync skip.
//
// Not for an emulator's own settings (NanoProvisionFile.h, NanoRaConfig.h: their owner, links and
// changes made meanwhile matter there). Linux's own programs use libthimsy's atomic_file.h.
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <atomic>
#include <string>

namespace android {
namespace atomicfile {

enum class Sync {
    None,     // a file that can be made again, or is on a tmpfs
    File,     // after a power cut the target is whole: the old text or the new
    Folder,   // and the new text is there once this returns (a power off right after)
};

// The call's own temporary file beside path, new and open for writing (its name in *tmp); -1 with errno.
inline int openTemp(const std::string& path, std::string* tmp) {
    static std::atomic<unsigned> counter{0};
    const size_t slash = path.find_last_of('/');
    const std::string dir = slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
    *tmp = dir + "." + path.substr(dir.size()) + "." + std::to_string((long)getpid()) + "-" +
           std::to_string(counter.fetch_add(1)) + ".tmp";
    unlink(tmp->c_str());   // an earlier process's of the same pid
    return open(tmp->c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
}

// Puts text in path with this mode (whatever the umask). false on any failure, with errno set: the
// target is then as it was and nothing is left behind. Sync::File and Folder wait for the disk.
inline bool writeFile(const std::string& path, const std::string& text, mode_t mode = 0644,
                      Sync sync = Sync::File) {
    std::string tmp;
    const int fd = openTemp(path, &tmp);
    if (fd < 0) return false;
    int err = 0;
    for (size_t off = 0; err == 0 && off < text.size();) {
        const ssize_t n = write(fd, text.data() + off, text.size() - off);
        if (n > 0) off += (size_t)n;
        else if (n == 0) err = EIO;
        else if (errno != EINTR) err = errno;
    }
    // A FAT card has no modes: refused there, which is no failure.
    (void)fchmod(fd, mode);
    if (err == 0 && sync != Sync::None && fsync(fd) != 0) err = errno;
    if (close(fd) != 0 && err == 0) err = errno;
    if (err == 0 && rename(tmp.c_str(), path.c_str()) != 0) err = errno;
    if (err != 0) {
        unlink(tmp.c_str());
        errno = err;
        return false;
    }
    if (sync == Sync::Folder) {
        const size_t slash = path.find_last_of('/');
        const std::string dir = slash == std::string::npos ? std::string(".") : path.substr(0, slash + 1);
        const int dfd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dfd >= 0) {
            (void)fsync(dfd);
            close(dfd);
        }
    }
    return true;
}

// Copies the regular file src over dst the same way, synced. false on any failure, with errno set (EINVAL:
// src is no regular file); dst is then as it was.
inline bool copyFile(const std::string& src, const std::string& dst, mode_t mode = 0644) {
    const int in = open(src.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);   // a FIFO answers at once
    if (in < 0) return false;
    struct stat st;
    std::string tmp;
    int err = fstat(in, &st) != 0 ? errno : !S_ISREG(st.st_mode) ? EINVAL : 0;
    const int out = err == 0 ? openTemp(dst, &tmp) : -1;
    if (err == 0 && out < 0) err = errno;
    if (err != 0) {
        close(in);
        errno = err;
        return false;
    }
    std::string buf(128 * 1024, '\0');
    while (err == 0) {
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
    }
    close(in);
    (void)fchmod(out, mode);
    if (err == 0 && fsync(out) != 0) err = errno;
    if (close(out) != 0 && err == 0) err = errno;
    if (err == 0 && rename(tmp.c_str(), dst.c_str()) != 0) err = errno;
    if (err == 0) return true;
    unlink(tmp.c_str());
    errno = err;
    return false;
}

}  // namespace atomicfile
}  // namespace android
