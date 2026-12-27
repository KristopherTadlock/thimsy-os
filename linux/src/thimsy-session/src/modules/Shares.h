// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Shares module (SHARES, FEATURE-GAPS N-1; linux/docs/session.md "Network shares";
// DECISIONS.md CU-SHARES): System Settings > Network Shares on Linux. Nano's editor writes a slot's
// keys (persist.gammaos.share.<n>.*); this module watches them and mounts each enabled SMB or NFS
// share at /mnt/shares/<name> with the kernel's clients, and each WebDAV or FTP share with
// thimsy-sharefs (WEBDAV, DECISIONS.md CU-WEBDAV: a FUSE client on libcurl, run as nano), as
// Android's gammaos-sharefs daemon mounts all four with FUSE. Nano's File Explorer, folder picker
// and players then reach it as a folder.
//
//   - Watches persist.gammaos.share.* (a value change). A slot's keys rest kSettleMs before a mount
//     is tried, since Nano writes them one after another. An edit of a switched-on share is used at
//     once: a mount made with the old keys is taken down (lazily: open files stay on the old server
//     until they are closed), an attempt that still connects with them is ended, and the share is
//     mounted with the new ones.
//   - Each attempt runs in a child (io/ShareIo.h); one that is still running after kAttemptTimeoutMs
//     is killed and counts as unreachable. A failure is retried after core/ShareMounts.h's
//     retryDelay (5 s up to 2 minutes).
//   - Publishes each slot's error in sys.gammaos.share.<n>.error, which Nano's list and editor show
//     ("Server not reachable", "Sign-in refused" ...); clears it once the share mounts and when it
//     is switched off.
//   - The network: read every kNetPollMs (a timer, only while a share is switched on; nothing while
//     none is). When it goes, every share is taken down (lazily, so nothing waits on the server) and
//     reports unreachable; when it comes back they are mounted again.
//   - Sleep: a step before Wi-Fi stops (rank kPreSleepRank) takes every share down; one after Wi-Fi
//     starts again (kPostWakeRank) mounts them again.
//   - A WebDAV or FTP share's client that ends while its mount is up (a crash): the dead mount is
//     taken down and the share tried again after retryDelay, with the client's reason as the error.
//   - Start: what a session before left mounted is taken down, and each switched-on share is mounted
//     again from its keys as they are now. Stop (the session ends): every share is taken down and every
//     thimsy-sharefs client is stopped.
//
// Nothing per frame, and nothing at all while no share is switched on (OA-4 R3/R4: Nano hides the
// Network Shares row unless the image has the marker network-shares, Cap::NetworkShares).
#pragma once

#include <sys/types.h>

#include <map>
#include <memory>
#include <string>

#include "core/Module.h"
#include "core/ShareMounts.h"
#include "core/SleepPlan.h"
#include "io/ShareIo.h"

namespace thimsy {
namespace session {

class SharesModule : public Module {
 public:
    // An attempt still running after this is killed (SMB connects time out within about 30 s, NFS's
    // soft mounts with timeo=100,retrans=2 within about a minute).
    static constexpr Ms kAttemptTimeoutMs = 90000;
    // How often the network is read while a share is switched on.
    static constexpr Ms kNetPollMs = 5000;
    // The sleep steps: before Wi-Fi stops, after it starts again.
    static constexpr int kPreSleepRank = sleeprank::kWifi - 50;
    static constexpr int kPostWakeRank = sleeprank::kWakeWifi + 50;

    // io: the system calls; nullptr makes the device's (or the fake hardware's) at start (tests
    // give their own).
    explicit SharesModule(std::unique_ptr<shares::ShareIo> io = nullptr);

    const char* name() const override { return "Shares"; }
    void declare(Declarations& d) override;
    bool start(Context& ctx) override;
    void stop(Context& ctx) override;
    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override;
    void onTimer(Context& ctx, int id) override;
    void onSleepStep(Context& ctx, SleepPhase phase, const std::string& id) override;
    void onFdReady(Context& ctx, int fd, int id) override;

    // For tests.
    const shares::Planner& planner() const { return planner_; }

 private:
    enum Timer { kPumpTimer = 1, kNetTimer = 2, kAttemptTimerBase = 10 };   // + slot
    struct Running {
        pid_t pid = -1;
        unsigned id = 0;
    };

    shares::Config read(Context& ctx, int slot) const;
    // Does what the planner says is due, publishes the errors, sets the next timer.
    void pump(Context& ctx);
    void pollNetwork(Context& ctx);
    void attemptEnded(Context& ctx, int slot, unsigned id, bool ok, shares::Error error);
    void clientLost(Context& ctx, int slot, const std::string& mountPoint, shares::Error error);
    void cancelAttempts(Context& ctx);
    void publish(Context& ctx);

    std::unique_ptr<shares::ShareIo> io_;
    shares::Planner planner_;
    std::map<int, Running> running_;                 // slot -> its attempt
    unsigned nextId_ = 1;
    std::map<int, std::string> published_;           // slot -> the error key last written
    shares::NetState net_ = shares::NetState::Unknown;
};

std::unique_ptr<Module> makeSharesModule();

}  // namespace session
}  // namespace thimsy
