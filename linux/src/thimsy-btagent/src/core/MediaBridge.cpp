// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Bluetooth media buttons (MediaBridge.h).
#include "core/MediaBridge.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <utility>
#include <vector>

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

namespace {

// Splits a path into its parts; "" and "." are dropped.
void splitPath(const std::string& path, std::vector<std::string>* parts) {
    size_t i = 0;
    while (i <= path.size()) {
        size_t j = path.find('/', i);
        if (j == std::string::npos) j = path.size();
        std::string part = path.substr(i, j - i);
        if (!part.empty() && part != ".") parts->push_back(part);
        i = j + 1;
    }
}

bool trustedOwner(uid_t uid) { return uid == 0 || uid == geteuid(); }

// A link in the folder dirFd is followed only when no other user can have made it or can swap it:
// the link is root's (or the reader's own) and so is the folder, which no one else can write to or
// which is sticky (where only an entry's owner or the folder's can rename or remove the entry).
bool linkIsTrusted(int dirFd, const struct stat& link) {
    struct stat dir;
    if (fstat(dirFd, &dir) != 0) return false;
    if (!trustedOwner(link.st_uid) || !trustedOwner(dir.st_uid)) return false;
    return (dir.st_mode & (S_IWGRP | S_IWOTH)) == 0 || (dir.st_mode & S_ISVTX) != 0;
}

int openStart(bool absolute) {
    return ::open(absolute ? "/" : ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
}

}  // namespace

std::string readMetaFile(const std::string& path) {
    // The path is walked one part at a time from "/", each folder opened with O_NOFOLLOW (CU-REVIEW-47):
    // a folder on the way that user nano can replace (/data/system is nano's) is not followed when it
    // has become a link. A link on the way is followed only when no other user can have put it there
    // (linkIsTrusted: /data, root's link in "/"), and at most kMaxLinks of them.
    if (path.empty()) return "";
    constexpr int kMaxLinks = 8;
    std::vector<std::string> rest;
    splitPath(path, &rest);
    if (rest.empty()) return "";
    std::reverse(rest.begin(), rest.end());  // the next part at the back
    int dirFd = openStart(path[0] == '/');
    if (dirFd < 0) return "";
    int links = 0;
    while (rest.size() > 1) {
        const std::string part = rest.back();
        rest.pop_back();
        if (part == "..") {  // not needed by any path it is given; refused rather than walked
            ::close(dirFd);
            return "";
        }
        struct stat st;
        if (fstatat(dirFd, part.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
            ::close(dirFd);
            return "";
        }
        if (S_ISLNK(st.st_mode)) {
            if (++links > kMaxLinks || !linkIsTrusted(dirFd, st)) {
                ::close(dirFd);
                return "";
            }
            std::string target(4096, '\0');
            const ssize_t n = readlinkat(dirFd, part.c_str(), &target[0], target.size());
            if (n <= 0 || (size_t)n >= target.size()) {
                ::close(dirFd);
                return "";
            }
            target.resize((size_t)n);
            std::vector<std::string> more;
            splitPath(target, &more);
            for (auto it = more.rbegin(); it != more.rend(); ++it) rest.push_back(*it);
            if (target[0] == '/') {
                ::close(dirFd);
                dirFd = openStart(true);
                if (dirFd < 0) return "";
            }
            if (rest.empty()) {  // a link to "/" as the file's folder's last part: nothing is left to read
                ::close(dirFd);
                return "";
            }
            continue;
        }
        const int next = ::openat(dirFd, part.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        ::close(dirFd);
        if (next < 0) return "";  // not a folder, or a link put there since the look above
        dirFd = next;
    }
    // O_NONBLOCK: a FIFO or a device opens at once (and is refused below) instead of waiting for
    // its other end; O_NOFOLLOW: not through a link at the name.
    const int fd = ::openat(dirFd, rest.back().c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);
    ::close(dirFd);
    if (fd < 0) return "";
    std::string out;
    struct stat st;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
        out.resize(mediakeys::kMetaMaxBytes);
        size_t n = 0;
        while (n < out.size()) {
            const ssize_t r = ::read(fd, &out[n], out.size() - n);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) break;
            n += (size_t)r;
        }
        out.resize(n);
    }
    ::close(fd);
    return out;
}

bool offersPlayer(const std::vector<std::string>& interfaces) {
    return std::find(interfaces.begin(), interfaces.end(), "org.bluez.Media1") != interfaces.end();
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

PlayerState MediaBridge::stateNow() const {
    PlayerState s = state_;
    if (s.status == "Playing") {
        const Ms since = now_() - positionAt_;
        if (since > 0) s.positionUs += since * 1000;
        if (s.lengthUs > 0 && s.positionUs > s.lengthUs) s.positionUs = s.lengthUs;
    }
    return s;
}

void MediaBridge::keysChanged() {
    const Ms now = now_();
    PlayerState next = state_;
    const std::string kind = keys_.get(mediakeys::kKind);
    next.active = !kind.empty() && kind != "none";
    next.status = next.active ? mprisStatus(keys_.get(mediakeys::kState)) : "Stopped";
    const int64_t length = next.active ? secondsUs(keys_.get(mediakeys::kDur)) : 0;

    const std::string gen = keys_.get(mediakeys::kMeta);
    const bool newGen = gen != metaGen_;
    // Something of a new track is here and its generation is not: the title is still being written.
    bool wait = next.active && !newGen && (!metaRead_ || length != state_.lengthUs);
    if (wait && titleDue_ < 0) titleDue_ = now + kTitleWaitMs;
    if (wait && now >= titleDue_) wait = false;
    if (!wait) {
        titleDue_ = -1;
        next.lengthUs = length;
    }
    if (!next.active) {
        next.title.clear();
        next.artist.clear();
        next.album.clear();
        // Nano's generation counts from 1 again in its next process (it exits at each game launch):
        // the next track's number may be one read before, so its file is read whatever the number.
        metaGen_ = gen;
        metaRead_ = false;
    } else if (!wait && (newGen || !metaRead_)) {
        metaGen_ = gen;
        metaRead_ = true;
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

void MediaBridge::tick() {
    if (titleDue_ >= 0 && now_() >= titleDue_) keysChanged();
}

}  // namespace btagent
}  // namespace thimsy
