#include <gtest/gtest.h>

#include <stdint.h>
#include <string.h>

#include <string>
#include <vector>

#include <zlib.h>

#include "NanoBaseparam.h"

using namespace baseparam;

namespace {

constexpr uint32_t kHdmi = 11;
constexpr size_t kPartition = 1 << 20;

size_t recordSize(int major) { return major == 3 ? kV3Size : kV2Crc + 4; }
size_t recordAt(int slot, int major) { return kHeaders + (size_t)slot * recordSize(major); }

void setHeader(Image* m, int slot, uint32_t type, uint32_t id, size_t at) {
    put32(&(*m)[8 + 12 * (size_t)slot], type);
    put32(&(*m)[12 + 12 * (size_t)slot], id);
    put32(&(*m)[16 + 12 * (size_t)slot], (uint32_t)at);
}

// As the RG DS comes: HDMI, an empty DSI 0, and six slots nobody uses. The HDMI record and what follows the
// records hold bytes of their own, so that a write there shows.
Image stock(int major = 3, int minor = 0) {
    Image m(kPartition, 0);
    memcpy(m.data(), "BASP", 4);
    put16(&m[4], (uint16_t)major);
    put16(&m[6], (uint16_t)minor);
    for (int i = 0; i < kSlots; i++) setHeader(&m, i, 0, 0, recordAt(i, major));
    setHeader(&m, 0, kHdmi, 0, recordAt(0, major));
    setHeader(&m, 1, kDsi, 0, recordAt(1, major));
    memset(&m[recordAt(0, major)], 0x5a, recordSize(major));
    memset(&m[recordAt(kSlots, major)], 0xa5, m.size() - recordAt(kSlots, major));
    return m;
}

struct Both {
    Screen s[2];   // top (DSI 1, gamma LUT), bottom (DSI 0, 3D LUT)
    Both() {
        s[0].known = s[1].known = true;
        s[0].id = 1;
        s[1].cubic = true;
        s[0].mode[0] = s[1].mode[0] = 25000;
    }
};

// Not `apply`: with an Image* argument, std::apply is found too and is the better match.
std::string applyCal(Image* m, const Both& b) {
    std::string note;
    update(m, b.s, &note);
    return note;
}

int bcsh(const Image& m, size_t at, size_t field) { return get16(&m[at + kOffBcsh + 2 * field]); }

bool crcGood(const Image& m, size_t at, bool v3) {
    const uint8_t* r = &m[at];
    return get32(r + kV2Crc) == (uint32_t)crc32(0, r, (uInt)kV2Crc) &&
           (!v3 || get32(r + kV3Crc2) == (uint32_t)crc32(0, r, (uInt)kV3Crc2));
}

// True when the images are the same outside slot `a`'s and `b`'s headers and records.
bool sameOutside(const Image& was, const Image& now, int a, int b, int major) {
    if (was.size() != now.size()) return false;
    for (size_t i = 0; i < was.size(); i++) {
        bool inside = false;
        for (int s : { a, b }) {
            const size_t head = 8 + 12 * (size_t)s, at = recordAt(s, major);
            inside = inside || (i >= head && i < head + 12) || (i >= at && i < at + recordSize(major));
        }
        if (!inside && was[i] != now[i]) return false;
    }
    return true;
}

}  // namespace

TEST(NanoBaseparam, AStockImageStaysAsItIsUntilSomethingIsSet) {
    const Image was = stock();
    Image m = was;
    EXPECT_EQ("", applyCal(&m, Both()));
    EXPECT_TRUE(m == was);

    // A maker's DSI record with a mode and untouched colours is no calibration either.
    Image filled = stock();
    uint8_t* r = &filled[recordAt(1, 3)];
    put32(r + kOffScreen, kDsi);
    for (size_t f = 0; f < 4; f++) put16(r + kOffBcsh + 2 * f, 50);
    const Image filledWas = filled;
    EXPECT_EQ("", applyCal(&filled, Both()));
    EXPECT_TRUE(filled == filledWas);
}

TEST(NanoBaseparam, OnlyTheTwoScreensRecordsChange) {
    const Image was = stock();
    Image m = was;
    Both b;
    b.s[0].bcsh[0] = 60;
    b.s[1].bcsh[3] = 40;
    EXPECT_EQ("", applyCal(&m, b));
    EXPECT_TRUE(sameOutside(was, m, 1, 2, 3));   // the bottom in DSI 0's slot, the top in the first free one

    const size_t bottom = recordAt(1, 3), top = recordAt(2, 3);
    EXPECT_EQ(kDsi, slotType(m, 2));
    EXPECT_EQ(1u, slotId(m, 2));
    EXPECT_EQ(top, slotOffset(m, 2));
    EXPECT_EQ(0, memcmp(&m[top], "DISP_2", 6));
    EXPECT_EQ(kDsi, get32(&m[top + kOffScreen]));
    EXPECT_EQ(1u, get32(&m[top + kOffScreen + 4]));
    EXPECT_EQ(25000u, get32(&m[top + kOffScreen + 8]));
    EXPECT_EQ(60, bcsh(m, top, 0));
    EXPECT_EQ(50, bcsh(m, top, 3));
    EXPECT_EQ(50, bcsh(m, bottom, 0));
    EXPECT_EQ(40, bcsh(m, bottom, 3));
    EXPECT_TRUE(crcGood(m, top, true));
    EXPECT_TRUE(crcGood(m, bottom, true));

    // The same settings again change nothing, so nothing is written.
    const Image once = m;
    applyCal(&m, b);
    EXPECT_TRUE(m == once);
}

TEST(NanoBaseparam, LevelsGoInTheTableTheScreenUses) {
    Image m = stock();
    Both b;
    b.s[0].levels[0] = 80;
    b.s[1].levels[2] = 80;
    applyCal(&m, b);
    const uint8_t* top = &m[recordAt(2, 3)];
    EXPECT_EQ(1024, get16(top + kOffGamma));
    EXPECT_EQ(0, get16(top + kOffCubic));
    EXPECT_EQ(52428, get16(top + kOffGamma + 2 + 2 * 1023));          // the last red: 80 % of 65535
    EXPECT_EQ(65535, get16(top + kOffGamma + 2 + 2048 + 2 * 1023));   // green
    const uint8_t* bottom = &m[recordAt(1, 3)];
    EXPECT_EQ(0, get16(bottom + kOffGamma));
    EXPECT_EQ(729, get16(bottom + kOffCubic));
    EXPECT_EQ(4095, get16(bottom + kOffCubic + 2 + 2 * 8));                       // red is the fastest index
    EXPECT_EQ(3276, get16(bottom + kOffCubic + 2 + 4 * kCubicCap + 2 * 728));     // the last blue: 80 % of 4095
}

// A reset, and a factory reset, which clears the settings but keeps the partition.
TEST(NanoBaseparam, UntouchedSettingsClearAnEarlierCalibration) {
    Image m = stock();
    Both set;
    set.s[0].levels[0] = 80;
    applyCal(&m, set);
    const Image was = m;
    EXPECT_EQ("", applyCal(&m, Both()));
    EXPECT_TRUE(sameOutside(was, m, 1, 2, 3));
    EXPECT_EQ(0, get16(&m[recordAt(2, 3) + kOffGamma]));
    EXPECT_TRUE(crcGood(m, recordAt(2, 3), true));
    const Image cleared = m;
    applyCal(&m, Both());
    EXPECT_TRUE(m == cleared);
}

TEST(NanoBaseparam, AnUnknownImageIsLeftAlone) {
    Both b;
    b.s[0].bcsh[0] = 60;
    for (int minor : { 1, 2 }) {
        const Image was = stock(3, minor);
        Image m = was;
        EXPECT_NE("", applyCal(&m, b)) << minor;
        EXPECT_TRUE(m == was) << minor;
    }
    Image noMagic = stock();
    noMagic[0] = 0;
    const Image noMagicWas = noMagic;
    EXPECT_NE("", applyCal(&noMagic, b));
    EXPECT_TRUE(noMagic == noMagicWas);

    // Every 2.x has the shorter record with one CRC.
    const Image was = stock(2, 1);
    Image m = was;
    EXPECT_EQ("", applyCal(&m, b));
    EXPECT_TRUE(sameOutside(was, m, 1, 2, 2));
    EXPECT_EQ(60, bcsh(m, recordAt(2, 2), 0));
    EXPECT_TRUE(crcGood(m, recordAt(2, 2), false));
}

TEST(NanoBaseparam, ARecordInAnothersPlaceIsNotWritten) {
    Both b;
    b.s[0].bcsh[0] = 60;
    b.s[1].bcsh[0] = 60;
    // DSI 0's record would lie in the headers, in the HDMI record, or past the end.
    for (size_t at : { (size_t)16, recordAt(0, 3) + 100, kPartition - 100 }) {
        Image was = stock();
        setHeader(&was, 1, kDsi, 0, at);
        Image m = was;
        EXPECT_NE("", applyCal(&m, b)) << at;
        EXPECT_TRUE(sameOutside(was, m, 2, 2, 3)) << at;   // the top screen's only
        EXPECT_EQ(60, bcsh(m, recordAt(2, 3), 0)) << at;
    }
    // A free slot whose place is taken is passed over for the next one.
    Image shared = stock();
    setHeader(&shared, 2, 0, 0, recordAt(1, 3));
    const Image was = shared;
    EXPECT_EQ("", applyCal(&shared, b));
    EXPECT_TRUE(sameOutside(was, shared, 1, 3, 3));
    EXPECT_EQ(1u, slotId(shared, 3));
}

TEST(NanoBaseparam, AScreenThatWasNotFoundKeepsItsRecord) {
    Image m = stock();
    Both b;
    b.s[0].bcsh[0] = 60;
    b.s[1].bcsh[0] = 60;
    applyCal(&m, b);
    const Image was = m;
    b.s[0].known = false;
    b.s[0].bcsh[0] = b.s[1].bcsh[0] = 70;
    EXPECT_NE("", applyCal(&m, b));
    EXPECT_TRUE(sameOutside(was, m, 1, 1, 3));
    EXPECT_EQ(70, bcsh(m, recordAt(1, 3), 0));

    // Both on one controller cannot be: neither is written.
    Image same = was;
    b.s[0].known = true;
    b.s[0].id = 0;
    EXPECT_NE("", applyCal(&same, b));
    EXPECT_TRUE(same == was);
}

TEST(NanoBaseparam, OnlyChangedBlocksAreWrittenTheHeadersLast) {
    const Image was = stock();
    Image m = was;
    Both b;
    b.s[0].levels[0] = 80;
    applyCal(&m, b);
    const std::vector<Range> blocks = changedBlocks(was, m);
    ASSERT_FALSE(blocks.empty());
    EXPECT_EQ((size_t)0, blocks.back().at);
    Image written = was;
    size_t bytes = 0;
    for (const Range& r : blocks) {
        memcpy(&written[r.at], &m[r.at], r.size);
        bytes += r.size;
    }
    EXPECT_TRUE(written == m);
    EXPECT_TRUE(bytes <= 2 * (kV3Size + 2 * kBlock) + kBlock);
    EXPECT_TRUE(changedBlocks(m, m).empty());

    // A partition that does not end on a block.
    Image odd(kBlock + 10, 0), now = odd;
    now[kBlock + 9] = 1;
    const std::vector<Range> tail = changedBlocks(odd, now);
    ASSERT_EQ((size_t)1, tail.size());
    EXPECT_EQ(kBlock, tail[0].at);
    EXPECT_EQ((size_t)10, tail[0].size);
}
