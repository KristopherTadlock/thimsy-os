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

// The audio player's plain parts (NanoAudioCore.h). Plain C++: also built and run on the host.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "NanoAudioCore.h"

using namespace nanoaudio;

namespace {

float floatOfBits(uint32_t bits) {
    float v;
    memcpy(&v, &bits, sizeof v);
    return v;
}

void put16(std::vector<uint8_t>& b, int v) {
    b.push_back((uint8_t)(v & 0xFF));
    b.push_back((uint8_t)((v >> 8) & 0xFF));
}
void put32(std::vector<uint8_t>& b, uint32_t v) {
    for (int i = 0; i < 4; i++) b.push_back((uint8_t)(v >> (8 * i)));
}
void putTag(std::vector<uint8_t>& b, const char* tag) { b.insert(b.end(), tag, tag + 4); }

// The start of a WAV file with its format chunk.
std::vector<uint8_t> wavHead(int tag, int channels, uint32_t rate, int bits) {
    std::vector<uint8_t> b;
    putTag(b, "RIFF");
    put32(b, 0);
    putTag(b, "WAVE");
    putTag(b, "fmt ");
    put32(b, 16);
    put16(b, tag);
    put16(b, channels);
    put32(b, rate);
    put32(b, 0);
    put16(b, 0);
    put16(b, bits);
    return b;
}
void putData(std::vector<uint8_t>& b, uint32_t size, const std::vector<int>& samples16) {
    putTag(b, "data");
    put32(b, size);
    for (int s : samples16) put16(b, s);
}

}  // namespace

// ---- formats ----

TEST(AudioFormat, TakesWhatFilesHave) {
    EXPECT_TRUE(formatOk(8000, 1));
    EXPECT_TRUE(formatOk(48000, 2));
    EXPECT_TRUE(formatOk(192000, 8));
}

TEST(AudioFormat, RefusesWhatOnlyADamagedFileNames) {
    EXPECT_FALSE(formatOk(0, 2));
    EXPECT_FALSE(formatOk(-48000, 2));
    EXPECT_FALSE(formatOk(2000000000, 2));
    EXPECT_FALSE(formatOk(48000, 0));
    EXPECT_FALSE(formatOk(48000, 255));
}

TEST(AudioFormat, RingHoldsThreeSeconds) { EXPECT_EQ(ringSamples(48000, 2), (size_t)288000); }

// ---- samples ----

TEST(AudioSample, FloatKeepsItsLevel) {
    EXPECT_EQ(pcmFromFloat(0.0f), 0);
    EXPECT_EQ(pcmFromFloat(0.5f), 16383);
    EXPECT_EQ(pcmFromFloat(-0.5f), -16383);
}

TEST(AudioSample, FloatPastFullScaleIsClipped) {
    EXPECT_EQ(pcmFromFloat(1.0f), 32767);
    EXPECT_EQ(pcmFromFloat(1e30f), 32767);
    EXPECT_EQ(pcmFromFloat(-1e30f), -32768);
}

TEST(AudioSample, NotANumberIsSilence) {
    EXPECT_EQ(pcmFromFloat(floatOfBits(0x7FC00000u)), 0);
    EXPECT_EQ(pcmFromFloat(floatOfBits(0xFF800001u)), 0);
}

TEST(AudioSample, InfinityIsFullScale) {
    EXPECT_EQ(pcmFromFloat(floatOfBits(0x7F800000u)), 32767);
    EXPECT_EQ(pcmFromFloat(floatOfBits(0xFF800000u)), -32768);
}

TEST(AudioSample, WiderSamplesKeepTheirTopBits) {
    const uint8_t s16[] = {0x34, 0x12};
    const uint8_t s24[] = {0xFF, 0x34, 0x12};
    const uint8_t s32[] = {0xFF, 0xFF, 0x00, 0x80};
    EXPECT_EQ(pcmFromBytes(s16, 16, false), 0x1234);
    EXPECT_EQ(pcmFromBytes(s24, 24, false), 0x1234);
    EXPECT_EQ(pcmFromBytes(s32, 32, false), -32768);
}

// ---- the ring ----

TEST(PcmRing, KeepsTheOrderAcrossItsEnd) {
    PcmRing ring;
    ring.reserve(5);   // not a whole number of stereo frames
    const int16_t a[] = {1, 2, 3, 4}, b[] = {5, 6, 7, 8};
    int16_t out[4] = {};
    EXPECT_EQ(ring.write(a, 4), (size_t)4);
    ring.read(out, 4, 1.0f);
    EXPECT_EQ(ring.write(b, 4), (size_t)4);
    ring.read(out, 4, 1.0f);
    for (int i = 0; i < 4; i++) EXPECT_EQ(out[i], b[i]);
    EXPECT_EQ(ring.readable(), (size_t)0);
}

TEST(PcmRing, TakesOnlyWhatFits) {
    PcmRing ring;
    ring.reserve(4);
    const int16_t s[] = {1, 2, 3, 4, 5, 6};
    EXPECT_EQ(ring.write(s, 6), (size_t)4);
    EXPECT_EQ(ring.write(s, 1), (size_t)0);
    ring.skip(2);
    EXPECT_EQ(ring.write(s + 4, 2), (size_t)2);
    int16_t out[4] = {};
    ring.read(out, 4, 1.0f);
    EXPECT_EQ(out[0], 3);
    EXPECT_EQ(out[3], 6);
}

TEST(PcmRing, WithoutRoomTakesNothing) {
    PcmRing ring;
    const int16_t s[] = {1};
    EXPECT_EQ(ring.write(s, 1), (size_t)0);
    EXPECT_EQ(ring.readable(), (size_t)0);
}

TEST(PcmRing, ReadsAtTheVolume) {
    PcmRing ring;
    ring.reserve(2);
    const int16_t s[] = {1000, -1000};
    ring.write(s, 2);
    int16_t out[2] = {};
    ring.read(out, 2, 0.5f);
    EXPECT_EQ(out[0], 500);
    EXPECT_EQ(out[1], -500);
}

TEST(PcmRing, ClearDropsTheLastTrack) {
    PcmRing ring;
    ring.reserve(4);
    const int16_t s[] = {1, 2, 3};
    ring.write(s, 3);
    ring.clear();
    EXPECT_EQ(ring.readable(), (size_t)0);
    EXPECT_EQ(ring.capacity(), (size_t)4);
}

// ---- the clock ----

TEST(PlayClock, IsTheSeekPlusWhatWasPlayed) {
    PlayClock clock;
    clock.setRate(48000);
    clock.reset(10.0);
    clock.add(24000);
    EXPECT_NEAR(clock.seconds(), 10.5, 1e-9);
}

// HE-AAC: the container says 24000 and the decoder 48000, so the output changes after a seek.
TEST(PlayClock, ANewRateLeavesThePositionAlone) {
    PlayClock clock;
    clock.setRate(24000);
    clock.reset(100.0);
    clock.add(24000);
    clock.setRate(48000);
    EXPECT_NEAR(clock.seconds(), 101.0, 1e-9);
    clock.add(48000);
    EXPECT_NEAR(clock.seconds(), 102.0, 1e-9);
}

TEST(PlayClock, KeepsASeekMadeBeforeThereIsAnOutput) {
    PlayClock clock;
    clock.reset(30.0);
    EXPECT_NEAR(clock.seconds(), 30.0, 1e-9);
    clock.setRate(44100);
    EXPECT_NEAR(clock.seconds(), 30.0, 1e-9);
}

// ---- the wait for a video's first picture ----

// The picture took two seconds to come: the sound is still all there, and both start at the same place.
TEST(Preroll, TheSoundWaitsForThePicture) {
    PcmRing ring;
    ring.reserve(8);
    const int16_t s[] = {1, 2, 3, 4};
    ring.write(s, 4);
    Preroll wait;
    EXPECT_FALSE(wait.muted());
    wait.mute();
    EXPECT_TRUE(wait.muted());
    wait.pass(ring, 4, 2);
    EXPECT_EQ(ring.readable(), (size_t)4);
    EXPECT_EQ(wait.arm(0.0, 0.0, 2), 0.0);
    EXPECT_FALSE(wait.muted());
    EXPECT_TRUE(wait.skipEarly(ring, 2));
    EXPECT_EQ(ring.readable(), (size_t)4);
}

// The first key picture lies behind more sound than the ring holds: what is let go is counted, or the sound
// would be that far ahead of the picture for the rest of the title. Each time makes room once: a decoder that
// is slow to start after that costs no more sound.
TEST(Preroll, SoundThatWasLetGoIsCountedOnce) {
    PcmRing ring;
    ring.reserve(16);
    const int16_t s[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    ring.write(s, 12);
    Preroll wait;
    wait.mute();
    wait.drain();
    wait.pass(ring, 4, 2);
    wait.drain();
    wait.pass(ring, 4, 2);
    wait.pass(ring, 4, 2);   // not asked for
    EXPECT_EQ(ring.readable(), (size_t)4);
    EXPECT_NEAR(wait.arm(0.5, -1.0, 2), 2.5, 1e-9);   // four frames of two samples, two a second
    EXPECT_NEAR(wait.arm(0.5, -1.0, 2), 0.5, 1e-9);
}

// A recording that starts in the middle of a group: its first key picture is at 2 s, its sound at 0.
TEST(Preroll, SoundFromBeforeTheFirstPictureIsNotPlayed) {
    PcmRing ring;
    ring.reserve(16);
    const int16_t s[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    ring.write(s, 12);
    Preroll wait;
    wait.mute();
    EXPECT_NEAR(wait.arm(0.0, 2.0, 2), 2.0, 1e-9);
    EXPECT_TRUE(wait.skipEarly(ring, 2));
    int16_t first = 0;
    ring.read(&first, 1, 1.0f);
    EXPECT_EQ(first, 9);   // the fifth frame, two seconds in
    EXPECT_TRUE(wait.skipEarly(ring, 2));
    EXPECT_EQ(ring.readable(), (size_t)3);
}

// Its first key picture is at 4 s, behind more than the ring holds: one second had to go, one is in the ring
// and two are still to be read when the picture comes.
TEST(Preroll, EarlySoundThatIsStillToComeIsNotPlayedEither) {
    PcmRing ring;
    ring.reserve(16);
    const int16_t s[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    ring.write(s, 8);
    Preroll wait;
    wait.mute();
    wait.drain();
    wait.pass(ring, 4, 2);
    EXPECT_NEAR(wait.arm(0.0, 4.0, 2), 4.0, 1e-9);
    EXPECT_FALSE(wait.skipEarly(ring, 2));
    EXPECT_EQ(ring.readable(), (size_t)0);
    ring.write(s, 6);
    EXPECT_FALSE(wait.skipEarly(ring, 2));
    ring.write(s, 6);
    EXPECT_TRUE(wait.skipEarly(ring, 2));
    int16_t first = 0;
    ring.read(&first, 1, 1.0f);
    EXPECT_EQ(first, 3);
}

// Sound that begins after the first picture plays from its own start.
TEST(Preroll, SoundThatBeginsAfterThePictureLosesNothing) {
    PcmRing ring;
    ring.reserve(8);
    const int16_t s[] = {1, 2, 3, 4};
    ring.write(s, 4);
    Preroll wait;
    wait.mute();
    EXPECT_NEAR(wait.arm(1.5, 1.0, 2), 1.5, 1e-9);
    EXPECT_TRUE(wait.skipEarly(ring, 2));
    EXPECT_EQ(ring.readable(), (size_t)4);
}

TEST(Preroll, ASeekForgetsWhatWentAndWaitsAgain) {
    PcmRing ring;
    ring.reserve(8);
    const int16_t s[] = {1, 2, 3, 4};
    ring.write(s, 4);
    Preroll wait;
    wait.mute();
    wait.drain();
    wait.pass(ring, 2, 2);
    wait.mute();
    wait.forget();
    wait.pass(ring, 2, 2);
    EXPECT_EQ(ring.readable(), (size_t)2);
    EXPECT_EQ(wait.arm(0.0, 9.0, 2), 9.0);
    wait.forget();   // sought before all of the early sound had come
    EXPECT_TRUE(wait.skipEarly(ring, 2));
    EXPECT_EQ(ring.readable(), (size_t)2);
}

// ---- the gate ----

TEST(CallbackGate, TurnsTheCallbackAwayWhileHeld) {
    CallbackGate gate;
    {
        CallbackGate::Hold hold(gate);
        EXPECT_FALSE(gate.enter());
    }
    EXPECT_TRUE(gate.enter());
    gate.leave();
}

TEST(CallbackGate, AHoldWaitsForTheCallbackInside) {
    CallbackGate gate;
    ASSERT_TRUE(gate.enter());
    std::atomic<bool> held{false};
    std::thread other([&] {
        CallbackGate::Hold hold(gate);
        held = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_FALSE(held.load());
    gate.leave();
    other.join();
    EXPECT_TRUE(held.load());
}

// ---- the menu sounds' voices ----

TEST(SfxVoices, PlaysTheClipOnceToItsLastFrame) {
    const int16_t clip[] = {1, 2, 3, 4};
    SfxVoices voices;
    int16_t out[6] = {};
    EXPECT_FALSE(voices.mix(out, 3, clip, 4));
    voices.start();
    EXPECT_TRUE(voices.active());
    EXPECT_TRUE(voices.mix(out, 3, clip, 4));
    const int16_t want[] = {1, 2, 3, 4, 0, 0};
    for (int i = 0; i < 6; i++) EXPECT_EQ(out[i], want[i]);
    EXPECT_FALSE(voices.active());
}

TEST(SfxVoices, OverlapsAndClips) {
    const int16_t clip[] = {30000, -30000, 100, 200};
    SfxVoices voices;
    voices.start();
    voices.start();
    int16_t out[4] = {};
    EXPECT_TRUE(voices.mix(out, 2, clip, 4));
    EXPECT_EQ(out[0], 32767);
    EXPECT_EQ(out[1], -32768);
    EXPECT_EQ(out[2], 200);
    EXPECT_EQ(out[3], 400);
}

TEST(SfxVoices, APressTooManyIsDropped) {
    const int16_t clip[] = {1, 1};
    SfxVoices voices;
    for (int i = 0; i < SfxVoices::kVoices + 3; i++) voices.start();
    int16_t out[2] = {};
    voices.mix(out, 1, clip, 2);
    EXPECT_EQ(out[0], 8);
}

TEST(SfxVoices, StopAllSilencesThem) {
    const int16_t clip[] = {5, 5};
    SfxVoices voices;
    voices.start();
    voices.stopAll();
    int16_t out[2] = {9, 9};
    EXPECT_FALSE(voices.mix(out, 1, clip, 2));
    EXPECT_EQ(out[0], 0);
}

// ---- WAV ----

TEST(Wav, StereoSixteenBit) {
    std::vector<uint8_t> b = wavHead(1, 2, 44100, 16);
    putData(b, 8, {100, -100, 200, -200});
    WavClip clip;
    ASSERT_TRUE(wavToStereo(b.data(), b.size(), 0.5f, clip));
    EXPECT_EQ(clip.rate, 44100);
    EXPECT_EQ(clip.channels, 2);
    ASSERT_EQ(clip.pcm.size(), (size_t)4);
    EXPECT_EQ(clip.pcm[0], 50);
    EXPECT_EQ(clip.pcm[1], -50);
    EXPECT_EQ(clip.pcm[3], -100);
}

TEST(Wav, MonoGoesToBothSides) {
    std::vector<uint8_t> b = wavHead(1, 1, 22050, 16);
    putData(b, 4, {7, 8});
    WavClip clip;
    ASSERT_TRUE(wavToStereo(b.data(), b.size(), 1.0f, clip));
    ASSERT_EQ(clip.pcm.size(), (size_t)4);
    EXPECT_EQ(clip.pcm[1], 7);
    EXPECT_EQ(clip.pcm[2], 8);
}

TEST(Wav, OfSixChannelsTheFirstTwoAreKept) {
    std::vector<uint8_t> b = wavHead(1, 6, 48000, 16);
    putData(b, 24, {1, 2, 3, 4, 5, 6, 11, 12, 13, 14, 15, 16});
    WavClip clip;
    ASSERT_TRUE(wavToStereo(b.data(), b.size(), 1.0f, clip));
    ASSERT_EQ(clip.pcm.size(), (size_t)4);
    EXPECT_EQ(clip.pcm[1], 2);
    EXPECT_EQ(clip.pcm[2], 11);
    EXPECT_EQ(clip.pcm[3], 12);
}

// A recorder that could not go back to fill the size in leaves 0xFFFFFFFF.
TEST(Wav, ADataSizePastTheEndMeansWhatIsThere) {
    std::vector<uint8_t> b = wavHead(1, 2, 48000, 16);
    putData(b, 0xFFFFFFFFu, {1, 2, 3, 4});
    WavClip clip;
    ASSERT_TRUE(wavToStereo(b.data(), b.size(), 1.0f, clip));
    EXPECT_EQ(clip.pcm.size(), (size_t)4);
}

TEST(Wav, AnOddChunkIsFollowedByAPadByte) {
    std::vector<uint8_t> b = wavHead(1, 2, 48000, 16);
    putTag(b, "LIST");
    put32(b, 3);
    b.insert(b.end(), 4, (uint8_t)'x');
    putData(b, 4, {21, 22});
    WavClip clip;
    ASSERT_TRUE(wavToStereo(b.data(), b.size(), 1.0f, clip));
    ASSERT_EQ(clip.pcm.size(), (size_t)2);
    EXPECT_EQ(clip.pcm[0], 21);
}

TEST(Wav, ExtensibleFloatIsReadAsFloat) {
    std::vector<uint8_t> b;
    putTag(b, "RIFF");
    put32(b, 0);
    putTag(b, "WAVE");
    putTag(b, "fmt ");
    put32(b, 40);
    put16(b, 0xFFFE);
    put16(b, 1);
    put32(b, 48000);
    put32(b, 48000 * 4);
    put16(b, 4);
    put16(b, 32);
    put16(b, 22);   // what follows
    put16(b, 32);
    put32(b, 4);
    put16(b, 3);    // the sub-format: float
    b.insert(b.end(), 14, (uint8_t)0);
    putTag(b, "data");
    put32(b, 4);
    put32(b, 0x3F000000u);   // 0.5
    WavClip clip;
    ASSERT_TRUE(wavToStereo(b.data(), b.size(), 1.0f, clip));
    ASSERT_EQ(clip.pcm.size(), (size_t)2);
    EXPECT_EQ(clip.pcm[0], 16383);
}

TEST(Wav, AnImpossibleFormatIsRefused) {
    WavClip clip;
    const struct { int tag, channels; uint32_t rate; int bits; } bad[] = {
        {1, 0, 48000, 16}, {1, 200, 48000, 16}, {1, 2, 0, 16}, {1, 2, 0xFFFFFFFFu, 16},
        {1, 2, 48000, 0},  {1, 2, 48000, 8},    {3, 2, 48000, 16}, {2, 2, 48000, 16},
    };
    for (const auto& f : bad) {
        std::vector<uint8_t> b = wavHead(f.tag, f.channels, f.rate, f.bits);
        putData(b, 8, {1, 2, 3, 4});
        EXPECT_FALSE(wavToStereo(b.data(), b.size(), 1.0f, clip));
    }
}

TEST(Wav, AFileCutAnywhereIsReadWithinItsBytes) {
    std::vector<uint8_t> b = wavHead(1, 2, 48000, 16);
    putData(b, 8, {1, 2, 3, 4});
    const size_t samplesAt = b.size() - 8;
    for (size_t n = 0; n <= b.size(); n++) {
        const std::vector<uint8_t> cut(b.begin(), b.begin() + (std::ptrdiff_t)n);   // its own block, for ASan
        WavClip clip;
        const size_t frames = n > samplesAt ? (n - samplesAt) / 4 : 0;
        EXPECT_EQ(wavToStereo(cut.data(), cut.size(), 1.0f, clip), frames > 0);
        EXPECT_EQ(clip.pcm.size(), frames * 2);
    }
}
