// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The boot card as thimsy-update sees it: the whole-disk node (/dev/mmcblk1), or in the tests a
// plain image file. Reads and writes by byte offset, every one whole (a short read or write is an
// error); flush() makes what was written durable and drops the kernel's cached copy, so a read
// afterwards comes from the card (the read-back check).
//
// Device fact (TODO Phase 0, check U4 in linux/docs/update.md): the kernel lets the whole-disk node
// be opened for writing while root and data, two of its partitions, are mounted
// (CONFIG_BLK_DEV_WRITE_MOUNTED does not refuse it, since only the partitions are claimed), and
// BLKFLSBUF after fsync really makes the next read go to the card on the SD host driver.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace thimsy {
namespace update {

// For the tests: told of every write before it is done and of every flush after it, so that a test can
// cut the power between any two (by throwing) and put back what was not flushed. None on a device.
struct IoWatch {
    virtual ~IoWatch() = default;
    virtual void beforeWrite(const std::string& path, int fd, uint64_t offset, const void* data, size_t len) = 0;
    virtual void flushed(const std::string& path) = 0;
    // A file on the drive is about to be removed.
    virtual void beforeRemove(const std::string& path) = 0;
    // A file on the drive is about to get another name.
    virtual void beforeRename(const std::string& from, const std::string& to) = 0;
    // What is free on the drive; a test may say less.
    virtual void freeBytes(uint64_t*) {}
};
extern IoWatch* gIoWatch;

class Disk {
 public:
    Disk() = default;
    ~Disk();
    Disk(const Disk&) = delete;
    Disk& operator=(const Disk&) = delete;

    // Opens path for reading, or reading and writing. False with *err.
    bool open(const std::string& path, bool writable, std::string* err);
    // Takes over fd, already open, as path (the drive's files, which are opened below a folder that is
    // held open). growing: write() may go on past the end. fd is closed when this fails, too.
    bool adopt(int fd, const std::string& path, bool growing, std::string* err);
    void close();
    bool isOpen() const { return fd_ >= 0; }
    // Takes the disk for this program until close(). False when another program holds it so.
    bool lock();
    const std::string& path() const { return path_; }

    // The logical sector size: BLKSSZGET for a block device, 512 for a file.
    uint32_t sectorSize() const { return sectorSize_; }
    // The size in bytes: BLKGETSIZE64 for a block device, the file's size otherwise.
    uint64_t size() const { return size_; }

    bool read(uint64_t offset, void* buf, size_t len, std::string* err) const;
    bool write(uint64_t offset, const void* buf, size_t len, std::string* err);
    // fsync, then for a block device BLKFLSBUF and for a file posix_fadvise(DONTNEED).
    bool flush(std::string* err);

 private:
    int fd_ = -1;
    bool growing_ = false;
    bool block_ = false;
    uint32_t sectorSize_ = 512;
    uint64_t size_ = 0;
    std::string path_;
};

}  // namespace update
}  // namespace thimsy
