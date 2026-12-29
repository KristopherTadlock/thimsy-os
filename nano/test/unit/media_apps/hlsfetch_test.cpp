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

// IPTV's and Internet Radio's fetches on the Http seam (CU-MEDIA-APPS), end to end on the host:
// NanoHls (nano/NanoHls.cpp) over Linux's Http (nano/platform/linux/Http.cpp, libcurl) against a
// loopback server whose answers each test chooses (route_server.h). A master playlist's lowest
// variant, a VOD list's segments in order, a live list polled again with its window sliding, an
// encrypted list refused, a direct stream, a .pls station pointer to a Shoutcast stream, a dropped
// radio stream reconnected, a network that goes away and comes back, a teardown that stops an endless stream at once, a temp file without a
// name, redirects, error pages, fragmented MP4, sound in a list of its own, a long live window and how
// far ahead a film is fetched. Also the radio probe (NanoIcyDemux::probe is mediafetch::askStation) and the
// IPTV and radio list downloads (mediafetch::fetchList).
//
// NanoHls's AMediaDataSource is the NDK's; this program has no media back end, so the six calls
// NanoHls makes are defined below (the bytes are read with NanoHls::readAt, as NanoTsDemux and
// NanoIcyDemux read them).

#include "NanoHls.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "NanoMediaFetch.h"
#include "compat_test_util.h"
#include "platform/seams/Http.h"
#include "route_server.h"

// The NDK data source NanoHls makes, as a plain record (the back end's is media_apps_ffmpeg_test's).
struct AMediaDataSource {
    void* userdata = nullptr;
};
extern "C" {
AMediaDataSource* AMediaDataSource_new(void) { return new AMediaDataSource(); }
void AMediaDataSource_delete(AMediaDataSource* s) { delete s; }
void AMediaDataSource_setUserdata(AMediaDataSource* s, void* u) { if (s) s->userdata = u; }
void AMediaDataSource_setReadAt(AMediaDataSource*, AMediaDataSourceReadAt) {}
void AMediaDataSource_setGetSize(AMediaDataSource*, AMediaDataSourceGetSize) {}
void AMediaDataSource_setClose(AMediaDataSource*, AMediaDataSourceClose) {}
}

using android::NanoHls;
using media_apps_test::Reply;
using media_apps_test::RouteServer;
namespace mf = android::mediafetch;

namespace {

std::string bytes(char c, size_t n) { return std::string(n, c); }

// Reads every byte the fetcher produces, as a decoder would, until the end (readAt -1) or timeoutMs.
std::string readAll(NanoHls& h, int timeoutMs = 20000) {
    std::string out;
    char buf[4096];
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < end) {
        const ssize_t n = h.readAt((off64_t)out.size(), buf, sizeof buf);
        if (n < 0) break;
        if (n == 0) {
            usleep(2000);
            continue;
        }
        out.append(buf, (size_t)n);
    }
    return out;
}

int64_t msSince(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}

// The temp files NanoHls left in `dir`.
int tempFiles(const std::string& dir) {
    int n = 0;
    if (DIR* d = opendir(dir.c_str())) {
        while (struct dirent* e = readdir(d)) {
            if (strncmp(e->d_name, "nano_hls_", 9) == 0) n++;
        }
        closedir(d);
    }
    return n;
}

bool hasHeader(const std::string& head, const std::string& line) {
    return head.find("\r\n" + line + "\r\n") != std::string::npos;
}

class HlsFetchTest : public compat_test::StoreTest {
 protected:
    void SetUp() override {
        compat_test::StoreTest::SetUp();
        tmp_ = dir_ / "hls";
        ASSERT_EQ(mkdir(tmp_.c_str(), 0755), 0);
        NanoHls::setTempDir(tmp_);
        NanoHls::setRetryTimes(std::chrono::minutes(2), std::chrono::seconds(1));   // what a device has
    }
    std::string tmp_;
};

}  // namespace

TEST_F(HlsFetchTest, MasterPicksTheLowestVariantAndVodSegmentsComeInOrder) {
    RouteServer s([](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/master.m3u8") {
            r.body = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=3000000\nhi/index.m3u8\n"
                     "#EXT-X-STREAM-INF:BANDWIDTH=600000\nlo/index.m3u8\n";
        } else if (path == "/lo/index.m3u8") {
            r.body = "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:7\n#EXTINF:6,\ns7.ts\n#EXTINF:6,\n/lo/s8.ts\n"
                     "#EXTINF:6,\ns9.ts\n#EXT-X-ENDLIST\n";
        } else if (path == "/lo/s7.ts") {
            r.body = bytes('a', 5000);
        } else if (path == "/lo/s8.ts") {
            r.body = bytes('b', 7000);
        } else if (path == "/lo/s9.ts") {
            r.body = bytes('c', 300);
        } else {
            r.code = 404;
            r.reason = "Not Found";
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    {
        NanoHls h(s.url("/master.m3u8"));
        ASSERT_TRUE(h.start());
        ASSERT_TRUE(h.dataSource() != nullptr);
        EXPECT_EQ(readAll(h), bytes('a', 5000) + bytes('b', 7000) + bytes('c', 300));
        EXPECT_EQ(h.produced(), 12300);
    }
    EXPECT_EQ(s.hits("/hi/index.m3u8"), 0);
    EXPECT_EQ(s.hits("/lo/s8.ts"), 1);
    // The words curl had: -A gammaos-nano-iptv, no ICY header for IPTV.
    EXPECT_TRUE(hasHeader(s.lastHead("/lo/s7.ts"), "User-Agent: gammaos-nano-iptv"));
    EXPECT_EQ(s.lastHead("/lo/s7.ts").find("Icy-MetaData"), std::string::npos);
    EXPECT_EQ(tempFiles(tmp_), 0);
}

TEST_F(HlsFetchTest, LivePlaylistIsPolledAndItsWindowSlides) {
    RouteServer s([&](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/live.m3u8") {
            // First poll: 0 and 1. Later polls: 1, 2 and the end.
            r.body = s.hits("/live.m3u8") <= 1
                    ? "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:2,\nl0.ts\n#EXTINF:2,\nl1.ts\n"
                    : "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:1\n#EXTINF:2,\nl1.ts\n#EXTINF:2,\nl2.ts\n#EXT-X-ENDLIST\n";
        } else if (path.compare(0, 2, "/l") == 0) {
            r.body = path.substr(1, 2) + bytes('.', 1000);
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/live.m3u8"));
    ASSERT_TRUE(h.start());
    const std::string got = readAll(h);
    const std::string seg = bytes('.', 1000);
    EXPECT_EQ(got, "l0" + seg + "l1" + seg + "l2" + seg);   // l1 once
    EXPECT_EQ(s.hits("/l1.ts"), 1);
    EXPECT_GE(s.hits("/live.m3u8"), 2);
}

TEST_F(HlsFetchTest, EncryptedListIsRefused) {
    RouteServer s([](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/aes.m3u8") r.body = "#EXTM3U\n#EXT-X-KEY:METHOD=AES-128,URI=\"k.bin\"\n#EXTINF:6,\na.ts\n";
        else r.body = "never fetched";
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/aes.m3u8"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h, 5000), "");
    EXPECT_EQ(s.hits("/a.ts"), 0);
}

TEST_F(HlsFetchTest, DirectStreamPassesThrough) {
    // A URL that is no playlist: read once as text (the probe), then streamed as it is.
    const std::string body = std::string("\x47\x40\x00\x10", 4) + bytes('t', 20000);
    RouteServer s([&](const std::string&, const std::string&) {
        Reply r;
        r.body = body;
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/channel.ts"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), body);
    EXPECT_EQ(s.hits("/channel.ts"), 2);
}

TEST_F(HlsFetchTest, StationPointerLeadsToAShoutcastStream) {
    RouteServer s([](const std::string&, const std::string&) {
        Reply r;
        r.statusLine = "ICY 200 OK";
        r.headers = "icy-name: Thimsy Test\r\n";
        r.body = "OggS";
        r.block = bytes('o', 4096);
        r.streamBytes = 40960;   // then a clean close: the station ended
        return r;
    });
    ASSERT_TRUE(s.ok());
    // The .pls on another server; its first http entry is the stream (File1, absolute).
    RouteServer pointer([&](const std::string&, const std::string&) {
        Reply r;
        r.body = "[playlist]\nNumberOfEntries=2\nFile1=" + s.url("/stream") + "\nTitle1=Thimsy Test\n";
        return r;
    });
    ASSERT_TRUE(pointer.ok());
    NanoHls h(pointer.url("/listen.pls"), /*directHint=*/true);
    ASSERT_TRUE(h.start());
    // The ICY head is part of the bytes on both builds: curl --http0.9 (Android) and libcurl's
    // CURLOPT_HTTP09_ALLOWED (Linux) read an "ICY 200 OK" answer whole as body, and the demuxer
    // finds the audio after it. route_server sends no Content-Length when streamBytes > 0.
    EXPECT_EQ(readAll(h), std::string("ICY 200 OK\r\nConnection: close\r\nicy-name: Thimsy Test\r\n\r\n") + "OggS" +
                                  bytes('o', 40960));
    EXPECT_EQ(s.hits("/stream"), 1);   // a clean end is not reconnected
    const std::string head = s.lastHead("/stream");
    EXPECT_TRUE(hasHeader(head, "Icy-MetaData: 0"));
    EXPECT_TRUE(hasHeader(head, "User-Agent: gammaos-nano-iptv"));
}

TEST_F(HlsFetchTest, DroppedRadioStreamReconnects) {
    RouteServer s([&](const std::string&, const std::string&) {
        Reply r;
        if (s.hits("/drop") <= 1) {
            // Promises a megabyte, sends 80 KB and closes: a drop after real audio (curl 18).
            r.headers = "Content-Length: 1000000\r\n";
            r.block = bytes('1', 8192);
            r.streamBytes = 80 * 1024;
        } else {
            r.body = bytes('2', 3000);   // the station's clean end
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/drop"), /*directHint=*/true);
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h, 30000), bytes('1', 80 * 1024) + bytes('2', 3000));
    EXPECT_EQ(s.hits("/drop"), 2);
}

TEST_F(HlsFetchTest, TeardownStopsAnEndlessStreamAtOnce) {
    RouteServer s([](const std::string&, const std::string&) {
        Reply r;
        r.statusLine = "ICY 200 OK";
        r.block = bytes('e', 4096);
        r.streamBytes = -1;
        r.blockDelayMs = 20;
        return r;
    });
    ASSERT_TRUE(s.ok());
    std::unique_ptr<NanoHls> h(new NanoHls(s.url("/endless"), /*directHint=*/true));
    ASSERT_TRUE(h->start());
    ASSERT_TRUE(compat_test::eventually([&] { return h->produced() > 16384; }, 10000));
    EXPECT_EQ(tempFiles(tmp_), 0);   // the file has no name while it plays: a crash or a power cut leaves nothing
    const auto t0 = std::chrono::steady_clock::now();
    h->requestStop();
    char c;
    EXPECT_EQ(h->readAt(0, &c, 1), -1);   // a reader is let go at once
    h.reset();                             // joins the fetcher: the cancel ends the transfer
    EXPECT_LT(msSince(t0), 3000);
    EXPECT_EQ(tempFiles(tmp_), 0);
}

TEST_F(HlsFetchTest, NothingThereEndsWithNoBytes) {
    RouteServer s([](const std::string&, const std::string&) {
        Reply r;
        r.code = 404;
        r.reason = "Not Found";
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/gone.m3u8"));
    ASSERT_TRUE(h.start());
    // An empty error page: an empty text fetch ends the stream (as before: curl printed nothing).
    EXPECT_EQ(readAll(h, 5000), "");
    EXPECT_EQ(h.produced(), 0);
}

// A channel list's address often leads to another server: the segments are that one's.
TEST_F(HlsFetchTest, ARedirectedListsSegmentsAreLookedForWhereItIs) {
    RouteServer s([](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/ch/5") {
            r.code = 302;
            r.reason = "Found";
            r.headers = "Location: /cdn/five/index.m3u8?token=a/b\r\n";
        } else if (path == "/cdn/five/index.m3u8?token=a/b") {
            r.body = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=500\nlow/index.m3u8\n";
        } else if (path == "/cdn/five/low/index.m3u8") {
            r.body = "#EXTM3U\n#EXTINF:6,\ns 1.ts\n#EXT-X-ENDLIST\n";
        } else if (path == "/cdn/five/low/s%201.ts") {
            r.body = bytes('r', 900);
        } else {
            r.code = 404;
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/ch/5"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), bytes('r', 900));
}

TEST_F(HlsFetchTest, AnErrorPageIsNoPicture) {
    RouteServer s([](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/v.m3u8") {
            r.body = "#EXTM3U\n#EXTINF:6,\na.ts\n#EXTINF:6,\ngone.ts\n#EXTINF:6,\nb.ts\n#EXT-X-ENDLIST\n";
        } else if (path == "/gone.ts") {
            r.code = 404;
            r.reason = "Not Found";
            r.body = "<html><body>Not Found</body></html>";
        } else {
            r.body = path.substr(1, 1) + bytes('.', 500);
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/v.m3u8"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "a" + bytes('.', 500) + "b" + bytes('.', 500));
}

// The network goes for a moment in the middle of a film: it goes on at the same place, each segment once.
TEST_F(HlsFetchTest, AFilmWaitsForTheNetwork) {
    NanoHls::setRetryTimes(std::chrono::seconds(30), std::chrono::milliseconds(20));
    RouteServer s([&](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/v.m3u8") {
            r.body = "#EXTM3U\n#EXTINF:6,\na.ts\n#EXTINF:6,\nb.ts\n#EXTINF:6,\nc.ts\n#EXT-X-ENDLIST\n";
        } else {
            r.drop = path == "/b.ts" && s.hits(path) <= 3;
            r.body = path;
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/v.m3u8"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "/a.ts/b.ts/c.ts");
    EXPECT_EQ(s.hits("/b.ts"), 4);
    EXPECT_EQ(s.hits("/c.ts"), 1);
}

// It stays away: the film ends where it is and does not go on with what comes later.
TEST_F(HlsFetchTest, AFilmEndsWhenTheNetworkStaysAway) {
    NanoHls::setRetryTimes(std::chrono::milliseconds(500), std::chrono::milliseconds(20));
    RouteServer s([&](const std::string& path, const std::string&) {
        Reply r;
        r.drop = path == "/b.ts" || (path == "/v.m3u8" && s.hits("/b.ts") > 0);
        r.body = path == "/v.m3u8"
                ? "#EXTM3U\n#EXTINF:6,\na.ts\n#EXTINF:6,\nb.ts\n#EXTINF:6,\nc.ts\n#EXT-X-ENDLIST\n" : path;
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/v.m3u8"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "/a.ts");
    EXPECT_TRUE(h.finished());
    EXPECT_GT(s.hits("/b.ts"), 2);
    EXPECT_EQ(s.hits("/c.ts"), 0);
}

// The network is there (the list comes) and two segments never do: only they are missing, and the second one
// is not waited for again.
TEST_F(HlsFetchTest, AFilmPassesSegmentsThatNeverCome) {
    NanoHls::setRetryTimes(std::chrono::milliseconds(500), std::chrono::milliseconds(20));
    RouteServer s([](const std::string& path, const std::string&) {
        Reply r;
        r.drop = path == "/b.ts" || path == "/c.ts";
        r.body = path == "/v.m3u8"
                ? "#EXTM3U\n#EXTINF:6,\na.ts\n#EXTINF:6,\nb.ts\n#EXTINF:6,\nc.ts\n#EXTINF:6,\nd.ts\n#EXT-X-ENDLIST\n" : path;
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/v.m3u8"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "/a.ts/d.ts");
    EXPECT_GT(s.hits("/b.ts"), 2);
    EXPECT_EQ(s.hits("/c.ts"), 1);
}

// Part of a segment may be with the reader already: the rest is lost, and it is not fetched again behind it.
TEST_F(HlsFetchTest, ASegmentCutInTheMiddleIsNotFetchedTwice) {
    RouteServer s([](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/v.m3u8") {
            r.body = "#EXTM3U\n#EXTINF:6,\ncut.ts\n#EXTINF:6,\nb.ts\n#EXT-X-ENDLIST\n";
        } else if (path == "/cut.ts") {
            r.headers = "Content-Length: 5000\r\n";
            r.block = bytes('c', 1000);
            r.streamBytes = 1000;
        } else {
            r.body = path;
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/v.m3u8"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), bytes('c', 1000) + "/b.ts");
    EXPECT_EQ(s.hits("/cut.ts"), 1);
}

// The header of fragmented MP4 is lost with the connection: nothing goes into the file before it.
TEST_F(HlsFetchTest, NoSegmentComesBeforeItsHeader) {
    NanoHls::setRetryTimes(std::chrono::seconds(30), std::chrono::milliseconds(20));
    RouteServer s([&](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/f.m3u8") {
            r.body = "#EXTM3U\n#EXT-X-MAP:URI=\"init.mp4\"\n#EXTINF:6,\n1.m4s\n#EXTINF:6,\n2.m4s\n#EXT-X-ENDLIST\n";
        } else {
            r.drop = path == "/init.mp4" && s.hits(path) <= 2;
            r.body = path;
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/f.m3u8"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "/init.mp4/1.m4s/2.m4s");
    EXPECT_EQ(s.hits("/init.mp4"), 3);
}

// An address that cannot be asked at all is stepped over, as a refused one is, not waited for.
TEST_F(HlsFetchTest, ASegmentThatCannotBeAskedIsNotWaitedFor) {
    RouteServer s([](const std::string& path, const std::string&) {
        Reply r;
        r.body = path == "/v.m3u8"
                ? "#EXTM3U\n#EXTINF:6,\na.ts\n#EXTINF:6,\nrtmp://s.example/x\n#EXTINF:6,\nb.ts\n#EXT-X-ENDLIST\n" : path;
        return r;
    });
    ASSERT_TRUE(s.ok());
    const auto t0 = std::chrono::steady_clock::now();
    NanoHls h(s.url("/v.m3u8"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "/a.ts/b.ts");
    EXPECT_LT(msSince(t0), 5000);
}

// A live channel: a lost segment that the list still names comes on the next round, in its place.
TEST_F(HlsFetchTest, ALiveChannelAsksForALostSegmentAgain) {
    RouteServer s([&](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/live.m3u8") {
            r.body = "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:2,\nl0.ts\n#EXTINF:2,\nl1.ts\n#EXTINF:2,\nl2.ts\n";
            if (s.hits(path) > 1) r.body += "#EXT-X-ENDLIST\n";
        } else {
            r.drop = path == "/l1.ts" && s.hits(path) <= 1;
            r.body = path;
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/live.m3u8"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "/l0.ts/l1.ts/l2.ts");
    EXPECT_EQ(s.hits("/l0.ts"), 1);
    EXPECT_EQ(s.hits("/l1.ts"), 2);
}

// ... and one that has left the list is given up.
TEST_F(HlsFetchTest, ALiveChannelGoesOnBehindASegmentThatIsGone) {
    RouteServer s([&](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/live.m3u8") {
            r.body = s.hits(path) <= 1
                    ? "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:2,\nl0.ts\n#EXTINF:2,\nl1.ts\n"
                    : "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:2\n#EXTINF:2,\nl2.ts\n#EXTINF:2,\nl3.ts\n#EXT-X-ENDLIST\n";
        } else {
            r.drop = path == "/l1.ts";
            r.body = path;
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/live.m3u8"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "/l0.ts/l2.ts/l3.ts");
    EXPECT_EQ(s.hits("/l1.ts"), 1);
}

// The list comes and one segment in it never does: a channel with hours to go back in does not stand
// still at it for good.
TEST_F(HlsFetchTest, ALiveChannelGivesUpASegmentThatNeverComes) {
    NanoHls::setRetryTimes(std::chrono::seconds(2), std::chrono::milliseconds(20));
    RouteServer s([&](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/live.m3u8") {
            r.body = "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:2,\nl0.ts\n#EXTINF:2,\nl1.ts\n#EXTINF:2,\nl2.ts\n";
            if (s.hits("/l2.ts") > 0) r.body += "#EXT-X-ENDLIST\n";
        } else {
            r.drop = path == "/l1.ts";
            r.body = path;
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/live.m3u8"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "/l0.ts/l2.ts");
    EXPECT_GE(s.hits("/l1.ts"), 2);
}

// Two neighbours that never come (an ad's pieces on a blocked server): passed together, not a minute each,
// which would be longer than the channel waits for something new.
TEST_F(HlsFetchTest, ALiveChannelPassesNeighboursThatNeverComeTogether) {
    NanoHls::setRetryTimes(std::chrono::seconds(2), std::chrono::milliseconds(20));
    RouteServer s([&](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/live.m3u8") {
            r.body = "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:2,\nl0.ts\n#EXTINF:2,\nl1.ts\n#EXTINF:2,\nl2.ts\n"
                     "#EXTINF:2,\nl3.ts\n";
            if (s.hits("/l3.ts") > 0) r.body += "#EXT-X-ENDLIST\n";
        } else {
            r.drop = path == "/l1.ts" || path == "/l2.ts";
            r.body = path;
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/live.m3u8"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "/l0.ts/l3.ts");
    EXPECT_EQ(s.hits("/l2.ts"), 1);   // in the round that gave l1 up
    EXPECT_EQ(s.hits("/l3.ts"), 1);
}

// Nothing behind the lost segment comes either: it is not given up, and plays in its place when it comes.
TEST_F(HlsFetchTest, ALiveChannelKeepsALostSegmentWhileNoneBehindItComes) {
    NanoHls::setRetryTimes(std::chrono::seconds(2), std::chrono::milliseconds(20));
    RouteServer s([&](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/live.m3u8") {
            r.body = "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:2,\nl0.ts\n#EXTINF:2,\nl1.ts\n#EXTINF:2,\nl2.ts\n";
            if (s.hits("/l2.ts") > 1) r.body += "#EXT-X-ENDLIST\n";
        } else {
            r.drop = path != "/l0.ts" && s.hits("/l1.ts") <= 2;
            r.body = path;
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/live.m3u8"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "/l0.ts/l1.ts/l2.ts");
    EXPECT_EQ(s.hits("/l1.ts"), 3);
    EXPECT_EQ(s.hits("/l2.ts"), 2);
}

// Closing the player while the network is away: at once, not after the pause or the two minutes.
TEST_F(HlsFetchTest, ClosingDoesNotWaitForTheNetwork) {
    NanoHls::setRetryTimes(std::chrono::minutes(2), std::chrono::seconds(20));
    RouteServer s([&](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/v.m3u8") {
            r.body = "#EXTM3U\n#EXTINF:6,\na.ts\n#EXTINF:6,\nb.ts\n#EXT-X-ENDLIST\n";
        } else if (path == "/radio" && s.hits(path) <= 1) {
            r.headers = "Content-Length: 1000000\r\n";
            r.block = bytes('1', 8192);
            r.streamBytes = 80 * 1024;
        } else {
            r.drop = path != "/a.ts";
            r.body = path;
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    for (const char* path : {"/v.m3u8", "/radio"}) {
        const bool radio = path[1] == 'r';
        std::unique_ptr<NanoHls> h(new NanoHls(s.url(path), radio));
        ASSERT_TRUE(h->start());
        ASSERT_TRUE(compat_test::eventually(
                [&] { return radio ? h->produced() == 80 * 1024 : s.hits("/b.ts") >= 1; }, 10000));
        usleep(200000);   // it waits for its next try now
        const auto t0 = std::chrono::steady_clock::now();
        h.reset();
        EXPECT_LT(msSince(t0), 2000) << path;
    }
}

// Wi-Fi is away for longer than six quick tries take: a station that played goes on all the same.
TEST_F(HlsFetchTest, AStationIsAskedUntilTheNetworkIsBack) {
    NanoHls::setRetryTimes(std::chrono::seconds(30), std::chrono::milliseconds(20));
    RouteServer s([&](const std::string& path, const std::string&) {
        Reply r;
        const int hit = s.hits(path);
        if (hit <= 1) {
            r.headers = "Content-Length: 1000000\r\n";
            r.block = bytes('1', 8192);
            r.streamBytes = 80 * 1024;
        } else {
            r.drop = hit <= 11;
            r.body = bytes('2', 3000);
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/live"), /*directHint=*/true);
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), bytes('1', 80 * 1024) + bytes('2', 3000));
    EXPECT_EQ(s.hits("/live"), 12);
}

// It stays away: the station ends after the time limit.
TEST_F(HlsFetchTest, AStationEndsWhenTheNetworkStaysAway) {
    NanoHls::setRetryTimes(std::chrono::seconds(1), std::chrono::milliseconds(20));
    RouteServer s([&](const std::string& path, const std::string&) {
        Reply r;
        r.drop = s.hits(path) > 1;
        r.headers = "Content-Length: 1000000\r\n";
        r.block = bytes('1', 8192);
        r.streamBytes = 80 * 1024;
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/live"), /*directHint=*/true);
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), bytes('1', 80 * 1024));
    EXPECT_TRUE(h.finished());
}

// Six tries, as before: a station that refuses after it played (it did answer), and one that never sent anything.
TEST_F(HlsFetchTest, SixTriesForAStationThatRefusesOrNeverPlayed) {
    NanoHls::setRetryTimes(std::chrono::minutes(2), std::chrono::milliseconds(20));
    RouteServer s([&](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/dead") {
            r.drop = true;
        } else if (s.hits(path) <= 1) {
            r.headers = "Content-Length: 1000000\r\n";
            r.block = bytes('1', 8192);
            r.streamBytes = 80 * 1024;
        } else {
            r.code = 503;
            r.reason = "Service Unavailable";
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls full(s.url("/full"), /*directHint=*/true);
    ASSERT_TRUE(full.start());
    EXPECT_EQ(readAll(full), bytes('1', 80 * 1024));
    EXPECT_EQ(s.hits("/full"), 7);
    NanoHls dead(s.url("/dead"), /*directHint=*/true);
    ASSERT_TRUE(dead.start());
    EXPECT_EQ(readAll(dead), "");
    EXPECT_EQ(s.hits("/dead"), 6);
}

TEST_F(HlsFetchTest, AStationThatIsGoneEndsAtOnce) {
    RouteServer s([](const std::string&, const std::string&) {
        Reply r;
        r.code = 404;
        r.reason = "Not Found";
        r.body = "<html><body>Not Found</body></html>";
        return r;
    });
    ASSERT_TRUE(s.ok());
    const auto t0 = std::chrono::steady_clock::now();
    NanoHls h(s.url("/live"), /*directHint=*/true);
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "");
    EXPECT_LT(msSince(t0), 3000);
    EXPECT_EQ(s.hits("/live"), 1);
}

// A channel whose address is the stream itself: told from a list by its first bytes, not after 15 s.
TEST_F(HlsFetchTest, AnEndlessDirectChannelStartsAtOnce) {
    RouteServer s([](const std::string&, const std::string&) {
        Reply r;
        r.block = "\x47" + bytes('t', 187);
        r.streamBytes = -1;
        r.blockDelayMs = 5;
        return r;
    });
    ASSERT_TRUE(s.ok());
    const auto t0 = std::chrono::steady_clock::now();
    NanoHls h(s.url("/live/user/77.ts"));
    ASSERT_TRUE(h.start());
    ASSERT_TRUE(compat_test::eventually([&] { return h.produced() > 1880; }, 10000));
    EXPECT_LT(msSince(t0), 5000);
    EXPECT_EQ(s.hits("/live/user/77.ts"), 2);
}

// A film comes much faster than it plays: only a stretch of it is kept before it is needed.
TEST_F(HlsFetchTest, AFilmIsFetchedOnlySoFarAhead) {
    RouteServer s([](const std::string&, const std::string&) {
        Reply r;
        r.block = bytes('f', 256 * 1024);
        r.streamBytes = 200LL * 1024 * 1024;
        r.blockDelayMs = 0;
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/film.mp4"));
    ASSERT_TRUE(h.start());
    ASSERT_TRUE(compat_test::eventually([&] { return h.produced() > 4 * 1024 * 1024; }, 20000));
    int64_t held = -1;
    ASSERT_TRUE(compat_test::eventually([&] {   // it stands still
        const int64_t before = h.produced();
        usleep(300000);
        held = h.produced();
        return held == before;
    }, 30000));
    EXPECT_LE(held, 34LL * 1024 * 1024);
    char c;
    EXPECT_EQ(h.readAt((off64_t)held - 1, &c, 1), 1);   // the reader comes near: it goes on
    EXPECT_TRUE(compat_test::eventually([&] { return h.produced() > held; }, 10000));
}

// Fragmented MP4 in one file: its header once, then each part.
TEST_F(HlsFetchTest, PartsOfOneFileAfterItsHeader) {
    RouteServer s([](const std::string& path, const std::string& head) {
        Reply r;
        if (path == "/f.m3u8") {
            r.body = "#EXTM3U\n#EXT-X-MAP:URI=\"all.mp4\",BYTERANGE=\"4@0\"\n#EXTINF:6,\n#EXT-X-BYTERANGE:3@4\nall.mp4\n"
                     "#EXTINF:6,\n#EXT-X-BYTERANGE:5\nall.mp4\n#EXT-X-ENDLIST\n";
            return r;
        }
        const std::string file = "INITonethree--rest";
        const size_t at = head.find("Range: bytes=");
        int first = 0, last = 0;
        if (at == std::string::npos || sscanf(head.c_str() + at, "Range: bytes=%d-%d", &first, &last) != 2) {
            r.code = 400;
            return r;
        }
        r.code = 206;
        r.reason = "Partial Content";
        r.body = file.substr((size_t)first, (size_t)(last - first + 1));
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/f.m3u8"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "INITonethree");
    EXPECT_EQ(s.hits("/all.mp4"), 3);
}

TEST_F(HlsFetchTest, SoundInAListOfItsOwnGoesToTheSoundPlayer) {
    RouteServer s([](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/m.m3u8") {
            r.body = "#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",NAME=\"x\",DEFAULT=YES,URI=\"a/list.m3u8\"\n"
                     "#EXT-X-STREAM-INF:BANDWIDTH=9,AUDIO=\"a\"\nv/list.m3u8\n";
        } else if (path == "/a/list.m3u8" || path == "/v/list.m3u8") {
            r.body = "#EXTM3U\n#EXTINF:6,\n1.mp4\n#EXT-X-ENDLIST\n";
        } else {
            r.body = path;
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls picture(s.url("/m.m3u8"));
    ASSERT_TRUE(picture.start());
    EXPECT_EQ(readAll(picture), "/v/1.mp4");
    NanoHls sound(s.url("/m.m3u8"), /*directHint=*/false, /*sound=*/true);
    ASSERT_TRUE(sound.start());
    EXPECT_EQ(readAll(sound), "/a/1.mp4");
}

TEST_F(HlsFetchTest, AChannelOneCanGoBackInBeginsNow) {
    RouteServer s([&](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/dvr.m3u8") {
            r.body = "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:1000\n";
            for (int i = 1000; i < 1100; i++) r.body += "#EXTINF:6,\nd" + std::to_string(i) + "\n";
            if (s.hits("/dvr.m3u8") > 1) r.body += "#EXT-X-ENDLIST\n";
        } else {
            r.body = path;
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/dvr.m3u8"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "/d1095/d1096/d1097/d1098/d1099");
}

TEST_F(HlsFetchTest, AChannelThatBecomesEncryptedEnds) {
    RouteServer s([](const std::string& path, const std::string&) {
        Reply r;
        r.body = path == "/ad.m3u8" ? "#EXTM3U\n#EXTINF:6,\nad.ts\n#EXT-X-KEY:METHOD=AES-128,URI=\"k\"\n#EXTINF:6,\nfilm.ts\n"
                                    : path;
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/ad.m3u8"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "/ad.ts");   // no noise after it
    EXPECT_EQ(s.hits("/film.ts"), 0);
}

// A station with several servers, the first one down; and what it plays is known before it is opened.
TEST_F(HlsFetchTest, AStationsNextServerIsAsked) {
    RouteServer s([](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/gone") r.code = 404;
        else r.body = "OggS" + bytes('o', 100);
        return r;
    });
    ASSERT_TRUE(s.ok());
    RouteServer pointer([&](const std::string&, const std::string&) {
        Reply r;
        r.body = "[playlist]\nFile1=http://127.0.0.1:1/down\nFile2=" + s.url("/gone") + "\nFile3=" + s.url("/live") + "\n";
        return r;
    });
    ASSERT_TRUE(pointer.ok());
    const nanoseam::http::CancelFn stay = [] { return false; };
    const mf::Station st = mf::askStation(pointer.url("/listen.pls"), stay);
    EXPECT_EQ(st.url, s.url("/live"));
    EXPECT_EQ(st.sniff, mf::IcySniff::kOgg);
    // Nothing answers: the address itself, for the player to fail on.
    EXPECT_EQ(mf::askStation(s.url("/gone"), stay).url, s.url("/gone"));
}

// A Shoutcast server that is full, or has no source, says so with its own status line, which comes as body.
TEST_F(HlsFetchTest, AStationsNextServerIsAskedWhenAShoutcastServerIsFull) {
    RouteServer s([](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/full") r.statusLine = "ICY 401 Service Unavailable";
        else if (path == "/no-source") r.statusLine = "ICY 404 Resource Not Found";
        else r.statusLine = "ICY 200 OK";
        if (path == "/live") r.body = "OggS" + bytes('o', 100);
        return r;
    });
    ASSERT_TRUE(s.ok());
    RouteServer pointer([&](const std::string&, const std::string&) {
        Reply r;
        r.body = "[playlist]\nFile1=" + s.url("/full") + "\nFile2=" + s.url("/no-source") + "\nFile3=" + s.url("/live") + "\n";
        return r;
    });
    ASSERT_TRUE(pointer.ok());
    const nanoseam::http::CancelFn stay = [] { return false; };
    const mf::Station st = mf::askStation(pointer.url("/listen.pls"), stay);
    EXPECT_EQ(st.url, s.url("/live"));
    EXPECT_EQ(st.sniff, mf::IcySniff::kOgg);
    // A station with this one server: its own address, for the player to fail on, as before.
    const mf::Station one = mf::askStation(s.url("/full"), stay);
    EXPECT_EQ(one.url, s.url("/full"));
    EXPECT_EQ(one.sniff, mf::IcySniff::kUnknown);
    EXPECT_FALSE(one.hls);
}

// A directory's address that names no playlist: its text leads to a .pls, and that one to the stream.
TEST_F(HlsFetchTest, APointerIsKnownByItsText) {
    RouteServer s([&](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/Tune.ashx?id=s1") r.body = s.url("/listen.pls") + "\r\n";
        else if (path == "/listen.pls") r.body = "[playlist]\nFile1=" + s.url("/gone") + "\nFile2=" + s.url("/live") + "\n";
        else if (path == "/live") r.body = "OggS" + bytes('o', 100);
        else r.code = 404;
        return r;
    });
    ASSERT_TRUE(s.ok());
    const mf::Station st = mf::askStation(s.url("/Tune.ashx?id=s1"), [] { return false; });
    EXPECT_EQ(st.url, s.url("/live"));
    EXPECT_EQ(st.sniff, mf::IcySniff::kOgg);
    EXPECT_FALSE(st.hls);
}

// A station whose address leads to an HLS list without saying so.
TEST_F(HlsFetchTest, AnHlsStationIsKnownByItsText) {
    RouteServer s([](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/station") {
            r.code = 302;
            r.reason = "Found";
            r.headers = "Location: /cdn/live/index\r\n";
        } else if (path == "/cdn/live/index") {
            r.body = "#EXTM3U\n#EXT-X-TARGETDURATION:6\n#EXTINF:6,\n1.aac\n#EXTINF:6,\n2.aac\n#EXT-X-ENDLIST\n";
        } else {
            r.body = path;
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    const mf::Station st = mf::askStation(s.url("/station"), [] { return false; });
    EXPECT_TRUE(st.hls);
    EXPECT_EQ(st.url, s.url("/station"));
    NanoHls h(st.url, /*directHint=*/true, /*sound=*/true);
    h.takeAsList();
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "/cdn/live/1.aac/cdn/live/2.aac");
}

// An address among the bytes of a station's head or sound is no pointer; nor are the pieces an .m3u8 names.
TEST_F(HlsFetchTest, SoundIsNotTakenForAPointer) {
    RouteServer s([&](const std::string& path, const std::string&) {
        Reply r;
        const std::string line = "\n" + s.url("/other") + "\n";
        if (path == "/icy") {
            r.statusLine = "ICY 200 OK";
            r.body = line;
        } else if (path == "/mp3") {
            r.body = std::string("\xFF\xFB\x90\0", 4) + line;
        } else if (path == "/plain.m3u8") {
            r.body = "#EXTM3U\n#EXTINF:6," + line;
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    for (const char* path : {"/icy", "/mp3", "/plain.m3u8"}) {
        const mf::Station st = mf::askStation(s.url(path), [] { return false; });
        EXPECT_EQ(st.url, s.url(path));
        EXPECT_FALSE(st.hls) << path;
    }
    EXPECT_EQ(s.hits("/other"), 0);
}

TEST_F(HlsFetchTest, APointerToItselfComesToAnEnd) {
    RouteServer s([&](const std::string&, const std::string&) {
        Reply r;
        r.body = s.url("/loop") + "\n" + s.url("/loop") + "\n";
        return r;
    });
    ASSERT_TRUE(s.ok());
    EXPECT_EQ(mf::askStation(s.url("/loop"), [] { return false; }).url, s.url("/loop"));
    EXPECT_LE(s.hits("/loop"), (int)mf::kMaxAsked);
}

TEST_F(HlsFetchTest, RadioProbeRequest) {
    // NanoIcyDemux::probe: Http get with probeRequest and kProbeBytes, then sniffIcy.
    RouteServer s([](const std::string&, const std::string&) {
        Reply r;
        r.statusLine = "ICY 200 OK";
        r.body = std::string(100, 'x') + "OggS";
        r.block = bytes('z', 4096);
        r.streamBytes = -1;
        return r;
    });
    ASSERT_TRUE(s.ok());
    std::string head;
    const nanoseam::http::Response r =
            nanoseam::http::get(mf::probeRequest(s.url("/live")), &head, mf::kProbeBytes);
    EXPECT_EQ(r.status, nanoseam::http::Status::CapReached);
    EXPECT_EQ(head.size(), (size_t)mf::kProbeBytes);
    EXPECT_EQ(mf::sniffIcy(reinterpret_cast<const uint8_t*>(head.data()), head.size()), mf::IcySniff::kOgg);
    const std::string req = s.lastHead("/live");
    EXPECT_TRUE(hasHeader(req, "Range: bytes=0-8191"));
    EXPECT_TRUE(hasHeader(req, "Icy-MetaData: 0"));
    EXPECT_TRUE(hasHeader(req, "User-Agent: gammaos-nano-radio"));
}

TEST_F(HlsFetchTest, ListDownloads) {
    RouteServer s([](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/iptv.m3u8") {
            r.body = "#EXTM3U\n#EXTINF:-1 group-title=\"News\",Channel One\nhttps://x.example/one.m3u8\n";
        } else if (path == "/radio.m3u") {
            r.body = "http://a.example/live\nhttp://b.example/live\n";
        } else if (path == "/short") {
            r.body = "#EXTM3U\n";
        } else if (path == "/cut") {
            // A list whose head looks right, cut after 100 more bytes of a promised 100000 (curl 18).
            r.headers = "Content-Length: 100000\r\n";
            r.body = "#EXTM3U\n#EXTINF:-1 group-title=\"News\",Channel One\nhttps://x.example/one.m3u8\n";
            r.block = bytes('#', 100);
            r.streamBytes = 100;
        } else {
            r.code = 404;
            r.reason = "Not Found";
            r.body = "<html><body>Not Found, and long enough to pass a size check alone</body></html>";
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    const std::string dst = dir_ / "list.tmp";
    EXPECT_TRUE(mf::fetchList(s.url("/iptv.m3u8"), dst, mf::kIptvUserAgent, 64, false));
    EXPECT_TRUE(hasHeader(s.lastHead("/iptv.m3u8"), "User-Agent: gammaos-nano-iptv"));
    EXPECT_TRUE(mf::fetchList(s.url("/radio.m3u"), dst, mf::kRadioUserAgent, 16, true));
    EXPECT_FALSE(mf::fetchList(s.url("/radio.m3u"), dst, mf::kIptvUserAgent, 64, false));   // IPTV wants #EXTM3U
    EXPECT_FALSE(mf::fetchList(s.url("/short"), dst, mf::kIptvUserAgent, 64, false));
    EXPECT_FALSE(mf::fetchList(s.url("/missing"), dst, mf::kRadioUserAgent, 16, true));
    // A download cut short is refused and removed, though its head looks right (CU-MEDIA-APPS-3).
    EXPECT_FALSE(mf::fetchList(s.url("/cut"), dst, mf::kIptvUserAgent, 64, false));
    EXPECT_NE(access(dst.c_str(), F_OK), 0);
    // A stale file is never taken for a failed download.
    EXPECT_TRUE(mf::fetchList(s.url("/radio.m3u"), dst, mf::kRadioUserAgent, 16, true));
    EXPECT_FALSE(mf::fetchList("http://127.0.0.1:1/refused", dst, mf::kRadioUserAgent, 16, true));
    EXPECT_FALSE(mf::fetchList("http://127.0.0.1/it's", dst, mf::kRadioUserAgent, 16, true));
}

// What the player is told of a list that did not come: to connect only when nothing answered.
TEST_F(HlsFetchTest, AListThatFailedSaysWhetherSomethingAnswered) {
    RouteServer s([](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/shoutcast") {
            r.statusLine = "ICY 200 OK";
            r.body = bytes('m', 4096);
        } else if (path == "/circle") {
            r.code = 302;
            r.reason = "Found";
            r.headers = "Location: /circle\r\n";
        } else if (path == "/icecast") {
            r.block = bytes('m', 4096);
            r.streamBytes = -1;
            r.blockDelayMs = 20;
        } else {
            r.code = 404;
            r.reason = "Not Found";
            r.body = "<html><body>Not Found</body></html>";
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    const std::string dst = dir_ / "list.tmp";
    const nanoseam::http::CancelFn stay = [] { return false; };
    bool answered = false;
    EXPECT_FALSE(mf::fetchList(s.url("/missing"), dst, mf::kRadioUserAgent, 16, true, stay, &answered));
    EXPECT_TRUE(answered);
    EXPECT_FALSE(mf::fetchList("http://127.0.0.1:1/refused", dst, mf::kRadioUserAgent, 16, true, stay, &answered));
    EXPECT_FALSE(answered);
    EXPECT_FALSE(mf::fetchList("ftp://a.example/list", dst, mf::kRadioUserAgent, 16, true, stay, &answered));
    EXPECT_TRUE(answered);
    // A station's own address in place of a list's, and a page that leads to itself.
    for (const char* path : {"/shoutcast", "/circle"}) {
        answered = false;
        EXPECT_FALSE(mf::fetchList(s.url(path), dst, mf::kRadioUserAgent, 16, true, stay, &answered)) << path;
        EXPECT_TRUE(answered) << path;
    }
    // A stream that never ends takes the whole time limit: one second here.
    const nanoseam::http::Response r =
            nanoseam::http::download(mf::request(s.url("/icecast"), mf::kRadioUserAgent, 1), dst);
    EXPECT_TRUE(r.status == nanoseam::http::Status::Timeout);
    EXPECT_TRUE(mf::somethingAnswered(r));
}

// A server that ends every answer in a way curl takes for a drop: its channel is followed all the same.
TEST_F(HlsFetchTest, AChannelWhoseListsAllEndInADropIsFollowed) {
    RouteServer s([&](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/live.m3u8") {
            const int hit = s.hits("/live.m3u8");
            r.headers = "Content-Length: 100000\r\n";
            r.block = "\n";
            r.streamBytes = 1;
            r.body = "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:2,\nl0.ts\n";
            if (hit != 2) r.body += "#EXTINF:2,\nl1.ts\n";   // the second one has nothing new
            if (hit > 2) r.body += "#EXTINF:2,\nl2.ts\n#EXT-X-ENDLIST\n";
        } else {
            r.body = path;
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/live.m3u8"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "/l0.ts/l1.ts/l2.ts");   // each once
    EXPECT_FALSE(h.missed());   // the reader was there all the time
}

// A long pause: the player is told that a live channel went on without it. A list with its end does not go on.
TEST_F(HlsFetchTest, APausedChannelSaysThatItWentOn) {
    constexpr int64_t kFirst = 40LL * 1024 * 1024;   // more than is fetched ahead
    RouteServer s([](const std::string& path, const std::string&) {
        Reply r;
        if (path == "/live.m3u8" || path == "/film.m3u8") {
            r.body = "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:1,\nbig.ts\n#EXTINF:1,\nnext.ts\n";
            if (path == "/film.m3u8") r.body += "#EXT-X-ENDLIST\n";
        } else if (path == "/big.ts") {
            r.block = bytes('b', 1024 * 1024);
            r.streamBytes = kFirst;
            r.blockDelayMs = 0;
        } else {
            r.body = path;
        }
        return r;
    });
    ASSERT_TRUE(s.ok());
    {
        NanoHls live(s.url("/live.m3u8"));
        ASSERT_TRUE(live.start());
        EXPECT_TRUE(compat_test::eventually([&] { return live.missed(); }, 20000));
        EXPECT_EQ(live.produced(), kFirst);
    }
    NanoHls film(s.url("/film.m3u8"));
    ASSERT_TRUE(film.start());
    ASSERT_TRUE(compat_test::eventually([&] { return film.produced() == kFirst; }, 20000));
    usleep(3500000);   // longer than both segments play
    EXPECT_FALSE(film.missed());
    EXPECT_EQ(s.hits("/next.ts"), 0);
}

namespace {

// The start of an MP4 film whose picture and sound take `mdat` bytes, its index behind them.
std::string filmHead(uint32_t mdat) {
    std::string h = std::string("\0\0\0\x18", 4) + "ftypisom" + bytes('x', 12);
    for (int shift = 24; shift >= 0; shift -= 8) h += (char)((mdat >> shift) & 0xFF);
    return h + "mdat" + bytes('x', 24);
}

// No zeros, and no power of two long: a byte from another place, or from a hole, shows.
std::string filmBlock() {
    std::string b(999983, ' ');
    for (size_t i = 0; i < b.size(); i++) b[i] = (char)(1 + (i * 7 + i / 251) % 255);
    return b;
}

}  // namespace

// The extractor reads a film's start, its index at the end, then the film from the start.
TEST_F(HlsFetchTest, AFilmWithItsIndexCloseBehindKeepsItsBeginning) {
    constexpr int64_t kMiB = 1024 * 1024;
    const std::string head = filmHead((uint32_t)(40 * kMiB)), block = filmBlock();
    RouteServer s([&](const std::string&, const std::string&) {
        Reply r;
        r.body = head;
        r.block = block;
        r.streamBytes = 42 * kMiB;
        r.blockDelayMs = 0;
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/film.mp4"));
    ASSERT_TRUE(h.start());
    char buf[4096];
    for (const int64_t at : {(int64_t)0, 41 * kMiB, 2 * kMiB, 20 * kMiB}) {
        ssize_t n = 0;
        for (int tries = 0; n == 0 && tries < 1000; tries++) {
            n = h.readAt((off64_t)at, buf, sizeof buf);
            if (n == 0) usleep(5000);
        }
        ASSERT_GT(n, 0) << at;
        for (ssize_t i = 0; i < n; i++) {
            const size_t o = (size_t)(at + i);
            ASSERT_EQ(buf[i], o < head.size() ? head[o] : block[(o - head.size()) % block.size()]) << o;
        }
    }
}

TEST_F(HlsFetchTest, AFilmWithItsIndexFarBehindIsRefusedAtOnce) {
    const std::string head = filmHead(100u * 1024 * 1024);
    RouteServer s([&](const std::string&, const std::string&) {
        Reply r;
        r.body = head;
        r.block = bytes('f', 65536);
        r.streamBytes = -1;
        return r;
    });
    ASSERT_TRUE(s.ok());
    const auto t0 = std::chrono::steady_clock::now();
    NanoHls h(s.url("/film.mp4"));
    ASSERT_TRUE(h.start());
    EXPECT_EQ(readAll(h), "");
    EXPECT_TRUE(h.finished());
    EXPECT_EQ(h.produced(), 0);
    EXPECT_LT(msSince(t0), 10000);
}

// What was given back to the drive reads as the end, never as zeros.
TEST_F(HlsFetchTest, WhatIsGivenBackIsNotReadAsZeros) {
    constexpr int64_t kMiB = 1024 * 1024;
    RouteServer s([](const std::string&, const std::string&) {
        Reply r;
        r.block = bytes('f', 1024 * 1024);
        r.streamBytes = -1;
        r.blockDelayMs = 0;
        return r;
    });
    ASSERT_TRUE(s.ok());
    NanoHls h(s.url("/channel"));
    ASSERT_TRUE(h.start());
    std::string buf(65536, '\0');
    const auto t0 = std::chrono::steady_clock::now();
    ssize_t n = 0;
    while ((n = h.readAt((off64_t)(90 * kMiB), &buf[0], buf.size())) == 0 && msSince(t0) < 20000) usleep(5000);
    ASSERT_GT(n, 0);
    // The fetcher gives it back with the next bytes that come; a drive that cannot keeps them right.
    const auto t1 = std::chrono::steady_clock::now();
    while ((n = h.readAt((off64_t)(2 * kMiB), &buf[0], buf.size())) >= 0 && msSince(t1) < 3000) {
        ASSERT_EQ(buf.substr(0, (size_t)n), bytes('f', (size_t)n));
        usleep(5000);
    }
    // The beginning stays, up to its edge.
    n = h.readAt((off64_t)(kMiB - 100), &buf[0], buf.size());
    ASSERT_GE(n, 100);
    EXPECT_EQ(buf.substr(0, (size_t)n), bytes('f', (size_t)n));
}
