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

// A loopback HTTP/1.1 server for the C++ tests of the Http seam (CU-HTTP-SEAM):
// nano/platform/linux/tests/http_test.cpp (Linux's libcurl Http) and
// nano/test/host/headless/tests/fake_http_test.cpp (the host's fake). The same routes as
// http_fixture.py's, so the Python E2E fixture and these tests agree:
//
//   /hello            200, "hello world", Content-Length, a Date header
//   /big              200, kBigSize bytes of pattern(), Content-Length
//   /missing          404, "not here"
//   /redirect         302 to /hello (relative)
//   /range            pattern() bytes; a "Range: bytes=a-b" request gets 206 and that slice
//   /chunked          Transfer-Encoding: chunked, "abc" "defg" "h"
//   /slow             200, one byte every 200 ms, 50 bytes, no length
//   /endless          200, 4 KiB blocks until the client goes, no length
//   /icy              "ICY 200 OK", an icy-name header, then "OggS" and 4 KiB blocks until the client goes
//   /echo             200, the request's head (request line and headers) as the body
//   http://<any>/...  (absolute form: a proxy request) 200, "via proxy <target>"
//
// HEAD gets the headers without the body. One request per connection (Connection: close), each on
// its own thread; the destructor stops the listener and joins every thread.
#pragma once

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace http_fixture {

constexpr size_t kBigSize = 100000;

// Byte i of the test pattern: printable, and different at every offset of a range test.
inline char patternAt(size_t i) {
    return static_cast<char>('A' + (i * 7 + i / 26) % 26);
}

inline std::string pattern(size_t n) {
    std::string s(n, '\0');
    for (size_t i = 0; i < n; i++) s[i] = patternAt(i);
    return s;
}

class MiniServer {
 public:
    MiniServer() {
        fd_ = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd_ < 0) return;
        const int one = 1;
        setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        socklen_t len = sizeof a;
        if (bind(fd_, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || listen(fd_, 16) != 0 ||
            getsockname(fd_, reinterpret_cast<sockaddr*>(&a), &len) != 0) {
            close(fd_);
            fd_ = -1;
            return;
        }
        port_ = ntohs(a.sin_port);
        acceptor_ = std::thread([this] { acceptLoop(); });
    }

    ~MiniServer() {
        stop_.store(true);
        if (fd_ >= 0) shutdown(fd_, SHUT_RDWR);
        if (acceptor_.joinable()) acceptor_.join();
        if (fd_ >= 0) close(fd_);
        std::vector<std::thread> conns;
        {
            std::lock_guard<std::mutex> lk(mu_);
            conns.swap(conns_);
        }
        for (std::thread& t : conns) t.join();
    }

    MiniServer(const MiniServer&) = delete;
    MiniServer& operator=(const MiniServer&) = delete;

    bool ok() const { return port_ > 0; }
    int port() const { return port_; }
    std::string origin() const { return "http://127.0.0.1:" + std::to_string(port_); }
    std::string url(const std::string& path) const { return origin() + path; }
    // The last request's head (request line and headers), as received.
    std::string lastRequest() const {
        std::lock_guard<std::mutex> lk(mu_);
        return last_;
    }
    int requests() const { return requests_.load(); }

 private:
    void acceptLoop() {
        while (!stop_.load()) {
            const int c = accept4(fd_, nullptr, nullptr, SOCK_CLOEXEC);
            if (c < 0) {
                if (errno == EINTR) continue;
                return;  // shut down
            }
            std::lock_guard<std::mutex> lk(mu_);
            conns_.emplace_back([this, c] {
                serve(c);
                close(c);
            });
        }
    }

    bool sendAll(int c, const std::string& s) {
        size_t off = 0;
        while (off < s.size()) {
            const ssize_t n = send(c, s.data() + off, s.size() - off, MSG_NOSIGNAL);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return false;
            off += static_cast<size_t>(n);
        }
        return true;
    }

    static std::string httpDate() {
        char buf[64];
        const time_t now = time(nullptr);
        struct tm g;
        gmtime_r(&now, &g);
        strftime(buf, sizeof buf, "%a, %d %b %Y %H:%M:%S GMT", &g);
        return buf;
    }

    std::string head(int code, const char* reason, const std::string& extra) {
        return "HTTP/1.1 " + std::to_string(code) + " " + reason + "\r\nDate: " + httpDate() +
               "\r\nConnection: close\r\n" + extra + "\r\n";
    }

    bool reply(int c, bool isHead, int code, const char* reason, const std::string& body,
               const std::string& extra = std::string()) {
        const std::string h = head(code, reason, extra + "Content-Length: " + std::to_string(body.size()) + "\r\n");
        return sendAll(c, isHead ? h : h + body);
    }

    // Sends `block` until the client goes or the server stops (at most 10 minutes).
    void forever(int c, const std::string& block) {
        for (int i = 0; i < 600000 && !stop_.load(); i++) {
            if (!sendAll(c, block)) return;
            usleep(1000);
        }
    }

    static std::string headerValue(const std::string& req, const std::string& name) {
        size_t pos = 0;
        while ((pos = req.find("\r\n", pos)) != std::string::npos) {
            pos += 2;
            if (strncasecmp(req.c_str() + pos, name.c_str(), name.size()) == 0 && req.size() > pos + name.size() &&
                req[pos + name.size()] == ':') {
                size_t v = pos + name.size() + 1;
                while (v < req.size() && req[v] == ' ') v++;
                const size_t e = req.find("\r\n", v);
                return req.substr(v, e == std::string::npos ? std::string::npos : e - v);
            }
        }
        return std::string();
    }

    void serve(int c) {
        std::string req;
        char buf[4096];
        while (req.find("\r\n\r\n") == std::string::npos && req.size() < 65536) {
            struct pollfd p = {c, POLLIN, 0};
            if (poll(&p, 1, 2000) <= 0) return;  // a TLS hello never ends its head: give up soon
            const ssize_t n = recv(c, buf, sizeof buf, 0);
            if (n <= 0) return;
            req.append(buf, static_cast<size_t>(n));
        }
        req = req.substr(0, req.find("\r\n\r\n") + 2);
        {
            std::lock_guard<std::mutex> lk(mu_);
            last_ = req;
        }
        requests_.fetch_add(1);
        const size_t sp1 = req.find(' ');
        const size_t sp2 = sp1 == std::string::npos ? std::string::npos : req.find(' ', sp1 + 1);
        if (sp2 == std::string::npos) return;
        const std::string method = req.substr(0, sp1);
        const std::string target = req.substr(sp1 + 1, sp2 - sp1 - 1);
        const bool isHead = method == "HEAD";

        if (target.compare(0, 7, "http://") == 0) {
            reply(c, isHead, 200, "OK", "via proxy " + target);
        } else if (target == "/hello") {
            reply(c, isHead, 200, "OK", "hello world", "Content-Type: text/plain\r\n");
        } else if (target == "/big") {
            reply(c, isHead, 200, "OK", pattern(kBigSize));
        } else if (target == "/missing") {
            reply(c, isHead, 404, "Not Found", "not here");
        } else if (target == "/redirect") {
            reply(c, isHead, 302, "Found", "", "Location: /hello\r\n");
        } else if (target == "/range") {
            const std::string all = pattern(1000);
            const std::string range = headerValue(req, "Range");
            unsigned long a = 0, b = 0;
            if (sscanf(range.c_str(), "bytes=%lu-%lu", &a, &b) == 2 && a <= b && b < all.size()) {
                reply(c, isHead, 206, "Partial Content", all.substr(a, b - a + 1),
                      "Content-Range: bytes " + std::to_string(a) + "-" + std::to_string(b) + "/" +
                              std::to_string(all.size()) + "\r\n");
            } else {
                reply(c, isHead, 200, "OK", all);
            }
        } else if (target == "/chunked") {
            std::string out = head(200, "OK", "Transfer-Encoding: chunked\r\n");
            if (!isHead) out += "3\r\nabc\r\n4\r\ndefg\r\n1\r\nh\r\n0\r\n\r\n";
            sendAll(c, out);
        } else if (target == "/slow") {
            if (!sendAll(c, head(200, "OK", "")) || isHead) return;
            for (int i = 0; i < 50 && !stop_.load(); i++) {
                if (!sendAll(c, std::string(1, patternAt(static_cast<size_t>(i))))) return;
                usleep(200 * 1000);
            }
        } else if (target == "/endless") {
            if (!sendAll(c, head(200, "OK", "")) || isHead) return;
            forever(c, pattern(4096));
        } else if (target == "/icy") {
            if (!sendAll(c, "ICY 200 OK\r\nicy-name: Thimsy Test\r\n\r\nOggS")) return;
            forever(c, pattern(4096));
        } else if (target == "/echo") {
            reply(c, isHead, 200, "OK", req);
        } else {
            reply(c, isHead, 404, "Not Found", "no route " + target);
        }
    }

    int fd_ = -1;
    int port_ = 0;
    std::atomic<bool> stop_{false};
    std::atomic<int> requests_{0};
    std::thread acceptor_;
    mutable std::mutex mu_;
    std::vector<std::thread> conns_;  // guarded by mu_
    std::string last_;                // guarded by mu_
};

}  // namespace http_fixture
