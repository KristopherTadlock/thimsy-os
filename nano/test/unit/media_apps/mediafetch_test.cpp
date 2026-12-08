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
// media playlist parsing and the live sequence reset, the radio probe's sniff, the curl exit codes
// the HLS loops read, and the list checks. No network, no Nano: g++ and the GoogleTest stand-in.
// Written, not compiled yet (decision OA-36).

#include "NanoMediaFetch.h"

#include <fcntl.h>
#include <stdint.h>
#include <unistd.h>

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

}  // namespace

TEST(MediaFetch, RequestsAreTheCurlWords) {
    // "curl -s -L --max-time 15 -A gammaos-nano-iptv URL" (NanoHls's text fetch).
    const nanoseam::http::Request t = mf::request("https://a.example/x.m3u8", mf::kIptvUserAgent, mf::kTextTimeoutSec);
    EXPECT_EQ(t.url, "https://a.example/x.m3u8");
    EXPECT_EQ(t.userAgent, "gammaos-nano-iptv");
    EXPECT_EQ(t.timeoutSec, 15);
    EXPECT_TRUE(t.followRedirects);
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
    // An error page: curl without --fail exits 0 (Android reports Ok, Linux HttpError).
    EXPECT_EQ(mf::exitCodeOf(response(Status::HttpError, 0)), 0);
    EXPECT_EQ(mf::exitCodeOf(response(Status::Timeout, 28)), 28);
    EXPECT_EQ(mf::exitCodeOf(response(Status::Network, 7)), 7);
    EXPECT_EQ(mf::exitCodeOf(response(Status::Network, 18)), 18);   // a dropped stream
    EXPECT_EQ(mf::exitCodeOf(response(Status::Cancelled, 42)), 42);
    EXPECT_EQ(mf::exitCodeOf(response(Status::Cancelled, -1)), -1);   // Android: curl killed
    EXPECT_EQ(mf::exitCodeOf(response(Status::Network, 0)), -1);      // never a clean end
    EXPECT_EQ(mf::exitCodeOf(response(Status::BadRequest, -1)), -1);
}

TEST(MediaFetch, UrlResolve) {
    const std::string pl = "https://cdn.example/live/ch1/index.m3u8?token=abc";
    EXPECT_EQ(mf::urlResolve(pl, "http://other.example/a.ts"), "http://other.example/a.ts");
    EXPECT_EQ(mf::urlResolve(pl, "//edge.example/a.ts"), "https://edge.example/a.ts");
    EXPECT_EQ(mf::urlResolve(pl, "/root/a.ts"), "https://cdn.example/root/a.ts");
    EXPECT_EQ(mf::urlResolve(pl, "seg_001.ts"), "https://cdn.example/live/ch1/seg_001.ts");
    EXPECT_EQ(mf::urlResolve(pl, "720p/index.m3u8"), "https://cdn.example/live/ch1/720p/index.m3u8");
    EXPECT_EQ(mf::urlResolve("http://h.example", "/x"), "http://h.example/x");
}

TEST(MediaFetch, UrlPathExt) {
    EXPECT_EQ(mf::urlPathExt("http://radio.example/listen.PLS?sid=1"), "pls");
    EXPECT_EQ(mf::urlPathExt("http://radio.example/a.b/stream"), "");
    EXPECT_EQ(mf::urlPathExt("https://x.example/live.m3u8#frag"), "m3u8");
    EXPECT_EQ(mf::urlPathExt("http://x.example/"), "");
    EXPECT_EQ(mf::urlPathExt("http://x.example"), "example");   // the host is the last segment, as before
}

TEST(MediaFetch, StationPointers) {
    const std::string base = "http://dir.example/stations/one.pls";
    EXPECT_EQ(mf::resolveStationPointer("[playlist]\r\nNumberOfEntries=1\r\nFile1=http://s.example:8000/live\r\n", base),
              "http://s.example:8000/live");
    EXPECT_EQ(mf::resolveStationPointer("<asx version=\"3.0\"><entry><ref href=\"https://s.example/a.aac\"/></entry></asx>",
                                        base),
              "https://s.example/a.aac");
    EXPECT_EQ(mf::resolveStationPointer("  <REF HREF='http://s.example/b'/>", base), "http://s.example/b");
    EXPECT_EQ(mf::resolveStationPointer("#EXTM3U\n#EXTINF:-1,Station\n\nhttp://s.example/c.mp3\n", base),
              "http://s.example/c.mp3");
    // Only http(s) entries count; nothing playable gives "".
    EXPECT_EQ(mf::resolveStationPointer("File1=mms://s.example/x\n#comment\nftp://s.example/y\n", base), "");
    EXPECT_EQ(mf::resolveStationPointer("", base), "");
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
    EXPECT_EQ(mf::pickLowestVariant(master), "360p/index.m3u8");
    // A variant without BANDWIDTH counts as 1 only when it is the first variant (no later one
    // replaces it); after a variant with a bandwidth it is never picked.
    EXPECT_EQ(mf::pickLowestVariant("#EXT-X-STREAM-INF:X=1\nb.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=500\na.m3u8\n"
                                    "#EXT-X-STREAM-INF:Y=2\nc.m3u8\n"),
              "b.m3u8");
    EXPECT_EQ(mf::pickLowestVariant("#EXT-X-STREAM-INF:BANDWIDTH=500\na.m3u8\n#EXT-X-STREAM-INF:X=1\nb.m3u8\n"),
              "a.m3u8");
    EXPECT_EQ(mf::pickLowestVariant("#EXT-X-STREAM-INF:BANDWIDTH=5\n#EXT-X-ENDLIST\n"), "");
    EXPECT_FALSE(mf::isMasterPlaylist("#EXTM3U\n#EXTINF:6,\na.ts\n"));
}

TEST(MediaFetch, MediaPlaylist) {
    const mf::MediaPlaylist p = mf::parseMediaPlaylist(
            "#EXTM3U\r\n#EXT-X-TARGETDURATION:6\r\n#EXT-X-MEDIA-SEQUENCE:1041\r\n#EXT-X-KEY:METHOD=NONE\r\n"
            "#EXTINF:6.0,\r\nseg1041.ts\r\n  \r\n#EXTINF:6.0,\r\nseg1042.ts \t\r\n#EXT-X-ENDLIST\r\n");
    EXPECT_EQ(p.mediaSeq, 1041);
    EXPECT_FALSE(p.encrypted);
    EXPECT_TRUE(p.endList);
    ASSERT_EQ(p.segments.size(), 2u);
    EXPECT_EQ(p.segments[0], "seg1041.ts");
    EXPECT_EQ(p.segments[1], "seg1042.ts");

    const mf::MediaPlaylist aes =
            mf::parseMediaPlaylist("#EXTM3U\n#EXT-X-KEY:METHOD=AES-128,URI=\"k\"\n#EXTINF:6,\na.ts\n");
    EXPECT_TRUE(aes.encrypted);
    EXPECT_FALSE(aes.endList);
    EXPECT_EQ(aes.mediaSeq, 0);
    // A key line without a METHOD is not taken for encryption (as before).
    EXPECT_FALSE(mf::parseMediaPlaylist("#EXT-X-KEY:URI=\"k\"\na.ts\n").encrypted);
}

TEST(MediaFetch, SequenceReset) {
    mf::MediaPlaylist p;
    p.mediaSeq = 5;
    p.segments = {"a", "b", "c"};   // 5..7
    EXPECT_EQ(mf::resyncLastSeq(-1, p), -1);    // nothing fetched yet
    EXPECT_EQ(mf::resyncLastSeq(6, p), 6);      // inside the window
    EXPECT_EQ(mf::resyncLastSeq(7, p), 7);      // at its end
    EXPECT_EQ(mf::resyncLastSeq(3, p), 3);      // the window slid past us (a gap)
    EXPECT_EQ(mf::resyncLastSeq(100, p), 4);    // renumbered below us: start the new window
    mf::MediaPlaylist empty;
    EXPECT_EQ(mf::resyncLastSeq(100, empty), 100);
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
