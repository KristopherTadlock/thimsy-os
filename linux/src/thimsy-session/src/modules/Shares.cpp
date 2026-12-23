// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Shares.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace thimsy {
namespace session {

using shares::Config;
using shares::Error;
using shares::NetState;
using shares::ShareStep;

namespace {

constexpr const char kWatchPrefix[] = "persist.gammaos.share.";
constexpr const char kSleepStep[] = "unmount";
constexpr const char kWakeStep[] = "remount";

std::string slotName(const Config& c) {
    return "share " + std::to_string(c.slot) + " (" + c.name + ")";
}

}  // namespace

SharesModule::SharesModule(std::unique_ptr<shares::ShareIo> io) : io_(std::move(io)) {}

void SharesModule::declare(Declarations& d) {
    d.watch(kWatchPrefix)
        .sleepStep(SleepPhase::PreSuspend, kPreSleepRank, kSleepStep)
        .sleepStep(SleepPhase::PostWake, kPostWakeRank, kWakeStep);
}

Config SharesModule::read(Context& ctx, int slot) const {
    ConfigStore& store = ctx.store();
    return shares::readConfig([&store](const std::string& key) { return store.get(key); }, slot);
}

bool SharesModule::start(Context& ctx) {
    if (!io_) io_ = shares::makeShareIo(ctx);
    planner_.setFuseClient(io_->fuseClientAvailable());
    ctx.log(planner_.fuseClient() ? "WebDAV and FTP shares: thimsy-sharefs"
                                  : "WebDAV and FTP shares: not on this image (no thimsy-sharefs or /dev/fuse)");
    const Ms now = ctx.now();
    for (int n = 1; n <= shares::kMaxShares; n++) {
        const Config c = read(ctx, n);
        planner_.update(c, now);
        if (c.enabled && c.present()) {
            const std::string why = shares::configProblem(c, planner_.fuseClient());
            if (!why.empty()) ctx.log(slotName(c) + " is switched on but cannot be mounted: " + why);
        }
    }
    // A session started again finds the shares the one before mounted. A WebDAV or FTP one is
    // served by a client the session before started, which this one cannot watch: taken down (the
    // client ends once the kernel lets go of it) and mounted again with a client of its own.
    const std::string info = io_->mountInfo();
    const std::vector<std::string> fuse = shares::fuseSharesInMountInfo(info);
    for (const std::string& mp : shares::sharesInMountInfo(info)) {
        if (std::find(fuse.begin(), fuse.end(), mp) != fuse.end()) {
            planner_.stray(mp);
            ctx.log("taking down " + mp + ", whose thimsy-sharefs a session before started");
            continue;
        }
        int owner = 0;
        for (int n = 1; n <= shares::kMaxShares && owner == 0; n++) {
            const Config c = read(ctx, n);
            if (c.enabled && c.present() && shares::mountPoint(c.name) == mp) owner = n;
        }
        planner_.adopt(owner, mp);
        ctx.log(planner_.mounted(owner) ? "kept " + mp + ", mounted before this session"
                                        : "taking down " + mp + ", which no switched-on share owns");
    }
    // This boot's errors start empty (a session before may have left some).
    for (int n = 1; n <= shares::kMaxShares; n++) {
        ctx.store().set(shares::errorStoreKey(n), "");
        published_[n] = "";
    }
    if (planner_.anyEnabled()) {
        pollNetwork(ctx);   // pumps
    } else {
        pump(ctx);
    }
    return true;
}

void SharesModule::stop(Context& ctx) {
    planner_.sleep();   // every share down; an attempt ended now is not counted as a failure
    cancelAttempts(ctx);
    for (const ShareStep& st : planner_.due(ctx.now())) {
        if (st.what != ShareStep::Do::Unmount) continue;
        std::string err;
        if (!io_->unmount(st.mountPoint, &err)) ctx.log("cannot take down " + st.mountPoint + ": " + err);
    }
    io_->stopClients();
}

void SharesModule::onKeyChanged(Context& ctx, const std::string& key, const std::string&) {
    const int slot = shares::slotOfKey(key);
    if (slot == 0) return;
    const Config c = read(ctx, slot);
    const bool wasOn = planner_.anyEnabled();
    planner_.update(c, ctx.now());
    if (planner_.anyEnabled() && !wasOn) {
        pollNetwork(ctx);   // the first share switched on: watch the network (pumps)
        return;
    }
    if (!planner_.anyEnabled()) ctx.cancelTimer(kNetTimer);
    pump(ctx);
}

void SharesModule::onTimer(Context& ctx, int id) {
    if (id == kPumpTimer) {
        pump(ctx);
        return;
    }
    if (id == kNetTimer) {
        pollNetwork(ctx);
        return;
    }
    const int slot = id - kAttemptTimerBase;
    auto it = running_.find(slot);
    if (it == running_.end()) return;
    ctx.log("share " + std::to_string(slot) + ": no answer after " + std::to_string(kAttemptTimeoutMs / 1000) +
            " s, giving up this attempt");
    io_->cancel(it->second.pid);
    running_.erase(it);
    planner_.mountDone(slot, false, Error::Unreachable, ctx.now());
    pump(ctx);
}

void SharesModule::onSleepStep(Context& ctx, SleepPhase phase, const std::string& id) {
    if (phase == SleepPhase::PreSuspend && id == kSleepStep) {
        // Down before Wi-Fi stops: a share whose server went away while the device slept would
        // otherwise hold whatever touched it after the wake. A lazy unmount does not wait.
        planner_.sleep();
        cancelAttempts(ctx);   // after sleep(): not counted as failures, tried again at the wake
        pump(ctx);
        return;
    }
    if (phase == SleepPhase::PostWake && id == kWakeStep) {
        planner_.wake(ctx.now());
        if (planner_.anyEnabled()) {
            pollNetwork(ctx);
        } else {
            pump(ctx);
        }
    }
}

void SharesModule::onFdReady(Context&, int fd, int id) {
    io_->fdReady(fd, id);   // a thimsy-sharefs client's status (io/ShareIo.h)
}

void SharesModule::pump(Context& ctx) {
    const Ms now = ctx.now();
    std::vector<ShareStep> steps = planner_.due(now);
    bool rootReady = false;
    for (const ShareStep& st : steps) {
        if (st.what == ShareStep::Do::Unmount) {
            std::string err;
            if (io_->unmount(st.mountPoint, &err)) {
                ctx.log("took down " + st.mountPoint);
            } else {
                ctx.log("cannot take down " + st.mountPoint + ": " + err);
            }
            continue;
        }
        const int slot = st.slot;
        std::string err;
        if (!rootReady && !io_->prepareRoot(&err)) {
            ctx.log(slotName(st.config) + ": " + err);
            planner_.mountDone(slot, false, Error::Failed, now);
            continue;
        }
        rootReady = true;
        const unsigned id = nextId_++;
        const pid_t pid = io_->startMount(
            st.config, st.mountPoint,
            [this, &ctx, slot, id](bool ok, Error e) { attemptEnded(ctx, slot, id, ok, e); },
            [this, &ctx, slot](const std::string& mp, Error e) { clientLost(ctx, slot, mp, e); });
        if (pid < 0) {
            ctx.log(slotName(st.config) + ": cannot start the mount");
            planner_.mountDone(slot, false, Error::Failed, now);
            continue;
        }
        running_[slot] = Running{pid, id};
        ctx.setTimerIn(kAttemptTimerBase + slot, kAttemptTimeoutMs);
        ctx.log(slotName(st.config) + ": connecting to " + shares::kindName(st.config.kind) + " " +
                st.config.host + " (" + st.mountPoint + ")");
    }
    publish(ctx);
    const Ms next = planner_.nextDeadline();
    if (next == kNever) {
        ctx.cancelTimer(kPumpTimer);
    } else {
        ctx.setTimer(kPumpTimer, next > now ? next : now);
    }
}

void SharesModule::pollNetwork(Context& ctx) {
    const NetState st = io_->network();
    if (st != net_) {
        ctx.log(st == NetState::Down ? "no network: shares down until it is back"
                                     : st == NetState::Up ? "network up" : "network state unknown: shares try anyway");
        net_ = st;
    }
    // Unknown (no /proc/net/route: fake hardware without one) counts as up: the attempt says more.
    planner_.setNetwork(st != NetState::Down, ctx.now());
    if (planner_.anyEnabled()) {
        ctx.setTimerIn(kNetTimer, kNetPollMs);
    } else {
        ctx.cancelTimer(kNetTimer);
    }
    pump(ctx);
}

void SharesModule::attemptEnded(Context& ctx, int slot, unsigned id, bool ok, Error error) {
    auto it = running_.find(slot);
    if (it == running_.end() || it->second.id != id) return;   // given up on already
    running_.erase(it);
    ctx.cancelTimer(kAttemptTimerBase + slot);
    planner_.mountDone(slot, ok, error, ctx.now());
    if (ok) {
        ctx.log("share " + std::to_string(slot) + " mounted");
    } else {
        ctx.log("share " + std::to_string(slot) + " not mounted: " + shares::errorKey(error) +
                " (/run/thimsy/log/shares.log has the kernel's answers)");
    }
    pump(ctx);
}

void SharesModule::clientLost(Context& ctx, int slot, const std::string& mountPoint, Error error) {
    ctx.log("share " + std::to_string(slot) + ": thimsy-sharefs serving " + mountPoint + " ended (" +
            (error == Error::None ? std::string("no reason given") : std::string(shares::errorKey(error))) +
            "), mounting it again");
    planner_.lost(slot, mountPoint, error, ctx.now());
    pump(ctx);
}

void SharesModule::cancelAttempts(Context& ctx) {
    for (const auto& r : running_) {
        io_->cancel(r.second.pid);
        ctx.cancelTimer(kAttemptTimerBase + r.first);
        planner_.mountDone(r.first, false, Error::None, ctx.now());
    }
    running_.clear();
}

void SharesModule::publish(Context& ctx) {
    for (int n = 1; n <= shares::kMaxShares; n++) {
        const Error error = planner_.error(n);
        const std::string key = shares::errorKey(error);
        std::string& last = published_[n];
        if (key == last) continue;
        if (error == Error::Failed && planner_.nameTaken(n))
            ctx.log("share " + std::to_string(n) + " not mounted: another share has its name, and so its folder");
        // "" removes the key (the store's rule), which Nano reads as no error.
        ctx.store().set(shares::errorStoreKey(n), key);
        last = key;
    }
}

std::unique_ptr<Module> makeSharesModule() {
    return std::unique_ptr<Module>(new SharesModule());
}

}  // namespace session
}  // namespace thimsy
