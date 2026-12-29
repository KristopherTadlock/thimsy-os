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

// nano/NanoAviFile.cpp on small .avi files made here: which picture and which sound is played when, where a
// seek starts, and what a damaged or cut-off file may not do.

#include "NanoAviFile.h"

#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <gtest/gtest.h>

#include <atomic>

#include "nano_test_fs.h"

namespace {

using Bytes = std::vector<uint8_t>;

constexpr int kMp3 = 0x55, kAc3 = 0x2000, kPcm = 1;

void append(Bytes& b, const Bytes& more) { b.insert(b.end(), more.begin(), more.end()); }
void put16(Bytes& b, uint32_t v) { b.push_back((uint8_t)v); b.push_back((uint8_t)(v >> 8)); }
void put32(Bytes& b, uint32_t v) { put16(b, v & 0xffff); put16(b, v >> 16); }
void put64(Bytes& b, uint64_t v) { put32(b, (uint32_t)v); put32(b, (uint32_t)(v >> 32)); }
void putId(Bytes& b, const char* id) { b.insert(b.end(), id, id + 4); }

Bytes chunk(const char* id, const Bytes& data) {
    Bytes b;
    putId(b, id);
    put32(b, (uint32_t)data.size());
    append(b, data);
    if (data.size() & 1) b.push_back(0);
    return b;
}
// The same with a size that is not true.
Bytes claiming(const char* id, const Bytes& data, uint32_t size) {
    Bytes b;
    putId(b, id);
    put32(b, size);
    append(b, data);
    return b;
}
Bytes list(const char* type, const Bytes& data) {
    Bytes b;
    putId(b, type);
    append(b, data);
    return chunk("LIST", b);
}

// ---- the headers ----

struct Rate { uint32_t scale, rate, start, sampleSize; };

Bytes strh(const char* type, const char* handler, const Rate& r) {
    Bytes b;
    putId(b, type);
    putId(b, handler);
    for (uint32_t v : {0u, 0u, 0u, r.scale, r.rate, r.start, 0u, 0u, 0u, r.sampleSize, 0u, 0u}) put32(b, v);
    return chunk("strh", b);
}

Bytes picture(const Rate& r, const char* codec = "XVID", const Bytes& extra = {}, const Bytes& more = {}) {
    Bytes f;
    for (uint32_t v : {40u, 640u, 480u, 0x00180001u}) put32(f, v);
    putId(f, codec);
    for (int i = 0; i < 5; i++) put32(f, 0);
    append(f, extra);
    Bytes b = strh("vids", codec, r);
    append(b, chunk("strf", f));
    append(b, more);
    return list("strl", b);
}
Bytes picture25() { return picture({1, 25, 0, 0}); }

struct Wave { int tag, rate, bytesPerSec, align, bits; };

Bytes waveFormat(const Wave& w) {
    Bytes f;
    put16(f, w.tag);
    put16(f, 2);
    put32(f, w.rate);
    put32(f, w.bytesPerSec);
    put16(f, w.align);
    put16(f, w.bits);
    return f;
}
Bytes sound(const Wave& w, const Rate& r, const Bytes& more = {}) {
    Bytes b = strh("auds", "\0\0\0\0", r);
    append(b, chunk("strf", waveFormat(w)));
    append(b, more);
    return list("strl", b);
}
// 16000 bytes a second: 640 for each picture of 1/25 s.
Bytes mp3(uint32_t start = 0) { return sound({kMp3, 44100, 16000, 1, 0}, {1, 16000, start, 1}); }

// ---- the film ----

Bytes key(uint8_t n = 0) { return {0, 0, 1, 0xB6, 0x10, n}; }       // an I picture
Bytes delta(uint8_t n = 0) { return {0, 0, 1, 0xB6, 0x50, n}; }     // a P picture

struct Movi {
    Bytes data, index;

    void entry(const char* id, uint32_t flags, size_t at, size_t size) {
        putId(index, id);
        put32(index, flags);
        put32(index, (uint32_t)(4 + at));          // from the 'movi' name
        put32(index, (uint32_t)size);
    }
    void add(const char* id, const Bytes& b, bool isKey = false) {
        entry(id, isKey ? 0x10 : 0, data.size(), b.size());
        append(data, chunk(id, b));
    }
};

Bytes riff(const char* type) {
    Bytes b;
    putId(b, "RIFF");
    put32(b, 0);
    putId(b, type);
    return b;
}
Bytes headers(const std::vector<Bytes>& streams, uint32_t usPerFrame = 40000) {
    Bytes avih, h, b = riff("AVI ");
    put32(avih, usPerFrame);
    avih.resize(56);
    h = chunk("avih", avih);
    for (const Bytes& s : streams) append(h, s);
    append(b, list("hdrl", h));
    return b;
}
Bytes film(const std::vector<Bytes>& streams, const Movi& m, bool indexed = true) {
    Bytes b = headers(streams);
    append(b, list("movi", m.data));
    if (indexed) append(b, chunk("idx1", m.index));
    return b;
}

class NanoAviFileTest : public ::testing::Test {
protected:
    bool open(const Bytes& b, off_t size = 0) {
        const std::string path = mDir / "film.avi";
        const int fd = ::open(path.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0600);
        if (fd < 0) return false;
        bool ok = write(fd, b.data(), b.size()) == (ssize_t)b.size();
        if (size > 0) ok = ftruncate(fd, size) == 0 && ok;       // zeros behind it
        ::close(fd);
        return ok && avi.open(path);
    }
    // The tracks of the samples, in order: 'v' for a picture.
    std::string tracks() const {
        std::string s;
        for (int i = 0; i < avi.sampleCount(); i++)
            s += avi.sample(i).track == NanoAviFile::kVideo ? 'v' : (char)('0' + avi.sample(i).track);
        return s;
    }

    nanotest::TempDir mDir{"avi"};
    NanoAviFile avi;
};

TEST_F(NanoAviFileTest, APlainFilm) {
    Movi m;
    for (uint8_t n = 0; n < 4; n++) {
        m.add("00dc", n == 0 ? key(n) : delta(n), n == 0);
        m.add("01wb", Bytes(640, n), true);
    }
    ASSERT_TRUE(open(film({picture25(), mp3()}, m)));
    EXPECT_STREQ(avi.video().fourcc, "xvid");
    EXPECT_STREQ(avi.videoMime(), "video/mp4v-es");
    EXPECT_EQ(avi.video().width, 640);
    EXPECT_EQ(avi.video().height, 480);
    EXPECT_NEAR(avi.durationSec(), 0.16, 1e-9);
    ASSERT_EQ(avi.audioTrackCount(), 1);
    EXPECT_EQ(avi.audio().formatTag, kMp3);
    EXPECT_EQ(avi.audioFedRate(), 44100);
    ASSERT_EQ(tracks(), "v0v0v0v0");
    EXPECT_EQ(avi.sample(0).key, NanoAviFile::kKeyYes);
    EXPECT_EQ(avi.sample(2).key, NanoAviFile::kKeyNo);
    for (int n = 0; n < 4; n++) {
        EXPECT_NEAR(avi.sample(2 * n).ptsSec, n * 0.04, 1e-9);
        EXPECT_NEAR(avi.sample(2 * n + 1).ptsSec, n * 0.04, 1e-9);
    }
    Bytes b;
    ASSERT_TRUE(avi.readSample(4, b));
    EXPECT_EQ(b, delta(2));
}

// Sizes that are not true: the format of a stream, the index, one picture.
TEST_F(NanoAviFileTest, SizesPastTheFileAreNotBelieved) {
    Movi m;
    m.add("00dc", key(), true);
    m.add("01wb", Bytes(640, 1), true);
    Bytes strl = strh("auds", "\0\0\0\0", {1, 16000, 0, 1});
    append(strl, claiming("strf", waveFormat({kMp3, 44100, 16000, 1, 0}), 0xF0000000u));
    Bytes b = headers({picture25(), list("strl", strl)});
    append(b, list("movi", m.data));
    append(b, claiming("idx1", m.index, 0xFFFFFFF0u));
    ASSERT_TRUE(open(b));
    EXPECT_EQ(tracks(), "v0");
    EXPECT_EQ(avi.sample(0).key, NanoAviFile::kKeyUnknown);      // the only picture says nothing about keys
}

TEST_F(NanoAviFileTest, APictureOfManyMegabytesIsDamage) {
    constexpr uint32_t kSize = NanoAviFile::kMaxSampleBytes + 1;
    Movi m;
    m.add("00dc", key(), true);
    m.entry("00dc", 0, m.data.size(), kSize);
    append(m.data, claiming("00dc", {}, kSize));
    const Bytes b = film({picture25()}, m);
    ASSERT_TRUE(open(b, 40 << 20));
    ASSERT_EQ(tracks(), "vv");
    Bytes out;
    EXPECT_TRUE(avi.readSample(0, out));
    EXPECT_FALSE(avi.readSample(1, out));
}

TEST_F(NanoAviFileTest, TwoSoundTracksStayApart) {
    const Bytes ac3 = sound({kAc3, 48000, 24000, 1, 0}, {1, 24000, 0, 1});
    const Bytes mp3At48 = sound({kMp3, 48000, 16000, 1, 0}, {1, 16000, 0, 1});
    Movi m;
    for (uint8_t n = 0; n < 2; n++) {
        m.add("00dc", key(n), true);
        m.add("01wb", Bytes(960, n), true);
        m.add("02wb", Bytes(640, n), true);
        m.add("03wb", Bytes(640, n), true);                      // 44100 Hz: not at the first one's rate
    }
    ASSERT_TRUE(open(film({picture25(), ac3, mp3At48, mp3()}, m)));
    ASSERT_EQ(avi.audioTrackCount(), 2);
    EXPECT_EQ(avi.audioTrack(0).formatTag, kAc3);
    EXPECT_EQ(avi.audioTrack(1).formatTag, kMp3);
    ASSERT_EQ(tracks(), "v01v01");
    EXPECT_NEAR(avi.sample(4).ptsSec, 0.04, 1e-9);
    EXPECT_NEAR(avi.sample(5).ptsSec, 0.04, 1e-9);
}

TEST_F(NanoAviFileTest, TheFirstPictureStreamIsTheFilm) {
    Movi m;
    m.add("00dc", key(1), true);
    m.add("01dc", Bytes(20, 7), true);
    m.add("00dc", delta(2));
    ASSERT_TRUE(open(film({picture25(), picture({1, 1, 0, 0}, "MJPG")}, m)));
    EXPECT_STREQ(avi.video().fourcc, "xvid");
    EXPECT_EQ(tracks(), "vv");
    EXPECT_NEAR(avi.durationSec(), 0.08, 1e-9);
}

// A picture that was dropped is an empty chunk, or the last one named again. The next keeps its time.
TEST_F(NanoAviFileTest, DroppedPicturesTakeTheirTime) {
    Movi m;
    m.add("00dc", key(), true);
    m.add("00dc", {});
    m.add("00dc", {});
    const size_t at = m.data.size();
    m.add("00dc", delta());
    m.entry("00dc", 0, at, delta().size());
    m.add("00dc", delta());
    ASSERT_TRUE(open(film({picture25()}, m)));
    ASSERT_EQ(tracks(), "vvv");
    EXPECT_NEAR(avi.sample(1).ptsSec, 0.12, 1e-9);
    EXPECT_NEAR(avi.sample(2).ptsSec, 0.20, 1e-9);
    EXPECT_NEAR(avi.durationSec(), 0.24, 1e-9);
}

TEST_F(NanoAviFileTest, AnIndexThatBeginsWithAGroup) {
    Movi m;
    m.entry("rec ", 1, 0, 0);
    append(m.data, list("rec ", {}));                             // its size does not matter here
    m.add("00dc", key(), true);
    m.add("00dc", delta());
    ASSERT_TRUE(open(film({picture25()}, m)));
    ASSERT_EQ(tracks(), "vv");
    EXPECT_EQ(avi.sample(0).key, NanoAviFile::kKeyYes);
    EXPECT_EQ(avi.sample(1).key, NanoAviFile::kKeyNo);
}

TEST_F(NanoAviFileTest, WhatAnIndexDoesNotHaveIsFound) {
    Movi m;
    m.add("00dc", key(), true);
    for (int n = 0; n < 3; n++) m.add("00dc", delta());
    m.index.resize(32);                                           // the first two
    ASSERT_TRUE(open(film({picture25()}, m)));
    EXPECT_EQ(tracks(), "vvvv");
    EXPECT_NEAR(avi.durationSec(), 0.16, 1e-9);
}

// ---- a film over 1 GB: a second RIFF ----

struct LongFilm {
    Bytes file;
    uint64_t pictures = 0, sounds = 0;            // where the ix## chunks of the second part are
};

// `x`: what the first pass found out.
LongFilm longFilm(const LongFilm& x, bool indexed) {
    auto indexes = [&](const char* id, uint64_t at) {
        Bytes b;
        put16(b, 4);
        put16(b, 0);
        put32(b, 1);
        putId(b, id);
        for (int i = 0; i < 3; i++) put32(b, 0);
        put64(b, at);
        put32(b, 0);
        put32(b, 0);
        return indexed ? chunk("indx", b) : Bytes();
    };
    LongFilm f;
    f.file = headers({picture({1, 25, 0, 0}, "XVID", {}, indexes("00dc", x.pictures)),
                      sound({kMp3, 44100, 16000, 1, 0}, {1, 16000, 0, 1}, indexes("01wb", x.sounds))});
    Movi first;
    first.add("00dc", key(0), true);
    first.add("01wb", Bytes(640, 0), true);
    append(f.file, list("movi", first.data));
    append(f.file, chunk("idx1", first.index));

    append(f.file, riff("AVIX"));
    const uint64_t begin = f.file.size() + 12;
    Bytes movi, ix[2];
    auto add = [&](const char* id, const Bytes& b, bool isKey, Bytes& entries) {
        put32(entries, (uint32_t)movi.size() + 8);
        put32(entries, (uint32_t)b.size() | (isKey ? 0 : 0x80000000u));
        append(movi, chunk(id, b));
    };
    add("00dc", delta(1), false, ix[0]);
    add("01wb", Bytes(640, 1), true, ix[1]);
    add("00dc", key(2), true, ix[0]);
    add("01wb", Bytes(640, 2), true, ix[1]);
    auto index = [&](const char* id, const char* of, const Bytes& entries) {
        Bytes b;
        put16(b, 2);
        b.push_back(0);
        b.push_back(1);
        put32(b, (uint32_t)entries.size() / 8);
        putId(b, of);
        put64(b, begin);
        put32(b, 0);
        append(b, entries);
        return chunk(id, b);
    };
    if (indexed) {
        f.pictures = begin + movi.size();
        append(movi, index("ix00", "00dc", ix[0]));
        f.sounds = begin + movi.size();
        append(movi, index("ix01", "01wb", ix[1]));
    }
    append(f.file, list("movi", movi));
    return f;
}

TEST_F(NanoAviFileTest, AFilmOverOneGigabyteGoesOn) {
    for (bool indexed : {true, false}) {
        SCOPED_TRACE(indexed);
        const LongFilm f = longFilm(longFilm({}, indexed), indexed);
        ASSERT_TRUE(open(f.file));
        ASSERT_EQ(tracks(), "v0v0v0");
        EXPECT_NEAR(avi.durationSec(), 0.12, 1e-9);
        for (int n = 0; n < 3; n++) {
            EXPECT_NEAR(avi.sample(2 * n).ptsSec, n * 0.04, 1e-9);
            EXPECT_NEAR(avi.sample(2 * n + 1).ptsSec, n * 0.04, 1e-9);
        }
        Bytes b;
        ASSERT_TRUE(avi.readSample(4, b));
        EXPECT_EQ(b, key(2));
        // Its own index says which are key pictures; without one they are looked at for a seek.
        EXPECT_EQ(avi.sample(2).key, indexed ? NanoAviFile::kKeyNo : NanoAviFile::kKeyUnknown);
        EXPECT_EQ(avi.seekPlace(0.08, 0).video, 4);
        EXPECT_EQ(avi.seekPlace(0.04, 0).video, 0);
    }
}

// An idx1 and OpenDML indexes called '00ix' and '01ix' after the last chunk it names: no picture, no sound.
TEST_F(NanoAviFileTest, IndexChunksWithTheNumberFirstAreNoFilm) {
    Movi m;
    for (uint8_t n = 0; n < 2; n++) {
        m.add("00dc", n == 0 ? key(n) : delta(n), n == 0);
        m.add("01wb", Bytes(640, n), true);
    }
    append(m.data, chunk("00ix", Bytes(1600, 1)));
    append(m.data, chunk("01ix", Bytes(1600, 1)));
    for (bool indexed : {true, false}) {
        SCOPED_TRACE(indexed);
        ASSERT_TRUE(open(film({picture25(), mp3()}, m, indexed)));
        EXPECT_EQ(tracks(), "v0v0");
        EXPECT_NEAR(avi.durationSec(), 0.08, 1e-9);
    }
}

// ---- seeking ----

TEST_F(NanoAviFileTest, WithoutKeysInTheIndexThePicturesAreLookedAt) {
    Bytes headed = {0, 0, 1, 0x20, 0xAA, 0xBB};                   // the decoder's headers, then the picture
    append(headed, key());
    Movi m;
    for (const Bytes& b : {key(), delta(), delta(), headed, delta(), delta(), delta()}) m.add("00dc", b);
    for (bool indexed : {true, false}) {
        SCOPED_TRACE(indexed);
        ASSERT_TRUE(open(film({picture25()}, m, indexed)));
        const NanoAviFile::Place at = avi.seekPlace(0.24, -1);
        EXPECT_EQ(at.video, 3);
        EXPECT_EQ(at.lead, 3);
        EXPECT_EQ(at.audio, -1);
        EXPECT_EQ(avi.seekPlace(0.08, -1).video, 0);
    }
}

// The sound starts at the place itself, not at the key picture before it.
TEST_F(NanoAviFileTest, ASeekHasAPlaceForTheSoundToo) {
    Movi m;
    for (int n = 0; n < 80; n++) {                                // 20 pictures a second, a key every 2 s
        if (n % 10 == 0) m.add("01wb", Bytes(8000, 0), true);     // half a second
        m.add("00dc", n % 40 == 0 ? key() : delta(), n % 40 == 0);
    }
    ASSERT_TRUE(open(film({picture({1, 20, 0, 0}), mp3()}, m)));
    NanoAviFile::Place at = avi.seekPlace(3.2, 0);
    EXPECT_EQ(at.video, 45);
    EXPECT_NEAR(avi.sample(at.video).ptsSec, 2.0, 1e-9);
    EXPECT_EQ(at.lead, 24);
    EXPECT_EQ(at.audio, 66);
    EXPECT_NEAR(avi.sample(at.audio).ptsSec, 3.0, 1e-9);

    // The pictures on the way: in order, and before the one a paused seek shows (0.02 s before the place on).
    EXPECT_LT(NanoAviFile::leadPts(3.2, 24), NanoAviFile::leadPts(3.2, 1));
    EXPECT_LT(NanoAviFile::leadPts(3.2, 1), 3.18);
    EXPECT_GT(NanoAviFile::leadPts(3.2, 24), 3.1);
    EXPECT_EQ(NanoAviFile::leadPts(0.01, 1), 0.0);

    at = avi.seekPlace(0.0, 0);
    EXPECT_EQ(at.video, 1);
    EXPECT_EQ(at.lead, 0);
    EXPECT_EQ(at.audio, 0);

    at = avi.seekPlace(100.0, 0);                                 // past the end: the last picture
    EXPECT_EQ(at.video, 45);
    EXPECT_EQ(at.lead, 39);
    EXPECT_TRUE(at.held);
    EXPECT_EQ(at.audio, 77);

    EXPECT_EQ(avi.audioPlace(0, 3.2, 70), 77);                    // another track, from where the reading is
    EXPECT_EQ(avi.audioPlace(1, 3.2, 0), -1);
}

// Pictures 0 to 3, sixteen that were dropped, and a cut: a key picture at 0.80 s.
TEST_F(NanoAviFileTest, ASeekIntoAStillSceneShowsItsPicture) {
    Movi m;
    for (int n = 0; n < 4; n++) m.add("00dc", n == 0 ? key() : delta(), n == 0);
    for (int n = 0; n < 16; n++) m.add("00dc", {});
    m.add("00dc", key(), true);
    m.add("00dc", delta());
    for (int n = 0; n < 5; n++) m.add("00dc", {});
    ASSERT_TRUE(open(film({picture25()}, m)));
    ASSERT_EQ(tracks(), "vvvvvv");
    EXPECT_NEAR(avi.sample(4).ptsSec, 0.80, 1e-9);
    NanoAviFile::Place at = avi.seekPlace(0.24, -1);              // the one at 0.12 s is on screen
    EXPECT_EQ(at.video, 0);
    EXPECT_EQ(at.lead, 3);
    EXPECT_TRUE(at.held);
    at = avi.seekPlace(0.80, -1);                                 // the cut itself
    EXPECT_EQ(at.video, 4);
    EXPECT_EQ(at.lead, 0);
    EXPECT_FALSE(at.held);
    at = avi.seekPlace(0.76, -1);                                 // so near that it may as well be the next one
    EXPECT_EQ(at.video, 4);
    EXPECT_FALSE(at.held);
    at = avi.seekPlace(1.0, -1);                                  // in what was dropped at the end
    EXPECT_EQ(at.video, 4);
    EXPECT_EQ(at.lead, 1);
    EXPECT_TRUE(at.held);
}

TEST_F(NanoAviFileTest, BeforeAFilmThatStartsLateThereIsNoPictureToHold) {
    Movi m;
    for (int n = 0; n < 50; n++) m.add("00dc", {});
    m.add("00dc", key(), true);
    m.add("00dc", delta());
    ASSERT_TRUE(open(film({picture25()}, m)));
    const NanoAviFile::Place at = avi.seekPlace(0.5, -1);
    EXPECT_EQ(at.video, 0);
    EXPECT_EQ(at.lead, 0);
    EXPECT_FALSE(at.held);
}

// Two tracks in chunks of half a second. The first one's decoder still held the chunk from 1.0 s when the other
// was chosen, so the sink has the sound up to 1.0 s only: the other starts with its own chunk from there.
TEST_F(NanoAviFileTest, AnotherSoundTrackGoesOnWhereTheSinkIs) {
    Movi m;
    for (int n = 0; n < 4; n++) {
        m.add("01wb", Bytes(8000, 1), true);
        m.add("02wb", Bytes(8000, 2), true);
        m.add("00dc", key(), true);
    }
    ASSERT_TRUE(open(film({picture({1, 2, 0, 0}), mp3(), mp3()}, m)));
    ASSERT_EQ(tracks(), "01v01v01v01v");
    NanoAviFile::SoundStart s = avi.soundStart(1, 1.0, 0);
    EXPECT_EQ(s.first, 7);
    EXPECT_EQ(s.skipFrames, 0);
    EXPECT_NEAR(s.silenceSec, 0.0, 1e-9);
    s = avi.soundStart(1, 1.0, 9);                                // had the one from 1.5 s been its first
    EXPECT_EQ(s.first, 10);
    EXPECT_EQ(s.skipFrames, 0);
    EXPECT_NEAR(s.silenceSec, 0.5, 1e-9);                         // left out, it would be 0.5 s early for good
    s = avi.soundStart(1, 1.2, 0);                                // in the middle of that chunk
    EXPECT_EQ(s.first, 7);
    EXPECT_EQ(s.skipFrames, 8820);
    EXPECT_NEAR(s.silenceSec, 0.0, 1e-9);
    EXPECT_EQ(avi.soundStart(1, 1.9, 11).first, -1);              // nothing left of it
}

// A damaged piece (0.5 s) ends the MP3 decoder, which shows at the next one: that one goes to a new decoder at its
// own time, after silence.
TEST_F(NanoAviFileTest, SoundAfterADamagedPieceKeepsItsTime) {
    Movi m;
    for (int n = 0; n < 4; n++) {
        m.add("01wb", Bytes(8000, 1), true);
        m.add("00dc", key(), true);
    }
    ASSERT_TRUE(open(film({picture({1, 2, 0, 0}), mp3()}, m)));
    ASSERT_EQ(tracks(), "0v0v0v0v");
    NanoAviFile::SoundStart s = avi.soundStart(0, 0.5, 4);
    EXPECT_EQ(s.first, 4);
    EXPECT_EQ(s.skipFrames, 0);
    EXPECT_NEAR(s.silenceSec, 0.5, 1e-9);
    EXPECT_EQ(avi.soundStart(0, 1.5, 7).first, -1);               // the last piece was the damaged one
}

// Up to the track's next piece, whatever lies between; for one that cannot be read.
TEST_F(NanoAviFileTest, HowLongAPieceOfSoundIs) {
    Movi m;
    m.add("01wb", Bytes(8000, 1), true);
    m.add("02wb", Bytes(8000, 2), true);
    m.add("00dc", key(), true);
    m.add("01wb", Bytes(4000, 1), true);
    m.add("01wb", Bytes(8000, 1), true);
    ASSERT_TRUE(open(film({picture({1, 2, 0, 0}), mp3(), mp3()}, m)));
    ASSERT_EQ(tracks(), "01v00");
    EXPECT_NEAR(avi.soundSec(0), 0.5, 1e-9);
    EXPECT_NEAR(avi.soundSec(3), 0.25, 1e-9);
    EXPECT_EQ(avi.soundSec(1), 0.0);                              // nothing comes after it
    EXPECT_EQ(avi.soundSec(4), 0.0);
}

// ---- damaged AC-3 sound (with the real decoder: platform/linux/tests/ac3decoder_test.cpp) ----

using Gaps = std::vector<android::NanoAc3::Gap>;
constexpr int kAc3Bytes = 1792;                                   // a frame at 448 kbit/s
constexpr size_t kAc3Samples = 1536 * 2;

// The parts as text: "s<frames of silence>" and "<from>-<to>" in frames of sound.
std::string partsOf(NanoAviSoundGaps& g, const Gaps& gaps, size_t samples, int frameBytes = kAc3Bytes,
                    double guess = 0.0) {
    std::string s;
    for (const NanoAviSoundGaps::Part& p : g.place(gaps, samples, frameBytes, guess)) {
        if (p.silence > 0) s += "s" + std::to_string(p.silence) + " ";
        if (p.to > p.from) s += std::to_string(p.from / 2) + "-" + std::to_string(p.to / 2) + " ";
    }
    return s;
}

TEST(NanoAviSoundGapsTest, WithoutDamageThereIsNoSilence) {
    NanoAviSoundGaps g;
    EXPECT_EQ(partsOf(g, {}, 2 * kAc3Samples), "0-3072 ");
    EXPECT_EQ(partsOf(g, {}, 0), "");                             // the piece only goes on with a frame
    EXPECT_EQ(partsOf(g, {}, kAc3Samples, kAc3Bytes / 2), "0-1536 ");   // another bit rate
}

TEST(NanoAviSoundGapsTest, AHoleInsideOnePieceIsSilentInItsPlace) {
    NanoAviSoundGaps g;
    EXPECT_EQ(partsOf(g, {{kAc3Samples, 2 * kAc3Bytes}}, 3 * kAc3Samples), "0-1536 s3072 1536-4608 ");
}

TEST(NanoAviSoundGapsTest, AHoleOverSeveralPieces) {
    // It begins and ends inside a piece, and the pieces are not whole frames: three and a half in all.
    NanoAviSoundGaps g;
    EXPECT_EQ(partsOf(g, {{kAc3Samples, kAc3Bytes / 2}}, kAc3Samples), "0-1536 ");   // perhaps a frame's rest
    EXPECT_EQ(partsOf(g, {{0, kAc3Bytes}}, 0), "s2304 ");
    EXPECT_EQ(partsOf(g, {{0, kAc3Bytes}}, 0), "s1536 ");
    EXPECT_EQ(partsOf(g, {{0, kAc3Bytes}}, kAc3Samples), "s1536 0-1536 ");
    EXPECT_EQ(partsOf(g, {}, kAc3Samples), "0-1536 ");
}

TEST(NanoAviSoundGapsTest, LessThanAFrameIsNoDamage) {
    // A seek or a cut in the film that lands inside a frame, and bytes between frames: they do not add up.
    NanoAviSoundGaps g;
    for (int i = 0; i < 5; i++) EXPECT_EQ(partsOf(g, {{0, kAc3Bytes - 1}}, kAc3Samples), "0-1536 ");
    // What waited before a seek does not count after it.
    EXPECT_EQ(partsOf(g, {{0, kAc3Bytes - 1}}, 0), "");
    g.begin();
    EXPECT_EQ(partsOf(g, {{0, kAc3Bytes - 1}}, 0), "");
}

TEST(NanoAviSoundGapsTest, WhileAFramesLengthIsUnknownTheFilesTimesCount) {
    NanoAviSoundGaps g;
    EXPECT_EQ(partsOf(g, {{0, 3000}}, 0, 0, 0.5), "");            // less than the longest frame
    EXPECT_EQ(partsOf(g, {{0, 3000}}, 0, 0, 0.5), "s3000 ");
    // Once it is known it counts: in some films the times are only an average.
    EXPECT_EQ(partsOf(g, {{0, kAc3Bytes}}, kAc3Samples, kAc3Bytes, 0.5), "s1536 0-1536 ");
}

// ---- time ----

TEST_F(NanoAviFileTest, SoundWithAChangingBitRateKeepsItsTime) {
    // A piece is one block of 1152 samples, whatever its size.
    const Bytes vbr = sound({kMp3, 44100, 16000, 1152, 0}, {1152, 44100, 0, 0});
    Movi m;
    m.add("00dc", key(), true);
    for (size_t size : {200, 1000, 400}) m.add("01wb", Bytes(size, 1), true);
    m.add("00dc", delta());
    ASSERT_TRUE(open(film({picture25(), vbr}, m)));
    ASSERT_EQ(tracks(), "v000v");
    EXPECT_NEAR(avi.sample(2).ptsSec, 1152 / 44100.0, 1e-9);
    EXPECT_NEAR(avi.sample(3).ptsSec, 2 * 1152 / 44100.0, 1e-9);
}

TEST_F(NanoAviFileTest, AWrongSoundHeaderGivesWayToTheBitRate) {
    const Bytes wrong = sound({kMp3, 44100, 16000, 1, 0}, {1, 1000, 0, 1});
    Movi m;
    for (int n = 0; n < 4; n++) {
        m.add("00dc", key(), true);
        m.add("01wb", Bytes(640, 1), true);
    }
    ASSERT_TRUE(open(film({picture25(), wrong}, m)));
    ASSERT_EQ(tracks(), "v0v0v0v0");
    EXPECT_NEAR(avi.sample(5).ptsSec, 0.08, 1e-9);
}

// 100 pictures (4 s) and a correct track of 3.6 s: a commentary, or a film whose end has no sound. Its bit rate
// is given a little low, so that the average ends nearer to the picture; the pieces' own times are the right ones.
TEST_F(NanoAviFileTest, ACorrectSoundHeaderIsNotGivenUpForALittle) {
    const Bytes vbr = sound({kMp3, 48000, 15800, 1152, 0}, {1152, 48000, 0, 0});    // 0.024 s a piece
    Movi m;
    for (int n = 0; n < 100; n++) m.add("00dc", key(), true);
    for (int n = 0; n < 150; n++) m.add("01wb", Bytes(n < 75 ? 200 : 568, 1), true);   // 57600 bytes: 3.65 s
    ASSERT_TRUE(open(film({picture25(), vbr}, m)));
    ASSERT_EQ(avi.sampleCount(), 250);
    EXPECT_NEAR(avi.sample(100 + 75).ptsSec, 1.8, 1e-9);          // by the average it would be 0.95 s
}

// Neither a rate nor bytes a second: one time for all of it would put the start at the last piece.
TEST_F(NanoAviFileTest, SoundWithoutAnyRateStillHasPlaces) {
    Movi m;
    for (int n = 0; n < 4; n++) {
        m.add("00dc", key(), true);
        m.add("01wb", Bytes(640, 1), true);
    }
    ASSERT_TRUE(open(film({picture25(), sound({kMp3, 44100, 0, 1, 0}, {0, 0, 0, 0})}, m)));
    ASSERT_EQ(tracks(), "v0v0v0v0");
    EXPECT_EQ(avi.audioPlace(0, 0.0, 0), 1);
    EXPECT_NEAR(avi.sample(5).ptsSec, 0.08, 1e-9);               // spread over the pictures
    EXPECT_EQ(avi.audioPlace(0, 0.09, 0), 5);

    ASSERT_TRUE(open(film({picture25(), sound({kPcm, 8000, 0, 4, 16}, {0, 0, 0, 0})}, m)));
    ASSERT_EQ(tracks(), "v0v0v0v0");
    EXPECT_NEAR(avi.sample(3).ptsSec, 0.02, 1e-9);               // PCM has its own: 32000 bytes a second
    EXPECT_EQ(avi.audioPlace(0, 0.0, 0), 1);
}

TEST_F(NanoAviFileTest, SoundThatStartsLater) {
    Movi m;
    m.add("00dc", key(), true);
    m.add("01wb", Bytes(640, 1), true);
    ASSERT_TRUE(open(film({picture25(), mp3(8000)}, m)));
    ASSERT_EQ(tracks(), "v0");
    EXPECT_NEAR(avi.sample(1).ptsSec, 0.5, 1e-9);
    ASSERT_TRUE(open(film({picture25(), mp3(0xFFFFFFFFu)}, m)));  // three days: damage
    ASSERT_EQ(tracks(), "v0");
    EXPECT_NEAR(avi.sample(1).ptsSec, 0.0, 1e-9);
}

TEST_F(NanoAviFileTest, ThePictureRateOfTheFileWhenTheStreamHasNone) {
    Movi m;
    m.add("00dc", key(), true);
    m.add("00dc", delta());
    Bytes b = headers({picture({0, 0, 0, 0})}, 50000);
    append(b, list("movi", m.data));
    ASSERT_TRUE(open(b));
    ASSERT_EQ(tracks(), "vv");
    EXPECT_NEAR(avi.sample(1).ptsSec, 0.05, 1e-9);
}

// A slide show of ffmpeg's: a picture every 15 s, and both headers say so.
TEST_F(NanoAviFileTest, APictureEveryFifteenSeconds) {
    Movi m;
    for (int n = 0; n < 3; n++) m.add("00dc", key(), true);
    Bytes b = headers({picture({15, 1, 0, 0})}, 15000000);
    append(b, list("movi", m.data));
    ASSERT_TRUE(open(b));
    EXPECT_NEAR(avi.durationSec(), 45.0, 1e-6);
    EXPECT_NEAR(avi.sample(2).ptsSec, 30.0, 1e-6);
    EXPECT_TRUE(avi.seekPlace(20.0, -1).held);                    // the second slide is on screen
    EXPECT_EQ(avi.seekPlace(20.0, -1).video, 1);
}

// ---- the formats ----

TEST_F(NanoAviFileTest, AnExtensibleHeaderNamesTheSound) {
    Bytes f = waveFormat({0xFFFE, 48000, 56000, 1, 0});
    put16(f, 22);
    put16(f, 0);
    put32(f, 0x3f);
    put16(f, kAc3);
    f.resize(40);
    Bytes strl = strh("auds", "\0\0\0\0", {1, 56000, 0, 1});
    append(strl, chunk("strf", f));
    Movi m;
    m.add("00dc", key(), true);
    m.add("01wb", Bytes(2240, 1), true);
    ASSERT_TRUE(open(film({picture25(), list("strl", strl)}, m)));
    ASSERT_EQ(avi.audioTrackCount(), 1);
    EXPECT_EQ(avi.audio().formatTag, kAc3);
}

TEST_F(NanoAviFileTest, SoundThatCannotBePlayedIsNoTrack) {
    Movi m;
    m.add("00dc", key(), true);
    m.add("01wb", Bytes(640, 1), true);
    ASSERT_TRUE(open(film({picture25(), sound({0x161, 44100, 16000, 1, 0}, {1, 16000, 0, 1})}, m)));   // WMA
    EXPECT_EQ(avi.audioTrackCount(), 0);
    EXPECT_EQ(avi.audio().formatTag, 0x161);
    EXPECT_EQ(tracks(), "v");
}

TEST(NanoAviPcm, OtherWidthsBecome16Bits) {
    std::vector<int16_t> out;
    const Bytes b8 = {0, 128, 255};
    NanoAviFile::pcmTo16(b8.data(), b8.size(), 8, out);
    EXPECT_EQ(out, (std::vector<int16_t>{-32768, 0, 32512}));
    const Bytes b24 = {0x11, 0x22, 0x33, 0, 0, 0x80};
    NanoAviFile::pcmTo16(b24.data(), b24.size(), 24, out);
    EXPECT_EQ(out, (std::vector<int16_t>{0x3322, -32768}));
    const Bytes b32 = {1, 2, 3, 0x84};
    NanoAviFile::pcmTo16(b32.data(), b32.size(), 32, out);
    EXPECT_EQ(out, (std::vector<int16_t>{-31741}));
}

TEST_F(NanoAviFileTest, TheDecodersHeaders) {
    const Bytes vol = {0, 0, 1, 0x20, 0xAA, 0xBB};
    Bytes headed = vol;
    append(headed, key());
    Movi m;
    m.add("00dc", headed, true);
    Bytes csd;
    const Bytes own = {0, 0, 1, 0x20, 0xCC};
    ASSERT_TRUE(open(film({picture({1, 25, 0, 0}, "XVID", own)}, m)));
    EXPECT_TRUE(avi.videoCsd(csd));
    EXPECT_EQ(csd, own);
    ASSERT_TRUE(open(film({picture({1, 25, 0, 0}, "XVID", {1, 2, 3, 4, 5})}, m)));   // something else
    EXPECT_TRUE(avi.videoCsd(csd));
    EXPECT_EQ(csd, vol);
}

// ---- a recording or a download that stopped ----

TEST_F(NanoAviFileTest, ACutOffFilePlaysAsFarAsItGoes) {
    Movi m;
    m.add("00dc", key(), true);
    m.add("00dc", delta());
    Bytes b = headers({picture25()});
    putId(b, "LIST");
    put32(b, 0);                                                  // the size comes when a recording ends
    putId(b, "movi");
    append(b, m.data);
    Bytes cut = b;
    append(cut, claiming("00dc", {1, 2, 3}, 100));
    ASSERT_TRUE(open(cut));
    EXPECT_EQ(tracks(), "vv");
    ASSERT_TRUE(open(b, 1 << 20));                                // zeros where the rest would be
    EXPECT_EQ(tracks(), "vv");
}

// Back while a long recording without an index is read.
TEST_F(NanoAviFileTest, ReadingCanBeCancelled) {
    Movi m;
    m.add("00dc", key(), true);
    for (int n = 0; n < 9; n++) m.add("00dc", delta());
    for (bool indexed : {true, false}) {
        SCOPED_TRACE(indexed);
        ASSERT_TRUE(open(film({picture25()}, m, indexed)));       // writes the file
        const std::string path = mDir / "film.avi";
        std::atomic<bool> cancel{true};
        EXPECT_FALSE(avi.open(path, &cancel));
        EXPECT_FALSE(avi.isOpen());
        cancel = false;
        EXPECT_TRUE(avi.open(path, &cancel));
        EXPECT_EQ(avi.sampleCount(), 10);
    }
    std::atomic<bool> stop{true};                                 // the title is closed during a seek
    EXPECT_EQ(avi.seekPlace(0.36, -1, &stop).video, 9);
    EXPECT_EQ(avi.seekPlace(0.36, -1).video, 0);
}

TEST_F(NanoAviFileTest, WhatIsNoFilmIsRefused) {
    EXPECT_FALSE(open({}));
    EXPECT_FALSE(open(Bytes(100, 'R')));
    EXPECT_FALSE(open(headers({picture25(), mp3()})));
    EXPECT_FALSE(avi.isOpen());
}

}  // namespace
