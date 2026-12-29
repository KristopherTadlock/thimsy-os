// The Bluetooth remote's side of Nano's player (NanoMediaKeys.h): a button's command is taken once and
// none is lost, a pause with the screen off can be taken back, Play opens a stopped station again, a song
// without tags has a title, and the metadata file is valid JSON whatever a tag holds.

#include <gtest/gtest.h>

#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "NanoJson.h"
#include "NanoMediaKeys.h"

using namespace android;
using mediakeys::Film;
using mediakeys::FilmAct;

namespace {

// The command key as Linux's store has it: writing the value it already holds is no change.
struct Key {
    std::string value;
    uint32_t serial = 1;
    std::function<void()> onClear;   // what happens while Nano clears the key
    void set(const std::string& v) {
        if (v == value) return;
        value = v;
        serial++;
    }
    std::string take(uint32_t& seen) {
        return mediakeys::takeCommand(seen, [this] { return serial; }, [this] { return value; }, [this] {
            set("");
            const std::function<void()> then = onClear;
            onClear = nullptr;   // once
            if (then) then();
        });
    }
};

}  // namespace

TEST(MediaKeys, ACommandIsTakenOnce) {
    Key k;
    uint32_t seen = 0;
    EXPECT_EQ(k.take(seen), "");
    k.set("next");
    EXPECT_EQ(k.take(seen), "next");
    EXPECT_EQ(k.value, "");
    EXPECT_EQ(k.take(seen), "");
    k.set("next");
    EXPECT_EQ(k.take(seen), "next");
}

// The press was left in the key, counted as seen, and Next did nothing until another button was pressed.
TEST(MediaKeys, APressWhileTheKeyIsClearedIsTheNextCommand) {
    Key k;
    uint32_t seen = 0;
    k.set("next");
    k.onClear = [&k] { k.set("next"); };
    EXPECT_EQ(k.take(seen), "next");
    EXPECT_EQ(k.take(seen), "next");
    EXPECT_EQ(k.take(seen), "");
    k.set("next");
    EXPECT_EQ(k.take(seen), "next");
}

// The sleep loop with music (enterDrmSleep): a pass every 250 ms takes the remote's button and asks
// whether the device may sleep. `asleepAt` is when it did; from there nobody reads the key.
namespace {
struct ScreenOff {
    Key key;
    uint32_t seen = 0;
    bool playing = true;
    int64_t now = 0, asleepAt = -1;
    mediakeys::SleepHold hold;
    std::vector<std::string> ran;
    void run(int64_t ms) {
        for (const int64_t end = now + ms; now < end && asleepAt < 0; now += 250) {
            const std::string cmd = key.take(seen);
            if (!cmd.empty()) {
                hold.button(now);
                ran.push_back(cmd);
                if (cmd == "play") playing = true;
                if (cmd == "pause" || cmd == "stop") playing = false;
            }
            if (hold.over(now, playing)) asleepAt = now;
        }
    }
};
}  // namespace

TEST(MediaKeys, WithTheScreenOffAPausedSongGoesOnAMinuteLater) {
    ScreenOff s;
    s.run(60 * 1000);
    s.key.set("pause");
    s.run(60 * 1000);
    EXPECT_FALSE(s.playing);
    s.key.set("play");
    s.run(3600 * 1000);
    EXPECT_TRUE(s.playing);
    EXPECT_EQ(s.asleepAt, -1);
    EXPECT_EQ(s.ran, (std::vector<std::string>{"pause", "play"}));
}

// Stop too: the player is then stopped, not paused, and the device stayed up for good.
TEST(MediaKeys, WithTheScreenOffAPauseOrAStopLetsTheDeviceSleepInTheEnd) {
    for (const char* button : {"pause", "stop"}) {
        ScreenOff s;
        s.run(10 * 1000);
        s.key.set(button);
        s.run(3600 * 1000);
        EXPECT_EQ(s.asleepAt, 10 * 1000 + mediakeys::SleepHold::kRemoteMs) << button;
    }
}

TEST(MediaKeys, WithTheScreenOffTheEndOfTheQueueLetsTheDeviceSleepSoon) {
    ScreenOff s;
    s.run(10 * 1000);
    s.playing = false;
    s.run(3600 * 1000);
    EXPECT_EQ(s.asleepAt, 10 * 1000 + mediakeys::SleepHold::kQuietMs);
}

// A button long ago does not count, and neither does the moment between two tracks.
TEST(MediaKeys, WithTheScreenOffAGapBetweenTracksIsNoEnd) {
    ScreenOff s;
    s.key.set("next");
    s.run(600 * 1000);
    for (int i = 0; i < 5; i++) {
        s.playing = false;
        s.run(1500);
        s.playing = true;
        s.run(250);
    }
    EXPECT_EQ(s.asleepAt, -1);
    const int64_t ended = s.now;
    s.playing = false;
    s.run(60 * 1000);
    EXPECT_EQ(s.asleepAt, ended + mediakeys::SleepHold::kQuietMs);
}

// Next, Stop, Play on a station: Play started an output with nothing to play.
TEST(MediaKeys, PlayOpensAStationAgainOnceItWasStoppedOrPaused) {
    EXPECT_TRUE(mediakeys::playOpensAgain(true, false, true, false, false));
    // Stopped while it connects: the output still runs for the station before it.
    EXPECT_TRUE(mediakeys::playOpensAgain(true, false, false, true, false));
    EXPECT_TRUE(mediakeys::playOpensAgain(true, false, false, false, false));
}

// The stream ended behind an app, or the station gave no sound: the output runs on, in silence.
TEST(MediaKeys, PlayOpensAStationAgainThatEndedOrDidNotOpen) {
    EXPECT_TRUE(mediakeys::playOpensAgain(true, false, true, true, true));
    EXPECT_TRUE(mediakeys::playOpensAgain(true, true, true, true, true));   // no tick since it failed
}

TEST(MediaKeys, PlayLeavesAStationAloneThatPlaysOrConnects) {
    EXPECT_FALSE(mediakeys::playOpensAgain(true, false, true, true, false));
    EXPECT_FALSE(mediakeys::playOpensAgain(true, true, false, false, false));
    EXPECT_FALSE(mediakeys::playOpensAgain(true, true, true, false, false));   // connects on its own thread
}

TEST(MediaKeys, PlayOpensASongAgainOnlyOnceItIsOver) {
    EXPECT_TRUE(mediakeys::playOpensAgain(false, false, true, false, true));
    EXPECT_FALSE(mediakeys::playOpensAgain(false, false, true, false, false));   // paused: it goes on
    EXPECT_FALSE(mediakeys::playOpensAgain(false, true, false, false, false));   // it still opens
}

// The music worker (mpAudioWorker): it takes a command, and more come while it runs one.
namespace {
enum class Cmd { Play, Pause, Seek, Open };
struct Req {
    Cmd cmd = Cmd::Play;
    double arg = 0.0;
    std::string path;
    bool radio = false;
    int id = 0;
};
struct Worker {
    std::deque<Req> queue;
    int lastId = 0;
    void ask(Cmd cmd, const std::string& path = "", double arg = 0.0) {
        if (cmd == Cmd::Open) lastId++;
        mediakeys::queueCommand(queue, Req{cmd, arg, path, !path.empty(), lastId}, cmd == Cmd::Open, cmd == Cmd::Seek);
    }
    Req take() {
        Req r = queue.front();
        queue.pop_front();
        return r;
    }
};
}  // namespace

TEST(MediaKeys, PauseAndPlayWhileAStationConnectsDoNotAskItASecondTime) {
    Worker w;
    w.ask(Cmd::Open, "http://a");
    Req running = w.take();
    for (int i = 0; i < 3; i++) {
        w.ask(Cmd::Pause);
        w.ask(Cmd::Open, "http://a");
    }
    EXPECT_EQ(w.queue.size(), 1u);
    EXPECT_TRUE(mediakeys::takeSameOpen(w.queue, running));
    EXPECT_EQ(running.id, w.lastId);   // or the player would wait for it for good
    EXPECT_TRUE(w.queue.empty());
}

TEST(MediaKeys, TheNextStationDoesNotWaitForTheOnesSkipped) {
    Worker w;
    w.ask(Cmd::Open, "http://a");
    Req running = w.take();
    w.ask(Cmd::Pause);
    w.ask(Cmd::Open, "http://a");
    w.ask(Cmd::Pause);
    w.ask(Cmd::Open, "http://b");
    EXPECT_FALSE(mediakeys::takeSameOpen(w.queue, running));
    EXPECT_EQ(running.id, 1);
    ASSERT_EQ(w.queue.size(), 1u);
    EXPECT_EQ(w.queue.front().path, "http://b");
    EXPECT_EQ(w.queue.front().id, w.lastId);
}

TEST(MediaKeys, APauseWhileAStationConnectsStaysInTheQueue) {
    Worker w;
    w.ask(Cmd::Open, "http://a");
    Req running = w.take();
    EXPECT_FALSE(mediakeys::takeSameOpen(w.queue, running));
    w.ask(Cmd::Pause);
    EXPECT_FALSE(mediakeys::takeSameOpen(w.queue, running));
    ASSERT_EQ(w.queue.size(), 1u);
    EXPECT_EQ(w.queue.front().cmd, Cmd::Pause);
}

TEST(MediaKeys, OfSeeksInARowTheLastCounts) {
    Worker w;
    w.ask(Cmd::Seek, "", 10.0);
    w.ask(Cmd::Seek, "", 20.0);
    w.ask(Cmd::Pause);
    w.ask(Cmd::Seek, "", 30.0);
    ASSERT_EQ(w.queue.size(), 3u);
    EXPECT_EQ(w.queue[0].arg, 20.0);
    EXPECT_EQ(w.queue[2].arg, 30.0);
}

TEST(MediaKeys, ASongWithoutTagsHasATitle) {
    EXPECT_EQ(mediakeys::songTitle("Tag", "Library", "/sdcard/Music/a.mp3"), "Tag");
    EXPECT_EQ(mediakeys::songTitle("", "Library", "/sdcard/Music/a.mp3"), "Library");
    EXPECT_EQ(mediakeys::songTitle("", "", "/sdcard/Music/01. Intro.mp3"), "01. Intro");
    EXPECT_EQ(mediakeys::songTitle("", "", "noext"), "noext");
    EXPECT_EQ(mediakeys::songTitle("", "", ""), "");
}

// Nano's player going from song to song: the queue's place moves at once, the tags and the length when
// the audio worker has opened the file. `told` is each change of what the remote is told.
namespace {
struct Player {
    mediakeys::Track meta;
    std::string file;
    bool opened = true, failed = false;
    std::vector<std::string> told;
    void look() {
        mediakeys::Track t = meta;
        if (!mediakeys::songTrack(t, opened, failed, "", file)) return;
        const std::string now = t.title + "|" + t.artist + "|" + std::to_string((int)t.dur);
        if (told.empty() || told.back() != now) told.push_back(now);
    }
    void step(const std::string& f) { file = f; opened = false; failed = false; look(); }
    void done(const std::string& title, const std::string& artist, double dur) {
        meta.title = title;
        meta.artist = artist;
        meta.dur = dur;
        look();   // open() has the tags a moment before the worker says it is through
        opened = true;
        look();
    }
    void fail() { opened = true; failed = true; look(); }   // the last song's tags stay
};
}  // namespace

TEST(MediaKeys, ASongWithoutTagsIsToldWithItsOwnLength) {
    Player p;
    p.step("/sdcard/Music/a.mp3");
    p.done("", "", 200);
    p.step("/sdcard/Music/b.mp3");
    p.done("", "", 90);
    p.step("/sdcard/Music/c.mp3");
    p.done("C", "Al", 60);
    p.step("/sdcard/Music/d.mp3");
    p.done("", "", 30);
    EXPECT_EQ(p.told, (std::vector<std::string>{"a||200", "b||90", "C|Al|60", "d||30"}));
}

// The player's tags are those of the last session's song until the first one of this session is open.
TEST(MediaKeys, TheFirstSongIsNotToldAsTheLastSessions) {
    Player p;
    p.meta.title = "Old";
    p.meta.dur = 200;
    p.step("/sdcard/Music/a.mp3");
    EXPECT_TRUE(p.told.empty());
    p.done("", "", 90);
    EXPECT_EQ(p.told, (std::vector<std::string>{"a||90"}));
}

TEST(MediaKeys, ASongThatDoesNotOpenIsNotToldWithTheLastOnesLength) {
    Player p;
    p.step("/sdcard/Music/a.mp3");
    p.done("", "", 200);
    p.step("/sdcard/Music/broken.mp3");
    p.fail();
    p.step("/sdcard/Music/c.mp3");
    p.done("", "", 90);
    EXPECT_EQ(p.told, (std::vector<std::string>{"a||200", "c||90"}));
}

TEST(MediaKeys, AStationHasItsNameAndNoLength) {
    const mediakeys::Track t = mediakeys::stationTrack("Radio One", "Jazz");
    EXPECT_EQ(t.title, "Radio One");
    EXPECT_EQ(t.artist, "Jazz");
    EXPECT_EQ(t.album, "");
    EXPECT_EQ(t.dur, 0.0);
}

// The storage the metadata file is on, with `space` for that many files: a new one is written beside
// the old one, which goes only when the new one is whole (NanoAtomicFile.h).
namespace {
struct Storage {
    int space = 2;
    std::string file;
    int writes = 0;
    bool put(const std::string& text) {
        return mediakeys::replaceMeta(
            [&] {
                writes++;
                if (space < (file.empty() ? 1 : 2)) return false;
                file = text;
                return true;
            },
            [&] { file.clear(); });
    }
};
}  // namespace

TEST(MediaKeys, ASongsFileIsWrittenOnceWhereThereIsRoom) {
    Storage s;
    EXPECT_TRUE(s.put("one"));
    EXPECT_TRUE(s.put("two"));
    EXPECT_EQ(s.file, "two");
    EXPECT_EQ(s.writes, 2);
}

TEST(MediaKeys, OnAFullStorageTheNewSongTakesTheLastOnesPlace) {
    Storage s;
    EXPECT_TRUE(s.put("one"));
    s.space = 1;
    EXPECT_TRUE(s.put("two"));
    EXPECT_EQ(s.file, "two");
}

// Stop on the remote while a film opened: it then played without sound, and its kept place was gone.
TEST(MediaKeys, WhileAFilmOpensNoButtonOfARemoteReachesIt) {
    for (const char* cmd : {"play", "pause", "playpause", "stop", "next", "prev"})
        for (bool playing : {false, true})
            EXPECT_EQ(mediakeys::filmButton(Film::Opening, playing, cmd), FilmAct::None) << cmd;
}

// The remote reads "paused" at the "Resume Playback" question, so Play is what is pressed: the film ran
// from the start behind the question. START did the same.
TEST(MediaKeys, PlayAndStartAnswerTheResumeQuestion) {
    EXPECT_EQ(mediakeys::filmButton(Film::Asking, false, "play"), FilmAct::Answer);
    EXPECT_EQ(mediakeys::filmButton(Film::Asking, false, "playpause"), FilmAct::Answer);
}

// Stop at the question cleared the place it asks about, and the answer played without sound.
TEST(MediaKeys, PauseAndStopLeaveTheResumeQuestionUp) {
    EXPECT_EQ(mediakeys::filmButton(Film::Asking, false, "pause"), FilmAct::None);
    EXPECT_EQ(mediakeys::filmButton(Film::Asking, false, "stop"), FilmAct::None);
}

TEST(MediaKeys, NextAndPreviousGoOnToAnotherFilmFromTheResumeQuestion) {
    EXPECT_EQ(mediakeys::filmButton(Film::Asking, false, "next"), FilmAct::Next);
    EXPECT_EQ(mediakeys::filmButton(Film::Asking, false, "prev"), FilmAct::Prev);
}

TEST(MediaKeys, AnOpenFilmDoesWhatTheButtonSays) {
    EXPECT_EQ(mediakeys::filmButton(Film::Open, false, "play"), FilmAct::Toggle);
    EXPECT_EQ(mediakeys::filmButton(Film::Open, true, "play"), FilmAct::None);     // plays already
    EXPECT_EQ(mediakeys::filmButton(Film::Open, true, "pause"), FilmAct::Toggle);
    EXPECT_EQ(mediakeys::filmButton(Film::Open, false, "pause"), FilmAct::None);
    for (bool playing : {false, true}) {
        EXPECT_EQ(mediakeys::filmButton(Film::Open, playing, "playpause"), FilmAct::Toggle);
        EXPECT_EQ(mediakeys::filmButton(Film::Open, playing, "stop"), FilmAct::Stop);
        EXPECT_EQ(mediakeys::filmButton(Film::Open, playing, "next"), FilmAct::Next);
        EXPECT_EQ(mediakeys::filmButton(Film::Open, playing, "prev"), FilmAct::Prev);
        EXPECT_EQ(mediakeys::filmButton(Film::Open, playing, "rewind"), FilmAct::None);   // not one of the bridge's
    }
}

// The last song's file stayed, and the remote showed its title for every song after it.
TEST(MediaKeys, ASongWhoseFileCannotBeWrittenLeavesNoneOfTheLastOne) {
    Storage s;
    EXPECT_TRUE(s.put("one"));
    s.space = 0;
    EXPECT_FALSE(s.put("two"));
    EXPECT_EQ(s.file, "");
    s.space = 2;
    EXPECT_TRUE(s.put("three"));
    EXPECT_EQ(s.file, "three");
}

TEST(MediaKeys, TheMetadataFileIsValidWhateverATagHolds) {
    const std::string text = mediakeys::metaJson("A \"B\" \\ C\x01", "Beyonc\xe9", "Line\none", "music", 61.4);
    njson::Value v;
    ASSERT_TRUE(njson::parse(text, &v)) << text;
    EXPECT_EQ(v.getString("title"), "A \"B\" \\ C\x01");
    EXPECT_NE(text.find("C\\u0001"), std::string::npos) << text;   // never raw: Linux's reader refuses it
    EXPECT_EQ(v.getString("artist"), "Beyonc\xEF\xBF\xBD");
    EXPECT_EQ(v.getString("album"), "Line one");
    EXPECT_EQ(v.getString("kind"), "music");
    EXPECT_NE(text.find("\"dur\":61"), std::string::npos) << text;
}
