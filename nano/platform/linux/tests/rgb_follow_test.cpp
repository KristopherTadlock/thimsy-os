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

// Follow Screen on Linux (W40-D12, docs/linux/DECISIONS.md CU-W40-D12): NanoMenuRgbFollow.cpp with the
// Linux seam, over a stand-in for Nano's presented ring, and the shared Follower's clock.
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <cutils/properties.h>

#include "NanoMenuDrm.h"
#include "NanoRgbFollow.h"
#include "compat_test_util.h"
#include "platform/seams/RgbFollow.h"

using compat_test::ScratchDir;

// A stand-in for the GBM back end's buffers (DrmBuffersGbm.cpp): RGBA8888 rows in memory.
struct AHardwareBuffer {
    uint32_t w = 0, h = 0, stridePx = 0;
    std::vector<uint8_t> px;
    bool failLock = false;
    int locks = 0, unlocks = 0;
    uint64_t lastUsage = 0;
};

extern "C" void AHardwareBuffer_describe(const AHardwareBuffer* b, AHardwareBuffer_Desc* d) {
    memset(d, 0, sizeof *d);
    d->width = b->w;
    d->height = b->h;
    d->stride = b->stridePx;
}
extern "C" int AHardwareBuffer_lock(AHardwareBuffer* b, uint64_t usage, int32_t, const ARect*, void** out) {
    b->lastUsage = usage;
    if (b->failLock) return -22;
    ++b->locks;
    *out = b->px.data();
    return 0;
}
extern "C" int AHardwareBuffer_unlock(AHardwareBuffer* b, int32_t* fence) {
    if (fence) *fence = -1;
    ++b->unlocks;
    return 0;
}

// NanoMenuDrm.cpp's ring, which NanoMenuRgbFollow.cpp reads.
namespace android {
bool sDrmActive = false;
AhbRenderTarget sAhbRingPrimary[AHB_RING_DEPTH] = {};
int sRingPresentIdx = 0;
int sRingPrimedCount = 0;
}  // namespace android

namespace {

using android::nanoRgbFollowSample;

class RgbFollowLinux : public ::testing::Test {
  protected:
    ScratchDir dir;
    AHardwareBuffer frames[android::AHB_RING_DEPTH];

    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
        for (int i = 0; i < android::AHB_RING_DEPTH; ++i) {
            fill(i, 0, 0, 0);
            android::sAhbRingPrimary[i] = {};
            android::sAhbRingPrimary[i].ahb = &frames[i];
        }
        android::sDrmActive = true;
        android::sRingPrimedCount = 2;
        android::sRingPresentIdx = 3;   // slot 2 is on the screen
        // A device with RGB LEDs, as thimsy-prop boot writes for device.json's leds block (written
        // once: a ro. key).
        if (*leds()) {
            ASSERT_EQ(property_set("ro.thimsy.device.leds", leds()), 0);
        }
        // The sampler's clock is the real one: 60 samples a second, and sample() waits one period,
        // so each call samples whatever the test before did.
        ASSERT_EQ(property_set("persist.gammaos.rgb.fps", "60"), 0);
    }
    static void sample() {
        usleep(20 * 1000);
        nanoRgbFollowSample();
    }
    void TearDown() override { android::sDrmActive = false; }
    virtual const char* leds() const { return "1"; }

    // Fills slot i with one colour (a 16 x 8 frame with padded rows).
    void fill(int i, uint8_t r, uint8_t g, uint8_t b) {
        AHardwareBuffer& f = frames[i];
        f.w = 16;
        f.h = 8;
        f.stridePx = 20;
        f.px.assign(f.stridePx * 4 * f.h, 0);
        for (uint32_t y = 0; y < f.h; ++y)
            for (uint32_t x = 0; x < f.w; ++x) {
                uint8_t* p = &f.px[(y * f.stridePx + x) * 4];
                p[0] = r; p[1] = g; p[2] = b; p[3] = 255;
            }
    }
    static std::string key(const char* k) {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get(k, v, "");
        return v;
    }
    static std::string follow() { return key(nanoseam::rgbfollow::kFollowKey); }
};

// Devices with no LEDs: the flag unset (no leds block in device.json), and written as off.
class RgbFollowNoLeds : public RgbFollowLinux {
  protected:
    const char* leds() const override { return ""; }
    // Nothing is sampled: not with the keys unset, and not with them set as the rows write them (a
    // settings file carried over from a device that has LEDs).
    void expectNothingSampled() {
        fill(2, 255, 0, 0);
        EXPECT_FALSE(nanoseam::rgbfollow::gateDefaults().leds);
        sample();
        property_set("persist.gammaos.rgb.enable", "1");
        property_set("persist.gammaos.rgb.effect", "follow");
        property_set("sys.thimsy.power.state", "awake");
        sample();
        EXPECT_EQ(follow(), "");
        EXPECT_EQ(frames[2].locks, 0) << "no frame was read";
        // Over a game the overlay asks the hook for nothing (the same gate).
        EXPECT_FALSE(nanorgbfollow::readGameRequest(nanoseam::rgbfollow::gateDefaults(), true).on);
    }
};
class RgbFollowLedsOff : public RgbFollowNoLeds {
  protected:
    const char* leds() const override { return "0"; }
};

}  // namespace

// Nothing set on a device with LEDs: the LEDs on and Follow Screen (OQ-RGBFOLLOW), so the home's
// colour goes to the session, dimmed with the screen (Scale with Brightness unset is on, as its row
// and the session's LedEffects read it; the screen's level unset is 128).
TEST_F(RgbFollowLinux, OnByDefaultAndSendsTheScreensColour) {
    fill(2, 255, 0, 0);
    sample();
    EXPECT_EQ(follow(), "#A40000");
    EXPECT_EQ(frames[2].locks, 1);
    EXPECT_EQ(frames[2].unlocks, 1);
    EXPECT_EQ(frames[2].lastUsage, (uint64_t)AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN);
    EXPECT_EQ(frames[1].locks, 0) << "the slot on the screen, not the one before";
    EXPECT_EQ(key("persist.gammaos.primary.rgb_hex"), "") << "Android's key is not Linux's";
    // Off: the screen's colour in full.
    property_set("persist.gammaos.rgb.scale_with_brightness", "0");
    sample();
    EXPECT_EQ(follow(), "#FF0000");
}

TEST_F(RgbFollowLinux, TheGateLeavesTheKeyAlone) {
    fill(2, 0, 0, 255);
    const char* closed[][2] = {
        {"persist.gammaos.rgb.enable", "0"},
        {"persist.gammargb.control", "off"},
        {"persist.gammaos.rgb.effect", "none"},
        {"persist.gammaos.rgb.effect", "3"},
        {"sys.thimsy.power.state", "sleeping"},
    };
    for (auto& kv : closed) {
        ASSERT_EQ(property_set(kv[0], kv[1]), 0);
        sample();
        EXPECT_EQ(follow(), "") << kv[0] << "=" << kv[1];
        ASSERT_EQ(property_set(kv[0], ""), 0);
    }
    EXPECT_EQ(frames[2].locks, 0);
    // Set as the rows write them, it samples.
    property_set("persist.gammaos.rgb.enable", "1");
    property_set("persist.gammaos.rgb.effect", "follow");
    property_set("sys.thimsy.power.state", "awake");
    property_set("persist.gammaos.rgb.scale_with_brightness", "0");
    sample();
    EXPECT_EQ(follow(), "#0000FF");
}

// A device with no LEDs samples nothing (it did: the keys unset read as on and Follow Screen on
// every device, and the home's frames and the game's were read for a colour nothing shows).
TEST_F(RgbFollowNoLeds, SamplesNothing) { expectNothingSampled(); }
TEST_F(RgbFollowLedsOff, SamplesNothing) { expectNothingSampled(); }

// With LEDs the overlay's request over a game is on with nothing set, as at the home.
TEST_F(RgbFollowLinux, TheGameRequestIsOnByDefaultWithLeds) {
    EXPECT_TRUE(nanorgbfollow::readGameRequest(nanoseam::rgbfollow::gateDefaults(), true).on);
}

TEST_F(RgbFollowLinux, NoFrameNoColour) {
    android::sRingPrimedCount = 1;
    sample();
    android::sRingPrimedCount = 2;
    android::sDrmActive = false;
    sample();
    android::sDrmActive = true;
    frames[2].failLock = true;
    sample();
    EXPECT_EQ(follow(), "");
    EXPECT_EQ(frames[2].unlocks, 0);
}

// Scale with Brightness reads Nano's own level on Linux (Android: the framework's).
TEST_F(RgbFollowLinux, ScaleWithBrightnessReadsNanosLevel) {
    fill(2, 0, 255, 0);
    property_set("persist.gammaos.rgb.scale_with_brightness", "1");
    property_set("persist.gammaos.nano.brightness", "2");   // at or under the override threshold
    sample();
    EXPECT_EQ(follow(), "#010101");
    EXPECT_FLOAT_EQ(nanoseam::rgbfollow::screenLevel(), 2.0f / 255.0f);
    property_set("persist.gammaos.nano.brightness", "");
    EXPECT_FLOAT_EQ(nanoseam::rgbfollow::screenLevel(), 128.0f / 255.0f);
}

TEST_F(RgbFollowLinux, TheSeam) {
    EXPECT_FALSE(nanoseam::rgbfollow::rampHere()) << "the session's Leds module ramps";
    EXPECT_TRUE(nanoseam::rgbfollow::gateDefaults().enable);
    EXPECT_STREQ(nanoseam::rgbfollow::gateDefaults().effect, "follow");
    EXPECT_TRUE(nanoseam::rgbfollow::gateDefaults().leds);
    EXPECT_TRUE(nanoseam::rgbfollow::screenOn());
}

// ---- The shared Follower's clock (NanoRgbFollow.h) -------------------------------------------------

namespace {

struct Feed {
    int r = 0, g = 0, b = 0;
    bool ok = true;
    int samples = 0;
    std::vector<std::string> sent;
    void tick(nanorgbfollow::Follower& f, double t, const nanorgbfollow::Rates& rates, bool ramp) {
        f.tick(t, rates, ramp,
               [this](int& R, int& G, int& B) {
                   ++samples;
                   R = r; G = g; B = b;
                   return ok;
               },
               [this](const std::string& hex) { sent.push_back(hex); });
    }
};

nanorgbfollow::Rates rates(int fps, bool fade, int fadeHz) {
    nanorgbfollow::Rates r;
    r.fps = fps;
    r.fade = fade;
    r.fadeHz = fadeHz;
    return r;
}

}  // namespace

// Linux: each new colour once, at Sampling FPS, with no ramp (the session ramps).
TEST(RgbFollower, ReaderRampsSendsEachSampleOnce) {
    nanorgbfollow::Follower f;
    Feed in;
    const auto r = rates(5, true, 20);   // a sample every 200 ms
    in.r = 255;
    in.tick(f, 1000, r, false);
    in.tick(f, 1100, r, false);   // too soon: no sample
    EXPECT_EQ(in.samples, 1);
    in.tick(f, 1200, r, false);   // the same colour: nothing sent
    in.g = 255;
    in.tick(f, 1400, r, false);
    in.ok = false;
    in.tick(f, 1600, r, false);   // a blank frame holds the colour
    EXPECT_EQ(in.samples, 4);
    EXPECT_EQ(in.sent, (std::vector<std::string>{"#FF0000", "#FFFF00"}));
}

// Android: the sampler ramps over one sample period, as nano-144's NanoMenuRgbFollow.cpp did.
TEST(RgbFollower, SamplerRampsOverOneSamplePeriod) {
    nanorgbfollow::Follower f;
    Feed in;
    const auto r = rates(5, true, 20);   // 4 steps a period
    in.tick(f, 1000, r, true);            // the first sample: straight to black
    in.r = 200;
    in.tick(f, 1200, r, true);            // new target: the ramp starts, its first step now
    for (double t = 1250; t <= 1400; t += 50) in.tick(f, t, r, true);
    EXPECT_EQ(in.sent, (std::vector<std::string>{"#000000", "#320000", "#640000", "#960000", "#C80000"}));
    // Fade off: straight to each colour, as on Android.
    in.r = 10;
    in.tick(f, 1600, rates(5, false, 20), true);
    EXPECT_EQ(in.sent.back(), "#0A0000");
}

TEST(RgbFollower, ResetSendsTheNextSampleAtOnce) {
    nanorgbfollow::Follower f;
    Feed in;
    const auto r = rates(5, true, 20);
    in.b = 9;
    in.tick(f, 1000, r, false);
    f.reset();
    in.tick(f, 1200, r, false);   // the same colour, sent again after the gate opened
    EXPECT_EQ(in.sent, (std::vector<std::string>{"#000009", "#000009"}));
}

// The keys' ranges, as nano-144 clamps them.
TEST_F(RgbFollowLinux, RatesAndSampleCount) {
    property_set("persist.gammaos.rgb.fps", "");
    auto r = nanorgbfollow::readRates();
    EXPECT_EQ(r.fps, 6);
    EXPECT_TRUE(r.fade);
    EXPECT_EQ(r.fadeHz, nanorgbfollow::kFadeCapHz);
    property_set("persist.gammaos.rgb.fps", "500");
    property_set("persist.gammaos.rgb.fade.fps", "5");
    property_set("persist.gammaos.rgb.fade.enable", "0");
    r = nanorgbfollow::readRates();
    EXPECT_EQ(r.fps, 60);
    EXPECT_EQ(r.fadeHz, 5);
    EXPECT_FALSE(r.fade);
    EXPECT_EQ(nanorgbfollow::sampleCount(), 64);
    property_set("persist.gammaos.rgb.sample_size_px", "2");
    EXPECT_EQ(nanorgbfollow::sampleCount(), 8);
}
