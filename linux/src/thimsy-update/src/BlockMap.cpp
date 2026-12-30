// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "BlockMap.h"

#include <algorithm>
#include <utility>

namespace thimsy {
namespace update {
namespace {

uint32_t get32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
void put32(std::vector<uint8_t>* o, uint32_t v) {
    for (int i = 0; i < 4; i++) o->push_back((uint8_t)(v >> (8 * i)));
}

bool fail(std::string* err, const char* why) {
    if (err) *err = why;
    return false;
}

}  // namespace

uint32_t blocksOf(uint64_t bytes) { return (uint32_t)((bytes + kBlockBytes - 1) / kBlockBytes); }

uint32_t mapBlocks(const BlockMap& m) {
    uint32_t n = 0;
    for (const Run& r : m) n += r.count;
    return n;
}

std::vector<uint8_t> encodeMap(const BlockMap& m) {
    std::vector<uint8_t> o;
    o.reserve(m.size() * kRunBytes);
    for (const Run& r : m) {
        put32(&o, r.first);
        put32(&o, r.count | (r.own ? kOwnBit : 0));
    }
    return o;
}

bool decodeMap(const std::vector<uint8_t>& bytes, uint32_t targetBlocks, uint32_t oldBlocks, uint32_t ownBlocks,
               BlockMap* out, std::string* err) {
    if (bytes.empty() || bytes.size() % kRunBytes) return fail(err, "damaged: the block map's size");
    BlockMap m;
    uint64_t total = 0;
    for (size_t i = 0; i < bytes.size(); i += kRunBytes) {
        Run r;
        r.first = get32(&bytes[i]);
        const uint32_t n = get32(&bytes[i + 4]);
        r.own = (n & kOwnBit) != 0;
        r.count = n & ~kOwnBit;
        const uint64_t limit = r.own ? ownBlocks : oldBlocks;
        if (r.count == 0 || (uint64_t)r.first + r.count > limit) return fail(err, "damaged: a run of the block map lies outside");
        total += r.count;
        if (total > targetBlocks) return fail(err, "damaged: the block map is too long");
        m.push_back(r);
    }
    if (total != targetBlocks) return fail(err, "damaged: the block map is too short");
    *out = std::move(m);
    return true;
}

std::vector<Origin> mergeMaps(const std::vector<BlockMap>& maps) {
    std::vector<Origin> have;
    for (size_t f = 0; f < maps.size(); f++) {
        std::vector<Origin> now;
        now.reserve(mapBlocks(maps[f]));
        for (const Run& r : maps[f]) {
            for (uint32_t i = 0; i < r.count; i++) {
                const uint32_t b = r.first + i;
                now.push_back(r.own ? Origin{(int)f, b} : f == 0 ? Origin{-1, b} : have[b]);
            }
        }
        have = std::move(now);
    }
    return have;
}

SystemReader::SystemReader(BlockMap map, const Disk* old, const Disk* own, uint64_t ownOffset, uint64_t size)
    : map_(std::move(map)), old_(old), own_(own), ownOffset_(ownOffset), size_(size) {
    uint32_t at = 0;
    for (const Run& r : map_) {
        starts_.push_back(at);
        at += r.count;
    }
}

bool SystemReader::read(uint64_t offset, void* buf, size_t len, std::string* err) const {
    if (offset % kBlockBytes || offset > size_ || len > size_ - offset) return fail(err, "a read past the end of the new system");
    char* p = static_cast<char*>(buf);
    while (len > 0) {
        const uint32_t block = (uint32_t)(offset / kBlockBytes);
        const size_t i = (size_t)(std::upper_bound(starts_.begin(), starts_.end(), block) - starts_.begin()) - 1;
        const Run& r = map_[i];
        const uint32_t in = block - starts_[i];
        const size_t n = (size_t)std::min<uint64_t>(len, (uint64_t)(r.count - in) * kBlockBytes);
        const Disk* from = r.own ? own_ : old_;
        if (!from) return fail(err, "the old system is needed and not there");
        if (!from->read((r.own ? ownOffset_ : 0) + (uint64_t)(r.first + in) * kBlockBytes, p, n, err)) return false;
        p += n;
        offset += n;
        len -= n;
    }
    return true;
}

}  // namespace update
}  // namespace thimsy
