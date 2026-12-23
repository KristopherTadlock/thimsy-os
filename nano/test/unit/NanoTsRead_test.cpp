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

// nano/NanoTsRead.h on broadcasts made here: damaged and made-up bytes, a clock that starts again or jumps,
// missing sound, a program that changes, and where a time is in the file.
#include <gtest/gtest.h>

#include <stdint.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "NanoTsRead.h"

using namespace nanots;

namespace {

using Bytes = std::vector<uint8_t>;

void append(Bytes& b, const Bytes& more) { b.insert(b.end(), more.begin(), more.end()); }
void put16(Bytes& b, int v) {
    b.push_back((uint8_t)(v >> 8));
    b.push_back((uint8_t)v);
}

// One packet of 188 bytes; an adaptation field fills up what the payload leaves.
Bytes packet(int pid, int cc, bool start, const Bytes& payload) {
    Bytes p = {0x47, (uint8_t)((start ? 0x40 : 0) | (pid >> 8)), (uint8_t)pid,
               (uint8_t)((payload.size() < 184 ? 0x30 : 0x10) | (cc & 0x0f))};
    if (payload.size() < 184) {
        const size_t fill = 184 - payload.size();
        p.push_back((uint8_t)(fill - 1));
        if (fill > 1) p.push_back(0x00);
        while (p.size() < 188 - payload.size()) p.push_back(0xff);
    }
    append(p, payload);
    return p;
}

// ---- tables ----

struct Entry { int type; int pid; Bytes descriptors; };

Bytes language(const char* code) { return {0x0a, 4, (uint8_t)code[0], (uint8_t)code[1], (uint8_t)code[2], 0}; }

Bytes section(int table, const Bytes& body) {
    Bytes s = {(uint8_t)table};
    put16(s, 0xb000 | (int)(body.size() + 4));
    append(s, body);
    uint32_t crc = 0xffffffffu;
    for (uint8_t b : s)
        for (int i = 7; i >= 0; i--) {
            const bool top = ((crc >> 31) ^ ((uint32_t)b >> i)) & 1u;
            crc = (crc << 1) ^ (top ? 0x04c11db7u : 0u);
        }
    put16(s, (int)(crc >> 16));
    put16(s, (int)(crc & 0xffff));
    return s;
}

Bytes pat(const std::vector<std::pair<int, int>>& programs) {
    Bytes b = {0, 1, 0xc1, 0, 0};
    for (const auto& p : programs) {
        put16(b, p.first);
        put16(b, 0xe000 | p.second);
    }
    return section(0x00, b);
}

Bytes pmt(int number, const std::vector<Entry>& streams) {
    Bytes b;
    put16(b, number);
    append(b, {0xc1, 0, 0});
    put16(b, 0xe000 | 0x101);
    put16(b, 0xf000);
    for (const Entry& e : streams) {
        b.push_back((uint8_t)e.type);
        put16(b, 0xe000 | e.pid);
        put16(b, 0xf000 | (int)e.descriptors.size());
        append(b, e.descriptors);
    }
    return section(0x02, b);
}

// Sends a section, in as many packets as it needs. Whether the streams were named anew.
bool send(TsTables& tables, int pid, const Bytes& s, bool checked) {
    Bytes all = {0x00};                                 // pointer_field
    append(all, s);
    bool changed = false;
    int cc = 0;
    for (size_t at = 0; at < all.size(); at += 184) {
        Bytes part(all.begin() + (long)at, all.begin() + (long)std::min(all.size(), at + 184));
        part.resize(184, 0xff);
        const Bytes raw = packet(pid, cc++, at == 0, part);
        TsPacket p;
        if (readPacket(raw.data(), p) && tables.feed(p, checked)) changed = true;
    }
    return changed;
}

// ---- pieces ----

struct Piece { Bytes bytes; bool cut; };

class Pieces {
public:
    TsPes pes;
    std::vector<Piece> got;

    void feed(int cc, bool start, uint8_t fill, size_t cap = 100000, bool cutAtGap = true) {
        const Bytes raw = packet(0x102, cc, start, Bytes(184, fill));
        TsPacket p;
        ASSERT_TRUE(readPacket(raw.data(), p));
        pes.feed(p, cap, cutAtGap, [this](bool cut) { got.push_back({pes.bytes(), cut}); });
    }
    void end() {
        pes.end(false, [this](bool cut) { got.push_back({pes.bytes(), cut}); });
    }
};

// ---- a sequence parameter set, bit by bit ----

class Sps {
public:
    Sps() { byte(0x67); byte(66); byte(0xc0); byte(31); }      // baseline, level 3.1
    Sps& bit(int b) {
        if (mFree == 0) { mOut.push_back(0); mFree = 8; }
        mFree--;
        mOut.back() = (uint8_t)(mOut.back() | (b << mFree));
        return *this;
    }
    Sps& ue(uint32_t v) {
        const uint64_t k = (uint64_t)v + 1;
        int n = 0;
        while ((k >> n) > 1) n++;
        for (int i = 0; i < n; i++) bit(0);
        for (int i = n; i >= 0; i--) bit((int)((k >> i) & 1));
        return *this;
    }
    const Bytes& bytes() const { return mOut; }

private:
    void byte(int b) { mOut.push_back((uint8_t)b); }
    Bytes mOut;
    int mFree = 0;
};

constexpr int64_t kZero = 19300 * kSecond;      // where the clock stands when a recording starts
constexpr auto kVideo = TsClock::kVideo;
constexpr auto kAudio = TsClock::kAudio;

}  // namespace

// ---- bytes from outside ----

// A PAT packet that says its adaptation field has 255 bytes: the table would begin 72 bytes behind the packet.
TEST(NanoTsRead, AnAdaptationFieldLongerThanThePacketLeavesNothing) {
    Bytes raw(188, 0x00);
    raw[0] = 0x47;
    raw[1] = 0x40;
    raw[3] = 0x30;
    TsPacket p;
    raw[4] = 255;
    EXPECT_FALSE(readPacket(raw.data(), p));
    raw[4] = 183;
    EXPECT_FALSE(readPacket(raw.data(), p));
    raw[4] = 182;
    ASSERT_TRUE(readPacket(raw.data(), p));
    EXPECT_EQ(1, p.len);
    EXPECT_EQ(raw.data() + 187, p.payload);
}

TEST(NanoTsRead, APacketReceivedWithErrorsIsLeftOut) {
    Bytes raw = packet(0x102, 0, true, Bytes(184, 1));
    TsPacket p;
    EXPECT_TRUE(readPacket(raw.data(), p));
    raw[1] = (uint8_t)(raw[1] | 0x80);
    EXPECT_FALSE(readPacket(raw.data(), p));
}

TEST(NanoTsRead, APointerBehindThePacketNamesNoProgram) {
    TsTables tables;
    tables.start(0);
    Bytes payload(184, 0x00);
    payload[0] = 0xff;
    const Bytes raw = packet(0, 0, true, payload);
    TsPacket p;
    ASSERT_TRUE(readPacket(raw.data(), p));
    EXPECT_FALSE(tables.feed(p, false));
    EXPECT_EQ(0u, tables.programs());
}

// The language's three letters would come from behind the descriptors.
TEST(NanoTsRead, ALanguageCutOffByTheTablesEndIsNone) {
    TsProgram prog;
    ASSERT_TRUE(parseProgram(pmt(1, {{0x02, 0x101, {}}, {0x81, 0x102, {0x0a, 4, 'e'}}}), prog));
    ASSERT_EQ(1u, prog.audio.size());
    EXPECT_EQ("", prog.audio[0].lang);
}

TEST(NanoTsRead, ALanguageThatIsNoLettersIsNone) {
    TsProgram prog;
    ASSERT_TRUE(parseProgram(pmt(1, {{0x81, 0x102, {0x0a, 4, '%', 's', 0x1b, 0}}, {0x81, 0x103, language("spa")}}), prog));
    ASSERT_EQ(2u, prog.audio.size());
    EXPECT_EQ("", prog.audio[0].lang);
    EXPECT_EQ("spa", prog.audio[1].lang);
}

// An offset for a picture order count of two thousand million pictures kept the open busy for seconds.
TEST(NanoTsRead, AnSpsWithEndlessListsHasNoSize) {
    Sps sps;
    sps.ue(0).ue(0).ue(1).bit(0).ue(0).ue(0).ue(0x7ffffffeu);
    int w = -1, h = -1;
    EXPECT_FALSE(spsSize(sps.bytes().data(), sps.bytes().size(), w, h));
    Bytes zeros = {0x67, 66, 0xc0, 31};
    zeros.resize(40, 0x00);                              // a number of more than 32 bits
    EXPECT_FALSE(spsSize(zeros.data(), zeros.size(), w, h));
    EXPECT_EQ(-1, w);
    EXPECT_EQ(-1, h);
}

TEST(NanoTsRead, AnSpsGivesThePicturesSize) {
    Sps sps;
    sps.ue(0).ue(0).ue(0).ue(0).ue(1).bit(0);            // id, frame number, order count, reference frames
    sps.ue(119).ue(67).bit(1).bit(1);                    // 120 x 68 blocks, whole frames
    sps.bit(1).ue(0).ue(0).ue(0).ue(4).bit(0).bit(1);    // eight lines cut off below
    int w = 0, h = 0;
    ASSERT_TRUE(spsSize(sps.bytes().data(), sps.bytes().size(), w, h));
    EXPECT_EQ(1920, w);
    EXPECT_EQ(1080, h);
}

// ---- pieces ----

TEST(NanoTsRead, APieceEndsWhereTheNextOneStarts) {
    Pieces s;
    s.feed(3, false, 9);                                 // the end of one that began before
    s.feed(4, true, 1);
    s.feed(5, false, 2);
    s.feed(6, true, 3);
    s.end();
    ASSERT_EQ(2u, s.got.size());
    EXPECT_EQ(368u, s.got[0].bytes.size());
    EXPECT_FALSE(s.got[0].cut);
    EXPECT_EQ(Bytes(184, 3), s.got[1].bytes);
}

TEST(NanoTsRead, AMissingPacketCutsTheSoundThere) {
    Pieces s;
    s.feed(15, true, 1);
    s.feed(1, false, 2);                                 // 0 is missing
    s.feed(2, false, 3);
    s.feed(3, true, 4);
    s.end();
    ASSERT_EQ(2u, s.got.size());
    EXPECT_EQ(Bytes(184, 1), s.got[0].bytes);
    EXPECT_TRUE(s.got[0].cut);
    EXPECT_EQ(Bytes(184, 4), s.got[1].bytes);
    EXPECT_FALSE(s.got[1].cut);
}

TEST(NanoTsRead, APictureGoesOnAcrossAMissingPacket) {
    Pieces s;
    s.feed(0, true, 1, 100000, false);
    s.feed(2, false, 2, 100000, false);
    s.end();
    ASSERT_EQ(1u, s.got.size());
    EXPECT_EQ(368u, s.got[0].bytes.size());
}

TEST(NanoTsRead, APacketSentTwiceIsReadOnce) {
    Pieces s;
    s.feed(0, true, 1);
    s.feed(0, true, 1);
    s.feed(1, false, 2);
    s.feed(1, false, 2);
    s.end();
    ASSERT_EQ(1u, s.got.size());
    EXPECT_EQ(368u, s.got[0].bytes.size());
}

// One start and then packets for ever filled the memory.
TEST(NanoTsRead, APieceWithoutAnEndIsLeftOut) {
    Pieces s;
    s.feed(0, true, 1, 1000);
    for (int i = 1; i < 100; i++) {
        s.feed(i, false, (uint8_t)i, 1000);
        ASSERT_LE(s.pes.bytes().size(), 1000u);
    }
    s.feed(100, true, 7, 1000);
    s.end();
    ASSERT_EQ(1u, s.got.size());
    EXPECT_EQ(Bytes(184, 7), s.got[0].bytes);
}

// ---- the clock ----

TEST(NanoTsRead, TheClockStartsAgainInARecording) {
    TsClock clock;
    clock.start(kPtsWrap - 3003);
    EXPECT_EQ(0, clock.at(kVideo, kPtsWrap - 3003));
    EXPECT_EQ(-1000, clock.at(kAudio, kPtsWrap - 4003));
    EXPECT_EQ(3003, clock.at(kVideo, 0));
    EXPECT_EQ(6006, clock.at(kVideo, 3003));
    EXPECT_EQ(3503, clock.at(kAudio, 500));
    clock.seek(600 * kSecond);
    EXPECT_EQ(601 * kSecond, clock.at(kVideo, 601 * kSecond - 3003));
}

TEST(NanoTsRead, PictureAndSoundStayTogetherAcrossAJump) {
    TsClock clock;
    clock.start(kZero);
    EXPECT_EQ(0, clock.at(kVideo, kZero));
    EXPECT_EQ(-45000, clock.at(kAudio, kZero - 45000));
    EXPECT_EQ(3003, clock.at(kVideo, kZero + 3003));
    const int64_t there = 77 * kSecond;                  // the advertisement's clock
    EXPECT_EQ(6006, clock.at(kVideo, there));            // the picture is sent ahead of its sound
    EXPECT_EQ(-42120, clock.at(kAudio, kZero - 42120));
    EXPECT_EQ(6006 - 45000, clock.at(kAudio, there - 45000));
    EXPECT_EQ(9009, clock.at(kVideo, there + 3003));
}

TEST(NanoTsRead, LostReceptionIsNotWaitedFor) {
    TsClock clock;
    clock.start(kZero);
    clock.at(kVideo, kZero);
    clock.at(kAudio, kZero);
    EXPECT_EQ(kSecond, clock.at(kVideo, kZero + kSecond));
    EXPECT_EQ(kSecond / 2, clock.at(kAudio, kZero + kSecond / 2));
    EXPECT_EQ(kSecond + 3003, clock.at(kVideo, kZero + 6 * kSecond));
    EXPECT_EQ(kSecond / 2 + 3003, clock.at(kAudio, kZero + 6 * kSecond - kSecond / 2));
}

TEST(NanoTsRead, SoundThatWasAwayComesBackAtThePicturesTime) {
    TsClock clock;
    clock.start(kZero);
    clock.at(kAudio, kZero);
    for (int64_t t = 0; t <= 5 * kSecond; t += kSecond / 2) EXPECT_EQ(t, clock.at(kVideo, kZero + t));
    EXPECT_EQ(4 * kSecond, clock.at(kAudio, kZero + 4 * kSecond));
}

// Behind a jump the broadcast's time says nothing of the place; before it, it is right to the picture.
TEST(NanoTsRead, ASeekKeepsTheTimeThatWasAskedForBehindAJump) {
    TsClock clock;
    clock.start(kZero);
    clock.seek(600 * kSecond);
    EXPECT_EQ(601 * kSecond, clock.at(kAudio, kZero + 601 * kSecond));
    clock.seek(600 * kSecond);
    EXPECT_EQ(600 * kSecond, clock.at(kVideo, 5 * kSecond));
    EXPECT_EQ(600 * kSecond - 9000, clock.at(kAudio, 5 * kSecond - 9000));
}

TEST(NanoTsRead, APictureWithoutATimeFollowsTheLast) {
    TsClock clock;
    clock.start(kZero);
    clock.at(kVideo, kZero);
    EXPECT_EQ(3003, clock.next(kVideo));
    EXPECT_EQ(6006, clock.at(kVideo, kZero + 6006));
}

// ---- the sound's place ----

TEST(NanoTsRead, MissingSoundIsFilledAndRepeatedSoundLeftOut) {
    using Do = TsSoundLine::Do;
    TsSoundLine line;
    line.startAt(0);
    line.played(4800, 48000);
    EXPECT_EQ(Do::Play, line.next(9000, false));
    ASSERT_EQ(Do::Fill, line.next(9000 + kSecond / 2, false));
    EXPECT_EQ(24000, line.silence());
    line.played(line.silence(), 48000);
    EXPECT_EQ(Do::Play, line.next(9000 + kSecond / 2, false));
    EXPECT_EQ(Do::Skip, line.next(9000 + kSecond / 4, false));
    EXPECT_EQ(Do::Move, line.next(10 * kSecond, false));
}

// Single frames lost are too little to act on, but they add up.
TEST(NanoTsRead, SmallLossesAddUp) {
    using Do = TsSoundLine::Do;
    TsSoundLine line;
    line.startAt(0);
    int64_t t = 0;
    int filled = 0;
    for (int i = 0; i < 100; i++) {
        if (line.next(t, false) == Do::Fill) {
            filled++;
            line.played(line.silence(), 48000);
        }
        line.played(1536, 48000);
        t += 2 * 2880;                                   // every second frame is lost
    }
    EXPECT_GE(filled, 20);
    EXPECT_NE(Do::Move, line.next(t, false));
    EXPECT_LE(line.silence(), 48000 / 5);
}

TEST(NanoTsRead, HoursOf44100HzStayInPlace) {
    TsSoundLine line;
    line.startAt(0);
    for (int i = 0; i < 100000; i++) line.played(1536, 44100);
    EXPECT_EQ(TsSoundLine::Do::Play, line.next(int64_t(100000) * 1536 * kSecond / 44100, false));
    EXPECT_LE(line.silence(), 1);
}

TEST(NanoTsRead, NothingIsMissingBeforeTheFirstFrameWasDecoded) {
    TsSoundLine line;
    line.startAt(0);
    line.played(0, 0);
    EXPECT_EQ(TsSoundLine::Do::Play, line.next(kSecond, false));
}

// ---- the tables ----

TEST(NanoTsRead, AProgramsStreamsAndTheirLanguages) {
    TsTables tables;
    tables.start(0);
    EXPECT_FALSE(send(tables, 0, pat({{0, 0x10}, {3, 0x100}}), true));
    EXPECT_TRUE(send(tables, 0x100, pmt(3, {{0x02, 0x101, {}},
                                            {0x81, 0x102, language("eng")},
                                            {0x03, 0x104, language("eng")},            // MP2 is not decoded here
                                            {0x06, 0x103, {0x6a, 1, 0, 0x0a, 4, 's', 'p', 'a', 0}},
                                            {0x0f, 0x102, {}}}), true));               // a PID listed twice
    const TsProgram& prog = tables.program();
    EXPECT_EQ(0x101, prog.video.pid);
    EXPECT_EQ(0x101, prog.pcrPid);
    ASSERT_EQ(2u, prog.audio.size());
    EXPECT_EQ(0x102, prog.audio[0].pid);
    EXPECT_EQ("eng", prog.audio[0].lang);
    EXPECT_EQ(0x103, prog.audio[1].pid);
    EXPECT_EQ(0x81, prog.audio[1].type);
    EXPECT_EQ("spa", prog.audio[1].lang);
}

TEST(NanoTsRead, ATableOfSeveralPacketsIsRead) {
    TsTables tables;
    tables.start(0);
    send(tables, 0, pat({{1, 0x100}}), true);
    std::vector<Entry> streams = {{0x02, 0x101, {}}};
    for (int i = 0; i < 20; i++) streams.push_back({0x81, 0x110 + i, language("eng")});
    const Bytes table = pmt(1, streams);
    ASSERT_GT(table.size(), 184u);
    EXPECT_TRUE(send(tables, 0x100, table, true));
    EXPECT_EQ(20u, tables.program().audio.size());
}

// A recording of one program of a channel, with the channel's whole PAT.
TEST(NanoTsRead, TheProgramThatIsThereCanBeAskedFor) {
    TsTables tables;
    tables.start(0);
    send(tables, 0, pat({{1, 0x100}, {2, 0x200}}), false);
    EXPECT_FALSE(send(tables, 0x200, pmt(2, {{0x02, 0x201, {}}}), false));
    EXPECT_FALSE(tables.known());
    ASSERT_EQ(2u, tables.programs());
    tables.start(1);
    send(tables, 0, pat({{1, 0x100}, {2, 0x200}}), false);
    EXPECT_TRUE(send(tables, 0x200, pmt(2, {{0x02, 0x201, {}}}), false));
    EXPECT_EQ(0x201, tables.program().video.pid);
}

TEST(NanoTsRead, OnlyAWholeTableChangesWhatPlays) {
    // A PAT as FFmpeg writes it: program 1 at 0x1000.
    Bytes known = {0x00, 0xb0, 0x0d, 0x00, 0x01, 0xc1, 0x00, 0x00, 0x00, 0x01, 0xf0, 0x00, 0x2a, 0xb1, 0x04, 0xb2};
    EXPECT_TRUE(sectionIntact(known));
    known[11] = 0x01;
    EXPECT_FALSE(sectionIntact(known));

    TsTables tables;
    tables.start(0);
    send(tables, 0, pat({{1, 0x100}}), true);
    const Bytes first = pmt(1, {{0x02, 0x101, {}}, {0x81, 0x102, {}}});
    EXPECT_TRUE(send(tables, 0x100, first, true));
    EXPECT_FALSE(send(tables, 0x100, first, true));      // sent all the time
    Bytes next = pmt(1, {{0x02, 0x101, {}}, {0x81, 0x122, {}}});
    next.back() = (uint8_t)(next.back() ^ 1);
    EXPECT_FALSE(send(tables, 0x100, next, true));
    EXPECT_EQ(0x102, tables.program().audio[0].pid);
    next.back() = (uint8_t)(next.back() ^ 1);
    EXPECT_TRUE(send(tables, 0x100, next, true));
    EXPECT_EQ(0x122, tables.program().audio[0].pid);
}

TEST(NanoTsRead, TheTableItselfMayMove) {
    TsTables tables;
    tables.start(0);
    send(tables, 0, pat({{1, 0x100}}), true);
    send(tables, 0x100, pmt(1, {{0x1b, 0x101, {}}, {0x0f, 0x102, {}}}), true);
    send(tables, 0, pat({{7, 0x1e0}}), true);
    EXPECT_TRUE(send(tables, 0x1e0, pmt(7, {{0x1b, 0x201, {}}, {0x0f, 0x202, {}}}), true));
    EXPECT_EQ(0x201, tables.program().video.pid);
}

TEST(NanoTsRead, TracksGoOnInTheirLanguage) {
    std::vector<TsStream> tracks(2);
    tracks[0].pid = 0x102;
    tracks[0].lang = "eng";
    tracks[1].pid = 0x103;
    tracks[1].lang = "spa";
    TsProgram now;
    ASSERT_TRUE(parseProgram(pmt(1, {{0x81, 0x112, language("spa")}, {0x81, 0x113, language("eng")}}), now));
    followTracks(tracks, now);
    EXPECT_EQ(0x113, tracks[0].pid);
    EXPECT_EQ(0x112, tracks[1].pid);

    // The next programme has no Spanish: its only sound plays, and Spanish is back when it is sent again.
    ASSERT_TRUE(parseProgram(pmt(1, {{0x81, 0x113, language("eng")}}), now));
    followTracks(tracks, now);
    EXPECT_EQ(0x113, tracks[0].pid);
    EXPECT_EQ(0x113, tracks[1].pid);
    ASSERT_TRUE(parseProgram(pmt(1, {{0x81, 0x113, language("eng")}, {0x81, 0x112, language("spa")}}), now));
    followTracks(tracks, now);
    EXPECT_EQ(0x113, tracks[0].pid);
    EXPECT_EQ(0x112, tracks[1].pid);

    ASSERT_TRUE(parseProgram(pmt(1, {{0x02, 0x101, {}}}), now));      // no sound for a while
    followTracks(tracks, now);
    EXPECT_EQ(0x113, tracks[0].pid);
}

// While Spanish was away, both tracks played the English PID: that is no claim on it.
TEST(NanoTsRead, ABorrowedPidIsGivenBack) {
    std::vector<TsStream> tracks(2);
    tracks[0].pid = 0x112;
    tracks[0].lang = "spa";
    tracks[1].pid = 0x113;
    tracks[1].lang = "eng";
    TsProgram now;
    ASSERT_TRUE(parseProgram(pmt(1, {{0x81, 0x113, language("eng")}}), now));
    followTracks(tracks, now);
    EXPECT_EQ(0x113, tracks[0].pid);
    ASSERT_TRUE(parseProgram(pmt(1, {{0x81, 0x113, language("eng")}, {0x81, 0x112, language("spa")}}), now));
    followTracks(tracks, now);
    EXPECT_EQ(0x112, tracks[0].pid);
    EXPECT_EQ(0x113, tracks[1].pid);
}

// ---- places in the file ----

TEST(NanoTsRead, TheLengthCountsEachPartAtItsOwnRate) {
    TsMap map;
    map.add(0, kZero);
    map.add(1000, kZero + 900);                          // the head: a hundredth of a second
    map.add(2000000, kZero + 10 * kSecond);              // twice the data in the same time
    map.add(3000000, kZero + 20 * kSecond);
    map.finish(4000000);
    EXPECT_NEAR(30.0 * kSecond, (double)map.length(), 5.0);
    const TsMap::Place at = map.find(15 * kSecond);
    EXPECT_EQ(2000000, at.lo);
    EXPECT_EQ(3000000, at.hi);
    EXPECT_EQ(kZero + 15 * kSecond, at.pcr);
    EXPECT_NEAR(2500000.0, (double)at.guess, 2.0);
}

TEST(NanoTsRead, AJumpOfTheClockIsNoPartOfTheLength) {
    TsMap map;
    const int64_t clock[] = {0, 10, 20, 1400, 1410};     // seconds; 23 minutes are not in the file
    for (int i = 0; i < 5; i++) map.add(i * 1000000, clock[i] * kSecond);
    map.finish(5000000);
    EXPECT_NEAR(50.0 * kSecond, (double)map.length(), 5.0);
    const TsMap::Place behind = map.find(35 * kSecond);
    EXPECT_EQ(3000000, behind.lo);
    EXPECT_NEAR(1405.0 * kSecond, (double)behind.pcr, 5.0);
    const TsMap::Place within = map.find(25 * kSecond);
    EXPECT_EQ(-1, within.pcr);
    EXPECT_NEAR(2500000.0, (double)within.guess, 10.0);
}

TEST(NanoTsRead, APlaceIsFoundAcrossTheClocksNewStart) {
    TsMap map;
    map.add(0, kPtsWrap - 5 * kSecond);
    map.add(1000000, 5 * kSecond);
    map.finish(2000000);
    EXPECT_NEAR(20.0 * kSecond, (double)map.length(), 5.0);
    EXPECT_EQ(2 * kSecond, map.find(7 * kSecond).pcr);
    EXPECT_EQ(kPtsWrap - 2 * kSecond, map.find(3 * kSecond).pcr);
}

TEST(NanoTsRead, WithoutAClockThereIsNoMap) {
    TsMap map;
    map.add(0, 500);
    map.finish(1000);
    EXPECT_TRUE(map.empty());
    EXPECT_EQ(0, map.length());
}
