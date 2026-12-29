// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "Card.h"

#include <string.h>

#include <algorithm>
#include <vector>

#include "Hash.h"

namespace thimsy {
namespace update {
namespace {

constexpr size_t kChunk = 1u << 20;
constexpr uint64_t kFirstBytes = 64u << 10;
constexpr uint64_t kFlushBytes = 8u << 20;

bool fail(std::string* err, const std::string& why) {
    if (err) *err = why;
    return false;
}

uint32_t get32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

Guid guidOf(const char* text) {
    Guid g{};
    guidFromText(text, &g);
    return g;
}

// A version 5 GUID: one the image was built with, the same on every card (D60firstboot's is_pinned).
bool nameBased(const Guid& g) { return g[7] >> 4 == 5 && g[8] >> 6 == 2; }

void tell(const Moved& moved, uint64_t n) {
    if (moved) moved(n);
}

}  // namespace

bool readShape(const Gpt& gpt, Shape* out, std::string* err) {
    if (gpt.count() < kBootNextEntry) return fail(err, "the table has too few entries");
    static const char* const kNames[] = {"uboot", "boot", "root", "data"};
    for (size_t n = 1; n <= 4; n++) {
        if (!gpt.entry(n).used() || gpt.entry(n).name != kNames[n - 1] || gpt.entry(n).sectors() == 0) {
            return fail(err, "entry " + std::to_string(n) + " is not " + kNames[n - 1]);
        }
    }
    const uint32_t ss = gpt.sectorSize();
    const GptEntry &uboot = gpt.entry(kUbootEntry), &boot = gpt.entry(kBootEntry), &root = gpt.entry(kRootEntry);
    Shape s;
    s.sectorSize = ss;
    s.halfSectors = boot.sectors();
    const uint64_t pair = kLayoutBaseBytes / ss + 2 * uboot.sectors();
    if (uboot.firstLba != kLayoutBaseBytes / ss) return fail(err, "uboot is not at 8 MiB");
    if (boot.firstLba != pair && boot.firstLba != pair + s.halfSectors) return fail(err, "boot is in neither half of its pair");
    s.runningHalf = boot.firstLba;
    s.otherHalf = boot.firstLba == pair ? pair + s.halfSectors : pair;
    s.root = root.firstLba;
    s.rootSectors = root.sectors();
    if (s.root != pair + 2 * s.halfSectors) return fail(err, "root is not right behind boot's pair");
    if (gpt.entry(kDataEntry).firstLba != s.root + s.rootSectors) return fail(err, "data is not right behind root");
    for (size_t n = kDataEntry + 1; n <= gpt.count(); n++) {
        const GptEntry& e = gpt.entry(n);
        if (!e.used() || (n == kBootNextEntry && hasBootNext(gpt))) continue;
        if (e.firstLba < s.root + s.rootSectors) return fail(err, "entry " + std::to_string(n) + " lies in the system's part");
    }
    const GptEntry& next = gpt.entry(kBootNextEntry);
    if (next.used() && (!hasBootNext(gpt) || next.firstLba != s.otherHalf || next.sectors() != s.halfSectors)) {
        return fail(err, "entry 8 is not the other boot half");
    }
    *out = s;
    return true;
}

bool hasBootNext(const Gpt& gpt) {
    return gpt.count() >= kBootNextEntry && gpt.entry(kBootNextEntry).used() && gpt.entry(kBootNextEntry).name == kBootNextName;
}

void clearBootNext(Gpt* gpt) {
    if (hasBootNext(*gpt)) gpt->entry(kBootNextEntry) = GptEntry();
}

bool firstStartDone(const Gpt& gpt) {
    static const Guid kReserved = guidOf("8DA63339-0007-60C0-C436-083AC8230908");
    static const Guid kBasicData = guidOf("EBD0A0A2-B9E5-4433-87C0-68B6B72699C7");
    if (gpt.count() < kGamesEntry || nameBased(gpt.diskGuid())) return false;
    for (size_t n = kUbootEntry; n <= kInfoEntry; n++) {
        if (gpt.entry(n).used() && nameBased(gpt.entry(n).unique)) return false;
    }
    const GptEntry &info = gpt.entry(kInfoEntry), &games = gpt.entry(kGamesEntry);
    if (!games.used()) return false;
    if (games.name != "games") return true;   // the user's own: the script leaves it, and info, alone
    if (games.type == kReserved) return false;
    return games.type != kBasicData || info.type != kBasicData || info.name != "info";
}

bool rereadTable(const Disk& disk, Gpt* gpt, std::string* err) {
    Gpt now;
    if (!now.load(disk, err)) return false;
    bool same = now.count() == gpt->count();
    for (const size_t n : {kUbootEntry, kBootEntry, kRootEntry, kBootNextEntry}) {
        if (!same) break;
        const GptEntry &a = gpt->entry(n), &b = now.entry(n);
        if (!a.used() && !b.used()) continue;
        same = a.type == b.type && a.firstLba == b.firstLba && a.lastLba == b.lastLba && a.name == b.name;
    }
    if (!same) return fail(err, "the system's entries changed meanwhile");
    *gpt = now;
    return true;
}

bool hashRange(const Disk& d, uint64_t offset, uint64_t len, std::string* hex, const Moved& moved, std::string* err) {
    Sha256 sha;
    std::vector<uint8_t> buf(kChunk);
    for (uint64_t at = 0; at < len;) {
        const size_t n = (size_t)std::min<uint64_t>(kChunk, len - at);
        if (!d.read(offset + at, buf.data(), n, err)) return false;
        sha.update(buf.data(), n);
        at += n;
        tell(moved, n);
    }
    *hex = sha.hex();
    return true;
}

uint64_t bootImageBytes(const Disk& card, uint64_t half, uint64_t halfBytes, uint32_t sectorSize) {
    uint8_t h[512];
    if (!card.read(half * sectorSize, h, sizeof h, nullptr) || memcmp(h, "THIMSFIT", 8) != 0) return 0;
    const uint64_t bytes = ((uint64_t)get32(h + 12) + get32(h + 8)) * 512;
    return bytes <= halfBytes ? bytes : 0;
}

bool copyToCard(Disk& card, uint64_t to, const Disk& src, uint64_t from, uint64_t size, const std::string& wantSha,
                const Moved& moved, std::string* err) {
    std::vector<uint8_t> buf(kChunk);
    for (uint64_t at = 0; at < size;) {
        const size_t n = (size_t)std::min<uint64_t>(kChunk, size - at);
        if (!src.read(from + at, buf.data(), n, err) || !card.write(to + at, buf.data(), n, err)) return false;
        at += n;
        tell(moved, n);
    }
    std::string sha;
    if (!card.flush(err) || !hashRange(card, to, size, &sha, moved, err)) return false;
    return sha == wantSha || fail(err, "the boot half reads back different");
}

Written writeSystem(Disk& card, uint64_t at, const SystemReader& src, const std::string& wantSha,
                    const Moved& writing, const Moved& reading, std::string* err) {
    const uint64_t size = src.size();
    std::vector<uint8_t> first((size_t)std::min(kFirstBytes, size)), buf(kChunk), have(kChunk);
    if (!src.read(0, first.data(), first.size(), err)) return Written::SourceBad;
    const std::vector<uint8_t> clear(first.size(), 0);
    if (!card.write(at, clear.data(), clear.size(), err) || !card.flush(err)) return Written::CardBad;
    Sha256 sha;
    sha.update(first.data(), first.size());
    uint64_t unflushed = 0;
    for (uint64_t off = first.size(); off < size;) {
        // Up to the next whole chunk, so that every later one starts at a multiple of kChunk.
        const size_t n = (size_t)std::min<uint64_t>(kChunk - off % kChunk, size - off);
        if (!src.read(off, buf.data(), n, err)) return Written::SourceBad;
        sha.update(buf.data(), n);
        if (!card.write(at + off, buf.data(), n, err)) return Written::CardBad;
        off += n;
        unflushed += n;
        if (unflushed >= kFlushBytes) {
            if (!card.flush(err)) return Written::CardBad;
            unflushed = 0;
        }
        tell(writing, n);
    }
    if (!card.flush(err)) return Written::CardBad;
    if (sha.hex() != wantSha) {
        fail(err, "the new system is not what was prepared");
        return Written::SourceBad;
    }
    if (!card.write(at, first.data(), first.size(), err) || !card.flush(err)) return Written::CardBad;
    std::string back;
    for (int pass = 0;; pass++) {
        if (hashRange(card, at, size, &back, pass ? Moved() : reading, err) && back == wantSha) return Written::Ok;
        if (pass == 3) break;
        // What differs from the source, and only that, is written again.
        for (uint64_t off = 0; off < size; off += kChunk) {
            const size_t n = (size_t)std::min<uint64_t>(kChunk, size - off);
            if (!src.read(off, buf.data(), n, err)) return Written::SourceBad;
            for (size_t p = 0; p < n; p += kFirstBytes) {
                const size_t len = std::min<size_t>((size_t)kFirstBytes, n - p);
                if (card.read(at + off + p, have.data(), len, nullptr) && memcmp(have.data(), &buf[p], len) == 0) continue;
                if (!card.write(at + off + p, &buf[p], len, err)) return Written::CardBad;
            }
            tell(writing, 0);
        }
        if (!card.flush(err)) return Written::CardBad;
    }
    fail(err, "the card does not read back what was written");
    return Written::CardBad;
}

}  // namespace update
}  // namespace thimsy
