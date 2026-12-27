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

// nano/NanoDvbSub.cpp on small broadcast recordings made here: when a subtitle shows, what it looks
// like, and what a damaged or made-up file may not do.

#include "NanoDvbSub.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <map>

#include <gtest/gtest.h>

#include "nano_test_fs.h"

namespace {

using Bytes = std::vector<uint8_t>;
using Zero = NanoDvbSub::Zero;

constexpr int kPmtPid = 0x100, kVideoPid = 0x101, kAudioPid = 0x102, kSubPid = 0x103;
constexpr int64_t kSecond = 90000;                    // PTS ticks
constexpr int64_t kBroadcast = 19300 * kSecond;       // where the clock stands when the recording starts

void put16(Bytes& b, int v) { b.push_back((uint8_t)(v >> 8)); b.push_back((uint8_t)v); }
void append(Bytes& b, const Bytes& more) { b.insert(b.end(), more.begin(), more.end()); }

// ---- the transport stream ----

struct Stream { int type; int pid; Bytes descriptors; };

// A language in a subtitling descriptor: its page and the one it shares.
struct Language { const char* code; int page, shared; };

Bytes subtitling(const std::vector<Language>& languages) {
    Bytes b = {0x59, (uint8_t)(8 * languages.size())};
    for (const Language& l : languages) {
        append(b, {(uint8_t)l.code[0], (uint8_t)l.code[1], (uint8_t)l.code[2], 0x10});
        put16(b, l.page);
        put16(b, l.shared);
    }
    return b;
}

const Bytes kSubtitling = subtitling({{"eng", 1, 1}});
const Bytes kTeletext = {0x56, 5, 'e', 'n', 'g', 0x09, 0x00};

class Ts {
public:
    Bytes out;

    // One packet; a short payload is filled up with an adaptation field.
    void packet(int pid, const uint8_t* p, size_t n, bool start) {
        const int cc = mCc[pid]++ & 0x0f;
        out.push_back(0x47);
        out.push_back((uint8_t)((start ? 0x40 : 0) | (pid >> 8)));
        out.push_back((uint8_t)pid);
        out.push_back((uint8_t)((n < 184 ? 0x30 : 0x10) | cc));
        if (n < 184) {
            const size_t fill = 184 - n;
            out.push_back((uint8_t)(fill - 1));
            if (fill > 1) out.push_back(0x00);
            for (size_t i = 2; i < fill; i++) out.push_back(0xff);
        }
        out.insert(out.end(), p, p + n);
    }

    void split(int pid, const Bytes& data) {
        for (size_t at = 0; at < data.size(); at += 184)
            packet(pid, data.data() + at, std::min<size_t>(184, data.size() - at), at == 0);
    }

    // A table with its length and its CRC.
    void section(int pid, int table, const Bytes& body) {
        Bytes s = {0x00, (uint8_t)table};             // pointer_field, table_id
        put16(s, 0xb000 | (int)(body.size() + 4));
        append(s, body);
        uint32_t crc = 0xffffffffu;
        for (size_t i = 1; i < s.size(); i++) {
            crc ^= (uint32_t)s[i] << 24;
            for (int bit = 0; bit < 8; bit++) crc = (crc << 1) ^ ((crc & 0x80000000u) ? 0x04c11db7u : 0u);
        }
        put16(s, (int)(crc >> 16));
        put16(s, (int)(crc & 0xffff));
        split(pid, s);
    }

    // The channels, each by its table's PID; they are numbered 1, 2, ...
    void channels(const std::vector<int>& pmtPids) {
        Bytes pat = {0, 1, 0xc1, 0, 0};
        for (size_t i = 0; i < pmtPids.size(); i++) {
            put16(pat, (int)i + 1);
            put16(pat, 0xe000 | pmtPids[i]);
        }
        section(0, 0x00, pat);
    }

    void channel(int number, int pmtPid, const std::vector<Stream>& streams) {
        Bytes pmt;
        put16(pmt, number);
        append(pmt, {0xc1, 0, 0});
        put16(pmt, 0xe000 | kVideoPid);
        put16(pmt, 0xf000);
        for (const Stream& s : streams) {
            pmt.push_back((uint8_t)s.type);
            put16(pmt, 0xe000 | s.pid);
            put16(pmt, 0xf000 | (int)s.descriptors.size());
            append(pmt, s.descriptors);
        }
        section(pmtPid, 0x02, pmt);
    }

    void program(const std::vector<Stream>& streams) {
        channels({kPmtPid});
        channel(1, kPmtPid, streams);
    }

    void pes(int pid, int streamId, int64_t pts, const Bytes& payload) {
        pts &= (int64_t(1) << 33) - 1;
        Bytes p = {0, 0, 1, (uint8_t)streamId};
        put16(p, (int)payload.size() + 8);
        append(p, {0x80, 0x80, 5, (uint8_t)(0x21 | ((pts >> 29) & 0x0e)), (uint8_t)(pts >> 22),
                   (uint8_t)(((pts >> 14) & 0xfe) | 1), (uint8_t)(pts >> 7), (uint8_t)(((pts << 1) & 0xfe) | 1)});
        append(p, payload);
        split(pid, p);
    }

    void video(int64_t pts) { pes(kVideoPid, 0xe0, pts, Bytes(20, 0x55)); }
    void audio(int64_t pts) { pes(kAudioPid, 0xc0, pts, Bytes(20, 0x55)); }
    void subtitle(int64_t pts, const Bytes& segments, int pid = kSubPid) {
        Bytes p = {0x20, 0x00};                       // data_identifier, subtitle_stream_id
        append(p, segments);
        p.push_back(0xff);
        pes(pid, 0xbd, pts, p);
    }

    void nothing(int packets) {
        const Bytes p(184, 0xff);
        for (int i = 0; i < packets; i++) packet(0x1fff, p.data(), p.size(), false);
    }

private:
    std::map<int, int> mCc;
};

// ---- the subtitle segments ----

Bytes segment(int type, const Bytes& body, int page = 1) {
    Bytes s = {0x0f, (uint8_t)type};
    put16(s, page);
    put16(s, (int)body.size());
    append(s, body);
    return s;
}

struct At { int id, x, y; };

// The page: which regions show, and where. A new epoch forgets the regions and colours before it.
Bytes pageOf(int version, const std::vector<At>& regions, int timeout = 60, bool newEpoch = false, int page = 1) {
    Bytes b = {(uint8_t)timeout, (uint8_t)((version << 4) | (newEpoch ? 0x08 : 0x00))};
    for (const At& r : regions) {
        b.push_back((uint8_t)r.id);
        b.push_back(0xff);
        put16(b, r.x);
        put16(b, r.y);
    }
    return segment(0x10, b, page);
}

constexpr int k16Colours = 0x48, k256Colours = 0x6c;   // a region's level and depth

// A region filled with colour 1 of colour table 0.
Bytes regionOf(int id, int version, int w, int h, const std::vector<At>& objects = {}, int page = 1,
               int depth = k16Colours) {
    Bytes b = {(uint8_t)id, (uint8_t)((version << 4) | 0x08)};
    put16(b, w);
    put16(b, h);
    append(b, {(uint8_t)depth, 0x00, 0x01, 0x10});    // colour table 0, fill colour 1
    for (const At& o : objects) {
        put16(b, o.id);
        put16(b, o.x);
        put16(b, o.y);
    }
    return segment(0x11, b, page);
}

struct Colour { int id, y, cr, cb, transparency; };

// Colours of colour table 0, for a region of either depth.
Bytes coloursOf(int version, const std::vector<Colour>& colours, int page = 1) {
    Bytes b = {0x00, (uint8_t)(version << 4)};
    for (const Colour& c : colours)
        append(b, {(uint8_t)c.id, 0x61, (uint8_t)c.y, (uint8_t)c.cr, (uint8_t)c.cb, (uint8_t)c.transparency});
    return segment(0x12, b, page);
}

// The canvas regions are placed on; with x or y, in a window of it.
Bytes canvasOf(int version, int w, int h, int x = 0, int y = 0) {
    const bool window = x > 0 || y > 0;
    Bytes b = {(uint8_t)((version << 4) | (window ? 0x08 : 0x00))};
    put16(b, w - 1);
    put16(b, h - 1);
    if (window) {
        put16(b, x);
        put16(b, w - 1);
        put16(b, y);
        put16(b, h - 1);
    }
    return segment(0x14, b);
}

// An object: its top field's pixel data, used for both fields.
Bytes objectOf(int id, const Bytes& field, int page = 1) {
    Bytes b;
    put16(b, id);
    b.push_back(0x00);
    put16(b, (int)field.size());
    put16(b, 0);
    append(b, field);
    return segment(0x13, b, page);
}

// A whole subtitle: one region of w x h at (x, y).
Bytes subtitleAt(int version, int x, int y, int w = 8, int h = 4) {
    Bytes s = pageOf(version, {{0, x, y}}, 60, true);
    append(s, regionOf(0, version, w, h));
    return s;
}

// ---- reading it ----

class Recording {
public:
    explicit Recording(const Bytes& bytes) : mDir("dvbsub"), mPath(mDir / "rec.ts") {
        const int fd = ::open(mPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        EXPECT_GE(fd, 0);
        size_t at = 0;
        while (fd >= 0 && at < bytes.size()) {
            const ssize_t n = ::write(fd, bytes.data() + at, bytes.size() - at);
            if (n <= 0) { ADD_FAILURE() << "write"; break; }
            at += (size_t)n;
        }
        if (fd >= 0) ::close(fd);
    }
    const std::string& path() const { return mPath; }

private:
    nanotest::TempDir mDir;
    std::string mPath;
};

int probed(const Ts& ts) {
    const Recording rec(ts.out);
    const std::vector<NanoDvbSub::Track> tracks = NanoDvbSub::probe(rec.path());
    return tracks.empty() ? -1 : tracks[0].pid;
}

// The tracks of a recording as "PID language page/shared", one after the other.
std::string tracksOf(const Ts& ts) {
    const Recording rec(ts.out);
    std::string all;
    for (const NanoDvbSub::Track& t : NanoDvbSub::probe(rec.path())) {
        if (!all.empty()) all += ", ";
        all += std::to_string(t.pid) + " " + (t.lang.empty() ? "?" : t.lang) + " " + std::to_string(t.pages[0]) +
               "/" + std::to_string(t.pages[1]);
    }
    return all;
}

std::string tracksWith(const Bytes& descriptors) {
    Ts ts;
    ts.program({{0x02, kVideoPid, {}}, {0x06, kSubPid, descriptors}});
    ts.nothing(4);
    return tracksOf(ts);
}

// All that is in a stream, whatever its pages.
NanoDvbSub::Track wholeStream(int pid) {
    NanoDvbSub::Track t;
    t.pid = pid;
    return t;
}
const NanoDvbSub::Track kSub = wholeStream(kSubPid);

using Pixel = std::array<uint8_t, 4>;

Pixel pixel(const NanoDvbSub::Region& r, int x, int y) {
    Bytes rgba;
    r.paint(rgba);
    EXPECT_EQ(rgba.size(), (size_t)r.w * (size_t)r.h * 4);
    const size_t at = ((size_t)y * (size_t)r.w + (size_t)x) * 4;
    if (at + 4 > rgba.size()) return {};
    return {rgba[at], rgba[at + 1], rgba[at + 2], rgba[at + 3]};
}

const std::vector<Stream> kUsual = {{0x02, kVideoPid, {}}, {0x03, kAudioPid, {}}, {0x06, kSubPid, kSubtitling}};

}  // namespace

// ---- when a subtitle shows ----

TEST(NanoDvbSub, TimesCountFromTheFirstPicture) {
    Ts ts;
    ts.program(kUsual);
    ts.video(kBroadcast);
    ts.subtitle(kBroadcast + 2 * kSecond, subtitleAt(1, 100, 500));
    ts.subtitle(kBroadcast + 5 * kSecond, pageOf(2, {}));
    const Recording rec(ts.out);
    NanoDvbSub sub;
    ASSERT_TRUE(sub.open(rec.path(), kSub));
    ASSERT_EQ(sub.regions().size(), 1u);
    EXPECT_DOUBLE_EQ(sub.regions()[0].startSec, 2.0);
    EXPECT_DOUBLE_EQ(sub.regions()[0].endSec, 5.0);
    EXPECT_EQ(sub.regions()[0].x, 100);
    EXPECT_EQ(sub.regions()[0].y, 500);
}

// The system's extractor starts at the earliest stream, NanoTsDemux at the first picture.
TEST(NanoDvbSub, TimesCountFromThePlayersZero) {
    Ts ts;
    ts.program(kUsual);
    ts.video(kBroadcast + kSecond);
    ts.audio(kBroadcast);
    ts.subtitle(kBroadcast + 3 * kSecond, subtitleAt(1, 0, 0));
    const Recording rec(ts.out);
    NanoDvbSub sub;
    ASSERT_TRUE(sub.open(rec.path(), kSub, nullptr, Zero::FirstVideo));
    EXPECT_DOUBLE_EQ(sub.regions()[0].startSec, 2.0);
    ASSERT_TRUE(sub.open(rec.path(), kSub, nullptr, Zero::EarliestStream));
    EXPECT_DOUBLE_EQ(sub.regions()[0].startSec, 3.0);
}

TEST(NanoDvbSub, TheClockMayStartAgainDuringTheRecording) {
    const int64_t wrap = int64_t(1) << 33;
    Ts ts;
    ts.program(kUsual);
    ts.video(wrap - 2 * kSecond);
    ts.subtitle(wrap - kSecond, subtitleAt(1, 0, 0));
    ts.subtitle(wrap + kSecond, subtitleAt(2, 8, 0));
    const Recording rec(ts.out);
    NanoDvbSub sub;
    ASSERT_TRUE(sub.open(rec.path(), kSub));
    ASSERT_EQ(sub.regions().size(), 2u);
    EXPECT_DOUBLE_EQ(sub.regions()[0].startSec, 1.0);
    EXPECT_DOUBLE_EQ(sub.regions()[0].endSec, 3.0);
    EXPECT_DOUBLE_EQ(sub.regions()[1].startSec, 3.0);
}

TEST(NanoDvbSub, SubtitlesOutOfOrderAreSorted) {
    Ts ts;
    ts.program(kUsual);
    ts.video(kBroadcast);
    ts.subtitle(kBroadcast + 5 * kSecond, subtitleAt(1, 5, 0));
    ts.subtitle(kBroadcast + 3 * kSecond, subtitleAt(2, 3, 0));
    const Recording rec(ts.out);
    NanoDvbSub sub;
    ASSERT_TRUE(sub.open(rec.path(), kSub));
    ASSERT_EQ(sub.regions().size(), 2u);
    EXPECT_EQ(sub.regions()[0].x, 3);
    EXPECT_DOUBLE_EQ(sub.regions()[0].startSec, 3.0);
    EXPECT_DOUBLE_EQ(sub.regions()[0].endSec, 5.0);
    EXPECT_EQ(sub.regions()[1].x, 5);
}

TEST(NanoDvbSub, ASubtitleGoesWhenItsTimeIsOut) {
    Ts ts;
    ts.program(kUsual);
    ts.video(kBroadcast);
    const auto shownFor = [](int version, int timeout) {
        Bytes s = pageOf(version, {{0, version, 0}}, timeout, true);
        append(s, regionOf(0, version, 8, 4));
        return s;
    };
    ts.subtitle(kBroadcast + 1 * kSecond, shownFor(1, 2));
    ts.subtitle(kBroadcast + 90 * kSecond, shownFor(2, 20));
    ts.subtitle(kBroadcast + 95 * kSecond, shownFor(3, 0));       // says no time
    const Recording rec(ts.out);
    NanoDvbSub sub;
    ASSERT_TRUE(sub.open(rec.path(), kSub));
    ASSERT_EQ(sub.regions().size(), 3u);
    EXPECT_DOUBLE_EQ(sub.regions()[0].endSec, 3.0);
    EXPECT_DOUBLE_EQ(sub.regions()[1].endSec, 95.0);
    EXPECT_DOUBLE_EQ(sub.regions()[2].endSec, 103.0);
}

// Broadcasters send a page again for those who tune in later.
TEST(NanoDvbSub, APageSentAgainStaysAndIsKeptOnce) {
    Ts ts;
    ts.program(kUsual);
    ts.video(kBroadcast);
    for (const int at : {1, 5}) {
        Bytes s = pageOf(1, {{0, 0, 0}}, 5, at == 1);
        append(s, regionOf(0, 1, 8, 4));
        ts.subtitle(kBroadcast + at * kSecond, s);
    }
    const Recording rec(ts.out);
    NanoDvbSub sub;
    ASSERT_TRUE(sub.open(rec.path(), kSub));
    ASSERT_EQ(sub.regions().size(), 1u);
    EXPECT_DOUBLE_EQ(sub.regions()[0].startSec, 1.0);
    EXPECT_DOUBLE_EQ(sub.regions()[0].endSec, 10.0);
}

TEST(NanoDvbSub, ARegionMayChangeUnderTheSamePage) {
    Ts ts;
    ts.program(kUsual);
    ts.video(kBroadcast);
    ts.subtitle(kBroadcast + 1 * kSecond, subtitleAt(1, 0, 0, 8, 4));
    Bytes s = pageOf(1, {{0, 0, 0}});
    append(s, regionOf(0, 2, 8, 6));
    ts.subtitle(kBroadcast + 3 * kSecond, s);
    const Recording rec(ts.out);
    NanoDvbSub sub;
    ASSERT_TRUE(sub.open(rec.path(), kSub));
    ASSERT_EQ(sub.regions().size(), 2u);
    EXPECT_EQ(sub.regions()[0].h, 4);
    EXPECT_DOUBLE_EQ(sub.regions()[0].endSec, 3.0);
    EXPECT_EQ(sub.regions()[1].h, 6);
}

TEST(NanoDvbSub, OneSubtitleMayComeInTwoPieces) {
    Ts ts;
    ts.program(kUsual);
    ts.video(kBroadcast);
    ts.subtitle(kBroadcast + kSecond, pageOf(1, {{0, 0, 0}}, 60, true));
    ts.subtitle(kBroadcast + kSecond, regionOf(0, 1, 8, 4));
    const Recording rec(ts.out);
    NanoDvbSub sub;
    ASSERT_TRUE(sub.open(rec.path(), kSub));
    ASSERT_EQ(sub.regions().size(), 1u);
    EXPECT_DOUBLE_EQ(sub.regions()[0].startSec, 1.0);
}

// ---- which stream ----

TEST(NanoDvbSub, OtherPrivateStreamsAreNotSubtitles) {
    Ts teletext;
    teletext.program({{0x02, kVideoPid, {}}, {0x06, 0x110, kTeletext}});
    teletext.nothing(4);
    EXPECT_EQ(probed(teletext), -1);
    Ts ac3;
    ac3.program({{0x02, kVideoPid, {}}, {0x06, 0x110, {0x6a, 1, 0}}});
    ac3.nothing(4);
    EXPECT_EQ(probed(ac3), -1);
    Ts both;
    both.program({{0x02, kVideoPid, {}}, {0x06, 0x110, kTeletext}, {0x06, kSubPid, kSubtitling}});
    both.nothing(4);
    EXPECT_EQ(probed(both), kSubPid);
}

// Some tools leave the descriptor out; then nothing says the stream is something else.
TEST(NanoDvbSub, APrivateStreamWithNoDescriptorMayBeSubtitles) {
    Ts ts;
    ts.program({{0x02, kVideoPid, {}}, {0x06, kSubPid, {0x0a, 4, 'e', 'n', 'g', 0}}});
    ts.nothing(4);
    EXPECT_EQ(probed(ts), kSubPid);
}

TEST(NanoDvbSub, AFileThatIsNoTransportStreamHasNone) {
    Ts none;
    none.out.assign(4000, 0x00);
    none.out[10] = 0x47;
    EXPECT_EQ(probed(none), -1);
}

// Two languages in one stream use the same region numbers, each on its own page.
TEST(NanoDvbSub, EachLanguageOfAStreamIsATrackAndShowsItsOwn) {
    Ts ts;
    ts.program({{0x02, kVideoPid, {}}, {0x06, kSubPid, subtitling({{"eng", 1, 1}, {"deu", 2, 2}})}});
    ts.video(kBroadcast);
    Bytes s;
    for (const int page : {1, 2}) {
        append(s, pageOf(1, {{0, page, 0}}, 60, true, page));
        append(s, regionOf(0, 1, 8, 4, {}, page));
    }
    ts.subtitle(kBroadcast + kSecond, s);
    const Recording rec(ts.out);
    const std::vector<NanoDvbSub::Track> tracks = NanoDvbSub::probe(rec.path());
    ASSERT_EQ(tracks.size(), 2u);
    EXPECT_EQ(tracks[0].lang, "eng");
    EXPECT_EQ(tracks[1].lang, "deu");
    for (const int page : {1, 2}) {
        NanoDvbSub sub;
        ASSERT_TRUE(sub.open(rec.path(), tracks[(size_t)page - 1]));
        ASSERT_EQ(sub.regions().size(), 1u);
        EXPECT_EQ(sub.regions()[0].x, page);
    }
}

TEST(NanoDvbSub, EachStreamIsATrackAndShowsItsOwn) {
    constexpr int kSecondPid = 0x104;
    Ts ts;
    ts.program({{0x02, kVideoPid, {}},
                {0x06, kSubPid, kSubtitling},
                {0x06, kSecondPid, subtitling({{"deu", 1, 1}})}});
    ts.video(kBroadcast);
    ts.subtitle(kBroadcast + kSecond, subtitleAt(1, 1, 0));
    ts.subtitle(kBroadcast + kSecond, subtitleAt(1, 2, 0), kSecondPid);
    EXPECT_EQ(tracksOf(ts), "259 eng -1/-1, 260 deu -1/-1");
    const Recording rec(ts.out);
    const std::vector<NanoDvbSub::Track> tracks = NanoDvbSub::probe(rec.path());
    ASSERT_EQ(tracks.size(), 2u);
    NanoDvbSub sub;
    ASSERT_TRUE(sub.open(rec.path(), tracks[1]));
    ASSERT_EQ(sub.regions().size(), 1u);
    EXPECT_EQ(sub.regions()[0].x, 2);
}

// German says it shares English's own page, where the same numbers are used for other pictures. Whether English's
// region has the version of German's or another, German shows its own size, pixels and colours.
TEST(NanoDvbSub, AnotherLanguagesOwnPageIsNotShared) {
    for (const int version : {1, 2}) {
        Ts ts;
        ts.program({{0x02, kVideoPid, {}}, {0x06, kSubPid, subtitling({{"eng", 1, 1}, {"deu", 2, 1}})}});
        ts.video(kBroadcast);
        Bytes s = pageOf(1, {{0, 2, 0}}, 60, true, 2);
        append(s, regionOf(0, 1, 8, 4, {{0, 0, 0}}, 2));
        append(s, coloursOf(1, {{1, 16, 128, 128, 0}, {2, 235, 128, 128, 0}}, 2));
        append(s, objectOf(0, {0x11, 0x20, 0x00, 0xf0}, 2));              // colour 2
        append(s, pageOf(1, {{0, 1, 0}}, 60, true, 1));
        append(s, regionOf(0, version, 16, 4, {{0, 0, 0}}, 1));
        append(s, coloursOf(2, {{1, 126, 128, 128, 0}, {2, 126, 128, 128, 0}}, 1));
        append(s, objectOf(0, {0x11, 0x12, 0x00, 0xf0}, 1));              // colours 1, 2
        ts.subtitle(kBroadcast + kSecond, s);
        EXPECT_EQ(tracksOf(ts), "259 eng 1/1, 259 deu 2/2");
        const Recording rec(ts.out);
        const std::vector<NanoDvbSub::Track> tracks = NanoDvbSub::probe(rec.path());
        ASSERT_EQ(tracks.size(), 2u);
        NanoDvbSub sub;
        ASSERT_TRUE(sub.open(rec.path(), tracks[1]));
        ASSERT_EQ(sub.regions().size(), 1u);
        const NanoDvbSub::Region& r = sub.regions()[0];
        EXPECT_EQ(r.x, 2);
        EXPECT_EQ(r.w, 8);
        EXPECT_EQ(pixel(r, 0, 0), (Pixel{255, 255, 255, 255}));
        EXPECT_EQ(pixel(r, 1, 0), (Pixel{0, 0, 0, 255}));
    }
}

// Colours and objects on a page that is no language's own are there for each of them.
TEST(NanoDvbSub, ASharedPageBringsColoursAndObjects) {
    Ts ts;
    ts.program({{0x02, kVideoPid, {}}, {0x06, kSubPid, subtitling({{"eng", 1, 3}, {"deu", 2, 3}})}});
    ts.video(kBroadcast);
    Bytes s;
    for (const int page : {1, 2}) {
        append(s, pageOf(1, {{0, page, 0}}, 60, true, page));
        append(s, regionOf(0, 1, 8, 4, {{7, 0, 0}}, page));
    }
    append(s, coloursOf(1, {{1, 16, 128, 128, 0}, {2, 235, 128, 128, 0}}, 3));
    append(s, objectOf(7, {0x11, 0x20, 0x00, 0xf0}, 3));                  // colour 2
    append(s, pageOf(2, {{0, 9, 0}}, 60, true, 3));                       // does not belong there
    ts.subtitle(kBroadcast + kSecond, s);
    EXPECT_EQ(tracksOf(ts), "259 eng 1/3, 259 deu 2/3");
    const Recording rec(ts.out);
    const std::vector<NanoDvbSub::Track> tracks = NanoDvbSub::probe(rec.path());
    ASSERT_EQ(tracks.size(), 2u);
    for (const int page : {1, 2}) {
        NanoDvbSub sub;
        ASSERT_TRUE(sub.open(rec.path(), tracks[(size_t)page - 1]));
        ASSERT_EQ(sub.regions().size(), 1u);
        const NanoDvbSub::Region& r = sub.regions()[0];
        EXPECT_EQ(r.x, page);
        EXPECT_EQ(pixel(r, 0, 0), (Pixel{255, 255, 255, 255}));
        EXPECT_EQ(pixel(r, 1, 0), (Pixel{0, 0, 0, 255}));
    }
}

TEST(NanoDvbSub, ADescriptorMayBeOdd) {
    // The same language twice is two sets of pictures; the same page twice is one.
    EXPECT_EQ(tracksWith(subtitling({{"eng", 1, 1}, {"eng", 2, 2}})), "259 eng 1/1, 259 eng 2/2");
    EXPECT_EQ(tracksWith(subtitling({{"eng", 1, 1}, {"deu", 1, 1}})), "259 eng -1/-1");
    EXPECT_EQ(tracksWith(subtitling({{"und", 7, 7}, {"eng", 7, 7}, {"deu", 8, 8}})), "259 eng 7/7, 259 deu 8/8");
    // Languages in capitals, not said, and no letters.
    EXPECT_EQ(tracksWith(subtitling({{"ENG", 1, 1}, {"und", 2, 2}, {"1 2", 3, 3}})),
              "259 eng 1/1, 259 ? 2/2, 259 ? 3/3");
    // Nothing in it, less than one language, and one and a half.
    EXPECT_EQ(tracksWith({0x59, 0}), "259 ? -1/-1");
    EXPECT_EQ(tracksWith({0x59, 3, 'e', 'n', 'g'}), "259 ? -1/-1");
    EXPECT_EQ(tracksWith({0x59, 12, 'e', 'n', 'g', 0x10, 0, 1, 0, 1, 'd', 'e', 'u', 0x10}), "259 eng -1/-1");
    // A length past the stream's descriptors.
    EXPECT_EQ(tracksWith({0x59, 200, 'e', 'n', 'g', 0x10, 0, 1, 0, 1}), "259 eng -1/-1");
    // The language is in a descriptor of its own.
    EXPECT_EQ(tracksWith({0x0a, 4, 'n', 'l', 'd', 0, 0x59, 0}), "259 nld -1/-1");
    EXPECT_EQ(tracksWith({0x0a, 4, 'n', 'l', 'd', 0}), "259 nld -1/-1");
}

TEST(NanoDvbSub, AStreamListedTwiceIsThereOnce) {
    Ts ts;
    ts.program({{0x02, kVideoPid, {}}, {0x06, kSubPid, kSubtitling}, {0x06, kSubPid, kSubtitling}});
    ts.nothing(4);
    EXPECT_EQ(tracksOf(ts), "259 eng -1/-1");
}

// The player shows the first channel that is there with a picture; the others' subtitles are not its own.
TEST(NanoDvbSub, OfSeveralChannelsTheOneThatPlaysCounts) {
    constexpr int kOtherPmt = 0x200, kOtherSub = 0x203;
    const std::vector<Stream> other = {{0x02, 0x201, {}}, {0x06, kOtherSub, subtitling({{"fra", 1, 1}})}};
    Ts both;
    both.channels({kPmtPid, kOtherPmt});
    both.channel(2, kOtherPmt, other);
    both.channel(1, kPmtPid, kUsual);
    both.nothing(4);
    EXPECT_EQ(tracksOf(both), "259 eng -1/-1");
    Ts gone;                                          // the first one was not recorded
    gone.channels({kPmtPid, kOtherPmt});
    gone.channel(2, kOtherPmt, other);
    gone.nothing(4);
    EXPECT_EQ(tracksOf(gone), "515 fra -1/-1");
    Ts radio;
    radio.channels({kPmtPid, kOtherPmt});
    radio.channel(1, kPmtPid, {{0x03, kAudioPid, {}}});
    radio.channel(2, kOtherPmt, other);
    radio.nothing(4);
    EXPECT_EQ(tracksOf(radio), "515 fra -1/-1");
}

// ---- damaged recordings ----

TEST(NanoDvbSub, AWholeTableCountsMoreThanADamagedOne) {
    const Bytes english = {'e', 'n', 'g'};
    Ts ts;
    ts.program(kUsual);
    const auto at = std::search(ts.out.begin(), ts.out.end(), english.begin(), english.end());
    ASSERT_NE(at, ts.out.end());
    *at = 'x';
    ts.nothing(4);
    EXPECT_EQ(tracksOf(ts), "259 xng -1/-1");         // there is no better one
    ts.program(kUsual);
    EXPECT_EQ(tracksOf(ts), "259 eng -1/-1");
}

// Read past its end, the page would have no regions and clear the screen.
TEST(NanoDvbSub, ASegmentCutOffChangesNothing) {
    Ts ts;
    ts.program(kUsual);
    ts.video(kBroadcast);
    ts.subtitle(kBroadcast + 1 * kSecond, subtitleAt(1, 0, 0));
    ts.subtitle(kBroadcast + 3 * kSecond, {0x0f, 0x10, 0, 1, 0, 50, 60, 0x20});
    const Recording rec(ts.out);
    NanoDvbSub sub;
    ASSERT_TRUE(sub.open(rec.path(), kSub));
    ASSERT_EQ(sub.regions().size(), 1u);
    EXPECT_DOUBLE_EQ(sub.regions()[0].endSec, 61.0);
}

TEST(NanoDvbSub, PacketsAreFoundAgainAfterMissingBytes) {
    Ts ts;
    ts.program(kUsual);
    ts.video(kBroadcast);
    ts.nothing(4);
    ts.out.resize(ts.out.size() - 100);
    ts.nothing(1100);                                 // more than one piece of the reading
    ts.subtitle(kBroadcast + 2 * kSecond, subtitleAt(1, 0, 0));
    ts.nothing(4);
    const Recording rec(ts.out);
    NanoDvbSub sub;
    ASSERT_TRUE(sub.open(rec.path(), kSub));
    EXPECT_EQ(sub.regions().size(), 1u);
}

// 450 bytes of stuffing before the subtitle make its PES three packets long.
TEST(NanoDvbSub, ALostPacketCostsOneSubtitleAndARepeatedOneNone) {
    const auto big = [](int version, int x) {
        Bytes s = segment(0xff, Bytes(450, 0x00));
        append(s, subtitleAt(version, x, 0));
        return s;
    };
    Ts ts;
    ts.program(kUsual);
    ts.video(kBroadcast);
    ts.subtitle(kBroadcast + 1 * kSecond, big(1, 1));
    const size_t second = ts.out.size();
    ts.subtitle(kBroadcast + 2 * kSecond, big(2, 2));
    const size_t third = ts.out.size();
    ts.subtitle(kBroadcast + 3 * kSecond, big(3, 3));
    ASSERT_EQ(third - second, 3u * 188);

    const Bytes repeated(ts.out.begin() + (long)third + 188, ts.out.begin() + (long)third + 2 * 188);
    ts.out.insert(ts.out.begin() + (long)third + 188, repeated.begin(), repeated.end());
    ts.out.erase(ts.out.begin() + (long)second + 188, ts.out.begin() + (long)second + 2 * 188);

    const Recording rec(ts.out);
    NanoDvbSub sub;
    ASSERT_TRUE(sub.open(rec.path(), kSub));
    ASSERT_EQ(sub.regions().size(), 2u);
    EXPECT_EQ(sub.regions()[0].x, 1);
    EXPECT_EQ(sub.regions()[1].x, 3);
}

// ---- the pictures, and how much memory they may take ----

TEST(NanoDvbSub, APictureIsPaintedAsItWasSent) {
    for (const int depth : {k16Colours, k256Colours}) {
        Ts ts;
        ts.program(kUsual);
        ts.video(kBroadcast);
        Bytes s = pageOf(1, {{0, 0, 0}}, 60, true);
        append(s, regionOf(0, 1, 720, 80, {{7, 2, 4}}, 1, depth));
        append(s, coloursOf(1, {{1, 16, 128, 128, 0}, {2, 235, 128, 128, 0}}));
        append(s, objectOf(7, {0x11, 0x21, 0x20, 0x00, 0xf0}));       // colours 2, 1, 2, then the line's end
        ts.subtitle(kBroadcast + kSecond, s);
        const Recording rec(ts.out);
        NanoDvbSub sub;
        ASSERT_TRUE(sub.open(rec.path(), kSub));
        ASSERT_EQ(sub.regions().size(), 1u);
        const NanoDvbSub::Region& r = sub.regions()[0];
        const Pixel black = pixel(r, 0, 0), white = pixel(r, 2, 4);
        EXPECT_EQ(black, (Pixel{0, 0, 0, 255}));                      // sent as 16, video's black
        EXPECT_EQ(white, (Pixel{255, 255, 255, 255}));                // sent as 235, video's white
        EXPECT_EQ(pixel(r, 1, 4), black);
        EXPECT_EQ(pixel(r, 3, 4), black);
        EXPECT_EQ(pixel(r, 4, 4), white);
        EXPECT_EQ(pixel(r, 5, 4), black);
        EXPECT_EQ(pixel(r, 2, 5), white);                             // the other field's line
        EXPECT_EQ(pixel(r, 2, 6), black);
        EXPECT_EQ(pixel(r, 719, 79), black);
        EXPECT_LT(r.runs.size(), 4000u);                              // of 57600 pixels
    }
}

// The table's two bytes would otherwise be read as pixels and a line's end.
TEST(NanoDvbSub, AMapTableIsNoPicture) {
    Ts ts;
    ts.program(kUsual);
    ts.video(kBroadcast);
    Bytes s = pageOf(1, {{0, 0, 0}}, 60, true);
    append(s, regionOf(0, 1, 8, 4, {{7, 0, 0}}));
    append(s, coloursOf(1, {{1, 16, 128, 128, 0}, {2, 235, 128, 128, 0}}));
    append(s, objectOf(7, {0x20, 0x11, 0xf0, 0x11, 0x20, 0x00, 0xf0}));
    ts.subtitle(kBroadcast + kSecond, s);
    const Recording rec(ts.out);
    NanoDvbSub sub;
    ASSERT_TRUE(sub.open(rec.path(), kSub));
    ASSERT_EQ(sub.regions().size(), 1u);
    EXPECT_EQ(pixel(sub.regions()[0], 0, 0), (Pixel{255, 255, 255, 255}));
    EXPECT_EQ(pixel(sub.regions()[0], 1, 0), (Pixel{0, 0, 0, 255}));
    EXPECT_EQ(pixel(sub.regions()[0], 0, 2), (Pixel{0, 0, 0, 255}));
}

// Colour 1 is red in both of the standard's tables, three quarters transparent in the large one.
TEST(NanoDvbSub, WithoutAColourTableTheStandardsColoursShow) {
    for (const int depth : {k16Colours, k256Colours}) {
        Ts ts;
        ts.program(kUsual);
        ts.video(kBroadcast);
        Bytes s = pageOf(1, {{0, 0, 0}}, 60, true);
        append(s, regionOf(0, 1, 8, 4, {}, 1, depth));
        ts.subtitle(kBroadcast + kSecond, s);
        const Recording rec(ts.out);
        NanoDvbSub sub;
        ASSERT_TRUE(sub.open(rec.path(), kSub));
        ASSERT_EQ(sub.regions().size(), 1u);
        const uint8_t alpha = depth == k16Colours ? 255 : 63;
        EXPECT_EQ(pixel(sub.regions()[0], 0, 0), (Pixel{255, 0, 0, alpha}));
    }
}

TEST(NanoDvbSub, TheCanvasHoldsForTheSetsAfterIt) {
    Ts ts;
    ts.program(kUsual);
    ts.video(kBroadcast);
    ts.subtitle(kBroadcast + 1 * kSecond, subtitleAt(1, 5, 0));
    Bytes hd = canvasOf(1, 1920, 1080, 10, 20);
    append(hd, subtitleAt(2, 5, 0));
    ts.subtitle(kBroadcast + 2 * kSecond, hd);
    ts.subtitle(kBroadcast + 3 * kSecond, subtitleAt(3, 6, 0));
    const Recording rec(ts.out);
    NanoDvbSub sub;
    ASSERT_TRUE(sub.open(rec.path(), kSub));
    ASSERT_EQ(sub.regions().size(), 3u);
    EXPECT_EQ(sub.regions()[0].canvasW, 720);
    EXPECT_EQ(sub.regions()[0].canvasH, 576);
    EXPECT_EQ(sub.regions()[1].canvasW, 1920);
    EXPECT_EQ(sub.regions()[1].x, 15);
    EXPECT_EQ(sub.regions()[1].y, 20);
    EXPECT_EQ(sub.regions()[2].canvasW, 1920);
    EXPECT_EQ(sub.regions()[2].canvasH, 1080);
    EXPECT_EQ(sub.regions()[2].x, 16);
}

TEST(NanoDvbSub, ARegionNoScreenCouldShowIsLeftOut) {
    Ts ts;
    ts.program(kUsual);
    ts.video(kBroadcast);
    Bytes s = pageOf(1, {{0, 0, 0}, {1, 9, 0}}, 60, true);
    append(s, regionOf(0, 1, 65535, 65535));
    append(s, regionOf(1, 1, 8, 4));
    ts.subtitle(kBroadcast + kSecond, s);
    const Recording rec(ts.out);
    NanoDvbSub sub;
    ASSERT_TRUE(sub.open(rec.path(), kSub));
    ASSERT_EQ(sub.regions().size(), 1u);
    EXPECT_EQ(sub.regions()[0].x, 9);
}

// Each fits a screen; 256 of them would not fit the memory.
TEST(NanoDvbSub, AllRegionsTogetherHaveALimit) {
    Ts ts;
    ts.program(kUsual);
    ts.video(kBroadcast);
    std::vector<At> all;
    for (int id = 0; id < 256; id++) all.push_back({id, 0, 0});
    Bytes s = pageOf(1, all, 60, true);
    for (int id = 0; id < 256; id++) append(s, regionOf(id, 1, 1920, 1080));
    ts.subtitle(kBroadcast + kSecond, s);
    const Recording rec(ts.out);
    NanoDvbSub sub;
    ASSERT_TRUE(sub.open(rec.path(), kSub));
    EXPECT_EQ(sub.regions().size(), 4u);
}

TEST(NanoDvbSub, ARegionListedTwiceShowsOnce) {
    Ts ts;
    ts.program(kUsual);
    ts.video(kBroadcast);
    Bytes s = pageOf(1, {{0, 1, 0}, {0, 2, 0}}, 60, true);
    append(s, regionOf(0, 1, 8, 4));
    ts.subtitle(kBroadcast + kSecond, s);
    const Recording rec(ts.out);
    NanoDvbSub sub;
    ASSERT_TRUE(sub.open(rec.path(), kSub));
    EXPECT_EQ(sub.regions().size(), 1u);
}

TEST(NanoDvbSub, ACancelledReadingLeavesNothing) {
    Ts ts;
    ts.program(kUsual);
    ts.video(kBroadcast);
    ts.subtitle(kBroadcast + kSecond, subtitleAt(1, 0, 0));
    const Recording rec(ts.out);
    const std::atomic<bool> abort{true};
    NanoDvbSub sub;
    EXPECT_FALSE(sub.open(rec.path(), kSub, &abort));
    EXPECT_FALSE(sub.isOpen());
    EXPECT_TRUE(sub.regions().empty());
}
