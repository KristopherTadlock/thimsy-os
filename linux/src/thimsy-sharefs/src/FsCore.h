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

// The file system the mount shows, over a Backend (README.md, "What the mount does"). FuseGlue.cpp
// hands libfuse's calls here; this file has no libfuse in it, so the host tests drive it with a
// fake Backend.
//
//   - Attributes and listings come from AttrCache (10 s), filled a folder at a time.
//   - Files are nano's and group library's (--gid; games and apps are in it): 0664, folders 0775 (the kernel checks them: default_permissions). A
//     read-only share refuses every change with EROFS (the mount is read-only too).
//   - Reading: one request per 256 KiB read ahead, per open file, so a sequential read (a game,
//     a video) costs a request per 256 KiB, not one per kernel read. An answer shorter than asked
//     is the file's end only where its size says so (fetch): a copy, or a file filled to be changed
//     and sent back, never ends early without an error.
//   - Writing: a file opened for writing is kept in an unlinked file in the spool folder (the
//     data partition), filled from the server first unless it is truncated, and sent whole when it
//     is flushed (close, fsync). A last send (release) that finds no server is tried again for some
//     seconds: after it the content is gone, and not every program looks at what close() says. The
//     spool leaves the data partition some room; a file one of whose writes was refused is not sent.
//     A new file exists for the mount from its creation and on the server from its first flush. So a
//     temporary file written and renamed over the old one, as ES-DE and Nano save, works: the rename
//     replaces the target (WebDAV's Overwrite: T; FTP deletes the target and renames again when the
//     server refuses to replace it). What was open under the replaced name is a removed file from then
//     on: it neither writes over the new one nor reads it.
//   - Removing a folder that is not empty is refused (ENOTEMPTY), as POSIX says: WebDAV's DELETE
//     would take its contents. A file in it that is still being written counts.
//   - chmod, chown and utimens succeed and change nothing (the servers keep no such thing), so
//     programs that copy with attributes do not fail.
// One thread (libfuse's single-threaded loop), so nothing here locks.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "AttrCache.h"
#include "Backend.h"

namespace thimsysharefs {

struct FsOptions {
    bool readOnly = false;
    std::string spoolDir;
    uid_t uid = 0;              // who the files belong to (the client's own user, nano)
    gid_t gid = 0;
    size_t readAhead = 256 * 1024;
    int64_t ttlMs = 10000;
    int64_t spaceTtlMs = 30000;
    // The tests' own; unset, the client sleeps and asks the spool's partition.
    std::function<void(int64_t ms)> pause;
    std::function<uint64_t(uint64_t* total)> spoolFree;   // bytes, and the partition's size
};

// What the spool leaves free on the data partition, where settings and saves are, by its size: a
// quarter, 128 MiB at most. The partition has 128 MiB (CU-ONE-COPY), of which
// about 91 are free on a new card, so about 62 are the spool's.
constexpr uint64_t spoolKeeps(uint64_t total) {
    return total / 4 < (128ull << 20) ? total / 4 : 128ull << 20;
}

// Linux's renameat2 flags (FUSE passes them through).
constexpr unsigned kRenameNoReplace = 1;
constexpr unsigned kRenameExchange = 2;

class FsCore {
 public:
    // clockMs: a monotonic clock in milliseconds (the tests' fake one).
    FsCore(Backend& backend, const FsOptions& options, std::function<int64_t()> clockMs);
    ~FsCore();
    FsCore(const FsCore&) = delete;
    FsCore& operator=(const FsCore&) = delete;

    // Each returns 0 (read and write: the byte count) or a negative errno. fh 0 is "no handle".
    int getattr(const std::string& path, uint64_t fh, struct stat* st);
    int readdir(const std::string& path, std::vector<Entry>* out);
    int open(const std::string& path, int flags, uint64_t* fh);
    int create(const std::string& path, uint64_t* fh);
    int read(uint64_t fh, char* buf, size_t size, uint64_t off);
    int write(uint64_t fh, const char* buf, size_t size, uint64_t off);
    int truncate(const std::string& path, uint64_t size, uint64_t fh);
    int flush(uint64_t fh);
    int release(uint64_t fh);
    int mkdir(const std::string& path);
    int unlink(const std::string& path);
    int rmdir(const std::string& path);
    int rename(const std::string& from, const std::string& to, unsigned flags);
    // total and available bytes; never 0 when the server does not say (1 TiB stands in).
    int statfs(uint64_t* total, uint64_t* available);

    void fillStat(const Entry& e, struct stat* st) const;
    size_t openHandles() const { return handles_.size(); }

 private:
    // A save is never refused for the room other programs are to have: only what is bigger asks.
    static constexpr uint64_t kSmallSpool = 16ull << 20;

    struct Handle {
        std::string path;
        int spool = -1;          // a file opened for writing: its content
        bool dirty = false;      // changed since it was last sent
        bool unsent = false;     // made here and never sent whole: the server had no such file
        bool tried = false;      // a send failed: of an unsent file the server may have a part
        bool link = false;       // the server's file is a link: written through, never replaced
        uint64_t roomTo = kSmallSpool;   // the spool may grow to here without a look at the free space
        int broken = 0;          // a write that failed (a full partition): what the spool has is not the
                                 // program's file, and is not sent
        uint64_t lostFrom = 0;   // with broken: from where on
        uint64_t content = 0;    // another number after every change
        uint64_t size = 0;       // reading: the file's size, as last heard
        uint64_t bufStart = 0;   // reading: what was read ahead
        std::string buf;
        bool bufValid = false;
        bool bufAtEnd = false;   // buf ends where the file does
    };

    int lookup(const std::string& path, Entry* out);
    int newSpool(int* fd);
    // Reads len bytes at off into *out, fewer only at the file's end. *size is its size as last
    // heard; when the server gives nothing before that, it is asked for the size again (the file
    // may be shorter by now) and *size updated, or the read fails (EIO).
    int fetch(const std::string& path, uint64_t off, size_t len, uint64_t* size, std::string* out);
    // Fills a spool from the server's file, size bytes long as last heard, with its first most bytes.
    int download(const std::string& path, uint64_t size, uint64_t most, int fd, uint64_t* roomTo);
    // Whether the spool may grow to end bytes (0, or ENOSPC); *roomTo moves on.
    int spoolRoom(int fd, uint64_t end, uint64_t* roomTo) const;
    int spoolWrite(int fd, const char* data, size_t size, uint64_t off, uint64_t* roomTo) const;
    // -errno and nothing sent when a write to it failed: the server keeps what it has.
    int send(Handle& h);
    // send, for a handle that is going away: tried again for some seconds.
    int sendAtLast(Handle& h);
    Handle* handle(uint64_t fh);
    // The open handle writing path, if any.
    Handle* writer(const std::string& path);
    // Whether a file somewhere in the folder is open for writing and not on the server as it is.
    bool writingIn(const std::string& dir) const;
    // The file at path is gone from there: its open handles keep what they have, without a name.
    void detach(const std::string& path);
    void noteWritten(const std::string& path, uint64_t size, bool link);

    Backend& backend_;
    FsOptions o_;
    std::function<int64_t()> clock_;
    AttrCache cache_;
    std::map<uint64_t, Handle> handles_;
    uint64_t nextFh_ = 1;
    uint64_t contents_ = 0;       // Handle::content's last number
    bool waitedInVain_ = false;   // no send has worked since a last one was given up
    bool spaceHeard_ = false;     // total_ and available_ are the server's
    int64_t spaceExpires_ = 0;    // 0: ask at the next look
    uint64_t total_ = 0;
    uint64_t available_ = 0;
};

}  // namespace thimsysharefs
