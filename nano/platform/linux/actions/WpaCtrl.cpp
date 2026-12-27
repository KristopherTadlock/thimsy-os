// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// wpa_supplicant's control interface (WpaCtrl.h).

#include "WpaCtrl.h"

#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace nanolinux {
namespace wpa {

namespace {

std::atomic<unsigned> gCounter{0};

bool fillAddr(const std::string& path, struct sockaddr_un* a) {
    memset(a, 0, sizeof(*a));
    a->sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof(a->sun_path)) return false;
    memcpy(a->sun_path, path.c_str(), path.size());
    return true;
}

long long monotonicMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

}  // namespace

Ctrl::~Ctrl() { close(); }

bool Ctrl::open(const std::string& path, const std::string& localDir, std::string* err) {
    close();
    struct sockaddr_un remote, local;
    if (!fillAddr(path, &remote)) {
        if (err) *err = "bad socket path " + path;
        return false;
    }
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        if (err) *err = std::string("socket: ") + strerror(errno);
        return false;
    }
    std::string name = localDir + "/thimsy-wpa-" + std::to_string(getpid()) + "-" +
                       std::to_string(gCounter.fetch_add(1));
    if (!fillAddr(name, &local)) {
        ::close(fd);
        if (err) *err = "bad local path " + name;
        return false;
    }
    ::unlink(name.c_str());
    if (bind(fd, (struct sockaddr*)&local, sizeof(local)) != 0) {
        if (err) *err = "bind " + name + ": " + strerror(errno);
        ::close(fd);
        return false;
    }
    if (connect(fd, (struct sockaddr*)&remote, sizeof(remote)) != 0) {
        if (err) *err = "connect " + path + ": " + strerror(errno);
        ::close(fd);
        ::unlink(name.c_str());
        return false;
    }
    fd_ = fd;
    local_ = name;
    path_ = path;
    localDir_ = localDir;
    return true;
}

bool Ctrl::request(const std::string& command, std::string* reply, int timeoutMs, std::string* err) {
    if (fd_ < 0) {
        if (err) *err = "not open";
        return false;
    }
    if (unanswered_) {
        // A reply that is late would be taken for this command's: a new socket, which it does not reach.
        const std::string path = path_, localDir = localDir_;
        if (!open(path, localDir, err)) return false;
    }
    const long long deadline = monotonicMs() + std::max(0, timeoutMs);
    ssize_t n;
    for (;;) {
        n = send(fd_, command.data(), command.size(), MSG_DONTWAIT);
        if (n >= 0 || (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)) break;
        if (errno == EINTR) continue;
        // The daemon's queue is full (it reads nothing): a blocking send would wait for it without end.
        const long long left = deadline - monotonicMs();
        if (left <= 0) {
            if (err) *err = "no reply to " + command;
            return false;
        }
        struct pollfd p = {fd_, POLLOUT, 0};
        (void)poll(&p, 1, (int)left);
    }
    if (n < 0 || (size_t)n != command.size()) {
        if (err) *err = std::string("send: ") + (n < 0 ? strerror(errno) : "short");
        return false;
    }
    for (;;) {
        long long left = deadline - monotonicMs();
        if (left <= 0) {
            unanswered_ = true;
            if (err) *err = "no reply to " + command;
            return false;
        }
        struct pollfd p = {fd_, POLLIN, 0};
        int r = poll(&p, 1, (int)left);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) {
            if (err) *err = std::string("poll: ") + strerror(errno);
            return false;
        }
        if (r == 0) continue;
        char buf[4096];   // the daemon's own limit: it makes no longer reply (ctrl_iface.c, reply_size)
        do {
            n = recv(fd_, buf, sizeof(buf), 0);
        } while (n < 0 && errno == EINTR);
        if (n < 0) {
            if (err) *err = std::string("recv: ") + strerror(errno);
            return false;
        }
        if (n > 0 && buf[0] == '<') continue;  // an event message ("<3>CTRL-EVENT-..."), not the reply
        reply->assign(buf, (size_t)n);
        return true;
    }
}

bool Ctrl::receive(std::string* msg, int timeoutMs, std::string* err) {
    if (fd_ < 0) {
        if (err) *err = "not open";
        return false;
    }
    const long long deadline = monotonicMs() + std::max(0, timeoutMs);
    for (;;) {
        const long long left = deadline - monotonicMs();
        if (left <= 0) {
            if (err) *err = "timeout";
            return false;
        }
        struct pollfd p = {fd_, POLLIN, 0};
        const int r = poll(&p, 1, (int)left);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) {
            if (err) *err = std::string("poll: ") + strerror(errno);
            return false;
        }
        if (r == 0) continue;
        char buf[4096];
        ssize_t n;
        do {
            n = recv(fd_, buf, sizeof(buf), 0);
        } while (n < 0 && errno == EINTR);
        if (n < 0) {
            if (err) *err = std::string("recv: ") + strerror(errno);
            return false;
        }
        msg->assign(buf, (size_t)n);
        return true;
    }
}

void Ctrl::close() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    unanswered_ = false;
    if (!local_.empty()) ::unlink(local_.c_str());
    local_.clear();
}

std::vector<std::string> sockets(const std::string& dir) {
    std::vector<std::string> out;
    DIR* d = opendir(dir.c_str());
    if (!d) return out;
    while (struct dirent* e = readdir(d)) {
        if (e->d_name[0] == '.' || strncmp(e->d_name, "thimsy-wpa-", 11) == 0) continue;
        std::string p = dir + "/" + e->d_name;
        struct stat st;
        if (stat(p.c_str(), &st) == 0 && S_ISSOCK(st.st_mode)) out.push_back(e->d_name);
    }
    closedir(d);
    // By name, a P2P device's socket ("p2p-dev-wlan0") after the interfaces'.
    std::sort(out.begin(), out.end(), [](const std::string& x, const std::string& y) {
        const bool px = x.compare(0, 4, "p2p-") == 0, py = y.compare(0, 4, "p2p-") == 0;
        return px != py ? py : x < y;
    });
    for (std::string& n : out) n = dir + "/" + n;
    return out;
}

bool isOk(const std::string& reply) { return reply == "OK" || reply == "OK\n"; }

namespace {

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

}  // namespace

std::string decodeText(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '\\' || i + 1 >= s.size()) {
            out += s[i];
            continue;
        }
        const char c = s[++i];
        switch (c) {
            case '\\': out += '\\'; break;
            case '"': out += '"'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'e': out += '\x1b'; break;
            case 'x':
                if (i + 2 < s.size() && hexDigit(s[i + 1]) >= 0 && hexDigit(s[i + 2]) >= 0) {
                    out += (char)(hexDigit(s[i + 1]) * 16 + hexDigit(s[i + 2]));
                    i += 2;
                } else {
                    out += "\\x";
                }
                break;
            default:
                if (c >= '0' && c <= '7') {   // up to three octal digits
                    int v = c - '0', n = 1;
                    while (n < 3 && i + 1 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '7') v = v * 8 + (s[++i] - '0'), n++;
                    out += (char)v;
                } else {
                    out += '\\';
                    out += c;
                }
                break;
        }
    }
    return out;
}

std::string hexOf(const std::string& s) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        out += kHex[c >> 4];
        out += kHex[c & 0xf];
    }
    return out;
}

std::vector<Saved> parseNetworks(const std::string& reply) {
    std::vector<Saved> out;
    size_t p = 0;
    bool header = true;
    while (p < reply.size()) {
        size_t e = reply.find('\n', p);
        if (e == std::string::npos) e = reply.size();
        std::string line = reply.substr(p, e - p);
        p = e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (header) {   // "network id / ssid / bssid / flags"
            header = false;
            continue;
        }
        std::vector<std::string> f;
        size_t q = 0;
        while (true) {
            const size_t t = line.find('\t', q);
            f.push_back(line.substr(q, t == std::string::npos ? std::string::npos : t - q));
            if (t == std::string::npos) break;
            q = t + 1;
        }
        if (f.size() < 2 || f[0].empty() || f[0][0] < '0' || f[0][0] > '9') continue;
        out.push_back({atoi(f[0].c_str()), decodeText(f[1]), f.size() > 3 ? f[3] : std::string()});
    }
    return out;
}

std::string forgottenSsid(const std::vector<Saved>& before, int id) {
    std::string ssid;
    bool found = false;
    for (const Saved& n : before) {
        if (n.id == id) {
            ssid = n.ssid;
            found = true;
        }
    }
    if (!found) return std::string();
    for (const Saved& n : before) {
        if (n.id != id && n.ssid == ssid) return std::string();
    }
    return ssid;
}

bool removeNetworkSettings(const std::string& dir, const std::string& ssid) {
    if (ssid.empty()) return false;
    return unlink((dir + "/" + hexOf(ssid) + ".conf").c_str()) == 0;
}

Forgot forgetNetwork(const std::function<bool(const std::string& command, std::string* reply)>& request, int id,
                     const std::string& settingsDir) {
    const auto list = [&request](std::vector<Saved>* out) {
        std::string reply;
        if (!request("LIST_NETWORKS", &reply) || reply.compare(0, 4, "FAIL") == 0) return false;
        *out = parseNetworks(reply);
        return true;
    };
    // The SSID first: its settings file is named by it (W40-D15b).
    std::vector<Saved> before;
    (void)list(&before);
    std::string reply;
    const bool answered = request("REMOVE_NETWORK " + std::to_string(id), &reply);
    if (answered && !isOk(reply)) return Forgot::No;
    // Every other network disabled: this one was being connected (SELECT_NETWORK). Enabled before the save,
    // or none would connect by itself after a restart. While another is being connected it stays the only
    // one enabled: that connect enables and saves the rest when it ends.
    bool others = false, otherEnabled = false;
    for (const Saved& n : before) {
        if (n.id == id) continue;
        others = true;
        if (n.flags.find("[DISABLED]") == std::string::npos) otherEnabled = true;
    }
    if (others && !otherEnabled) (void)request("ENABLE_NETWORK all", &reply);
    reply.clear();
    if (!request("SAVE_CONFIG", &reply) || !isOk(reply)) return answered ? Forgot::NotSaved : Forgot::No;
    if (!answered) {
        std::vector<Saved> now;
        if (!list(&now)) return Forgot::No;
        for (const Saved& n : now) {
            if (n.id == id) return Forgot::No;
        }
    }
    (void)removeNetworkSettings(settingsDir, forgottenSsid(before, id));
    return Forgot::Yes;
}

}  // namespace wpa
}  // namespace nanolinux
