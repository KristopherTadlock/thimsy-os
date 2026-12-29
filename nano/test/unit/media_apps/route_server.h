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

// A loopback HTTP/1.1 server whose answers a test chooses (CU-MEDIA-APPS): HLS playlists that
// change between polls, segments, station pointers, Shoutcast streams that drop. The fixed routes
// of nano/test/host/fixtures/http/mini_server.h cannot say any of that. One request per
// connection (Connection: close), each on its own thread; the destructor stops the listener, ends
// every stream and joins every thread.
#pragma once

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace media_apps_test {

struct Reply {
    int code = 200;
    std::string reason = "OK";
    std::string statusLine;   // replaces "HTTP/1.1 <code> <reason>" (a Shoutcast "ICY 200 OK")
    std::string headers;      // extra "Name: value\r\n" lines
    std::string body;
    // After the body, `block` again and again for streamBytes bytes (< 0: until the client goes or
    // the server stops), with no Content-Length; 0: a plain answer with Content-Length.
    int64_t streamBytes = 0;
    std::string block;
    int blockDelayMs = 1;     // between two blocks
    bool drop = false;        // closes the connection without a word, as when the network goes
};

// path (the request target, query included) and the request head -> the answer.
using Handler = std::function<Reply(const std::string& path, const std::string& head)>;

class RouteServer {
 public:
    explicit RouteServer(Handler h) : handler_(std::move(h)) {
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

    ~RouteServer() {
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

    RouteServer(const RouteServer&) = delete;
    RouteServer& operator=(const RouteServer&) = delete;

    bool ok() const { return port_ > 0; }
    std::string url(const std::string& path) const { return "http://127.0.0.1:" + std::to_string(port_) + path; }
    // How many requests asked for `path` so far.
    int hits(const std::string& path) const {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = hits_.find(path);
        return it == hits_.end() ? 0 : it->second;
    }
    // The last request head for `path` ("" when none).
    std::string lastHead(const std::string& path) const {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = heads_.find(path);
        return it == heads_.end() ? std::string() : it->second;
    }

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

    static bool sendAll(int c, const std::string& s) {
        size_t off = 0;
        while (off < s.size()) {
            const ssize_t n = send(c, s.data() + off, s.size() - off, MSG_NOSIGNAL);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return false;
            off += static_cast<size_t>(n);
        }
        return true;
    }

    void serve(int c) {
        std::string req;
        char buf[4096];
        while (req.find("\r\n\r\n") == std::string::npos && req.size() < 65536) {
            struct pollfd p = {c, POLLIN, 0};
            if (poll(&p, 1, 2000) <= 0) return;
            const ssize_t n = recv(c, buf, sizeof buf, 0);
            if (n <= 0) return;
            req.append(buf, static_cast<size_t>(n));
        }
        req = req.substr(0, req.find("\r\n\r\n") + 2);
        const size_t sp1 = req.find(' ');
        const size_t sp2 = sp1 == std::string::npos ? std::string::npos : req.find(' ', sp1 + 1);
        if (sp2 == std::string::npos) return;
        const std::string target = req.substr(sp1 + 1, sp2 - sp1 - 1);
        {
            std::lock_guard<std::mutex> lk(mu_);
            hits_[target]++;
            heads_[target] = req;
        }
        const Reply r = handler_(target, req);
        if (r.drop) return;
        std::string head = r.statusLine.empty()
                ? "HTTP/1.1 " + std::to_string(r.code) + " " + r.reason + "\r\n"
                : r.statusLine + "\r\n";
        head += "Connection: close\r\n" + r.headers;
        if (r.streamBytes == 0) head += "Content-Length: " + std::to_string(r.body.size()) + "\r\n";
        head += "\r\n";
        if (!sendAll(c, head + r.body) || r.streamBytes == 0 || r.block.empty()) return;
        int64_t left = r.streamBytes;
        while (!stop_.load() && (r.streamBytes < 0 || left > 0)) {
            const size_t n = r.streamBytes < 0 || left >= static_cast<int64_t>(r.block.size())
                    ? r.block.size()
                    : static_cast<size_t>(left);
            if (!sendAll(c, r.block.substr(0, n))) return;
            left -= static_cast<int64_t>(n);
            if (r.blockDelayMs > 0) usleep(static_cast<useconds_t>(r.blockDelayMs) * 1000);
        }
    }

    Handler handler_;
    int fd_ = -1;
    int port_ = 0;
    std::atomic<bool> stop_{false};
    std::thread acceptor_;
    mutable std::mutex mu_;
    std::vector<std::thread> conns_;           // guarded by mu_
    std::map<std::string, int> hits_;          // guarded by mu_
    std::map<std::string, std::string> heads_; // guarded by mu_
};

}  // namespace media_apps_test
