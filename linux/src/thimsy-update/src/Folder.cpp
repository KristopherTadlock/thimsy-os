// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "Folder.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace thimsy {
namespace update {
namespace {

constexpr char kNewMagic[] = "THIMNEW1";
constexpr size_t kHeadFixed = 24;

bool failErrno(std::string* err, const std::string& what) {
    if (err) *err = what + ": " + strerror(errno);
    return false;
}

uint32_t get32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
void put32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

uint64_t roundUp(uint64_t n) { return (n + kBlockBytes - 1) / kBlockBytes * kBlockBytes; }

}  // namespace

Folder::~Folder() {
    if (fd_ >= 0) close(fd_);
}

bool Folder::open(const std::string& drive, bool create, std::string* err) {
    if (fd_ >= 0) close(fd_);
    path_ = drive;
    fd_ = ::open(drive.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd_ < 0) return failErrno(err, "cannot open " + drive);
    const std::string names = std::string(kUpdateFolder) + "/";
    for (size_t at = 0; at < names.size();) {
        const size_t slash = names.find('/', at);
        const std::string name = names.substr(at, slash - at);
        at = slash + 1;
        path_ += "/" + name;
        if (create && mkdirat(fd_, name.c_str(), 0755) != 0 && errno != EEXIST) {
            const bool r = failErrno(err, "cannot make " + path_);
            close(fd_);
            fd_ = -1;
            return r;
        }
        const int next = openat(fd_, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (next < 0) failErrno(err, "cannot open " + path_);
        close(fd_);
        fd_ = next;
        if (fd_ < 0) return false;
    }
    return true;
}

std::unique_ptr<Disk> Folder::read(const std::string& name, std::string* err) const {
    const std::string path = path_ + "/" + name;
    const int fd = fd_ < 0 ? -1 : openat(fd_, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        failErrno(err, "cannot open " + path);
        return nullptr;
    }
    std::unique_ptr<Disk> d(new Disk);
    if (!d->adopt(fd, path, false, err)) return nullptr;
    return d;
}

std::unique_ptr<Disk> Folder::make(const std::string& name, std::string* err) {
    const std::string path = path_ + "/" + name;
    remove(name);
    const int fd = fd_ < 0 ? -1 : openat(fd_, name.c_str(), O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        failErrno(err, "cannot make " + path);
        return nullptr;
    }
    std::unique_ptr<Disk> d(new Disk);
    if (!d->adopt(fd, path, true, err)) return nullptr;
    return d;
}

bool Folder::remove(const std::string& name) {
    if (fd_ < 0) return true;
    struct stat st;
    if (fstatat(fd_, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) return errno == ENOENT;
    if (gIoWatch && S_ISREG(st.st_mode)) gIoWatch->beforeRemove(path_ + "/" + name);
    return unlinkat(fd_, name.c_str(), S_ISDIR(st.st_mode) ? AT_REMOVEDIR : 0) == 0;
}

bool Folder::sync(std::string* err) {
    if (syncfs(fd_) != 0) return failErrno(err, "cannot sync " + path_);
    if (gIoWatch) gIoWatch->flushed(path_);
    return true;
}

bool Folder::freeBytes(uint64_t* bytes) const {
    struct statvfs v;
    if (fd_ < 0 || fstatvfs(fd_, &v) != 0) return false;
    *bytes = (uint64_t)v.f_bavail * v.f_frsize;
    return true;
}

std::vector<uint8_t> newFileHead(const BlockMap& map, uint32_t ownBlocks, uint64_t rootSize) {
    const std::vector<uint8_t> runs = encodeMap(map);
    std::vector<uint8_t> h((size_t)roundUp(kHeadFixed + runs.size()), 0);
    memcpy(h.data(), kNewMagic, 8);
    put32(&h[8], (uint32_t)map.size());
    put32(&h[12], ownBlocks);
    put32(&h[16], (uint32_t)rootSize);
    put32(&h[20], (uint32_t)(rootSize >> 32));
    memcpy(&h[kHeadFixed], runs.data(), runs.size());
    return h;
}

bool readNewFileHead(const Disk& file, uint64_t oldSize, BlockMap* map, uint64_t* rootSize, uint64_t* blocksAt, std::string* err) {
    uint8_t h[kHeadFixed];
    if (!file.read(0, h, sizeof h, err)) return false;
    const uint32_t runs = get32(h + 8), own = get32(h + 12);
    *rootSize = (uint64_t)get32(h + 16) | (uint64_t)get32(h + 20) << 32;
    *blocksAt = roundUp(kHeadFixed + (uint64_t)runs * kRunBytes);
    if (memcmp(h, kNewMagic, 8) != 0 || runs == 0 || *blocksAt > file.size() || file.size() - *blocksAt != (uint64_t)own * kBlockBytes) {
        if (err) *err = "system.new is not what was prepared";
        return false;
    }
    std::vector<uint8_t> bytes((size_t)runs * kRunBytes);
    return file.read(kHeadFixed, bytes.data(), bytes.size(), err) &&
           decodeMap(bytes, blocksOf(*rootSize), blocksOf(oldSize), own, map, err);
}

}  // namespace update
}  // namespace thimsy
