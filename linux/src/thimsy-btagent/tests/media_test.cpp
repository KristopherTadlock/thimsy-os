// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Bluetooth media buttons (core/MediaBridge.h): a remote's buttons become Nano's commands, and
// Nano's player keys become the MPRIS player BlueZ shows on the remote.
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <fstream>
#include <iterator>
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
    // Loaded again under the generation read before: the file is read again. (This expected no read,
    // on the ground that Nano bumps the number on every title or kind change. It does, but only
    // within one Nano process: see TheFirstTrackAfterAGameShowsItsTitle.) Not at once: the number
    // has not moved yet, so the title may still be on its way.
    r.keys.values[mediakeys::kKind] = "radio";
    r.keys.values[mediakeys::kState] = "playing";
    r.bridge.keysChanged();
    EXPECT_EQ(r.bus.states.back().status, "Playing");
    EXPECT_EQ(r.reads.size(), 1u);
    r.now += MediaBridge::kTitleWaitMs;
    r.bridge.tick();
    EXPECT_EQ(r.reads.size(), 2u);
    EXPECT_EQ(r.bus.states.back().title, "Song");
    EXPECT_EQ(r.bridge.nextDeadline(), -1);
}

// Review round 2 (B1): Nano's generation counts from 1 again in every Nano process, and Nano exits
// at each game launch. The bridge kept the last number it read while nothing was loaded, so the
// first track after a game, carrying a number seen before, showed no title until the next change.
TEST(Media, TheFirstTrackAfterAGameShowsItsTitle) {
    Rig r;
    // The first Nano: its start publishes "nothing loaded" as generation 1, a track is generation 2.
    r.keys.values[mediakeys::kKind] = "none";
    r.keys.values[mediakeys::kState] = "stopped";
    r.keys.values[mediakeys::kMeta] = "1";
    r.bridge.keysChanged();
    r.play("2", "Before");
    EXPECT_EQ(r.bridge.state().title, "Before");
    // A game: that Nano exits; the next one starts with nothing loaded, generation 1 again.
    r.now += 600000;
    r.keys.values[mediakeys::kKind] = "none";
    r.keys.values[mediakeys::kState] = "stopped";
    r.keys.values[mediakeys::kPos] = "0";
    r.keys.values[mediakeys::kMeta] = "1";
    r.bridge.keysChanged();
    EXPECT_EQ(r.bridge.state().title, "");
    // Its first track is generation 2 again.
    r.now += 5000;
    r.play("2", "After");
    EXPECT_EQ(r.bridge.state().title, "After");
    EXPECT_TRUE(r.bus.changes.back().metadata);
    EXPECT_EQ(r.bus.states.back().title, "After");
}

// Review round 2 (B2): what BlueZ asks for itself (the registration's properties, Get, GetAll) got
// the position last sent; after a late registration the remote stayed behind by the delay.
TEST(Media, ThePositionNowForWhatBlueZAsksItself) {
    Rig r;
    r.play("1", "Song");   // 200 s long, sent at position 0
    for (int i = 1; i <= 60; i++) {
        r.now += 1000;
        r.keys.values[mediakeys::kPos] = std::to_string(i);
        r.bridge.keysChanged();
    }
    EXPECT_EQ(r.bus.changes.size(), 1u);              // nothing sent meanwhile
    EXPECT_EQ(r.bridge.state().positionUs, 0);        // as last sent
    EXPECT_EQ(r.bridge.stateNow().positionUs, 60000000);
    EXPECT_EQ(r.bridge.stateNow().title, "Song");
    // Half a second on, between two of Nano's updates.
    r.now += 500;
    EXPECT_EQ(r.bridge.stateNow().positionUs, 60500000);
    // Paused, it stands: the pause sent 61 s.
    r.now += 500;
    r.keys.values[mediakeys::kState] = "paused";
    r.keys.values[mediakeys::kPos] = "61";
    r.bridge.keysChanged();
    r.now += 30000;
    EXPECT_EQ(r.bridge.stateNow().positionUs, 61000000);
    // Never past the track's length (Nano's keys not read yet at the track's end).
    r.keys.values[mediakeys::kState] = "playing";
    r.bridge.keysChanged();
    r.now += 500000;
    EXPECT_EQ(r.bridge.stateNow().positionUs, 200000000);
    // Nothing loaded: 0, as state() has it.
    Rig idle;
    idle.now += 5000;
    EXPECT_EQ(idle.bridge.stateNow().positionUs, 0);
    EXPECT_EQ(idle.bridge.stateNow().status, "Stopped");
}

// Review round 2 (P7): the agent is root and the file's folder is user nano's. The reader was a
// blocking stream: a FIFO at the name stopped the agent's one thread for good, and a link there made
// root read another file.
TEST(Media, TheMetaFileReaderTrustsNothingAtTheName) {
    char tmpl[] = "/tmp/btagent-media-XXXXXX";
    ASSERT_NE(mkdtemp(tmpl), nullptr);
    const std::string dir = tmpl;
    const std::string file = dir + "/meta.json", link = dir + "/link.json", fifo = dir + "/fifo.json";
    const std::string big = dir + "/big.json", sub = dir + "/dir.json";
    const std::string text = "{\"title\":\"Song\"}";
    { std::ofstream(file, std::ios::binary) << text; }
    EXPECT_EQ(readMetaFile(file), text);
    EXPECT_EQ(readMetaFile(dir + "/none.json"), "");
    // A link at the name is not followed, even to a file that could be read.
    ASSERT_EQ(symlink(file.c_str(), link.c_str()), 0);
    EXPECT_EQ(readMetaFile(link), "");
    // A FIFO with no writer: the old reader's open never came back. This one returns at once.
    ASSERT_EQ(mkfifo(fifo.c_str(), 0644), 0);
    EXPECT_EQ(readMetaFile(fifo), "");
    // A FIFO with a writer and data waiting is refused all the same.
    const int wr = open(fifo.c_str(), O_RDWR | O_NONBLOCK);
    ASSERT_GE(wr, 0);
    ASSERT_EQ(write(wr, text.data(), text.size()), (ssize_t)text.size());
    EXPECT_EQ(readMetaFile(fifo), "");
    close(wr);
    ASSERT_EQ(mkdir(sub.c_str(), 0755), 0);
    EXPECT_EQ(readMetaFile(sub), "");
    // At most kMetaMaxBytes of a large file.
    { std::ofstream(big, std::ios::binary) << std::string(mediakeys::kMetaMaxBytes + 4096, 'x'); }
    EXPECT_EQ(readMetaFile(big).size(), mediakeys::kMetaMaxBytes);
    for (const std::string& p : {file, link, fifo, big}) unlink(p.c_str());
    rmdir(sub.c_str());
    rmdir(dir.c_str());
}

// Review round 2, what CU-REVIEW-32 left (CU-REVIEW-47): only the name itself was protected, and
// /data/system is nano's folder, so nano could put a link in place of a folder on the way and take
// root's read to a file of that name anywhere. A link on the way is followed only when no other user
// can have made it or can swap it, as /data (root's link in "/").
TEST(Media, TheMetaFileReaderFollowsNoLinkAnotherUserCanMake) {
    char tmpl[] = "/tmp/btagent-path-XXXXXX";
    ASSERT_NE(mkdtemp(tmpl), nullptr);
    const std::string dir = tmpl;   // the reader's own, 0700, in /tmp (root's and sticky)
    const std::string text = "{\"title\":\"Song\"}";
    const std::string secret = "{\"title\":\"root's file\"}";
    ASSERT_EQ(mkdir((dir + "/real").c_str(), 0755), 0);
    ASSERT_EQ(mkdir((dir + "/real/system").c_str(), 0755), 0);
    { std::ofstream(dir + "/real/system/meta.json", std::ios::binary) << text; }
    ASSERT_EQ(mkdir((dir + "/secret").c_str(), 0700), 0);
    { std::ofstream(dir + "/secret/meta.json", std::ios::binary) << secret; }
    // The reader's own links in its own folder, as /data is root's in "/": followed, absolute or not.
    ASSERT_EQ(symlink((dir + "/real").c_str(), (dir + "/data").c_str()), 0);
    ASSERT_EQ(symlink("real", (dir + "/rel").c_str()), 0);
    EXPECT_EQ(readMetaFile(dir + "/real/system/meta.json"), text);
    EXPECT_EQ(readMetaFile(dir + "/data/system/meta.json"), text);
    EXPECT_EQ(readMetaFile(dir + "/rel/system/meta.json"), text);
    EXPECT_EQ(readMetaFile(dir + "//data/./system/meta.json"), text);
    // A folder anyone can write to and that is not sticky: whoever put a link there may have made it.
    const std::string open = dir + "/open";
    ASSERT_EQ(mkdir(open.c_str(), 0755), 0);
    ASSERT_EQ(chmod(open.c_str(), 0777), 0);
    ASSERT_EQ(symlink((dir + "/secret").c_str(), (open + "/system").c_str()), 0);
    EXPECT_EQ(readMetaFile(open + "/system/meta.json"), "");
    // Reached through a trusted link, the untrusted one is still refused.
    ASSERT_EQ(symlink(open.c_str(), (dir + "/via").c_str()), 0);
    EXPECT_EQ(readMetaFile(dir + "/via/system/meta.json"), "");
    // A sticky folder: only the link's owner (here the reader) or the folder's can swap it.
    const std::string sticky = dir + "/sticky";
    ASSERT_EQ(mkdir(sticky.c_str(), 0755), 0);
    ASSERT_EQ(chmod(sticky.c_str(), 01777), 0);
    ASSERT_EQ(symlink((dir + "/real/system").c_str(), (sticky + "/system").c_str()), 0);
    EXPECT_EQ(readMetaFile(sticky + "/system/meta.json"), text);
    // A file where a folder should be, a loop of links, "..": nothing is read.
    EXPECT_EQ(readMetaFile(dir + "/real/system/meta.json/x"), "");
    ASSERT_EQ(symlink("loop", (dir + "/loop").c_str()), 0);
    EXPECT_EQ(readMetaFile(dir + "/loop/meta.json"), "");
    EXPECT_EQ(readMetaFile(dir + "/real/../real/system/meta.json"), "");
    EXPECT_EQ(readMetaFile(""), "");
    for (const char* p : {"/data", "/rel", "/via", "/loop", "/open/system", "/sticky/system",
                          "/real/system/meta.json", "/secret/meta.json"}) {
        unlink((dir + p).c_str());
    }
    for (const char* p : {"/real/system", "/real", "/secret", "/open", "/sticky"}) rmdir((dir + p).c_str());
    rmdir(dir.c_str());
}

// The case the walk is there for: the agent is root, and user nano owns the folder or the link. Only
// root can set that up, so GitHub runs this program a second time as root (host-tests.yml).
TEST(Media, RootFollowsNoLinkOfAnotherUser) {
    if (geteuid() != 0) GTEST_SKIP() << "needs root";
    char tmpl[] = "/tmp/btagent-root-XXXXXX";
    ASSERT_NE(mkdtemp(tmpl), nullptr);
    const std::string dir = tmpl, real = dir + "/real", folder = dir + "/data", link = folder + "/system";
    const std::string text = "{\"title\":\"Song\"}";
    ASSERT_EQ(mkdir(real.c_str(), 0755), 0);
    { std::ofstream(real + "/meta.json", std::ios::binary) << text; }
    ASSERT_EQ(mkdir(folder.c_str(), 0755), 0);
    ASSERT_EQ(symlink(real.c_str(), link.c_str()), 0);
    EXPECT_EQ(readMetaFile(link + "/meta.json"), text);   // all root's
    // Another user's link, even in a sticky folder of root's.
    ASSERT_EQ(chmod(folder.c_str(), 01777), 0);
    ASSERT_EQ(lchown(link.c_str(), 1000, 1000), 0);
    EXPECT_EQ(readMetaFile(link + "/meta.json"), "");
    // Root's link in a folder another user owns.
    ASSERT_EQ(lchown(link.c_str(), 0, 0), 0);
    ASSERT_EQ(chmod(folder.c_str(), 0755), 0);
    ASSERT_EQ(chown(folder.c_str(), 1000, 1000), 0);
    EXPECT_EQ(readMetaFile(link + "/meta.json"), "");
    // The other user's own folder and file, with no link on the way: read.
    unlink(link.c_str());
    { std::ofstream(folder + "/meta.json", std::ios::binary) << text; }
    ASSERT_EQ(chown((folder + "/meta.json").c_str(), 1000, 1000), 0);
    EXPECT_EQ(readMetaFile(folder + "/meta.json"), text);
    unlink((folder + "/meta.json").c_str());
    unlink((real + "/meta.json").c_str());
    for (const std::string& p : {folder, real, dir}) rmdir(p.c_str());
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

// The player is registered where BlueZ has a media interface, when it is found and when one appears
// (InterfacesAdded), not by asking BlueZ for its objects every two seconds for as long as no
// controller is there (review round 2, B3).
TEST(Media, AControllersMediaInterfaceBringsThePlayer) {
    // A controller appearing: BlueZ names every interface of the new object.
    EXPECT_TRUE(offersPlayer({"org.freedesktop.DBus.Introspectable", "org.bluez.Adapter1", "org.bluez.Media1"}));
    EXPECT_TRUE(offersPlayer({"org.bluez.Media1"}));      // the interface alone, later
    EXPECT_FALSE(offersPlayer({"org.bluez.Adapter1"}));   // no media interface (yet)
    EXPECT_FALSE(offersPlayer({"org.bluez.Device1"}));    // a headphone
    EXPECT_FALSE(offersPlayer({}));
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

// Nano writes a new track's .pos and .dur in one frame and its title from another thread, a moment
// later. The old title went out with the new length and then the new title: two "track changed", and
// a remote still busy with the first is not told of the second (it kept the old title all song long).
TEST(Media, ANewTracksLengthWaitsForItsTitle) {
    Rig r;
    r.play("1", "Song");
    r.now += 5000;
    r.keys.values[mediakeys::kPos] = "0";
    r.keys.values[mediakeys::kDur] = "90";
    r.bridge.keysChanged();
    ASSERT_EQ(r.bus.changes.size(), 2u);
    EXPECT_TRUE(r.bus.changes[1].position);   // back at the start
    EXPECT_FALSE(r.bus.changes[1].metadata);
    EXPECT_EQ(r.bus.states[1].lengthUs, 200000000);
    EXPECT_EQ(r.bridge.nextDeadline(), r.now + MediaBridge::kTitleWaitMs);
    r.now += 40;
    r.play("2", "Other", "90");
    ASSERT_EQ(r.bus.changes.size(), 3u);
    EXPECT_TRUE(r.bus.changes[2].metadata);
    EXPECT_EQ(r.bus.states[2].title, "Other");
    EXPECT_EQ(r.bus.states[2].lengthUs, 90000000);
    EXPECT_EQ(r.bridge.nextDeadline(), -1);
}

// The first track: Nano says "playing, music" before its title is written. The number still is the one
// of "nothing loaded", whose file has no title.
TEST(Media, TheFirstTrackIsToldOnceWithItsTitle) {
    Rig r;
    r.keys.values[mediakeys::kKind] = "none";
    r.keys.values[mediakeys::kState] = "stopped";
    r.keys.values[mediakeys::kMeta] = "1";
    r.bridge.keysChanged();
    r.keys.values[mediakeys::kKind] = "music";
    r.keys.values[mediakeys::kState] = "playing";
    r.bridge.keysChanged();
    r.now += 40;
    r.keys.values[mediakeys::kDur] = "200";   // the song is open
    r.bridge.keysChanged();
    ASSERT_EQ(r.bus.changes.size(), 1u);
    EXPECT_TRUE(r.bus.changes[0].status);
    EXPECT_FALSE(r.bus.changes[0].metadata);
    EXPECT_TRUE(r.reads.empty());
    r.now += 40;
    r.play("2", "Song");
    ASSERT_EQ(r.bus.changes.size(), 2u);
    EXPECT_FALSE(r.bus.changes[1].status);
    EXPECT_TRUE(r.bus.changes[1].metadata);
    EXPECT_EQ(r.bus.states[1].title, "Song");
    EXPECT_EQ(r.bus.states[1].lengthUs, 200000000);
}

// A length found late, or the next track with the same tags: no new number comes, and the length is
// told after the wait.
TEST(Media, ALengthThatComesAloneIsStillTold) {
    Rig r;
    r.play("1", "Film", "0", "stream");
    r.now += 500;
    r.keys.values[mediakeys::kDur] = "5400";
    r.bridge.keysChanged();
    EXPECT_EQ(r.bus.changes.size(), 1u);
    r.now += MediaBridge::kTitleWaitMs - 1;
    r.bridge.tick();
    EXPECT_EQ(r.bus.changes.size(), 1u);
    r.now += 1;
    r.bridge.tick();
    ASSERT_EQ(r.bus.changes.size(), 2u);
    EXPECT_TRUE(r.bus.changes[1].metadata);
    EXPECT_EQ(r.bus.states[1].title, "Film");
    EXPECT_EQ(r.bus.states[1].lengthUs, INT64_C(5400000000));
    EXPECT_EQ(r.reads.size(), 1u);
    EXPECT_EQ(r.bridge.nextDeadline(), -1);
}

// The names as nano/NanoMenuMedia.cpp writes them: the agent has its own copy (nothing of Nano is
// linked), and one that differs, or that is not watched, leaves the remote empty.
TEST(Media, TheKeysNanoWritesAreWatched) {
    std::vector<std::string> watched(std::begin(mediakeys::kWatched), std::end(mediakeys::kWatched));
    EXPECT_EQ(watched, (std::vector<std::string>{"sys.gammaos.nano.media.state", "sys.gammaos.nano.media.kind",
                                                 "sys.gammaos.nano.media.pos", "sys.gammaos.nano.media.dur",
                                                 "sys.gammaos.nano.media.meta"}));
}
