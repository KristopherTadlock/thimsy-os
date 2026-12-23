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

#include "FsCore.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <utility>
#include <vector>

#include "Url.h"

namespace thimsysharefs {

namespace {

// 1 TiB: the size and free space a server that does not say gets (never 0, which programs read as
// "full").
constexpr uint64_t kUnknownSpace = 1ULL << 40;
// A file opened for writing is filled from the server in pieces of this size.
constexpr size_t kDownloadChunk = 1024 * 1024;

bool within(const std::string& path, const std::string& dir) {
    return path.size() > dir.size() && path.compare(0, dir.size(), dir) == 0 && path[dir.size()] == '/';
}

int writeAll(int fd, const char* data, size_t size, uint64_t off) {
    size_t done = 0;
    while (done < size) {
        const ssize_t n = pwrite(fd, data + done, size - done, static_cast<off_t>(off + done));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return -errno;
        if (n == 0) return -EIO;
        done += static_cast<size_t>(n);
    }
    return 0;
}

}  // namespace

FsCore::FsCore(Backend& backend, const FsOptions& options, std::function<int64_t()> clockMs)
    : backend_(backend), o_(options), clock_(std::move(clockMs)), cache_(options.ttlMs) {}

FsCore::~FsCore() {
    for (auto& h : handles_) {
        if (h.second.spool >= 0) close(h.second.spool);
    }
}

void FsCore::fillStat(const Entry& e, struct stat* st) const {
    memset(st, 0, sizeof *st);
    if (e.dir) {
        st->st_mode = S_IFDIR | (o_.readOnly ? 0555 : 0775);
        st->st_nlink = 2;
    } else {
        st->st_mode = S_IFREG | (o_.readOnly ? 0444 : 0664);
        st->st_nlink = 1;
        st->st_size = static_cast<off_t>(e.size);
        st->st_blocks = static_cast<blkcnt_t>((e.size + 511) / 512);
    }
    st->st_uid = o_.uid;
    st->st_gid = o_.gid;
    st->st_blksize = 4096;
    st->st_mtime = e.mtime;
    st->st_atime = e.mtime;
    st->st_ctime = e.mtime;
}

FsCore::Handle* FsCore::handle(uint64_t fh) {
    auto it = handles_.find(fh);
    return it == handles_.end() ? nullptr : &it->second;
}

FsCore::Handle* FsCore::writer(const std::string& path) {
    if (path.empty()) return nullptr;   // a removed file has no name: not another removed one's writer
    for (auto& h : handles_) {
        if (h.second.spool >= 0 && h.second.path == path) return &h.second;
    }
    return nullptr;
}

// What a server answers is kept from when the answer came: a big folder's listing can take longer
// than the cache keeps it, and counted from the request it would have expired on arrival.
int FsCore::lookup(const std::string& path, Entry* out) {
    if (path.empty()) return -ENOENT;   // a file removed while it was open
    switch (cache_.lookup(path, clock_(), out)) {
        case AttrCache::Lookup::Found: return 0;
        case AttrCache::Lookup::Missing: return -ENOENT;
        case AttrCache::Lookup::Unknown: break;
    }
    if (path == "/") {
        const int r = backend_.stat("/", out);
        if (r == 0) {
            out->dir = true;
            cache_.put("/", *out, clock_());
        }
        return r;
    }
    // A folder at a time: the next lookups in it are answered from the listing.
    const std::string dir = parentPath(path);
    std::vector<Entry> list;
    const int r = backend_.list(dir, &list);
    if (r != 0) return r;
    cache_.putListing(dir, list, clock_());
    const std::string name = baseName(path);
    for (const Entry& e : list) {
        if (e.name == name) {
            *out = e;
            return 0;
        }
    }
    return -ENOENT;
}

int FsCore::getattr(const std::string& path, uint64_t fh, struct stat* st) {
    Handle* h = fh != 0 ? handle(fh) : nullptr;
    if (h == nullptr || h->spool < 0) h = writer(path);
    if (h != nullptr && h->spool >= 0) {
        // Being written: what the mount has, not what the server has yet.
        struct stat sp;
        if (fstat(h->spool, &sp) != 0) return -errno;
        Entry e;
        e.name = baseName(path);
        e.size = static_cast<uint64_t>(sp.st_size);
        e.mtime = sp.st_mtime;
        fillStat(e, st);
        return 0;
    }
    Entry e;
    const int r = lookup(path, &e);
    if (r != 0) return r;
    fillStat(e, st);
    return 0;
}

int FsCore::readdir(const std::string& path, std::vector<Entry>* out) {
    if (!cache_.listing(path, clock_(), out)) {
        Entry self;
        int r = lookup(path, &self);
        if (r != 0) return r;
        if (!self.dir) return -ENOTDIR;
        r = backend_.list(path, out);
        if (r != 0) return r;
        cache_.putListing(path, *out, clock_());
    }
    // A new file being written is the mount's before it is the server's.
    for (auto& h : handles_) {
        const Handle& w = h.second;
        if (w.spool < 0 || w.path.empty() || parentPath(w.path) != path) continue;
        const std::string name = baseName(w.path);
        const bool listed =
            std::any_of(out->begin(), out->end(), [&name](const Entry& e) { return e.name == name; });
        if (listed) continue;
        Entry e;
        e.name = name;
        struct stat sp;
        if (fstat(w.spool, &sp) == 0) {
            e.size = static_cast<uint64_t>(sp.st_size);
            e.mtime = sp.st_mtime;
        }
        out->push_back(e);
    }
    return 0;
}

int FsCore::newSpool(int* fd) {
    if (o_.spoolDir.empty()) return -EROFS;
    std::string tmpl = o_.spoolDir + "/write-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    const int f = mkostemp(buf.data(), O_CLOEXEC);
    if (f < 0) return -errno;
    ::unlink(buf.data());   // nothing is left behind, whatever happens to this process (libc's, not ours)
    *fd = f;
    return 0;
}

int FsCore::fetch(const std::string& path, uint64_t off, size_t len, uint64_t* size, std::string* out) {
    out->clear();
    for (;;) {
        std::string part;
        const int r = backend_.read(path, off + out->size(), len - out->size(), &part);
        if (r < 0) return r;
        const bool nothing = part.empty();
        if (out->empty()) {
            *out = std::move(part);
        } else {
            *out += part;
        }
        if (out->size() >= len || off + out->size() >= *size) return 0;
        if (!nothing) continue;   // a server may answer a range in part (RFC 9110, 15.3.7): the rest
        // Nothing where there should be more: a shorter file by now, or a server that fails.
        Entry e;
        const int s = backend_.stat(path, &e);
        if (s != 0) return s;
        cache_.forget(path);
        if (e.dir || off + out->size() < e.size) return -EIO;
        *size = e.size;
        return 0;
    }
}

int FsCore::download(const std::string& path, uint64_t size, int fd) {
    uint64_t off = 0;
    for (;;) {
        std::string data;
        const int r = fetch(path, off, kDownloadChunk, &size, &data);
        if (r < 0) return r;
        if (!data.empty()) {
            const int w = writeAll(fd, data.data(), data.size(), off);
            if (w != 0) return w;
        }
        off += data.size();
        if (data.size() < kDownloadChunk) return 0;
    }
}

int FsCore::open(const std::string& path, int flags, uint64_t* fh) {
    const int access = flags & O_ACCMODE;
    const bool writing = access != O_RDONLY || (flags & O_TRUNC) != 0;
    int r = 0;
    // Another handle writing it first sends what it has, so this one starts from that, reading or
    // writing. A new file not sent yet exists only in its writer's spool: once its attributes left
    // the cache, the server's listing would not have it (CU-WEBDAV-15).
    if (Handle* w = writer(path)) {
        if (w->dirty) {
            r = send(*w);
            if (r != 0) return r;
        }
    }
    Entry e;
    r = lookup(path, &e);
    if (r != 0) return r;
    if (e.dir) return -EISDIR;   // folders are opened with opendir, which libfuse answers itself
    Handle h;
    h.path = path;
    h.size = e.size;
    if (writing) {
        if (o_.readOnly) return -EROFS;
        r = newSpool(&h.spool);
        if (r != 0) return r;
        if ((flags & O_TRUNC) != 0) {
            h.dirty = true;
        } else {
            r = download(path, e.size, h.spool);
            if (r != 0) {
                close(h.spool);
                return r;
            }
        }
    }
    *fh = nextFh_++;
    handles_[*fh] = std::move(h);
    return 0;
}

int FsCore::create(const std::string& path, uint64_t* fh) {
    if (o_.readOnly) return -EROFS;
    Handle h;
    h.path = path;
    const int r = newSpool(&h.spool);
    if (r != 0) return r;
    h.dirty = true;   // an empty file is still sent
    h.unsent = true;
    *fh = nextFh_++;
    handles_[*fh] = std::move(h);
    cache_.forget(path);
    Entry e;
    e.name = baseName(path);
    e.mtime = time(nullptr);
    cache_.put(path, e, clock_());
    return 0;
}

int FsCore::read(uint64_t fh, char* buf, size_t size, uint64_t off) {
    Handle* h = handle(fh);
    if (h == nullptr) return -EBADF;
    if (h->spool >= 0) {
        const ssize_t n = pread(h->spool, buf, size, static_cast<off_t>(off));
        return n < 0 ? -errno : static_cast<int>(n);
    }
    const uint64_t bufEnd = h->bufStart + h->buf.size();
    const bool inBuffer = h->bufValid && off >= h->bufStart && (off + size <= bufEnd || (h->bufAtEnd && off <= bufEnd));
    if (!inBuffer) {
        if (h->path.empty()) return -ENOENT;   // removed while open (an empty path is the share's folder)
        const size_t want = std::max(size, o_.readAhead);
        std::string data;
        const int r = fetch(h->path, off, want, &h->size, &data);
        if (r < 0) {
            h->bufValid = false;
            return r;
        }
        h->buf = std::move(data);
        h->bufStart = off;
        h->bufValid = true;
        h->bufAtEnd = h->buf.size() < want;
    }
    const uint64_t from = off - h->bufStart;
    if (from >= h->buf.size()) return 0;
    const size_t n = std::min(size, static_cast<size_t>(h->buf.size() - from));
    memcpy(buf, h->buf.data() + from, n);
    return static_cast<int>(n);
}

int FsCore::write(uint64_t fh, const char* buf, size_t size, uint64_t off) {
    Handle* h = handle(fh);
    if (h == nullptr || h->spool < 0) return -EBADF;
    const int r = writeAll(h->spool, buf, size, off);
    if (r != 0) return r;
    h->dirty = true;
    return static_cast<int>(size);
}

int FsCore::truncate(const std::string& path, uint64_t size, uint64_t fh) {
    if (o_.readOnly) return -EROFS;
    Handle* h = fh != 0 ? handle(fh) : nullptr;
    if (h == nullptr || h->spool < 0) h = writer(path);
    if (h != nullptr && h->spool >= 0) {
        if (ftruncate(h->spool, static_cast<off_t>(size)) != 0) return -errno;
        h->dirty = true;
        return 0;
    }
    Entry e;
    int r = lookup(path, &e);
    if (r != 0) return r;
    if (e.dir) return -EISDIR;
    int fd = -1;
    r = newSpool(&fd);
    if (r != 0) return r;
    if (size > 0) r = download(path, e.size, fd);
    if (r == 0 && ftruncate(fd, static_cast<off_t>(size)) != 0) r = -errno;
    if (r == 0) r = backend_.upload(path, fd, size);
    close(fd);
    if (r == 0) noteWritten(path, size);
    return r;
}

void FsCore::noteWritten(const std::string& path, uint64_t size) {
    cache_.forget(path);
    Entry e;
    e.name = baseName(path);
    e.size = size;
    e.mtime = time(nullptr);
    cache_.put(path, e, clock_());
    spaceKnown_ = false;
}

int FsCore::send(Handle& h) {
    if (h.path.empty()) {   // removed while open: nothing to send
        h.dirty = false;
        return 0;
    }
    struct stat sp;
    if (fstat(h.spool, &sp) != 0) return -errno;
    const uint64_t size = static_cast<uint64_t>(sp.st_size);
    const int r = backend_.upload(h.path, h.spool, size);
    if (r != 0) return r;
    h.dirty = false;
    h.unsent = false;
    noteWritten(h.path, size);
    return 0;
}

int FsCore::flush(uint64_t fh) {
    Handle* h = handle(fh);
    if (h == nullptr) return -EBADF;
    if (h->spool >= 0 && h->dirty) return send(*h);
    return 0;
}

int FsCore::release(uint64_t fh) {
    auto it = handles_.find(fh);
    if (it == handles_.end()) return -EBADF;
    int r = 0;
    if (it->second.spool >= 0) {
        if (it->second.dirty) r = send(it->second);
        close(it->second.spool);
    }
    handles_.erase(it);
    return r;
}

int FsCore::mkdir(const std::string& path) {
    if (o_.readOnly) return -EROFS;
    Entry e;
    const int found = lookup(path, &e);
    if (found == 0) return -EEXIST;
    if (found != -ENOENT) return found;
    const int r = backend_.makeDir(path);
    if (r != 0) return r;
    cache_.forget(path);
    Entry d;
    d.name = baseName(path);
    d.dir = true;
    d.mtime = time(nullptr);
    cache_.put(path, d, clock_());
    return 0;
}

int FsCore::unlink(const std::string& path) {
    if (o_.readOnly) return -EROFS;
    // A new file not sent yet exists only here: the server would refuse to remove it.
    const Handle* w = writer(path);
    if (w != nullptr && w->unsent) {
        for (auto& h : handles_) {
            if (h.second.path == path) h.second.path.clear();
        }
        cache_.forget(path);
        return 0;
    }
    Entry e;
    int r = lookup(path, &e);
    if (r != 0) return r;
    if (e.dir) return -EISDIR;
    r = backend_.removeFile(path);
    if (r != 0 && r != -ENOENT) return r;
    for (auto& h : handles_) {
        if (h.second.path == path) h.second.path.clear();
    }
    cache_.forget(path);
    return r;
}

int FsCore::rmdir(const std::string& path) {
    if (o_.readOnly) return -EROFS;
    if (path == "/") return -EBUSY;
    Entry e;
    int r = lookup(path, &e);
    if (r != 0) return r;
    if (!e.dir) return -ENOTDIR;
    if (e.link) {
        // Only the link goes, whatever is in the folder it points to.
        r = backend_.removeFile(path);
        if (r != 0) return r;
        cache_.forget(path);
        return 0;
    }
    // Asked of the server, not the cache: a WebDAV DELETE takes everything in the folder.
    std::vector<Entry> inside;
    r = backend_.list(path, &inside);
    if (r != 0) return r;
    if (!inside.empty()) return -ENOTEMPTY;
    r = backend_.removeDir(path);
    if (r != 0) return r;
    cache_.forget(path);
    return 0;
}

int FsCore::rename(const std::string& from, const std::string& to, unsigned flags) {
    if (o_.readOnly) return -EROFS;
    if ((flags & kRenameExchange) != 0 || (flags & ~kRenameNoReplace) != 0) return -EINVAL;
    if (from == "/" || to == "/") return -EBUSY;
    if (within(to, from)) return -EINVAL;   // a folder into itself
    const bool noReplace = (flags & kRenameNoReplace) != 0;
    // A file still being written goes to the server first, so there is something to rename.
    if (Handle* w = writer(from)) {
        if (w->dirty) {
            const int s = send(*w);
            if (s != 0) return s;
        }
    }
    Entry src;
    int r = lookup(from, &src);
    if (r != 0) return r;
    Entry dst;
    const int d = lookup(to, &dst);
    if (d == 0) {
        if (noReplace) return -EEXIST;
        if (src.dir && !dst.dir) return -ENOTDIR;
        if (!src.dir && dst.dir) return -EISDIR;
        if (dst.dir) {
            std::vector<Entry> inside;
            r = backend_.list(to, &inside);
            if (r != 0) return r;
            if (!inside.empty()) return -ENOTEMPTY;
        }
    } else if (d != -ENOENT) {
        return d;
    }
    r = backend_.rename(from, to, src.dir, !noReplace);
    if (r != 0) return r;
    cache_.forget(from);
    cache_.forget(to);
    for (auto& h : handles_) {
        std::string& p = h.second.path;
        if (p == from) {
            p = to;
        } else if (src.dir && within(p, from)) {
            p = to + p.substr(from.size());
        }
    }
    return 0;
}

int FsCore::statfs(uint64_t* total, uint64_t* available) {
    const int64_t now = clock_();
    if (!spaceKnown_ || now >= spaceExpires_) {
        uint64_t t = 0;
        uint64_t a = 0;
        if (backend_.space(&t, &a) == 0 && t > 0) {
            total_ = t;
            available_ = std::min(a, t);
        } else {
            total_ = kUnknownSpace;
            available_ = kUnknownSpace;
        }
        spaceKnown_ = true;
        spaceExpires_ = now + o_.spaceTtlMs;
    }
    *total = total_;
    *available = available_;
    return 0;
}

}  // namespace thimsysharefs
