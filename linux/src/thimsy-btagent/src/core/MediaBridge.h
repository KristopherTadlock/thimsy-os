// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Bluetooth media buttons (FEATURE-GAPS M-5; DECISIONS.md CU-BT-MEDIA-1): the Linux side of what
// nano-144's NanoMediaBridge does in system_server. Pure: BlueZ is the MediaBus interface
// (io/DbusBus.h on the device, a fake in tests/media_test.cpp), the store is the agent's Keys, the
// file reader and the clock are functions. The main loop's thread calls everything.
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
//     shows no title, artist or album (never the last track's).
//
// BlueZ's AVRCP target talks to a registered MPRIS player (org.bluez.Media1.RegisterPlayer): it
// calls the player's Play, Pause, Stop, Next and Previous for the remote's buttons and shows the
// player's PlaybackStatus, Metadata and Position on it. The bridge is that player: the methods
// become Nano's commands, Nano's keys become the properties. Nothing is forwarded while Nano has
// nothing loaded (kind "none"), as NanoMediaBridge keeps its session inactive then.
//
// Position: BlueZ counts it on from the last value while playing, so the bridge sends it with a
// status or track change, and otherwise only when Nano's .pos is more than kSeekToleranceMs away
// from that count (a seek): Nano's once-a-second .pos never wakes the remote by itself.
#pragma once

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
// BlueZ's ObjectManager said interfaces left the object at path (InterfacesRemoved). True when the
// player registered on the controller `adapter` went with them: the controller itself
// (org.bluez.Adapter1) or its media interface (org.bluez.Media1) left that object. bluetoothd stays
// (no NameOwnerChanged), so the player has to be registered again once a controller is there.
bool removalDropsPlayer(const std::string& adapter, const std::string& path,
                        const std::vector<std::string>& interfaces);

class MediaBridge {
 public:
    static constexpr int64_t kSeekToleranceMs = 2000;

    MediaBridge(Keys& keys, MediaBus& bus, std::function<std::string(const std::string&)> readFile,
                std::function<Ms()> now, std::function<void(const std::string&)> log);

    // A remote's button (BlueZ called the player's method). True when the method is one the player
    // offers (the call is answered with success, even when nothing is loaded and nothing is sent);
    // false for one it does not (the call gets NotSupported).
    bool method(const std::string& name);
    // Nano's keys may have changed: reads them, and tells the bus what changed.
    void keysChanged();
    const PlayerState& state() const { return state_; }

 private:
    Keys& keys_;
    MediaBus& bus_;
    std::function<std::string(const std::string&)> readFile_;
    std::function<Ms()> now_;
    std::function<void(const std::string&)> log_;
    PlayerState state_;
    std::string metaGen_;         // the .meta generation last read
    Ms positionAt_ = 0;           // when state_.positionUs was sent
};

}  // namespace btagent
}  // namespace thimsy
