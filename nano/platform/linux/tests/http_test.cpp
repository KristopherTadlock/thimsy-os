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

// Linux's Http (platform/seams/Http.h over HttpCurl.h; CU-HTTP-SEAM) against a loopback server
// (nano/test/host/fixtures/http/mini_server.h): a body into memory with its cap, an error page, a
// redirect followed or not, a range, a chunked body, a timeout, a cancel, a stream's cap and its
// chunk callback, a Shoutcast answer with and without acceptIcy, the request headers and the default
// User-Agent, HEAD, a TLS failure, the proxy key (and loopback past it), downloads (whole, failed,
// cancelled, stopped half way and tried again, never over the old file until done), the keepalive
// that ends a dead connection, the loopback-only transport the host uses, and
// the shared rules (urlAllowed, requestAllowed, statusForCurlCode, the header parser, the proxy key's forms).

#include "platform/seams/Http.h"

#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <string>
#include <vector>

#include <cutils/properties.h>

#include "HttpCurl.h"
#include "compat_test_util.h"
#include "test/host/fixtures/http/mini_server.h"

using nanoseam::http::Request;
using nanoseam::http::Response;
using nanoseam::http::Status;
namespace http = nanoseam::http;

namespace {

bool exists(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

// This process's socket connected to 127.0.0.1:`port` (the fetch's own: the server's ends have the
// fetch's port as their peer), or -1.
int socketTo(int port) {
    for (int fd = 0; fd < 1024; fd++) {
        sockaddr_storage peer{};
        socklen_t len = sizeof peer;
        if (getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &len) != 0 || peer.ss_family != AF_INET) continue;
        if (ntohs(reinterpret_cast<const sockaddr_in*>(&peer)->sin_port) == port) return fd;
    }
    return -1;
}

int socketOption(int fd, int level, int name) {
    int value = -1;
    socklen_t len = sizeof value;
    return getsockopt(fd, level, name, &value, &len) == 0 ? value : -1;
}

class HttpTest : public compat_test::StoreTest {
 protected:
    void SetUp() override {
        compat_test::StoreTest::SetUp();
        ASSERT_TRUE(server.ok());
    }
    Request req(const std::string& path) const {
        Request r;
        r.url = server.url(path);
        r.timeoutSec = 20;
        return r;
    }
    http_fixture::MiniServer server;
};

int64_t msSince(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}

}  // namespace

// --- shared rules ------------------------------------------------------------------------------

TEST(HttpRules, UrlAllowed) {
    EXPECT_TRUE(http::urlAllowed("http://example.com/x"));
    EXPECT_TRUE(http::urlAllowed("https://gitlab.com/es-de/themes/themes-list/-/raw/master/themes.json"));
    EXPECT_FALSE(http::urlAllowed(""));
    EXPECT_FALSE(http::urlAllowed("file:///etc/passwd"));
    EXPECT_FALSE(http::urlAllowed("ftp://example.com/"));
    EXPECT_FALSE(http::urlAllowed("-K/sdcard/x"));
    EXPECT_FALSE(http::urlAllowed("HTTP://example.com/"));  // lower case only, as the sites checked
    EXPECT_FALSE(http::urlAllowed("http://example.com/a'b"));
    EXPECT_FALSE(http::urlAllowed("http://example.com/a\nb"));
    EXPECT_FALSE(http::urlAllowed("http://example.com/a\rb"));
    EXPECT_FALSE(http::urlAllowed("http://" + std::string(4000, 'a')));
    EXPECT_TRUE(http::urlAllowed("http://" + std::string(http::kMaxUrlLength - 8, 'a')));
}

// The checks every build makes before sending (the firmware's curl would otherwise send "-r 10-5",
// or drop --max-time for a negative timeout).
TEST(HttpRules, RequestAllowed) {
    Request r;
    r.url = "http://example.com/x";
    EXPECT_TRUE(http::requestAllowed(r));
    r.timeoutSec = 0;  // no limit
    EXPECT_TRUE(http::requestAllowed(r));
    r.timeoutSec = -1;
    EXPECT_FALSE(http::requestAllowed(r));
    r.timeoutSec = 30;
    r.rangeFirst = 10;
    EXPECT_TRUE(http::requestAllowed(r));  // to the end
    r.rangeLast = 10;
    EXPECT_TRUE(http::requestAllowed(r));  // one byte
    r.rangeLast = 5;
    EXPECT_FALSE(http::requestAllowed(r));
    r.rangeFirst = -1;  // no range: rangeLast alone is ignored, as both transports ignore it
    EXPECT_TRUE(http::requestAllowed(r));
    r.url = "ftp://example.com/x";
    EXPECT_FALSE(http::requestAllowed(r));
}

TEST(HttpRules, StatusForCurlCode) {
    EXPECT_EQ(http::statusForCurlCode(0), Status::Ok);
    EXPECT_EQ(http::statusForCurlCode(22), Status::HttpError);   // failOnError
    EXPECT_EQ(http::statusForCurlCode(28), Status::Timeout);
    EXPECT_EQ(http::statusForCurlCode(35), Status::Tls);
    EXPECT_EQ(http::statusForCurlCode(60), Status::Tls);
    EXPECT_EQ(http::statusForCurlCode(6), Status::Network);   // could not resolve host
    EXPECT_EQ(http::statusForCurlCode(7), Status::Network);   // could not connect
    EXPECT_EQ(http::statusForCurlCode(1), Status::Network);   // HTTP/0.9 refused
    EXPECT_EQ(http::statusForCurlCode(3), Status::BadRequest);
    EXPECT_EQ(http::statusForCurlCode(42), Status::Cancelled);
    EXPECT_EQ(http::statusForCurlCode(-1), Status::Network);  // Android: the program did not exit
    EXPECT_EQ(http::statusForCurlCode(CURLE_OPERATION_TIMEDOUT), Status::Timeout);
    EXPECT_EQ(http::statusForCurlCode(CURLE_PEER_FAILED_VERIFICATION), Status::Tls);
    EXPECT_EQ(http::statusForCurlCode(CURLE_SSL_CONNECT_ERROR), Status::Tls);
}

TEST(HttpRules, HeaderLines) {
    std::vector<std::pair<std::string, std::string>> h;
    int code = 0;
    http::addHeaderLine("HTTP/1.1 302 Found\r\n", &h, &code);
    http::addHeaderLine("Location: /x\r\n", &h, &code);
    EXPECT_EQ(code, 302);
    ASSERT_EQ(h.size(), 1u);
    http::addHeaderLine("HTTP/2 200\r\n", &h, &code);  // the redirect's headers are dropped
    http::addHeaderLine("date:  Wed, 04 Jun 2026 13:57:10 GMT \r\n", &h, &code);
    http::addHeaderLine("\r\n", &h, &code);
    http::addHeaderLine("no colon here", &h, &code);
    EXPECT_EQ(code, 200);
    ASSERT_EQ(h.size(), 1u);
    Response r;
    r.headers = h;
    EXPECT_EQ(r.header("Date"), "Wed, 04 Jun 2026 13:57:10 GMT");
    EXPECT_EQ(r.header("DATE"), "Wed, 04 Jun 2026 13:57:10 GMT");
    EXPECT_EQ(r.header("Server"), "");
    http::addHeaderLine("ICY 200 OK", &h, &code);
    EXPECT_EQ(code, 200);
    EXPECT_TRUE(h.empty());
}

TEST(HttpRules, ProxyKeyForms) {
    using nanolinux::httpcurl::proxyFromKey;
    EXPECT_EQ(proxyFromKey(""), "");
    EXPECT_EQ(proxyFromKey("  "), "");
    EXPECT_EQ(proxyFromKey("10.0.0.2:3128"), "http://10.0.0.2:3128");
    EXPECT_EQ(proxyFromKey("proxy.lan"), "http://proxy.lan:8080");
    EXPECT_EQ(proxyFromKey(" proxy.lan:81\n"), "http://proxy.lan:81");
    EXPECT_EQ(proxyFromKey("http://p:1"), "http://p:1");
    EXPECT_EQ(proxyFromKey("socks5://p"), "socks5://p:8080");
    EXPECT_EQ(proxyFromKey("[fd00::1]"), "http://[fd00::1]:8080");
    EXPECT_EQ(proxyFromKey("[fd00::1]:3128"), "http://[fd00::1]:3128");
}

// --- get -----------------------------------------------------------------------------------------

TEST_F(HttpTest, GetBody) {
    std::string body = "old";
    const Response r = http::get(req("/hello"), &body, 1 << 20);
    EXPECT_EQ(r.status, Status::Ok);
    EXPECT_EQ(r.httpCode, 200);
    EXPECT_EQ(body, "hello world");
    EXPECT_EQ(r.bytes, 11);
    EXPECT_EQ(r.header("content-type"), "text/plain");
    EXPECT_EQ(r.transportCode, 0);
}

TEST_F(HttpTest, GetStopsAtTheCap) {
    std::string body;
    const Response r = http::get(req("/big"), &body, 1000);
    EXPECT_EQ(r.status, Status::CapReached);
    EXPECT_EQ(body.size(), 1000u);
    EXPECT_EQ(body, http_fixture::pattern(1000));
    EXPECT_EQ(http::get(req("/big"), &body, -1).status, Status::BadRequest);  // a cap is required
    EXPECT_TRUE(body.empty());
}

TEST_F(HttpTest, BodyExactlyAtTheCapIsWhole) {
    std::string body;
    EXPECT_EQ(http::get(req("/hello"), &body, 11).status, Status::Ok);
    EXPECT_EQ(body, "hello world");
}

TEST_F(HttpTest, ErrorPageIsDeliveredAsTheProgramDid) {
    std::string body;
    const Response r = http::get(req("/missing"), &body, 4096);
    EXPECT_EQ(r.status, Status::HttpError);
    EXPECT_EQ(r.httpCode, 404);
    EXPECT_EQ(body, "not here");
}

TEST_F(HttpTest, Redirects) {
    std::string body;
    Response r = http::get(req("/redirect"), &body, 4096);
    EXPECT_EQ(r.status, Status::Ok);
    EXPECT_EQ(r.httpCode, 200);
    EXPECT_EQ(body, "hello world");
    Request q = req("/redirect");
    q.followRedirects = false;
    r = http::get(q, &body, 4096);
    EXPECT_EQ(r.status, Status::Ok);
    EXPECT_EQ(r.httpCode, 302);
    EXPECT_EQ(r.header("Location"), "/hello");
    EXPECT_TRUE(body.empty());
}

TEST_F(HttpTest, FailOnErrorBringsNoErrorPage) {
    std::string body = "old";
    Request q = req("/missing");
    q.failOnError = true;
    const Response r = http::get(q, &body, 4096);
    EXPECT_EQ(r.status, Status::HttpError);
    EXPECT_EQ(r.httpCode, 404);
    EXPECT_EQ(r.transportCode, 22);   // as the curl program's exit status with -f
    EXPECT_TRUE(body.empty());
    q = req("/hello");
    q.failOnError = true;
    EXPECT_EQ(http::get(q, &body, 4096).status, Status::Ok);
    EXPECT_EQ(body, "hello world");
}

TEST_F(HttpTest, FinalUrlIsWhereTheRedirectsLed) {
    std::string body;
    Request q = req("/redirect");
    EXPECT_EQ(http::get(q, &body, 4096).finalUrl, "");   // not asked for
    q.wantFinalUrl = true;
    EXPECT_EQ(http::get(q, &body, 4096).finalUrl, server.url("/hello"));
    q = req("/hello");
    q.wantFinalUrl = true;
    EXPECT_EQ(http::get(q, &body, 4096).finalUrl, q.url);
}

TEST_F(HttpTest, CancelMayLookAtTheBodySoFar) {
    std::string body;
    const Response r = http::get(req("/big"), &body, 64 << 20, [&body] { return !body.empty(); });
    EXPECT_EQ(r.status, Status::Cancelled);
    EXPECT_FALSE(body.empty());
}

TEST_F(HttpTest, Range) {
    Request q = req("/range");
    q.rangeFirst = 10;
    q.rangeLast = 19;
    std::string body;
    const Response r = http::get(q, &body, 4096);
    EXPECT_EQ(r.status, Status::Ok);
    EXPECT_EQ(r.httpCode, 206);
    EXPECT_EQ(body, http_fixture::pattern(1000).substr(10, 10));
    EXPECT_NE(server.lastRequest().find("Range: bytes=10-19"), std::string::npos) << server.lastRequest();
    q.rangeLast = 5;  // before the first byte
    EXPECT_EQ(http::get(q, &body, 4096).status, Status::BadRequest);
}

TEST_F(HttpTest, Chunked) {
    std::string body;
    EXPECT_EQ(http::get(req("/chunked"), &body, 4096).status, Status::Ok);
    EXPECT_EQ(body, "abcdefgh");
}

TEST_F(HttpTest, Timeout) {
    Request q = req("/slow");
    q.timeoutSec = 1;
    std::string body;
    const auto t0 = std::chrono::steady_clock::now();
    const Response r = http::get(q, &body, 4096);
    EXPECT_EQ(r.status, Status::Timeout);
    EXPECT_EQ(r.transportCode, 28);
    EXPECT_LT(msSince(t0), 5000);
    EXPECT_FALSE(body.empty());  // what came before the limit
}

TEST_F(HttpTest, Headers) {
    Request q = req("/echo");
    q.userAgent = "gammaos-nano-radio";
    q.headers = {"Icy-MetaData: 0", "X-Thimsy: 1"};
    std::string body;
    ASSERT_EQ(http::get(q, &body, 65536).status, Status::Ok);
    EXPECT_NE(body.find("User-Agent: gammaos-nano-radio\r\n"), std::string::npos) << body;
    EXPECT_NE(body.find("Icy-MetaData: 0\r\n"), std::string::npos) << body;
    EXPECT_NE(body.find("X-Thimsy: 1\r\n"), std::string::npos) << body;
    EXPECT_EQ(body.find("Accept-Encoding"), std::string::npos) << body;  // curl asks for none either
    ASSERT_EQ(http::get(req("/echo"), &body, 65536).status, Status::Ok);
    EXPECT_NE(body.find("User-Agent: curl/"), std::string::npos) << body;  // the program's default
}

TEST_F(HttpTest, HeadOnly) {
    Request q = req("/hello");
    q.headOnly = true;
    std::string body = "x";
    const Response r = http::get(q, &body, 4096);
    EXPECT_EQ(r.status, Status::Ok);
    EXPECT_EQ(r.httpCode, 200);
    EXPECT_TRUE(body.empty());
    EXPECT_EQ(r.bytes, 0);
    EXPECT_NE(r.header("Date"), "");
    EXPECT_EQ(server.lastRequest().compare(0, 5, "HEAD "), 0) << server.lastRequest();
    q.url = server.url("/missing");
    EXPECT_EQ(http::get(q, &body, 4096).status, Status::HttpError);
}

TEST_F(HttpTest, TlsFailure) {
    Request q = req("/hello");
    q.url = "https://127.0.0.1:" + std::to_string(server.port()) + "/hello";  // a plain-HTTP port
    std::string body;
    const Response r = http::get(q, &body, 4096);
    EXPECT_EQ(r.status, Status::Tls) << r.transportCode;
}

TEST_F(HttpTest, RefusedUrlsSendNothing) {
    std::string body;
    Request q = req("/hello");
    q.url = "file:///etc/hostname";
    EXPECT_EQ(http::get(q, &body, 4096).status, Status::BadRequest);
    q.url = server.url("/hel'lo");
    EXPECT_EQ(http::get(q, &body, 4096).status, Status::BadRequest);
    EXPECT_EQ(server.requests(), 0);
}

TEST_F(HttpTest, ProxyKey) {
    ASSERT_EQ(property_set("persist.thimsy.net.proxy", ("127.0.0.1:" + std::to_string(server.port())).c_str()), 0);
    std::string body;
    Request q = req("/hello");
    q.url = "http://proxied.invalid/hello";
    Response r = http::get(q, &body, 4096);
    EXPECT_EQ(r.status, Status::Ok);
    EXPECT_EQ(body, "via proxy http://proxied.invalid/hello");
    EXPECT_EQ(server.lastRequest().compare(0, 34, "GET http://proxied.invalid/hello H"), 0) << server.lastRequest();

    // Loopback never goes through the proxy: a proxy that is not there does not stop it.
    ASSERT_EQ(property_set("persist.thimsy.net.proxy", "127.0.0.1:1"), 0);
    r = http::get(req("/hello"), &body, 4096);
    EXPECT_EQ(r.status, Status::Ok);
    EXPECT_EQ(body, "hello world");

    // A proxy that is not there stops everything else.
    q.url = "http://proxied.invalid/hello";
    q.timeoutSec = 5;
    EXPECT_EQ(http::get(q, &body, 4096).status, Status::Network);

    // An empty key: no proxy, and none from the environment either.
    ASSERT_EQ(property_set("persist.thimsy.net.proxy", ""), 0);
    setenv("http_proxy", "http://127.0.0.1:1", 1);
    r = http::get(req("/hello"), &body, 4096);
    unsetenv("http_proxy");
    EXPECT_EQ(r.status, Status::Ok);
}

// --- stream --------------------------------------------------------------------------------------

TEST_F(HttpTest, StreamCap) {
    int64_t got = 0;
    int chunks = 0;
    const Response r = http::stream(req("/endless"), [&](const char*, size_t n) {
        got += static_cast<int64_t>(n);
        chunks++;
        return true;
    }, 50000);
    EXPECT_EQ(r.status, Status::CapReached);
    EXPECT_EQ(got, 50000);
    EXPECT_EQ(r.bytes, 50000);
    EXPECT_GT(chunks, 1);
}

TEST_F(HttpTest, StreamChunkCallbackStops) {
    int calls = 0;
    const Response r = http::stream(req("/endless"), [&](const char*, size_t) { return ++calls < 3; }, -1);
    EXPECT_EQ(r.status, Status::Cancelled);
    EXPECT_EQ(calls, 3);
}

TEST_F(HttpTest, StreamCancel) {
    std::atomic<int64_t> got{0};
    const auto t0 = std::chrono::steady_clock::now();
    const Response r = http::stream(
            req("/slow"), [&](const char*, size_t n) { got += static_cast<int64_t>(n); return true; }, -1,
            [&] { return msSince(t0) > 600; });
    EXPECT_EQ(r.status, Status::Cancelled);
    EXPECT_LT(msSince(t0), 3000);  // a progress tick at least every second
    EXPECT_GT(got.load(), 0);
    EXPECT_LT(got.load(), 50);
}

TEST_F(HttpTest, StreamIcy) {
    Request q = req("/icy");
    q.acceptIcy = true;
    std::string head;
    Response r = http::stream(q, [&](const char* d, size_t n) {
        head.append(d, n);
        return head.size() < 64;
    }, -1);
    EXPECT_EQ(r.status, Status::Cancelled);  // stopped by the callback
    EXPECT_EQ(head.compare(0, 10, "ICY 200 OK"), 0) << head.substr(0, 40);  // the whole answer is body
    EXPECT_NE(head.find("OggS"), std::string::npos);
    q.acceptIcy = false;
    r = http::stream(q, [](const char*, size_t) { return true; }, 1 << 20);
    EXPECT_NE(r.status, Status::Ok);  // curl without --http0.9 refuses it too
}

// PR 160: a radio station whose connection dies without a word (the router restarted) is given up by
// the kernel within minutes, so NanoHls connects again. Without keepalive it stayed silent for 6 h.
TEST_F(HttpTest, AConnectionThatDiesSilentlyIsNoticed) {
    int fd = -1, on = -1, idle = -1, interval = -1;
    const Response r = http::stream(req("/endless"), [&](const char*, size_t) {
        fd = socketTo(server.port());
        on = socketOption(fd, SOL_SOCKET, SO_KEEPALIVE);
        idle = socketOption(fd, IPPROTO_TCP, TCP_KEEPIDLE);
        interval = socketOption(fd, IPPROTO_TCP, TCP_KEEPINTVL);
        return false;
    }, -1);
    EXPECT_EQ(r.status, Status::Cancelled);
    ASSERT_GE(fd, 0);
    EXPECT_EQ(on, 1);
    EXPECT_EQ(idle, 30);
    EXPECT_EQ(interval, 10);
}

TEST_F(HttpTest, StreamNeedsACallback) {
    EXPECT_EQ(http::stream(req("/hello"), http::ChunkFn(), -1).status, Status::BadRequest);
}

// --- download ------------------------------------------------------------------------------------

TEST_F(HttpTest, Download) {
    const std::string path = dir_ / "big.bin";
    std::vector<std::pair<int64_t, int64_t>> ticks;
    const Response r = http::download(req("/big"), path, [&](int64_t done, int64_t total) {
        ticks.emplace_back(done, total);
    });
    EXPECT_EQ(r.status, Status::Ok);
    EXPECT_EQ(r.bytes, static_cast<int64_t>(http_fixture::kBigSize));
    EXPECT_EQ(compat_test::readFile(path), http_fixture::pattern(http_fixture::kBigSize));
    EXPECT_FALSE(exists(path + ".part"));
    ASSERT_FALSE(ticks.empty());
    EXPECT_EQ(ticks.back().first, static_cast<int64_t>(http_fixture::kBigSize));
    EXPECT_EQ(ticks.back().second, static_cast<int64_t>(http_fixture::kBigSize));
}

TEST_F(HttpTest, FailedDownloadKeepsTheOldFile) {
    const std::string path = dir_ / "list.m3u";
    FILE* f = fopen(path.c_str(), "w");
    ASSERT_NE(f, nullptr);
    fputs("#EXTM3U old\n", f);
    fclose(f);
    Response r = http::download(req("/missing"), path);
    EXPECT_EQ(r.status, Status::HttpError);
    EXPECT_EQ(compat_test::readFile(path), "#EXTM3U old\n");
    EXPECT_FALSE(exists(path + ".part"));
    r = http::download(req("/big"), path, http::ProgressFn(), http::CancelFn(), 1000);
    EXPECT_EQ(r.status, Status::CapReached);
    EXPECT_EQ(compat_test::readFile(path), "#EXTM3U old\n");
    EXPECT_FALSE(exists(path + ".part"));
}

// PR 160: a download that stops after some of its bytes leaves the old file, and the next try is whole.
TEST_F(HttpTest, DownloadThatStopsHalfWayIsTriedAgain) {
    const std::string path = dir_ / "list.m3u";
    ASSERT_EQ(http::download(req("/chunked"), path).status, Status::Ok);
    ASSERT_EQ(compat_test::readFile(path), "abcdefgh");
    Request q = req("/slow");  // ten seconds long
    q.timeoutSec = 1;
    const Response r = http::download(q, path);
    EXPECT_EQ(r.status, Status::Timeout);
    EXPECT_GT(r.bytes, 0);
    EXPECT_EQ(compat_test::readFile(path), "abcdefgh");
    EXPECT_FALSE(exists(path + ".part"));
    EXPECT_EQ(http::download(req("/hello"), path).status, Status::Ok);
    EXPECT_EQ(compat_test::readFile(path), "hello world");
    EXPECT_FALSE(exists(path + ".part"));
}

TEST_F(HttpTest, CancelledDownloadLeavesNothing) {
    const std::string path = dir_ / "endless.bin";
    std::atomic<int64_t> seen{0};
    const Response r = http::download(req("/endless"), path, [&](int64_t done, int64_t) { seen = done; },
                                      [&] { return seen.load() > 20000; });
    EXPECT_EQ(r.status, Status::Cancelled);
    EXPECT_FALSE(exists(path));
    EXPECT_FALSE(exists(path + ".part"));
}

TEST_F(HttpTest, DownloadIntoAMissingFolderIsIo) {
    const Response r = http::download(req("/hello"), dir_ / "no/such/dir/x");
    EXPECT_EQ(r.status, Status::Io);
    EXPECT_EQ(server.requests(), 0);
}

TEST_F(HttpTest, FailureLineInTheDiagnosticsFile) {
    Request q = req("/missing");
    q.diagLog = dir_ / "dl.log";
    std::string body;
    EXPECT_EQ(http::get(q, &body, 4096).status, Status::HttpError);
    const std::string log = compat_test::readFile(q.diagLog);
    EXPECT_NE(log.find("http: get http://127.0.0.1:"), std::string::npos) << log;
    EXPECT_NE(log.find("http-error (http 404"), std::string::npos) << log;
    EXPECT_EQ(log.find("/missing"), std::string::npos) << log;  // scheme and host only
}

// --- the host's transport ------------------------------------------------------------------------

TEST_F(HttpTest, LoopbackOnlyTransport) {
    nanolinux::httpcurl::Transport t;
    t.loopbackOnly = true;
    std::string body;
    Response r = nanolinux::httpcurl::get(req("/hello"), t, &body, 4096, http::CancelFn());
    EXPECT_EQ(r.status, Status::Ok);
    EXPECT_EQ(body, "hello world");
    Request q = req("/hello");
    q.url = "http://192.0.2.1/hello";  // TEST-NET-1: refused before any packet is sent
    q.timeoutSec = 5;
    const auto t0 = std::chrono::steady_clock::now();
    r = nanolinux::httpcurl::get(q, t, &body, 4096, http::CancelFn());
    EXPECT_EQ(r.status, Status::Network);
    EXPECT_EQ(r.transportCode, 7);
    EXPECT_LT(msSince(t0), 2000);
}

// PR 160 N2: no user name or password in a log line, whatever part of the URL is there.
TEST(HttpRules, UrlForLogIsSchemeAndHost) {
    EXPECT_EQ(http::urlForLog("https://user:p@ss@host.lan:8080/live/token?x=1"), "https://host.lan:8080");
    EXPECT_EQ(http::urlForLog("http://user:secret@host.lan"), "http://host.lan");
    EXPECT_EQ(http::urlForLog("http://host.lan?token=a@b"), "http://host.lan");
    EXPECT_EQ(http::urlForLog("http://host.lan/a@b"), "http://host.lan");
    EXPECT_EQ(http::urlForLog("not a url"), "?");
}
