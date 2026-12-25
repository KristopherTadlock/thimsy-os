// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Wired.h"

#include <errno.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <map>
#include <string>

#include "thimsy/boot_marks.h"

namespace thimsy {
namespace session {
namespace wired {

bool wiredName(const std::string& name) {
    return name.size() == 4 && name.compare(0, 3, "eth") == 0 && name[3] >= '0' && name[3] <= '9';
}

}  // namespace wired

namespace {

constexpr const char* kToolsLog = "/run/thimsy/log/session-tools.log";
constexpr int kLookTimer = 1;
constexpr int kScriptTimer = 2;
constexpr int kRetryTimer = 3;

class WiredModule : public Module {
 public:
    ~WiredModule() override { closeSocket(); }

    const char* name() const override { return "Wired"; }

    void declare(Declarations& d) override {
        // The netlink socket tells of adapters too; the uevents are for a socket that could not be
        // opened, and for fake hardware, which has none.
        d.uevents("net")
            .watch(wired::kFirstFrameKey)
            .watch(bootmarks::kDeferredDoneKey)
            .sleepStep(SleepPhase::PostWake, sleeprank::kWakeWifi, "wired network");
    }

    bool start(Context& ctx) override {
        // What an earlier session left is taken down first: its adapter may be gone.
        for (const std::string& f : ctx.sysfs().list(wired::kNetRun)) {
            const std::string name = f.compare(0, 7, "resolv.") == 0 ? f.substr(7) : "";
            if (wired::wiredName(name)) adapters_[name].up = true;
        }
        if (ctx.store().get(wired::kFirstFrameKey) == "1" || ctx.store().get(bootmarks::kDeferredDoneKey) == "1")
            begin(ctx);
        return true;
    }

    void stop(Context& ctx) override {
        if (fd_ >= 0) ctx.unwatchFd(fd_);
        closeSocket();
    }

    void onKeyChanged(Context& ctx, const std::string&, const std::string& value) override {
        if (value == "1" && !begun_) begin(ctx);
    }

    void onUevent(Context& ctx, const Uevent&) override {
        linkAgain();
        lookSoon(ctx);
    }

    void onFdReady(Context& ctx, int fd, int) override {
        char buf[8192];
        for (;;) {
            const ssize_t n = recv(fd, buf, sizeof buf, MSG_DONTWAIT);
            // ENOBUFS: messages were lost, and the look reads the state itself.
            if (n > 0 || (n < 0 && (errno == EINTR || errno == ENOBUFS))) continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
            ctx.log("the netlink socket ended; adapters are still seen by their uevents");
            ctx.unwatchFd(fd);
            closeSocket();
            break;
        }
        lookSoon(ctx);
    }

    void onTimer(Context& ctx, int id) override {
        if (id == kLookTimer) {
            look(ctx);
        } else if (id == kScriptTimer && running_) {
            ctx.log(job_ + ": still running after " + std::to_string(wired::kScriptMs / 1000) + " s; ended");
            // A fake pid under --fake-hw names no real process group of ours.
            if (!ctx.fakeHw() && pid_ > 1) ::kill(-pid_, SIGKILL);
            running_ = false;
            ++gen_;
            failed(ctx);
            look(ctx);
        } else if (id == kRetryTimer) {
            for (auto& a : adapters_) a.second.waits = false;
            look(ctx);
        }
    }

    void onSleepStep(Context& ctx, SleepPhase, const std::string&) override {
        for (auto& a : adapters_) a.second.renew = true;
        linkAgain();
        lookSoon(ctx);
    }

 private:
    // What the scripts have been told of an adapter.
    struct Adapter {
        std::string ifindex;   // "" until its link was set up
        std::string changes;   // carrier_changes when DHCP was started
        bool up = false;
        bool renew = false;    // ask for the address anew (a wake)
        bool noLink = false;   // "link" was given up
        int failures = 0;      // of its scripts, one after the other
        bool waits = false;    // for kRetryTimer
    };

    // The adapters whose "link" was given up are new again.
    void linkAgain() {
        for (auto& a : adapters_) {
            if (a.second.noLink) a.second.ifindex.clear();
            a.second.noLink = false;
        }
    }

    void begin(Context& ctx) {
        begun_ = true;
        if (!ctx.fakeHw()) openSocket(ctx);
        look(ctx);
    }

    void openSocket(Context& ctx) {
        fd_ = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_ROUTE);
        struct sockaddr_nl a;
        memset(&a, 0, sizeof a);
        a.nl_family = AF_NETLINK;
        a.nl_groups = RTMGRP_LINK;
        if (fd_ < 0 || bind(fd_, reinterpret_cast<struct sockaddr*>(&a), sizeof a) != 0 || !ctx.watchFd(fd_, 0)) {
            ctx.log(std::string("no netlink socket (") + strerror(errno) +
                    "): a cable plugged in later is not seen");
            closeSocket();
        }
    }

    void closeSocket() {
        if (fd_ >= 0) close(fd_);
        fd_ = -1;
    }

    void lookSoon(Context& ctx) {
        if (begun_ && !ctx.timerSet(kLookTimer)) ctx.setTimerIn(kLookTimer, wired::kSettleMs);
    }

    static std::string line(Context& ctx, const std::string& name, const char* file) {
        std::string out;
        // carrier cannot be read while the link is not up (EINVAL): "" then, as no cable.
        ctx.sysfs().readLine("/sys/class/net/" + name + "/" + file, &out);
        return out;
    }

    // Runs the first script an adapter needs; the next look, when it has ended, finds the next.
    void look(Context& ctx) {
        if (running_) return;
        for (const std::string& name : ctx.sysfs().list("/sys/class/net")) {
            if (wired::wiredName(name) && ctx.sysfs().readUevent("/sys/class/net/" + name + "/uevent").count("DEVTYPE") == 0)
                adapters_[name];
        }
        for (auto it = adapters_.begin(); it != adapters_.end();) {
            const std::string name = it->first;
            Adapter& a = it->second;
            if (a.waits) {
                ++it;
                continue;
            }
            const std::string ifindex = line(ctx, name, "ifindex");
            const bool cable = line(ctx, name, "carrier") == "1";
            // Before the script: a change during it is a change after it.
            const std::string changes = line(ctx, name, "carrier_changes");
            if (a.up && (!cable || ifindex != a.ifindex)) {
                a.up = false;
                return run(ctx, name, "down");
            }
            if (ifindex.empty()) {
                it = adapters_.erase(it);
                continue;
            }
            if (ifindex != a.ifindex) {
                a.ifindex = ifindex;
                a.noLink = false;
                return run(ctx, name, "link");
            }
            if (cable && (!a.up || a.renew || changes != a.changes)) {
                a.up = true;
                a.renew = false;
                a.changes = changes;
                return run(ctx, name, "up");
            }
            a.renew = false;
            ++it;
        }
    }

    // The script did not do its work: the adapter is as it was before, and tried again later.
    void failed(Context& ctx) {
        Adapter& a = adapters_[name_];
        if (++a.failures > wired::kRetries) {
            a.failures = 0;
            a.noLink = what_ == "link";
            ctx.log(job_ + ": given up until something changes");
            return;
        }
        if (what_ == "link") a.ifindex.clear();
        else a.up = what_ == "down";
        a.waits = true;
        if (!ctx.timerSet(kRetryTimer)) ctx.setTimerIn(kRetryTimer, wired::kRetryMs);
    }

    void run(Context& ctx, const std::string& name, const char* what) {
        SpawnSpec s;
        s.argv = {"/bin/sh", ctx.path(wired::kAction), name, what};
        s.logFile = ctx.path(kToolsLog);
        name_ = name;
        what_ = what;
        job_ = name + " " + what;
        running_ = true;
        const unsigned gen = ++gen_;
        pid_ = ctx.spawn(s, [this, &ctx, gen](pid_t, int status) {
            if (gen != gen_ || !running_) return;   // ended for its time
            ctx.cancelTimer(kScriptTimer);
            running_ = false;
            const int code = exitCodeOf(status);
            ctx.log(job_ + (code == 0 ? "" : ": exit " + std::to_string(code)));
            if (code == 0) adapters_[name_].failures = 0;
            else failed(ctx);
            look(ctx);
        });
        if (pid_ < 0) {
            running_ = false;
            ctx.log(job_ + ": could not start the script");
            failed(ctx);
            return look(ctx);
        }
        ctx.setTimerIn(kScriptTimer, wired::kScriptMs);
    }

    std::map<std::string, Adapter> adapters_;
    std::string name_, what_, job_;   // the script that runs, or ran last
    bool begun_ = false;
    bool running_ = false;
    pid_t pid_ = -1;
    unsigned gen_ = 0;
    int fd_ = -1;
};

}  // namespace

std::unique_ptr<Module> makeWiredModule() { return std::unique_ptr<Module>(new WiredModule()); }

}  // namespace session
}  // namespace thimsy
