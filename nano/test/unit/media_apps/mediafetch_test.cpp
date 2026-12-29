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

// NanoMediaFetch.h's pure rules (CU-MEDIA-APPS): the requests IPTV and Internet Radio make (the
// words the curl commands had), URL resolution, station pointers, the master playlist's variant,
// media playlist parsing and the live sequence reset, a station's Ogg pages and AAC frames, the radio probe's
// sniff, the curl exit codes the HLS loops read, and the list checks. No network, no Nano: g++ and
// the GoogleTest stand-in.
// Written, not compiled yet (decision OA-36).

#include "NanoMediaFetch.h"

#include <fcntl.h>
#include <stdint.h>
#include <unistd.h>

#include <deque>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "compat_test_util.h"

namespace mf = android::mediafetch;
using nanoseam::http::Response;
using nanoseam::http::Status;

namespace {

Response response(Status s, int transportCode) {
    Response r;
    r.status = s;
    r.transportCode = transportCode;
    return r;
}

void writeFile(const std::string& path, const std::string& data) {
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    ASSERT_GE(fd, 0);
    ASSERT_EQ(write(fd, data.data(), data.size()), (ssize_t)data.size());
    close(fd);
}

using Bytes = std::vector<uint8_t>;

Bytes operator+(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

// An Ogg page with these lacing values. `flags`: 1 goes on from the last page, 2 the first of its stream.
Bytes oggPage(uint8_t flags, uint8_t serial, const Bytes& lacing, const Bytes& data) {
    Bytes p = {'O', 'g', 'g', 'S', 0, flags};
    p.resize(27);
    p[14] = serial;
    p[26] = (uint8_t)lacing.size();
    p = p + lacing + data;
    const uint32_t crc = mf::oggCrc(p.data(), p.size());
    for (int i = 0; i < 4; i++) p[22 + i] = (uint8_t)(crc >> (8 * i));
    return p;
}

// An ADTS frame of AAC LC, `size` bytes (more than 7) with the header.
Bytes adtsFrame(size_t size, int rateIndex, int channels) {
    Bytes f(size, 0x21);
    f[0] = 0xFF;
    f[1] = 0xF1;
    f[2] = (uint8_t)(0x40 | (rateIndex << 2) | (channels >> 2));
    f[3] = (uint8_t)(((channels & 3) << 6) | (size >> 11));
    f[4] = (uint8_t)(size >> 3);
    f[5] = (uint8_t)(((size & 7) << 5) | 0x1F);
    f[6] = 0xFC;
    return f;
}

// Everything `find` takes out of a station's bytes, which come as they are asked for (NanoIcyDemux's
// nextFramed).
std::vector<Bytes> framed(mf::Framed (*find)(const uint8_t*, size_t), const Bytes& station) {
    std::vector<Bytes> out;
    Bytes held;
    size_t at = 0;
    for (;;) {
        const mf::Framed f = find(held.data(), held.size());
        if (f.size > 0) out.emplace_back(held.begin() + f.skip, held.begin() + f.skip + f.size);
        held.erase(held.begin(), held.begin() + f.skip + f.size);
        if (f.size > 0) continue;
        if (f.want <= held.size()) {
            ADD_FAILURE() << "asks for nothing new";
            return out;
        }
        const size_t more = f.want - held.size();
        if (more > station.size() - at) return out;
        held.insert(held.end(), station.begin() + at, station.begin() + at + more);
        at += more;
    }
}

}  // namespace

TEST(MediaFetch, RequestsAreTheCurlWords) {
    // "curl -s -f -L --max-time 15 -A gammaos-nano-iptv URL" (NanoHls's text fetch).
    const nanoseam::http::Request t = mf::request("https://a.example/x.m3u8", mf::kIptvUserAgent, mf::kTextTimeoutSec);
    EXPECT_EQ(t.url, "https://a.example/x.m3u8");
    EXPECT_EQ(t.userAgent, "gammaos-nano-iptv");
    EXPECT_EQ(t.timeoutSec, 15);
    EXPECT_TRUE(t.followRedirects);
    EXPECT_TRUE(t.failOnError);   // an error page is no list and no music
    EXPECT_FALSE(t.acceptIcy);
    EXPECT_TRUE(t.headers.empty());
    EXPECT_EQ(t.rangeFirst, -1);
    // "--http0.9 -H 'Icy-MetaData: 0' -r 0-8191 -A gammaos-nano-radio" with --max-time 8 (the probe).
    const nanoseam::http::Request p = mf::probeRequest("http://radio.example/live");
    EXPECT_EQ(p.userAgent, "gammaos-nano-radio");
    EXPECT_EQ(p.timeoutSec, 8);
    EXPECT_TRUE(p.acceptIcy);
    ASSERT_EQ(p.headers.size(), 1u);
    EXPECT_EQ(p.headers[0], "Icy-MetaData: 0");
    EXPECT_EQ(p.rangeFirst, 0);
    EXPECT_EQ(p.rangeLast, 8191);
    EXPECT_TRUE(nanoseam::http::requestAllowed(p));
    // The segment and list timeouts the commands had.
    EXPECT_EQ(mf::kSegmentTimeoutSec, 20);
    EXPECT_EQ(mf::kListTimeoutSec, 30);
}

TEST(MediaFetch, ExitCodes) {
    EXPECT_EQ(mf::exitCodeOf(response(Status::Ok, 0)), 0);
    // A station that refuses (404, 503) is no clean end, or a dead one would look like one that finished.
    EXPECT_EQ(mf::exitCodeOf(response(Status::HttpError, 22)), 22);
    EXPECT_EQ(mf::exitCodeOf(response(Status::Timeout, 28)), 28);
    EXPECT_EQ(mf::exitCodeOf(response(Status::Network, 7)), 7);
    EXPECT_EQ(mf::exitCodeOf(response(Status::Network, 18)), 18);   // a dropped stream
    EXPECT_EQ(mf::exitCodeOf(response(Status::Cancelled, 42)), 42);
    EXPECT_EQ(mf::exitCodeOf(response(Status::Cancelled, -1)), -1);   // Android: curl killed
    EXPECT_EQ(mf::exitCodeOf(response(Status::Network, 0)), -1);      // never a clean end
    EXPECT_EQ(mf::exitCodeOf(response(Status::BadRequest, -1)), -1);
}

TEST(MediaFetch, WhatIsAskedForAgain) {
    // No name, no connection, the end in the middle, the time, no answer, a reset, a broken handshake.
    for (int code : {6, 7, 18, 28, 52, 56, 35}) EXPECT_TRUE(mf::connectionLost(code)) << code;
    // A clean end, an address that cannot be asked, a refusal, a full drive, a stopped fetch, the cap; a
    // redirect to something else than http, and one in a circle.
    for (int code : {0, -1, 3, 22, 23, 42, 63, 1, 47}) EXPECT_FALSE(mf::connectionLost(code)) << code;
}

// "No network connection" is for a list that nothing answered for.
TEST(MediaFetch, WhatAnswered) {
    // A station's "ICY 200 OK", and a redirect in a circle.
    for (int code : {1, 47}) EXPECT_TRUE(mf::somethingAnswered(response(Status::Network, code))) << code;
    // No name, no connection, a reset, a program that did not start.
    for (int code : {6, 7, 56, 127, -1}) EXPECT_FALSE(mf::somethingAnswered(response(Status::Network, code))) << code;
    // The time was up: while a station's stream was coming, or with nothing from the server.
    Response r = response(Status::Timeout, 28);
    EXPECT_FALSE(mf::somethingAnswered(r));
    r.bytes = 480000;
    EXPECT_TRUE(mf::somethingAnswered(r));
    r.status = Status::Cancelled;
    EXPECT_FALSE(mf::somethingAnswered(r));
    EXPECT_FALSE(mf::somethingAnswered(response(Status::Tls, 60)));
    for (Status s : {Status::Ok, Status::HttpError, Status::CapReached, Status::BadRequest, Status::Io}) {
        EXPECT_TRUE(mf::somethingAnswered(response(s, 0)));
    }
}

TEST(MediaFetch, UrlResolve) {
    const std::string pl = "https://cdn.example/live/ch1/index.m3u8?token=abc";
    EXPECT_EQ(mf::urlResolve(pl, "http://other.example/a.ts"), "http://other.example/a.ts");
    EXPECT_EQ(mf::urlResolve(pl, "//edge.example/a.ts"), "https://edge.example/a.ts");
    EXPECT_EQ(mf::urlResolve(pl, "/root/a.ts"), "https://cdn.example/root/a.ts");
    EXPECT_EQ(mf::urlResolve(pl, "seg_001.ts"), "https://cdn.example/live/ch1/seg_001.ts");
    EXPECT_EQ(mf::urlResolve(pl, "720p/index.m3u8"), "https://cdn.example/live/ch1/720p/index.m3u8");
    EXPECT_EQ(mf::urlResolve("http://h.example", "/x"), "http://h.example/x");
    EXPECT_EQ(mf::urlResolve("http://h.example", "a.ts"), "http://h.example/a.ts");
    EXPECT_EQ(mf::urlResolve("http://h.example?id=a/b", "/x.ts"), "http://h.example/x.ts");
    // A list that is a script names its parts by the query alone.
    EXPECT_EQ(mf::urlResolve("http://h.example/live.php?ch=1", "?ch=1&seg=7"), "http://h.example/live.php?ch=1&seg=7");
    // File names with a blank or a quote, an address in capitals, and one that is not the web's.
    EXPECT_EQ(mf::urlResolve(pl, "seg 1.ts"), "https://cdn.example/live/ch1/seg%201.ts");
    EXPECT_EQ(mf::urlResolve(pl, "it's.ts"), "https://cdn.example/live/ch1/it%27s.ts");
    EXPECT_EQ(mf::urlResolve(pl, "it%27s%201.ts"), "https://cdn.example/live/ch1/it%27s%201.ts");   // not twice
    EXPECT_EQ(mf::urlResolve(pl, "HTTP://Other.example/A.ts"), "http://Other.example/A.ts");
    EXPECT_FALSE(nanoseam::http::urlAllowed(mf::urlResolve(pl, "rtmp://other.example/live")));
}

TEST(MediaFetch, UrlPathExt) {
    EXPECT_EQ(mf::urlPathExt("http://radio.example/listen.PLS?sid=1"), "pls");
    EXPECT_EQ(mf::urlPathExt("http://radio.example/a.b/stream"), "");
    EXPECT_EQ(mf::urlPathExt("https://x.example/live.m3u8#frag"), "m3u8");
    EXPECT_EQ(mf::urlPathExt("http://x.example/"), "");
    EXPECT_EQ(mf::urlPathExt("http://x.example"), "example");   // the host is the last segment, as before
}

TEST(MediaFetch, WhatIsAPlaylist) {
    EXPECT_TRUE(mf::looksLikePlaylist("#EXTM3U\n#EXTINF:6,\na.ts\n"));
    EXPECT_TRUE(mf::looksLikePlaylist("\xEF\xBB\xBF\r\n#EXTM3U\r\n"));   // a Windows editor's mark, a blank line
    EXPECT_FALSE(mf::looksLikePlaylist("<html>The channel's #EXTM3U list has moved</html>"));   // a login page
    EXPECT_FALSE(mf::looksLikePlaylist(""));
    // What an answer's first bytes already say: a channel that is no list is not read on.
    EXPECT_FALSE(mf::cannotBePlaylist(""));
    EXPECT_FALSE(mf::cannotBePlaylist("\xEF\xBB\xBF#EXT"));
    EXPECT_FALSE(mf::cannotBePlaylist("\n\n\n\n\n\n\n\n\n"));
    EXPECT_FALSE(mf::cannotBePlaylist("#EXTM3U\n"));
    EXPECT_TRUE(mf::cannotBePlaylist(std::string("\x47\x40\x00\x10\x00\x00\xB0", 7)));   // a transport stream
    // An .m3u is an HLS list or names a station.
    EXPECT_TRUE(mf::isHls("#EXTM3U\n#EXT-X-TARGETDURATION:6\n#EXTINF:6,\nhttp://s.example/1.aac\n"));
    EXPECT_FALSE(mf::isHls("#EXTM3U\n#EXTINF:-1,Station\nhttp://s.example/live\n"));
}

TEST(MediaFetch, WhatIsText) {
    EXPECT_TRUE(mf::isText("http://s.example/live\r\n"));
    EXPECT_TRUE(mf::isText("\xEF\xBB\xBF[playlist]\n\tFile1=http://s.example/live\nTitle1=Caf\xE9\n"));
    EXPECT_FALSE(mf::isText(""));
    EXPECT_FALSE(mf::isText("ICY 200 OK\r\nicy-name:S\r\n\r\n"));   // sound follows
    EXPECT_FALSE(mf::isText(std::string("ID3\x04\0\nhttp://s.example/\n", 24)));
    EXPECT_FALSE(mf::isText("\x7F" "ELF"));
}

TEST(MediaFetch, AStationThatRefuses) {
    EXPECT_TRUE(mf::icyRefuses("ICY 401 Service Unavailable\r\n\r\n"));
    EXPECT_TRUE(mf::icyRefuses("ICY 404 Resource Not Found\r\n"));
    EXPECT_TRUE(mf::icyRefuses("ICY 503"));
    EXPECT_FALSE(mf::icyRefuses("ICY 200 OK\r\nicy-name:404\r\n\r\n"));
    // No code that can be read: played, as before.
    for (const char* head : {"", "ICY ", "ICY 40", "ICY OK\r\n", "ICY 4040 x", "HTTP/1.0 404 Not Found", "OggS 404"}) {
        EXPECT_FALSE(mf::icyRefuses(head)) << head;
    }
}

TEST(MediaFetch, StationPointers) {
    const std::string base = "http://dir.example/stations/one.pls";
    using List = std::vector<std::string>;
    EXPECT_EQ(mf::stationPointers("[playlist]\r\nNumberOfEntries=1\r\nFile1=http://s.example:8000/live\r\n", base),
              List({"http://s.example:8000/live"}));
    // Every server of a station, in order.
    EXPECT_EQ(mf::stationPointers("[playlist]\nnumberofentries=2\nFile1=http://a.example/s\nTitle1=S\nLength1=-1\n"
                                  "File2=http://b.example/s\nTitle2=S\nLength2=-1\nVersion=2\n", base),
              List({"http://a.example/s", "http://b.example/s"}));
    EXPECT_EQ(mf::stationPointers("<asx version=\"3.0\"><entry><ref href=\"https://s.example/a.aac\"/></entry></asx>",
                                  base),
              List({"https://s.example/a.aac"}));
    EXPECT_EQ(mf::stationPointers("  <REF HREF='http://s.example/b'/>", base), List({"http://s.example/b"}));
    // The station's web page in an ASX is not what it plays; two entries on a line; &amp; as XML has it.
    EXPECT_EQ(mf::stationPointers("<asx version=\"3.0\">\n<moreinfo href=\"http://www.s.example/\"/>\n"
                                  "<entry><ref href=\"http://s.example/x?a=1&amp;b=2\"/><ref href=\"http://t.example/\"/>"
                                  "</entry></asx>", base),
              List({"http://s.example/x?a=1&b=2", "http://t.example/"}));
    EXPECT_EQ(mf::stationPointers("#EXTM3U\n#EXTINF:-1,Station\n\nhttp://s.example/c.mp3\n", base),
              List({"http://s.example/c.mp3"}));
    EXPECT_EQ(mf::stationPointers("HTTP://S.example/c.mp3", base), List({"http://S.example/c.mp3"}));
    // Only http(s) entries count; nothing playable gives none.
    EXPECT_TRUE(mf::stationPointers("File1=mms://s.example/x\n#comment\nftp://s.example/y\n", base).empty());
    EXPECT_TRUE(mf::stationPointers("", base).empty());
}

TEST(MediaFetch, Attributes) {
    const std::string line = "#EXT-X-STREAM-INF:AVERAGE-BANDWIDTH=900,CODECS=\"avc1.4d401f,BANDWIDTH=1\", BANDWIDTH=2000,X=";
    EXPECT_EQ(mf::attribute(line, "BANDWIDTH"), "2000");   // not the average's, not what stands in quotes
    EXPECT_EQ(mf::attribute(line, "AVERAGE-BANDWIDTH"), "900");
    EXPECT_EQ(mf::attribute(line, "CODECS"), "avc1.4d401f,BANDWIDTH=1");
    EXPECT_EQ(mf::attribute(line, "X"), "");
    EXPECT_EQ(mf::attribute(line, "AUDIO"), "");
    EXPECT_EQ(mf::attribute("#EXT-X-KEY:", "METHOD"), "");
    EXPECT_EQ(mf::attribute("#EXT-X-KEY:URI=\"cut off", "URI"), "cut off");
}

TEST(MediaFetch, LowestVariant) {
    const std::string master =
            "#EXTM3U\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=2500000,RESOLUTION=1280x720\n"
            "720p/index.m3u8\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=800000,RESOLUTION=640x360\r\n"
            "\r\n"
            "360p/index.m3u8 \r\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=1200000\n"
            "480p/index.m3u8\n";
    EXPECT_TRUE(mf::isMasterPlaylist(master));
    EXPECT_EQ(mf::pickLowestVariant(master, true).uri, "360p/index.m3u8");
    // A variant without BANDWIDTH counts as 1 only when it is the first variant (no later one
    // replaces it); after a variant with a bandwidth it is never picked.
    EXPECT_EQ(mf::pickLowestVariant("#EXT-X-STREAM-INF:X=1\nb.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=500\na.m3u8\n"
                                    "#EXT-X-STREAM-INF:Y=2\nc.m3u8\n", true).uri,
              "b.m3u8");
    EXPECT_EQ(mf::pickLowestVariant("#EXT-X-STREAM-INF:BANDWIDTH=500\na.m3u8\n#EXT-X-STREAM-INF:X=1\nb.m3u8\n", true).uri,
              "a.m3u8");
    EXPECT_EQ(mf::pickLowestVariant("#EXT-X-STREAM-INF:BANDWIDTH=5\n#EXT-X-ENDLIST\n", true).uri, "");
    // One whose address is missing does not take the next one's.
    EXPECT_EQ(mf::pickLowestVariant("#EXT-X-STREAM-INF:BANDWIDTH=5\n#EXT-X-STREAM-INF:BANDWIDTH=900\na.m3u8\n"
                                    "#EXT-X-STREAM-INF:BANDWIDTH=700\nb.m3u8\n", true).uri,
              "b.m3u8");
    EXPECT_FALSE(mf::isMasterPlaylist("#EXTM3U\n#EXTINF:6,\na.ts\n"));
}

// Many channels carry a variant with sound only for bad connections: always the lowest one, and television
// without a picture.
TEST(MediaFetch, SoundOnlyVariant) {
    const std::string sound = "#EXT-X-STREAM-INF:BANDWIDTH=64000,CODECS=\"mp4a.40.5\"\nsound.m3u8\n";
    const std::string master = "#EXTM3U\n" + sound +
            "#EXT-X-STREAM-INF:BANDWIDTH=2000000,CODECS=\"avc1.4d401f, mp4a.40.2\",RESOLUTION=1280x720\nhigh.m3u8\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=600000,CODECS=\"mp4a.40.2,avc1.42e01e\",RESOLUTION=640x360\nlow.m3u8\n";
    EXPECT_EQ(mf::pickLowestVariant(master, true).uri, "low.m3u8");
    EXPECT_EQ(mf::pickLowestVariant(master, false).uri, "sound.m3u8");       // the radio
    EXPECT_EQ(mf::pickLowestVariant("#EXTM3U\n" + sound, true).uri, "sound.m3u8");   // there is no other
}

TEST(MediaFetch, SoundInAListOfItsOwn) {
    const std::string master =
            "#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"lo\",NAME=\"Deutsch\",DEFAULT=NO,URI=\"de.m3u8\"\n"
            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"lo\",NAME=\"English\",DEFAULT=YES,URI=\"en.m3u8\"\n"
            "#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID=\"in\",NAME=\"English\",DEFAULT=YES,URI=\"subs.m3u8\"\n"
            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"in\",NAME=\"English\",DEFAULT=YES\n"
            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"in\",NAME=\"Deutsch\",URI=\"de2.m3u8\"\n"
            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"plain\",NAME=\"One\",URI=\"one.m3u8\"\n"
            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"plain\",NAME=\"Two\",URI=\"two.m3u8\"\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=600000,AUDIO=\"lo\"\nlow.m3u8\n";
    EXPECT_EQ(mf::pickLowestVariant(master, true).audioGroup, "lo");
    EXPECT_EQ(mf::audioRendition(master, "lo"), "en.m3u8");
    EXPECT_EQ(mf::audioRendition(master, "in"), "");          // the default one is in the variant itself
    EXPECT_EQ(mf::audioRendition(master, "plain"), "one.m3u8");
    EXPECT_EQ(mf::audioRendition(master, "none"), "");
    EXPECT_EQ(mf::audioRendition(master, ""), "");
}

TEST(MediaFetch, MediaPlaylist) {
    const mf::MediaPlaylist p = mf::parseMediaPlaylist(
            "#EXTM3U\r\n#EXT-X-TARGETDURATION:6\r\n#EXT-X-MEDIA-SEQUENCE:1041\r\n#EXT-X-KEY:METHOD=NONE\r\n"
            "#EXTINF:6.0,\r\nseg1041.ts\r\n  \r\n#EXTINF:5.5,Title\r\n seg1042.ts \t\r\n#EXT-X-ENDLIST\r\n");
    EXPECT_EQ(p.mediaSeq, 1041);
    EXPECT_TRUE(p.endList);
    ASSERT_EQ(p.segments.size(), 2u);
    EXPECT_EQ(p.segments[0].uri, "seg1041.ts");
    EXPECT_FALSE(p.segments[0].encrypted);
    EXPECT_EQ(p.segments[0].range.first, -1);
    EXPECT_EQ(p.segments[1].uri, "seg1042.ts");
    EXPECT_DOUBLE_EQ(p.segments[1].seconds, 5.5);

    // The key holds until the next one: advertisements in the clear between encrypted parts.
    const mf::MediaPlaylist aes = mf::parseMediaPlaylist(
            "#EXTM3U\n#EXTINF:6,\na.ts\n#EXT-X-KEY:METHOD=AES-128,URI=\"k?METHOD=NONE\"\n#EXTINF:6,\nb.ts\n"
            "#EXTINF:6,\nc.ts\n#EXT-X-KEY:METHOD=NONE\n#EXTINF:6,\nd.ts\n");
    ASSERT_EQ(aes.segments.size(), 4u);
    EXPECT_FALSE(aes.segments[0].encrypted);
    EXPECT_TRUE(aes.segments[1].encrypted);
    EXPECT_TRUE(aes.segments[2].encrypted);
    EXPECT_FALSE(aes.segments[3].encrypted);
    EXPECT_FALSE(aes.endList);
    EXPECT_EQ(aes.mediaSeq, 0);
    // A key line without a METHOD is not taken for encryption (as before).
    EXPECT_FALSE(mf::parseMediaPlaylist("#EXT-X-KEY:URI=\"k\"\na.ts\n").segments[0].encrypted);
    // A number that leaves no room to count on.
    EXPECT_EQ(mf::parseMediaPlaylist("#EXT-X-MEDIA-SEQUENCE:99999999999999999999\na.ts\n").mediaSeq, INT64_MAX / 2);
    EXPECT_EQ(mf::parseMediaPlaylist("#EXT-X-MEDIA-SEQUENCE:-5\na.ts\n").mediaSeq, 0);
}

TEST(MediaFetch, PartsOfFilesAndMaps) {
    const mf::MediaPlaylist p = mf::parseMediaPlaylist(
            "#EXTM3U\n#EXT-X-MAP:URI=\"all.mp4\",BYTERANGE=\"800@0\"\n#EXTINF:6,\n#EXT-X-BYTERANGE:1000@800\nall.mp4\n"
            "#EXTINF:6,\n#EXT-X-BYTERANGE:500\nall.mp4\n#EXT-X-MAP:URI=\"init2.mp4\"\n#EXTINF:6,\n#EXT-X-BYTERANGE:70\n"
            "b.mp4\n#EXTINF:6,\nc.mp4\n");
    ASSERT_EQ(p.segments.size(), 4u);
    EXPECT_EQ(p.segments[0].mapUri, "all.mp4");
    EXPECT_EQ(p.segments[0].mapRange.first, 0);
    EXPECT_EQ(p.segments[0].mapRange.last, 799);
    EXPECT_EQ(p.segments[0].range.first, 800);
    EXPECT_EQ(p.segments[0].range.last, 1799);
    EXPECT_EQ(p.segments[1].range.first, 1800);   // goes on where the last part ended
    EXPECT_EQ(p.segments[1].range.last, 2299);
    EXPECT_EQ(p.segments[2].mapUri, "init2.mp4");
    EXPECT_EQ(p.segments[2].mapRange.first, -1);
    EXPECT_EQ(p.segments[2].range.first, 0);      // another file: from its start
    EXPECT_EQ(p.segments[2].range.last, 69);
    EXPECT_EQ(p.segments[3].range.first, -1);     // whole
    EXPECT_EQ(mf::byteRange("nonsense", 5).first, -1);
    EXPECT_EQ(mf::byteRange("10@-4", 5).first, -1);
}

TEST(MediaFetch, WhereALiveListIsEntered) {
    mf::MediaPlaylist p;
    p.segments.resize(10);
    for (mf::Segment& s : p.segments) s.seconds = 6.0;
    EXPECT_EQ(mf::firstSegment(p), 0u);     // a minute: the segments around now, as before
    const mf::Segment one = p.segments[0];
    p.segments.resize(1200, one);
    EXPECT_EQ(mf::firstSegment(p), 1195u);  // two hours to go back in: half a minute before the end
    p.endList = true;
    EXPECT_EQ(mf::firstSegment(p), 0u);     // a film
    EXPECT_EQ(mf::firstSegment(mf::MediaPlaylist()), 0u);
}

TEST(MediaFetch, SequenceReset) {
    mf::MediaPlaylist p;
    p.mediaSeq = 5;
    p.segments.resize(3);   // 5..7
    EXPECT_EQ(mf::resyncLastSeq(-1, p), -1);    // nothing fetched yet
    EXPECT_EQ(mf::resyncLastSeq(6, p), 6);      // inside the window
    EXPECT_EQ(mf::resyncLastSeq(7, p), 7);      // at its end
    EXPECT_EQ(mf::resyncLastSeq(3, p), 3);      // the window slid past us (a gap)
    EXPECT_EQ(mf::resyncLastSeq(100, p), 4);    // renumbered below us: start the new window
    // Another server of the channel, a segment or a few behind: what was shown is not shown again.
    EXPECT_EQ(mf::resyncLastSeq(8, p), 8);
    EXPECT_EQ(mf::resyncLastSeq(10, p), 10);
    EXPECT_EQ(mf::resyncLastSeq(11, p), 4);
    mf::MediaPlaylist empty;
    EXPECT_EQ(mf::resyncLastSeq(100, empty), 100);
}

// Icecast's Ogg stations begin a new stream at every song.
TEST(MediaFetch, OggStationGoesOnAtTheNextSong) {
    using Page = mf::OggPages::Page;
    mf::OggPages o;
    EXPECT_EQ(o.next(true, 11), Page::kOurs);
    EXPECT_EQ(o.next(true, 99), Page::kOther);     // a stream beside the music begins with it
    EXPECT_EQ(o.next(false, 11), Page::kOurs);
    EXPECT_EQ(o.next(false, 99), Page::kOther);
    EXPECT_EQ(o.next(true, 12), Page::kNewSong);
    EXPECT_EQ(o.next(false, 12), Page::kOurs);
    EXPECT_EQ(o.next(false, 11), Page::kOther);
    EXPECT_EQ(o.next(true, 12), Page::kNewSong);   // connected again: the headers of the same song
    EXPECT_EQ(o.next(false, 12), Page::kOurs);
    // The next song's first page was lost with the connection: the station ends, and is opened again.
    for (int i = 0; i < 63; i++) EXPECT_EQ(o.next(false, 13), Page::kOther);
    EXPECT_EQ(o.next(false, 13), Page::kLost);
}

TEST(MediaFetch, OggChecksum) {
    // "abc" as the first page of stream 1; the value was worked out apart from this code.
    const Bytes p = oggPage(2, 1, {3}, {'a', 'b', 'c'});
    ASSERT_EQ(p.size(), 31u);
    EXPECT_EQ(mf::le32(&p[22]), 0x15F6DD92u);
    EXPECT_EQ(mf::oggCrc(p.data(), p.size()), 0x15F6DD92u);   // its own field does not count
}

// Wi-Fi drops in the middle of a page. Its length covers the beginning of what the new connection brings,
// which has the headers the decoder needs.
TEST(MediaFetch, AnOggPageCutByADropTakesNothingWithIt) {
    const Bytes headers = oggPage(2, 7, {3}, {'a', 'b', 'c'});
    const Bytes sound = oggPage(0, 7, {200}, Bytes(200, 0x55));
    const Bytes cut(sound.begin(), sound.begin() + 100);
    const Bytes icy = {'I', 'C', 'Y', ' ', '2', '0', '0', '\r', '\n'};
    const std::vector<Bytes> got = framed(mf::nextOggPage, headers + sound + cut + icy + headers + sound);
    ASSERT_EQ(got.size(), 4u);
    EXPECT_EQ(got[1], sound);
    EXPECT_EQ(got[2], headers);
    EXPECT_EQ(got[3], sound);
}

TEST(MediaFetch, OggPackets) {
    Bytes open;
    std::deque<Bytes> done;
    // One of 2 bytes, one of exactly 255 (a 0 ends it), and the first 255 of one that goes on.
    const Bytes first = oggPage(0, 1, {2, 255, 0, 255}, Bytes(2, 1) + Bytes(255, 2) + Bytes(255, 3));
    EXPECT_TRUE(mf::addOggPackets(first.data(), &open, &done));
    ASSERT_EQ(done.size(), 2u);
    EXPECT_EQ(done[0], Bytes(2, 1));
    EXPECT_EQ(done[1], Bytes(255, 2));
    EXPECT_EQ(open.size(), 255u);
    const Bytes second = oggPage(1, 1, {10}, Bytes(10, 3));
    EXPECT_TRUE(mf::addOggPackets(second.data(), &open, &done));
    ASSERT_EQ(done.size(), 3u);
    EXPECT_EQ(done[2], Bytes(265, 3));
    EXPECT_TRUE(open.empty());
    // One that never ends does not take all memory: 65,025 bytes a page, 16 MB at most.
    const Bytes endless = oggPage(1, 1, Bytes(255, 255), Bytes(255 * 255, 4));
    int pages = 1;
    while (pages < 1000 && mf::addOggPackets(endless.data(), &open, &done)) pages++;
    EXPECT_EQ(pages, 259);
}

// A station's FLAC says how many headers come before the sound, not counting the first, or 0: not known.
TEST(MediaFetch, FlacHeadersAreNoSound) {
    EXPECT_FALSE(mf::isFlacFrame({0x7F, 'F', 'L', 'A', 'C', 1, 0}));
    EXPECT_FALSE(mf::isFlacFrame({0x04, 0, 0, 0x28}));   // comments
    EXPECT_FALSE(mf::isFlacFrame({0x86, 0, 0, 0x28}));   // a cover, the last header
    EXPECT_FALSE(mf::isFlacFrame({}));
    EXPECT_TRUE(mf::isFlacFrame({0xFF, 0xF8, 0xC9, 0x18}));   // blocks of one size
    EXPECT_TRUE(mf::isFlacFrame({0xFF, 0xF9, 0xC9, 0x18}));   // of several
}

TEST(MediaFetch, AdtsHeader) {
    mf::AdtsFrame f;
    const Bytes stereo = adtsFrame(1000, 4, 2);
    ASSERT_TRUE(mf::readAdts(stereo.data(), &f));
    EXPECT_EQ(f.profile, 1);     // LC
    EXPECT_EQ(f.rateIndex, 4);   // 44100
    EXPECT_EQ(f.channels, 2);
    EXPECT_EQ(f.head, 7u);
    EXPECT_EQ(f.size, 1000u);
    Bytes checked = adtsFrame(8, 4, 2);
    checked[1] = 0xF0;   // with a checksum: a header of 9 bytes, more than the frame has
    EXPECT_FALSE(mf::readAdts(checked.data(), &f));
    const Bytes noRate = adtsFrame(1000, 13, 2);
    EXPECT_FALSE(mf::readAdts(noRate.data(), &f));
    const Bytes mp3 = {0xFF, 0xFB, 0x90, 0x64, 0, 0, 0};
    EXPECT_FALSE(mf::readAdts(mp3.data(), &f));
}

// A station is joined in the middle of a frame, whose sound can look like a header of another rate.
TEST(MediaFetch, AacIsJoinedAtARealFrame) {
    const Bytes a = adtsFrame(40, 4, 2), b = adtsFrame(60, 4, 2);
    const Bytes chance = adtsFrame(19, 3, 2);
    const Bytes middle = Bytes(5, 0x21) + Bytes(chance.begin(), chance.begin() + 7) + Bytes(8, 0x21);
    const std::vector<Bytes> got = framed(mf::nextAdtsFrame, middle + a + b + a);
    ASSERT_EQ(got.size(), 2u);   // the last one waits for the header behind it
    EXPECT_EQ(got[0], a);
    EXPECT_EQ(got[1], b);
}

TEST(MediaFetch, AnAacFrameCutByADropIsLeftOut) {
    const Bytes a = adtsFrame(40, 4, 2), b = adtsFrame(60, 4, 2);
    const Bytes cut(b.begin(), b.begin() + 30);
    const std::vector<Bytes> got = framed(mf::nextAdtsFrame, a + b + cut + a + b + a);
    ASSERT_EQ(got.size(), 4u);
    EXPECT_EQ(got[1], b);
    EXPECT_EQ(got[2], a);
    EXPECT_EQ(got[3], b);
}

// The source behind a station changes, here from 44.1 to 48 kHz: the decoder is set up anew.
TEST(MediaFetch, AacOfAnotherRateIsTold) {
    const Bytes a = adtsFrame(40, 4, 2), c = adtsFrame(50, 3, 2);
    const std::vector<Bytes> got = framed(mf::nextAdtsFrame, a + a + c + c + c);
    ASSERT_EQ(got.size(), 3u);
    EXPECT_EQ(got[0], a);
    EXPECT_EQ(got[1], c);
    EXPECT_EQ(got[2], c);
    mf::AdtsFrame before, after;
    ASSERT_TRUE(mf::readAdts(got[0].data(), &before));
    ASSERT_TRUE(mf::readAdts(got[1].data(), &after));
    EXPECT_FALSE(mf::sameAdts(before, after));
    EXPECT_TRUE(mf::sameAdts(before, before));
}

// The same inside a .ts track, whose decoder gets the frames without their headers (NanoAacDec).
TEST(MediaFetch, AnAacTrackTurnsToAnotherFormat) {
    const Bytes stereo = adtsFrame(40, 3, 2);
    const Bytes others[] = {adtsFrame(50, 4, 2), adtsFrame(50, 5, 2), adtsFrame(50, 3, 1), adtsFrame(50, 3, 6)};
    for (const Bytes& other : others) {
        const Bytes two = other + other;
        EXPECT_TRUE(mf::adtsTurn(stereo.data(), two.data(), two.size()) == mf::AdtsTurn::kOther);
        EXPECT_TRUE(mf::adtsTurn(two.data(), two.data(), two.size()) == mf::AdtsTurn::kNone);
    }
}

TEST(MediaFetch, AnAacTurnWaitsForTheNextHeader) {
    const Bytes stereo = adtsFrame(40, 3, 2), mono = adtsFrame(50, 3, 1), two = mono + mono;
    EXPECT_TRUE(mf::adtsTurn(stereo.data(), two.data(), 50) == mf::AdtsTurn::kWait);
    EXPECT_TRUE(mf::adtsTurn(stereo.data(), two.data(), 56) == mf::AdtsTurn::kWait);
    EXPECT_TRUE(mf::adtsTurn(stereo.data(), two.data(), 57) == mf::AdtsTurn::kOther);
    EXPECT_TRUE(mf::adtsTurn(stereo.data(), stereo.data(), 40) == mf::AdtsTurn::kNone);   // nothing to wait for
}

TEST(MediaFetch, OneOddAacHeaderIsNoTurn) {
    const Bytes stereo = adtsFrame(40, 3, 2), chance = adtsFrame(50, 7, 5);
    const Bytes alone = chance + stereo, damaged = chance + Bytes(20, 0x21);
    EXPECT_TRUE(mf::adtsTurn(stereo.data(), alone.data(), alone.size()) == mf::AdtsTurn::kNone);
    EXPECT_TRUE(mf::adtsTurn(stereo.data(), damaged.data(), damaged.size()) == mf::AdtsTurn::kNone);
}

TEST(MediaFetch, AacThatNamesNoChannelsKeepsItsDecoder) {
    const Bytes stereo = adtsFrame(40, 3, 2), unnamed = adtsFrame(50, 3, 0);
    const Bytes to = unnamed + unnamed, back = stereo + stereo;
    EXPECT_TRUE(mf::adtsTurn(stereo.data(), to.data(), to.size()) == mf::AdtsTurn::kNone);
    EXPECT_TRUE(mf::adtsTurn(unnamed.data(), back.data(), back.size()) == mf::AdtsTurn::kOther);
}

TEST(MediaFetch, IcySniff) {
    std::vector<uint8_t> b(600, 0x20);
    EXPECT_EQ(mf::sniffIcy(b.data(), b.size()), mf::IcySniff::kUnknown);
    // An Ogg page anywhere.
    std::vector<uint8_t> ogg = b;
    ogg[300] = 'O'; ogg[301] = 'g'; ogg[302] = 'g'; ogg[303] = 'S';
    EXPECT_EQ(mf::sniffIcy(ogg.data(), ogg.size()), mf::IcySniff::kOgg);
    EXPECT_EQ(mf::sniffIcy(ogg.data(), 303), mf::IcySniff::kUnknown);   // cut inside the pattern
    // ADTS: sync, layer 00, a frame length of 100 and the next sync 100 bytes later.
    auto adts = [](std::vector<uint8_t>* v, size_t at, int len) {
        (*v)[at] = 0xFF; (*v)[at + 1] = 0xF1; (*v)[at + 2] = 0x50;
        (*v)[at + 3] = (uint8_t)(0x80 | ((len >> 11) & 0x3));
        (*v)[at + 4] = (uint8_t)((len >> 3) & 0xFF);
        (*v)[at + 5] = (uint8_t)(((len & 0x7) << 5) | 0x1F);
        (*v)[at + 6] = 0xFC;
    };
    std::vector<uint8_t> aac = b;
    adts(&aac, 40, 100);
    EXPECT_EQ(mf::sniffIcy(aac.data(), aac.size()), mf::IcySniff::kUnknown);   // not confirmed
    adts(&aac, 140, 100);
    EXPECT_EQ(mf::sniffIcy(aac.data(), aac.size()), mf::IcySniff::kAac);
    EXPECT_EQ(mf::sniffIcy(aac.data(), 141), mf::IcySniff::kUnknown);           // the second sync cut off
    // An MP3 frame sync (layer bits not 00) is never AAC.
    std::vector<uint8_t> mp3 = b;
    mp3[10] = 0xFF; mp3[11] = 0xFB; mp3[110] = 0xFF; mp3[111] = 0xFB;
    EXPECT_EQ(mf::sniffIcy(mp3.data(), mp3.size()), mf::IcySniff::kUnknown);
    EXPECT_EQ(mf::sniffIcy(nullptr, 0), mf::IcySniff::kUnknown);
}

TEST(MediaFetch, ListChecks) {
    EXPECT_TRUE(mf::listHeadLooksRight("#EXTM3U\n#EXTINF:-1,A\nhttp://a\n", false));
    EXPECT_TRUE(mf::listHeadLooksRight("junk #EXTINF:-1,A", false));
    EXPECT_FALSE(mf::listHeadLooksRight("http://a.example/one\nhttp://b.example/two\n", false));
    EXPECT_TRUE(mf::listHeadLooksRight("http://a.example/one\nhttp://b.example/two\n", true));
    EXPECT_TRUE(mf::listHeadLooksRight("HTTP://a.example/one\nHttps://b.example/two\n", true));
    EXPECT_FALSE(mf::listHeadLooksRight("HTTP://a.example/one\n", false));
    EXPECT_FALSE(mf::listHeadLooksRight("<html>404 Not Found</html>", true));

    compat_test::ScratchDir dir;
    ASSERT_FALSE(dir.path().empty());
    const std::string iptv = dir / "iptv.m3u8";
    // IPTV: more than 64 bytes.
    std::string m3u = "#EXTM3U\n#EXTINF:-1 group-title=\"News\",Channel\nhttps://x.example/a.m3u8\n";
    m3u.resize(64, '\n');
    writeFile(iptv, m3u);
    EXPECT_FALSE(mf::listFileLooksRight(iptv, 64, false));
    writeFile(iptv, m3u + "\n");
    EXPECT_TRUE(mf::listFileLooksRight(iptv, 64, false));
    // The radio list: more than 16 bytes; bare URLs are enough.
    const std::string radio = dir / "radio.m3u";
    writeFile(radio, "http://a.example/live\n");
    EXPECT_TRUE(mf::listFileLooksRight(radio, 16, true));
    EXPECT_FALSE(mf::listFileLooksRight(radio, 16, false));
    // Only the first 511 bytes are looked at (as before).
    writeFile(radio, std::string(600, ' ') + "#EXTM3U\n");
    EXPECT_FALSE(mf::listFileLooksRight(radio, 16, true));
    EXPECT_FALSE(mf::listFileLooksRight(dir / "missing", 0, true));
}

TEST(MediaFetch, RefusedUrlsAreNeverFetched) {
    // fetchText and fetchList check urlAllowed before the seam is called, as the sites refused a
    // quote before building the shell command (no seam is linked here: a call would not link).
    EXPECT_FALSE(nanoseam::http::urlAllowed("http://a.example/it's"));
    EXPECT_FALSE(nanoseam::http::urlAllowed("file:///etc/passwd"));
    EXPECT_FALSE(nanoseam::http::urlAllowed("-K/sdcard/x"));
    EXPECT_FALSE(nanoseam::http::urlAllowed("http://a.example/\n"));
    EXPECT_TRUE(nanoseam::http::urlAllowed("https://raw.githubusercontent.com/Free-TV/IPTV/master/playlist.m3u8"));
}

// A poll's answer that was cut short is followed when it brings something new, and only then.
TEST(MediaFetch, WhichPollTakesOver) {
    mf::Text t;
    t.body = "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:5\n#EXTINF:6,\na.ts\n#EXTINF:6,\nb.ts\n";   // 5 and 6
    EXPECT_TRUE(mf::takesOver(t, 5));
    EXPECT_FALSE(mf::takesOver(t, 6));    // nothing new
    EXPECT_FALSE(mf::takesOver(t, 40));   // would be taken for a renumbered list
    t.whole = true;
    EXPECT_TRUE(mf::takesOver(t, 6));
    EXPECT_TRUE(mf::takesOver(t, 40));    // renumbered
    t.body = "<html>busy</html>";
    EXPECT_FALSE(mf::takesOver(t, 5));
    t.body.clear();
    EXPECT_FALSE(mf::takesOver(t, 5));
    // Cut before its first entry.
    t.whole = false;
    t.body = "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:7\n";
    EXPECT_FALSE(mf::takesOver(t, 6));
}

TEST(MediaFetch, WhereAFilmsIndexStands) {
    const auto number = [](uint64_t n, int bytes) {
        std::string out;
        for (int i = bytes - 1; i >= 0; i--) out += static_cast<char>((n >> (8 * i)) & 0xFF);
        return out;
    };
    const auto box = [&](const char* type, uint32_t size, size_t here) {
        return number(size, 4) + type + std::string(here, 'x');
    };
    const std::string ftyp = box("ftyp", 32, 24);
    // Behind the picture and the sound, also with a small box between.
    EXPECT_EQ(mf::indexBehindFilm(ftyp + box("mdat", 1000000, 100)), 1000032);
    EXPECT_EQ(mf::indexBehindFilm(ftyp + box("free", 16, 8) + box("mdat", 1000000, 100)), 1000048);
    // A film of more than 4 GiB has the size in eight bytes.
    EXPECT_EQ(mf::indexBehindFilm(ftyp + box("mdat", 1, 0) + number(5000000000ULL, 8) + "xxxx"), 5000000032LL);
    // Before them, or in pieces: it plays as it comes in.
    EXPECT_EQ(mf::indexBehindFilm(ftyp + box("moov", 5000, 100)), 0);
    EXPECT_EQ(mf::indexBehindFilm(ftyp + box("moof", 5000, 100)), 0);
    // Not said: up to the end of the file, a box larger than what is here, too few bytes, nonsense sizes.
    EXPECT_EQ(mf::indexBehindFilm(ftyp + box("mdat", 0, 100)), 0);
    EXPECT_EQ(mf::indexBehindFilm(ftyp + box("free", 5000, 100)), 0);
    EXPECT_EQ(mf::indexBehindFilm(ftyp + box("free", 1, 0) + number(1ULL << 32, 8) + "xxxx"), 0);
    EXPECT_EQ(mf::indexBehindFilm(ftyp + box("mdat", 1, 0) + number(~0ULL, 8) + "xxxx"), 0);
    EXPECT_EQ(mf::indexBehindFilm(ftyp + box("free", 4, 100)), 0);
    EXPECT_EQ(mf::indexBehindFilm(ftyp.substr(0, 12)), 0);
    EXPECT_EQ(mf::indexBehindFilm(""), 0);
    // No MP4: a channel's transport stream.
    EXPECT_EQ(mf::indexBehindFilm("G" + std::string(400, 'x')), 0);
}
