// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "Disk.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace thimsy {
namespace update {
namespace {

std::string errnoText(const std::string& what, int e) { return what + ": " + strerror(e); }

}  // namespace

IoWatch* gIoWatch = nullptr;

Disk::~Disk() { close(); }

bool Disk::open(const std::string& path, bool writable, std::string* err) {
    close();
    const int fd = ::open(path.c_str(), (writable ? O_RDWR : O_RDONLY) | O_CLOEXEC | O_NONBLOCK);   // a FIFO is not waited on
    if (fd < 0) {
        if (err) *err = errnoText("cannot open " + path, errno);
        return false;
    }
    return adopt(fd, path, false, err);
}

bool Disk::adopt(int fd, const std::string& path, bool growing, std::string* err) {
    close();
    growing_ = growing;
    struct stat st;
    if (fstat(fd, &st) != 0) {
        const int e = errno;
        ::close(fd);
        if (err) *err = errnoText("cannot stat " + path, e);
        return false;
    }
    block_ = S_ISBLK(st.st_mode);
    sectorSize_ = 512;
    size_ = 0;
    if (block_) {
        int ss = 0;
        if (ioctl(fd, BLKSSZGET, &ss) == 0 && ss >= 512 && ss <= 4096 && (ss & (ss - 1)) == 0) {
            sectorSize_ = (uint32_t)ss;
        }
        uint64_t bytes = 0;
        if (ioctl(fd, BLKGETSIZE64, &bytes) != 0) {
            const int e = errno;
            ::close(fd);
            if (err) *err = errnoText("cannot size " + path, e);
            return false;
        }
        size_ = bytes;
    } else if (S_ISREG(st.st_mode)) {
        size_ = (uint64_t)st.st_size;
    } else {
        ::close(fd);
        if (err) *err = path + " is neither a block device nor a file";
        return false;
    }
    fd_ = fd;
    path_ = path;
    return true;
}

void Disk::close() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
}

bool Disk::lock() { return fd_ >= 0 && (flock(fd_, LOCK_EX | LOCK_NB) == 0 || errno != EWOULDBLOCK); }

bool Disk::read(uint64_t offset, void* buf, size_t len, std::string* err) const {
    if (fd_ < 0) {
        if (err) *err = "the disk is not open";
        return false;
    }
    if (offset > size_ || len > size_ - offset) {
        if (err) *err = "a read past the end of " + path_;
        return false;
    }
    char* p = static_cast<char*>(buf);
    while (len > 0) {
        const ssize_t n = pread(fd_, p, len, (off_t)offset);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (err) *err = errnoText("read " + path_, errno);
            return false;
        }
        if (n == 0) {
            if (err) *err = "a short read of " + path_;
            return false;
        }
        p += n;
        len -= (size_t)n;
        offset += (uint64_t)n;
    }
    return true;
}

bool Disk::write(uint64_t offset, const void* buf, size_t len, std::string* err) {
    if (fd_ < 0) {
        if (err) *err = "the disk is not open";
        return false;
    }
    if (!growing_ && (offset > size_ || len > size_ - offset)) {
        if (err) *err = "a write past the end of " + path_;
        return false;
    }
    if (gIoWatch) gIoWatch->beforeWrite(path_, fd_, offset, buf, len);
    if (growing_ && offset + len > size_) size_ = offset + len;
    const char* p = static_cast<const char*>(buf);
    while (len > 0) {
        const ssize_t n = pwrite(fd_, p, len, (off_t)offset);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (err) *err = errnoText("write " + path_, errno);
            return false;
        }
        if (n == 0) {
            if (err) *err = "a short write to " + path_;
            return false;
        }
        p += n;
        len -= (size_t)n;
        offset += (uint64_t)n;
    }
    return true;
}

bool Disk::flush(std::string* err) {
    if (fd_ < 0) {
        if (err) *err = "the disk is not open";
        return false;
    }
    if (fsync(fd_) != 0) {
        if (err) *err = errnoText("fsync " + path_, errno);
        return false;
    }
    if (block_) {
        if (ioctl(fd_, BLKFLSBUF, 0) != 0) {
            if (err) *err = errnoText("BLKFLSBUF " + path_, errno);
            return false;
        }
    } else if (!gIoWatch) {   // the power-cut test's files are in memory, where this only takes long
        (void)posix_fadvise(fd_, 0, 0, POSIX_FADV_DONTNEED);
    }
    if (gIoWatch) gIoWatch->flushed(path_);
    return true;
}

}  // namespace update
}  // namespace thimsy
