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
// radio stream reconnected, a teardown that stops an endless stream at once, and the temp file
// removed. Also the radio probe's request (NanoIcyDemux::probe makes exactly this call) and the
// IPTV and radio list downloads (mediafetch::fetchList).
//
// NanoHls's AMediaDataSource is the NDK's; this program has no media back end, so the five calls
// NanoHls makes are defined below (the bytes are read with NanoHls::readAt, as NanoTsDemux and
// NanoIcyDemux read them). Written, not compiled yet (decision OA-36).

#include "NanoHls.h"

#include <dirent.h>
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
    RouteServer s([](const std::string&, const std::string&) {
        Reply r;
        r.code = 404;
        r.reason = "Not Found";
        r.body = "<html><body>Not Found</body></html>";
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
}
