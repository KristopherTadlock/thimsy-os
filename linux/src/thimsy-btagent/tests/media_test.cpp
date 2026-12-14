// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Bluetooth media buttons (core/MediaBridge.h): a remote's buttons become Nano's commands, and
// Nano's player keys become the MPRIS player BlueZ shows on the remote.
#include <map>
#include <string>
#include <vector>

#include "core/MediaBridge.h"
#include "gtest/gtest.h"

using namespace thimsy::btagent;

namespace {

class MapKeys : public Keys {
 public:
    std::string get(const std::string& key) override {
        auto it = values.find(key);
        return it == values.end() ? "" : it->second;
    }
    void set(const std::string& key, const std::string& value) override {
        values[key] = value;
        writes.push_back(key + "=" + value);
    }
    std::map<std::string, std::string> values;
    std::vector<std::string> writes;
};

class FakeBus : public MediaBus {
 public:
    void playerChanged(const PlayerState& s, const PlayerChange& w) override {
        states.push_back(s);
        changes.push_back(w);
    }
    std::vector<PlayerState> states;
    std::vector<PlayerChange> changes;
};

struct Rig {
    MapKeys keys;
    FakeBus bus;
    std::map<std::string, std::string> files;
    std::vector<std::string> reads;
    std::vector<std::string> logs;
    Ms now = 1000;
    MediaBridge bridge{keys, bus,
                       [this](const std::string& p) {
                           reads.push_back(p);
                           auto it = files.find(p);
                           return it == files.end() ? std::string() : it->second;
                       },
                       [this] { return now; }, [this](const std::string& m) { logs.push_back(m); }};

    // Nano starts a track: the file first, then the keys (the generation last), as Nano does.
    void play(const std::string& gen, const std::string& title, const std::string& dur = "200",
              const std::string& kind = "music") {
        files[mediakeys::kMetaPath] = "{\"title\":\"" + title + "\",\"artist\":\"Band\",\"album\":\"LP\",\"kind\":\"" +
                                      kind + "\",\"dur\":" + dur + "}";
        keys.values[mediakeys::kState] = "playing";
        keys.values[mediakeys::kKind] = kind;
        keys.values[mediakeys::kPos] = "0";
        keys.values[mediakeys::kDur] = dur;
        keys.values[mediakeys::kMeta] = gen;
        bridge.keysChanged();
    }
};

}  // namespace

TEST(Media, MethodsMapToNanosCommands) {
    EXPECT_EQ(nanoCommand("Play"), "play");
    EXPECT_EQ(nanoCommand("Pause"), "pause");
    EXPECT_EQ(nanoCommand("PlayPause"), "playpause");
    EXPECT_EQ(nanoCommand("Stop"), "stop");
    EXPECT_EQ(nanoCommand("Next"), "next");
    EXPECT_EQ(nanoCommand("Previous"), "prev");
    EXPECT_EQ(nanoCommand("Seek"), "");
    EXPECT_EQ(nanoCommand("SetPosition"), "");
    EXPECT_EQ(nanoCommand("OpenUri"), "");
    EXPECT_EQ(nanoCommand("play"), "");
}

TEST(Media, StatusAndSeconds) {
    EXPECT_EQ(mprisStatus("playing"), "Playing");
    EXPECT_EQ(mprisStatus("paused"), "Paused");
    EXPECT_EQ(mprisStatus("stopped"), "Stopped");
    EXPECT_EQ(mprisStatus(""), "Stopped");
    EXPECT_EQ(secondsUs("12"), 12000000);
    EXPECT_EQ(secondsUs("0"), 0);
    EXPECT_EQ(secondsUs(""), 0);
    EXPECT_EQ(secondsUs("-3"), 0);
    EXPECT_EQ(secondsUs("1.5"), 0);
    EXPECT_EQ(secondsUs("9999999999"), 0);
}

TEST(Media, MetaFileAsNanoWritesIt) {
    PlayerState s;
    EXPECT_TRUE(parseMeta("{\"title\":\"A \\\"B\\\" \\\\ C\",\"artist\":\"X\",\"album\":\"Y\",\"kind\":\"music\",\"dur\":61}",
                          &s));
    EXPECT_EQ(s.title, "A \"B\" \\ C");
    EXPECT_EQ(s.artist, "X");
    EXPECT_EQ(s.album, "Y");
    PlayerState t;
    t.title = "keep";
    EXPECT_FALSE(parseMeta("", &t));
    EXPECT_FALSE(parseMeta("[1]", &t));
    EXPECT_FALSE(parseMeta("{\"title\":", &t));
    EXPECT_EQ(t.title, "keep");
}

TEST(Media, NothingLoadedForwardsNothing) {
    Rig r;
    r.bridge.keysChanged();
    EXPECT_TRUE(r.bus.changes.empty());   // Stopped, as it started
    EXPECT_TRUE(r.bridge.method("Play"));
    EXPECT_TRUE(r.keys.writes.empty());
    r.keys.values[mediakeys::kKind] = "none";
    r.keys.values[mediakeys::kState] = "playing";   // a stale state with nothing loaded
    r.bridge.keysChanged();
    EXPECT_FALSE(r.bridge.state().active);
    EXPECT_EQ(r.bridge.state().status, "Stopped");
    EXPECT_TRUE(r.bus.changes.empty());
    EXPECT_FALSE(r.bridge.method("Seek"));
}

TEST(Media, ButtonsReachNanoWhileLoaded) {
    Rig r;
    r.play("1", "Song");
    for (const char* m : {"Play", "Pause", "PlayPause", "Stop", "Next", "Previous"}) EXPECT_TRUE(r.bridge.method(m));
    EXPECT_FALSE(r.bridge.method("Seek"));
    EXPECT_EQ(r.keys.writes, (std::vector<std::string>{
                                     "sys.gammaos.nano.media=play", "sys.gammaos.nano.media=pause",
                                     "sys.gammaos.nano.media=playpause", "sys.gammaos.nano.media=stop",
                                     "sys.gammaos.nano.media=next", "sys.gammaos.nano.media=prev"}));
}

TEST(Media, ATrackShowsOnTheRemote) {
    Rig r;
    r.play("1", "Song");
    ASSERT_EQ(r.bus.changes.size(), 1u);
    EXPECT_TRUE(r.bus.changes[0].status);
    EXPECT_TRUE(r.bus.changes[0].metadata);
    EXPECT_TRUE(r.bus.changes[0].position);
    const PlayerState& s = r.bus.states[0];
    EXPECT_TRUE(s.active);
    EXPECT_EQ(s.status, "Playing");
    EXPECT_EQ(s.title, "Song");
    EXPECT_EQ(s.artist, "Band");
    EXPECT_EQ(s.album, "LP");
    EXPECT_EQ(s.lengthUs, 200000000);
    EXPECT_EQ(s.positionUs, 0);
    EXPECT_EQ(r.reads, (std::vector<std::string>{"/data/system/nano_media_meta.json"}));

    // The next track: a new generation, the file read again.
    r.now += 5000;
    r.play("2", "Other", "90");
    ASSERT_EQ(r.bus.changes.size(), 2u);
    EXPECT_FALSE(r.bus.changes[1].status);
    EXPECT_TRUE(r.bus.changes[1].metadata);
    EXPECT_EQ(r.bus.states[1].title, "Other");
    EXPECT_EQ(r.bus.states[1].lengthUs, 90000000);
    EXPECT_EQ(r.reads.size(), 2u);
}

TEST(Media, TheFileIsReadOnlyForANewGeneration) {
    Rig r;
    r.play("1", "Song");
    r.keys.values[mediakeys::kState] = "paused";
    r.bridge.keysChanged();
    EXPECT_EQ(r.reads.size(), 1u);
    ASSERT_EQ(r.bus.changes.size(), 2u);
    EXPECT_TRUE(r.bus.changes[1].status);
    EXPECT_FALSE(r.bus.changes[1].metadata);
    EXPECT_EQ(r.bus.states[1].status, "Paused");
    EXPECT_EQ(r.bus.states[1].title, "Song");
}

TEST(Media, PositionOnlyOnASeek) {
    Rig r;
    r.play("1", "Song");
    // Nano's once-a-second .pos keeps pace with BlueZ's own count: nothing is sent.
    for (int i = 1; i <= 10; i++) {
        r.now += 1000;
        r.keys.values[mediakeys::kPos] = std::to_string(i);
        r.bridge.keysChanged();
    }
    EXPECT_EQ(r.bus.changes.size(), 1u);
    // A seek forward to 60 s: sent.
    r.now += 1000;
    r.keys.values[mediakeys::kPos] = "60";
    r.bridge.keysChanged();
    ASSERT_EQ(r.bus.changes.size(), 2u);
    EXPECT_TRUE(r.bus.changes[1].position);
    EXPECT_FALSE(r.bus.changes[1].status);
    EXPECT_FALSE(r.bus.changes[1].metadata);
    EXPECT_EQ(r.bus.states[1].positionUs, 60000000);
    // Paused, the count stops: a pause sends the position, and .pos standing still sends nothing.
    r.now += 1000;
    r.keys.values[mediakeys::kState] = "paused";
    r.keys.values[mediakeys::kPos] = "61";
    r.bridge.keysChanged();
    ASSERT_EQ(r.bus.changes.size(), 3u);
    EXPECT_EQ(r.bus.states[2].positionUs, 61000000);
    r.now += 30000;
    r.bridge.keysChanged();
    EXPECT_EQ(r.bus.changes.size(), 3u);
    // A seek back while paused: sent.
    r.keys.values[mediakeys::kPos] = "5";
    r.bridge.keysChanged();
    ASSERT_EQ(r.bus.changes.size(), 4u);
    EXPECT_EQ(r.bus.states[3].positionUs, 5000000);
}

TEST(Media, UnloadingClearsThePlayer) {
    Rig r;
    r.play("1", "Song");
    r.keys.values[mediakeys::kKind] = "none";
    r.keys.values[mediakeys::kState] = "stopped";
    r.bridge.keysChanged();
    ASSERT_EQ(r.bus.changes.size(), 2u);
    const PlayerState& s = r.bus.states[1];
    EXPECT_FALSE(s.active);
    EXPECT_EQ(s.status, "Stopped");
    EXPECT_EQ(s.title, "");
    EXPECT_EQ(s.lengthUs, 0);
    EXPECT_TRUE(r.bridge.method("Play"));
    EXPECT_TRUE(r.keys.writes.empty());
    // Loaded again with no new generation (Nano bumps it on every title or kind change): no read.
    r.keys.values[mediakeys::kKind] = "radio";
    r.keys.values[mediakeys::kState] = "playing";
    r.bridge.keysChanged();
    EXPECT_EQ(r.reads.size(), 1u);
    EXPECT_EQ(r.bus.states.back().status, "Playing");
}

// Review of #72: a new generation whose file cannot be read kept the last track's title, artist and
// album on the remote for the new track.
TEST(Media, ATrackWhoseFileCannotBeReadDoesNotShowTheLastTracks) {
    Rig r;
    r.play("1", "Song");
    r.now += 5000;
    r.files[mediakeys::kMetaPath] = "{\"title\":";   // cut short
    r.keys.values[mediakeys::kDur] = "90";
    r.keys.values[mediakeys::kMeta] = "2";
    r.bridge.keysChanged();
    ASSERT_EQ(r.bus.changes.size(), 2u);
    EXPECT_TRUE(r.bus.changes[1].metadata);
    EXPECT_EQ(r.bus.states[1].status, "Playing");
    EXPECT_EQ(r.bus.states[1].title, "");
    EXPECT_EQ(r.bus.states[1].artist, "");
    EXPECT_EQ(r.bus.states[1].album, "");
    EXPECT_EQ(r.bus.states[1].lengthUs, 90000000);
    ASSERT_EQ(r.logs.size(), 1u);
    // The same for a file that is gone, and the next track that can be read shows again.
    r.play("3", "Third");
    r.files.erase(mediakeys::kMetaPath);
    r.keys.values[mediakeys::kMeta] = "4";
    r.bridge.keysChanged();
    EXPECT_EQ(r.bridge.state().title, "");
    EXPECT_EQ(r.bridge.state().artist, "");
    r.play("5", "Fifth");
    EXPECT_EQ(r.bridge.state().title, "Fifth");
    EXPECT_EQ(r.bridge.state().artist, "Band");
}

// Review of #72: a controller that goes while bluetoothd stays takes the registered player with it.
TEST(Media, AControllerThatGoesTakesThePlayer) {
    const std::string hci = "/org/bluez/hci0";
    EXPECT_TRUE(removalDropsPlayer(hci, hci, {"org.freedesktop.DBus.Properties", "org.bluez.Adapter1"}));
    EXPECT_TRUE(removalDropsPlayer(hci, hci, {"org.bluez.Media1"}));
    EXPECT_FALSE(removalDropsPlayer(hci, hci, {"org.bluez.LEAdvertisingManager1"}));
    EXPECT_FALSE(removalDropsPlayer(hci, hci, {}));
    EXPECT_FALSE(removalDropsPlayer(hci, hci + "/dev_AA_BB_CC_DD_EE_FF", {"org.bluez.Device1"}));   // a headphone
    EXPECT_FALSE(removalDropsPlayer(hci, "/org/bluez/hci1", {"org.bluez.Adapter1"}));   // another controller
    EXPECT_FALSE(removalDropsPlayer("", hci, {"org.bluez.Adapter1"}));                  // none known
}

TEST(Media, AMissingFileKeepsTheStatus) {
    Rig r;
    r.keys.values[mediakeys::kKind] = "video";
    r.keys.values[mediakeys::kState] = "playing";
    r.keys.values[mediakeys::kMeta] = "7";
    r.bridge.keysChanged();
    ASSERT_EQ(r.bus.changes.size(), 1u);
    EXPECT_EQ(r.bus.states[0].status, "Playing");
    EXPECT_EQ(r.bus.states[0].title, "");
    ASSERT_EQ(r.logs.size(), 1u);
    EXPECT_NE(r.logs[0].find("nano_media_meta.json"), std::string::npos);
}
