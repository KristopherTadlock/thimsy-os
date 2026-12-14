// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// NanoProxyKey: the Wi-Fi network's HTTP proxy as persist.thimsy.net.proxy keeps it, and what a
// program is given for it (DECISIONS.md CU-NET-WIFI-5, CU-HTTP-SEAM-4, CU-W40-D15-1).
//
// NET-WIFI's action script writes the key at each connection ("host:port", "host", or "" for a
// network without a proxy). Nano's Http seam (platform/linux/HttpCurl.h) turns it into libcurl's
// proxy at each fetch. thimsy-session turns it into the environment of the scraper and of each game
// it launches, read when the program starts. Both use the rules below, so one value means the same
// proxy everywhere. Header-only and dual-licensed, as NanoWriteBufferCap.h is, so the MIT
// thimsy-session compiles the same rules (linux/package/thimsy-session's nano headers; I5).
//
// Android: nano-144 keeps the proxy in the Wi-Fi network's settings, and only gammaos-net's fetches
// follow it (PARITY.md PA-105). This header is not compiled there.
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace android {
namespace netproxy {

constexpr const char* kProxyKey = "persist.thimsy.net.proxy";
// The port a host given alone gets: the one Android's proxy dialog suggests.
constexpr const char* kDefaultPort = "8080";
// Never sent through the proxy: the device itself.
constexpr const char* kNoProxy = "localhost,127.0.0.1,::1";

// The key's value as a proxy URL: "host:port", "host" (port 8080) or a full "scheme://host:port".
// Blank (spaces, tabs, a line end): "", no proxy.
inline std::string urlFromKey(const std::string& value) {
    size_t b = 0, e = value.size();
    while (b < e && (value[b] == ' ' || value[b] == '\t')) b++;
    while (e > b && (value[e - 1] == ' ' || value[e - 1] == '\t' || value[e - 1] == '\n' || value[e - 1] == '\r')) e--;
    std::string v = value.substr(b, e - b);
    if (v.empty()) return v;
    size_t hostStart = 0;
    const size_t scheme = v.find("://");
    if (scheme == std::string::npos) {
        v = "http://" + v;
        hostStart = 7;
    } else {
        hostStart = scheme + 3;
    }
    size_t hostEnd = v.find('/', hostStart);
    if (hostEnd == std::string::npos) hostEnd = v.size();
    const std::string hostPort = v.substr(hostStart, hostEnd - hostStart);
    bool hasPort;
    if (!hostPort.empty() && hostPort[0] == '[') {  // [v6] or [v6]:port
        const size_t rb = hostPort.find(']');
        hasPort = rb != std::string::npos && rb + 1 < hostPort.size() && hostPort[rb + 1] == ':';
    } else {
        hasPort = hostPort.find(':') != std::string::npos;
    }
    if (!hasPort && !hostPort.empty()) v.insert(hostEnd, std::string(":") + kDefaultPort);
    return v;
}

// The environment a program started with the key's value gets: the variables libcurl, wget and
// most HTTP libraries read (libcurl reads only the lower-case http_proxy, so the upper-case
// HTTP_PROXY, which a CGI program cannot trust, is not set), and the device left out. None for a
// blank value, or one that is not a single line of printable text.
inline std::vector<std::pair<std::string, std::string>> environmentFor(const std::string& value) {
    const std::string url = urlFromKey(value);
    if (url.empty()) return {};
    for (const char c : url) {
        if (static_cast<unsigned char>(c) < 0x21 || c == 0x7f) return {};
    }
    return {{"http_proxy", url}, {"https_proxy", url}, {"HTTPS_PROXY", url},
            {"no_proxy", kNoProxy}, {"NO_PROXY", kNoProxy}};
}

}  // namespace netproxy
}  // namespace android
