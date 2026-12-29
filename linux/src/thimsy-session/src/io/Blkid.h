// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Reads what the volume policy needs straight from the media, with no libblkid: the partition
// table (GPT entries' type GUIDs and names, or MBR types) and the filesystem's type, serial, label
// and dirty flags for exFAT, FAT12/16/32, NTFS and ext2/3/4. Serials are printed as util-linux and
// Android's blkid print them: FAT and exFAT "XXXX-XXXX" (upper case), NTFS sixteen hex digits (upper
// case), ext4 the UUID in lower case with dashes.
//
// NTFS (CU-DRIVERS-4): "dirty" is anything that says Windows, or whatever wrote last, was not done with the
// volume: its dirty flag and the others the kernel's driver takes for a reason not to write, a journal
// ($LogFile) that is still open, which that driver does not look at, and any of the three that cannot be
// read or understood. Such a volume is mounted read-only.
//
// A volume locked with BitLocker is known by its own signature and is "bitlocker": the To Go form for USB
// drives looks like a FAT drive, with Windows' reader program on it, and must not be written to as one.
//
// The parsers take a Reader, so tests feed them images built in memory.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/VolumePolicy.h"

namespace thimsy {
namespace session {

// Reads len bytes at off into buf; false on a short read or an error.
using Reader = std::function<bool(uint64_t off, void* buf, size_t len)>;

struct PartEntry {
    int index = 0;          // 1-based table entry
    std::string type;       // GPT: type GUID upper case; MBR: two lower-case hex digits
    std::string name;       // GPT name (UTF-8)
    std::string partUuid;   // GPT unique GUID, lower case
    uint64_t firstLba = 0;
    uint64_t lastLba = 0;   // an MBR entry's: not past the disk's end, when that is known
};

struct PartTable {
    std::string scheme;  // "gpt", "mbr" or empty (none found)
    std::vector<PartEntry> entries;
    bool unread = false;  // readPartTableFile: none found, as the card could not be read (pulled, worn out)
    const PartEntry* entry(int index) const;
};

// The table the card really has: a GPT (header and entry array, both CRCs checked) behind a protective
// MBR, from the primary or, when that is torn, from the backup in the disk's last sector (diskBytes; 0:
// not known, no backup); else an MBR (primary entries only). A GPT beside an MBR of another kind, or
// beside a filesystem's own boot sector, is left over from an earlier use of the card and is not read.
bool readPartTable(const Reader& r, uint32_t sectorSize, PartTable* out, std::string* err = nullptr,
                   uint64_t diskBytes = 0);
bool readPartTableFile(const std::string& node, uint32_t sectorSize, PartTable* out, std::string* err = nullptr);
// Whether the kernel's partition partn, starting at startSector and sectors long (both of 512 bytes; 0:
// not known), is the one the table has under that number. The images start the kernel with `gpt`, so it
// takes a GPT an earlier use left at the card's end for the card's table, whatever the MBR says: its
// partitions then lie anywhere in today's, or start where today's starts and end inside its filesystem.
// A logical partition (5 and up on an MBR) must lie in an extended one, and partUuid, the kernel's PARTUUID
// for it (empty: not known), must not be a GPT's: that is an old partition inside today's extended one.
bool partitionIsWhereListed(const PartTable& table, int partn, uint64_t startSector, uint64_t sectors,
                            uint32_t sectorSize, const std::string& partUuid = std::string());

// Whether something holds the block device: a mount, one that was detached but still has files open
// included, or a program that opened it for itself alone. Free also when the device is not there.
enum class DeviceHold { Free, Held, Unknown };
DeviceHold deviceHold(const std::string& node);

// Fills fs with the first filesystem recognised (BitLocker, exFAT, NTFS, FAT, ext). False when none is.
bool probeFs(const Reader& r, FsInfo* fs);
bool probeFsFile(const std::string& node, FsInfo* fs);
// Whether Windows is hibernated on the NTFS volume mounted at root, as the kernel's driver decides it (which
// then mounts read-only and says so only in the kernel's log): hiberfil.sys is there and is shorter than
// 4 KiB, or its first 4 KiB are not all zero.
bool windowsHibernated(const std::string& root);

// Standard CRC-32 (zlib's), as GPT uses.
uint32_t crc32(const void* data, size_t len, uint32_t crc = 0);
// GPT's mixed-endian GUID bytes -> "XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX".
std::string guidToString(const uint8_t* b, bool upper);

}  // namespace session
}  // namespace thimsy
