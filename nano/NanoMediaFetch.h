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
// before (platform/firmware/Http.cpp); on Linux it is libcurl. The rules here were moved out of the
// sites so both builds and the host tests share one copy (OA-73):
//
//   - the requests: the same User-Agent, timeouts, range and Shoutcast flags as before;
//   - the HLS text rules: URL resolution, master playlist variant choice, media playlist parsing,
//     the live media-sequence reset, station pointers (.pls, .m3u, .asx);
//   - which pages of an Ogg station are the music's;
//   - the radio probe's byte sniff (Ogg page, confirmed ADTS frame);
//   - the list checks (an m3u-looking file of some size).
//
// Header-only: every function is inline and nothing here runs per frame. Only fetchText, askStation
// and fetchList call the seam; everything else is pure and unit-tested
// (nano/test/unit/media_apps/mediafetch_test.cpp).
#pragma once

#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cctype>
#include <deque>
#include <string>
#include <utility>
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
// A media segment (NanoHls): curl --max-time 20.
constexpr int kSegmentTimeoutSec = 20;
// The radio probe (NanoIcyDemux::probe): curl --max-time 8 -r 0-8191.
constexpr int kProbeTimeoutSec = 8;
constexpr int64_t kProbeBytes = 8192;
// The IPTV and radio lists: curl --max-time 30 -o. The parsers refuse a file over 64 MB, so a longer
// download is cut there (CapReached) and refused, as it was refused after the whole download before.
constexpr int kListTimeoutSec = 30;
constexpr int64_t kListCapBytes = 64LL * 1024 * 1024;
// curl's exit codes the HLS loops tell apart: 0 a clean end, 22 an answer of 400 or more, 28 --max-time
// reached.
constexpr int kExitOk = 0;
constexpr int kExitHttpError = 22;
constexpr int kExitTimeout = 28;

// ---- requests ------------------------------------------------------------------------------------

// A GET as the sites' "curl -s -L --max-time <timeoutSec> -A <userAgent> URL" made it, and with -f: a
// server's error page is no playlist, no list and no music.
inline nanoseam::http::Request request(const std::string& url, const char* userAgent, int timeoutSec) {
    nanoseam::http::Request r;
    r.url = url;
    r.userAgent = userAgent ? userAgent : "";
    r.timeoutSec = timeoutSec;
    r.followRedirects = true;
    r.failOnError = true;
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
// (0), a refusal (22) and a reached --max-time (28) from a drop.
inline int exitCodeOf(const nanoseam::http::Response& r) {
    using nanoseam::http::Status;
    switch (r.status) {
        case Status::Ok:
            return kExitOk;
        case Status::HttpError:
            return kExitHttpError;
        case Status::Timeout:
            return kExitTimeout;
        default:
            return r.transportCode != 0 ? r.transportCode : -1;
    }
}

// Whether such an exit code says that the network failed (no route, no name, a drop, a broken handshake, the
// time was up), so that asking again may help. A refusal, an address that cannot be asked, a full drive, a
// stopped fetch and a redirect to something else than http (1) or in a circle (47) stay as they are.
inline bool connectionLost(int exitCode) {
    using nanoseam::http::Status;
    if (exitCode <= 0 || exitCode == 1 || exitCode == 47) return false;
    const Status s = nanoseam::http::statusForCurlCode(exitCode);
    return s == Status::Network || s == Status::Timeout || s == Status::Tls;
}

// ---- URLs ----------------------------------------------------------------------------------------

inline std::string urlSchemeHost(const std::string& url) {
    const size_t s = url.find("://");
    if (s == std::string::npos) return std::string();
    return url.substr(0, url.find_first_of("/?#", s + 3));
}

inline std::string urlDir(const std::string& url) {
    const std::string base = url.substr(0, url.find_first_of("?#"));
    if (base == urlSchemeHost(base)) return base + "/";   // "http://host": the folder is its root
    const size_t sl = base.rfind('/');
    return (sl == std::string::npos) ? base : base.substr(0, sl + 1);
}

// An http(s) address with its scheme in lower case, as the seam wants it ("HTTP://" is as good); "" for
// anything else.
inline std::string httpAddress(const std::string& s) {
    const size_t n = s.find("://");
    if (n != 4 && n != 5) return std::string();
    std::string scheme = s.substr(0, n);
    for (char& c : scheme) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    if (scheme != "http" && scheme != "https") return std::string();
    return scheme + s.substr(n);
}

// A possibly relative reference resolved against the URL its list came from. A blank and a single quote,
// which some lists leave in their file names, are escaped: curl refuses the one, the seam the other.
// "." and ".." are left to curl, which takes them out of every address.
inline std::string urlResolve(const std::string& listUrl, const std::string& reference) {
    std::string ref;
    for (char c : reference) {
        if (c == ' ') ref += "%20";
        else if (c == '\'') ref += "%27";
        else ref += c;
    }
    const std::string whole = httpAddress(ref);
    if (!whole.empty()) return whole;
    const size_t scheme = ref.find("://");
    if (scheme != std::string::npos && ref.find_first_of("/?#") > scheme) return ref;   // rtmp:// ...: refused by the seam
    if (ref.compare(0, 2, "//") == 0) {
        const size_t s = listUrl.find("://");
        return (s == std::string::npos ? std::string("https") : listUrl.substr(0, s)) + ":" + ref;
    }
    if (!ref.empty() && ref[0] == '/') return urlSchemeHost(listUrl) + ref;
    if (!ref.empty() && ref[0] == '?') return listUrl.substr(0, listUrl.find_first_of("?#")) + ref;
    return urlDir(listUrl) + ref;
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

// ---- lists as text -------------------------------------------------------------------------------

// The line at *pos without the blanks around it, and *pos behind it; false at the end of the text.
inline bool nextLine(const std::string& text, size_t* pos, std::string* line) {
    if (*pos >= text.size()) return false;
    size_t eol = text.find('\n', *pos);
    if (eol == std::string::npos) eol = text.size();
    const char* blank = " \t\r";
    size_t from = text.find_first_not_of(blank, *pos);
    if (from == std::string::npos || from > eol) from = eol;
    size_t to = eol;
    while (to > from && strchr(blank, text[to - 1])) to--;
    *line = text.substr(from, to - from);
    *pos = eol + 1;
    return true;
}

inline bool startsWith(const std::string& s, const char* with) { return s.compare(0, strlen(with), with) == 0; }

// Where a list's text begins: after a byte order mark (a Windows editor's) and blank lines.
inline size_t textStart(const std::string& s) {
    const size_t at = s.find_first_not_of(" \t\r\n", startsWith(s, "\xEF\xBB\xBF") ? 3 : 0);
    return at == std::string::npos ? s.size() : at;
}

// A playlist begins with #EXTM3U (RFC 8216, 4.3.1.1). A page or a media file that only has the word in it
// is none.
inline bool looksLikePlaylist(const std::string& s) { return s.compare(textStart(s), 7, "#EXTM3U") == 0; }

// Whether the beginning of an answer already shows that it is no playlist.
inline bool cannotBePlaylist(const std::string& head) {
    return head.size() - textStart(head) >= 7 && !looksLikePlaylist(head);
}

// An HLS playlist, not a plain M3U that names a station's addresses.
inline bool isHls(const std::string& text) {
    return looksLikePlaylist(text) && text.find("\n#EXT-X-") != std::string::npos;
}

// Whether an answer's first bytes are wholly text (a list, a page). Sound has control bytes among them; a
// Shoutcast head ("ICY 200 OK") is text, but sound follows it.
inline bool isText(const std::string& head) {
    if (head.empty() || startsWith(head, "ICY ")) return false;
    for (const char c : head) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u == 0x7F || (u < 0x20 && u != '\t' && u != '\r' && u != '\n')) return false;
    }
    return true;
}

// Whether an answer is a Shoutcast server's refusal ("ICY 401 Service Unavailable": the server is full, or
// has no source). Its status line comes as body (askPlainIcy), so curl reports no error for it.
inline bool icyRefuses(const std::string& head) {
    if (!startsWith(head, "ICY ") || head.size() < 7) return false;
    for (size_t i = 4; i < 7; i++) {
        if (!isdigit(static_cast<unsigned char>(head[i]))) return false;
    }
    return head[4] >= '4' && (head.size() == 7 || !isdigit(static_cast<unsigned char>(head[7])));
}

// The addresses of a .pls, .m3u or .asx station pointer, in order: a station with several servers names
// each, and the first one may be down. Empty when there is none.
inline std::vector<std::string> stationPointers(const std::string& body, const std::string& listUrl) {
    std::vector<std::string> out;
    const auto add = [&out, &listUrl](const std::string& entry) {
        if (!httpAddress(entry).empty()) out.push_back(urlResolve(listUrl, entry));
    };
    std::string low = body;
    for (char& c : low) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    // ASX: <ref href="URL"/>, any number on a line. The href of another tag (<moreinfo>, <banner>) is the
    // station's web page.
    for (size_t tag = low.find("<ref"); tag != std::string::npos; tag = low.find("<ref", tag + 4)) {
        const size_t href = low.find("href=", tag + 4), end = low.find('>', tag);
        if (href == std::string::npos || href > end || href + 6 > body.size()) continue;
        const char quote = body[href + 5];
        const size_t close = body.find(quote, href + 6);
        if ((quote != '"' && quote != '\'') || close == std::string::npos) continue;
        std::string url = body.substr(href + 6, close - href - 6);
        for (size_t amp = url.find("&amp;"); amp != std::string::npos; amp = url.find("&amp;", amp + 1)) {
            url.erase(amp + 1, 4);
        }
        add(url);
    }
    if (!out.empty()) return out;
    size_t pos = 0;
    std::string line;
    while (nextLine(body, &pos, &line)) {
        size_t n = 4;   // PLS: File<number>=URL
        while (n < line.size() && isdigit(static_cast<unsigned char>(line[n]))) n++;
        if (n > 4 && n < line.size() && line[n] == '=' && (startsWith(line, "File") || startsWith(line, "file"))) {
            const size_t v = line.find_first_not_of(" \t", n + 1);
            if (v != std::string::npos) add(line.substr(v));
        } else {
            add(line);   // M3U: the address alone on its line
        }
    }
    return out;
}

// ---- HLS -----------------------------------------------------------------------------------------

// The value of attribute `name` on a tag's line ("#EXT-X-...:A=1,B="x,y""), without its quotes; "" when it
// is not there. A name is looked for as a whole: AVERAGE-BANDWIDTH is no BANDWIDTH, and what stands inside
// quotes is no attribute.
inline std::string attribute(const std::string& line, const char* name) {
    size_t pos = line.find(':');
    while (pos != std::string::npos && pos + 1 < line.size()) {
        const size_t from = line.find_first_not_of(" ,", pos + 1);
        const size_t eq = from == std::string::npos ? from : line.find('=', from);
        if (eq == std::string::npos) break;
        const bool quoted = eq + 1 < line.size() && line[eq + 1] == '"';
        const size_t v = quoted ? eq + 2 : eq + 1;
        size_t end = line.find(quoted ? '"' : ',', v);
        if (end == std::string::npos) end = line.size();
        if (line.compare(from, eq - from, name) == 0) return line.substr(v, end - v);
        pos = quoted ? line.find(',', end) : end;
    }
    return std::string();
}

struct Variant {
    std::string uri;          // as written: resolve it against the address the master came from
    std::string audioGroup;   // its AUDIO attribute (audioRendition); "" when the sound is in it
};

// Whether a variant is sound without a picture: no RESOLUTION, and CODECS names only sound.
inline bool soundOnly(const std::string& streamInf) {
    std::string codecs = attribute(streamInf, "CODECS");
    if (codecs.empty() || !attribute(streamInf, "RESOLUTION").empty()) return false;
    codecs += ',';
    for (size_t pos = 0; pos < codecs.size(); pos = codecs.find(',', pos) + 1) {
        pos = codecs.find_first_not_of(' ', pos);
        bool sound = false;
        for (const char* c : {"mp4a", "ac-3", "ec-3", "ac-4", "opus", "Opus", "fLaC"}) {
            sound = sound || codecs.compare(pos, strlen(c), c) == 0;
        }
        if (!sound) return false;
    }
    return true;
}

// A master playlist's lowest-bandwidth variant (the most reliable choice on these devices); its uri is ""
// when the text has none. With `picture` (television) a variant with sound only, as Apple's guide has
// every master carry for bad connections, is taken only when there is no other. A variant without
// BANDWIDTH is taken only when it comes first (it then counts as 1 bit/s and no later variant replaces
// it); after a variant with a bandwidth it is never picked.
inline Variant pickLowestVariant(const std::string& text, bool picture) {
    Variant best;
    long long bestBw = -1;
    bool bestSound = false;
    size_t pos = 0;
    std::string line;
    while (nextLine(text, &pos, &line)) {
        if (!startsWith(line, "#EXT-X-STREAM-INF:")) continue;
        // The next line that is neither blank nor a tag is the variant's URI.
        std::string uri;
        for (size_t at = pos; nextLine(text, &at, &uri) && !startsWith(uri, "#EXT-X-STREAM-INF:"); pos = at) {
            if (!uri.empty() && uri[0] != '#') break;
        }
        if (uri.empty() || uri[0] == '#') continue;
        const long long bw = strtoll(attribute(line, "BANDWIDTH").c_str(), nullptr, 10);
        const bool sound = picture && soundOnly(line);
        if (bestBw < 0 || (bestSound && !sound) || (sound == bestSound && bw > 0 && bw < bestBw)) {
            bestBw = bw > 0 ? bw : 1;
            bestSound = sound;
            best.uri = uri;
            best.audioGroup = attribute(line, "AUDIO");
        }
    }
    return best;
}

// The playlist of the sound a variant keeps apart (#EXT-X-MEDIA:TYPE=AUDIO of its group): the group's
// default, else its first. "" when there is none, or when that sound is in the variant itself (no URI).
inline std::string audioRendition(const std::string& text, const std::string& group) {
    std::string first;
    bool any = false;
    size_t pos = 0;
    std::string line;
    while (!group.empty() && nextLine(text, &pos, &line)) {
        if (!startsWith(line, "#EXT-X-MEDIA:") || attribute(line, "TYPE") != "AUDIO" ||
            attribute(line, "GROUP-ID") != group) {
            continue;
        }
        const std::string uri = attribute(line, "URI");
        if (attribute(line, "DEFAULT") == "YES") return uri;
        if (!any) first = uri;
        any = true;
    }
    return first;
}

inline bool isMasterPlaylist(const std::string& text) {
    return text.find("#EXT-X-STREAM-INF") != std::string::npos;
}

// Bytes first..last of a file; first < 0: all of it.
struct ByteRange {
    int64_t first = -1;
    int64_t last = -1;
};

// "<length>[@<offset>]" (#EXT-X-BYTERANGE and #EXT-X-MAP's BYTERANGE); without an offset it begins at `next`.
inline ByteRange byteRange(const std::string& s, int64_t next) {
    constexpr long long kMost = INT64_MAX / 2;
    ByteRange r;
    char* end = nullptr;
    const long long n = strtoll(s.c_str(), &end, 10);
    const long long at = *end == '@' ? strtoll(end + 1, nullptr, 10) : next;
    if (n <= 0 || n > kMost || at < 0 || at > kMost) return r;
    r.first = at;
    r.last = at + n - 1;
    return r;
}

struct Segment {
    std::string uri;          // as written
    ByteRange range;          // #EXT-X-BYTERANGE: a part of the file
    double seconds = 0.0;     // #EXTINF
    bool encrypted = false;   // under an #EXT-X-KEY with a METHOD other than NONE
    std::string mapUri;       // #EXT-X-MAP: what a decoder needs before it (fragmented MP4); "" none
    ByteRange mapRange;
};

struct MediaPlaylist {
    int64_t mediaSeq = 0;               // #EXT-X-MEDIA-SEQUENCE (0 when absent)
    bool endList = false;               // #EXT-X-ENDLIST: a whole (VOD) list
    std::vector<Segment> segments;      // in order
};

inline MediaPlaylist parseMediaPlaylist(const std::string& text) {
    MediaPlaylist p;
    Segment s;           // the next one: the key and the map stay, the rest is its own
    std::string range;   // its #EXT-X-BYTERANGE
    size_t pos = 0;
    std::string line;
    while (nextLine(text, &pos, &line)) {
        if (line.empty()) continue;
        if (line[0] != '#') {
            s.uri = line;
            if (!range.empty()) {
                const bool goesOn = !p.segments.empty() && p.segments.back().uri == line;
                s.range = byteRange(range, goesOn ? p.segments.back().range.last + 1 : 0);
            }
            p.segments.push_back(s);
            s.range = ByteRange();
            s.seconds = 0.0;
            range.clear();
        } else if (startsWith(line, "#EXTINF:")) {
            s.seconds = strtod(line.c_str() + 8, nullptr);
        } else if (startsWith(line, "#EXT-X-MEDIA-SEQUENCE:")) {
            // Counted on from below: a number near the end of the range would run over it.
            const long long n = strtoll(line.c_str() + 22, nullptr, 10);
            p.mediaSeq = n < 0 ? 0 : n > INT64_MAX / 2 ? INT64_MAX / 2 : n;
        } else if (startsWith(line, "#EXT-X-KEY:")) {
            const std::string method = attribute(line, "METHOD");
            s.encrypted = !method.empty() && method != "NONE";
        } else if (startsWith(line, "#EXT-X-MAP:")) {
            s.mapUri = attribute(line, "URI");
            s.mapRange = byteRange(attribute(line, "BYTERANGE"), 0);
        } else if (startsWith(line, "#EXT-X-BYTERANGE:")) {
            range = line.substr(17);
        } else if (startsWith(line, "#EXT-X-ENDLIST")) {
            p.endList = true;
        }
    }
    return p;
}

// A live list this long is one a viewer may go back in (hours, on some channels), not the few segments
// around now: it is entered this far before its end, not at its oldest segment.
constexpr double kLongWindowSec = 120.0;
constexpr double kLiveStartSec = 30.0;

// The segment a list just opened begins with.
inline size_t firstSegment(const MediaPlaylist& p) {
    double total = 0.0;
    for (const Segment& s : p.segments) total += s.seconds;
    if (p.endList || total <= kLongWindowSec) return 0;
    size_t i = p.segments.size();
    for (double left = 0.0; i > 0 && left < kLiveStartSec;) left += p.segments[--i].seconds;
    return i;
}

// The last fetched sequence number after a live server renumbered its window (failover, encoder
// restart): when the whole new window lies below lastSeq none of it would ever be fetched, so the
// new window's start becomes the frontier. A window that only slid forward is left alone, and so is one
// that ends less than its own length below lastSeq: a server of the same channel that is a little behind
// the one asked before. Starting that one again would show the last half minute twice.
inline int64_t resyncLastSeq(int64_t lastSeq, const MediaPlaylist& p) {
    const int64_t n = static_cast<int64_t>(p.segments.size());
    return lastSeq >= 0 && n > 0 && p.mediaSeq + n - 1 < lastSeq - n ? p.mediaSeq - 1 : lastSeq;
}

// ---- films ---------------------------------------------------------------------------------------

// Where an MP4 film's index (its moov box) stands when it is behind the picture and the sound, as in a file
// not made for streaming; 0 when it comes before them or when `head`, the film's first bytes, does not say.
inline int64_t indexBehindFilm(const std::string& head) {
    const auto number = [&head](size_t at, size_t bytes) {
        uint64_t n = 0;
        for (size_t i = 0; i < bytes; i++) n = (n << 8) | static_cast<uint8_t>(head[at + i]);
        return n;
    };
    for (size_t at = 0; at + 16 <= head.size();) {
        const std::string type = head.substr(at + 4, 4);
        uint64_t size = number(at, 4);
        if (size == 1) size = number(at + 8, 8);   // a box of 4 GiB or more
        if (size < 8 || size > static_cast<uint64_t>(INT64_MAX / 2) || (at == 0 && type != "ftyp")) return 0;
        if (type == "moov" || type == "moof") return 0;
        if (type == "mdat") return static_cast<int64_t>(at + size);
        if (size >= head.size() - at) return 0;
        at += static_cast<size_t>(size);
    }
    return 0;
}

// ---- a station's bytes, cut into pages and frames -------------------------------------------------

// A connection that comes back goes on behind the bytes of the one that dropped, which can end in the
// middle of a page or a frame: its length then covers the beginning of what follows. So nothing is taken
// for a page or a frame before it proves to be a whole one, and what does not is looked through again.
struct Framed {
    size_t skip;   // bytes to drop: no page or frame begins in them
    size_t size;   // a whole one stands behind them; 0: not yet
    size_t want;   // with size 0: how many bytes are needed behind the dropped ones to say more
};

inline uint32_t le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

// The checksum of a whole Ogg page, its own field (bytes 22 to 25) taken as zero.
inline uint32_t oggCrc(const uint8_t* page, size_t n) {
    uint32_t crc = 0;
    for (size_t i = 0; i < n; i++) {
        crc ^= static_cast<uint32_t>(i >= 22 && i < 26 ? 0 : page[i]) << 24;
        for (int bit = 0; bit < 8; bit++) crc = (crc << 1) ^ ((crc & 0x80000000u) ? 0x04C11DB7u : 0u);
    }
    return crc;
}

// The first whole Ogg page.
inline Framed nextOggPage(const uint8_t* b, size_t n) {
    for (size_t i = 0;; i++) {
        const uint8_t* p = b + i;
        const size_t left = n - i;
        if (left < 27) return {i, 0, 27};
        if (memcmp(p, "OggS", 4) != 0) continue;
        const size_t head = 27 + static_cast<size_t>(p[26]);
        if (left < head) return {i, 0, head};
        size_t size = head;
        for (size_t s = 27; s < head; s++) size += p[s];
        if (left < size) return {i, 0, size};
        if (oggCrc(p, size) == le32(p + 22)) return {i, size, size};
    }
}

// The packets of a whole page: those that end on it to *done, the beginning of one that goes on on the
// next page into *open. False when that one passes kMaxOggPacket: no sound, no cover picture is that large.
constexpr size_t kMaxOggPacket = 16u * 1024 * 1024;
inline bool addOggPackets(const uint8_t* page, std::vector<uint8_t>* open, std::deque<std::vector<uint8_t>>* done) {
    const uint8_t* data = page + 27 + page[26];
    for (int s = 0; s < page[26]; s++) {
        const uint8_t len = page[27 + s];
        open->insert(open->end(), data, data + len);
        data += len;
        if (len == 255) continue;
        done->push_back(std::move(*open));
        open->clear();
    }
    return open->size() <= kMaxOggPacket;
}

// Whether a packet of FLAC in Ogg is sound (a frame's sync code) and not one of the headers before it. How
// many headers there are is not always said.
inline bool isFlacFrame(const std::vector<uint8_t>& packet) {
    return packet.size() >= 2 && packet[0] == 0xFF && (packet[1] & 0xFC) == 0xF8;
}

struct AdtsFrame {
    int profile = 0;     // the AAC object type, less one
    int rateIndex = 0;
    int channels = 0;    // the channel configuration
    size_t head = 0;     // the header's bytes, and the whole frame's
    size_t size = 0;
};

// An ADTS header, from its first 7 bytes.
inline bool readAdts(const uint8_t* p, AdtsFrame* f) {
    if (p[0] != 0xFF || (p[1] & 0xF6) != 0xF0) return false;
    f->profile = p[2] >> 6;
    f->rateIndex = (p[2] >> 2) & 0xF;
    f->channels = ((p[2] & 0x1) << 2) | (p[3] >> 6);
    f->head = (p[1] & 0x1) ? 7 : 9;
    f->size = (static_cast<size_t>(p[3] & 0x3) << 11) | (static_cast<size_t>(p[4]) << 3) | (p[5] >> 5);
    return f->rateIndex <= 11 && f->size >= f->head;
}

// Whether one decoder is for both.
inline bool sameAdts(const AdtsFrame& a, const AdtsFrame& b) {
    return a.profile == b.profile && a.rateIndex == b.rateIndex && a.channels == b.channels;
}

// Whether the frame at `p` (`n` bytes are there) begins sound in another format than the header `made`, which
// a decoder was made from. It does when the next frame's header says the same, as bytes in damaged sound can
// look like a header; kWait: that one is not there yet. A frame that names no channels (0: it lists them
// inside, as bilingual sound does) is no change, for its header is not enough to make a decoder from.
enum class AdtsTurn { kNone, kWait, kOther };
inline AdtsTurn adtsTurn(const uint8_t* made, const uint8_t* p, size_t n) {
    AdtsFrame now, f, behind;
    readAdts(made, &now);
    if (!readAdts(p, &f) || f.channels == 0 || sameAdts(now, f)) return AdtsTurn::kNone;
    if (n < f.size + 7) return AdtsTurn::kWait;
    return readAdts(p + f.size, &behind) && sameAdts(f, behind) ? AdtsTurn::kOther : AdtsTurn::kNone;
}

// The first whole ADTS frame. The sync code is short and stands in the sound too (a station is joined in
// the middle of a frame), so a frame counts when the next one's header, of the same kind, is right behind it.
inline Framed nextAdtsFrame(const uint8_t* b, size_t n) {
    for (size_t i = 0;; i++) {
        const uint8_t* p = b + i;
        const size_t left = n - i;
        if (left < 7) return {i, 0, 7};
        AdtsFrame f, behind;
        if (!readAdts(p, &f)) continue;
        if (left < f.size + 7) return {i, 0, f.size + 7};
        if (readAdts(p + f.size, &behind) && sameAdts(f, behind)) return {i, f.size, f.size};
    }
}

// ---- Ogg stations --------------------------------------------------------------------------------

// Which pages of an Ogg station are the music's. Icecast begins a new logical stream, with a serial number
// and headers of its own, at every song (chained streams); streams beside the music (multiplexed) all
// begin before its first data page.
class OggPages {
public:
    enum class Page {
        kOurs,
        kOther,     // of a stream beside the music
        kNewSong,   // the first page of the next song: its headers follow, for a decoder set up anew
        kLost,      // nothing but other pages for a while: the song's beginning was missed
    };
    // The page with this serial number; `begins`: it is the first of its stream.
    Page next(bool begins, uint32_t serial) {
        const bool song = begins && mPlaying;
        if (song || !mLocked) {
            mLocked = true;
            mSerial = serial;
            mPlaying = false;
        } else if (serial != mSerial) {
            return ++mOthers < kMaxOthers ? Page::kOther : Page::kLost;
        }
        mOthers = 0;
        if (!begins) mPlaying = true;
        return song ? Page::kNewSong : Page::kOurs;
    }

private:
    static constexpr int kMaxOthers = 64;
    bool mLocked = false;
    bool mPlaying = false;   // a page after the first was seen
    uint32_t mSerial = 0;
    int mOthers = 0;         // pages of other streams in a row
};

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

struct Text {
    std::string body;     // "" when nothing came
    std::string url;      // the address that answered, after every redirect: what the entries are relative to
    bool whole = false;   // false: cut short (a time limit, a drop); the line it broke off in is taken out
};

// Whether a poll's answer takes the place of the live list followed up to lastSeq. One cut short does when
// it brings something new: some servers end every answer in a way that curl takes for a drop. One that
// brings nothing new could be taken for a renumbered list (resyncLastSeq).
inline bool takesOver(const Text& next, int64_t lastSeq) {
    if (!looksLikePlaylist(next.body)) return false;
    if (next.whole) return true;
    const MediaPlaylist p = parseMediaPlaylist(next.body);
    return p.mediaSeq + static_cast<int64_t>(p.segments.size()) - 1 > lastSeq;
}

// A playlist or station pointer as text. `cancel` stops it (the player's teardown). playlistOnly: it also
// stops as soon as the beginning shows that this is none, which a channel's direct address is asked for
// first: an endless stream would be read for the whole time limit. Its first bytes come back as they are.
inline Text fetchText(const std::string& url, const nanoseam::http::CancelFn& cancel, bool playlistOnly) {
    Text t;
    t.url = url;
    if (!nanoseam::http::urlAllowed(url)) return t;
    nanoseam::http::Request req = request(url, kIptvUserAgent, kTextTimeoutSec);
    req.wantFinalUrl = true;
    const nanoseam::http::CancelFn stop = [&t, &cancel, playlistOnly] {
        return (cancel && cancel()) || (playlistOnly && cannotBePlaylist(t.body));
    };
    const nanoseam::http::Response r = nanoseam::http::get(req, &t.body, kTextCapBytes, stop);
    t.whole = r.ok();
    if (!r.finalUrl.empty()) t.url = r.finalUrl;
    const size_t lastLine = t.body.rfind('\n');
    const bool text = !playlistOnly || !cannotBePlaylist(t.body);
    if (!t.whole && text && lastLine != std::string::npos) t.body.resize(lastLine + 1);
    return t;
}

// A station as the radio opens it: the address to play and what its first bytes are.
struct Station {
    std::string url;
    IcySniff sniff = IcySniff::kUnknown;
    bool hls = false;   // an HLS list, whatever its address ends in
};

// A pointer names a station's servers: the first kMaxServers of them are asked. It may lead to another
// pointer (a directory's answer to a .pls), kMaxPointers in all, and no more than kMaxAsked addresses are
// asked for one station: a pointer that names itself comes to an end.
constexpr size_t kMaxServers = 4;
constexpr int kMaxPointers = 2;
constexpr size_t kMaxAsked = 8;

// One address of a station, and those it points to while `pointers` more may be followed. True, with *s
// filled, when one sent something that is no pointer.
inline bool askAddress(const std::string& url, int pointers, const nanoseam::http::CancelFn& cancel, size_t* asked,
                       Station* s) {
    if ((cancel && cancel()) || *asked >= kMaxAsked) return false;
    ++*asked;
    std::vector<std::string> to;
    const std::string ext = urlPathExt(url);
    if (ext == "pls" || ext == "asx" || ext == "m3u") {
        const Text pointer = fetchText(url, cancel, false);
        if (isHls(pointer.body)) {
            s->url = url;
            s->hls = true;
            return true;
        }
        to = stationPointers(pointer.body, pointer.url);
    }
    if (to.empty()) {
        // The first few KB (Range-limited; the cap and the 8 s timeout bound servers that ignore Range).
        std::string head;
        const nanoseam::http::Response r = nanoseam::http::get(probeRequest(url), &head, kProbeBytes, cancel);
        if (head.empty() || icyRefuses(head)) return false;
        if (isText(head)) {
            // Many addresses do not say that they are a pointer or an HLS list: the text does. The line it
            // was cut in is left out. An .m3u8 is no pointer: its entries are pieces of sound.
            std::string text = head;
            if (!r.ok() || text.size() >= static_cast<size_t>(kProbeBytes)) text.resize(text.rfind('\n') + 1);
            if (isHls(text)) {
                s->url = url;
                s->hls = true;
                return true;
            }
            if (ext != "m3u8") to = stationPointers(text, url);
        }
        if (to.empty()) {
            s->url = url;
            s->sniff = sniffIcy(reinterpret_cast<const uint8_t*>(head.data()), head.size());
            return true;
        }
    }
    for (size_t i = 0; pointers > 0 && i < to.size() && i < kMaxServers; i++) {
        if (askAddress(to[i], pointers - 1, cancel, asked, s)) return true;
    }
    return false;
}

// Asks the station at `url`, or, for a pointer (.pls, .m3u, .asx, or a text that is one), the addresses in
// it until one sends something: a station with several servers names each, and the first may be down. `url`
// itself when none did, or when it is an HLS list. `cancel` stops it.
inline Station askStation(const std::string& url, const nanoseam::http::CancelFn& cancel) {
    Station s;
    s.url = url;
    size_t asked = 0;
    askAddress(url, kMaxPointers, cancel, &asked, &s);
    return s;
}

// Whether something answered a fetch that ended like this, so that a player whose list did not come is not
// told to connect. Codes 1 (a station's "ICY 200 OK", a redirect to something else than http) and 47 (a
// redirect in a circle) come from a server; so does a time limit with bytes before it: a station's stream,
// which never ends. A stopped fetch and a program that did not start (-1) tell nothing.
inline bool somethingAnswered(const nanoseam::http::Response& r) {
    using nanoseam::http::Status;
    switch (r.status) {
        case Status::Network:
            return r.transportCode == 1 || r.transportCode == 47;
        case Status::Timeout:
            return r.bytes > 0;
        case Status::Tls:
        case Status::Cancelled:
            return false;
        default:
            return true;
    }
}

// The IPTV or radio list from `url` into `dst` (a temporary name the caller renames into place).
// True only when the download completed and a list that looks right arrived. `dst` is removed first,
// so a stale file from an earlier run is never taken for this download. A download cut short (the
// timeout, a dropped connection, the cap) or an answer of 400 or more is refused and its file removed, so the caller keeps the list it had (CU-MEDIA-APPS-3).
// `cancel` stops it (the menu goes). `answered` (may be null): whether it failed for another reason than
// the network, so that the player is not told to connect: an error, a page that is no list, a station's
// own address, an address that cannot be asked, a full card.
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
    if (answered) *answered = somethingAnswered(r);
    if (r.status != Status::Ok) {
        unlink(dst.c_str());
        return false;
    }
    return listFileLooksRight(dst, moreThanBytes, bareUrls);
}

}  // namespace mediafetch
}  // namespace android
