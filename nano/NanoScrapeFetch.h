// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// What a scrape may fetch and what counts as a file it has (NanoScraper.cpp, NanoScrapeQueue.cpp): an
// address with a login in it is only ever asked for encrypted, no answer leads into the home network, and an
// empty or broken picture is no picture. Plain POSIX, no libcurl, so the host tests read it
// (test/unit/NanoScrapeFetch_test.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace nanoscrapefetch {

// An address holds a login: ScreenScraper's picture addresses repeat the account's and the developer's.
inline bool carriesLogin(const std::string& url) {
    std::string low = url;
    for (char& c : low)
        if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
    return low.find("password=") != std::string::npos || low.find("apikey=") != std::string::npos;
}

// The address to ask for: https in place of http when it holds a login; "" for anything but the two.
inline std::string fetchUrl(const std::string& url) {
    auto starts = [&url](const char* scheme) {
        for (size_t i = 0; scheme[i]; i++)
            if (i >= url.size() || (url[i] | 0x20) != (scheme[i] | 0x20)) return false;
        return true;
    };
    if (starts("https://")) return url;
    if (!starts("http://")) return std::string();
    return carriesLogin(url) ? "https" + url.substr(4) : url;
}

// SA (a sockaddr of this family) is on the internet: not this device, the home network or a link of it. The
// art sites answer with nothing else, so an answer that leads there is a trick or a mistake. Shared
// (100.64.0.0/10) and test (198.18.0.0/15) ranges pass: providers and some VPNs use them for real traffic.
inline bool publicAddress(int family, const void* sa) {
    auto v4 = [](const unsigned char* b) {
        return !(b[0] == 0 || b[0] == 10 || b[0] == 127 || (b[0] == 169 && b[1] == 254) ||
                 (b[0] == 172 && (b[1] & 0xF0) == 16) || (b[0] == 192 && b[1] == 168) || b[0] >= 224);
    };
    if (family == AF_INET) {
        struct sockaddr_in in;
        memcpy(&in, sa, sizeof(in));
        unsigned char b[4];
        memcpy(b, &in.sin_addr, sizeof(b));
        return v4(b);
    }
    if (family != AF_INET6) return false;
    struct sockaddr_in6 in6;
    memcpy(&in6, sa, sizeof(in6));
    unsigned char b[16];
    memcpy(b, &in6.sin6_addr, sizeof(b));
    size_t zeros = 0;
    while (zeros < 16 && b[zeros] == 0) zeros++;
    if (zeros >= 15) return false;                                             // :: and ::1
    if (zeros == 10 && b[10] == 0xFF && b[11] == 0xFF) return v4(b + 12);      // an IPv4 address in IPv6
    if ((b[0] & 0xFE) == 0xFC || b[0] == 0xFF) return false;                   // fc00::/7, multicast
    return !(b[0] == 0xFE && (b[1] & 0x80) == 0x80);                           // fe80::/10, fec0::/10
}

// The first N bytes of a picture Nano can draw, so an error page is none. 12 bytes tell all of them.
inline bool isPictureHead(const unsigned char* b, size_t n) {
    if (n < 4) return false;
    if (b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G') return true;
    if (b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF) return true;   // JPEG
    if (b[0] == 'G' && b[1] == 'I' && b[2] == 'F') return true;
    if (b[0] == 'B' && b[1] == 'M') return true;
    return n >= 12 && memcmp(b, "RIFF", 4) == 0 && memcmp(b + 8, "WEBP", 4) == 0;
}

// The first bytes of a regular file (never a folder's or a pipe's): how many were read.
inline size_t fileHead(const std::string& path, void* out, size_t size) {
    const int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return 0;
    struct stat st;
    const ssize_t n = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) ? read(fd, out, size) : 0;
    close(fd);
    return n > 0 ? (size_t)n : 0;
}

// A picture is there, not only its name: an empty file, a folder or an error page is not the game's art.
inline bool pictureThere(const std::string& path) {
    unsigned char b[12] = {0};
    return isPictureHead(b, fileHead(path, b, sizeof(b)));
}

// The same for a manual or a video, whose kinds the user may bring: a file with something in it.
inline bool fileThere(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
}

// The room a scrape needs to go on: for a picture (or its own notes), and for manuals and videos, which stop
// while this much is still free, so that a scrape never leaves a game no room to save or Nano none for its lists.
constexpr uint64_t kPictureRoom = 8ull << 20;
constexpr uint64_t kKeepFreeBytes = 128ull << 20;

// Less than NEED is free. A share may tell no size at all: not limited.
inline bool tooFull(const struct statvfs& v, uint64_t need) {
    return v.f_blocks > 0 && (uint64_t)v.f_bavail * (uint64_t)v.f_frsize < need;
}

// Whether FILE could be saved now, by the nearest folder of it that is there. Asked before a game is looked
// up: a lookup costs the account one of its requests for the day, for art that could not be kept.
enum class Place { Ok, Full, ReadOnly, Away };
inline Place placeFor(const std::string& file, uint64_t need, bool (*volumeRoot)(const std::string&)) {
    std::string dir = file;
    struct stat st;
    do {
        const size_t slash = dir.find_last_of('/');
        dir = slash == std::string::npos || slash == 0 ? std::string("/") : dir.substr(0, slash);
        if (stat(dir.c_str(), &st) == 0) break;
        if (volumeRoot(dir)) return Place::Away;   // the card is out, or the share away
    } while (dir != "/");
    struct statvfs v;
    if (statvfs(dir.c_str(), &v) != 0) return Place::Away;
    if (v.f_flag & ST_RDONLY) return Place::ReadOnly;
    return tooFull(v, need) ? Place::Full : Place::Ok;
}

// ScreenScraper's answer (plain text, in French) refuses the account or the app, not this one game: the day's
// requests or unknown games are used up, the login is wrong, the app is blocked. Every other game would get
// the same answer, so it is not asked for them. "Too many at once" and "closed right now" pass by themselves.
inline bool accountRefused(const std::string& body) {
    std::string low = body;
    for (char& c : low)
        if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
    for (const char* m : {"quota de scrape", "faite du tri", "erreur de login", "identifiants d\xc3\xa9veloppeur",
                          "identifiants developpeur", "blacklist"})
        if (low.find(m) != std::string::npos) return true;
    return false;
}

}  // namespace nanoscrapefetch
