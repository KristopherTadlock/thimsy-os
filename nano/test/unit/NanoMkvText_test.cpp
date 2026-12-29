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

// nano/NanoMkvText.h: which of a film's subtitles are listed, and their text out of the file's blocks.

#include "NanoMkvText.h"

#include <gtest/gtest.h>

using namespace mkvtext;

namespace {

// An EBML element with a short payload.
std::string el(const std::string& id, const std::string& payload) {
    return id + (char)(0x80 | payload.size()) + payload;
}
std::string byte(int v) { return std::string(1, (char)v); }

std::string encoding(const std::string& scope, const std::string& type, const std::string& compression) {
    return el("\x62\x40", el("\x50\x31", byte(0)) + el("\x50\x32", scope) + el("\x50\x33", type) +
                              el("\x50\x34", compression));
}
std::string algo(int v) { return el("\x42\x54", byte(v)); }

std::string deflated(const std::string& s) {
    uLongf n = compressBound((uLong)s.size());
    std::string out(n, '\0');
    EXPECT_EQ(Z_OK, compress(reinterpret_cast<Bytef*>(&out[0]), &n, reinterpret_cast<const Bytef*>(s.data()),
                             (uLong)s.size()));
    out.resize(n);
    return out;
}

constexpr size_t kMax = 256 * 1024;

}  // namespace

TEST(NanoMkvText, TheKindsThePlayerShows) {
    EXPECT_EQ(Kind::Srt, kindOf("S_TEXT/UTF8"));
    EXPECT_EQ(Kind::Ass, kindOf("S_TEXT/ASS"));
    EXPECT_EQ(Kind::Ass, kindOf("S_SSA"));
    EXPECT_EQ(Kind::Vtt, kindOf("S_TEXT/WEBVTT"));
    EXPECT_EQ(Kind::Vtt, kindOf("D_WEBVTT/SUBTITLES"));
    EXPECT_EQ(Kind::None, kindOf("S_VOBSUB"));
    EXPECT_EQ(Kind::None, kindOf("S_HDMV/PGS"));
}

TEST(NanoMkvText, APlainBlockStaysAsItIs) {
    std::string b = "Hello";
    const Packing p = packingOf("");
    EXPECT_TRUE(p.known);
    ASSERT_TRUE(unpack(p, b, kMax));
    EXPECT_EQ("Hello", b);
}

// What mkvmerge writes for a text subtitle: the letters shown were the packed bytes.
TEST(NanoMkvText, MkvmergesPackedSubtitleIsRead) {
    const Packing p = packingOf(encoding(byte(1), byte(0), algo(0)));
    EXPECT_TRUE(p.known);
    const std::string cue = "Where were you?\r\n<i>At home.</i>";
    std::string b = deflated(cue);
    ASSERT_TRUE(unpack(p, b, kMax));
    EXPECT_EQ(cue, b);
}

// An absent element means its default: the blocks, packed with zlib.
TEST(NanoMkvText, AbsentElementsMeanZlib) {
    EXPECT_TRUE(packingOf(el("\x62\x40", el("\x50\x34", ""))).zlib);
}

TEST(NanoMkvText, BytesLeftOffTheFrontComeBack) {
    const Packing p = packingOf(encoding(byte(1), byte(0), algo(3) + el("\x42\x55", "0,")));
    EXPECT_TRUE(p.known);
    std::string b = "0,Default,,0,0,0,,Hello";
    ASSERT_TRUE(unpack(p, b, kMax));
    EXPECT_EQ("0,0,Default,,0,0,0,,Hello", b);
}

TEST(NanoMkvText, OtherPackingsAreNotListed) {
    EXPECT_FALSE(packingOf(encoding(byte(1), byte(1), "")).known);        // encrypted
    EXPECT_FALSE(packingOf(encoding(byte(1), byte(0), algo(1))).known);   // bzip2
    const std::string zlib = encoding(byte(1), byte(0), algo(0));
    EXPECT_FALSE(packingOf(zlib + zlib).known);
}

// Only the track's header is packed, not its blocks.
TEST(NanoMkvText, APackedHeaderLeavesTheBlocksPlain) {
    const Packing p = packingOf(encoding(byte(2), byte(0), algo(0)));
    EXPECT_TRUE(p.known);
    EXPECT_FALSE(p.zlib);
}

TEST(NanoMkvText, ADamagedBlockIsLeftOut) {
    const Packing p = packingOf(encoding(byte(1), byte(0), algo(0)));
    std::string cut = deflated("Where were you last night?");
    cut.resize(cut.size() / 2);
    EXPECT_FALSE(unpack(p, cut, kMax));
    std::string plain = "not packed";
    EXPECT_FALSE(unpack(p, plain, kMax));
}

// A few hundred bytes that unpack to megabytes.
TEST(NanoMkvText, ABlockThatGrowsTooFarIsLeftOut) {
    const Packing p = packingOf(encoding(byte(1), byte(0), algo(0)));
    std::string b = deflated(std::string(8 * 1024 * 1024, 'a'));
    EXPECT_FALSE(unpack(p, b, kMax));
}

TEST(NanoMkvText, AnElementPastTheEndEndsTheReading) {
    std::string s = encoding(byte(1), byte(0), algo(0));
    s.resize(s.size() - 1);
    EXPECT_FALSE(packingOf(s).zlib);
    EXPECT_FALSE(packingOf(std::string(40, '\0')).zlib);
    EXPECT_TRUE(packingOf(byte(0x62)).known);
}

// A video site's subtitles, as FFmpeg puts them into a .webm or .mkv.
TEST(NanoMkvText, WebVttTextFollowsItsNameAndSettings) {
    EXPECT_EQ("Hello\nthere", cueOf("D_WEBVTT/SUBTITLES", "\n\nHello\nthere"));
    EXPECT_EQ("Hello", cueOf("D_WEBVTT/SUBTITLES", "intro\nline:0 align:start\nHello"));
    EXPECT_EQ("", cueOf("D_WEBVTT/SUBTITLES", "Hello"));
    EXPECT_EQ("One\nTwo\nThree", cueOf("S_TEXT/WEBVTT", "One\nTwo\nThree"));
    EXPECT_EQ("One\nTwo\nThree", cueOf("S_TEXT/UTF8", "One\nTwo\nThree"));
}

TEST(NanoMkvText, WebVttReferencesAreRead) {
    EXPECT_EQ(">> Rock & Roll", vttText("&gt;&gt; Rock &amp; Roll"));
    EXPECT_EQ("a <b>\xC2\xA0" "c", vttText("a &lt;b&gt;&nbsp;c"));
    EXPECT_EQ("\xE2\x80\x8E" "1\xE2\x80\x8F", vttText("&lrm;1&rlm;"));
    EXPECT_EQ("&lt;", vttText("&amp;lt;"));                   // read once
    EXPECT_EQ("R&B & &copy; &am", vttText("R&B & &copy; &am"));
}

// A recording written as a stream: its clusters have no size, and only the first one's subtitles showed.
TEST(NanoMkvText, AClusterWithoutASizeEndsAtTheNextElementAbove) {
    for (int64_t id : {0x1F43B675, 0x1C53BB6B, 0x1254C367, 0x114D9B74, 0x1549A966, 0x1654AE6B, 0x1043A770, 0x1941A469})
        EXPECT_TRUE(endsCluster(id)) << std::hex << id;       // Cluster, Cues, Tags and the others
    for (int64_t id : {0xE7, 0xA3, 0xA0, 0xA7, 0xAB, 0xAF, 0x5854, 0xEC, 0xBF})
        EXPECT_FALSE(endsCluster(id)) << std::hex << id;      // its time, its blocks, Void, CRC-32
}
