// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/Control.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "thimsy/watch.h"

namespace padd {

std::unique_ptr<Control> Control::create(const thimsy::ConfigStore::Roots& roots,
                                         std::unique_ptr<thimsy::Watcher> watcher, std::string* err) {
    std::unique_ptr<Control> c(new Control);
    c->store_ = thimsy::ConfigStore::open(roots, err);
    if (!c->store_) return nullptr;
    c->eventFd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (c->eventFd_ < 0) {
        if (err) *err = std::string("eventfd: ") + strerror(errno);
        return nullptr;
    }
    int efd = c->eventFd_;
    // Runs on the store's watcher thread (other processes' writes) or on ours (own sets).
    for (const char* key : kWatchedKeys) {
        c->observers_.push_back(c->store_->addObserver(key, [efd](std::string_view, std::string_view) {
            uint64_t one = 1;
            ssize_t n = write(efd, &one, sizeof one);
            (void)n;
        }));
    }
    bool ok = watcher ? c->store_->startWatching(std::move(watcher)) : c->store_->startWatching();
    if (!ok) {
        if (err) *err = "can't watch the config store";
        return nullptr;
    }
    return c;
}

Control::~Control() {
    if (store_) {
        store_->stopWatching();
        for (int o : observers_) store_->removeObserver(o);
    }
    if (eventFd_ >= 0) close(eventFd_);
}

void Control::drain() {
    uint64_t v;
    while (read(eventFd_, &v, sizeof v) == static_cast<ssize_t>(sizeof v)) {
    }
}

void Control::setReady(bool ready) { store_->set(kReadyKey, ready ? "1" : ""); }

std::unique_ptr<TapServer> TapServer::create(const std::string& path, std::string* err, gid_t group,
                                             std::string* warn) {
    std::unique_ptr<TapServer> t(new TapServer);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof addr.sun_path) {
        if (err) *err = path + ": path too long";
        return nullptr;
    }
    memcpy(addr.sun_path, path.c_str(), path.size());
    t->listenFd_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (t->listenFd_ < 0) {
        if (err) *err = std::string("socket: ") + strerror(errno);
        return nullptr;
    }
    unlink(path.c_str());  // a stale socket from an earlier padd
    if (bind(t->listenFd_, reinterpret_cast<struct sockaddr*>(&addr), sizeof addr) != 0 ||
        listen(t->listenFd_, 4) != 0) {
        if (err) *err = path + ": " + strerror(errno);
        return nullptr;
    }
    chmod(path.c_str(), 0660);
    if (group != static_cast<gid_t>(-1) && chown(path.c_str(), static_cast<uid_t>(-1), group) != 0 && warn) {
        *warn = path + ": chown to group " + std::to_string(group) + ": " + strerror(errno);
    }
    t->path_ = path;
    t->spareFd_ = open("/dev/null", O_RDONLY | O_CLOEXEC);
    return t;
}

TapServer::~TapServer() {
    for (int c : clients_) close(c);
    for (int c : gone_) close(c);
    if (spareFd_ >= 0) close(spareFd_);
    if (listenFd_ >= 0) {
        close(listenFd_);
        unlink(path_.c_str());
    }
}

std::vector<int> TapServer::acceptClients() {
    std::vector<int> added;
    if (spareFd_ < 0) spareFd_ = open("/dev/null", O_RDONLY | O_CLOEXEC);
    for (int i = 0; i < kPerCall; ++i) {
        int c = accept4(listenFd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (c < 0) {
            if (errno == EINTR) continue;
            if ((errno != EMFILE && errno != ENFILE) || spareFd_ < 0) return added;
            close(spareFd_);
            c = accept4(listenFd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
            if (c >= 0) close(c);
            spareFd_ = open("/dev/null", O_RDONLY | O_CLOEXEC);
            if (c < 0) return added;
            continue;
        }
        if (clients_.size() >= kMaxClients) {
            close(c);
            continue;
        }
        clients_.push_back(c);
        added.push_back(c);
    }
    return added;
}

bool TapServer::readRequests(int client, std::vector<std::string>* out) {
    char buf[128];
    for (int i = 0; i < kPerCall; ++i) {
        // One packet per request; a longer one is cut (MSG_TRUNC) and refused by its text.
        ssize_t n = recv(client, buf, sizeof buf, MSG_DONTWAIT);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return true;
        if (n <= 0) return false;  // 0: the client closed; an error: the connection failed
        out->push_back(std::string(buf, static_cast<size_t>(n)));
    }
    return true;
}

void TapServer::dropClient(int client) {
    behind_.erase(client);
    for (std::vector<int>* list : {&clients_, &gone_}) {
        for (size_t i = 0; i < list->size(); ++i) {
            if ((*list)[i] != client) continue;
            close(client);
            list->erase(list->begin() + static_cast<long>(i));
            return;
        }
    }
}

std::vector<int> TapServer::takeGone() {
    // Closed only now, after the caller learns of them: an fd closed earlier could be given to a
    // new client in the same loop turn and be taken for the one that went.
    std::vector<int> g;
    g.swap(gone_);
    for (int c : g) close(c);
    return g;
}

void TapServer::sendPacket(const std::vector<TapRecord>& batch) {
    for (size_t i = 0; i < clients_.size();) {
        const int client = clients_[i];
        // What it missed is told before anything newer; with no room for that, it misses this one too.
        if (!tellMissed(client)) {
            ++i;
            continue;
        }
        ssize_t n = ::send(client, batch.data(), batch.size() * sizeof(TapRecord), MSG_DONTWAIT | MSG_NOSIGNAL);
        if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            // Gone: no longer sent to; takeGone tells the daemon, which gives its lease back
            // (core/Router.h's tapGone), and closes it then.
            gone_.push_back(client);
            clients_.erase(clients_.begin() + static_cast<long>(i));
            continue;
        }
        if (n < 0) {
            behind_.insert(client);
            newlyBehind_.push_back(client);
        }
        ++i;
    }
}

bool TapServer::tellMissed(int client) {
    if (behind_.count(client) == 0) return true;
    const TapRecord missed[] = {{kTapPadRecord, kTapKeyboardPlayer, 0}, {EV_SYN, SYN_DROPPED, 0}, {EV_SYN, SYN_REPORT, 0}};
    const ssize_t n = ::send(client, missed, sizeof missed, MSG_DONTWAIT | MSG_NOSIGNAL);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return false;
    behind_.erase(client);  // told, or gone: the next packet for it finds that out
    return true;
}

std::vector<int> TapServer::takeBehind() {
    std::vector<int> b;
    b.swap(newlyBehind_);
    return b;
}

void TapServer::send(const std::vector<OutEvent>& events, int player, int codes) {
    const TapRecord pad{kTapPadRecord, static_cast<uint16_t>(player), codes};
    std::vector<TapRecord> batch;
    for (const OutEvent& e : events) {
        if (e.dev != Dev::Tap) continue;
        if (batch.empty()) batch.push_back(pad);
        batch.push_back(TapRecord{e.type, e.code, e.value});
        if (!(e.type == EV_SYN && e.code == SYN_REPORT)) continue;
        sendPacket(batch);
        batch.clear();
    }
}

void TapServer::sendSummon(int player, int which, int32_t seq) {
    sendPacket({TapRecord{kTapPadRecord, static_cast<uint16_t>(player), 0},
                TapRecord{kTapSummonRecord, static_cast<uint16_t>(which), seq},
                TapRecord{EV_SYN, SYN_REPORT, 0}});
}

bool sendStageVerb(const std::string& path, const std::string& verb, std::string* answer, std::string* err) {
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof addr.sun_path) {
        if (err) *err = path + ": no usable path";
        return false;
    }
    memcpy(addr.sun_path, path.c_str(), path.size());
    // Non-blocking: padd's loop never waits on the stage (a full backlog is an error here).
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        if (err) *err = std::string("socket: ") + strerror(errno);
        return false;
    }
    if (connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof addr) != 0) {
        if (err) *err = path + ": " + strerror(errno);
        close(fd);
        return false;
    }
    ssize_t n;
    do {
        n = ::send(fd, verb.data(), verb.size(), MSG_NOSIGNAL);
    } while (n < 0 && errno == EINTR);
    if (n != static_cast<ssize_t>(verb.size())) {
        if (err) *err = std::string("send: ") + (n < 0 ? strerror(errno) : "short");
        close(fd);
        return false;
    }
    if (answer) {
        // The stage answers each verb at once; what is already there is kept, nothing is waited for.
        char buf[256];
        n = recv(fd, buf, sizeof buf, MSG_DONTWAIT);
        answer->assign(n > 0 ? std::string(buf, static_cast<size_t>(n)) : std::string());
    }
    close(fd);
    return true;
}

}  // namespace padd
