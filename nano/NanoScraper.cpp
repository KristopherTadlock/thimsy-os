/*
 * Copyright (C) 2026 GammaOS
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
 */

#define LOG_TAG "gammaos-scraper"   // before the first include: log.h else sets none

#include "NanoScraper.h"
#include "NanoScrapeFetch.h"
#include "NanoScrapeMatch.h"
#include "NanoScrapePlan.h"    // noConnection
#include "NanoScrapeQueue.h"   // isAndroidGamesIcon
#include "NanoSharedFiles.h"
#include "NanoJson.h"
#include "NanoI18n.h"    // trDyn() runtime translation of hardcoded UI strings
#include "NanoScummvmList.h"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <string>
#include <vector>

#include <fcntl.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <utils/SystemClock.h>
#include <unistd.h>
#include <zlib.h>
#include <map>
#include <mutex>

#include <curl/curl.h>

#include <log/log.h>

namespace android {
namespace nanoscraper {

// The scrape services' answers carry the account and developer keys in their URLs: written on
// internal storage only, never in the cache folder (on the microSD card in the ES-DE folder).
static std::string respDir() {
    static const char* const kDir = "/data/system/nano_scrape";
    mkdir(kDir, 0700);
    return kDir;
}

// ---------------------------------------------------------------------------
// Small utilities
// ---------------------------------------------------------------------------

std::string cacheKey(const std::string& romPath) {
    // 64-bit FNV-1a over the full path (same scheme as the photo thumb cache).
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : romPath) { h ^= c; h *= 1099511628211ULL; }
    char buf[17];
    snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)h);
    return std::string(buf);
}


static bool fileExistsNonEmpty(const std::string& path, off_t* sizeOut = nullptr) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0 || st.st_size <= 0) return false;
    if (sizeOut) *sizeOut = st.st_size;
    return true;
}

// Largest API answer read. A search for a common word is some hundred KB; one over this fails the request
// rather than being cut short.
static constexpr curl_off_t kMaxApiBytes = 8ll << 20;

// The whole file; "" when it cannot be read to its end. A read() may give it in parts.
static std::string readFile(const std::string& path) {
    std::string out;
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return out;
    struct stat st;
    if (fstat(fd, &st) == 0 && st.st_size > 0 && st.st_size <= kMaxApiBytes) {
        out.resize((size_t)st.st_size);
        size_t got = 0;
        while (got < out.size()) {
            const ssize_t rd = read(fd, &out[got], out.size() - got);
            if (rd <= 0) break;
            got += (size_t)rd;
        }
        if (got < out.size()) out.clear();
    }
    close(fd);
    return out;
}

static bool looksLikePdf(const std::string& path) {
    char b[1024];
    const size_t n = nanoscrapefetch::fileHead(path, b, sizeof(b));
    return n >= 5 && memmem(b, n, "%PDF-", 5) != nullptr;
}

static bool looksLikeVideo(const std::string& path) {
    unsigned char b[12] = {0};
    if (nanoscrapefetch::fileHead(path, b, sizeof(b)) < sizeof(b)) return false;
    if (b[4] == 'f' && b[5] == 't' && b[6] == 'y' && b[7] == 'p')               return true;   // MP4 / MOV
    if (b[0] == 0x1A && b[1] == 0x45 && b[2] == 0xDF && b[3] == 0xA3)           return true;   // MKV / WebM
    if (!memcmp(b, "RIFF", 4) && !memcmp(b + 8, "AVI ", 4))                     return true;   // AVI
    return false;
}

static void mkdirsFor(const std::string& filePath) {
    for (size_t p = filePath.find('/', 1); p != std::string::npos; p = filePath.find('/', p + 1))
        if (!isVolumeRoot(filePath.substr(0, p))) mkdir(filePath.substr(0, p).c_str(), 0775);
}

// ArtDest::keep: the picture already at a destination's name, any image type ("" = none). The scrape
// service checks it before the lookup too (NanoScrapeWorker.cpp). An Android Games helper icon is not
// the game's own picture: a scraped cover takes its place (the helper never replaces unmarked art). Nor is
// an empty file, a folder or something that is no picture: it would keep the game without art for good.
std::string existingArt(const std::string& to, bool keep) {
    if (!keep || to.empty()) return std::string();
    const size_t sl = to.find_last_of('/'), dot = to.find_last_of('.');
    const std::string stem = dot != std::string::npos && (sl == std::string::npos || dot > sl) ? to.substr(0, dot) : to;
    for (const char* e : {".png", ".jpg", ".jpeg", ".webp"})
        if (nanoscrapefetch::pictureThere(stem + e) && !isAndroidGamesIcon(stem + e)) return stem + e;
    return std::string();
}

// After a download to an ArtDest name: the same picture under another image type goes (ES-DE and
// Nano would show that one first).
static void dropOtherArt(const std::string& to) {
    if (to.empty()) return;
    const size_t sl = to.find_last_of('/'), dot = to.find_last_of('.');
    if (dot == std::string::npos || (sl != std::string::npos && dot < sl)) return;
    const std::string stem = to.substr(0, dot);
    for (const char* e : {".png", ".jpg", ".jpeg", ".webp"})
        if (stem + e != to) unlink((stem + e).c_str());
}

thread_local DownloadReporter tReporter;
thread_local std::string tDownloading;   // what the art download in progress is, for tReporter

void setDownloadReporter(DownloadReporter reporter) { tReporter = std::move(reporter); }

// Names the art downloads in its scope for the progress line.
struct Downloading {
    explicit Downloading(const char* what) { tDownloading = what; if (tReporter) tReporter(tDownloading, 0.0); }
    ~Downloading() { tDownloading.clear(); if (tReporter) tReporter(std::string(), 0.0); }
};

// One handle per worker thread. It keeps its connections and TLS sessions open between requests,
// so a game's lookup and its downloads skip the connection setup; they close when the thread exits.
static CURL* threadHandle() {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
    thread_local struct Handle {
        CURL* h = curl_easy_init();
        ~Handle() { if (h) curl_easy_cleanup(h); }
    } handle;
    return handle.h;
}

struct Transfer {
    int fd;
    const std::function<bool()>* cancelled;
    bool report;
    int64_t lastMs;
    curl_off_t lastBytes;
    curl_off_t maxBytes;
    curl_off_t written;
    curl_off_t roomCheckAt;   // the free space is looked at once this much is written; -1: never
};

// Largest file kept per kind. A server that sends no Content-Length (or a wrong one) is still
// stopped here, so a hostile or broken URL cannot fill the card.
static constexpr curl_off_t kMaxImageBytes = 32ll << 20;
static constexpr curl_off_t kMaxManualBytes = 512ll << 20;
static constexpr curl_off_t kMaxVideoBytes = 1024ll << 20;
// Manuals and videos stop at nanoscrapefetch::kKeepFreeBytes, looked at every kRoomStep bytes.
static constexpr curl_off_t kRoomStep = 16ll << 20;

static size_t writeToFile(char* data, size_t size, size_t count, void* user) {
    Transfer& t = *static_cast<Transfer*>(user);
    const size_t n = size * count;
    if (t.written + (curl_off_t)n > t.maxBytes) return 0;   // aborts the transfer
    if (t.roomCheckAt >= 0 && t.written >= t.roomCheckAt) {
        t.roomCheckAt = t.written + kRoomStep;
        struct statvfs vfs;
        if (fstatvfs(t.fd, &vfs) == 0 && nanoscrapefetch::tooFull(vfs, nanoscrapefetch::kKeepFreeBytes)) return 0;
    }
    t.written += (curl_off_t)n;
    return write(t.fd, data, n) == (ssize_t)n ? n : 0;
}

// Cancels the transfer when asked; reports the speed about twice a second.
static int onProgress(void* user, curl_off_t, curl_off_t now, curl_off_t, curl_off_t) {
    Transfer& t = *static_cast<Transfer*>(user);
    if (*t.cancelled && (*t.cancelled)()) return 1;
    if (t.report) {
        const int64_t ms = uptimeMillis();
        if (ms - t.lastMs >= 500) {
            tReporter(tDownloading, (double)(now - t.lastBytes) * 1000.0 / (double)(ms - t.lastMs));
            t.lastMs = ms; t.lastBytes = now;
        }
    }
    return 0;
}

// Opens a connection for libcurl, but none into the home network (nanoscrapefetch::publicAddress).
static curl_socket_t openPublic(void*, curlsocktype, struct curl_sockaddr* a) {
    // From the start of *a: the address can be longer than its addr member (curl/curl.h).
    const char* const sa = reinterpret_cast<const char*>(a) + offsetof(struct curl_sockaddr, addr);
    if (!nanoscrapefetch::publicAddress(a->family, sa)) {
        ALOGW("scraper: refusing an address in the local network");
        errno = EACCES;   // not one left from before, which noConnection could take for a missing connection
        return CURL_SOCKET_BAD;
    }
    return socket(a->family, a->socktype | SOCK_CLOEXEC, a->protocol);
}

// The network's proxy (thimsy-session sets it for the Linux scraper) is usually in the home network, and it
// makes the connections itself.
static bool behindProxy() {
    for (const char* name : {"http_proxy", "https_proxy", "HTTPS_PROXY", "all_proxy", "ALL_PROXY"}) {
        const char* v = getenv(name);
        if (v && *v) return true;
    }
    return false;
}

static_assert(kCurlNoProxyHost == CURLE_COULDNT_RESOLVE_PROXY && kCurlNoHost == CURLE_COULDNT_RESOLVE_HOST &&
              kCurlNoConnect == CURLE_COULDNT_CONNECT && kCurlTimedOut == CURLE_OPERATION_TIMEDOUT,
              "NanoScrapePlan.h's codes are curl's");
thread_local bool tNoConnection = false;   // this thread's last curlToFile failed with no connection
thread_local bool tLookupAgain = false;    // this thread's last curlToFile failed: see curlToFile

// The transfer just before on this thread got no answer (Got::No): a picture's download, or (requestFailed)
// the lookup. Offline, the scrape says that in place of `text` (ScrapeReason).
static void gotNoAnswer(ScrapeOutcome& r) {
    r.unanswered = true;
    r.offline = r.offline || tNoConnection;
}

static void requestFailed(ScrapeOutcome& r, const char* text) {
    gotNoAnswer(r);
    r.networkFail = true;
    r.error = text;
}

// How a transfer ended.
enum class Got {
    Yes,       // the file is there and not empty
    No,        // the network, the server or a cancel: worth asking again
    Gone,      // the server has no such file
    Unsaved,   // it could not be written here, or is too large
};

// How long a picture may take in all; it is given up sooner when nothing comes.
static constexpr int kPictureSecs = 300;

// GET into outPath. With getParams (URL-encoded into the query) it is a request to a service's API: its
// answer is read whatever the HTTP status, since the services say in it what is wrong. Without, it is a
// file from an address the service gave: an HTTP error is no file, and what is saved is on the disk before
// this returns, so that a rename after it never leaves an empty picture behind a power cut. A large media
// download (largeMedia) gives up only when the transfer stalls, not after timeoutSec, so a big manual on a
// slow link completes. cancelled (may be empty) is polled during the transfer; it stops it at once.
static Got curlToFile(const std::string& url,
                      const std::vector<std::pair<std::string, std::string>>& getParams,
                      const std::string& outPath, int timeoutSec, bool largeMedia,
                      const std::function<bool()>& cancelled, curl_off_t maxBytes) {
    unlink(outPath.c_str());
    tNoConnection = false;
    const bool api = !getParams.empty();
    // Media URLs come from the scraping service's answer: never file://, ftp:// or the like.
    std::string full = nanoscrapefetch::fetchUrl(url);
    if (full.empty()) {
        ALOGW("scraper: refusing to download a non-http URL");
        return Got::Gone;
    }
    CURL* h = threadHandle();
    if (!h) return Got::No;
    for (size_t i = 0; i < getParams.size(); i++) {
        char* k = curl_easy_escape(h, getParams[i].first.data(), (int)getParams[i].first.size());
        char* v = curl_easy_escape(h, getParams[i].second.data(), (int)getParams[i].second.size());
        if (k && v) full += std::string(i == 0 ? "?" : "&") + k + "=" + v;
        curl_free(k); curl_free(v);
    }
    // Made new, never through a link another app put there. An API answer can hold the logins.
    const int fd = nanoshared::createNew(outPath, api ? 0600 : 0666);
    if (fd < 0) return Got::Unsaved;
    // No room for it: the service is not asked, so the request is not spent.
    struct statvfs vfs;
    if (!api && fstatvfs(fd, &vfs) == 0 &&
        nanoscrapefetch::tooFull(vfs, largeMedia ? nanoscrapefetch::kKeepFreeBytes : nanoscrapefetch::kPictureRoom)) {
        close(fd);
        unlink(outPath.c_str());
        return Got::Unsaved;
    }
    Transfer t{fd, &cancelled, tReporter && !tDownloading.empty(), uptimeMillis(), 0, maxBytes, 0, largeMedia ? kRoomStep : -1};
    curl_easy_reset(h);   // options only: the open connections stay
    curl_easy_setopt(h, CURLOPT_URL, full.c_str());
    // A request that carries the logins is never sent on unencrypted, by a redirect either.
    const char* const protocols = api || nanoscrapefetch::carriesLogin(full) ? "https" : "http,https";
    curl_easy_setopt(h, CURLOPT_PROTOCOLS_STR, protocols);
    curl_easy_setopt(h, CURLOPT_REDIR_PROTOCOLS_STR, protocols);
    curl_easy_setopt(h, CURLOPT_MAXFILESIZE_LARGE, maxBytes);
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 30L);
    curl_easy_setopt(h, CURLOPT_USERAGENT, "gammaos-nano-scraper");
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, writeToFile);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &t);
    if (!behindProxy()) curl_easy_setopt(h, CURLOPT_OPENSOCKETFUNCTION, openPublic);
    // After a failure the name is looked up again and not taken from curl's memory (it keeps one for a
    // minute): with Wi-Fi gone that lookup fails, which tells it from a service that is down.
    if (tLookupAgain) curl_easy_setopt(h, CURLOPT_DNS_CACHE_TIMEOUT, 0L);
    if (cancelled || t.report) {
        curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, onProgress);
        curl_easy_setopt(h, CURLOPT_XFERINFODATA, &t);
    }
    if (!api) {
        curl_easy_setopt(h, CURLOPT_FAILONERROR, 1L);
        curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1024L);
        curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, largeMedia ? 30L : 60L);
    }
    curl_easy_setopt(h, CURLOPT_TIMEOUT, largeMedia ? 7200L : (long)timeoutSec);
    const CURLcode rc = curl_easy_perform(h);
    tLookupAgain = rc != CURLE_OK;
    if (rc != CURLE_OK) {
        long osErrno = 0;
        // 0 until the name was found, and in newer versions of curl on a connection kept open from the
        // request before: there the request was sent.
        curl_off_t lookupUs = 0;
        long sent = 0;
        curl_easy_getinfo(h, CURLINFO_OS_ERRNO, &osErrno);
        curl_easy_getinfo(h, CURLINFO_NAMELOOKUP_TIME_T, &lookupUs);
        curl_easy_getinfo(h, CURLINFO_REQUEST_SIZE, &sent);
        tNoConnection = noConnection(rc, osErrno, lookupUs > 0 || sent > 0);
    }
    long status = 0;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
    bool saved = rc != CURLE_OK || api || fsync(fd) == 0;
    if (close(fd) != 0) saved = false;
    if (rc == CURLE_OK && saved && fileExistsNonEmpty(outPath)) return Got::Yes;
    unlink(outPath.c_str());
    if (rc == CURLE_HTTP_RETURNED_ERROR && (status == 404 || status == 410)) return Got::Gone;
    if (rc == CURLE_OK && saved) return api ? Got::No : Got::Gone;   // an empty file
    return rc == CURLE_OK || rc == CURLE_WRITE_ERROR || rc == CURLE_FILESIZE_EXCEEDED ? Got::Unsaved : Got::No;
}

// Asks a service's API (its URL, which holds no login, and the parameters); "" when no answer came.
static std::string askApi(const std::string& url, const std::vector<std::pair<std::string, std::string>>& params,
                          const std::string& resp, const std::function<bool()>& cancelled) {
    if (curlToFile(url, params, resp, 30, false, cancelled, kMaxApiBytes) != Got::Yes) return std::string();
    const std::string body = readFile(resp);
    unlink(resp.c_str());
    return body;
}

// Fetches the first of urls that the service really has into to. Only a picture that is not there, or is
// none, makes way for the next one: a server that cannot be reached now is asked again at the next scrape,
// rather than leaving the game with a lesser picture for good.
static Got fetchPicture(const std::vector<std::string>& urls, const std::string& to, const std::string& tmpTag,
                        const char* what, const std::function<bool()>& cancelled) {
    if (urls.empty()) return Got::Gone;
    const std::string tmp = to + ".tmp-" + tmpTag;
    Downloading d(what);
    for (const std::string& url : urls) {
        const Got got = curlToFile(url, {}, tmp, kPictureSecs, false, cancelled, kMaxImageBytes);
        if (got == Got::Gone) continue;
        if (got != Got::Yes) return got;
        if (!nanoscrapefetch::pictureThere(tmp)) { unlink(tmp.c_str()); continue; }
        if (rename(tmp.c_str(), to.c_str()) != 0) { unlink(tmp.c_str()); return Got::Unsaved; }
        return Got::Yes;
    }
    return Got::Gone;
}

// The cover or the fan art (bit 1 or 2, as in ScrapeOutcome::kept): the one already at dest (an ArtDest name,
// or "" for cached, in the cache folder) with keep, else fetched. True when the service could not be reached
// for it.
static bool takeArt(const std::vector<std::string>& urls, const std::string& dest, const std::string& cached,
                    bool keep, int bit, const std::string& tmpTag, const std::function<bool()>& cancelled,
                    ScrapeOutcome* r) {
    std::string& file = bit == 1 ? r->boxFile : r->fanFile;
    const std::string have = existingArt(dest, keep);
    if (!have.empty()) { file = have; r->kept |= bit; return false; }
    const std::string to = dest.empty() ? cached : dest;
    if (!dest.empty()) mkdirsFor(to);
    const Got got = fetchPicture(urls, to, tmpTag, bit == 1 ? "Cover" : "Fan Art", cancelled);
    if (got == Got::Yes) { file = to; dropOtherArt(dest); }
    else if (got != Got::Gone) r->later |= bit;
    if (got == Got::No) gotNoAnswer(*r);
    return got == Got::No;
}

// CRC32 of a file (zlib), capped: very large images/ISOs are not worth hashing
// (and ScreenScraper matches CD games by name anyway). Returns "" when skipped, and when the file could not
// be read to its end or changed its size meanwhile (a card pulled, a copy going on): part of a file has
// another CRC. A cancel stops it.
static std::string crc32File(const std::string& path, off_t maxBytes, const std::function<bool()>& cancelled) {
    off_t sz = 0;
    if (!fileExistsNonEmpty(path, &sz) || sz > maxBytes) return std::string();
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) return std::string();
    uLong crc = crc32(0L, Z_NULL, 0);
    std::vector<unsigned char> buf(256 * 1024);
    ssize_t n = 0;
    off_t total = 0;
    while (total <= sz && !(cancelled && cancelled()) && (n = read(fd, buf.data(), buf.size())) > 0) {
        crc = crc32(crc, buf.data(), (uInt)n);
        total += n;
    }
    close(fd);
    if (n != 0 || total != sz) return std::string();
    char hex[9];
    snprintf(hex, sizeof(hex), "%08lx", (unsigned long)crc);
    return std::string(hex);
}

static std::string baseName(const std::string& path) {
    size_t s = path.find_last_of('/');
    return (s == std::string::npos) ? path : path.substr(s + 1);
}

static std::string stripExt(const std::string& name) {
    size_t d = name.find_last_of('.');
    return (d == std::string::npos) ? name : name.substr(0, d);
}

// Decode the handful of HTML entities the APIs return in metadata text (es-de does
// the same). In-place, conservative; leaves unknown entities untouched.
static void htmlUnescape(std::string& s) {
    static const std::pair<const char*, const char*> kEnt[] = {
        {"&nbsp;", " "}, {"&amp;", "&"}, {"&#x26;", "&"}, {"&#38;", "&"},
        {"&quot;", "\""}, {"&#34;", "\""}, {"&apos;", "'"}, {"&#39;", "'"},
        {"&#039;", "'"}, {"&#x27;", "'"}, {"&copy;", "\xC2\xA9"}, {"&#169;", "\xC2\xA9"},
        {"&lt;", "<"}, {"&gt;", ">"}, {"&eacute;", "\xC3\xA9"}, {"&deg;", "\xC2\xB0"},
    };
    for (const auto& e : kEnt) {
        size_t p = 0;
        const std::string from = e.first, to = e.second;
        while ((p = s.find(from, p)) != std::string::npos) { s.replace(p, from.size(), to); p += to.size(); }
    }
    // trim leading/trailing whitespace
    size_t a = s.find_first_not_of(" \t\r\n"); size_t b = s.find_last_not_of(" \t\r\n");
    if (a == std::string::npos) s.clear(); else s = s.substr(a, b - a + 1);
}

Engine engineFromName(const std::string& name) {
    if (name == "thegamesdb")   return ENGINE_THEGAMESDB;
    if (name == "off" || name == "none") return ENGINE_OFF;
    return ENGINE_SCREENSCRAPER;
}

// ---------------------------------------------------------------------------
// Platform-id mapping (romDir / shortname -> ScreenScraper systemeid + TheGamesDB
// platform id). Keyed by lowercased folder/short name with common aliases.
// Covers the systems GammaOS ships plus the usual retro set; extend as needed.
// ---------------------------------------------------------------------------
static const nanoscrapematch::PlatformRow kPlatforms[] = {
    // Nintendo
    {"nes",3,7}, {"famicom",3,7}, {"fds",106,4936}, {"famicomdisksystem",106,4936},
    {"snes",4,6}, {"sfc",4,6}, {"superfamicom",4,6}, {"satellaview",107,6},
    {"n64",14,3}, {"nintendo64",14,3},
    {"gb",9,4}, {"gameboy",9,4},
    {"gbc",10,41}, {"gameboycolor",10,41},
    {"gba",12,5}, {"gameboyadvance",12,5},
    {"nds",15,8}, {"ds",15,8}, {"nintendods",15,8},
    {"3ds",17,4912}, {"n3ds",17,4912},
    {"gamecube",13,2}, {"gc",13,2}, {"ngc",13,2},
    {"wii",16,9},
    {"wiiu",18,38},
    {"virtualboy",11,4918}, {"vb",11,4918},
    {"pokemini",211,4957},
    // Sega
    {"megadrive",1,36}, {"genesis",1,18}, {"md",1,36},
    {"mastersystem",2,35}, {"sms",2,35},
    {"gamegear",21,20}, {"gg",21,20},
    {"segacd",20,21}, {"megacd",20,21},
    {"sega32x",19,33}, {"32x",19,33},
    {"saturn",22,17}, {"segasaturn",22,17},
    {"dreamcast",23,16}, {"dc",23,16},
    {"sg1000",109,4949},
    {"naomi",56,23},
    // Sony
    {"psx",57,10}, {"ps1",57,10}, {"playstation",57,10}, {"psone",57,10},
    {"ps2",58,11}, {"playstation2",58,11},
    {"psp",61,13}, {"playstationportable",61,13},
    {"psvita",62,39}, {"vita",62,39}, {"ps3",59,12}, {"playstation3",59,12},
    // NEC
    {"pcengine",31,34}, {"tg16",31,34}, {"turbografx16",31,34}, {"pce",31,34},
    {"pcenginecd",114,4955}, {"tg16cd",114,4955}, {"turbografxcd",114,4955},
    {"supergrafx",105,34},
    {"pcfx",72,4930},
    // SNK
    {"neogeo",142,24}, {"neogeoaes",142,24}, {"neogeomvs",142,24},
    {"neogeocd",70,4956},
    {"ngp",25,4922}, {"neogeopocket",25,4922},
    {"ngpc",82,4923}, {"neogeopocketcolor",82,4923},
    // Atari
    {"atari2600",26,22}, {"a2600",26,22},
    {"atari5200",40,26}, {"a5200",40,26},
    {"atari7800",41,27}, {"a7800",41,27},
    {"atarilynx",28,4924}, {"lynx",28,4924},
    {"atarijaguar",27,28}, {"jaguar",27,28},
    {"atarijaguarcd",171,29},
    {"atarist",42,4937}, {"atari800",43,4943}, {"atari8bit",43,4943},
    // Bandai
    {"wonderswan",45,4925}, {"ws",45,4925},
    {"wonderswancolor",46,4926}, {"wsc",46,4926},
    // Computers / micros
    {"c64",66,40}, {"commodore64",66,40},
    {"amiga",64,4911},
    {"amigacd32",130,4947},
    {"msx",113,4929}, {"msx2",116,4929},
    {"zxspectrum",76,4913}, {"spectrum",76,4913},
    {"amstradcpc",65,4914}, {"cpc",65,4914},
    {"x68000",79,4931},
    {"dos",135,1}, {"pc",135,1},
    {"scummvm",123,1},
    // Other consoles
    {"3do",29,25},
    {"colecovision",48,31}, {"coleco",48,31},
    {"intellivision",115,32},
    {"vectrex",102,4939},
    {"odyssey2",104,4927}, {"o2em",104,4927},
    {"channelf",80,-1},   // es-de has no TheGamesDB platform id for Channel F
    {"pico8",234,-1}, {"openbor",214,-1},   // game engines: ScreenScraper only
    {"androidgames",63,4916}, {"android",63,4916},
    // Arcade
    {"arcade",75,23}, {"mame",75,23}, {"fbneo",75,23}, {"fba",75,23}, {"cps1",75,23},
    {"cps2",75,23}, {"cps3",75,23}, {"varcade",75,23}, {"atomiswave",53,23},
    // Anbernic stock folder names, and the emulator catalog's platform names
    {"ps",57,10}, {"fc",3,7}, {"master",2,35}, {"genesismsu",1,36}, {"snesmsu1",210,6},
    {"tgcd",114,4955}, {"jaguarcd",171,29}, {"ndsi",15,8}, {"wiiware",16,9}, {"switch",225,4971},
    {"gw",52,4950}, {"ngage",30,4938}, {"megaduck",90,4948}, {"supervision",207,4959},
    {"appleii",86,4942}, {"bbcmicro",37,5013}, {"cdi",133,4917}, {"vic20",73,4945}, {"zx81",77,5010},
    {"plus4",99,5007}, {"pc88",221,4933}, {"pc98",208,4934}, {"x1",220,4977}, {"windows",138,1},
    {"xbox",32,14}, {"xbox360",33,15}, {"arduboy",263,-1}, {"tic80",222,-1}, {"uzebox",216,-1},
};

PlatformIds platformForSystem(const std::string& romDir,
                              const std::string& shortname,
                              const std::string& name,
                              const std::string& manualSsId) {
    PlatformIds out;
    if (const auto* row = nanoscrapematch::systemRow(kPlatforms, romDir, shortname, name)) {
        out.ss = row->ss;
        out.tgdb = row->tgdb;
    }
    const int typed = nanoscrapematch::typedPlatformId(manualSsId);
    if (typed > 0) out.ss = typed;
    return out;
}

// ---------------------------------------------------------------------------
// Extra media
// ---------------------------------------------------------------------------
const ExtraMediaType kExtraMedia[] = {
    {"screenshot",    "Screenshots",    "screenshots",   "ss",                     "screenshot",  nullptr, EXTRA_IMAGE, "Screenshot"},
    {"titlescreen",   "Title Screens",  "titlescreens",  "sstitle",                "titlescreen", nullptr, EXTRA_IMAGE, "Title Screen"},
    {"backcover",     "Back Covers",    "backcovers",    "box-2D-back",            "boxart",      "back",  EXTRA_IMAGE, "Back Cover"},
    {"3dbox",         "3D Boxes",       "3dboxes",       "box-3D",                 nullptr,       nullptr, EXTRA_IMAGE, "3D Box"},
    {"physicalmedia", "Physical Media", "physicalmedia", "support-2D",             nullptr,       nullptr, EXTRA_IMAGE, "Physical Media"},
    {"marquee",       "Marquees",       "marquees",      "wheel-hd,wheel",         "clearlogo",   nullptr, EXTRA_IMAGE, "Marquee"},
    {"miximage",      "Mix Images",     "miximages",     "mixrbv2,mixrbv1",        nullptr,       nullptr, EXTRA_IMAGE, "Mix Image"},
    {"manual",        "Manuals",        "manuals",       "manuel",                 nullptr,       nullptr, EXTRA_PDF, "Manual"},
    {"video",         "Videos",         "videos",        "video-normalized,video", nullptr,       nullptr, EXTRA_VIDEO, "Video"},
};
const int kExtraMediaCount = (int)(sizeof(kExtraMedia) / sizeof(kExtraMedia[0]));

// Record where the service has an extra medium, for fetchExtraMedia: (address, format), best first.
static void offerExtraMedia(ExtraMediaJob& x, std::vector<std::pair<std::string, std::string>> offers) {
    x.offered = !offers.empty();
    if (offers.empty()) return;
    x.url = offers[0].first;
    x.ext = offers[0].second;
    offers.erase(offers.begin());
    x.others = std::move(offers);
}

bool fetchExtraMedia(ExtraMediaJob& x, const std::string& tmpTag, const std::function<bool()>& cancelled) {
    if (!x.offered) return false;
    const int kind = kExtraMedia[x.type].kind;
    // Only the extensions the media lookup knows, so a saved file is always found again.
    static const char* kImg[] = {"png", "jpg", "jpeg", "webp", nullptr};
    static const char* kVid[] = {"mp4", "mkv", "webm", "avi", nullptr};
    static const char* kPdf[] = {"pdf", nullptr};
    const char** known = kind == EXTRA_PDF ? kPdf : kind == EXTRA_VIDEO ? kVid : kImg;
    const curl_off_t cap = kind == EXTRA_VIDEO ? kMaxVideoBytes : kind == EXTRA_PDF ? kMaxManualBytes : kMaxImageBytes;
    std::vector<std::pair<std::string, std::string>> offers = {{x.url, x.ext}};
    offers.insert(offers.end(), x.others.begin(), x.others.end());
    mkdirsFor(x.stem);
    Downloading what(kExtraMedia[x.type].one);
    for (const auto& offer : offers) {
        std::string ext = offer.second;
        for (auto& c : ext) c = (char)tolower((unsigned char)c);
        bool extOk = false;
        for (const char** e = known; *e; e++) if (ext == *e) extOk = true;
        if (!extOk) ext = known[0];
        if (ext == "jpeg") ext = "jpg";
        const std::string dest = x.stem + "." + ext, tmp = dest + ".tmp-" + tmpTag;
        const Got got = curlToFile(offer.first, {}, tmp, kPictureSecs, kind != EXTRA_IMAGE, cancelled, cap);
        if (got == Got::Gone) continue;
        if (got != Got::Yes) {
            x.offline = got == Got::No && tNoConnection;
            return false;
        }
        const bool usable = kind == EXTRA_PDF ? looksLikePdf(tmp) : kind == EXTRA_VIDEO ? looksLikeVideo(tmp)
                                              : nanoscrapefetch::pictureThere(tmp);
        if (!usable) { unlink(tmp.c_str()); continue; }
        if (rename(tmp.c_str(), dest.c_str()) != 0) { unlink(tmp.c_str()); return false; }
        for (const char** e = known; *e; e++)
            if (ext != *e) unlink((x.stem + "." + *e).c_str());
        x.written = dest;
        return true;
    }
    x.offered = false;   // the service has no usable file of it: treat it as not offered
    return false;
}

// ---------------------------------------------------------------------------
// Region preference + media selection
// ---------------------------------------------------------------------------
// Region preference, mirroring es-de's ScreenScraper fallback chain
// ({region, wor, us, ss, eu, jp, cus}). The requested region is tried first, then
// the universal fallbacks; "ss" picks up media for unofficial titles.
static std::vector<std::string> regionOrder(const std::string& region) {
    std::vector<std::string> base = {"wor", "us", "ss", "eu", "jp", "cus"};
    std::string r = region.empty() ? "us" : region;
    std::vector<std::string> out;
    out.push_back(r);
    for (const std::string& b : base) if (b != r) out.push_back(b);
    return out;
}

// es-de hashes only files up to a size cap (default 32 MB, extended 800 MB) and
// matches larger files (CD/DVD images) by name. 128 MB covers every cartridge
// system while skipping disc images, keeping the worker responsive on eMMC.
static const off_t kHashMaxBytes = 128LL * 1024 * 1024;

// ---------------------------------------------------------------------------
// ScreenScraper.fr
// ---------------------------------------------------------------------------
// ScreenScraper's plain-text errors are in French: the known ones in the user's language, others as
// sent. *gameOnly: about this game's request alone (not the service or the account).
static std::string ssErrorText(const std::string& body, const Credentials& cred, bool* gameOnly) {
    std::string low;
    for (unsigned char c : body) low += (char)tolower(c);
    static const struct { const char* match; const char* text; bool game; } kKnown[] = {
        {"systemid obligatoire", "ScreenScraper needs this game's system or a CRC to find it.", true},
        {"crc, md5 ou sha1", "ScreenScraper rejected this game's checksum.", true},
        {"nom du fichier", "ScreenScraper rejected this game's file name.", true},
        {"identifiants d\xc3\xa9veloppeur", "ScreenScraper did not accept the developer login.", false},
        {"identifiants developpeur", "ScreenScraper did not accept the developer login.", false},
        {"erreur de login", "ScreenScraper did not accept the login. Check the user name and password.", false},
        {"faite du tri", "ScreenScraper has had too many unknown games from this account today. Try again tomorrow.", false},
        {"quota de scrape", "ScreenScraper's daily scrape limit for this account is used up. Try again tomorrow.", false},
        {"threads", "ScreenScraper is busy for this account (too many scrapes at once). Try again shortly.", false},
        {"blacklist", "ScreenScraper has blocked this app.", false},
        {"api ferm", "ScreenScraper's API is closed right now. Try again later.", false},
        {"api closed", "ScreenScraper's API is closed right now. Try again later.", false},
    };
    *gameOnly = false;
    for (const auto& k : kKnown)
        if (low.find(k.match) != std::string::npos) { *gameOnly = k.game; return trDyn(k.text); }
    // A reply that repeats the request (a proxy's error page) holds the logins: not shown, not kept.
    for (const std::string& secret : {std::string("devpassword"), std::string("sspassword"), cred.ssDevPw, cred.ssPass})
        if (!secret.empty() && (low.find(secret) != std::string::npos || body.find(secret) != std::string::npos))
            return trDyn("ScreenScraper request failed");
    std::string t = body.size() > 120 ? body.substr(0, 120) : body;
    while (!t.empty() && (t.back() == '\n' || t.back() == '\r' || t.back() == ' ')) t.pop_back();
    return std::string(trDyn("ScreenScraper: ")) + t;
}

static ScrapeOutcome scrapeScreenScraper(const Credentials& cred,
                                         const std::string& romPath,
                                         const std::string& displayName,
                                         const PlatformIds& plat,
                                         bool wantBox, bool wantFan,
                                         const std::string& cacheDir,
                                         const std::string& tmpTag,
                                         const std::string& queryName,
                                         std::vector<ExtraMediaJob>* extras,
                                         const std::function<bool()>& cancelled,
                                         const ArtDest& dest) {
    ScrapeOutcome r;
    if (cred.ssDevId.empty() || cred.ssDevPw.empty()) {
        r.credMissing = true;
        r.error = "ScreenScraper developer credentials not set";
        return r;
    }
    const std::string key   = cacheKey(romPath);
    const std::string resp  = respDir() + "/.resp-" + tmpTag + ".json";
    // A user title override drives romnom (crc + size still sent); otherwise the raw
    // filename as before. A game of ScummVM's list goes by its game ID, the name ScreenScraper's
    // ScummVM games carry (sky for Beneath a Steel Sky).
    std::string romnom = queryName.empty() ? baseName(romPath) : queryName;
    if (queryName.empty()) {
        const std::string gameId = nanoscummvm::mirrorGameId(romPath);
        if (!gameId.empty()) romnom = gameId;
    }
    // An Android Games file only names the game's package, so there is nothing to hash or match
    // as a ROM: search by the game's name instead. So is a file with no CRC (one too big to hash)
    // of a system ScreenScraper has no id for: jeuInfos.php needs one of the two.
    bool byName = romPath.size() > 4 && romPath.compare(romPath.size() - 4, 4, ".app") == 0;
    const std::string crc = byName ? std::string() : crc32File(romPath, kHashMaxBytes, cancelled);
    if (!byName && plat.ss <= 0 && crc.empty()) byName = true;

    std::vector<std::pair<std::string, std::string>> q = {
        {"devid", cred.ssDevId}, {"devpassword", cred.ssDevPw},
        {"softname", cred.ssSoftname.empty() ? std::string("gammaos-nano") : cred.ssSoftname},
        {"output", "json"},
    };
    if (!cred.ssUser.empty()) { q.push_back({"ssid", cred.ssUser}); q.push_back({"sspassword", cred.ssPass}); }
    if (plat.ss > 0) q.push_back({"systemeid", std::to_string(plat.ss)});
    const std::string recherche = nanoscrapematch::cleanName(queryName.empty() ? stripExt(baseName(romPath)) : queryName);
    if (byName) {
        q.push_back({"recherche", recherche});
    } else {
        q.push_back({"romnom", romnom});
        if (!crc.empty()) q.push_back({"crc", crc});
        off_t fsz = 0; if (fileExistsNonEmpty(romPath, &fsz)) q.push_back({"romtaille", std::to_string((long long)fsz)});
    }

    const char* api = byName ? "https://api.screenscraper.fr/api2/jeuRecherche.php"
                             : "https://api.screenscraper.fr/api2/jeuInfos.php";
    const std::string body = askApi(api, q, resp, cancelled);
    if (body.empty()) {
        requestFailed(r, trDyn("ScreenScraper request failed")); return r;
    }
    // ScreenScraper returns a plain-text error (not JSON) on auth / quota / no-game. Only "not found"
    // says the game is unknown; anything else (bad login, quota or thread limits, a server error
    // page, a cut-off reply) is a temporary failure, tried again next time.
    if (body[0] != '{' && body[0] != '[') {
        if (body.find("non trouv") != std::string::npos) {
            r.notFound = true;
            r.error = "No match";
        } else {
            bool gameOnly = false;
            r.error = ssErrorText(body, cred, &gameOnly);
            r.networkFail = !gameOnly;   // a request this game alone could not make is no outage
            r.refused = !gameOnly && nanoscrapefetch::accountRefused(body);
        }
        return r;
    }
    njson::Value root;
    if (!njson::parse(body, &root)) { r.networkFail = true; r.error = trDyn("ScreenScraper: bad JSON"); return r; }
    // A reply with no "response" is an error page, not an answer about the game: tried again next time.
    if (!root.isObject() || !root.find("response") || !root.find("response")->isObject()) {
        r.networkFail = true; r.error = trDyn("ScreenScraper: bad JSON"); return r;
    }
    const njson::Value* jeu = nullptr;
    if (const njson::Value* rp = root.find("response")) {
        if (!byName) {
            jeu = rp->find("jeu");
        } else if (const njson::Value* jeux = rp->find("jeux")) {
            // A search also returns games that only share a word, and the first is often another one of a
            // series: the one whose name is asked for, else the closest. No match is a list holding one
            // empty game.
            if (jeux->isArray()) {
                std::vector<nanoscrapematch::Listed> listed(jeux->arr.size());
                for (size_t i = 0; i < listed.size(); i++) {
                    const njson::Value* noms = jeux->arr[i].isObject() ? jeux->arr[i].find("noms") : nullptr;
                    if (!noms || !noms->isArray()) continue;
                    for (const auto& nm : noms->arr) listed[i].names.push_back(nm.getString("text"));
                }
                const int at = nanoscrapematch::closestGame(recherche, listed, false);
                if (at >= 0) jeu = &jeux->arr[(size_t)at];
            }
        }
    }
    if (!jeu || !jeu->isObject()) { r.notFound = true; r.error = "No match"; return r; }

    std::vector<std::string> regs = regionOrder(cred.region);

    // Title: noms[] are keyed by REGION only (ScreenScraper has no per-name
    // language field, unlike synopsis/genre which use "langue"). Prefer
    // English-speaking regions in a fixed order (independent of the media `regs`
    // chain) so we never default to the French community ("ss"/"cus"/"fr") title.
    // An English Scrape Region (us/eu/wor) is honoured first.
    {
        std::vector<std::string> titleRegs = {"us", "wor", "eu", "uk", "au", "ca"};
        if (cred.region == "eu" || cred.region == "us" || cred.region == "wor") {
            std::string r0 = cred.region;
            titleRegs.erase(std::remove(titleRegs.begin(), titleRegs.end(), r0),
                            titleRegs.end());
            titleRegs.insert(titleRegs.begin(), r0);
        }
        std::string picked;
        if (const njson::Value* noms = jeu->find("noms")) {
            if (noms->isArray() && !noms->arr.empty()) {
                // Pass 1: strict English-region preference.
                for (const std::string& want : titleRegs) {
                    for (const auto& nm : noms->arr) {
                        if (nm.getString("region") != want) continue;
                        std::string tx = nm.getString("text");
                        if (!tx.empty()) { picked = tx; break; }
                    }
                    if (!picked.empty()) break;
                }
                // Pass 2: world / Japanese (romanised) before any French entry.
                if (picked.empty()) {
                    static const char* kFallback[] = {"wor", "us", "jp"};
                    for (const char* want : kFallback) {
                        for (const auto& nm : noms->arr) {
                            if (nm.getString("region") != want) continue;
                            std::string tx = nm.getString("text");
                            if (!tx.empty()) { picked = tx; break; }
                        }
                        if (!picked.empty()) break;
                    }
                }
            }
        }
        r.title = picked;
    }
    // Do NOT fall back to jeu["nom"] (account-region/language default, French for
    // the shipped dev account); use the local filename instead.
    if (r.title.empty()) r.title = stripExt(displayName);

    // Game metadata for the Information screen (best effort). language-/region-preferred.
    auto langText = [](const njson::Value* arr) -> std::string {
        if (!arr || !arr->isArray() || arr->arr.empty()) return std::string();
        std::string first, picked;
        for (const auto& o : arr->arr) {
            std::string lg = o.getString("langue"), tx = o.getString("text");
            if (first.empty()) first = tx;
            if (lg == "en" && picked.empty()) picked = tx;
        }
        return picked.empty() ? first : picked;
    };
    r.synopsis = langText(jeu->find("synopsis"));
    if (const njson::Value* gs = jeu->find("genres")) {
        if (gs->isArray() && !gs->arr.empty()) {
            const njson::Value* gp = &gs->arr[0];
            for (const auto& g : gs->arr) if (g.getString("principale") == "1") { gp = &g; break; }
            r.genre = langText(gp->find("noms"));
        }
    }
    if (const njson::Value* jo = jeu->find("joueurs")) r.players = jo->getString("text");
    if (const njson::Value* nt = jeu->find("note")) { std::string v = nt->getString("text"); if (!v.empty()) r.rating = v + "/20"; }
    if (const njson::Value* ds = jeu->find("dates")) {
        if (ds->isArray() && !ds->arr.empty()) {
            std::vector<std::pair<std::string, std::string>> dates;
            for (const auto& d : ds->arr) dates.emplace_back(d.getString("region"), d.getString("text"));
            r.releaseDate = nanoscrapematch::textByRegion(dates, regs);
        }
    }
    if (const njson::Value* dv = jeu->find("developpeur")) r.developer = dv->getString("text");
    if (const njson::Value* ed = jeu->find("editeur")) r.publisher = ed->getString("text");
    htmlUnescape(r.synopsis); htmlUnescape(r.genre); htmlUnescape(r.players);
    htmlUnescape(r.developer); htmlUnescape(r.publisher); htmlUnescape(r.releaseDate);

    r.matched = true;
    const njson::Value* medias = jeu->find("medias");
    if (!medias || !medias->isArray()) { r.error = "No media"; return r; }

    std::vector<nanoscrapematch::Medium> all;
    for (const auto& m : medias->arr) {
        nanoscrapematch::Medium e;
        e.type = m.getString("type");
        e.region = m.getString("region");
        e.url = m.getString("url");
        e.format = m.getString("format");
        all.push_back(std::move(e));
    }
    auto urls = [&](const std::vector<std::string>& types) {
        std::vector<std::string> out;
        for (size_t i : nanoscrapematch::mediaOrder(all, types, regs)) out.push_back(all[i].url);
        return out;
    };

    bool unreachable = false;
    // Cover = box-2D (es-de media_cover); 3D box is the fallback.
    if (wantBox)
        unreachable |= takeArt(urls({"box-2D", "box-3D"}), dest.box, cacheDir + "/" + key + ".box.png", dest.keep, 1,
                               tmpTag, cancelled, &r);
    // Background = fanart (es-de media_fanart); fall back to an in-game screenshot then the title screen when
    // no dedicated fanart exists.
    if (wantFan)
        unreachable |= takeArt(urls({"fanart", "ss", "sstitle"}), dest.fan, cacheDir + "/" + key + ".fan.jpg",
                               dest.keep, 2, tmpTag, cancelled, &r);
    if (extras) {
        for (auto& x : *extras) {
            std::vector<std::string> types;
            std::string list = kExtraMedia[x.type].ssTypes;
            for (size_t s = 0; s <= list.size();) {
                size_t c = list.find(',', s);
                if (c == std::string::npos) c = list.size();
                types.push_back(list.substr(s, c - s));
                s = c + 1;
            }
            std::vector<std::pair<std::string, std::string>> offers;
            for (size_t i : nanoscrapematch::mediaOrder(all, types, regs)) offers.emplace_back(all[i].url, all[i].format);
            offerExtraMedia(x, std::move(offers));
        }
    }
    r.ok = !r.boxFile.empty() || !r.fanFile.empty();
    if (unreachable && !r.ok) { r.networkFail = true; r.error = trDyn("ScreenScraper request failed"); }
    return r;
}

// ---------------------------------------------------------------------------
// TheGamesDB resource maps (genre / developer / publisher id -> name). The game
// records reference these by numeric id; the names live in three separate static
// lists. Each is fetched ONCE per scrape (at the first TheGamesDB game that has such
// an id; tried at most three times when it fails), cached in a file-static, and freed
// when the worker finishes (freeTgdbResources, called from the scrape worker). TheGamesDB
// jobs run on one thread and only one scrape runs at a time, so no locking is needed.
// Nothing is held at idle.
// ---------------------------------------------------------------------------
namespace {
struct TgdbResMap {
    std::map<int, std::string> names;
    int tries = 0;
    bool loaded = false;
};
TgdbResMap gTgdbGenres, gTgdbDevelopers, gTgdbPublishers;

// Fetch one resource endpoint (Genres/Developers/Publishers) and fold its
// {idstr:{id,name}} object into id->name. false: no usable answer.
bool loadTgdbResMap(const std::string& key, const char* endpoint,
                    const char* member, const std::string& resp,
                    std::map<int, std::string>& out, const std::function<bool()>& cancelled) {
    std::vector<std::pair<std::string, std::string>> q = {{"apikey", key}};
    std::string url = std::string("https://api.thegamesdb.net/v1/") + endpoint;
    const std::string body = askApi(url, q, resp, cancelled);
    njson::Value root;
    if (body.empty() || !njson::parse(body, &root)) return false;
    const njson::Value* data = root.find("data");
    const njson::Value* m = data ? data->find(member) : nullptr;
    if (!m || !m->isObject()) return false;
    for (const auto& kv : m->obj) {
        int id = kv.second.getInt("id", -1);
        std::string nm = kv.second.getString("name");
        if (id >= 0 && !nm.empty()) out[id] = nm;
    }
    return true;
}

// The name of the first known id in a game's int-array field (which is also the list's name in the
// endpoint's answer). The list is only asked for when the game has such an id.
std::string tgdbResName(const njson::Value* game, const char* field, const char* endpoint, TgdbResMap& map,
                        const std::string& key, const std::string& resp, const std::function<bool()>& cancelled) {
    const njson::Value* a = game ? game->find(field) : nullptr;
    if (!a || !a->isArray() || a->arr.empty()) return "";
    if (!map.loaded && map.tries < 3) {
        map.tries++;
        map.loaded = loadTgdbResMap(key, endpoint, field, resp, map.names, cancelled);
    }
    for (const auto& e : a->arr) {
        if (!e.isNumber()) continue;
        auto it = map.names.find(e.asInt());
        if (it != map.names.end()) return it->second;
    }
    return "";
}
}  // namespace

// Free the cached TheGamesDB resource maps (called by the scrape worker on finish so
// nothing lingers at idle). Idempotent.
void freeTgdbResources() {
    gTgdbGenres = TgdbResMap();
    gTgdbDevelopers = TgdbResMap();
    gTgdbPublishers = TgdbResMap();
}

// ---------------------------------------------------------------------------
// TheGamesDB
// ---------------------------------------------------------------------------
static ScrapeOutcome scrapeTheGamesDb(const Credentials& cred,
                                      const std::string& romPath,
                                      const std::string& displayName,
                                      const PlatformIds& plat,
                                      bool wantBox, bool wantFan,
                                      const std::string& cacheDir,
                                      const std::string& tmpTag,
                                      const std::string& queryName,
                                      std::vector<ExtraMediaJob>* extras,
                                      const std::function<bool()>& cancelled,
                                      const ArtDest& dest) {
    ScrapeOutcome r;
    if (cred.tgdbKey.empty()) {
        r.credMissing = true;
        r.error = "TheGamesDB API key not set";
        return r;
    }
    const std::string key   = cacheKey(romPath);
    const std::string resp  = respDir() + "/.resp-" + tmpTag + ".json";
    // A user title override drives the name query (still cleaned of region/version
    // tags); otherwise the filename stem as before.
    const std::string qname = queryName.empty()
        ? nanoscrapematch::cleanName(stripExt(baseName(romPath)))
        : nanoscrapematch::cleanName(queryName);

    // 1) ByGameName -> game id. fields includes "platform" so we can prefer a
    // result on the requested platform; filter[platform] also narrows server-side. "alternates" are a
    // game's other names, which the search matches too.
    std::vector<std::pair<std::string, std::string>> q = {
        {"apikey", cred.tgdbKey},
        {"fields", "players,publishers,developers,genres,overview,platform,rating,release_date,alternates"},
        {"name", qname},
    };
    if (plat.tgdb > 0) q.push_back({"filter[platform]", std::to_string(plat.tgdb)});
    const std::string body = askApi("https://api.thegamesdb.net/v1/Games/ByGameName", q, resp, cancelled);
    if (body.empty()) {
        requestFailed(r, trDyn("TheGamesDB request failed")); return r;
    }
    njson::Value root;
    if (!njson::parse(body, &root)) { r.networkFail = true; r.error = trDyn("TheGamesDB: bad response"); return r; }
    int code = root.getInt("code", 0);
    if (code == 403 || code == 401) { r.networkFail = true; r.refused = true; r.error = trDyn("TheGamesDB: invalid API key"); return r; }

    const njson::Value* data = root.find("data");
    const njson::Value* games = data ? data->find("games") : nullptr;
    if (!games || !games->isArray() || games->arr.empty()) {
        // Only a successful reply with no game says the game is unknown. Any other code (a rate
        // limit, a server error, maintenance) tells nothing about it: tried again next time.
        if (code != 200) { r.networkFail = true; r.error = trDyn("TheGamesDB: bad response"); return r; }
        r.notFound = true; r.error = "No match"; return r;
    }

    int gameId = -1;
    // The game whose name is asked for, else the closest, on the requested platform before any other. The
    // first result is often another one of a series (Sonic 2 for Sonic): it is no match for being first.
    std::vector<nanoscrapematch::Listed> listed(games->arr.size());
    for (size_t i = 0; i < listed.size(); i++) {
        const njson::Value& g = games->arr[i];
        listed[i].system = plat.tgdb <= 0 || g.getInt("platform", -1) == plat.tgdb;
        listed[i].names.push_back(g.getString("game_title"));
        const njson::Value* alternates = g.find("alternates");
        if (alternates && alternates->isArray())
            for (const auto& a : alternates->arr)
                if (a.isString()) listed[i].names.push_back(a.str);
    }
    const int at = nanoscrapematch::closestGame(qname, listed, true);
    if (at < 0) { r.notFound = true; r.error = "No match"; return r; }
    const njson::Value* gsel = &games->arr[(size_t)at];
    gameId = gsel->getInt("id", -1);
    r.title = gsel->getString("game_title");
    if (gameId < 0) { r.error = "No match"; return r; }
    if (r.title.empty()) r.title = stripExt(displayName);
    // Metadata. overview/players/rating/release_date are directly readable; genre,
    // developer and publisher are numeric ids resolved through the resource maps
    // (fetched once per scrape, freed on finish).
    r.synopsis = gsel->getString("overview");
    { int pl = gsel->getInt("players", 0); if (pl > 0) r.players = std::to_string(pl); }
    r.rating = gsel->getString("rating");
    r.releaseDate = gsel->getString("release_date");
    if (r.releaseDate.size() > 10) r.releaseDate = r.releaseDate.substr(0, 10);
    r.genre     = tgdbResName(gsel, "genres",     "Genres",     gTgdbGenres,     cred.tgdbKey, resp, cancelled);
    r.developer = tgdbResName(gsel, "developers", "Developers", gTgdbDevelopers, cred.tgdbKey, resp, cancelled);
    r.publisher = tgdbResName(gsel, "publishers", "Publishers", gTgdbPublishers, cred.tgdbKey, resp, cancelled);
    htmlUnescape(r.synopsis); htmlUnescape(r.rating);
    htmlUnescape(r.genre); htmlUnescape(r.developer); htmlUnescape(r.publisher);
    // A lookup for the metadata alone (scrapeRom's metaOnly): no images request.
    if (!wantBox && !wantFan && (!extras || extras->empty())) { r.matched = true; return r; }

    // 2) Images -> boxart + fanart filenames. es-de fetches all image types and
    // filters client-side (no filter[type]) so screenshot/titlescreen remain as
    // background fallbacks.
    std::vector<std::pair<std::string, std::string>> q2 = {
        {"apikey", cred.tgdbKey}, {"games_id", std::to_string(gameId)},
    };
    const std::string body2 = askApi("https://api.thegamesdb.net/v1/Games/Images", q2, resp, cancelled);
    if (body2.empty()) {
        requestFailed(r, trDyn("TheGamesDB images request failed")); return r;
    }
    njson::Value root2;
    if (!njson::parse(body2, &root2)) { r.networkFail = true; r.error = trDyn("TheGamesDB: bad images response"); return r; }
    const njson::Value* d2 = root2.find("data");
    if (!d2) { r.error = "No media"; return r; }
    std::string base;
    if (const njson::Value* bu = d2->find("base_url")) {
        base = bu->getString("original");
        if (base.empty()) base = bu->getString("large");
        if (base.empty()) base = bu->getString("medium");
    }
    const njson::Value* images = d2->find("images");
    const njson::Value* arr = nullptr;
    if (images && images->isObject()) {
        // Keyed by the game id as a string; there is only the one we asked for.
        const njson::Value* byId = images->find(std::to_string(gameId));
        if (byId && byId->isArray()) arr = byId;
        else if (!images->obj.empty() && images->obj[0].second.isArray()) arr = &images->obj[0].second;
    }
    r.matched = true;
    if (base.empty() || !arr) { r.error = "No media"; return r; }

    // Every image of a type: those of the side asked for first, any other after them.
    auto findImg = [&](const char* type, const char* sidePref) {
        std::vector<std::string> out, rest;
        for (const auto& im : arr->arr) {
            const std::string fn = im.getString("filename");
            if (fn.empty() || im.getString("type") != type) continue;
            (!sidePref || im.getString("side") == sidePref ? out : rest).push_back(base + fn);
        }
        out.insert(out.end(), rest.begin(), rest.end());
        if (out.size() > 4) out.resize(4);
        return out;
    };

    bool unreachable = false;
    if (wantBox)
        unreachable |= takeArt(findImg("boxart", "front"), dest.box, cacheDir + "/" + key + ".box.png", dest.keep, 1,
                               tmpTag, cancelled, &r);
    if (wantFan)
        unreachable |= takeArt(findImg("fanart", nullptr), dest.fan, cacheDir + "/" + key + ".fan.jpg", dest.keep, 2,
                               tmpTag, cancelled, &r);
    if (extras) {
        for (auto& x : *extras) {
            const ExtraMediaType& t = kExtraMedia[x.type];
            if (!t.tgdbType) continue;
            std::vector<std::pair<std::string, std::string>> offers;
            for (const auto& im : arr->arr) {
                if (im.getString("type") != t.tgdbType) continue;
                if (t.tgdbSide && im.getString("side") != t.tgdbSide) continue;
                const std::string fn = im.getString("filename");
                if (fn.empty() || offers.size() >= 4) continue;
                const size_t dot = fn.find_last_of('.');
                offers.emplace_back(base + fn, dot == std::string::npos ? std::string() : fn.substr(dot + 1));
            }
            offerExtraMedia(x, std::move(offers));
        }
    }
    r.ok = !r.boxFile.empty() || !r.fanFile.empty();
    if (unreachable && !r.ok) { r.networkFail = true; r.error = trDyn("TheGamesDB images request failed"); }
    return r;
}

// ---------------------------------------------------------------------------
int screenScraperMaxThreads(const Credentials& cred, const std::string& /*cacheDir*/,
                            const std::function<bool()>& cancelled) {
    // Without a user account the limit cannot be read, and an unclear answer is not trusted.
    if (cred.ssDevId.empty() || cred.ssDevPw.empty() || cred.ssUser.empty()) return 1;
    const std::string resp = respDir() + "/.resp-limits.json";
    std::vector<std::pair<std::string, std::string>> q = {
        {"devid", cred.ssDevId}, {"devpassword", cred.ssDevPw},
        {"softname", cred.ssSoftname.empty() ? std::string("gammaos-nano") : cred.ssSoftname},
        {"output", "json"}, {"ssid", cred.ssUser}, {"sspassword", cred.ssPass},
    };
    const std::string body = askApi("https://api.screenscraper.fr/api2/ssuserInfos.php", q, resp, cancelled);
    njson::Value root;
    if (body.empty() || body[0] != '{' || !njson::parse(body, &root)) return 1;
    const njson::Value* rp = root.find("response");
    const njson::Value* user = rp ? rp->find("ssuser") : nullptr;
    const njson::Value* mt = user ? user->find("maxthreads") : nullptr;
    long n = 0;
    if (mt && mt->isNumber() && mt->num == (double)(long)mt->num) {
        n = (long)mt->num;
    } else if (mt && mt->isString() && !mt->str.empty() &&
               mt->str.find_first_not_of("0123456789") == std::string::npos && mt->str.size() < 4) {
        n = strtol(mt->str.c_str(), nullptr, 10);
    }
    if (n < 1) return 1;
    return (int)std::min<long>(n, kMaxScrapeThreads);
}

ScrapeOutcome scrapeRom(Engine engine, const Credentials& cred,
                        const std::string& romPath, const std::string& displayName,
                        const PlatformIds& plat, bool wantBox, bool wantFan,
                        const std::string& cacheDir, const std::string& tmpTag,
                        const std::string& queryName,
                        std::vector<ExtraMediaJob>* extras,
                        const std::function<bool()>& cancelled,
                        const ArtDest& dest, bool metaOnly) {
    if (engine == ENGINE_OFF || (!wantBox && !wantFan && !metaOnly && (!extras || extras->empty()))) {
        ScrapeOutcome r; r.error = "Scraping disabled"; return r;
    }
    if (engine == ENGINE_THEGAMESDB)
        return scrapeTheGamesDb(cred, romPath, displayName, plat, wantBox, wantFan, cacheDir, tmpTag, queryName, extras,
                                cancelled, dest);
    return scrapeScreenScraper(cred, romPath, displayName, plat, wantBox, wantFan, cacheDir, tmpTag, queryName, extras,
                               cancelled, dest);
}

} // namespace nanoscraper
} // namespace android
