// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The card's GPT, read and written whole (UEFI 2.10, section 5.3): the primary header at LBA 1 and
// its entry array, the backup entry array and the backup header in the disk's last sectors, each
// with its CRC-32. load() takes the primary when its header and array check out, else the backup
// (as U-Boot does, and the kernel with the `gpt` argument that fit.py gives it). save() writes first the
// copy that is not in use, flushes, reads it back, and then the other one: the backup first when load()
// took the primary, the primary first when it took the backup. So a power cut always leaves one good
// copy, and both readers then see the old table or the new one.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "Disk.h"

namespace thimsy {
namespace update {

using Guid = std::array<uint8_t, 16>;   // as stored on disk (mixed-endian)

// A GUID in canonical text ("B921B045-1DF0-41C3-AF44-4C6F280D3FAE") to its on-disk bytes, and back.
bool guidFromText(const std::string& text, Guid* out);
std::string guidToText(const Guid& g);
bool guidIsZero(const Guid& g);

struct GptEntry {
    Guid type{};          // all zero: an unused entry
    Guid unique{};
    uint64_t firstLba = 0;
    uint64_t lastLba = 0;   // inclusive
    uint64_t attributes = 0;
    std::string name;       // ASCII (the names Thimsy uses); stored as UTF-16LE, 36 units at most

    bool used() const { return !guidIsZero(type); }
    uint64_t sectors() const { return used() && lastLba >= firstLba ? lastLba - firstLba + 1 : 0; }
};

class Gpt {
 public:
    // Reads the table. False with *err when neither copy is valid.
    bool load(const Disk& disk, std::string* err);
    // Writes both copies (see above). The header fields are kept; the CRCs are computed.
    bool save(Disk& disk, std::string* err) const;
    // Whether the copy load() did not take is good and holds the same entries (settle() writes both
    // again if not). Ask it before anything is changed.
    bool otherCopySame(const Disk& disk) const;

    // Entries by number, from 1 (as U-Boot's "mmc 1:3" and the kernel's p3 count).
    size_t count() const { return entries_.size(); }
    const GptEntry& entry(size_t number) const { return entries_.at(number - 1); }
    GptEntry& entry(size_t number) { return entries_.at(number - 1); }
    // The number of the used entry named name, 0 for none.
    size_t find(const std::string& name) const;

    uint32_t sectorSize() const { return sectorSize_; }
    uint64_t firstUsable() const { return firstUsable_; }
    uint64_t lastUsable() const { return lastUsable_; }
    const Guid& diskGuid() const { return disk_; }
    // True when the copy load() took was the backup (the primary was damaged).
    bool fromBackup() const { return fromBackup_; }

    // A table made from scratch for a disk of diskSectors sectors (the tests' fake cards): 128
    // entries of 128 bytes, the usual usable range, disk GUID diskGuid.
    void makeNew(uint64_t diskSectors, uint32_t sectorSize, const Guid& diskGuid);

 private:
    struct Header {
        uint64_t myLba = 0, altLba = 0, firstUsable = 0, lastUsable = 0, entriesLba = 0;
        Guid disk{};
        uint32_t entryCount = 0, entrySize = 0, entriesCrc = 0;
    };
    bool readCopy(const Disk& disk, uint64_t headerLba, Header* h, std::vector<GptEntry>* out,
                  std::string* err) const;
    std::vector<uint8_t> encodeEntries() const;
    std::vector<uint8_t> encodeHeader(uint64_t myLba, uint64_t altLba, uint64_t entriesLba,
                                      uint32_t entriesCrc) const;

    std::vector<GptEntry> entries_;
    uint32_t sectorSize_ = 512;
    uint64_t diskSectors_ = 0;
    uint64_t firstUsable_ = 0, lastUsable_ = 0;
    uint64_t primaryEntriesLba_ = 2, backupEntriesLba_ = 0;
    uint32_t entrySize_ = 128;
    uint32_t loadedCrc_ = 0;
    Guid disk_{};
    bool fromBackup_ = false;
};

}  // namespace update
}  // namespace thimsy
