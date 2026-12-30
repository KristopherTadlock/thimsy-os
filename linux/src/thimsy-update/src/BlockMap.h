// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// What the new system is made of, in blocks of 4 KiB: runs that say, from its first block to its last,
// "the next N blocks are the old system's, from block F" or "... are the update's own, from block F"
// (linux/docs/update.md, "The update file"). A run is 8 bytes: F as a little-endian u32, then N with bit
// 31 set for the update's own blocks. A whole update is one run of its own blocks.
//
// The old system is always read from its copy in system.bak, never from the card's system entry, which
// is being written over at that moment.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Disk.h"

namespace thimsy {
namespace update {

constexpr uint32_t kBlockBytes = 4096;
constexpr uint32_t kOwnBit = 0x80000000u;
constexpr size_t kRunBytes = 8;

struct Run {
    uint32_t first = 0;   // in the old system or among the update's own blocks
    uint32_t count = 0;
    bool own = false;
};

using BlockMap = std::vector<Run>;

uint32_t blocksOf(uint64_t bytes);   // rounded up
uint32_t mapBlocks(const BlockMap& m);

std::vector<uint8_t> encodeMap(const BlockMap& m);
// False with *err unless the runs cover exactly targetBlocks blocks and lie inside the old system's
// oldBlocks and the update's ownBlocks.
bool decodeMap(const std::vector<uint8_t>& bytes, uint32_t targetBlocks, uint32_t oldBlocks, uint32_t ownBlocks,
               BlockMap* out, std::string* err);

// Where one block comes from after several updates one behind the other: file 0 is the first of them,
// and `file` -1 is the old system the first one starts from.
struct Origin {
    int file = -1;
    uint32_t block = 0;
};
// maps[0] starts from the old system, maps[i] from what maps[i - 1] makes.
std::vector<Origin> mergeMaps(const std::vector<BlockMap>& maps);

// Reads the new system as if it were there already: from system.bak and the update's own blocks.
class SystemReader {
 public:
    // old may be null when no run needs it. ownOffset: where the own blocks start in own.
    SystemReader(BlockMap map, const Disk* old, const Disk* own, uint64_t ownOffset, uint64_t size);
    uint64_t size() const { return size_; }
    // offset a multiple of kBlockBytes.
    bool read(uint64_t offset, void* buf, size_t len, std::string* err) const;

 private:
    BlockMap map_;
    std::vector<uint32_t> starts_;   // each run's first block in the new system
    const Disk* old_;
    const Disk* own_;
    uint64_t ownOffset_, size_;
};

}  // namespace update
}  // namespace thimsy
