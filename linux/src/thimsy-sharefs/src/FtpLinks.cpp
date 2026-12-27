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

#include "FtpLinks.h"

#include "Url.h"

namespace thimsysharefs {

namespace {

// Whether the folder outer is inner, or holds it (both the server's).
bool holds(const std::string& outer, const std::string& inner) {
    if (outer == inner || outer == "/") return true;
    return inner.size() > outer.size() && inner.compare(0, outer.size(), outer) == 0 && inner[outer.size()] == '/';
}

}  // namespace

std::string pwdFolder(const std::string& replies) {
    size_t line = std::string::npos;
    for (size_t at = replies.find("257 "); at != std::string::npos; at = replies.find("257 ", at + 1)) {
        if (at == 0 || replies[at - 1] == '\n') line = at;
    }
    if (line == std::string::npos) return "";
    const size_t end = replies.find_first_of("\r\n", line);
    const std::string reply = replies.substr(line, end == std::string::npos ? end : end - line);
    const size_t open = reply.find('"');
    if (open == std::string::npos) return "";
    std::string folder;
    bool closed = false;
    for (size_t i = open + 1; i < reply.size() && !closed; i++) {
        if (reply[i] != '"') {
            folder.push_back(reply[i]);
        } else if (i + 1 < reply.size() && reply[i + 1] == '"') {
            folder.push_back('"');
            i++;
        } else {
            closed = true;
        }
    }
    if (!closed || folder.empty() || folder[0] != '/') return "";
    while (folder.size() > 1 && folder.back() == '/') folder.pop_back();
    return folder;
}

std::string FtpLinks::placeOf(const std::string& path) const {
    std::string rest;
    std::string place = base_;
    for (std::string p = path; p != "/"; p = parentPath(p)) {
        const auto it = places_.find(p);
        if (it != places_.end()) {
            place = it->second;
            break;
        }
        rest = "/" + baseName(p) + rest;
    }
    if (place == "/") place.clear();
    place += rest;
    return place.empty() ? std::string("/") : place;
}

bool FtpLinks::throughALink(const std::string& path) const {
    for (std::string p = path; p != "/"; p = parentPath(p)) {
        if (places_.count(p) != 0) return true;
    }
    return false;
}

bool FtpLinks::follow(const std::string& dir, const std::string& name, const std::string& place) {
    const std::string link = childPath(dir, name);
    places_.erase(link);
    if (base_.empty() || place.empty()) return false;
    for (std::string p = dir;; p = parentPath(p)) {
        if (holds(place, placeOf(p))) return false;
        if (p == "/") break;
    }
    // A server that answers PWD with the way it was asked for hides where the link leads. One such
    // link is followed, but none below it, so a circle ends after its first round.
    if (place == placeOf(link) && throughALink(dir)) return false;
    places_[link] = place;
    return true;
}

void FtpLinks::forgetIn(const std::string& dir) {
    for (auto it = places_.begin(); it != places_.end();) {
        if (parentPath(it->first) == dir) {
            it = places_.erase(it);
        } else {
            ++it;
        }
    }
}

}  // namespace thimsysharefs
