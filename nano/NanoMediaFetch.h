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
// (nano/test/unit/media_apps/mediafetch_test.cpp). The rules about addresses, lists and stations are
// Rust: rust/crates/nano-core/src/media_fetch.rs.
#pragma once

#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "NanoFfiCall.h"
#include "NanoHttpAddress.h"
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

// A possibly relative reference resolved against the URL its list came from, and repaired
// (NanoHttpAddress.h). "." and ".." are left to curl, which takes them out of every address.
inline std::string urlResolve(const std::string& listUrl, const std::string& reference) {
    return nanoffi::call<std::string>(nano_ffi_fetch_resolve, listUrl, reference);
}

// The lower-case extension of the URL's last path segment (no query or fragment); "" if none.
inline std::string urlPathExt(const std::string& url) {
    return nanoffi::call<std::string>(nano_ffi_fetch_ending, url);
}

// ---- lists as text -------------------------------------------------------------------------------

// What an answer is by the bytes that came of it. A playlist begins with #EXTM3U (RFC 8216, 4.3.1.1), after a
// byte order mark (a Windows editor's) and blank lines. A page or a media file that only has the word in it is none.
enum class Beginning { Playlist = 0, Other = 1, Unknown = 2 };   // Unknown: too little is there to say
inline Beginning beginningOf(const std::string& s) {
    // The text may have megabytes and grow, and is asked again and again; its first bytes nearly always say it.
    for (size_t some = 256;; some *= 16) {
        const size_t n = std::min(some, s.size());
        const std::string_view head = nanoffi::bytes(s.data(), n);
        const Beginning b = nanoffi::call<Beginning>(nano_ffi_fetch_beginning, head);
        if (b != Beginning::Unknown || n == s.size()) return b;
    }
}

inline bool looksLikePlaylist(const std::string& s) { return beginningOf(s) == Beginning::Playlist; }

// Whether the beginning of an answer already shows that it is no playlist.
inline bool cannotBePlaylist(const std::string& head) { return beginningOf(head) == Beginning::Other; }

// An HLS playlist, not a plain M3U that names a station's addresses.
inline bool isHls(const std::string& text) { return nanoffi::call<bool>(nano_ffi_fetch_is_hls, text); }

// Whether an answer's first bytes are wholly text (a list, a page). Sound has control bytes among them; a
// Shoutcast head ("ICY 200 OK") is text, but sound follows it.
inline bool isText(const std::string& head) { return nanoffi::call<bool>(nano_ffi_fetch_is_text, head); }

// Whether an answer is a Shoutcast server's refusal ("ICY 401 Service Unavailable": the server is full, or
// has no source). Its status line comes as body (askPlainIcy), so curl reports no error for it.
inline bool icyRefuses(const std::string& head) { return nanoffi::call<bool>(nano_ffi_fetch_icy_refuses, head); }

// The addresses of a .pls, .m3u or .asx station pointer, in order: a station with several servers names
// each, and the first one may be down. Empty when there is none.
inline std::vector<std::string> stationPointers(const std::string& body, const std::string& listUrl) {
    return nanoffi::call<std::vector<std::string>>(nano_ffi_fetch_station_pointers, body, listUrl);
}

// ---- HLS -----------------------------------------------------------------------------------------

// The value of attribute `name` on a tag's line ("#EXT-X-...:A=1,B="x,y""), without its quotes; "" when it
// is not there. A name is looked for as a whole: AVERAGE-BANDWIDTH is no BANDWIDTH, and what stands inside
// quotes is no attribute.
inline std::string attribute(const std::string& line, const char* name) {
    return nanoffi::call<std::string>(nano_ffi_fetch_attribute, line, name);
}

struct Variant {
    std::string uri;          // as written: resolve it against the address the master came from
    std::string audioGroup;   // its AUDIO attribute (audioRendition); "" when the sound is in it
};
template <class W>
void wire(W& w, Variant& v) { w(v.uri, v.audioGroup); }

// A master playlist's lowest-bandwidth variant (the most reliable choice on these devices); its uri is ""
// when the text has none. With `picture` (television) a variant with sound only, as Apple's guide has
// every master carry for bad connections, is taken only when there is no other. A variant without
// BANDWIDTH is taken only when it comes first (it then counts as 1 bit/s and no later variant replaces
// it); after a variant with a bandwidth it is never picked.
inline Variant pickLowestVariant(const std::string& text, bool picture) {
    return nanoffi::call<Variant>(nano_ffi_fetch_lowest_variant, text, picture);
}

// The playlist of the sound a variant keeps apart (#EXT-X-MEDIA:TYPE=AUDIO of its group): the group's
// default, else its first. "" when there is none, or when that sound is in the variant itself (no URI).
inline std::string audioRendition(const std::string& text, const std::string& group) {
    return nanoffi::call<std::string>(nano_ffi_fetch_audio_rendition, text, group);
}

inline bool isMasterPlaylist(const std::string& text) { return nanoffi::call<bool>(nano_ffi_fetch_is_master, text); }

// Bytes first..last of a file; first < 0: all of it.
struct ByteRange {
    int64_t first = -1;
    int64_t last = -1;
};
template <class W>
void wire(W& w, ByteRange& r) { w(r.first, r.last); }

// "<length>[@<offset>]" (#EXT-X-BYTERANGE and #EXT-X-MAP's BYTERANGE); without an offset it begins at `next`.
inline ByteRange byteRange(const std::string& s, int64_t next) {
    return nanoffi::call<ByteRange>(nano_ffi_fetch_byte_range, s, next);
}

struct Segment {
    std::string uri;          // as written
    ByteRange range;          // #EXT-X-BYTERANGE: a part of the file
    double seconds = 0.0;     // #EXTINF
    bool encrypted = false;   // under an #EXT-X-KEY with a METHOD other than NONE
    std::string mapUri;       // #EXT-X-MAP: what a decoder needs before it (fragmented MP4); "" none
    ByteRange mapRange;
};
template <class W>
void wire(W& w, Segment& s) { w(s.uri, s.range, s.seconds, s.encrypted, s.mapUri, s.mapRange); }

struct MediaPlaylist {
    int64_t mediaSeq = 0;               // #EXT-X-MEDIA-SEQUENCE (0 when absent)
    bool endList = false;               // #EXT-X-ENDLIST: a whole (VOD) list
    std::vector<Segment> segments;      // in order
};
template <class W>
void wire(W& w, MediaPlaylist& p) { w(p.mediaSeq, p.endList, p.segments); }

inline MediaPlaylist parseMediaPlaylist(const std::string& text) {
    return nanoffi::call<MediaPlaylist>(nano_ffi_fetch_media_playlist, text);
}

// The segment a list just opened begins with. A live list longer than two minutes is one a viewer may go
// back in (hours, on some channels), not the few segments around now: it is entered half a minute before
// its end, not at its oldest segment.
inline size_t firstSegment(const MediaPlaylist& p) {
    std::vector<double> seconds;
    for (const Segment& s : p.segments) seconds.push_back(s.seconds);
    return nanoffi::call<size_t>(nano_ffi_fetch_first_segment, p.endList, seconds);
}

// The last fetched sequence number after a live server renumbered its window (failover, encoder
// restart): when the whole new window lies below lastSeq none of it would ever be fetched, so the
// new window's start becomes the frontier. A window that only slid forward is left alone, and so is one
// that ends less than its own length below lastSeq: a server of the same channel that is a little behind
// the one asked before. Starting that one again would show the last half minute twice.
inline int64_t resyncLastSeq(int64_t lastSeq, const MediaPlaylist& p) {
    return nanoffi::call<int64_t>(nano_ffi_fetch_resync, lastSeq, p.mediaSeq, p.segments.size());
}

// ---- films ---------------------------------------------------------------------------------------

// Where an MP4 film's index (its moov box) stands when it is behind the picture and the sound, as in a file
// not made for streaming; 0 when it comes before them or when `head`, the film's first bytes, does not say.
inline int64_t indexBehindFilm(const std::string& head) {
    return nanoffi::call<int64_t>(nano_ffi_fetch_index_behind_film, head);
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
    return nanoffi::call<IcySniff>(nano_ffi_fetch_sniff, nanoffi::bytes(buf, n));
}

// ---- the lists -----------------------------------------------------------------------------------

// The first bytes of a list (NUL-terminated, as read): an #EXTM3U or #EXTINF playlist, or with
// bareUrls (the radio list) a list of http(s) URLs, "HTTP://" included.
inline bool listHeadLooksRight(const char* head, bool bareUrls) {
    return nanoffi::call<bool>(nano_ffi_fetch_is_list_head, head, bareUrls);
}

// The downloaded list at `path`: longer than moreThanBytes, and its first 511 bytes look right.
inline bool listFileLooksRight(const std::string& path, int64_t moreThanBytes, bool bareUrls) {
    return nanoffi::call<bool>(nano_ffi_fetch_is_list_file, path, moreThanBytes, bareUrls);
}

// ---- the fetches ---------------------------------------------------------------------------------

struct Text {
    std::string body;     // "" when nothing came
    std::string url;      // the address that answered, after every redirect: what the entries are relative to
    bool whole = false;   // false: cut short (a time limit, a drop); the line it broke off in is taken out
};
template <class W>
void wire(W& w, Text& t) { w(t.body, t.url, t.whole); }

// Whether a poll's answer takes the place of the live list followed up to lastSeq. One cut short does when
// it brings something new: some servers end every answer in a way that curl takes for a drop. One that
// brings nothing new could be taken for a renumbered list (resyncLastSeq).
inline bool takesOver(const Text& next, int64_t lastSeq) {
    return nanoffi::call<bool>(nano_ffi_fetch_takes_over, next.body, next.whole, lastSeq);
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
template <class W>
void wire(W& w, Station& s) { w(s.url, s.sniff, s.hls); }

// So many addresses at most are asked for one station: a pointer that names itself comes to an end.
constexpr size_t kMaxAsked = 8;

// Asks the station at `url`, or, for a pointer (.pls, .m3u, .asx, or a text that is one), the addresses in
// it until one sends something: a station with several servers names each, and the first may be down. `url`
// itself when none did, or when it is an HLS list. `cancel` stops it.
inline Station askStation(const std::string& url, const nanoseam::http::CancelFn& cancel) {
    const nanoffi::Host host([&cancel](uint32_t which, nanoffi::In& in, nanoffi::Out& out) {
        const std::string from = in.take<std::string>();
        const bool playlistOnly = which == 1 && in.take<bool>();
        const bool stopped = cancel && cancel();
        if (which == 1) {
            out(stopped ? Text() : fetchText(from, cancel, playlistOnly));
            return;
        }
        // The first few KB (Range-limited; the cap and the 8 s timeout bound servers that ignore Range).
        std::string head;
        const bool fine = !stopped && nanoseam::http::get(probeRequest(from), &head, kProbeBytes, cancel).ok();
        out(head, fine);
    });
    return nanoffi::call<Station>(nano_ffi_fetch_ask_station, host, url, kMaxAsked);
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
