// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Jack module (modules/Jack.h; EQ, DECISIONS.md CU-EQ-3, CU-EQ-6) through ModuleHost with a
// fake clock, a temporary store and a fake sysfs tree: the extcon jack (Android's source) read at
// each extcon uevent, the input switch polled only while Enable EQ with Speaker Only or
// Multi-Volume needs it, sys.thimsy.audio.headphones written on change, and THIMSY_AUDIO_EQ by the
// plugin on the image for the program's ABI. Also the pure rules.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <vector>

#include "core/Module.h"
#include "gtest/gtest.h"
#include "io/Sysfs.h"
#include "modules/Jack.h"
#include "thimsy/config.h"
#include "thimsy/json.h"
#include "thimsy/uevent.h"

using namespace thimsy;
using namespace thimsy::session;

namespace {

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

std::string tempDir() {
    const char* t = getenv("TMPDIR");
    std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-jack-test-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    return mkdtemp(buf.data()) ? std::string(buf.data()) : std::string();
}

void mkdirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); ++i) {
        if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
    }
}

// Writes a file under root, making its folders; replaced with a rename, as sysfs reads see it.
void spit(const std::string& root, const std::string& abs, const std::string& text) {
    const std::string path = root + abs;
    mkdirs(path.substr(0, path.rfind('/')));
    const std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "w");
    ASSERT_TRUE(f != nullptr) << tmp;
    fputs(text.c_str(), f);
    fclose(f);
    ASSERT_EQ(rename(tmp.c_str(), path.c_str()), 0) << path;
}

class FakeServices : public Services {
 public:
    FakeServices() : root_(tempDir()), sysfs_(root_) {
        ConfigStore::Roots roots;
        roots.persistFile = root_ + "/storage/.config/thimsy/persist.props";
        roots.runDir = root_ + "/run/thimsy/props";
        store_ = ConfigStore::open(roots);
        json::parse("{\"audio\": {\"card_index\": 1}}", &device_);
    }
    ~FakeServices() override {
        store_.reset();
        if (!root_.empty()) removeTree(root_);
    }

    ConfigStore& store() override { return *store_; }
    Ms now() const override { return clock; }
    const Sysfs& sysfs() const override { return sysfs_; }
    bool fakeHw() const override { return true; }
    const json::Value& device() const override { return device_; }
    const std::string& family() const override { return family_; }
    std::string tool(const std::string& nameOrPath) const override { return "/tools/" + nameOrPath; }
    pid_t spawn(SpawnSpec, ExitFn) override { return -1; }
    void log(const std::string& msg) override { logs.push_back(msg); }
    void kmsg(const std::string& msg) override { logs.push_back("kmsg " + msg); }
    void request(const std::string&) override {}
    void answer(const Request&, const std::string&) override {}
    int gamePgid() const override { return 0; }
    bool nanoRunning() const override { return true; }
    void dozeReasonsChanged() override {}
    Env gameEnvironment(const GameInfo& game) override {
        Env env;
        if (host) host->gameEnvironment(game, env);
        return env;
    }

    bool logged(const std::string& part) const {
        for (const std::string& l : logs) {
            if (l.find(part) != std::string::npos) return true;
        }
        return false;
    }
    const std::string& root() const { return root_; }

    Ms clock = 10000;
    ModuleHost* host = nullptr;
    std::vector<std::string> logs;

 private:
    std::string root_;
    Sysfs sysfs_;
    std::unique_ptr<ConfigStore> store_;
    json::Value device_;
    std::string family_ = "rk3566";
};

Uevent event(const std::string& action, const std::string& subsystem) {
    Uevent ev;
    ev.action = action;
    ev.subsystem = subsystem;
    ev.devpath = "/devices/fake/x";
    return ev;
}

class JackTest : public testing::Test {
 protected:
    void start() {
        startOnly();
        host->tick();   // the loop's first round
    }
    void startOnly() {
        std::vector<std::unique_ptr<Module>> mods;
        mods.push_back(makeJackModule());
        host.reset(new ModuleHost(std::move(mods)));
        services.host = host.get();
        host->start(services);
        ASSERT_EQ(host->names(), std::vector<std::string>{"Jack"});
    }
    void TearDown() override {
        if (host) host->stop();
    }

    std::string headphones() { return services.store().get(jack::kKeyHeadphones); }
    void persist(const char* key, const char* value) {
        ASSERT_TRUE(services.store().set(key, value));
        host->persistChanged();
    }
    // Moves the clock on and runs what came due.
    void advance(Ms ms) {
        services.clock += ms;
        host->tick();
    }
    void extcon(const std::string& state) { spit(services.root(), "/sys/class/extcon/extcon0/state", state); }
    // An ASoC jack's input node: SW_HEADPHONE_INSERT (2) and SW_MICROPHONE_INSERT (4) in its
    // capabilities, and its state as fake hardware keeps it.
    void switchNode(const std::string& state) {
        spit(services.root(), "/sys/class/input/event5/device/capabilities/sw", "14\n");
        spit(services.root(), "/sys/class/input/event5/device/name", "rk817_ext Headphones\n");
        spit(services.root(), "/dev/input/event5", state);
    }

    FakeServices services;
    std::unique_ptr<ModuleHost> host;
};

}  // namespace

// ---- The rules ----------------------------------------------------------------------------------

TEST(JackRules, ExtconAsAndroidReadsIt) {
    EXPECT_EQ(jack::extconJack("HEADPHONE=0\nMICROPHONE=0\n"), jack::JackState::Out);
    EXPECT_EQ(jack::extconJack("HEADPHONE=1\nMICROPHONE=0\n"), jack::JackState::In);   // a 3-pole plug
    EXPECT_EQ(jack::extconJack("HEADPHONE=0\nMICROPHONE=1\n"), jack::JackState::In);   // a 4-pole headset
    EXPECT_EQ(jack::extconJack("MICROPHONE=1\nHEADPHONE=0"), jack::JackState::In);
    EXPECT_EQ(jack::extconJack("USB=1\nUSB-HOST=0\n"), jack::JackState::None);        // not a jack
    EXPECT_EQ(jack::extconJack("MICROPHONE=1\n"), jack::JackState::None);
    EXPECT_EQ(jack::extconJack(""), jack::JackState::None);
    EXPECT_EQ(jack::extconJack("HEADPHONE=1\r\n"), jack::JackState::In);
}

TEST(JackRules, FakeSwitchLines) {
    bool hp = false, mic = false;
    EXPECT_TRUE(jack::parseFakeSwitches("SW_HEADPHONE_INSERT 1\n", &hp, &mic));
    EXPECT_TRUE(hp);
    EXPECT_FALSE(mic);
    EXPECT_TRUE(jack::parseFakeSwitches("SW_HEADPHONE_INSERT 0\nSW_MICROPHONE_INSERT 1\n", &hp, &mic));
    EXPECT_FALSE(hp);
    EXPECT_TRUE(mic);
    EXPECT_TRUE(jack::parseFakeSwitches("5:2 1\nSW_HEADPHONE_INSERT 0\n", &hp, &mic));   // the last line wins
    EXPECT_FALSE(hp);
    EXPECT_FALSE(jack::parseFakeSwitches("SW_LID 1\n", &hp, &mic));
}

TEST(JackRules, WhoNeedsTheKey) {
    EXPECT_FALSE(jack::jackNeeded("", "", "", ""));          // Enable EQ off (the default)
    EXPECT_TRUE(jack::jackNeeded("1", "", "", ""));          // Speaker Only is on by default
    EXPECT_TRUE(jack::jackNeeded("on", "1", "0", ""));
    EXPECT_FALSE(jack::jackNeeded("1", "0", "", ""));        // every output: the jack does not matter
    EXPECT_FALSE(jack::jackNeeded("1", "", "1", ""));        // forced
    EXPECT_TRUE(jack::jackNeeded("", "", "", "1"));          // Multi-Volume (AUDIO-BT)
    EXPECT_FALSE(jack::jackNeeded("2", "", "", "maybe"));    // neither reads as on
}

TEST(JackRules, PluginPerAbi) {
    EXPECT_STREQ(jack::eqPluginFor("aarch64"), "/usr/lib/alsa-lib/libasound_module_pcm_thimsyeq.so");
    EXPECT_STREQ(jack::eqPluginFor(""), "/usr/lib/alsa-lib/libasound_module_pcm_thimsyeq.so");
    EXPECT_STREQ(jack::eqPluginFor("armhf"), "/usr/lib32/alsa-lib/libasound_module_pcm_thimsyeq.so");
}

// ---- The module ---------------------------------------------------------------------------------

TEST_F(JackTest, ExtconFollowsItsUevents) {
    extcon("HEADPHONE=0\nMICROPHONE=0\n");
    spit(services.root(), "/sys/class/extcon/extcon1/state", "USB=1\nUSB-HOST=0\n");
    start();
    EXPECT_EQ(headphones(), "0");
    EXPECT_TRUE(services.logged("headphone jack from extcon extcon0"));
    EXPECT_FALSE(services.logged("extcon extcon1"));
    EXPECT_EQ(host->nextDeadline(), kNever);   // an extcon needs no poll, even with the EQ on
    persist(jack::kKeyEqEnable, "1");
    EXPECT_EQ(host->nextDeadline(), kNever);

    extcon("HEADPHONE=1\nMICROPHONE=0\n");
    host->uevent(event("change", "extcon"));
    EXPECT_EQ(headphones(), "1");
    EXPECT_TRUE(services.logged("headphones in (extcon extcon0), after an extcon uevent"));
    extcon("HEADPHONE=0\nMICROPHONE=1\n");
    host->uevent(event("change", "extcon"));
    EXPECT_EQ(headphones(), "1");
    extcon("HEADPHONE=0\nMICROPHONE=0\n");
    host->uevent(event("change", "extcon"));
    EXPECT_EQ(headphones(), "0");
    EXPECT_TRUE(services.logged("headphones out, after an extcon uevent"));
}

TEST_F(JackTest, TheFirstLookWaitsForTheLoop) {
    // BOOT-1S 1.5: the modules start before Nano, which must not wait for it.
    extcon("HEADPHONE=1\nMICROPHONE=0\n");
    startOnly();
    EXPECT_EQ(headphones(), "");
    EXPECT_FALSE(services.logged("headphone jack from"));
    EXPECT_LE(host->nextDeadline(), services.clock);   // due at once
    host->uevent(event("add", "input"));               // the pad's, which the first look sees anyway
    EXPECT_EQ(headphones(), "");
    persist(jack::kKeyEqEnable, "1");                  // nor does a reader's switch
    EXPECT_EQ(headphones(), "");
    host->tick();
    EXPECT_EQ(headphones(), "1");
    EXPECT_TRUE(services.logged("headphones in (extcon extcon0), after the session started"));
    EXPECT_EQ(host->nextDeadline(), kNever);           // once
}

TEST_F(JackTest, SwitchIsPolledOnlyWhileNeeded) {
    switchNode("SW_HEADPHONE_INSERT 0\nSW_MICROPHONE_INSERT 0\n");
    start();
    EXPECT_EQ(headphones(), "0");
    EXPECT_TRUE(services.logged("input event5 (switch, polled while needed)"));
    // Nothing reads it: no timer, so nothing runs.
    EXPECT_EQ(host->nextDeadline(), kNever);
    switchNode("SW_HEADPHONE_INSERT 1\n");
    advance(5000);
    EXPECT_EQ(headphones(), "0");   // not read: nobody needs it

    // Enable EQ (Speaker Only on by default): read at once, then every half second.
    persist(jack::kKeyEqEnable, "1");
    EXPECT_EQ(headphones(), "1");
    EXPECT_EQ(host->nextDeadline(), services.clock + jack::kJackPollMs);
    switchNode("SW_HEADPHONE_INSERT 0\nSW_MICROPHONE_INSERT 1\n");   // a 4-pole headset
    advance(jack::kJackPollMs);
    EXPECT_EQ(headphones(), "1");
    switchNode("SW_HEADPHONE_INSERT 0\nSW_MICROPHONE_INSERT 0\n");
    advance(jack::kJackPollMs - 1);
    EXPECT_EQ(headphones(), "1");   // not yet due
    advance(1);
    EXPECT_EQ(headphones(), "0");
    EXPECT_TRUE(services.logged("headphones out, after the poll"));

    // Speaker Only off: the EQ runs on every output, nobody needs the jack, the poll stops.
    persist(jack::kKeyEqSpeakerOnly, "0");
    EXPECT_EQ(host->nextDeadline(), kNever);
    // Multi-Volume needs it whatever the EQ does.
    persist(jack::kKeyMultiVolume, "1");
    EXPECT_EQ(host->nextDeadline(), services.clock + jack::kJackPollMs);
    persist(jack::kKeyMultiVolume, "0");
    persist(jack::kKeyEqSpeakerOnly, "1");
    persist(jack::kKeyEqForce, "1");
    EXPECT_EQ(host->nextDeadline(), kNever);
}

TEST_F(JackTest, InputUeventsFindANewJack) {
    start();
    EXPECT_TRUE(services.logged("no headphone jack found"));
    EXPECT_EQ(headphones(), "0");
    persist(jack::kKeyEqEnable, "1");
    EXPECT_EQ(host->nextDeadline(), kNever);   // nothing to poll
    switchNode("SW_HEADPHONE_INSERT 1\n");
    host->uevent(event("add", "input"));
    EXPECT_EQ(headphones(), "1");
    EXPECT_EQ(host->nextDeadline(), services.clock + jack::kJackPollMs);
    // The node goes: no source, the key falls back to 0 and the poll stops.
    removeTree(services.root() + "/sys/class/input/event5");
    host->uevent(event("remove", "input"));
    EXPECT_EQ(headphones(), "0");
    EXPECT_EQ(host->nextDeadline(), kNever);
}

TEST_F(JackTest, AFifoIsNeverRead) {
    // The key E2E's input nodes are FIFOs: a switch node that is one is skipped, never opened.
    spit(services.root(), "/sys/class/input/event5/device/capabilities/sw", "4\n");
    mkdirs(services.root() + "/dev/input");
    ASSERT_EQ(mkfifo((services.root() + "/dev/input/event5").c_str(), 0600), 0);
    start();
    persist(jack::kKeyEqEnable, "1");
    advance(jack::kJackPollMs);
    EXPECT_EQ(headphones(), "0");
}

TEST_F(JackTest, TheEqEndFollowsThePluginOnTheImage) {
    start();
    Env nano;
    host->nanoEnvironment(nano);
    EXPECT_EQ(nano.get(jack::kEnvAudioEq), "plain");   // no plugin: 30-eq.conf passes straight on
    spit(services.root(), jack::kEqPlugin64, "");
    Env nano2;
    host->nanoEnvironment(nano2);
    EXPECT_EQ(nano2.get(jack::kEnvAudioEq), "plugin");
    GameInfo game;
    game.abi = "aarch64";
    EXPECT_EQ(services.gameEnvironment(game).get(jack::kEnvAudioEq), "plugin");
    game.abi = "armhf";   // no 32-bit copy yet
    EXPECT_EQ(services.gameEnvironment(game).get(jack::kEnvAudioEq), "plain");
    spit(services.root(), jack::kEqPlugin32, "");
    EXPECT_EQ(services.gameEnvironment(game).get(jack::kEnvAudioEq), "plugin");
}
