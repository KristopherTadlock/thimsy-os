// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/Netlink.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace thimsy {
namespace session {
namespace {

class NetlinkSource : public UeventSource {
 public:
    explicit NetlinkSource(int fd) : fd_(fd) {}
    ~NetlinkSource() override { close(fd_); }
    int fd() const override { return fd_; }
    bool read(std::vector<Uevent>* out) override {
        char buf[8192];
        for (;;) {
            ssize_t n = recv(fd_, buf, sizeof buf, MSG_DONTWAIT);
            if (n < 0) {
                if (errno == EINTR) continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK) return true;
                if (errno == ENOBUFS) {
                    ++overflows_;   // events were lost; D10cards-style rescans cover it
                    continue;
                }
                return false;
            }
            if (n == 0) return true;
            if (!filter_.wants(rawSubsystem(buf, static_cast<size_t>(n)))) continue;
            Uevent ev;
            if (parseUevent(buf, static_cast<size_t>(n), &ev)) out->push_back(ev);
        }
    }

 private:
    int fd_;
};

class FifoSource : public UeventSource {
 public:
    explicit FifoSource(int fd) : fd_(fd) {}
    ~FifoSource() override { close(fd_); }
    int fd() const override { return fd_; }
    bool read(std::vector<Uevent>* out) override {
        char buf[4096];
        for (;;) {
            ssize_t n = ::read(fd_, buf, sizeof buf);
            if (n < 0) {
                if (errno == EINTR) continue;
                if (errno == EAGAIN) break;
                return false;
            }
            if (n == 0) break;
            pending_.append(buf, static_cast<size_t>(n));
        }
        std::vector<Uevent> all;
        parseTextUevents(&pending_, &all);
        for (Uevent& ev : all) {
            if (filter_.wants(ev.subsystem)) out->push_back(std::move(ev));
        }
        return true;
    }

 private:
    int fd_;
    std::string pending_;
};

class NetlinkSink : public UeventSink {
 public:
    explicit NetlinkSink(int fd) : fd_(fd) {}
    ~NetlinkSink() override { close(fd_); }
    bool send(const std::string& msg, std::string* err) override {
        struct sockaddr_nl to;
        memset(&to, 0, sizeof to);
        to.nl_family = AF_NETLINK;
        to.nl_groups = kUdevGroup;
        ssize_t n;
        do {
            n = sendto(fd_, msg.data(), msg.size(), MSG_DONTWAIT, reinterpret_cast<struct sockaddr*>(&to), sizeof to);
        } while (n < 0 && errno == EINTR);
        // ECONNREFUSED: sent to the group, and nobody listens (no program runs).
        if (n >= 0 || errno == ECONNREFUSED) return true;
        if (err) *err = strerror(errno);
        return false;
    }

 private:
    int fd_;
};

class TextSink : public UeventSink {
 public:
    explicit TextSink(std::string path) : path_(std::move(path)) {}
    bool send(const std::string& msg, std::string* err) override {
        std::string text = msg;
        for (char& c : text) {
            if (c == '\0') c = '\n';
        }
        text += '\n';
        const int fd = open(path_.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
        const bool ok = fd >= 0 && write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size());
        if (!ok && err) *err = strerror(errno);
        if (fd >= 0) close(fd);
        return ok;
    }

 private:
    std::string path_;
};

}  // namespace

std::unique_ptr<UeventSink> openUdevSink(std::string* err) {
    const int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
    if (fd < 0) {
        if (err) *err = std::string("socket: ") + strerror(errno);
        return nullptr;
    }
    return std::unique_ptr<UeventSink>(new NetlinkSink(fd));
}

std::unique_ptr<UeventSink> openTextSink(const std::string& path) {
    return std::unique_ptr<UeventSink>(new TextSink(path));
}

bool SubsystemFilter::wants(std::string_view subsystem) const {
    return wanted_.empty() || wanted_.count(std::string(subsystem)) > 0;
}

std::string_view rawSubsystem(const char* buf, size_t len) {
    static constexpr std::string_view kKey = "SUBSYSTEM=";
    std::string_view all(buf, len);
    // Fields start after a NUL; the first one is the "ACTION@DEVPATH" header.
    size_t pos = all.find('\0');
    while (pos != std::string_view::npos && pos + 1 < all.size()) {
        const size_t start = pos + 1;
        size_t end = all.find('\0', start);
        if (end == std::string_view::npos) end = all.size();
        std::string_view field = all.substr(start, end - start);
        if (field.size() >= kKey.size() && field.compare(0, kKey.size(), kKey) == 0) return field.substr(kKey.size());
        pos = end;
    }
    return {};
}

void parseTextUevents(std::string* buf, std::vector<Uevent>* out, bool flush) {
    for (;;) {
        size_t end = buf->find("\n\n");
        size_t skip = 2;
        if (end == std::string::npos) {
            if (!flush || buf->empty()) return;
            end = buf->size();
            skip = 0;
        }
        std::string rec = buf->substr(0, end);
        buf->erase(0, end + skip);
        while (!rec.empty() && rec.front() == '\n') rec.erase(0, 1);
        if (rec.empty()) continue;
        std::string msg;
        size_t pos = 0;
        while (pos <= rec.size()) {
            size_t nl = rec.find('\n', pos);
            if (nl == std::string::npos) nl = rec.size();
            std::string line = rec.substr(pos, nl - pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty()) {
                msg += line;
                msg.push_back('\0');
            }
            pos = nl + 1;
        }
        Uevent ev;
        if (parseUevent(msg.data(), msg.size(), &ev)) out->push_back(ev);
    }
}

std::unique_ptr<UeventSource> openNetlink(std::string* err) {
    int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
    if (fd < 0) {
        if (err) *err = std::string("socket: ") + strerror(errno);
        return nullptr;
    }
    int size = 1 << 20;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUFFORCE, &size, sizeof size);
    struct sockaddr_nl sa;
    memset(&sa, 0, sizeof sa);
    sa.nl_family = AF_NETLINK;
    sa.nl_groups = 1;  // the kernel's broadcast group
    if (bind(fd, reinterpret_cast<struct sockaddr*>(&sa), sizeof sa) != 0) {
        if (err) *err = std::string("bind: ") + strerror(errno);
        close(fd);
        return nullptr;
    }
    return std::unique_ptr<UeventSource>(new NetlinkSource(fd));
}

std::unique_ptr<UeventSource> openUeventFifo(const std::string& fifoPath, std::string* err) {
    struct stat st;
    if (stat(fifoPath.c_str(), &st) != 0 && mkfifo(fifoPath.c_str(), 0600) != 0) {
        if (err) *err = std::string("mkfifo: ") + strerror(errno);
        return nullptr;
    }
    // O_RDWR keeps a writer open, so the FIFO never reports end-of-file between test writes.
    int fd = open(fifoPath.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        if (err) *err = std::string("open: ") + strerror(errno);
        return nullptr;
    }
    return std::unique_ptr<UeventSource>(new FifoSource(fd));
}

}  // namespace session
}  // namespace thimsy
