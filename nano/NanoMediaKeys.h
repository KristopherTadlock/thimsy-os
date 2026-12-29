// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// What Nano tells a Bluetooth headphone or car about its player, and how it takes their buttons
// (NanoMenuMedia.cpp, NanoMenuInput.cpp): the parts with no player and no properties in them, for the
// host tests.
#pragma once

#include <cstdint>
#include <string>
#include <utility>

#include "NanoJson.h"

namespace android {
namespace mediakeys {

// Takes the command a button left in its key, "" when there is none. `seen` is the key's serial at the
// last look. It is read before the value: read after the clear, a press that came in between was counted
// as seen, stayed in the key, and the same button did nothing more, as writing a value a key already has
// is no change in another program (Linux). The key is cleared before the command is run, not after, or a
// second press while the first one runs is wiped.
template <class Serial, class Read, class Clear>
std::string takeCommand(uint32_t& seen, Serial serial, Read read, Clear clear) {
    const uint32_t now = serial();
    if (now == seen) return std::string();
    seen = now;
    std::string cmd = read();
    if (!cmd.empty()) clear();
    return cmd;
}

// How long the device stays up with the screen off once its music no longer plays (NanoMenuInput.cpp
// enterDrmSleep, NanoMenuMedia.cpp musicKeepsAwake). The end of the queue lets it sleep soon. A button
// on the remote gives it longer: asleep, the device hears no Play. The time counts from the last button,
// so it ends whatever was pressed.
class SleepHold {
public:
    static constexpr int64_t kQuietMs = 2000;        // more than the gap between two tracks
    static constexpr int64_t kRemoteMs = 120 * 1000;

    void button(int64_t nowMs) {
        mButtonMs = nowMs;
        mButton = true;
    }

    // Each pass of the sleep loop; true: the device may sleep.
    bool over(int64_t nowMs, bool playing) {
        if (playing) {
            mQuiet = false;
            return false;
        }
        if (!mQuiet) {
            mQuiet = true;
            mQuietSinceMs = nowMs;
        }
        return nowMs - mQuietSinceMs >= kQuietMs && (!mButton || nowMs - mButtonMs >= kRemoteMs);
    }

private:
    bool mQuiet = false, mButton = false;
    int64_t mQuietSinceMs = 0, mButtonMs = 0;
};

// Whether Play has to open the station or the song again (NanoMenuMusic.cpp mpAudioCmd): with nothing left
// to play the output starts all the same, and the remote reads "playing" over silence. A station that is
// not playing always does: Stop let it go, and after a Pause it is live again rather than going on with
// what it had stored. Not while it still connects (`opening`), or every press would start that anew.
// `opened`: the player's answers are about this one, no longer about the last. `over`: it is, and the
// song or the station ended or did not open; its output may run on in silence, which still is `playing`.
inline bool playOpensAgain(bool radio, bool opening, bool opened, bool playing, bool over) {
    return over || (radio && !opening && !(opened && playing));
}

// What the player on the screen does with a film or a channel at a remote's button, and at START, which is
// "playpause" (NanoMenuMedia.cpp vidMediaButton).
//   Opening: nothing, as with every button but Back, which cancels. The worker still sets the player up, and
//     a Stop left the mark of a stopped film on one that then ran: a picture without sound.
//   Asking, the "Resume Playback" question: Play answers it with the choice that is lit, as A does. Pause
//     and Stop have nothing to pause, and the place the question is about stays kept.
//   Open: each does what it says.
enum class Film { Opening, Asking, Open };
enum class FilmAct { None, Toggle, Answer, Stop, Next, Prev };

inline FilmAct filmButton(Film film, bool playing, const std::string& cmd) {
    if (film == Film::Opening) return FilmAct::None;
    if (cmd == "next") return FilmAct::Next;
    if (cmd == "prev") return FilmAct::Prev;
    const bool play = cmd == "play", both = cmd == "playpause";
    if (film == Film::Asking) return play || both ? FilmAct::Answer : FilmAct::None;
    if (both || (play && !playing) || (cmd == "pause" && playing)) return FilmAct::Toggle;
    return cmd == "stop" ? FilmAct::Stop : FilmAct::None;
}

// Puts a command in the music worker's queue (NanoMenuMusic.cpp). An open is for another song or station,
// or for this one anew: nothing asked before it counts any more, and an open among that would only be
// waited for. Of seeks in a row the last counts.
template <class Queue, class Req>
void queueCommand(Queue& queue, Req req, bool open, bool seek) {
    if (open) queue.clear();
    if (seek && !queue.empty() && queue.back().cmd == req.cmd) queue.back() = std::move(req);
    else queue.push_back(std::move(req));
}

// Pause and then Play while a station connects ask for it once more (playOpensAgain). Where `done`, the
// open the worker is just through with, was for the same one, that is it: true, `done` has the new open's
// number, and the station is not asked a second time.
template <class Queue, class Req>
bool takeSameOpen(Queue& queue, Req& done) {
    if (queue.empty()) return false;
    const auto& next = queue.front();   // an open is always first (queueCommand)
    if (next.cmd != done.cmd || next.path != done.path || next.radio != done.radio) return false;
    done.id = next.id;
    queue.pop_front();
    return true;
}

// A song's title as Now Playing shows it: the file's tag, else the library's title, else the file's name.
inline std::string songTitle(const std::string& tag, const std::string& library, const std::string& file) {
    if (!tag.empty()) return tag;
    if (!library.empty()) return library;
    const std::string name = file.substr(file.rfind('/') + 1);   // npos + 1 is 0
    const size_t dot = name.rfind('.');
    return dot == std::string::npos || dot == 0 ? name : name.substr(0, dot);
}

// What the remote is told of a track: all of it from one moment, as a remote still busy with one change
// can miss the next (thimsy-btagent's MediaBridge.h).
struct Track {
    std::string title, artist, album;
    double dur = 0.0;   // seconds; 0: none
};

// Makes `t`, which holds what the player says, what the remote is told of a song. False: tell nothing,
// what was told last stands. While the player opens a song (`opened` false), and after one it could not
// open, its tags and length still are those of the song before, but the queue's place has moved on: a
// song without tags then went out by its name with that song's artist and length.
inline bool songTrack(Track& t, bool opened, bool failed, const std::string& library, const std::string& file) {
    if (!opened || failed) return false;
    if (t.title.empty()) t.title = songTitle(t.title, library, file);
    return true;
}

// A station is told at once, by its own name. It has no length: the player's is the last song's until
// the station answers, and for good when it does not.
inline Track stationTrack(const std::string& name, const std::string& group) {
    Track t;
    t.title = name;
    t.artist = group;
    return t;
}

// The metadata file. Valid JSON whatever the tag or file name holds: Linux's reader (thimsy-btagent)
// refuses the whole file for one Latin-1 letter or control character, and the headphone or car then
// shows no title.
inline std::string metaJson(const std::string& title, const std::string& artist, const std::string& album,
                            const std::string& kind, double dur) {
    auto line = [](std::string s) {
        for (char& c : s)
            if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        return njson::Value::makeString(njson::utf8Text(s));
    };
    njson::Value meta = njson::Value::makeObject();
    meta.set("title") = line(title);
    meta.set("artist") = line(artist);
    meta.set("album") = line(album);
    meta.set("kind") = line(kind);
    meta.set("dur") = njson::Value::makeNumber((int)(dur + 0.5));
    return njson::serialize(meta, false);
}

// Puts a new song's file in place of the last one's. Where that fails (the storage is full), the last
// song's file goes: it was read as the new song's, whose length alone was right. What it held is free
// then, so the write is tried once more. False: there is no file, and the remote shows no title.
template <class Write, class Remove>
bool replaceMeta(Write write, Remove remove) {
    if (write()) return true;
    remove();
    return write();
}

}  // namespace mediakeys
}  // namespace android
