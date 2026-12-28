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

// The plugin itself, loaded by alsa-lib (make check, when alsa-lib's headers are there). The slave
// is a file PCM over the null PCM, so the test reads what reached the "card". ALSA_CONFIG_PATH
// points alsa-lib at a configuration the test writes, which loads the plugin built beside it
// (THIMSY_EQ_PLUGIN) through pcm_type; the store is a scratch one (THIMSY_PERSIST_FILE,
// THIMSY_RUN_DIR), written as Nano and the session write it.
//
//   - with the EQ off (no keys) every frame reaches the card unchanged;
//   - with Enable EQ and a stage on, the card gets the chain's output (EqChain on the same keys);
//   - headphones in with Speaker Only on: unchanged; with force: the chain again;
//   - a stream on another card than the built-in one: unchanged unless Speaker Only is off;
//   - Enable EQ turned on while a stream plays: a later period is processed (the store watch), after the
//     20 ms fade.
//   - the session moves a playing stream to the TV or to Bluetooth headphones and back, or a plug goes
//     into the jack and out: Speaker Only follows it in the same stream.

#include <alsa/asoundlib.h>

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "EqChain.h"
#include "EqProps.h"
#include "gtest/gtest.h"
#include "thimsy/config.h"

using namespace thimsyeq;

namespace {

constexpr unsigned kRate = 48000;
constexpr size_t kFrames = 4800;   // 100 ms
constexpr size_t kFade = 960;      // a change fades in over 20 ms

void removeTree(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        if (DIR* d = opendir(path.c_str())) {
            while (struct dirent* e = readdir(d)) {
                if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
                removeTree(path + "/" + e->d_name);
            }
            closedir(d);
        }
        rmdir(path.c_str());
    } else {
        unlink(path.c_str());
    }
}

std::vector<int16_t> testSignal(size_t frames, int seed) {
    std::vector<int16_t> s(frames * 2);
    unsigned state = static_cast<unsigned>(seed);
    for (size_t i = 0; i < frames; i++) {
        state = state * 1103515245u + 12345u;
        const int noise = static_cast<int>((state >> 16) % 2001) - 1000;
        const int tri = static_cast<int>(i % 120) * 300 - 18000;
        s[2 * i] = static_cast<int16_t>(tri + noise);
        s[2 * i + 1] = static_cast<int16_t>(-tri / 2 + noise);
    }
    return s;
}

std::vector<int16_t> processed(const std::map<std::string, std::string>& kv, const std::vector<int16_t>& in) {
    Snapshot s;
    for (const auto& p : kv) s.values.emplace(p.first, p.second);
    EqChain chain;
    chain.start(&s, kRate);
    std::vector<int16_t> out = in;
    chain.process(out.data(), out.size() / 2);
    return out;
}

// Whether frames kFade to kFrames of `want` are what the card got from `from` on.
bool sameAfterTheFade(const std::vector<int16_t>& card, size_t from, const std::vector<int16_t>& want) {
    if (card.size() < 2 * (from + kFrames) || want.size() != 2 * kFrames) return false;
    return std::equal(want.begin() + static_cast<long>(2 * kFade), want.end(),
                      card.begin() + static_cast<long>(2 * (from + kFade)));
}

class ExtplugTest : public ::testing::Test {
 protected:
    void SetUp() override {
        const char* plugin = getenv("THIMSY_EQ_PLUGIN");
        if (plugin == nullptr || !*plugin) {
            plugin_.clear();
            return;
        }
        plugin_ = plugin;
        const char* t = getenv("TMPDIR");
        std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-eq-extplug-XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        ASSERT_TRUE(mkdtemp(buf.data()) != nullptr);
        dir_ = buf.data();
        roots_.persistFile = dir_ + "/config/thimsy/persist.props";
        roots_.runDir = dir_ + "/run/props";
        setenv("THIMSY_PERSIST_FILE", roots_.persistFile.c_str(), 1);
        setenv("THIMSY_RUN_DIR", roots_.runDir.c_str(), 1);
        unsetenv("THIMSY_AUDIO_ROUTE");
        store_ = thimsy::ConfigStore::open(roots_);
        ASSERT_TRUE(store_ != nullptr);
        const std::string conf =
            "pcm_type.thimsyeq { lib \"" + plugin_ + "\" }\n"
            "pcm.thimsy_test_null { type null }\n"
            "pcm.thimsy_test_card { type file slave.pcm \"thimsy_test_null\" file \"" + dir_ + "/card.raw\" format \"raw\" }\n"
            "pcm.eq_builtin { type thimsyeq card 1 builtin_card 1 slave.pcm \"thimsy_test_card\" }\n"
            "pcm.eq_other { type thimsyeq card 0 builtin_card 1 slave.pcm \"thimsy_test_card\" }\n";
        FILE* f = fopen((dir_ + "/asound.conf").c_str(), "w");
        ASSERT_TRUE(f != nullptr);
        fputs(conf.c_str(), f);
        fclose(f);
        setenv("ALSA_CONFIG_PATH", (dir_ + "/asound.conf").c_str(), 1);
        snd_config_update_free_global();
    }
    void TearDown() override {
        store_.reset();
        if (!dir_.empty()) removeTree(dir_);
        snd_config_update_free_global();
    }

    bool skipped() const { return plugin_.empty(); }

    void set(const char* key, const char* value) { ASSERT_TRUE(store_->set(key, value)) << key; }

    snd_pcm_t* open(const char* name) {
        unlink((dir_ + "/card.raw").c_str());
        snd_pcm_t* pcm = nullptr;
        int err = snd_pcm_open(&pcm, name, SND_PCM_STREAM_PLAYBACK, 0);
        if (err < 0) {
            ADD_FAILURE() << name << ": " << snd_strerror(err);
            return nullptr;
        }
        err = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, kRate, 0, 100000);
        if (err < 0) {
            ADD_FAILURE() << name << ": set_params: " << snd_strerror(err);
            snd_pcm_close(pcm);
            return nullptr;
        }
        return pcm;
    }

    static bool write(snd_pcm_t* pcm, const std::vector<int16_t>& s) {
        const int16_t* p = s.data();
        snd_pcm_sframes_t left = static_cast<snd_pcm_sframes_t>(s.size() / 2);
        while (left > 0) {
            snd_pcm_sframes_t n = snd_pcm_writei(pcm, p, static_cast<snd_pcm_uframes_t>(left));
            if (n < 0) n = snd_pcm_recover(pcm, static_cast<int>(n), 1);
            if (n < 0) return false;
            p += n * 2;
            left -= n;
        }
        return true;
    }

    std::vector<int16_t> card() const {
        std::vector<int16_t> out;
        FILE* f = fopen((dir_ + "/card.raw").c_str(), "rb");
        if (f == nullptr) return out;
        int16_t s;
        while (fread(&s, sizeof(s), 1, f) == 1) out.push_back(s);
        fclose(f);
        return out;
    }

    // Plays `in` through `name` and returns what reached the card.
    std::vector<int16_t> play(const char* name, const std::vector<int16_t>& in) {
        snd_pcm_t* pcm = open(name);
        if (pcm == nullptr) return {};
        EXPECT_TRUE(write(pcm, in));
        snd_pcm_drain(pcm);
        snd_pcm_close(pcm);
        return card();
    }

    std::string plugin_;
    std::string dir_;
    thimsy::ConfigStore::Roots roots_;
    std::unique_ptr<thimsy::ConfigStore> store_;
};

const std::map<std::string, std::string> kWide = {
    {"persist.sys.gammaeq.enable", "1"},
    {"persist.sys.spk.wide", "1"},
    {"persist.sys.spk.wide.mix", "0.6"},
    {"persist.sys.spk.wide.limit", "0.4"},
};

}  // namespace

TEST_F(ExtplugTest, OffIsAPlainCopy) {
    if (skipped()) GTEST_SKIP();
    const std::vector<int16_t> in = testSignal(kFrames, 1);
    EXPECT_TRUE(play("eq_builtin", in) == in);
    // Stages set but Enable EQ off: still a copy (the default).
    set("persist.sys.spk.wide", "1");
    EXPECT_TRUE(play("eq_builtin", in) == in);
}

TEST_F(ExtplugTest, OnRunsTheChain) {
    if (skipped()) GTEST_SKIP();
    for (const auto& kv : kWide) set(kv.first.c_str(), kv.second.c_str());
    const std::vector<int16_t> in = testSignal(kFrames, 2);
    const std::vector<int16_t> want = processed(kWide, in);
    ASSERT_FALSE(want == in);
    EXPECT_TRUE(play("eq_builtin", in) == want);
}

TEST_F(ExtplugTest, SpeakerOnlyFollowsTheJackAndTheCard) {
    if (skipped()) GTEST_SKIP();
    for (const auto& kv : kWide) set(kv.first.c_str(), kv.second.c_str());
    const std::vector<int16_t> in = testSignal(kFrames, 3);
    const std::vector<int16_t> want = processed(kWide, in);
    set("sys.thimsy.audio.headphones", "1");
    EXPECT_TRUE(play("eq_builtin", in) == in);   // headphones: Speaker Only keeps them clean
    set("persist.sys.gammaeq.force", "1");
    EXPECT_TRUE(play("eq_builtin", in) == want);
    set("persist.sys.gammaeq.force", "");
    set("sys.thimsy.audio.headphones", "0");
    EXPECT_TRUE(play("eq_other", in) == in);     // another card (HDMI): not the speaker
    set("persist.sys.gammaeq.spk_only", "0");
    EXPECT_TRUE(play("eq_other", in) == want);   // Speaker Only off: every output
}

TEST_F(ExtplugTest, AChangeReachesAPlayingStream) {
    if (skipped()) GTEST_SKIP();
    // Gains only: stateless, so the later part can be checked on its own.
    const std::map<std::string, std::string> gains = {{"persist.sys.gammaeq.enable", "1"},
                                                      {"persist.sys.gammaeq.preamp_db", "-6"}};
    set("persist.sys.gammaeq.preamp_db", "-6");
    const std::vector<int16_t> a = testSignal(kFrames, 4), b = testSignal(kFrames, 5);
    snd_pcm_t* pcm = open("eq_builtin");
    ASSERT_TRUE(pcm != nullptr);
    ASSERT_TRUE(write(pcm, a));
    set("persist.sys.gammaeq.enable", "1");
    // The plugin's watcher thread hears of it through inotify; a few periods later it applies.
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    ASSERT_TRUE(write(pcm, b));
    snd_pcm_drain(pcm);
    snd_pcm_close(pcm);
    const std::vector<int16_t> got = card();
    ASSERT_EQ(got.size(), a.size() + b.size());
    EXPECT_TRUE(std::vector<int16_t>(got.begin(), got.begin() + static_cast<long>(a.size())) == a);
    EXPECT_TRUE(sameAfterTheFade(got, kFrames, processed(gains, b)));
}

TEST_F(ExtplugTest, SpeakerOnlyFollowsAPlayingStreamToOtherOutputs) {
    if (skipped()) GTEST_SKIP();
    // A game started on the handheld plays on through all of these, in one stream. Gains only, so
    // each part can be checked on its own.
    const std::map<std::string, std::string> gains = {{"persist.sys.gammaeq.enable", "1"},
                                                      {"persist.sys.gammaeq.preamp_db", "-6"}};
    struct Step {
        const char* key;
        const char* value;
        bool processed;
        const char* what;
    };
    const Step steps[] = {
        {kKeyAudioCard, "1", true, "on the speaker"},
        {kKeyAudioCard, "0", false, "docked: the HDMI card"},
        {kKeyAudioCard, "1", true, "undocked"},
        {kKeyAudioCard, "7", false, "Bluetooth headphones: the loopback card"},
        {kKeyAudioCard, "1", true, "Bluetooth headphones gone"},
        {kKeyHeadphones, "1", false, "headphones in the jack"},
        {kKeyHeadphones, "0", true, "headphones out"},
    };
    for (const auto& kv : gains) set(kv.first.c_str(), kv.second.c_str());
    set(kKeyAudioCard, "1");
    setenv("THIMSY_AUDIO_ROUTE", "live", 1);   // as the session starts a game; read at the open
    snd_pcm_t* pcm = open("eq_builtin");
    unsetenv("THIMSY_AUDIO_ROUTE");
    ASSERT_TRUE(pcm != nullptr);
    std::vector<std::vector<int16_t>> want;
    int seed = 6;
    for (const Step& s : steps) {
        set(s.key, s.value);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));   // as in AChangeReachesAPlayingStream
        const std::vector<int16_t> in = testSignal(kFrames, seed++);
        EXPECT_TRUE(write(pcm, in)) << s.what;
        want.push_back(s.processed ? processed(gains, in) : in);
    }
    snd_pcm_drain(pcm);
    snd_pcm_close(pcm);
    const std::vector<int16_t> got = card();
    ASSERT_EQ(got.size(), want.size() * kFrames * 2);
    for (size_t i = 0; i < want.size(); i++)
        EXPECT_TRUE(sameAfterTheFade(got, i * kFrames, want[i])) << steps[i].what;
}
