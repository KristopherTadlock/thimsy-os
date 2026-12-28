// AudioFlinger's EQ (ThimsyEq.h and ThimsyEqDsp.h, from the Thimsy patch), built on the host by
// tests/unit/test_audioflinger_eq.py against tests/fixtures/nano_gtest and the stand-ins in include/.
// What the bands and limiters do to a sound is thimsy-eq's eq_test: the file is the same.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "ThimsyEq.h"

namespace {

constexpr uint32_t kRate = 48000;
constexpr size_t kFloatFrame = 2 * sizeof(float);

void prop(const std::string& key, const std::string& value) { fakeProps()[key] = value; }

// The EQ on, on the speaker, and nothing set in it.
void freshEq() {
    fakeProps().clear();
    fakeNow() = 5000000000;
    prop("persist.sys.gammaeq.enable", "1");
    prop("sys.gammaeq.route.spk", "1");
}

bool play(thimsy::MixerEq& eq, std::vector<float>& x, uint32_t rate = kRate) {
    return eq.process(x.data(), x.size() * sizeof(float), AUDIO_FORMAT_PCM_FLOAT, kFloatFrame, rate);
}

std::vector<float> level(float v, size_t frames) { return std::vector<float>(2 * frames, v); }

// 200 Hz in the left channel and 1 kHz in the right one, in steps every format has.
std::vector<float> tones(float loud, size_t frames) {
    std::vector<float> x(2 * frames);
    for (size_t i = 0; i < frames; i++) {
        const double t = 2.0 * 3.14159265358979 * static_cast<double>(i) / kRate;
        x[2 * i] = static_cast<float>(std::nearbyint(loud * std::sin(200.0 * t) * 32768.0) / 32768.0);
        x[2 * i + 1] = static_cast<float>(std::nearbyint(loud * std::sin(1000.0 * t) * 32768.0) / 32768.0);
    }
    return x;
}

float loudest(const std::vector<float>& x) {
    float top = 0.f;
    for (const float v : x) top = std::max(top, std::fabs(v));
    return top;
}

}  // namespace

TEST(ThimsyEq, OffUntilThePlayerTurnsItOn) {
    freshEq();
    fakeProps().erase("persist.sys.gammaeq.enable");
    prop("persist.sys.gammaeq.preamp_db", "-12");
    thimsy::MixerEq eq;
    std::vector<float> x = level(0.5f, 480);
    fakePropReads() = 0;
    EXPECT_FALSE(play(eq, x));
    EXPECT_EQ(fakePropReads(), 1);   // as before the five bands: one property for each buffer
    EXPECT_TRUE(x == level(0.5f, 480));
}

TEST(ThimsyEq, OnWithNothingSetLeavesTheSamples) {
    freshEq();
    thimsy::MixerEq eq;
    std::vector<float> x = tones(0.9f, 480);
    EXPECT_FALSE(play(eq, x));
    EXPECT_TRUE(x == tones(0.9f, 480));
}

TEST(ThimsyEq, OnlyTheSpeakerUnlessAskedForMore) {
    freshEq();
    prop("persist.sys.gammaeq.preamp_db", "-12");
    prop("sys.gammaeq.route.spk", "0");
    {
        thimsy::MixerEq eq;
        std::vector<float> x = level(0.5f, 480);
        EXPECT_FALSE(play(eq, x));
    }
    prop("persist.sys.gammaeq.spk_only", "0");
    {
        thimsy::MixerEq eq;
        std::vector<float> x = level(0.5f, 480);
        EXPECT_TRUE(play(eq, x));
    }
    prop("persist.sys.gammaeq.spk_only", "1");
    prop("persist.sys.gammaeq.force", "1");
    {
        thimsy::MixerEq eq;
        std::vector<float> x = level(0.5f, 480);
        EXPECT_TRUE(play(eq, x));
    }
}

TEST(ThimsyEq, EveryFormatSoundsTheSame) {
    // The limiter holds at a level: a format read at the wrong scale (8.24 was, by 16) never reaches it.
    freshEq();
    prop("persist.sys.spk.lbp", "1");
    prop("persist.sys.spk.lbp.thr", "0.2");
    prop("persist.sys.spk.eq.mid", "6");
    const std::vector<float> in = tones(0.5f, 4800);
    std::vector<float> want = in;
    {
        thimsy::MixerEq eq;
        ASSERT_TRUE(play(eq, want));
    }
    EXPECT_LT(loudest(want), 0.99f);   // else the last limiter would hide a difference
    float moved = 0.f;
    for (size_t i = 0; i < in.size(); i++) moved = std::max(moved, std::fabs(want[i] - in[i]));
    EXPECT_GT(moved, 0.1f);

    const auto near = [&want](const std::vector<float>& got, const char* format) {
        float off = 0.f;
        for (size_t i = 0; i < want.size(); i++) off = std::max(off, std::fabs(got[i] - want[i]));
        EXPECT_LE(off, 1.f / 32768.f) << format;
    };
    std::vector<float> got(in.size());
    {
        std::vector<int16_t> x(in.size());
        memcpy_to_i16_from_float(x.data(), in.data(), in.size());
        thimsy::MixerEq eq;
        EXPECT_TRUE(eq.process(x.data(), 2 * x.size(), AUDIO_FORMAT_PCM_16_BIT, 4, kRate));
        memcpy_to_float_from_i16(got.data(), x.data(), x.size());
        near(got, "16 bit");
    }
    {
        std::vector<uint8_t> x(3 * in.size());
        memcpy_to_p24_from_float(x.data(), in.data(), in.size());
        thimsy::MixerEq eq;
        EXPECT_TRUE(eq.process(x.data(), x.size(), AUDIO_FORMAT_PCM_24_BIT_PACKED, 6, kRate));
        memcpy_to_float_from_p24(got.data(), x.data(), in.size());
        near(got, "24 bit, packed");
    }
    {
        std::vector<int32_t> x(in.size());
        memcpy_to_i32_from_float(x.data(), in.data(), in.size());
        thimsy::MixerEq eq;
        EXPECT_TRUE(eq.process(x.data(), 4 * x.size(), AUDIO_FORMAT_PCM_32_BIT, 8, kRate));
        memcpy_to_float_from_i32(got.data(), x.data(), x.size());
        near(got, "32 bit");
    }
    {
        std::vector<int32_t> x(in.size());
        for (size_t i = 0; i < in.size(); i++) x[i] = static_cast<int32_t>(in[i] * 8388608.f);
        thimsy::MixerEq eq;
        EXPECT_TRUE(eq.process(x.data(), 4 * x.size(), AUDIO_FORMAT_PCM_8_24_BIT, 8, kRate));
        for (size_t i = 0; i < in.size(); i++) got[i] = static_cast<float>(x[i]) / 8388608.f;
        near(got, "8.24 bit");
    }
}

TEST(ThimsyEq, EightTwentyFourBitStaysWithinFullScale) {
    freshEq();
    prop("persist.sys.gammaeq.preamp_db", "6");
    const std::vector<float> in = tones(0.9f, 4800);
    std::vector<int32_t> x(in.size());
    for (size_t i = 0; i < in.size(); i++) x[i] = static_cast<int32_t>(in[i] * 8388608.f);
    thimsy::MixerEq eq;
    EXPECT_TRUE(eq.process(x.data(), 4 * x.size(), AUDIO_FORMAT_PCM_8_24_BIT, 8, kRate));
    EXPECT_LE(*std::max_element(x.begin(), x.end()), 8388607);
    EXPECT_GE(*std::min_element(x.begin(), x.end()), -8388608);
    EXPECT_GT(*std::max_element(x.begin(), x.end()), 8000000);
}

TEST(ThimsyEq, OtherSoundsStayAsTheyAre) {
    freshEq();
    prop("persist.sys.gammaeq.preamp_db", "-12");
    const std::vector<int16_t> in(960, 1234);
    const struct {
        audio_format_t format;
        size_t frameSize;
    } kOthers[] = {
            {AUDIO_FORMAT_PCM_16_BIT, 2},    // mono
            {AUDIO_FORMAT_PCM_16_BIT, 6},    // stereo and a vibration channel
            {AUDIO_FORMAT_PCM_16_BIT, 12},   // 5.1
            {AUDIO_FORMAT_PCM_8_BIT, 2},
            {AUDIO_FORMAT_AAC, 1},
    };
    for (const auto& o : kOthers) {
        std::vector<int16_t> x = in;
        thimsy::MixerEq eq;
        EXPECT_FALSE(eq.process(x.data(), 2 * x.size(), o.format, o.frameSize, kRate));
        EXPECT_TRUE(x == in);
    }
}

TEST(ThimsyEq, AThreadThatStartsWithTheEqOnHasItFromTheFirstSample) {
    freshEq();
    prop("persist.sys.gammaeq.preamp_db", "-20");
    thimsy::MixerEq eq;
    std::vector<float> x = level(0.5f, 480);
    EXPECT_TRUE(play(eq, x));
    EXPECT_NEAR(x[0], 0.05f, 1e-4f);
    // Another rate starts the filters afresh, with no fade either.
    x = level(0.5f, 480);
    EXPECT_TRUE(play(eq, x, 44100));
    EXPECT_NEAR(x[0], 0.05f, 1e-4f);
}

TEST(ThimsyEq, TheSwitchFadesInAndOut) {
    freshEq();
    prop("persist.sys.gammaeq.enable", "0");
    prop("persist.sys.gammaeq.preamp_db", "-20");
    thimsy::MixerEq eq;
    std::vector<float> x = level(0.5f, 480);
    EXPECT_FALSE(play(eq, x));

    // On: no step larger than a 20 ms fade's, and -20 dB at its end.
    prop("persist.sys.gammaeq.enable", "1");
    float last = 0.5f, step = 0.f;
    for (int buffer = 0; buffer < 4; buffer++) {
        x = level(0.5f, 480);
        EXPECT_TRUE(play(eq, x));
        for (size_t i = 0; i < x.size(); i += 2) {
            step = std::max(step, std::fabs(x[i] - last));
            last = x[i];
        }
    }
    EXPECT_LT(step, 0.001f);
    EXPECT_NEAR(last, 0.05f, 1e-4f);

    // Headphones plugged in: the same way back, and then the samples are not touched any more.
    prop("sys.gammaeq.route.spk", "0");
    step = 0.f;
    for (int buffer = 0; buffer < 4; buffer++) {
        x = level(0.5f, 480);
        play(eq, x);
        for (size_t i = 0; i < x.size(); i += 2) {
            step = std::max(step, std::fabs(x[i] - last));
            last = x[i];
        }
    }
    EXPECT_LT(step, 0.001f);
    EXPECT_EQ(last, 0.5f);
    x = level(0.5f, 480);
    EXPECT_FALSE(play(eq, x));
}

TEST(ThimsyEq, ASettingIsHeardWhenTheCounterMovesOrASecondLater) {
    freshEq();
    prop("persist.sys.spk.peq.seq", "7");
    thimsy::MixerEq eq;
    std::vector<float> x = level(0.5f, 480);
    EXPECT_FALSE(play(eq, x));
    // Nano's menu: the key, then the counter.
    prop("persist.sys.gammaeq.preamp_db", "-12");
    prop("persist.sys.spk.peq.seq", "8");
    EXPECT_TRUE(play(eq, x));

    // adb: the key alone.
    freshEq();
    thimsy::MixerEq other;
    x = level(0.5f, 480);
    EXPECT_FALSE(play(other, x));
    prop("persist.sys.gammaeq.preamp_db", "-12");
    fakeNow() += 900000000;
    EXPECT_FALSE(play(other, x));
    fakeNow() += 100000000;
    EXPECT_TRUE(play(other, x));
}

TEST(ThimsyEq, ABufferBetweenTwoLoadsReadsFiveProperties) {
    // The older chain read eight for each buffer. The settings themselves come once a second.
    freshEq();
    prop("persist.sys.gammaeq.preamp_db", "-12");
    thimsy::MixerEq eq;
    std::vector<float> x = level(0.5f, 480);
    EXPECT_TRUE(play(eq, x));
    fakeNow() += 10000000;
    fakePropReads() = 0;
    EXPECT_TRUE(play(eq, x));
    EXPECT_EQ(fakePropReads(), 5);
}

TEST(ThimsyEq, WhatTheSinkDidNotTakeIsNotProcessedTwice) {
    freshEq();
    prop("persist.sys.gammaeq.preamp_db", "-20");
    thimsy::MixerEq eq;
    const size_t bytes = 480 * kFloatFrame;
    std::vector<float> x = level(0.5f, 480);
    EXPECT_TRUE(play(eq, x));
    // The sink takes 100 frames, then none, then the rest.
    eq.wrote(bytes, 100 * kFloatFrame);
    const size_t rest = bytes - 100 * kFloatFrame;
    EXPECT_FALSE(eq.process(&x[200], rest, AUDIO_FORMAT_PCM_FLOAT, kFloatFrame, kRate));
    eq.wrote(rest, 0);
    EXPECT_FALSE(eq.process(&x[200], rest, AUDIO_FORMAT_PCM_FLOAT, kFloatFrame, kRate));
    eq.wrote(rest, static_cast<ssize_t>(rest));
    EXPECT_NEAR(x[958], 0.05f, 1e-4f);
    // The next buffer is a new one, also when it is as long as that rest was, and after an error.
    x = level(0.5f, 380);
    EXPECT_TRUE(play(eq, x));
    EXPECT_NEAR(x[0], 0.05f, 1e-4f);
    eq.wrote(rest, -1);
    x = level(0.5f, 380);
    EXPECT_TRUE(play(eq, x));
}

TEST(ThimsyEq, EachThreadHasItsOwnFilters) {
    // The older filters were one set for all of them: two outputs at once heard each other's bass.
    const thimsy::MixerEq* const here = &thimsy::eqOfThisThread();
    EXPECT_TRUE(here == &thimsy::eqOfThisThread());
    bool own = false;
    std::thread other([&own, here] { own = &thimsy::eqOfThisThread() != here; });
    other.join();
    EXPECT_TRUE(own);
}
