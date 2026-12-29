// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The update's folder on the games drive, Linux/var/update, with the two files a waiting update has:
//
//   system.bak   the old system, byte for byte as it was on the card
//   system.new   what makes the new one: "THIMNEW1", the number of runs (u32) and of own blocks (u32),
//                the system's size (u64), the runs (BlockMap.h), zeroes up to a multiple of 4096, and
//                then the update's own blocks
//
// The drive is the user's: anything may lie under these names. So the folder is opened step by step below
// the drive's own folder and no link is followed, a file is made new after the old name was removed, and
// what is read is a plain file or nothing. What the files hold is trusted by their SHA-256 in the record.
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "BlockMap.h"
#include "Disk.h"

namespace thimsy {
namespace update {

constexpr const char* kUpdateFolder = "Linux/var/update";
constexpr const char* kBackupName = "system.bak";
constexpr const char* kNewName = "system.new";

class Folder {
 public:
    Folder() = default;
    ~Folder();
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;

    // Opens kUpdateFolder below the drive's folder; create makes what is missing of it.
    bool open(const std::string& drive, bool create, std::string* err);
    bool isOpen() const { return fd_ >= 0; }
    std::unique_ptr<Disk> read(const std::string& name, std::string* err) const;
    std::unique_ptr<Disk> make(const std::string& name, std::string* err);
    // True when nothing is under the name afterwards.
    bool remove(const std::string& name);
    // The names and the files are on the card (syncfs).
    bool sync(std::string* err);
    bool freeBytes(uint64_t* bytes) const;

 private:
    int fd_ = -1;
    std::string path_;
};

// system.new's head for a map, and back. blocksAt: where the own blocks start in the file.
std::vector<uint8_t> newFileHead(const BlockMap& map, uint32_t ownBlocks, uint64_t rootSize);
bool readNewFileHead(const Disk& file, uint64_t oldSize, BlockMap* map, uint64_t* rootSize, uint64_t* blocksAt, std::string* err);

}  // namespace update
}  // namespace thimsy
