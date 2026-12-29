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

// Android's AC-3 decoder (nano/NanoAc3.cpp over the vendored liba52) on damaged and made-up frames:
// silence of the right length, and nothing read outside the frame or liba52's tables (the sanitizers
// watch). The frames are written here, 128 bytes each (48 kHz, 32 kbit/s).

#include <stdint.h>
#include <stdlib.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <initializer_list>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "NanoAc3.h"
#include "NanoAviFile.h"

namespace {

constexpr int kBytes = 128;             // a frame
constexpr size_t kSamples = 1536 * 2;   // what it decodes to, left and right
constexpr size_t kBlock = 256 * 2;

using Frame = std::vector<uint8_t>;

struct Bits {
    Frame bytes;
    int count = 0;
    void put(unsigned value, int bits) {
        for (int i = bits - 1; i >= 0; i--) {
            if (count % 8 == 0) bytes.push_back(0);
            if ((value >> i) & 1) bytes.back() = (uint8_t)(bytes.back() | (0x80 >> (count % 8)));
            count++;
        }
    }
};

int channelsOf(int acmod) {
    const int n[8] = {2, 1, 2, 3, 3, 4, 4, 5};
    return n[acmod];
}

// The frame's header, up to the first block.
Bits header(int acmod) {
    Bits w;
    w.put(0x0b77, 16);
    w.put(0, 16);      // crc1: only the whole frame's checksum is looked at
    w.put(0, 8);       // 48 kHz, 32 kbit/s
    w.put(8, 5);       // bsid
    w.put(0, 3);       // bsmod
    w.put((unsigned)acmod, 3);
    if ((acmod & 1) && acmod != 1) w.put(0, 2);   // cmixlev
    if (acmod & 4) w.put(0, 2);                   // surmixlev
    if (acmod == 2) w.put(0, 2);                  // dsurmod
    w.put(0, 1);       // lfeon
    w.put(31, 5);      // dialnorm
    w.put(0, 3);       // compre, langcode, audprodie
    w.put(0, 2);       // copyrightb, origbs
    w.put(0, 3);       // timecod1e, timecod2e, addbsie
    return w;
}

// A first block: every channel gets the exponents `exps` (exps[0], then steps of -2 to 2, one step per
// `each` coefficients: 1 is D15, 4 is D45) up to coefficient chbwcod * 3 + 73.
struct Block {
    int chbwcod = 0;
    int each = 4;
    std::vector<int> exps = std::vector<int>(253, 2);
    unsigned bai = 0;     // sdcycod, fdcycod, sgaincod, dbpbcod, floorcod
    unsigned csnr = 0;
    unsigned chBai = 0;   // fsnroffst, fgaincod
    // Delta bit allocation (one channel only): `delta` (0 to 7: -4 to -1, 1 to 4) for one band; -1: none.
    int deltaBand = -1;
    unsigned delta = 0;
    unsigned sounds = 31;   // dithflag, the first channel's bit lowest: the rest are silent
};

// One bit for each of n channels, the first channel's first; in `mask` it is the lowest.
void putChannels(Bits& w, int n, unsigned mask) {
    for (int c = 0; c < n; c++) w.put((mask >> c) & 1, 1);
}

void firstBlock(Bits& w, int acmod, const Block& b) {
    const int n = channelsOf(acmod);
    w.put(0, n);               // blksw
    putChannels(w, n, b.sounds);   // dithflag
    w.put(0, 1);               // dynrnge
    w.put(2, 2);               // cplstre, cplinu: no coupling
    if (acmod == 2) w.put(16, 5);   // rematstr, no band
    for (int c = 0; c < n; c++) w.put(b.each == 1 ? 1 : 3, 2);   // chexpstr
    for (int c = 0; c < n; c++) w.put((unsigned)b.chbwcod, 6);
    const int end = b.chbwcod * 3 + 73;
    const int groups = (end + 3 * b.each - 4) / (3 * b.each);
    for (int c = 0; c < n; c++) {
        w.put((unsigned)b.exps[0], 4);
        for (int g = 0; g < groups; g++) {
            unsigned code = 0;
            for (int k = 1; k <= 3; k++) {
                const size_t i = (size_t)(3 * g + k);
                code = code * 5 + (unsigned)(b.exps[i] - b.exps[i - 1] + 2);
            }
            w.put(code, 7);
        }
        w.put(0, 2);           // gainrng
    }
    w.put(1, 1);               // baie
    w.put(b.bai, 11);
    w.put(1, 1);               // snroffste
    w.put(b.csnr, 6);
    for (int c = 0; c < n; c++) w.put(b.chBai, 7);
    if (b.deltaBand < 0) {
        w.put(0, 1);           // deltbaie
    } else {
        w.put(1, 1);
        w.put(1, 2);           // new
        w.put(1, 3);           // two segments, the first empty
        w.put((unsigned)(b.deltaBand / 2), 5);
        w.put(0, 7);
        w.put((unsigned)(b.deltaBand - b.deltaBand / 2), 5);
        w.put(1, 4);
        w.put(b.delta, 3);
    }
    w.put(0, 1);               // skiple
}

// A block that sends nothing and reuses everything. `sounds` as in Block; `shorts` are the channels
// with short transforms (blksw): where they differ, liba52 mixes the channels down after the transform.
void reuseBlock(Bits& w, int acmod, unsigned sounds = 31, unsigned shorts = 0) {
    const int n = channelsOf(acmod);
    putChannels(w, n, shorts);
    putChannels(w, n, sounds);
    w.put(0, 2);                    // dynrnge, cplstre
    if (acmod == 2) w.put(0, 1);    // rematstr
    w.put(0, 2 * n);                // chexpstr
    w.put(0, 4);                    // baie, snroffste, deltbaie, skiple
}

unsigned crc16(const uint8_t* p, int n) {
    unsigned crc = 0;
    for (int i = 0; i < n * 8; i++) {
        const unsigned bit = (p[i / 8] >> (7 - i % 8)) & 1;
        const unsigned top = (crc >> 15) & 1;
        crc = (crc << 1) & 0xffff;
        if (top != bit) crc ^= 0x8005;
    }
    return crc;
}

// The whole frame: zeros up to its length, and the checksum.
Frame finish(const Bits& w) {
    Frame f = w.bytes;
    EXPECT_LE(f.size(), (size_t)(kBytes - 2)) << "the frame does not fit";
    f.resize((size_t)(kBytes - 2), 0);
    const unsigned crc = crc16(f.data() + 2, kBytes - 4);
    f.push_back((uint8_t)(crc >> 8));
    f.push_back((uint8_t)crc);
    return f;
}

// Noise in every block. No coefficient has bits of its own (all SNR offsets are 0), so the decoder's
// dither at the exponents' level is what sounds, and the blocks' places in the frame are known.
Frame loudFrame(int acmod = 2, unsigned sounds = 31, unsigned shorts = 0) {
    Block first;
    first.sounds = sounds;
    Bits w = header(acmod);
    firstBlock(w, acmod, first);
    for (int i = 1; i < 6; i++) reuseBlock(w, acmod, sounds, shorts);
    return finish(w);
}

// The same sound in a longer frame. `code`: the header's byte for the sample and bit rate; `bytes`: what it means.
Frame longFrame(unsigned code, int bytes) {
    Frame f = loudFrame();
    f[4] = (uint8_t)code;
    f.resize((size_t)(kBytes - 2));
    f.resize((size_t)(bytes - 2), 0);
    const unsigned crc = crc16(f.data() + 2, bytes - 4);
    f.push_back((uint8_t)(crc >> 8));
    f.push_back((uint8_t)crc);
    return f;
}

// Every block reuses what no block of this frame sent.
Frame emptyFrame(int acmod = 2, unsigned shorts = 0) {
    Bits w = header(acmod);
    for (int i = 0; i < 6; i++) reuseBlock(w, acmod, 31, shorts);
    return finish(w);
}

Frame join(std::initializer_list<Frame> frames) {
    Frame all;
    for (const Frame& f : frames) all.insert(all.end(), f.begin(), f.end());
    return all;
}

// The loudest of the samples [from, to).
int loudest(const std::vector<int16_t>& pcm, size_t from, size_t to) {
    int most = 0;
    for (size_t i = from; i < to && i < pcm.size(); i++) most = std::max(most, abs((int)pcm[i]));
    return most;
}

// The loudest of one side (0: left, 1: right) of the block that starts at `from`.
int loudestSide(const std::vector<int16_t>& pcm, size_t from, size_t side) {
    int most = 0;
    for (size_t i = from + side; i < from + kBlock && i < pcm.size(); i += 2) most = std::max(most, abs((int)pcm[i]));
    return most;
}

// Whether left and right are the same in the samples [from, to).
bool sidesAlike(const std::vector<int16_t>& pcm, size_t from, size_t to) {
    for (size_t i = from; i + 1 < to && i + 1 < pcm.size(); i += 2) {
        if (pcm[i] != pcm[i + 1]) return false;
    }
    return true;
}

struct Decoder {
    android::NanoAc3 ac3;
    std::vector<int16_t> pcm;
    int rate = 0;
    Decoder() { EXPECT_TRUE(ac3.init()); }
    // The data in a block of exactly its size, so that ASan sees a read past it.
    int decode(const Frame& data) {
        const std::vector<uint8_t> exact(data.begin(), data.end());
        pcm.clear();
        return ac3.decode(exact.data(), (int)exact.size(), pcm, rate);
    }
};

// The sound of an .avi film as NanoAviDemux plays it: in pieces that do not know of frames.
struct AviSound {
    Decoder d;
    NanoAviSoundGaps gaps;
    Frame rest;
    int64_t sound = 0, silence = 0;   // frames of sound
    // `guess`: as for NanoAviSoundGaps::place.
    AviSound(const Frame& film, size_t piece, size_t from = 0, double guess = 1536.0 / kBytes) {
        for (size_t at = from; at < film.size(); at += piece) {
            const size_t end = std::min(at + piece, film.size());
            rest.insert(rest.end(), film.data() + at, film.data() + end);
            const int used = d.decode(rest);
            rest.erase(rest.begin(), rest.begin() + used);
            for (const NanoAviSoundGaps::Part& p :
                 gaps.place(d.ac3.gaps(), d.pcm.size(), d.ac3.frameBytes(), guess)) {
                silence += p.silence;
                sound += (int64_t)(p.to - p.from) / 2;
            }
        }
    }
};

Frame filmOf(int frames) {
    Frame all;
    for (int i = 0; i < frames; i++) {
        const Frame f = loudFrame();
        all.insert(all.end(), f.begin(), f.end());
    }
    return all;
}

constexpr int kFilmFrames = 24;
constexpr int64_t kFilmTime = kFilmFrames * 1536;
const size_t kPieces[] = {50, 100, 128, 300, 1000, 5000};   // less than a frame up to the whole film

}  // namespace

TEST(Ac3DecoderTest, AnUndamagedFilmGetsNoSilence) {
    const Frame film = filmOf(kFilmFrames);
    for (size_t piece : kPieces) {
        const AviSound whole(film, piece);
        EXPECT_EQ(whole.sound, kFilmTime) << piece;
        EXPECT_EQ(whole.silence, 0) << piece;
        // Nor after a seek, which mostly lands inside a frame.
        for (size_t from = piece; from < film.size(); from += piece)
            EXPECT_EQ(AviSound(film, piece, from).silence, 0) << piece << " from " << from;
    }
}

TEST(Ac3DecoderTest, AFilmWithAHoleKeepsItsTime) {
    // Holes that begin and end anywhere in a frame, inside one piece and over several.
    for (size_t piece : kPieces) {
        for (size_t at = 2 * kBytes; at < 3 * kBytes; at += 9) {
            for (size_t size : {20, 128, 200, 700, 1500}) {
                Frame film = filmOf(kFilmFrames);
                std::fill_n(film.begin() + (std::ptrdiff_t)at, size, (uint8_t)0);
                const AviSound s(film, piece);
                // A few bytes can be counted twice where a piece ends in the frame the hole begins in.
                EXPECT_NEAR((double)(s.sound + s.silence), (double)kFilmTime, 100.0)
                    << piece << ": " << size << " at " << at;
            }
        }
    }
}

TEST(Ac3DecoderTest, ADamagedFrameIsNotMadeUpForTwice) {
    // The decoder already made it silent, and passes over most of its bytes one by one.
    Frame film = filmOf(kFilmFrames);
    std::fill_n(film.begin() + 2 * kBytes + 20, kBytes - 20 + 4, (uint8_t)0);   // and the next one's header
    const AviSound s(film, 1000);
    EXPECT_EQ(s.sound, kFilmTime - 1536);
    EXPECT_EQ(s.silence, 1536);
}

TEST(Ac3DecoderTest, AHoleToTheEndOfTheFilmIsSilent) {
    Frame film = filmOf(kFilmFrames);
    std::fill(film.begin() + 5 * kBytes, film.end(), (uint8_t)0);
    const AviSound s(film, 300);
    EXPECT_EQ(s.sound, 5 * 1536);
    EXPECT_NEAR((double)s.silence, (double)(kFilmTime - s.sound), 100.0);   // the last six bytes wait for more
}

TEST(Ac3DecoderTest, ASeekIntoAHoleKeepsItsTime) {
    // Longer than the longest frame: no good one was heard, so nothing else tells it from a frame's rest.
    constexpr int kHole = 40;
    Frame film = filmOf(kFilmFrames + kHole);
    std::fill_n(film.begin() + 2 * kBytes, kHole * kBytes, (uint8_t)0);
    const size_t from = 3 * 300;
    const AviSound s(film, 300, from);
    EXPECT_EQ(s.sound, (kFilmFrames - 2) * 1536);
    EXPECT_NEAR((double)(s.sound + s.silence), (double)(film.size() - from) * 12.0, 1.0);
}

// A film at 448 kbit/s whose hole holds other data instead of zeros, and in it a frame of 128 bytes by chance.
TEST(Ac3DecoderTest, AChanceFrameInAHoleDoesNotSetItsLength) {
    constexpr size_t kLong = 1792;
    constexpr size_t kBefore = 4, kHole = 30, kAll = 40;           // in frames
    Frame film;
    for (size_t i = 0; i < kAll; i++) {
        const Frame f = longFrame(30, (int)kLong);
        film.insert(film.end(), f.begin(), f.end());
    }
    std::fill_n(film.begin() + (std::ptrdiff_t)(kBefore * kLong), kHole * kLong, (uint8_t)0x55);
    Frame chance = loudFrame();
    chance.back() ^= 1;                                            // its checksum is not right
    std::copy(chance.begin(), chance.end(), film.begin() + (std::ptrdiff_t)(kBefore * kLong + 10000));
    // From the beginning, and from the hole's first byte (Resume): there no checksum was right yet.
    for (size_t from : {(size_t)0, kBefore * kLong}) {
        const AviSound s(film, 1500, from, 1536.0 / kLong);
        // The chance frame itself sounds longer than its 128 bytes stand for, but by less than a frame.
        EXPECT_NEAR((double)(s.sound + s.silence), (double)((kAll - from / kLong) * 1536), 1536.0) << from;
        EXPECT_EQ(s.d.ac3.frameBytes(), (int)kLong) << from;
    }
}

TEST(Ac3DecoderTest, AFramesLengthIsKnownFromTwoInARow) {
    const Frame a = longFrame(30, 1792), b = loudFrame();
    Decoder d;
    d.decode(a);
    EXPECT_EQ(d.ac3.frameBytes(), 0);
    d.decode(a);                                                   // in a call of its own
    EXPECT_EQ(d.ac3.frameBytes(), 1792);
    d.ac3.reset();                                                 // a seek: still the same sound
    const Frame other(50, 0x55);
    d.decode(join({other, b, other, b, other}));
    EXPECT_EQ(d.ac3.frameBytes(), 1792);                           // not one right after the other
    d.decode(join({b, b}));
    EXPECT_EQ(d.ac3.frameBytes(), kBytes);

    // 44.1 kHz: two lengths in turn.
    Decoder cd;
    cd.decode(join({longFrame(0x40 | 30, 1950), longFrame(0x40 | 31, 1952)}));
    EXPECT_EQ(cd.ac3.frameBytes(), 1952);
}

TEST(Ac3DecoderTest, WholeFramesSoundAndAPartialOneWaits) {
    Decoder d;
    Frame data = join({loudFrame(), loudFrame(), loudFrame()});
    data.resize(data.size() - 10);
    EXPECT_EQ(d.decode(data), 2 * kBytes);
    EXPECT_EQ(d.rate, 48000);
    ASSERT_EQ(d.pcm.size(), 2 * kSamples);
    for (size_t at = 0; at < d.pcm.size(); at += kBlock) EXPECT_GT(loudest(d.pcm, at, at + kBlock), 100) << at;
}

TEST(Ac3DecoderTest, ADamagedFrameIsSilentAndKeepsItsTime) {
    Decoder d;
    Frame bad = loudFrame();
    bad[20] ^= 0x40;
    EXPECT_EQ(d.decode(join({loudFrame(), bad, loudFrame()})), 3 * kBytes);
    ASSERT_EQ(d.pcm.size(), 3 * kSamples);
    EXPECT_GT(loudest(d.pcm, 0, kSamples), 100);
    EXPECT_EQ(loudest(d.pcm, kSamples, 2 * kSamples), 0);
    EXPECT_GT(loudest(d.pcm, 2 * kSamples, 3 * kSamples), 100);
}

TEST(Ac3DecoderTest, AFrameCutShortDoesNotTakeTheNextOneWithIt) {
    Decoder d;
    Frame cut = loudFrame();
    cut.resize(60);
    const Frame data = join({loudFrame(), cut, loudFrame(), loudFrame()});
    EXPECT_EQ(d.decode(data), (int)data.size());
    ASSERT_EQ(d.pcm.size(), 4 * kSamples);
    EXPECT_EQ(loudest(d.pcm, kSamples, 2 * kSamples), 0);
    EXPECT_GT(loudest(d.pcm, 2 * kSamples, 3 * kSamples), 100);
    EXPECT_GT(loudest(d.pcm, 3 * kSamples, 4 * kSamples), 100);
}

TEST(Ac3DecoderTest, AStreamWithoutRightChecksumsPlays) {
    Frame bad = loudFrame();
    bad.back() ^= 1;
    Decoder never;
    EXPECT_EQ(never.decode(bad), kBytes);
    EXPECT_GT(loudest(never.pcm, 0, kSamples), 100);

    // Nor does one stay silent whose checksums stop being right.
    Decoder stops;
    stops.decode(loudFrame());
    for (int i = 0; i < 30; i++) stops.decode(bad);
    ASSERT_EQ(stops.pcm.size(), kSamples);
    EXPECT_GT(loudest(stops.pcm, 0, kSamples), 100);
}

TEST(Ac3DecoderTest, AFrameUsesNothingOfAnEarlierOne) {
    // The first frame ever: liba52 read what its memory happened to hold.
    Decoder fresh;
    EXPECT_EQ(fresh.decode(emptyFrame()), kBytes);
    ASSERT_EQ(fresh.pcm.size(), kSamples);
    EXPECT_EQ(loudest(fresh.pcm, 0, kSamples), 0);

    // After another frame: only the end of that one's last block, which every frame starts with.
    Decoder d;
    EXPECT_EQ(d.decode(join({loudFrame(), emptyFrame()})), 2 * kBytes);
    ASSERT_EQ(d.pcm.size(), 2 * kSamples);
    EXPECT_GT(loudest(d.pcm, kSamples, kSamples + kBlock), 0);
    EXPECT_EQ(loudest(d.pcm, kSamples + kBlock, 2 * kSamples), 0);
}

TEST(Ac3DecoderTest, NothingFromBeforeASeekSounds) {
    Decoder d;
    d.decode(loudFrame());
    d.ac3.reset();
    d.decode(emptyFrame());
    ASSERT_EQ(d.pcm.size(), kSamples);
    EXPECT_EQ(loudest(d.pcm, 0, kSamples), 0);
}

TEST(Ac3DecoderTest, ABlockThatFailsLeavesTheRestOfTheFrameSilent) {
    Bits w = header(2);
    firstBlock(w, 2, Block());
    w.put(3, 4);     // blksw, dithflag
    w.put(0, 3);     // dynrnge, cplstre, rematstr
    w.put(12, 4);    // chexpstr: new for the first channel
    w.put(61, 6);    // chbwcod: 60 is the highest
    Decoder d;
    EXPECT_EQ(d.decode(join({finish(w), loudFrame()})), 2 * kBytes);
    ASSERT_EQ(d.pcm.size(), 2 * kSamples);
    EXPECT_GT(loudest(d.pcm, 0, kBlock), 100);
    EXPECT_EQ(loudest(d.pcm, kBlock, kSamples), 0);
    EXPECT_GT(loudest(d.pcm, kSamples, 2 * kSamples), 100);
}

TEST(Ac3DecoderTest, AFrameThatAsksForMoreThanItHasReadsNothingBehindIt) {
    // Five channels of 253 coefficients at 16 bits in each of six blocks: 15 KB out of 128 bytes.
    Block b;
    b.chbwcod = 60;
    b.exps.assign(253, 0);
    b.bai = 7;
    b.csnr = 63;
    b.chBai = 127;
    Bits w = header(7);
    firstBlock(w, 7, b);
    Decoder d;
    EXPECT_EQ(d.decode(finish(w)), kBytes);
    EXPECT_EQ(d.pcm.size(), kSamples);
}

TEST(Ac3DecoderTest, BitAllocationStaysInsideItsTable) {
    // Both ends of baptab (liba52/README.md): the highest SNR offsets on a loud band...
    Block low;
    low.chbwcod = 60;
    low.each = 1;
    low.exps.assign(253, 0);
    low.exps[0] = 2;
    low.bai = 7;
    low.csnr = 63;
    low.chBai = 127;
    low.deltaBand = 1;
    low.delta = 0;
    // ...and the lowest on a quiet band next to a loud one.
    Block high;
    high.chbwcod = 60;
    high.each = 1;
    high.exps.assign(253, 24);
    for (int i = 0; i < 156; i++) high.exps[(size_t)i] = i < 144 ? 0 : 2 * (i - 143);
    high.bai = 0x18;
    high.csnr = 0;
    high.chBai = 8;
    high.deltaBand = 46;
    high.delta = 7;
    for (const Block& b : {low, high}) {
        Bits w = header(1);
        firstBlock(w, 1, b);
        Decoder d;
        EXPECT_EQ(d.decode(finish(w)), kBytes);
        EXPECT_EQ(d.pcm.size(), kSamples);
    }
}

TEST(Ac3DecoderTest, MonoSoundsAlikeOnBothSides) {
    // After a stereo frame, whose right side must not stay under the mono sound.
    Decoder d;
    EXPECT_EQ(d.decode(join({loudFrame(), loudFrame(1), loudFrame(1)})), 3 * kBytes);
    ASSERT_EQ(d.pcm.size(), 3 * kSamples);
    EXPECT_FALSE(sidesAlike(d.pcm, 0, kSamples));
    for (size_t at = kSamples; at < d.pcm.size(); at += kBlock) EXPECT_GT(loudest(d.pcm, at, at + kBlock), 100) << at;
    EXPECT_TRUE(sidesAlike(d.pcm, kSamples, d.pcm.size()));
}

// A silent frame with other channels has the end of the frame before it in its first block, on the side
// where that was. Bits of `sounds` for 5.1's channels: left, centre, right, left and right surround.
TEST(Ac3DecoderTest, TheEndOfStereoStaysOnItsSideIn51) {
    // Once with the same transforms in all channels and once with different ones: liba52 mixes the
    // overlap down in the first and spreads it out again in the second.
    for (unsigned shorts : {0u, 1u}) {
        Decoder d;
        EXPECT_EQ(d.decode(join({loudFrame(2, 2), emptyFrame(7, shorts)})), 2 * kBytes);
        ASSERT_EQ(d.pcm.size(), 2 * kSamples);
        EXPECT_EQ(loudestSide(d.pcm, kSamples, 0), 0) << shorts;
        EXPECT_GT(loudestSide(d.pcm, kSamples, 1), 100) << shorts;
        EXPECT_EQ(loudest(d.pcm, kSamples + kBlock, 2 * kSamples), 0) << shorts;
    }
}

TEST(Ac3DecoderTest, TheEndOf51sCentreStaysInTheMiddleInStereo) {
    for (unsigned shorts : {0u, 1u}) {
        Decoder d;
        EXPECT_EQ(d.decode(join({loudFrame(7, 2, shorts), emptyFrame()})), 2 * kBytes);
        ASSERT_EQ(d.pcm.size(), 2 * kSamples);
        EXPECT_GT(loudest(d.pcm, kSamples, kSamples + kBlock), 100) << shorts;
        EXPECT_TRUE(sidesAlike(d.pcm, kSamples, 2 * kSamples)) << shorts;
    }
}

TEST(Ac3DecoderTest, TheEndOfMonoStaysInTheMiddleInStereo) {
    Decoder d;
    EXPECT_EQ(d.decode(join({loudFrame(1), emptyFrame()})), 2 * kBytes);
    ASSERT_EQ(d.pcm.size(), 2 * kSamples);
    EXPECT_GT(loudest(d.pcm, kSamples, kSamples + kBlock), 100);
    EXPECT_TRUE(sidesAlike(d.pcm, kSamples, 2 * kSamples));
}

TEST(Ac3DecoderTest, AnotherDecodersStartLeavesOneThatPlaysAlone) {
    // Two game videos in a row in the ES-DE home: the first one's sound may start only when the second's
    // already plays. The transform's tables are shared by both.
    constexpr size_t kFrames = 60;
    const Frame frame = loudFrame();
    std::vector<std::vector<int16_t>> alone;
    Decoder first;
    for (size_t i = 0; i < kFrames; i++) {
        first.decode(frame);
        alone.push_back(first.pcm);
    }

    Decoder d;
    std::atomic<bool> stop{false};
    std::atomic<int> starts{0};
    std::thread others([&stop, &starts] {
        while (!stop.load()) {
            android::NanoAc3 other;
            if (other.init()) starts++;
        }
    });
    while (starts.load() == 0) std::this_thread::yield();
    size_t changed = 0;
    for (size_t i = 0; i < kFrames; i++) {
        d.decode(frame);
        if (d.pcm != alone[i]) changed++;
    }
    stop.store(true);
    others.join();
    EXPECT_EQ(changed, 0u);
}
