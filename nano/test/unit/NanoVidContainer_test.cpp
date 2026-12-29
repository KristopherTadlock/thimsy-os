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

// nano/NanoVidContainer.h: damaged and made-up MP4 and Matroska files end the reading early.

#include "NanoVidContainer.h"

#include <fcntl.h>
#include <limits.h>

#include <gtest/gtest.h>

#include "nano_test_fs.h"

using namespace vidbox;

namespace {

void be32(std::string& s, uint32_t v) { for (int i = 3; i >= 0; i--) s += (char)((v >> (i * 8)) & 0xFF); }
void be64(std::string& s, uint64_t v) { be32(s, (uint32_t)(v >> 32)); be32(s, (uint32_t)v); }
std::string box(const char* type, const std::string& body) {
    std::string s;
    be32(s, (uint32_t)body.size() + 8);
    return s + type + body;
}
// A box whose size is the 64-bit field, whatever it says.
std::string largeBox(const char* type, uint64_t size, const std::string& body) {
    std::string s;
    be32(s, 1);
    s += type;
    be64(s, size);
    return s + body;
}

// `bytes` as an open file.
class File {
public:
    explicit File(const std::string& bytes) : mDir("vidbox"), mSize((int64_t)bytes.size()) {
        mFd = ::open((mDir / "f").c_str(), O_RDWR | O_CREAT, 0600);
        if (mFd >= 0 && ::write(mFd, bytes.data(), bytes.size()) != (ssize_t)bytes.size()) { ::close(mFd); mFd = -1; }
    }
    ~File() { if (mFd >= 0) ::close(mFd); }
    int fd() const { return mFd; }
    int64_t size() const { return mSize; }

private:
    nanotest::TempDir mDir;
    int64_t mSize;
    int mFd = -1;
};

}  // namespace

TEST(NanoVidContainer, FindsABoxAndItsPayload) {
    File f(box("ftyp", "isom") + largeBox("free", 16 + 3, "abc") + box("moov", "hello"));
    ASSERT_GE(f.fd(), 0);
    int64_t off = 0, len = 0;
    ASSERT_TRUE(findBox(f.fd(), 0, f.size(), "moov", off, len));
    EXPECT_EQ(5, len);
    EXPECT_EQ(f.size() - 5, off);
    ASSERT_TRUE(findBox(f.fd(), 0, f.size(), "free", off, len));
    EXPECT_EQ(3, len);
    EXPECT_FALSE(findBox(f.fd(), 0, f.size(), "udta", off, len));
}

TEST(NanoVidContainer, ASizeOfZeroReachesTheEnd) {
    std::string s = box("ftyp", "isom");
    be32(s, 0);
    File f(s + "mdat" + "0123456789");
    int64_t off = 0, len = 0;
    ASSERT_TRUE(findBox(f.fd(), 0, f.size(), "mdat", off, len));
    EXPECT_EQ(10, len);
}

// The walk that never ended: a 64-bit size with its top bit set is a step back to the box before.
TEST(NanoVidContainer, ASizeThatStepsBackEndsTheWalk) {
    const std::string first = box("free", "12345678");
    File f(first + largeBox("skip", (uint64_t)0 - first.size(), "") + box("moov", "x"));
    int64_t off = 0, len = 0;
    EXPECT_FALSE(findBox(f.fd(), 0, f.size(), "moov", off, len));
    std::vector<std::pair<int64_t, int64_t>> all;
    eachBox(f.fd(), 0, f.size(), "free", kMaxTraks, all);
    EXPECT_EQ(1u, all.size());
    File g(largeBox("moov", UINT64_MAX, "x"));              // nor is it a payload of negative length
    EXPECT_FALSE(findBox(g.fd(), 0, g.size(), "moov", off, len));
    File h(largeBox("moov", 8, "x"));                       // shorter than its own header
    EXPECT_FALSE(findBox(h.fd(), 0, h.size(), "moov", off, len));
}

TEST(NanoVidContainer, ABoxPastTheEndIsNotRead) {
    std::string s;
    be32(s, 100);
    File f(s + "moov" + "short");
    int64_t off = 0, len = 0;
    EXPECT_FALSE(findBox(f.fd(), 0, f.size(), "moov", off, len));
    EXPECT_FALSE(findBox(f.fd(), f.size(), f.size(), "moov", off, len));
}

TEST(NanoVidContainer, TheNumberOfTracksIsCapped) {
    std::string s;
    for (int i = 0; i < 10; i++) s += box("trak", "");
    File f(s);
    std::vector<std::pair<int64_t, int64_t>> traks;
    eachBox(f.fd(), 0, f.size(), "trak", 4, traks);
    EXPECT_EQ(4u, traks.size());
}

TEST(NanoVidContainer, ATableHasNoMoreEntriesThanItsBoxHolds) {
    EXPECT_EQ(3u, tableEntries(3, 8 + 3 * 8, 8, 8));
    EXPECT_EQ(3u, tableEntries(0xFFFFFFFFu, 8 + 3 * 8 + 7, 8, 8));
    EXPECT_EQ(0u, tableEntries(5, 8, 8, 8));
    EXPECT_EQ(0u, tableEntries(5, 0, 8, 8));
    EXPECT_EQ(kMaxTableEntries, tableEntries(0xFFFFFFFFu, INT64_MAX, 8, 4));
}

TEST(NanoVidContainer, SamplesFollowTheirChunks) {
    // Chunks 1 and 2 hold two samples each, from chunk 3 on one each.
    const std::vector<int64_t> at = sampleOffsets({100, 200, 300, 400}, {{1, 2}, {3, 1}}, {10, 20, 30, 40, 50, 60}, 1000);
    EXPECT_EQ((std::vector<int64_t>{100, 110, 200, 230, 300, 400}), at);
}

TEST(NanoVidContainer, SamplesOutsideTheFileAreMarked) {
    EXPECT_EQ((std::vector<int64_t>{90, -1, -1, 10}),
              sampleOffsets({90, 10}, {{1, 3}}, {10, 10, 0, 5}, 100));
    EXPECT_EQ((std::vector<int64_t>{-1, -1}), sampleOffsets({UINT64_MAX, (uint64_t)INT64_MAX + 1}, {{1, 1}}, {1, 1}, 100));
}

// 100000 chunks against 100000 runs of no samples: once ten thousand million steps.
TEST(NanoVidContainer, ManyEmptyChunksAreOnePass) {
    std::vector<ChunkRun> runs;
    for (uint32_t i = 0; i < kMaxTableEntries; i++) runs.push_back({i + 1, 0});
    EXPECT_TRUE(sampleOffsets(std::vector<uint64_t>(kMaxTableEntries, 0), runs, {1}, 100).empty());
    EXPECT_TRUE(sampleOffsets({1}, {}, {1}, 100).empty());
}

TEST(NanoVidContainer, MatroskaTimesThatDoNotFitAreRefused) {
    EXPECT_EQ(1500000000, ticksToNs(1000, 500, 1000000));
    EXPECT_EQ(900000000, ticksToNs(1000, -100, 1000000));
    EXPECT_EQ(-1, ticksToNs(0, -1, 1000000));
    EXPECT_EQ(-1, ticksToNs(INT64_MAX, 1, 1));
    EXPECT_EQ(-1, ticksToNs(INT64_MAX / 2, 0, 1000000));
}

// The second part of a split film, on Linux: its own times begin at ten minutes, the position at 0.
TEST(NanoVidContainer, ALatePartsTimesCountFromItsStart) {
    EXPECT_DOUBLE_EQ(5.0, playerSec(605.0, 600000000));
    EXPECT_DOUBLE_EQ(605.0, playerSec(605.0, 0));            // Android: the position is the file's own time
    EXPECT_DOUBLE_EQ(5.5, playerSec(5.0, -500000));          // sound that begins before the picture
}

TEST(NanoVidContainer, ShownTextIsCutAtAWholeCharacter) {
    std::string s(100, 'a');
    cutCueText(s);
    EXPECT_EQ(100u, s.size());
    s = std::string(kMaxCueText - 1, 'a') + "\xC3\xA9" + "b";
    cutCueText(s);
    EXPECT_EQ(std::string(kMaxCueText - 1, 'a'), s);
}

// A small packed block unpacks to 256 KB: thousands of cues that kept that room filled the memory.
TEST(NanoVidContainer, ShownTextGivesBackItsBlocksRoom) {
    std::string cut((size_t)kMaxCueRaw, 'a');
    cutCueText(cut);
    EXPECT_EQ(kMaxCueText, cut.size());
    EXPECT_LE(cut.capacity(), 2 * kMaxCueText);
    std::string shortText = "Hi";                            // all but this was tags
    shortText.reserve((size_t)kMaxCueRaw);
    cutCueText(shortText);
    EXPECT_EQ("Hi", shortText);
    EXPECT_LE(shortText.capacity(), 2 * kMaxCueText);
}

TEST(NanoVidContainer, StyleNumbersStayInRange) {
    EXPECT_EQ(42, styleInt("42", 0, 100));
    EXPECT_EQ(100, styleInt("99999999999999999999", 0, 100));
    EXPECT_EQ(-5, styleInt("-2147483649", -5, 100));
    EXPECT_FLOAT_EQ(1.5f, styleFloat("1.5", 0.0f, 10.0f));
    EXPECT_FLOAT_EQ(-2.0f, styleFloat(" -2", -5.0f, 10.0f));
    EXPECT_FLOAT_EQ(0.0f, styleFloat("inf", 0.0f, 10.0f));
    EXPECT_FLOAT_EQ(0.0f, styleFloat("nan", 0.0f, 10.0f));
    EXPECT_FLOAT_EQ(10.0f, styleFloat("1e999", 0.0f, 10.0f));
    EXPECT_TRUE(startsNumber("+.5"));
    EXPECT_FALSE(startsNumber("-inf"));
    EXPECT_FALSE(startsNumber(""));
}
