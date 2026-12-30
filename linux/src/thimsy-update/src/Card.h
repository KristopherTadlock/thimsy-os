// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The boot card as an update sees it (docs/linux/IMPLEMENTATION.md E.6): the boot entry (2) in one of two
// equal halves, the system entry (3) once, the settings right behind it; and the work both programs do
// on it: hashing, copying a boot half, writing the system.
//
// A boot half: at 0 the header boot.cmd reads ("THIMSFIT", the FIT's length in sectors at +8, the FIT's
// first sector in the half at +12, the start system's length in bytes at +16); from byte 1024 up to 4 MiB
// the start system, an EROFS whose superblock is there; from 4 MiB the FIT with the kernel (tools/fit.py).
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "BlockMap.h"
#include "Disk.h"
#include "Gpt.h"

namespace thimsy {
namespace update {

constexpr size_t kUbootEntry = 1, kBootEntry = 2, kRootEntry = 3, kDataEntry = 4, kGamesEntry = 6;
constexpr size_t kBootNextEntry = 8;
constexpr const char* kBootNextName = "boot_next";
constexpr size_t kInfoEntry = 5;
constexpr uint64_t kLayoutBaseBytes = 8ull << 20;

struct Shape {
    uint64_t runningHalf = 0;   // LBA of the half the boot entry names
    uint64_t otherHalf = 0;
    uint64_t halfSectors = 0;
    uint64_t root = 0, rootSectors = 0;
    uint32_t sectorSize = 512;
    uint64_t rootBytes() const { return rootSectors * sectorSize; }
    uint64_t halfBytes() const { return halfSectors * sectorSize; }
};

// False with *err when the table is not this layout's: uboot at 8 MiB with an equal spare, boot in one
// half of the pair behind it, root behind that pair, and data right behind root (a card with a second
// copy of the system has that copy there, and is refused).
bool readShape(const Gpt& gpt, Shape* out, std::string* err);

// The boot_next entry: named so and in number 8. The table without it.
bool hasBootNext(const Gpt& gpt);
void clearBootNext(Gpt* gpt);

// Whether D60firstboot has nothing left to write into this table: the image's own GUIDs are replaced, the
// games entry is made and no longer the reserved one that a start formats, and info is retired. Until
// then the table is that script's alone. It writes with sfdisk beside us and holds no lock we could wait for,
// so an older table put back over its last step would have the next start format the games drive.
bool firstStartDone(const Gpt& gpt);

// The table as it is now, read again just before it is changed and written back whole: D60firstboot
// writes it too. False when an entry the update rests on (1 to 3, 8) is no longer what *gpt says.
bool rereadTable(const Disk& disk, Gpt* gpt, std::string* err);

using Moved = std::function<void(uint64_t bytes)>;   // called as the work goes on

bool hashRange(const Disk& d, uint64_t offset, uint64_t len, std::string* hex, const Moved& moved, std::string* err);

// The bytes a boot half's image has, by its header; 0 when there is no such header.
uint64_t bootImageBytes(const Disk& card, uint64_t half, uint64_t halfBytes, uint32_t sectorSize);

// Copies size bytes from src to the card at `to`, flushes and reads them back: true when what the card
// then has is wantSha.
bool copyToCard(Disk& card, uint64_t to, const Disk& src, uint64_t from, uint64_t size, const std::string& wantSha,
                const Moved& moved, std::string* err);

enum class Written { Ok, SourceBad, CardBad };

// Writes the system: its first 64 KiB are cleared first and written last, so a system that is not whole
// has no superblock and is never taken for one. Everything is flushed every 8 MiB and read back at the end;
// a piece that reads back different is written again, three times at most. SourceBad: what src gave is not
// wantSha (the first 64 KiB then stay clear).
Written writeSystem(Disk& card, uint64_t at, const SystemReader& src, const std::string& wantSha,
                    const Moved& writing, const Moved& reading, std::string* err);

}  // namespace update
}  // namespace thimsy
