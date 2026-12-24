// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Bluetooth media buttons (FEATURE-GAPS M-5; DECISIONS.md CU-BT-MEDIA-1): the Linux side of what
// nano-144's NanoMediaBridge does in system_server. Pure: BlueZ is the MediaBus interface
// (io/DbusBus.h on the device, a fake in tests/media_test.cpp), the store is the agent's Keys, the
// file reader and the clock are functions. The main loop's thread calls everything. (The one
// function here that touches a file is readMetaFile, the reader the daemon passes in.)
//
// Nano's side is shared code (NanoMenuMedia.cpp) and unchanged; the key formats here are written
// from its documented behaviour, nothing of Nano is copied or linked:
//   - a headphone's or car's button: the bridge writes one transport command to
//     sys.gammaos.nano.media ("play", "pause", "playpause", "stop", "next", "prev"); Nano runs it
//     on the video player when one is up, else on the music or radio queue, and clears the key;
//   - Nano publishes its player: sys.gammaos.nano.media.state ("playing", "paused", "stopped"),
//     .kind ("music", "radio", "video", "stream", "none"), .pos and .dur (whole seconds), and on a
//     track change writes /data/system/nano_media_meta.json ({"title", "artist", "album", "kind",
//     "dur"}) and then bumps .meta, a generation number. A generation whose file cannot be read
//     shows no title, artist or album (never the last track's). The number counts from 1 again in
//     every Nano process, and Nano exits at each game launch, so the bridge forgets the one it read
//     whenever the player has nothing loaded: the first track after a game may carry a number seen
//     before, and its file is read all the same (after kTitleWaitMs, if the number never moves).
//   - the file is written by a thread of Nano's own, so .state, .kind, .pos and .dur of a new track
//     come first and its .meta some milliseconds later, longer on a busy card. The remote is told a
//     track's title and length together: BlueZ tells it "track changed" for each Metadata, and a
//     remote that is still asking about the first one is not told of the second, so the old title with
//     the new length could stay for the whole song. A length that comes alone waits for the title, at
//     most kTitleWaitMs (it may be a length found late, or the next track may have the same tags).
//
// BlueZ's AVRCP target talks to a registered MPRIS player (org.bluez.Media1.RegisterPlayer): it
// calls the player's Play, Pause, Stop, Next and Previous for the remote's buttons and shows the
// player's PlaybackStatus, Metadata and Position on it. The bridge is that player: the methods
// become Nano's commands, Nano's keys become the properties. Nothing is forwarded while Nano has
// nothing loaded (kind "none"), as NanoMediaBridge keeps its session inactive then.
//
// Position: BlueZ counts it on from the last value while playing, so the bridge sends it with a
// status or track change, and otherwise only when Nano's .pos is more than kSeekToleranceMs away
// from that count (a seek): Nano's once-a-second .pos never wakes the remote by itself. What BlueZ
// asks for itself (the registration's properties, Properties.Get and GetAll) gets the position as
// it is now, counted on the same way (stateNow): the value last sent would leave the remote behind
// by however long ago that was.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/Agent.h"

namespace thimsy {
namespace btagent {

namespace mediakeys {
constexpr const char* kCommand = "sys.gammaos.nano.media";
constexpr const char* kState = "sys.gammaos.nano.media.state";
constexpr const char* kKind = "sys.gammaos.nano.media.kind";
constexpr const char* kPos = "sys.gammaos.nano.media.pos";
constexpr const char* kDur = "sys.gammaos.nano.media.dur";
constexpr const char* kMeta = "sys.gammaos.nano.media.meta";
// The metadata file Nano writes (through /data, the link to the card's writable tree, I14).
constexpr const char* kMetaPath = "/data/system/nano_media_meta.json";
// The most of it that is read (readMetaFile): Nano's own file is a few hundred bytes.
constexpr size_t kMetaMaxBytes = 64 * 1024;
// The keys the main loop watches (.pos included, for a seek).
extern const char* const kWatched[5];
}  // namespace mediakeys

// The MPRIS player BlueZ sees.
struct PlayerState {
    bool active = false;          // Nano has something loaded (kind other than "none")
    std::string status = "Stopped";   // MPRIS PlaybackStatus: "Playing", "Paused", "Stopped"
    std::string title;
    std::string artist;           // one artist (MPRIS's xesam:artist holds it as a one-element list)
    std::string album;
    int64_t lengthUs = 0;         // mpris:length
    int64_t positionUs = 0;       // Position, as last sent
};

// What changed, for PropertiesChanged.
struct PlayerChange {
    bool status = false;
    bool metadata = false;
    bool position = false;
    bool any() const { return status || metadata || position; }
};

class MediaBus {
 public:
    virtual ~MediaBus() = default;
    // The player's properties changed (sent as org.freedesktop.DBus.Properties.PropertiesChanged
    // once BlueZ has the player).
    virtual void playerChanged(const PlayerState& state, const PlayerChange& what) = 0;
};

// MPRIS method name -> Nano's command; "" when the method is not one Nano runs (Seek,
// SetPosition, OpenUri).
std::string nanoCommand(const std::string& mprisMethod);
// Nano's state -> MPRIS PlaybackStatus.
std::string mprisStatus(const std::string& nanoState);
// Nano's metadata file -> title, artist and album of *out. False (and *out untouched) when the text
// is not a JSON object.
bool parseMeta(const std::string& text, PlayerState* out);
// A whole-second key ("12") -> microseconds; 0 for anything else.
int64_t secondsUs(const std::string& value);
// Nano's metadata file for the bridge's reader: at most kMetaMaxBytes of a regular file; "" for
// anything else. The agent is root and the file's folder is user nano's, so the name is not trusted:
// it is opened without waiting (a FIFO put there would otherwise stop the agent's one thread, pairing
// and the media buttons with it, until Bluetooth restarts) and not through a link at the name, and
// only a regular file is read. The folders on the way are opened one by one without following a
// link, except a link that only root (or the reader) can have made and can change, such as /data
// (CU-REVIEW-47): nano's /data/system replaced by a link does not take root's read elsewhere.
std::string readMetaFile(const std::string& path);
// The interfaces of an object BlueZ has, or those that came to one (ObjectManager's InterfacesAdded).
// True when the player is to be registered there: it has the media interface (org.bluez.Media1),
// which only a controller has. Every controller that has it gets the player, as BlueZ keeps players
// for each apart: headphones on a USB stick see only the stick's. The signal, not a timer, is what
// brings the registration when a controller appears after the agent started or comes back after it
// went (BlueZ dropped the player with it).
bool offersPlayer(const std::vector<std::string>& interfaces);

class MediaBridge {
 public:
    static constexpr int64_t kSeekToleranceMs = 2000;
    static constexpr Ms kTitleWaitMs = 1000;

    MediaBridge(Keys& keys, MediaBus& bus, std::function<std::string(const std::string&)> readFile,
                std::function<Ms()> now, std::function<void(const std::string&)> log);

    // A remote's button (BlueZ called the player's method). True when the method is one the player
    // offers (the call is answered with success, even when nothing is loaded and nothing is sent);
    // false for one it does not (the call gets NotSupported).
    bool method(const std::string& name);
    // Nano's keys may have changed: reads them, and tells the bus what changed.
    void keysChanged();
    // When tick() has something to do (a length whose title has not come); -1 for never.
    Ms nextDeadline() const { return titleDue_; }
    void tick();
    // The player as last told to the bus (its position as last sent).
    const PlayerState& state() const { return state_; }
    // The same with the position as it is now: counted on from the last one sent while playing, as
    // BlueZ counts it, and no further than the track's length. For what BlueZ asks for itself.
    PlayerState stateNow() const;

 private:
    Keys& keys_;
    MediaBus& bus_;
    std::function<std::string(const std::string&)> readFile_;
    std::function<Ms()> now_;
    std::function<void(const std::string&)> log_;
    PlayerState state_;
    std::string metaGen_;         // .meta as last read, or as it stands while nothing is loaded
    bool metaRead_ = false;       // metaGen_'s file was read for what is loaded now
    Ms titleDue_ = -1;            // when the wait for a new track's generation ends; -1: none
    Ms positionAt_ = 0;           // when state_.positionUs was sent
};

}  // namespace btagent
}  // namespace thimsy
