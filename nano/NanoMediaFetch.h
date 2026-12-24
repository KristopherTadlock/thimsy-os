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

// NanoMediaFetch: what IPTV and Internet Radio fetch, and how they read it (CU-MEDIA-APPS).
//
// NanoHls (HLS playlists, segments, station pointers, endless radio), NanoIcyDemux's probe and the
// IPTV and radio list downloads (NanoMenuIptv.cpp, NanoMenuRadio.cpp) fetch through the Http seam
// (platform/seams/Http.h). On Android the seam runs the same /system/bin/curl words these sites ran
// before (platform/firmware/Http.cpp); on Linux it is libcurl. The rules here are the sites' own,
// moved out of them unchanged so both builds and the host tests share one copy (OA-73):
//
//   - the requests: the same User-Agent, timeouts, range and Shoutcast flags as before;
//   - the HLS text rules: URL resolution, master playlist variant choice, media playlist parsing,
//     the live media-sequence reset, station pointers (.pls, .m3u, .asx);
//   - the radio probe's byte sniff (Ogg page, confirmed ADTS frame);
//   - the list checks (an m3u-looking file of some size).
//
// Header-only: every function is inline and nothing here runs per frame. Only fetchText and
// fetchList call the seam; everything else is pure and unit-tested
// (nano/test/unit/media_apps/mediafetch_test.cpp).
#pragma once

#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cctype>
#include <string>
#include <vector>

#include "platform/seams/Http.h"

namespace android {
namespace mediafetch {

// The User-Agents the curl commands sent (-A).
constexpr const char* kIptvUserAgent = "gammaos-nano-iptv";
constexpr const char* kRadioUserAgent = "gammaos-nano-radio";

// A playlist or station pointer fetched as text (NanoHls): curl --max-time 15, as before. The cap is
// new with the seam (whose get needs one): no HLS playlist comes near it, and a direct media URL
// read as text stops there instead of filling memory for 15 seconds.
constexpr int kTextTimeoutSec = 15;
constexpr int64_t kTextCapBytes = 8LL * 1024 * 1024;
// A media segment or a direct stream (NanoHls): curl --max-time 20.
constexpr int kSegmentTimeoutSec = 20;
// The radio probe (NanoIcyDemux::probe): curl --max-time 8 -r 0-8191.
constexpr int kProbeTimeoutSec = 8;
constexpr int64_t kProbeBytes = 8192;
// The IPTV and radio lists: curl --max-time 30 -o. The parsers refuse a file over 64 MB, so a longer
// download is cut there (CapReached) and refused, as it was refused after the whole download before.
constexpr int kListTimeoutSec = 30;
constexpr int64_t kListCapBytes = 64LL * 1024 * 1024;
// curl's exit codes the HLS loops tell apart: 0 a clean end, 28 --max-time reached.
constexpr int kExitOk = 0;
constexpr int kExitTimeout = 28;

// ---- requests ------------------------------------------------------------------------------------

// A GET as the sites' "curl -s -L --max-time <timeoutSec> -A <userAgent> URL" made it.
inline nanoseam::http::Request request(const std::string& url, const char* userAgent, int timeoutSec) {
    nanoseam::http::Request r;
    r.url = url;
    r.userAgent = userAgent ? userAgent : "";
    r.timeoutSec = timeoutSec;
    r.followRedirects = true;
    return r;
}

// An Icecast or Shoutcast stream: "--http0.9 -H 'Icy-MetaData: 0'" (an ICY 200 answer is read as
// body; no metadata interleaved with the audio).
inline void askPlainIcy(nanoseam::http::Request* r) {
    r->acceptIcy = true;
    r->headers.push_back("Icy-MetaData: 0");
}

// The radio probe's request: the first kProbeBytes of the stream.
inline nanoseam::http::Request probeRequest(const std::string& url) {
    nanoseam::http::Request r = request(url, kRadioUserAgent, kProbeTimeoutSec);
    askPlainIcy(&r);
    r.rangeFirst = 0;
    r.rangeLast = kProbeBytes - 1;
    return r;
}

// The exit code the curl program would have given for a fetch, for the loops that tell a clean end
// (0) and a reached --max-time (28) from a drop. An error page is a clean end, as curl without
// --fail exits 0 after printing it (the firmware reports it as Ok, Linux as HttpError).
inline int exitCodeOf(const nanoseam::http::Response& r) {
    using nanoseam::http::Status;
    switch (r.status) {
        case Status::Ok:
        case Status::HttpError:
            return kExitOk;
        case Status::Timeout:
            return kExitTimeout;
        default:
            return r.transportCode != 0 ? r.transportCode : -1;
    }
}

// ---- URLs ----------------------------------------------------------------------------------------

inline std::string urlSchemeHost(const std::string& url) {
    const size_t s = url.find("://");
    if (s == std::string::npos) return std::string();
    const size_t h = url.find('/', s + 3);
    return (h == std::string::npos) ? url : url.substr(0, h);
}

inline std::string urlDir(const std::string& url) {
    const size_t q = url.find('?');
    const std::string base = (q == std::string::npos) ? url : url.substr(0, q);
    const size_t sl = base.rfind('/');
    return (sl == std::string::npos) ? base : base.substr(0, sl + 1);
}

// A possibly relative reference resolved against the playlist URL.
inline std::string urlResolve(const std::string& playlistUrl, const std::string& ref) {
    if (ref.compare(0, 7, "http://") == 0 || ref.compare(0, 8, "https://") == 0) return ref;
    if (ref.compare(0, 2, "//") == 0) {
        const size_t s = playlistUrl.find("://");
        const std::string scheme = (s == std::string::npos) ? "https" : playlistUrl.substr(0, s);
        return scheme + ":" + ref;
    }
    if (!ref.empty() && ref[0] == '/') return urlSchemeHost(playlistUrl) + ref;
    return urlDir(playlistUrl) + ref;
}

// The lower-case extension of the URL's last path segment (no query or fragment); "" if none.
inline std::string urlPathExt(const std::string& url) {
    const size_t s = url.find("://");
    std::string p = (s == std::string::npos) ? url : url.substr(s + 3);
    const size_t cut = p.find_first_of("?#");
    if (cut != std::string::npos) p = p.substr(0, cut);
    const size_t sl = p.rfind('/');
    const std::string seg = (sl == std::string::npos) ? p : p.substr(sl + 1);
    const size_t dot = seg.rfind('.');
    if (dot == std::string::npos) return std::string();
    std::string e = seg.substr(dot + 1);
    for (char& c : e) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return e;
}

// ---- HLS text ------------------------------------------------------------------------------------

inline bool looksLikePlaylist(const std::string& s) {
    return s.find("#EXTM3U") != std::string::npos;
}

// The first playable stream URL of a .pls, .m3u or .asx station pointer, resolved against baseUrl;
// "" if there is none.
inline std::string resolveStationPointer(const std::string& body, const std::string& baseUrl) {
    size_t pos = 0;
    while (pos < body.size()) {
        size_t eol = body.find('\n', pos);
        if (eol == std::string::npos) eol = body.size();
        std::string line = body.substr(pos, eol - pos);
        pos = eol + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        const size_t b = line.find_first_not_of(" \t");
        if (b == std::string::npos) continue;
        line = line.substr(b);
        if (line.empty()) continue;
        // PLS: FileN=URL
        if (line.size() > 4 && (line.compare(0, 4, "File") == 0 || line.compare(0, 4, "file") == 0)) {
            const size_t eq = line.find('=');
            if (eq != std::string::npos) {
                const std::string v = line.substr(eq + 1);
                if (v.compare(0, 4, "http") == 0) return urlResolve(baseUrl, v);
            }
            continue;
        }
        // ASX: <ref href="URL"/>
        size_t href = line.find("href=");
        if (href == std::string::npos) href = line.find("HREF=");
        if (href != std::string::npos) {
            const size_t q1 = line.find_first_of("\"'", href);
            if (q1 != std::string::npos) {
                const size_t q2 = line.find_first_of("\"'", q1 + 1);
                if (q2 != std::string::npos) {
                    const std::string v = line.substr(q1 + 1, q2 - q1 - 1);
                    if (v.compare(0, 4, "http") == 0) return urlResolve(baseUrl, v);
                }
            }
            continue;
        }
        // Plain M3U: a bare http(s) line (#EXTINF and comments skipped).
        if (line[0] == '#') continue;
        if (line.compare(0, 4, "http") == 0) return urlResolve(baseUrl, line);
    }
    return std::string();
}

// A master playlist's lowest-bandwidth variant, as written (resolve it against the master's URL);
// "" when the text has no variant. A variant without BANDWIDTH is taken only when it comes first
// (it then counts as 1 bit/s and no later variant replaces it); after a variant with a bandwidth it
// is never picked. This is how the player has always picked them (the most reliable choice on
// these devices).
inline std::string pickLowestVariant(const std::string& text) {
    std::string bestUrl;
    long bestBw = -1;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        const std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        if (line.compare(0, 18, "#EXT-X-STREAM-INF:") != 0) continue;
        long bw = 0;
        const size_t b = line.find("BANDWIDTH=");
        if (b != std::string::npos) bw = atol(line.c_str() + b + 10);
        // The next line that is neither blank nor a tag is the variant's URI.
        std::string vurl;
        while (pos < text.size()) {
            size_t e2 = text.find('\n', pos);
            if (e2 == std::string::npos) e2 = text.size();
            std::string l2 = text.substr(pos, e2 - pos);
            pos = e2 + 1;
            while (!l2.empty() && (l2.back() == '\r' || l2.back() == ' ')) l2.pop_back();
            if (l2.empty() || l2[0] == '#') continue;
            vurl = l2;
            break;
        }
        if (vurl.empty()) continue;
        if (bestBw < 0 || (bw > 0 && bw < bestBw)) {
            bestBw = bw > 0 ? bw : 1;
            bestUrl = vurl;
        }
    }
    return bestUrl;
}

inline bool isMasterPlaylist(const std::string& text) {
    return text.find("#EXT-X-STREAM-INF") != std::string::npos;
}

struct MediaPlaylist {
    int64_t mediaSeq = 0;               // #EXT-X-MEDIA-SEQUENCE (0 when absent)
    bool encrypted = false;             // an #EXT-X-KEY with a METHOD other than NONE
    bool endList = false;               // #EXT-X-ENDLIST: a whole (VOD) list
    std::vector<std::string> segments;  // the segment URIs, in order, as written
};

inline MediaPlaylist parseMediaPlaylist(const std::string& text) {
    MediaPlaylist p;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        if (line.empty()) continue;
        if (line[0] == '#') {
            if (line.compare(0, 22, "#EXT-X-MEDIA-SEQUENCE:") == 0) {
                p.mediaSeq = atoll(line.c_str() + 22);
            } else if (line.compare(0, 11, "#EXT-X-KEY:") == 0 && line.find("METHOD=NONE") == std::string::npos &&
                       line.find("METHOD=") != std::string::npos) {
                p.encrypted = true;
            } else if (line.compare(0, 14, "#EXT-X-ENDLIST") == 0) {
                p.endList = true;
            }
            continue;
        }
        p.segments.push_back(line);
    }
    return p;
}

// The last fetched sequence number after a live server renumbered its window (failover, encoder
// restart): when the whole new window lies below lastSeq none of it would ever be fetched, so the
// new window's start becomes the frontier. A window that only slid forward is left alone.
inline int64_t resyncLastSeq(int64_t lastSeq, const MediaPlaylist& p) {
    if (lastSeq >= 0 && !p.segments.empty() &&
        (p.mediaSeq + static_cast<int64_t>(p.segments.size()) - 1) < lastSeq) {
        return p.mediaSeq - 1;
    }
    return lastSeq;
}

// ---- the radio probe's sniff ---------------------------------------------------------------------

enum class IcySniff { kUnknown, kOgg, kAac };

// Ogg: an "OggS" page anywhere (a station streams from the live point, so rarely at offset 0). AAC:
// an ADTS sync (0xFFF, layer 00, which MP3 never has) confirmed by a second one a frame length
// later. Anything else (MP3, HLS) stays with the extractor.
inline IcySniff sniffIcy(const uint8_t* buf, size_t n) {
    for (size_t i = 0; i + 4 <= n; i++) {
        if (buf[i] == 'O' && buf[i + 1] == 'g' && buf[i + 2] == 'g' && buf[i + 3] == 'S') return IcySniff::kOgg;
    }
    for (size_t i = 0; i + 7 <= n; i++) {
        if (buf[i] != 0xFF || (buf[i + 1] & 0xF6) != 0xF0) continue;
        const int fl = ((buf[i + 3] & 0x3) << 11) | (static_cast<int>(buf[i + 4]) << 3) | (buf[i + 5] >> 5);
        if (fl >= 7 && i + static_cast<size_t>(fl) + 1 < n && buf[i + fl] == 0xFF && (buf[i + fl + 1] & 0xF6) == 0xF0) {
            return IcySniff::kAac;
        }
    }
    return IcySniff::kUnknown;
}

// ---- the lists -----------------------------------------------------------------------------------

// The first bytes of a list (NUL-terminated, as read): an #EXTM3U or #EXTINF playlist, or with
// bareUrls (the radio list) a list of http(s) URLs.
inline bool listHeadLooksRight(const char* head, bool bareUrls) {
    if (strstr(head, "#EXTM3U") || strstr(head, "#EXTINF")) return true;
    return bareUrls && (strstr(head, "http://") || strstr(head, "https://"));
}

// The downloaded list at `path`: longer than moreThanBytes, and its first 511 bytes look right.
inline bool listFileLooksRight(const std::string& path, int64_t moreThanBytes, bool bareUrls) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && static_cast<int64_t>(st.st_size) > moreThanBytes;
    if (ok) {
        char head[512] = {0};
        const ssize_t n = read(fd, head, sizeof(head) - 1);
        ok = n > 0 && listHeadLooksRight(head, bareUrls);
    }
    close(fd);
    return ok;
}

// ---- the fetches ---------------------------------------------------------------------------------

// A playlist or station pointer as text: what arrived, whatever the outcome (an empty string when
// nothing did), as the curl pipe gave it. `cancel` stops it (the player's teardown).
inline std::string fetchText(const std::string& url, const nanoseam::http::CancelFn& cancel) {
    if (!nanoseam::http::urlAllowed(url)) return std::string();
    std::string body;
    nanoseam::http::get(request(url, kIptvUserAgent, kTextTimeoutSec), &body, kTextCapBytes, cancel);
    return body;
}

// The IPTV or radio list from `url` into `dst` (a temporary name the caller renames into place).
// True only when the download completed and a list that looks right arrived. `dst` is removed first,
// so a stale file from an earlier run is never taken for this download. A download cut short (the
// timeout, a dropped connection, the cap) or an error the build can see (Linux: an answer of 400 or
// more) is refused and its file removed, so the caller keeps the list it had (CU-MEDIA-APPS-3).
// `cancel` stops it (the menu goes). `answered` (may be null): whether it failed for another reason than
// the network, so that the player is not told to connect: an error, a page that is no list, an address
// that cannot be asked, a full card.
inline bool fetchList(const std::string& url, const std::string& dst, const char* userAgent,
                      int64_t moreThanBytes, bool bareUrls,
                      const nanoseam::http::CancelFn& cancel = nanoseam::http::CancelFn(),
                      bool* answered = nullptr) {
    using nanoseam::http::Status;
    if (answered) *answered = true;
    if (!nanoseam::http::urlAllowed(url)) return false;
    unlink(dst.c_str());
    const nanoseam::http::Response r =
            nanoseam::http::download(request(url, userAgent, kListTimeoutSec), dst, nanoseam::http::ProgressFn(),
                                     cancel, kListCapBytes);
    if (answered) {
        *answered = r.status != Status::Network && r.status != Status::Timeout && r.status != Status::Tls &&
                    r.status != Status::Cancelled;
    }
    if (r.status != Status::Ok) {
        unlink(dst.c_str());
        return false;
    }
    return listFileLooksRight(dst, moreThanBytes, bareUrls);
}

}  // namespace mediafetch
}  // namespace android
