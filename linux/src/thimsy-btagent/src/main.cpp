// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-btagent: the Bluetooth pairing agent (linux/docs/bluetooth.md), and the media player that
// takes a headphone's or car's buttons to Nano (core/MediaBridge.h). D35bluetooth starts it
// after bluetoothd and stops it first; it runs as root, on the system bus.
//
//   thimsy-btagent [--foreground]
//
// One thread runs the loop: poll() on the bus connection, a signalfd (SIGTERM, SIGINT, SIGHUP) and
// an eventfd that the store's watcher thread writes when one of the agent's keys changes. Nothing
// is polled on a timer: poll() waits for the bus's own timeouts and the agent's deadlines only.
// Exit status: 0 on a signal, 1 when the bus or the store can't be opened or the bus goes away.
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/signalfd.h>
#include <time.h>
#include <unistd.h>

#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "core/Agent.h"
#include "core/MediaBridge.h"
#include "core/Protocol.h"
#include "io/DbusBus.h"
#include "thimsy/config.h"

using thimsy::ConfigStore;
using namespace thimsy::btagent;

namespace {

Ms monotonicMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (Ms)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void logLine(const std::string& msg) {
    fprintf(stderr, "thimsy-btagent: %s\n", msg.c_str());
    fflush(stderr);
}

class StoreKeys : public Keys {
 public:
    explicit StoreKeys(ConfigStore& s) : s_(s) {}
    std::string get(const std::string& key) override { return s_.get(key); }
    void set(const std::string& key, const std::string& value) override {
        const ConfigStore::SetResult r = s_.trySet(key, value);
        if (r != ConfigStore::SetResult::Ok) logLine("could not set " + key + ": " + thimsy::toString(r));
    }

 private:
    ConfigStore& s_;
};

// Nano's metadata file, at most 64 KiB ("" when missing).
std::string readSmallFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return "";
    std::string out(64 * 1024, '\0');
    f.read(&out[0], (std::streamsize)out.size());
    out.resize((size_t)f.gcount());
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--foreground") == 0) continue;   // it never forks; accepted for scripts
        fprintf(stderr, "usage: %s [--foreground]\n", argv[0]);
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGHUP);
    // Blocked before the store's watcher thread starts, so only the signalfd sees them.
    sigprocmask(SIG_BLOCK, &mask, nullptr);
    const int sigfd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
    const int keyfd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (sigfd < 0 || keyfd < 0) {
        logLine(std::string("signalfd or eventfd failed: ") + strerror(errno));
        return 1;
    }

    std::string err;
    std::unique_ptr<ConfigStore> store = ConfigStore::open(ConfigStore::defaultRoots(), &err);
    if (!store) {
        logLine("cannot open the store: " + err);
        return 1;
    }
    // The watcher thread only wakes the loop; the loop reads the keys.
    auto wake = [keyfd](std::string_view, std::string_view) {
        const uint64_t one = 1;
        ssize_t n = write(keyfd, &one, sizeof one);
        (void)n;
    };
    for (const char* k : {keys::kPairCmd, keys::kPairReply, keys::kInboundOpen, keys::kInboundReply, keys::kResume,
                          keys::kPowerState})
        store->addObserver(k, wake);
    for (const char* k : mediakeys::kWatched) store->addObserver(k, wake);
    if (!store->startWatching()) {
        logLine("cannot watch the store");
        return 1;
    }

    std::unique_ptr<DbusBus> bus = DbusBus::open(monotonicMs, logLine, &err);
    if (!bus) {
        logLine("cannot connect to the system bus: " + err);
        return 1;
    }
    StoreKeys keysImpl(*store);
    Agent agent(*bus, keysImpl, monotonicMs, logLine);
    MediaBridge media(keysImpl, *bus, readSmallFile, monotonicMs, logLine);
    bus->setAgent(&agent);
    bus->setMedia(&media);
    agent.start();
    media.keysChanged();   // Nano's player as it stands, before BlueZ asks for it
    if (!bus->start()) return 1;

    int status = 0;
    for (;;) {
        std::vector<struct pollfd> fds;
        fds.push_back({sigfd, POLLIN, 0});
        fds.push_back({keyfd, POLLIN, 0});
        const size_t first = bus->addPollFds(fds);
        int timeout = bus->pollTimeoutMs();
        const Ms deadline = agent.nextDeadline();
        if (deadline >= 0) {
            const Ms now = monotonicMs();
            const int d = deadline > now ? (int)(deadline - now) : 0;
            if (timeout < 0 || d < timeout) timeout = d;
        }
        const int n = poll(fds.data(), fds.size(), timeout);
        if (n < 0 && errno != EINTR) {
            logLine(std::string("poll failed: ") + strerror(errno));
            status = 1;
            break;
        }
        if (n > 0 && (fds[0].revents & POLLIN)) {
            struct signalfd_siginfo si;
            if (read(sigfd, &si, sizeof si) == (ssize_t)sizeof si) {
                logLine("stopping (signal " + std::to_string(si.ssi_signo) + ")");
                break;
            }
        }
        if (n > 0 && (fds[1].revents & POLLIN)) {
            uint64_t count = 0;
            ssize_t r = read(keyfd, &count, sizeof count);
            (void)r;
            agent.keysChanged();
            media.keysChanged();
        }
        bus->afterPoll(fds, first);
        agent.tick();
        if (!bus->connected()) {
            logLine("lost the system bus");
            status = 1;
            break;
        }
    }
    agent.released();   // sys.thimsy.btagent.ready goes, so Nano pairs without the agent
    bus->stop();
    bus->setAgent(nullptr);
    bus->setMedia(nullptr);
    store->stopWatching();
    return status;
}
