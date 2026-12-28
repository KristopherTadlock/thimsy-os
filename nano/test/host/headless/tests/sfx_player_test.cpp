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

// NanoSfxPlayer (NanoAudio.cpp) takes a new clip while the old one still plays: a theme that brings
// its own navigation sounds is chosen with a sound under way (CU-NANO-HEAP). The output's thread reads
// the samples without a lock, so under AddressSanitizer a clip replaced under it is a use after free.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "NanoAc3.h"
#include "NanoAudio.h"
#include "NanoHls.h"
#include "NanoIcyDemux.h"
#include "NanoPlatform.h"
#include "NanoTsDescramble.h"
#include "platform/host/FakeAudio.h"

// The music player's sources, which NanoAudio.cpp names and no sound effect reaches.
namespace android {
NanoAc3::~NanoAc3() {}
bool NanoAc3::init() { return false; }
int NanoAc3::decode(const uint8_t*, int, std::vector<int16_t>&, int&) { return 0; }
NanoHls::NanoHls(const std::string&, bool, bool) {}
NanoHls::~NanoHls() {}
bool NanoHls::start() { return false; }
NanoIcyDemux::Codec NanoIcyDemux::probe(const std::string&, const std::function<bool()>&, std::string*) { return kUnknown; }
NanoIcyDemux::NanoIcyDemux(const std::string&, NanoAudioPlayer*, Codec) {}
NanoIcyDemux::~NanoIcyDemux() {}
bool NanoIcyDemux::start() { return false; }
void NanoIcyDemux::requestStop() {}
bool tsNeedsDescramble(int, nanots::MarkedProgram&, bool) { return false; }
AMediaDataSource* tsMakeDataSource(int, off64_t, const nanots::MarkedProgram&, void**, bool) { return nullptr; }
void tsFreeDataSource(AMediaDataSource*, void*) {}
}  // namespace android

namespace {

// FakeAudio, unpaced, that keeps the rate each stream was opened at and counts the fills begun. One
// fill is a whole clip long, so that a load made during it ends before it does.
constexpr int kFrames = 600000;
struct RateAudio : nanoplat::Audio {
    nanohost::FakeAudio fake{kFrames, false};
    std::atomic<int> rate{0}, fills{0};
    std::unique_ptr<nanoplat::AudioStream> open(const nanoplat::AudioFormat& f, Fill fill,
                                                OnDisconnect gone) override {
        rate = f.rate;
        return fake.open(f, [this, fill = std::move(fill)](int16_t* out, int n) { fills++; return fill(out, n); },
                         std::move(gone));
    }
};
RateAudio* gAudio = nullptr;

void put(FILE* f, uint32_t v, int bytes) {
    for (int i = 0; i < bytes; i++) fputc((int)(v >> (8 * i)) & 0xff, f);
}

// A 16-bit stereo WAV of that many frames.
std::string wav(const char* name, int rate, int frames) {
    const char* tmp = getenv("TMPDIR");
    const std::string path = std::string(tmp ? tmp : "/tmp") + "/" + name;
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return path;
    const uint32_t data = (uint32_t)frames * 4;
    fputs("RIFF", f); put(f, 36 + data, 4); fputs("WAVEfmt ", f);
    put(f, 16, 4); put(f, 1, 2); put(f, 2, 2); put(f, (uint32_t)rate, 4); put(f, (uint32_t)rate * 4, 4);
    put(f, 4, 2); put(f, 16, 2); fputs("data", f); put(f, data, 4);
    for (int i = 0; i < frames * 2; i++) put(f, 1000, 2);
    fclose(f);
    return path;
}

template <typename P>
bool eventually(P pred) {
    for (int i = 0; i < 3000; i++) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return pred();
}

class SfxPlayer : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        auto p = std::make_unique<nanoplat::Platform>();
        auto a = std::make_unique<RateAudio>();
        gAudio = a.get();
        p->audio = std::move(a);
        nanoplat::install(std::move(p));
    }
};

}  // namespace

TEST_F(SfxPlayer, TakesANewClipWhileTheOldOnePlays) {
    android::NanoSfxPlayer player;
    ASSERT_TRUE(player.load(wav("sfx_0.wav", 48000, kFrames), 0.8f));
    for (int i = 1; i <= 3; i++) {
        // Longer each time, so that the samples are never kept where they were.
        const std::string next = wav("sfx_next.wav", 48000, kFrames * (i + 2) / 2);
        const int before = gAudio->fills;
        for (int v = 0; v < 8; v++) player.trigger();   // every voice: the fill takes longer than the load
        ASSERT_TRUE(eventually([&] { return gAudio->fills > before; }));
        ASSERT_TRUE(player.load(next, 0.8f));
    }
    player.release();
    EXPECT_EQ(gAudio->fake.streamsLive(), 0);
}

TEST_F(SfxPlayer, PlaysTheNewClipAtItsOwnRate) {
    const std::string a = wav("sfx_48.wav", 48000, 2000), b = wav("sfx_22.wav", 22050, 2000);
    android::NanoSfxPlayer player;
    ASSERT_TRUE(player.load(a, 0.8f));
    player.trigger();
    ASSERT_TRUE(eventually([&] { return gAudio->rate == 48000; }));
    ASSERT_TRUE(player.load(b, 0.8f));
    player.trigger();
    EXPECT_TRUE(eventually([&] { return gAudio->rate == 22050; }));   // it kept the old clip's stream
    player.release();
}
