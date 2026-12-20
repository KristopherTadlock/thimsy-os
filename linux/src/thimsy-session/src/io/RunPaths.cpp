// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/RunPaths.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace thimsy {
namespace session {

namespace {

bool fail(std::string* err, const std::string& what, int e) {
    if (err) *err = what + ": " + strerror(e);
    return false;
}

bool refuse(std::string* err, const std::string& what) {
    if (err) *err = what;
    return false;
}

// The folder itself, never what a link in its place names. -1 with errno.
int openDir(const std::string& path) {
    return open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
}

bool onlyOurs(const struct stat& st) {
    return st.st_uid == geteuid() && (st.st_mode & (S_IWGRP | S_IWOTH)) == 0;
}

// A folder only its owner can write, the session's own or the file's user's (Nano's log folder,
// log/nano, is nano's 0700): nobody else can swap a name in it, and the file itself is opened
// without following a link and worked on by descriptor, so its owner swapping it mid-call can
// only substitute another file of their own for the chown to that same owner.
bool onlyOwnerWrites(const struct stat& st, uid_t uid) {
    return (st.st_uid == geteuid() || st.st_uid == uid) && (st.st_mode & (S_IWGRP | S_IWOTH)) == 0;
}

std::string ownerText(const struct stat& st) {
    char mode[8];
    snprintf(mode, sizeof mode, "%04o", static_cast<unsigned>(st.st_mode & 07777));
    return "owner " + std::to_string(st.st_uid) + ", mode " + mode;
}

}  // namespace

bool ownDir(const std::string& path, uid_t uid, gid_t gid, mode_t mode, std::string* err) {
    if (mkdir(path.c_str(), mode) != 0 && errno != EEXIST) return fail(err, "make " + path, errno);
    const int fd = openDir(path);
    if (fd < 0) return fail(err, "open " + path + " as a folder, no link followed", errno);
    struct stat st;
    bool ok = true;
    if (fstat(fd, &st) != 0) {
        ok = fail(err, "stat " + path, errno);
    } else if ((st.st_uid != uid || st.st_gid != gid) && fchown(fd, uid, gid) != 0) {
        ok = fail(err, "chown " + path, errno);
    } else if ((st.st_mode & 07777) != mode && fchmod(fd, mode) != 0) {
        ok = fail(err, "chmod " + path, errno);
    }
    close(fd);
    return ok;
}

bool trustedDir(const std::string& path, bool make, std::string* err) {
    if (make && mkdir(path.c_str(), 0755) != 0 && errno != EEXIST) return fail(err, "make " + path, errno);
    const int fd = openDir(path);
    if (fd < 0) return fail(err, "open " + path + " as a folder, no link followed", errno);
    struct stat st;
    bool ok = true;
    if (fstat(fd, &st) != 0) {
        ok = fail(err, "stat " + path, errno);
    } else if (!onlyOurs(st)) {
        ok = refuse(err, path + " is not the session's own folder (" + ownerText(st) + "), left alone");
    }
    close(fd);
    return ok;
}

bool readRegularIn(const std::string& dir, const std::string& name, size_t max, std::string* text,
                   std::string* err) {
    text->clear();
    if (name.empty() || name.find('/') != std::string::npos) return refuse(err, "not a file name: " + name);
    const int dfd = openDir(dir);
    if (dfd < 0) return fail(err, "open " + dir + " as a folder, no link followed", errno);
    // O_NONBLOCK: a FIFO without a writer opens at once instead of holding the caller.
    const int fd = openat(dfd, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    const int e = errno;
    close(dfd);
    const std::string path = dir + "/" + name;
    if (fd < 0) return fail(err, "open " + path, e);
    struct stat st;
    bool ok = true;
    if (fstat(fd, &st) != 0) {
        ok = fail(err, "stat " + path, errno);
    } else if (!S_ISREG(st.st_mode)) {
        ok = refuse(err, path + " is not a regular file");
    } else if (static_cast<unsigned long long>(st.st_size) > max) {
        ok = refuse(err, path + " is longer than " + std::to_string(max) + " bytes");
    }
    char buf[4096];
    while (ok) {
        const ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) ok = fail(err, "read " + path, errno);
        if (n <= 0) break;
        text->append(buf, static_cast<size_t>(n));
        // It grew while it was read.
        if (text->size() > max) ok = refuse(err, path + " is longer than " + std::to_string(max) + " bytes");
    }
    close(fd);
    if (!ok) text->clear();
    return ok;
}

bool giveFileIn(const std::string& dir, const std::string& name, uid_t uid, gid_t gid, mode_t mode,
                std::string* err) {
    if (name.empty() || name.find('/') != std::string::npos) return refuse(err, "not a file name: " + name);
    const int dfd = openDir(dir);
    if (dfd < 0) return fail(err, "open " + dir + " as a folder, no link followed", errno);
    struct stat ds;
    if (fstat(dfd, &ds) != 0) {
        const int e = errno;
        close(dfd);
        return fail(err, "stat " + dir, e);
    }
    if (!onlyOwnerWrites(ds, uid)) {
        close(dfd);
        return refuse(err, dir + " is not a folder only its owner can write (" + ownerText(ds) + "), " + name +
                               " not made");
    }
    const std::string path = dir + "/" + name;
    // A name planted in the folder (a link, a FIFO, a folder, a hard link
    // to another file, or a regular file of somebody else's renamed in:
    // the folder's owner can rename a root file from a neighbouring
    // folder it may write, e.g. /run/thimsy/props, into log/nano) is
    // dropped and the file remade, once: refusing it would leave that
    // log unmade until the folder is cleared, and the name is the
    // session's to repair in a folder only its owner writes. Dropping a
    // hard link or a renamed file removes only this name; the file keeps
    // its owner and mode, which the descriptor checks below never reach.
    // Ownership is changed only on a file this call created (O_EXCL) or
    // one already uid's: an existing file of another owner's is never
    // handed over, however it got its one name. A second planted name in
    // a row is refused: the owner is swapping names under the session,
    // and no log is worth chasing it.
    for (int attempt = 0; attempt < 2; attempt++) {
        int fd = openat(dfd, name.c_str(),
                        O_WRONLY | O_CREAT | O_EXCL | O_APPEND | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC,
                        mode);
        bool created = fd >= 0;
        if (fd < 0 && errno == EEXIST)
            fd = openat(dfd, name.c_str(), O_WRONLY | O_APPEND | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
        if (fd < 0) {
            const int e = errno;
            // ELOOP a link, ENXIO a FIFO with no reader, EISDIR a folder.
            if (attempt == 0 && (e == ELOOP || e == ENXIO || e == EISDIR) &&
                (unlinkat(dfd, name.c_str(), 0) == 0 || unlinkat(dfd, name.c_str(), AT_REMOVEDIR) == 0))
                continue;
            close(dfd);
            return fail(err, "open " + path, e);
        }
        struct stat st;
        bool ok = true;
        bool planted = false;
        if (fstat(fd, &st) != 0) {
            ok = fail(err, "stat " + path, errno);
        } else if (!S_ISREG(st.st_mode) || st.st_nlink != 1) {
            planted = true;
            ok = refuse(err, path + " is not a regular file with one name");
        } else if (!created && st.st_uid != uid) {
            planted = true;
            ok = refuse(err, path + " is another owner's file, not " + std::to_string(uid) + "'s log");
        } else if ((st.st_uid != uid || st.st_gid != gid) && fchown(fd, uid, gid) != 0) {
            ok = fail(err, "chown " + path, errno);
        } else if ((st.st_mode & 07777) != mode && fchmod(fd, mode) != 0) {
            ok = fail(err, "chmod " + path, errno);
        }
        close(fd);
        if (ok || !planted || attempt == 1) {
            close(dfd);
            return ok;
        }
        if (unlinkat(dfd, name.c_str(), 0) != 0) {
            const int e = errno;
            close(dfd);
            return fail(err, "drop the planted name " + path, e);
        }
    }
    close(dfd);
    return refuse(err, path + " is not a regular file with one name");
}

}  // namespace session
}  // namespace thimsy
