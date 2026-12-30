// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "Gpt.h"

#include <cstring>

#include "Hash.h"

namespace thimsy {
namespace update {
namespace {

constexpr char kSignature[8] = {'E', 'F', 'I', ' ', 'P', 'A', 'R', 'T'};
constexpr uint32_t kRevision = 0x00010000;
constexpr uint32_t kHeaderSize = 92;
constexpr size_t kNameUnits = 36;

uint32_t get32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
uint64_t get64(const uint8_t* p) { return (uint64_t)get32(p) | (uint64_t)get32(p + 4) << 32; }
void put32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
void put64(uint8_t* p, uint64_t v) {
    put32(p, (uint32_t)v);
    put32(p + 4, (uint32_t)(v >> 32));
}

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

}  // namespace

bool guidFromText(const std::string& text, Guid* out) {
    // 8-4-4-4-12 hex digits.
    if (text.size() != 36) return false;
    uint8_t b[16];
    size_t n = 0;
    for (size_t i = 0; i < text.size();) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (text[i] != '-') return false;
            i++;
            continue;
        }
        const int hi = hexDigit(text[i]), lo = hexDigit(text[i + 1]);
        if (hi < 0 || lo < 0 || n >= 16) return false;
        b[n++] = (uint8_t)(hi << 4 | lo);
        i += 2;
    }
    if (n != 16) return false;
    Guid g;
    // The first three fields are little-endian on disk, the last two as written.
    g[0] = b[3], g[1] = b[2], g[2] = b[1], g[3] = b[0];
    g[4] = b[5], g[5] = b[4];
    g[6] = b[7], g[7] = b[6];
    for (int i = 8; i < 16; i++) g[i] = b[i];
    *out = g;
    return true;
}

std::string guidToText(const Guid& g) {
    const uint8_t b[16] = {g[3], g[2], g[1], g[0], g[5], g[4], g[7], g[6],
                           g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]};
    static const char kHex[] = "0123456789ABCDEF";
    std::string s;
    for (int i = 0; i < 16; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10) s.push_back('-');
        s.push_back(kHex[b[i] >> 4]);
        s.push_back(kHex[b[i] & 0xf]);
    }
    return s;
}

bool guidIsZero(const Guid& g) {
    for (uint8_t b : g) {
        if (b) return false;
    }
    return true;
}

bool Gpt::readCopy(const Disk& disk, uint64_t headerLba, Header* h, std::vector<GptEntry>* out,
                   std::string* err) const {
    const uint32_t ss = disk.sectorSize();
    std::vector<uint8_t> sec(ss);
    if (!disk.read(headerLba * ss, sec.data(), ss, err)) return false;
    const uint8_t* p = sec.data();
    if (memcmp(p, kSignature, 8) != 0) {
        if (err) *err = "no GPT header at LBA " + std::to_string(headerLba);
        return false;
    }
    const uint32_t hsize = get32(p + 12);
    if (get32(p + 8) != kRevision || hsize < kHeaderSize || hsize > ss) {
        if (err) *err = "an unknown GPT header at LBA " + std::to_string(headerLba);
        return false;
    }
    std::vector<uint8_t> copy(p, p + hsize);
    put32(copy.data() + 16, 0);
    if (crc32(copy.data(), hsize) != get32(p + 16)) {
        if (err) *err = "the GPT header at LBA " + std::to_string(headerLba) + " fails its CRC";
        return false;
    }
    h->myLba = get64(p + 24);
    h->altLba = get64(p + 32);
    h->firstUsable = get64(p + 40);
    h->lastUsable = get64(p + 48);
    memcpy(h->disk.data(), p + 56, 16);
    h->entriesLba = get64(p + 72);
    h->entryCount = get32(p + 80);
    h->entrySize = get32(p + 84);
    h->entriesCrc = get32(p + 88);
    if (h->myLba != headerLba || h->entrySize < 128 || h->entrySize > 4096 || h->entrySize % 8 ||
        h->entryCount == 0 || h->entryCount > 1024) {
        if (err) *err = "a GPT header with impossible fields at LBA " + std::to_string(headerLba);
        return false;
    }
    const uint64_t bytes = (uint64_t)h->entryCount * h->entrySize;
    std::vector<uint8_t> arr((size_t)((bytes + ss - 1) / ss * ss));
    if (!disk.read(h->entriesLba * ss, arr.data(), arr.size(), err)) return false;
    if (crc32(arr.data(), (size_t)bytes) != h->entriesCrc) {
        if (err) *err = "the GPT entry array of the header at LBA " + std::to_string(headerLba) + " fails its CRC";
        return false;
    }
    out->clear();
    for (uint32_t i = 0; i < h->entryCount; i++) {
        const uint8_t* e = arr.data() + (size_t)i * h->entrySize;
        GptEntry ent;
        memcpy(ent.type.data(), e, 16);
        memcpy(ent.unique.data(), e + 16, 16);
        ent.firstLba = get64(e + 32);
        ent.lastLba = get64(e + 40);
        ent.attributes = get64(e + 48);
        for (size_t k = 0; k < kNameUnits; k++) {
            const uint16_t u = (uint16_t)(e[56 + 2 * k] | e[57 + 2 * k] << 8);
            if (u == 0) break;
            ent.name.push_back(u < 0x80 ? (char)u : '?');
        }
        out->push_back(ent);
    }
    return true;
}

bool Gpt::load(const Disk& disk, std::string* err) {
    sectorSize_ = disk.sectorSize();
    diskSectors_ = disk.size() / sectorSize_;
    if (diskSectors_ < 68) {
        if (err) *err = disk.path() + " is too small for a GPT";
        return false;
    }
    Header h;
    std::vector<GptEntry> ents;
    std::string perr, berr;
    fromBackup_ = false;
    if (!readCopy(disk, 1, &h, &ents, &perr)) {
        if (!readCopy(disk, diskSectors_ - 1, &h, &ents, &berr)) {
            if (err) *err = perr + "; backup: " + berr;
            return false;
        }
        fromBackup_ = true;
    }
    entries_ = std::move(ents);
    entrySize_ = h.entrySize;
    loadedCrc_ = h.entriesCrc;
    firstUsable_ = h.firstUsable;
    lastUsable_ = h.lastUsable;
    disk_ = h.disk;
    const uint64_t arrSectors = ((uint64_t)entries_.size() * entrySize_ + sectorSize_ - 1) / sectorSize_;
    primaryEntriesLba_ = fromBackup_ ? 2 : h.entriesLba;
    backupEntriesLba_ = diskSectors_ - 1 - arrSectors;
    return true;
}

std::vector<uint8_t> Gpt::encodeEntries() const {
    std::vector<uint8_t> arr(entries_.size() * entrySize_, 0);
    for (size_t i = 0; i < entries_.size(); i++) {
        const GptEntry& ent = entries_[i];
        uint8_t* e = arr.data() + i * entrySize_;
        if (!ent.used()) continue;
        memcpy(e, ent.type.data(), 16);
        memcpy(e + 16, ent.unique.data(), 16);
        put64(e + 32, ent.firstLba);
        put64(e + 40, ent.lastLba);
        put64(e + 48, ent.attributes);
        for (size_t k = 0; k < ent.name.size() && k < kNameUnits; k++) {
            e[56 + 2 * k] = (uint8_t)ent.name[k];
            e[57 + 2 * k] = 0;
        }
    }
    return arr;
}

std::vector<uint8_t> Gpt::encodeHeader(uint64_t myLba, uint64_t altLba, uint64_t entriesLba,
                                       uint32_t entriesCrc) const {
    std::vector<uint8_t> sec(sectorSize_, 0);
    uint8_t* p = sec.data();
    memcpy(p, kSignature, 8);
    put32(p + 8, kRevision);
    put32(p + 12, kHeaderSize);
    put64(p + 24, myLba);
    put64(p + 32, altLba);
    put64(p + 40, firstUsable_);
    put64(p + 48, lastUsable_);
    memcpy(p + 56, disk_.data(), 16);
    put64(p + 72, entriesLba);
    put32(p + 80, (uint32_t)entries_.size());
    put32(p + 84, entrySize_);
    put32(p + 88, entriesCrc);
    put32(p + 16, crc32(p, kHeaderSize));
    return sec;
}

bool Gpt::save(Disk& disk, std::string* err) const {
    if (disk.sectorSize() != sectorSize_ || disk.size() / sectorSize_ != diskSectors_) {
        if (err) *err = "the GPT was read from another disk";
        return false;
    }
    std::vector<uint8_t> arr = encodeEntries();
    const uint32_t crc = crc32(arr.data(), arr.size());
    arr.resize((arr.size() + sectorSize_ - 1) / sectorSize_ * sectorSize_, 0);
    const uint64_t last = diskSectors_ - 1;
    struct Copy {
        uint64_t entriesLba, headerLba;
        std::vector<uint8_t> header;
    };
    const Copy copies[2] = {{primaryEntriesLba_, 1, encodeHeader(1, last, primaryEntriesLba_, crc)},
                            {backupEntriesLba_, last, encodeHeader(last, 1, backupEntriesLba_, crc)}};
    for (int i = 0; i < 2; i++) {
        const Copy& c = copies[fromBackup_ ? i : 1 - i];
        if (!disk.write(c.entriesLba * sectorSize_, arr.data(), arr.size(), err) ||
            !disk.write(c.headerLba * sectorSize_, c.header.data(), c.header.size(), err) || !disk.flush(err)) {
            return false;
        }
        Header h;
        std::vector<GptEntry> back;
        if (!readCopy(disk, c.headerLba, &h, &back, err)) return false;
        if (h.entriesCrc != crc) {
            if (err) *err = "the partition table reads back different";
            return false;
        }
    }
    return true;
}

bool Gpt::otherCopySame(const Disk& disk) const {
    Header h;
    std::vector<GptEntry> ents;
    return readCopy(disk, fromBackup_ ? 1 : diskSectors_ - 1, &h, &ents, nullptr) && h.entriesCrc == loadedCrc_;
}

size_t Gpt::find(const std::string& name) const {
    for (size_t i = 0; i < entries_.size(); i++) {
        if (entries_[i].used() && entries_[i].name == name) return i + 1;
    }
    return 0;
}

void Gpt::makeNew(uint64_t diskSectors, uint32_t sectorSize, const Guid& diskGuid) {
    sectorSize_ = sectorSize;
    diskSectors_ = diskSectors;
    entrySize_ = 128;
    entries_.assign(128, GptEntry());
    const uint64_t arrSectors = (128ull * 128 + sectorSize - 1) / sectorSize;
    primaryEntriesLba_ = 2;
    backupEntriesLba_ = diskSectors - 1 - arrSectors;
    firstUsable_ = 2 + arrSectors;
    lastUsable_ = backupEntriesLba_ - 1;
    disk_ = diskGuid;
    fromBackup_ = false;
}

}  // namespace update
}  // namespace thimsy
