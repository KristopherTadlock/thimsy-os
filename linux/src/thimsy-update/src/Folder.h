// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Folders on the games drive: the programs' (Programs.h), and the update's, Linux/var/update, with the files
// a waiting update has:
//
//   system.bak   the old system, byte for byte as it was on the card
//   system.new   what makes the new one: "THIMNEW1", the number of runs (u32) and of own blocks (u32),
//                the system's size (u64), the runs (BlockMap.h), zeroes up to a multiple of 4096, and
//                then the update's own blocks
//   programs.folders   the folders of Linux/opt that the old or the new system's list has, one a line, when
//                there are programs: what is left over there is deleted once the update has ended
//
// The drive is the user's: anything may lie under these names. So the folder is opened step by step below
// the drive's own folder and no link is followed, a file is made new after the old name was removed, and
// what is read is a plain file or nothing. What the files hold is trusted by their SHA-256 in the record.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "BlockMap.h"
#include "Disk.h"

namespace thimsy {
namespace update {

constexpr const char* kUpdateFolder = "Linux/var/update";
constexpr const char* kBackupName = "system.bak";
constexpr const char* kNewName = "system.new";
constexpr const char* kFoldersName = "programs.folders";

class Folder {
 public:
    Folder() = default;
    ~Folder();
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;

    // Opens `below` (one name or several) in the drive's folder; create makes what is missing of it.
    bool open(const std::string& drive, const std::string& below, bool create, std::string* err);
    bool isOpen() const { return fd_ >= 0; }
    std::unique_ptr<Disk> read(const std::string& name, std::string* err) const;
    std::unique_ptr<Disk> make(const std::string& name, std::string* err, unsigned mode = 0600);
    // The size of the plain file under the name. False when there is none.
    bool sizeOf(const std::string& name, uint64_t* size) const;
    std::vector<std::string> names() const;
    // Gives a file another name, over what has it.
    bool rename(const std::string& from, const std::string& to, std::string* err);
    // True when nothing is under the name afterwards.
    bool remove(const std::string& name);
    // The names and the files are on the card (syncfs).
    bool sync(std::string* err);
    // What is free on the drive, and what one file's length is rounded up to there.
    bool freeBytes(uint64_t* bytes, uint64_t* cluster = nullptr) const;

 private:
    int fd_ = -1;
    std::string drive_, path_;
};

// system.new's head for a map, and back. blocksAt: where the own blocks start in the file.
std::vector<uint8_t> newFileHead(const BlockMap& map, uint32_t ownBlocks, uint64_t rootSize);
bool readNewFileHead(const Disk& file, uint64_t oldSize, BlockMap* map, uint64_t* rootSize, uint64_t* blocksAt, std::string* err);

}  // namespace update
}  // namespace thimsy
