// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Bluetooth media buttons (MediaBridge.h).
#include "core/MediaBridge.h"

#include <cstdlib>
#include <utility>

#include "thimsy/json.h"

namespace thimsy {
namespace btagent {

namespace mediakeys {
const char* const kWatched[5] = {kState, kKind, kPos, kDur, kMeta};
}  // namespace mediakeys

std::string nanoCommand(const std::string& m) {
    if (m == "Play") return "play";
    if (m == "Pause") return "pause";
    if (m == "PlayPause") return "playpause";
    if (m == "Stop") return "stop";
    if (m == "Next") return "next";
    if (m == "Previous") return "prev";
    return "";
}

std::string mprisStatus(const std::string& s) {
    if (s == "playing") return "Playing";
    if (s == "paused") return "Paused";
    return "Stopped";
}

bool parseMeta(const std::string& text, PlayerState* out) {
    thimsy::json::Value v;
    if (!thimsy::json::parse(text, &v) || !v.isObject()) return false;
    out->title = v["title"].asString();
    out->artist = v["artist"].asString();
    out->album = v["album"].asString();
    return true;
}

int64_t secondsUs(const std::string& value) {
    if (value.empty() || value.size() > 9) return 0;
    for (char c : value) {
        if (c < '0' || c > '9') return 0;
    }
    return (int64_t)std::atol(value.c_str()) * 1000000;
}

bool removalDropsPlayer(const std::string& adapter, const std::string& path,
                        const std::vector<std::string>& interfaces) {
    if (adapter.empty() || path != adapter) return false;
    for (const std::string& i : interfaces) {
        if (i == "org.bluez.Adapter1" || i == "org.bluez.Media1") return true;
    }
    return false;
}

MediaBridge::MediaBridge(Keys& keys, MediaBus& bus, std::function<std::string(const std::string&)> readFile,
                         std::function<Ms()> now, std::function<void(const std::string&)> log)
    : keys_(keys), bus_(bus), readFile_(std::move(readFile)), now_(std::move(now)), log_(std::move(log)) {}

bool MediaBridge::method(const std::string& name) {
    const std::string cmd = nanoCommand(name);
    if (cmd.empty()) return false;
    if (!state_.active) {
        if (log_) log_("media: " + name + " with nothing loaded; ignored");
        return true;
    }
    keys_.set(mediakeys::kCommand, cmd);
    return true;
}

void MediaBridge::keysChanged() {
    const Ms now = now_();
    PlayerState next = state_;
    const std::string kind = keys_.get(mediakeys::kKind);
    next.active = !kind.empty() && kind != "none";
    next.status = next.active ? mprisStatus(keys_.get(mediakeys::kState)) : "Stopped";
    next.lengthUs = next.active ? secondsUs(keys_.get(mediakeys::kDur)) : 0;

    const std::string gen = keys_.get(mediakeys::kMeta);
    if (!next.active) {
        next.title.clear();
        next.artist.clear();
        next.album.clear();
    } else if (gen != metaGen_) {
        metaGen_ = gen;
        PlayerState meta;
        const std::string text = readFile_ ? readFile_(mediakeys::kMetaPath) : std::string();
        if (parseMeta(text, &meta)) {
            next.title = meta.title;
            next.artist = meta.artist;
            next.album = meta.album;
        } else {
            // A new track whose file cannot be read: the last track's title is not this one's, so
            // the remote shows none until a generation that can be read.
            next.title.clear();
            next.artist.clear();
            next.album.clear();
            if (log_) log_(std::string("media: cannot read ") + mediakeys::kMetaPath);
        }
    }

    PlayerChange what;
    what.status = next.status != state_.status;
    what.metadata = next.title != state_.title || next.artist != state_.artist || next.album != state_.album ||
                    next.lengthUs != state_.lengthUs;
    const int64_t pos = next.active ? secondsUs(keys_.get(mediakeys::kPos)) : 0;
    int64_t counted = state_.positionUs;
    if (state_.status == "Playing") counted += (now - positionAt_) * 1000;
    const int64_t off = pos > counted ? pos - counted : counted - pos;
    what.position = what.status || what.metadata || off > kSeekToleranceMs * 1000;
    if (what.position) {
        next.positionUs = pos;
        positionAt_ = now;
    }
    state_ = next;
    if (what.any()) bus_.playerChanged(state_, what);
}

}  // namespace btagent
}  // namespace thimsy
