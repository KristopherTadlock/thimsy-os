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

// NanoSetupTzLookup: setup's time zone from the connection's IP address (SETUP-PACKINS, W40-D9a).
//
// At the time zone step, a connected setup asks ipapi.co for the zone, then ip-api.com, and opens
// the globe on the answer (NanoMenu::tzAutoDetectAsync). Both lookups go through the Http seam
// (platform/seams/Http.h): Android runs the same "curl -s --max-time 6 URL" words the site ran before
// (platform/firmware/Http.cpp), Linux uses libcurl, and the host sends them to the fixture server.
// The rules are the site's own, moved here so both builds and the unit test share one copy:
//
//   - the two URLs, in order, and the request: no redirects, a 6 s limit, curl's own User-Agent;
//   - what counts as an answer: the body's first line, trimmed, if it is an Olson id
//     ("America/Los_Angeles"); anything else (an error page, a rate-limit message) is no answer.
//
// Header-only. Only lookup calls the seam, and it blocks: call it off the render thread.
#pragma once

#include <stdint.h>

#include <cctype>
#include <string>

#include "platform/seams/Http.h"

namespace android {
namespace tzlookup {

// The services, asked in this order; the second only when the first gave no answer.
constexpr const char* kPrimaryUrl = "https://ipapi.co/timezone/";
constexpr const char* kFallbackUrl = "http://ip-api.com/line/?fields=timezone";
// curl -s --max-time 6, as before.
constexpr int kTimeoutSec = 6;
// The site read one line of up to 127 bytes (fgets into 128). The seam's get needs a cap: an answer
// is a short line, so a longer body is cut here and only its first line is read, as before.
constexpr int64_t kCapBytes = 512;
// The longest zone id accepted.
constexpr size_t kMaxIdLength = 48;

// The request "curl -s --max-time 6 URL" made: no -L, no -A.
inline nanoseam::http::Request request(const char* url) {
    nanoseam::http::Request r;
    r.url = url;
    r.timeoutSec = kTimeoutSec;
    r.followRedirects = false;
    return r;
}

// A zone id the wizard accepts: letters, digits and "/_-+", with a "/" in it, at most kMaxIdLength.
inline bool zoneIdOk(const std::string& id) {
    if (id.empty() || id.size() > kMaxIdLength || id.find('/') == std::string::npos) return false;
    for (char c : id)
        if (!isalnum(static_cast<unsigned char>(c)) && c != '/' && c != '_' && c != '-' && c != '+')
            return false;
    return true;
}

// The zone in a service's answer: its first line (as fgets read it, at most 127 bytes), with trailing
// newlines and spaces removed; "" when that is not a zone id.
inline std::string zoneFrom(const std::string& body) {
    std::string out = body.substr(0, body.find('\n') == std::string::npos ? body.size() : body.find('\n') + 1);
    if (out.size() > 127) out.resize(127);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ')) out.pop_back();
    return zoneIdOk(out) ? out : std::string();
}

// One lookup: the first service, then the second; "" when neither answered with a zone. Blocks for
// up to two timeouts. The answer is read whatever the transfer's status, as the curl program without
// --fail printed the body of an error answer too: zoneFrom refuses what is not a zone.
inline std::string lookup() {
    for (const char* url : {kPrimaryUrl, kFallbackUrl}) {
        std::string body;
        nanoseam::http::get(request(url), &body, kCapBytes);
        std::string id = zoneFrom(body);
        if (!id.empty()) return id;
    }
    return std::string();
}

}  // namespace tzlookup
}  // namespace android
