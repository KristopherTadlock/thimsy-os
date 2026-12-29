/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// The bytes of one font file that Nano holds in its own memory, and what FreeType is given when it asks for
// some of the file. Copies, never the file mapped: the kernel cannot drop them, and a letter whose bytes are
// here is drawn without the card.
//
// Held by the thread that draws, without a lock. What the background reader brings comes as a FontBlock, which
// nobody changes once it is made.
//
// Pure: no FreeType and no files (host-tested).
#pragma once

#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <iterator>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#include "NanoFontIndex.h"

namespace android {
namespace nanofont {

// Ranges of one font file with their bytes: a part of the pack as it lies in it, or what was read out of the
// file. In memory: a count, then for each range its place in the file and its place among the bytes, one more
// such pair that ends the last range, then the bytes.
class FontBlock {
 public:
    struct Entry {
        uint32_t off;   // in the font file
        uint32_t pos;   // among bytes()
    };

    // A part's bytes. nullptr when they are not one (their sum has been checked before).
    static std::shared_ptr<const FontBlock> fromPart(std::vector<uint8_t> bytes) {
        std::shared_ptr<FontBlock> b(new FontBlock);
        b->mMem = std::move(bytes);
        const size_t size = b->mMem.size();
        if (size < 4) return nullptr;
        uint32_t n = 0;
        memcpy(&n, b->mMem.data(), 4);
        if (n > (size - 4) / sizeof(Entry) || size - 4 < ((size_t)n + 1) * sizeof(Entry)) return nullptr;
        b->mCount = n;
        const size_t room = size - b->head();
        const Entry* e = b->entries();
        if (e[0].pos != 0 || e[n].pos != room) return nullptr;
        for (uint32_t i = 0; i < n; i++) {
            if (e[i + 1].pos <= e[i].pos || e[i + 1].pos > room) return nullptr;
            const uint32_t len = e[i + 1].pos - e[i].pos;
            if (len > ~e[i].off || (i + 1 < n && e[i + 1].off < e[i].off + len)) return nullptr;
        }
        return b;
    }

    // Room for these ranges, in rising order and none over another; fill(at, bytes for it) is asked for each
    // and says whether it could. nullptr when one could not, or the ranges are not in order.
    template <class Fill>
    static std::shared_ptr<const FontBlock> read(const std::vector<Range>& ranges, Fill fill) {
        std::vector<uint8_t> mem = shape(ranges);
        std::shared_ptr<FontBlock> b(new FontBlock);
        b->mMem = std::move(mem);
        b->mCount = (uint32_t)ranges.size();
        const Entry* e = b->entries();
        for (size_t i = 0; i < ranges.size(); i++) {
            if (ranges[i].len == 0 || (i > 0 && ranges[i].off < ranges[i - 1].end())) return nullptr;
            if (!fill(ranges[i], b->mMem.data() + b->head() + e[i].pos)) return nullptr;
        }
        return b;
    }

    // The same bytes, for the pack's maker.
    const std::vector<uint8_t>& memory() const { return mMem; }

    uint32_t count() const { return mCount; }
    Range range(uint32_t i) const { return Range{entries()[i].off, entries()[i + 1].pos - entries()[i].pos}; }
    const uint8_t* bytes(uint32_t i) const { return mMem.data() + head() + entries()[i].pos; }

    // The bytes at `off`, and how many of them follow one another here; nullptr: not here.
    const uint8_t* at(uint32_t off, uint32_t* n) const {
        const Entry* e = entries();
        const Entry* p = std::upper_bound(e, e + mCount, off, [](uint32_t v, const Entry& a) { return v < a.off; });
        if (p == e) return nullptr;
        p--;
        const uint32_t len = p[1].pos - p->pos, in = off - p->off;
        if (in >= len) return nullptr;
        *n = len - in;
        return mMem.data() + head() + p->pos + in;
    }

 private:
    FontBlock() = default;
    size_t head() const { return 4 + ((size_t)mCount + 1) * sizeof(Entry); }
    const Entry* entries() const { return reinterpret_cast<const Entry*>(mMem.data() + 4); }
    static std::vector<uint8_t> shape(const std::vector<Range>& ranges) {
        size_t bytes = 0;
        for (const Range& r : ranges) bytes += r.len;
        const uint32_t n = (uint32_t)ranges.size();
        std::vector<uint8_t> mem(4 + ((size_t)n + 1) * sizeof(Entry) + bytes);
        memcpy(mem.data(), &n, 4);
        uint32_t pos = 0;
        for (uint32_t i = 0; i <= n; i++) {
            const Entry e{i < n ? ranges[i].off : ~0u, pos};
            memcpy(mem.data() + 4 + (size_t)i * sizeof(Entry), &e, sizeof(e));
            if (i < n) pos += ranges[i].len;
        }
        return mem;
    }

    std::vector<uint8_t> mMem;
    uint32_t mCount = 0;
};

// What Nano has of one font file.
class FontStore {
 public:
    FontStore() = default;
    FontStore(const FontStore&) = delete;
    FontStore& operator=(const FontStore&) = delete;

    // Kept: what opening the font and every letter of it needs. It goes only with the font.
    enum class Kind { Kept, Part, Single };

    // `part`: the pack's part it is, by its number in the index (Kind::Part).
    void add(std::shared_ptr<const FontBlock> block, Kind kind, int part, int64_t nowMs) {
        if (!block) return;
        if (kind == Kind::Part && hasPart(part)) return;
        auto h = std::make_shared<Held>(std::move(block), kind, part, nowMs, &mBytes[(int)kind]);
        if (kind != Kind::Single) {
            mBlocks.push_back(std::move(h));
            return;
        }
        // Read by themselves, and there can be thousands. None lies wholly within another, so the last one that
        // begins at or before a place also reaches the furthest, and find() needs to look at no other.
        for (uint32_t i = 0; i < h->block->count(); i++) {
            const Range r = h->block->range(i);
            auto it = mPieces.upper_bound(r.off);
            if (it != mPieces.begin()) {
                const auto before = std::prev(it);
                if (before->first + before->second.len >= r.end()) continue;
                if (before->first == r.off) it = before;
            }
            while (it != mPieces.end() && it->first + it->second.len <= r.end()) it = mPieces.erase(it);
            mPieces.emplace(r.off, Piece{r.len, h->block->bytes(i), h});
        }
    }

    // Copies the file's bytes [off, off + n) to dst. false when some are not here: *missing (may be null) is
    // from the first one that is not, to the end of what was asked for.
    bool read(uint32_t off, void* dst, uint32_t n, int64_t nowMs, Range* missing) {
        uint8_t* to = static_cast<uint8_t*>(dst);
        while (n > 0) {
            uint32_t have = 0;
            const uint8_t* from = find(off, &have, nowMs);
            if (!from) {
                if (missing) *missing = Range{off, n};
                return false;
            }
            const uint32_t take = std::min(have, n);
            memcpy(to, from, take);
            off += take;
            to += take;
            n -= take;
        }
        return true;
    }

    bool hasPart(int part) const {
        return std::any_of(mBlocks.begin(), mBlocks.end(), [part](const std::shared_ptr<Held>& h) {
            return h->kind == Kind::Part && h->part == part;
        });
    }

    size_t bytes(Kind kind) const { return mBytes[(int)kind]; }
    size_t bytes() const { return mBytes[0] + mBytes[1] + mBytes[2]; }

    // Lets go of what no letter was read from since `beforeMs` (the times add and read were given), and says
    // how many bytes that was. A part of the pack: letGoPart. What is kept stays.
    size_t letGoSingles(int64_t beforeMs) {
        const size_t was = mBytes[(int)Kind::Single];
        // What was read together goes together, with the last of its ranges.
        for (auto it = mPieces.begin(); it != mPieces.end();)
            it = it->second.held->usedMs < beforeMs ? mPieces.erase(it) : std::next(it);
        return was - mBytes[(int)Kind::Single];
    }
    // What letGoSingles would let go of now.
    size_t idleSingles(int64_t beforeMs) const {
        size_t n = 0;
        const Held* last = nullptr;
        std::vector<const Held*> seen;
        for (const auto& [off, p] : mPieces) {
            if (p.held.get() == last || p.held->usedMs >= beforeMs) continue;
            last = p.held.get();
            seen.push_back(last);
        }
        std::sort(seen.begin(), seen.end());
        seen.erase(std::unique(seen.begin(), seen.end()), seen.end());
        for (const Held* h : seen) n += h->block->memory().size();
        return n;
    }
    size_t letGoPart(int part) {
        for (auto it = mBlocks.begin(); it != mBlocks.end(); ++it) {
            if ((*it)->kind != Kind::Part || (*it)->part != part) continue;
            const size_t n = (*it)->block->memory().size();
            mBlocks.erase(it);
            return n;
        }
        return 0;
    }
    // Lets go of what was only needed to open the font (Kind::Kept so far); what add(Kept) brings next stays.
    void letGoKept() {
        mBlocks.erase(std::remove_if(mBlocks.begin(), mBlocks.end(),
                                     [](const std::shared_ptr<Held>& h) { return h->kind == Kind::Kept; }),
                      mBlocks.end());
    }

    struct PartHeld {
        int part;
        size_t bytes;
        int64_t usedMs;
    };
    std::vector<PartHeld> parts() const {
        std::vector<PartHeld> out;
        for (const auto& h : mBlocks)
            if (h->kind == Kind::Part) out.push_back(PartHeld{h->part, h->block->memory().size(), h->usedMs});
        return out;
    }

    // The blocks of this file as another store of the same file can use them (the CJK file's other face).
    void shareTo(FontStore* other, int64_t nowMs) const {
        for (const auto& h : mBlocks)
            if (h->kind == Kind::Part) other->add(h->block, h->kind, h->part, nowMs);
    }

 private:
    struct Held {   // counts itself in the store's bytes for as long as it is there
        Held(std::shared_ptr<const FontBlock> b, Kind k, int p, int64_t used, size_t* sum)
            : block(std::move(b)), kind(k), part(p), usedMs(used), total(sum) {
            *total += block->memory().size();
        }
        ~Held() { *total -= block->memory().size(); }
        Held(const Held&) = delete;
        Held& operator=(const Held&) = delete;
        std::shared_ptr<const FontBlock> block;
        Kind kind;
        int part;
        int64_t usedMs;
        size_t* total;
    };
    struct Piece {
        uint32_t len = 0;
        const uint8_t* bytes = nullptr;
        std::shared_ptr<Held> held;
    };

    const uint8_t* find(uint32_t off, uint32_t* n, int64_t nowMs) {
        for (const auto& h : mBlocks) {
            const uint8_t* p = h->block->at(off, n);
            if (!p) continue;
            h->usedMs = nowMs;
            return p;
        }
        auto it = mPieces.upper_bound(off);
        if (it == mPieces.begin()) return nullptr;
        --it;
        const uint32_t in = off - it->first;
        if (in >= it->second.len) return nullptr;
        it->second.held->usedMs = nowMs;
        *n = it->second.len - in;
        return it->second.bytes + in;
    }

    size_t mBytes[3] = {0, 0, 0};   // before what counts itself in it
    std::vector<std::shared_ptr<Held>> mBlocks;   // a handful
    std::map<uint32_t, Piece> mPieces;
};

}  // namespace nanofont
}  // namespace android
