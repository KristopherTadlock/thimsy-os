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

#include <gtest/gtest.h>

#include <string.h>

#include <vector>

#include "NanoFontStore.h"

using namespace android::nanofont;

namespace {

// The "file": byte i is i's low byte times 7.
uint8_t fileAt(uint32_t i) { return (uint8_t)(i * 7); }
bool fill(const Range& r, uint8_t* dst) {
    for (uint32_t i = 0; i < r.len; i++) dst[i] = fileAt(r.off + i);
    return true;
}
std::shared_ptr<const FontBlock> block(const std::vector<Range>& ranges) { return FontBlock::read(ranges, fill); }

::testing::AssertionResult has(FontStore* s, uint32_t off, uint32_t n, int64_t now = 0) {
    std::vector<uint8_t> got(n);
    Range missing;
    if (!s->read(off, got.data(), n, now, &missing)) return ::testing::AssertionFailure() << "missing " << missing.off;
    for (uint32_t i = 0; i < n; i++)
        if (got[i] != fileAt(off + i)) return ::testing::AssertionFailure() << "wrong at " << off + i;
    return ::testing::AssertionSuccess();
}

}  // namespace

TEST(NanoFontStore, ABlockFindsItsRanges) {
    const auto b = block({{100, 10}, {110, 5}, {200, 1}});
    ASSERT_TRUE(b != nullptr);
    EXPECT_EQ(b->count(), 3u);
    uint32_t n = 0;
    ASSERT_TRUE(b->at(104, &n) != nullptr);
    EXPECT_EQ(n, 6u);
    EXPECT_EQ(*b->at(104, &n), fileAt(104));
    EXPECT_EQ(*b->at(110, &n), fileAt(110));
    EXPECT_EQ(n, 5u);
    EXPECT_EQ(*b->at(200, &n), fileAt(200));
    for (const uint32_t off : {0u, 99u, 115u, 199u, 201u, 0xFFFFFFFFu}) EXPECT_TRUE(b->at(off, &n) == nullptr) << off;
}

TEST(NanoFontStore, ABlockIsRefusedWhenItsRangesAreNotInOrderOrNotRead) {
    EXPECT_TRUE(block({{100, 10}, {105, 10}}) == nullptr);
    EXPECT_TRUE(block({{100, 10}, {50, 10}}) == nullptr);
    EXPECT_TRUE(block({{100, 0}}) == nullptr);
    EXPECT_TRUE(FontBlock::read({{0, 4}, {8, 4}}, [](const Range& r, uint8_t*) { return r.off == 0; }) == nullptr);
}

TEST(NanoFontStore, APartOfThePackIsTheSameBlock) {
    const auto b = block({{100, 10}, {300, 7}});
    const auto p = FontBlock::fromPart(b->memory());
    ASSERT_TRUE(p != nullptr);
    EXPECT_EQ(p->count(), 2u);
    EXPECT_TRUE((p->range(1) == Range{300, 7}));
    EXPECT_EQ(p->bytes(1)[6], fileAt(306));
}

TEST(NanoFontStore, APartThatIsNoneIsRefused) {
    const std::vector<uint8_t> good = block({{100, 10}, {300, 7}})->memory();
    for (size_t n = 0; n < good.size(); n++)
        EXPECT_TRUE(FontBlock::fromPart(std::vector<uint8_t>(good.begin(), good.begin() + (long)n)) == nullptr) << n;
    // Any number of its list wrong: refused, or read without reaching outside (the memory checks watch).
    for (size_t i = 0; i < 4 + 3 * sizeof(FontBlock::Entry); i += 4)
        for (const uint32_t v : {0u, 1u, 0x7FFFFFFFu, 0xFFFFFFFFu}) {
            std::vector<uint8_t> b = good;
            memcpy(&b[i], &v, 4);
            const auto p = FontBlock::fromPart(b);
            if (!p) continue;
            for (const uint32_t off : {0u, 1u, 100u, 109u, 300u, 306u, 0xFFFFFFFFu}) {
                uint32_t n = 0;
                const uint8_t* at = p->at(off, &n);
                if (at) EXPECT_LE(at + n, p->memory().data() + p->memory().size());
            }
        }
}

TEST(NanoFontStore, ReadsAcrossWhatItHasAndNamesWhatIsMissing) {
    FontStore s;
    s.add(block({{0, 100}}), FontStore::Kind::Kept, 0, 0);
    s.add(block({{100, 50}, {200, 50}}), FontStore::Kind::Part, 3, 0);
    s.add(block({{140, 30}}), FontStore::Kind::Single, 0, 0);
    EXPECT_TRUE(has(&s, 0, 170));
    EXPECT_TRUE(has(&s, 249, 1));
    EXPECT_TRUE(has(&s, 500, 0));
    uint8_t b[100];
    Range missing;
    EXPECT_FALSE(s.read(150, b, 60, 0, &missing));
    EXPECT_TRUE((missing == Range{170, 40}));
    EXPECT_FALSE(s.read(1000, b, 5, 0, &missing));
    EXPECT_TRUE((missing == Range{1000, 5}));
    EXPECT_FALSE(s.read(1000, b, 5, 0, nullptr));
}

TEST(NanoFontStore, APartIsHeldOnce) {
    FontStore s;
    s.add(block({{100, 50}}), FontStore::Kind::Part, 3, 0);
    const size_t n = s.bytes();
    s.add(block({{100, 50}}), FontStore::Kind::Part, 3, 0);
    s.add(nullptr, FontStore::Kind::Part, 4, 0);
    EXPECT_EQ(s.bytes(), n);
    EXPECT_TRUE(s.hasPart(3));
    EXPECT_FALSE(s.hasPart(4));
    EXPECT_EQ(s.letGoPart(4), 0u);
    EXPECT_EQ(s.letGoPart(3), n);
    EXPECT_EQ(s.bytes(), 0u);
    EXPECT_FALSE(s.hasPart(3));
}

TEST(NanoFontStore, SinglePiecesInAnyOrderOverOneAnother) {
    // A piece within another, one over the end of another, one that takes in two, one at the same place but longer.
    const std::vector<Range> pieces = {{100, 50}, {110, 10}, {140, 30}, {300, 10}, {320, 10}, {295, 60}, {100, 80}, {60, 20}};
    for (size_t turn = 0; turn < pieces.size(); turn++) {
        FontStore s;
        std::vector<bool> want(400, false);
        for (size_t i = 0; i < pieces.size(); i++) {
            const Range r = pieces[(i * 3 + turn) % pieces.size()];
            s.add(block({r}), FontStore::Kind::Single, 0, 0);
            for (uint32_t k = r.off; k < r.end(); k++) want[k] = true;
            for (uint32_t k = 0; k < want.size(); k++) EXPECT_EQ((bool)has(&s, k, 1), (bool)want[k]) << turn << " " << i << " " << k;
        }
        EXPECT_TRUE(has(&s, 100, 80));
        EXPECT_TRUE(has(&s, 295, 60));
    }
}

TEST(NanoFontStore, LetsGoOfWhatWasNotUsed) {
    FontStore s;
    s.add(block({{0, 10}}), FontStore::Kind::Kept, 0, 0);
    s.add(block({{100, 10}, {120, 10}}), FontStore::Kind::Single, 0, 1000);
    s.add(block({{200, 10}}), FontStore::Kind::Single, 0, 1000);
    const size_t all = s.bytes(FontStore::Kind::Single);
    EXPECT_TRUE(has(&s, 121, 1, 5000));   // one range of the two keeps both
    const size_t idle = s.idleSingles(5000);
    EXPECT_GT(idle, 0u);
    EXPECT_EQ(s.letGoSingles(5000), idle);
    EXPECT_EQ(s.idleSingles(5000), 0u);
    EXPECT_EQ(s.bytes(FontStore::Kind::Single), all - idle);
    EXPECT_TRUE(has(&s, 100, 10));
    EXPECT_FALSE(has(&s, 200, 1));
    EXPECT_TRUE(has(&s, 0, 10));
    s.letGoSingles(INT64_MAX);
    EXPECT_EQ(s.bytes(FontStore::Kind::Single), 0u);
    s.letGoKept();
    EXPECT_EQ(s.bytes(), 0u);
}

TEST(NanoFontStore, APieceReplacedByALargerOneIsNotCounted) {
    FontStore s;
    s.add(block({{100, 10}}), FontStore::Kind::Single, 0, 0);
    s.add(block({{90, 40}}), FontStore::Kind::Single, 0, 0);
    EXPECT_EQ(s.bytes(), block({{90, 40}})->memory().size());
    s.add(block({{100, 10}}), FontStore::Kind::Single, 0, 0);
    EXPECT_EQ(s.bytes(), block({{90, 40}})->memory().size());
}

TEST(NanoFontStore, PartsWithWhenTheyWereUsedAndSharedWithAnotherFace) {
    FontStore s, other;
    s.add(block({{0, 10}}), FontStore::Kind::Kept, 0, 0);
    s.add(block({{100, 50}}), FontStore::Kind::Part, 3, 7);
    EXPECT_TRUE(has(&s, 100, 1, 99));
    ASSERT_EQ(s.parts().size(), 1u);
    EXPECT_EQ(s.parts()[0].part, 3);
    EXPECT_EQ(s.parts()[0].usedMs, 99);
    s.shareTo(&other, 100);
    s.letGoPart(3);
    EXPECT_TRUE(has(&other, 100, 50));
    EXPECT_FALSE(has(&other, 0, 1));
}
